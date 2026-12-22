#include <gtest/gtest.h>

#include "application/import_service.hpp"
#include "core/file_hasher.hpp"
#include "core/uuid.hpp"
#include "persistence/sqlite_catalog_repository.hpp"

#include <filesystem>
#include <fstream>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

using namespace afterimage;

namespace {

    class TemporaryFile final {
    public:
        TemporaryFile(const std::string& contents, const std::string& extension = ".bin",
            const std::string& stem = Uuid::generate().toString())
        {
            path_
                = std::filesystem::temp_directory_path() / ("afterimage-import-" + stem + extension);

            std::ofstream file { path_, std::ios::binary };

            if (!file) {
                throw std::runtime_error("Failed to create temporary import file.");
            }

            file.write(contents.data(), static_cast<std::streamsize>(contents.size()));

            if (!file) {
                throw std::runtime_error("Failed to write temporary import file.");
            }
        }

        ~TemporaryFile()
        {
            std::error_code error;

            std::filesystem::remove(path_, error);
        }

        [[nodiscard]] const std::filesystem::path& path() const noexcept { return path_; }

    private:
        std::filesystem::path path_;
    };

    class RecordingCatalogRepository final : public CatalogRepository {

    public:
        void addPhotoWithAssets(const Photo& photo, const std::vector<Asset>& assets) override
        {
            addedPhoto = photo;
            addedAssets = assets;
            addCalled = true;
        }

        std::optional<CatalogDuplicate> addImportedPhotoWithAssets(
            const Photo& photo, const std::vector<Asset>& assets) override
        {
            addPhotoWithAssets(photo, assets);
            return std::nullopt;
        }

        std::vector<CatalogPhotoSummary> listPhotoSummaries(std::uint32_t,
            const std::optional<CatalogPhotoCursor>&, const CatalogPhotoFilter&) override
        {
            return { };
        }

        [[nodiscard]] std::optional<Photo> findPhoto(const PhotoId&) override
        {
            return std::nullopt;
        }

        [[nodiscard]] std::vector<Asset> findAssetsForPhoto(const PhotoId&) override { return { }; }

        [[nodiscard]] std::vector<Asset> findAssetsByContentHash(const FileHash&) override
        {
            return matchingAssets;
        }

        bool addCalled { false };

        std::optional<Photo> addedPhoto;

        std::vector<Asset> addedAssets;

        std::vector<Asset> matchingAssets;
    };

} // namespace

TEST(ImportServiceTests, ImportsRealFileIntoCatalog)
{
    TemporaryFile file { "Hello World" };

    Sha256FileHasher hasher;

    FileInspector inspector { hasher };

    SqliteCatalogRepository repository { SqliteDatabase::inMemory() };

    ImportService importer { inspector, repository };

    const ImportResult result = importer.importFile(file.path());

    const auto photo = repository.findPhoto(result.photoId);

    ASSERT_TRUE(photo.has_value());

    EXPECT_EQ(photo->id(), result.photoId);

    EXPECT_EQ(photo->rating(), 0);

    EXPECT_FALSE(photo->favourite());

    EXPECT_EQ(photo->pickState(), PickState::None);

    const auto assets = repository.findAssetsForPhoto(result.photoId);

    ASSERT_EQ(assets.size(), 1u);

    const Asset& asset = assets.front();

    EXPECT_EQ(asset.id(), result.assetId);

    EXPECT_EQ(asset.photoId(), result.photoId);

    EXPECT_EQ(asset.role(), AssetRole::Primary);

    EXPECT_EQ(asset.availability(), AssetAvailability::Available);

    EXPECT_EQ(asset.path(), std::filesystem::absolute(file.path()).lexically_normal());

    EXPECT_EQ(asset.fingerprint().sizeBytes, 11u);

    EXPECT_EQ(asset.fingerprint().contentHash.toHex(),
        "a591a6d40bf420404a011733cfb7b190"
        "d62c65bf0bcda32b57b277d9ad9f146e");
}

TEST(ImportServiceTests, MissingFileDoesNotTouchRepository)
{
    Sha256FileHasher hasher;

    FileInspector inspector { hasher };

    RecordingCatalogRepository repository;

    ImportService importer { inspector, repository };

    const std::filesystem::path missing = std::filesystem::temp_directory_path()
        / ("afterimage-missing-" + Uuid::generate().toString() + ".bin");

    EXPECT_THROW(static_cast<void>(importer.importFile(missing)), std::system_error);

    EXPECT_FALSE(repository.addCalled);
}

TEST(ImportServiceTests, EmptyPathIsRejected)
{
    Sha256FileHasher hasher;

    FileInspector inspector { hasher };

    RecordingCatalogRepository repository;

    ImportService importer { inspector, repository };

    EXPECT_THROW(static_cast<void>(importer.importFile({ })), std::invalid_argument);

    EXPECT_FALSE(repository.addCalled);
}

TEST(ImportServiceTests, GeneratedAssetBelongsToGeneratedPhoto)
{
    TemporaryFile file { "Afterimage" };

    Sha256FileHasher hasher;

    FileInspector inspector { hasher };

    RecordingCatalogRepository repository;

    ImportService importer { inspector, repository };

    const ImportResult result = importer.importFile(file.path());

    ASSERT_TRUE(repository.addedPhoto.has_value());

    ASSERT_EQ(repository.addedAssets.size(), 1u);

    EXPECT_EQ(repository.addedPhoto->id(), result.photoId);

    EXPECT_EQ(repository.addedAssets[0].id(), result.assetId);

    EXPECT_EQ(repository.addedAssets[0].photoId(), result.photoId);
}

TEST(ImportServiceTests, ImportingSameFileTwiceIsRejected)
{
    TemporaryFile file { "duplicate contents" };

    Sha256FileHasher hasher;

    FileInspector inspector { hasher };

    SqliteCatalogRepository repository { SqliteDatabase::inMemory() };

    ImportService importer { inspector, repository };

    const ImportResult first = importer.importFile(file.path());

    try {

        static_cast<void>(importer.importFile(file.path()));

        FAIL() << "Expected duplicate "
                  "import to be rejected.";
    }
    catch (const DuplicateImportError& error) {

        EXPECT_EQ(error.existingPhotoId(), first.photoId);

        EXPECT_EQ(error.existingAssetId(), first.assetId);
    }
}

TEST(ImportServiceTests, SameContentAtDifferentPathIsRejected)
{
    TemporaryFile firstFile { "identical photograph bytes" };

    TemporaryFile secondFile { "identical photograph bytes" };

    ASSERT_NE(firstFile.path(), secondFile.path());

    Sha256FileHasher hasher;

    FileInspector inspector { hasher };

    SqliteCatalogRepository repository { SqliteDatabase::inMemory() };

    ImportService importer { inspector, repository };

    const ImportResult first = importer.importFile(firstFile.path());

    try {

        static_cast<void>(importer.importFile(secondFile.path()));

        FAIL() << "Expected duplicate "
                  "content to be rejected.";
    }
    catch (const DuplicateImportError& error) {

        EXPECT_EQ(error.existingPhotoId(), first.photoId);

        EXPECT_EQ(error.existingAssetId(), first.assetId);
    }
}

TEST(ImportServiceTests, DifferentContentsImportSeparately)
{
    TemporaryFile firstFile { "first photograph" };

    TemporaryFile secondFile { "second photograph" };

    Sha256FileHasher hasher;

    FileInspector inspector { hasher };

    SqliteCatalogRepository repository { SqliteDatabase::inMemory() };

    ImportService importer { inspector, repository };

    const ImportResult first = importer.importFile(firstFile.path());

    const ImportResult second = importer.importFile(secondFile.path());

    EXPECT_NE(first.photoId, second.photoId);

    EXPECT_NE(first.assetId, second.assetId);
}

TEST(ImportServiceTests, RawJpegPairImportsAsSinglePhoto)
{
    const std::string stem = "paired-" + Uuid::generate().toString();

    TemporaryFile raw { "fake raw bytes", ".CR3", stem };

    TemporaryFile jpeg { "fake jpeg bytes", ".JPG", stem };

    Sha256FileHasher hasher;

    FileInspector inspector { hasher };

    SqliteCatalogRepository repository { SqliteDatabase::inMemory() };

    ImportService importer { inspector, repository };

    const PairedImportResult result = importer.importRawCompanionPair(raw.path(), jpeg.path());

    const auto photo = repository.findPhoto(result.photoId);

    ASSERT_TRUE(photo.has_value());

    const auto assets = repository.findAssetsForPhoto(result.photoId);

    ASSERT_EQ(assets.size(), 2u);

    EXPECT_EQ(assets[0].id(), result.primaryAssetId);

    EXPECT_EQ(assets[0].role(), AssetRole::Primary);

    EXPECT_EQ(assets[0].path(), std::filesystem::absolute(raw.path()).lexically_normal());

    EXPECT_EQ(assets[1].id(), result.companionAssetId);

    EXPECT_EQ(assets[1].role(), AssetRole::Companion);

    EXPECT_EQ(assets[1].path(), std::filesystem::absolute(jpeg.path()).lexically_normal());
}

TEST(ImportServiceTests, MrwThmPairImportsAsSinglePhoto)
{
    const std::string stem = "legacy-pair-" + Uuid::generate().toString();

    TemporaryFile raw { "fake Minolta raw bytes", ".MRW", stem };

    TemporaryFile thumbnail { "fake thumbnail bytes", ".THM", stem };

    Sha256FileHasher hasher;

    FileInspector inspector { hasher };

    SqliteCatalogRepository repository { SqliteDatabase::inMemory() };

    ImportService importer { inspector, repository };

    const PairedImportResult result = importer.importRawCompanionPair(raw.path(), thumbnail.path());

    const auto assets = repository.findAssetsForPhoto(result.photoId);

    ASSERT_EQ(assets.size(), 2u);

    EXPECT_EQ(assets[0].role(), AssetRole::Primary);

    EXPECT_EQ(assets[0].path(), std::filesystem::absolute(raw.path()).lexically_normal());

    EXPECT_EQ(assets[1].role(), AssetRole::Companion);

    EXPECT_EQ(assets[1].path(), std::filesystem::absolute(thumbnail.path()).lexically_normal());
}

TEST(ImportServiceTests, DifferentFilenameStemsCannotBePaired)
{
    TemporaryFile raw { "raw", ".CR3", "RAW_FILE" };

    TemporaryFile jpeg { "jpeg", ".JPG", "OTHER_FILE" };

    Sha256FileHasher hasher;

    FileInspector inspector { hasher };

    RecordingCatalogRepository repository;

    ImportService importer { inspector, repository };

    EXPECT_THROW(static_cast<void>(importer.importRawCompanionPair(raw.path(), jpeg.path())),
        std::invalid_argument);

    EXPECT_FALSE(repository.addCalled);
}

TEST(ImportServiceTests, TwoRawFilesCannotBePaired)
{
    const std::string stem = "invalid-pair-" + Uuid::generate().toString();

    TemporaryFile first { "first raw", ".CR3", stem };

    TemporaryFile second { "second raw", ".NEF", stem };

    Sha256FileHasher hasher;

    FileInspector inspector { hasher };

    RecordingCatalogRepository repository;

    ImportService importer { inspector, repository };

    EXPECT_THROW(static_cast<void>(importer.importRawCompanionPair(first.path(), second.path())),
        std::invalid_argument);

    EXPECT_FALSE(repository.addCalled);
}
