#include <gtest/gtest.h>

#include "application/batch_import_service.hpp"
#include "application/import_batch_planner.hpp"
#include "application/import_service.hpp"
#include "core/file_hasher.hpp"
#include "core/uuid.hpp"
#include "persistence/sqlite_catalog_repository.hpp"

#include <filesystem>
#include <fstream>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using namespace afterimage;

namespace {

    class TemporaryDirectory final {
    public:
        TemporaryDirectory()
        {
            path_ = std::filesystem::temp_directory_path()
                / ("afterimage-managed-import-" + Uuid::generate().toString());

            std::filesystem::create_directories(path_);
        }

        ~TemporaryDirectory()
        {
            std::error_code error;

            std::filesystem::remove_all(path_, error);
        }

        [[nodiscard]] const std::filesystem::path& path() const noexcept { return path_; }

    private:
        std::filesystem::path path_;
    };

    std::filesystem::path writeFile(const std::filesystem::path& directory,
        const std::string& filename, const std::string& contents)
    {
        std::filesystem::create_directories(directory);

        const std::filesystem::path path = directory / filename;

        std::ofstream file { path, std::ios::binary };

        if (!file) {
            throw std::runtime_error("Failed to create test file.");
        }

        file.write(contents.data(), static_cast<std::streamsize>(contents.size()));

        if (!file) {
            throw std::runtime_error("Failed to write test file.");
        }

        return path;
    }

    class FailingCatalogRepository final : public CatalogRepository {

    public:
        void addPhotoWithAssets(const Photo&, const std::vector<Asset>&) override
        {
            throw std::runtime_error("Intentional repository failure.");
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
            return { };
        }
    };

    class MismatchedCopyHasher final : public FileHasher {
    public:
        explicit MismatchedCopyHasher(std::filesystem::path copy) : copy_ { std::move(copy) } { }

        FileHash hashFile(const std::filesystem::path& path) const override
        {
            const auto hash = Sha256FileHasher { }.hashFile(path);
            if (path != copy_) {
                return hash;
            }
            auto digest = hash.digest();
            digest.front() ^= 1u;
            return FileHash { hash.algorithm(), digest };
        }

    private:
        const std::filesystem::path copy_;
    };

} // namespace

TEST(ManagedCopyImportTests, CopiesFileAndCatalogsCopiedPath)
{
    TemporaryDirectory root;

    const auto sourceDirectory = root.path() / "source";

    const auto libraryDirectory = root.path() / "library";

    const auto source = writeFile(sourceDirectory, "IMG_0001.JPG", "photograph contents");

    Sha256FileHasher hasher;

    FileInspector inspector { hasher };

    SqliteCatalogRepository repository { SqliteDatabase::inMemory() };

    ImportService importer { inspector, repository };

    const ImportStorageOptions options { ImportStorageMode::CopyIntoLibrary, libraryDirectory };

    const ImportResult result = importer.importFile(source, options);

    const auto expectedDestination
        = std::filesystem::absolute(libraryDirectory / "IMG_0001.JPG").lexically_normal();

    EXPECT_TRUE(std::filesystem::exists(source));

    EXPECT_TRUE(std::filesystem::exists(expectedDestination));

    const auto assets = repository.findAssetsForPhoto(result.photoId);

    ASSERT_EQ(assets.size(), 1u);

    EXPECT_EQ(assets.front().path(), expectedDestination);

    const FileFingerprint sourceFingerprint = inspector.inspect(source);

    EXPECT_EQ(assets.front().fingerprint().contentHash, sourceFingerprint.contentHash);
}

TEST(ManagedCopyImportTests, ExistingDestinationIsNeverOverwritten)
{
    TemporaryDirectory root;

    const auto sourceDirectory = root.path() / "source";

    const auto libraryDirectory = root.path() / "library";

    const auto source = writeFile(sourceDirectory, "IMG_0001.JPG", "new photograph");

    const auto destination = writeFile(libraryDirectory, "IMG_0001.JPG", "existing photograph");

    Sha256FileHasher hasher;

    FileInspector inspector { hasher };

    SqliteCatalogRepository repository { SqliteDatabase::inMemory() };

    ImportService importer { inspector, repository };

    const ImportStorageOptions options { ImportStorageMode::CopyIntoLibrary, libraryDirectory };

    EXPECT_THROW(
        static_cast<void>(importer.importFile(source, options)), std::filesystem::filesystem_error);

    EXPECT_TRUE(std::filesystem::exists(source));

    EXPECT_TRUE(std::filesystem::exists(destination));

    const FileFingerprint destinationFingerprint = inspector.inspect(destination);

    const FileFingerprint expectedFingerprint = inspector.inspect(destination);

    EXPECT_EQ(destinationFingerprint, expectedFingerprint);
}

TEST(ManagedCopyImportTests, BatchReportsVerificationFailureAndRollsBackTheGroup)
{
    TemporaryDirectory root;
    const auto originals = root.path() / "originals";
    const auto managed = root.path() / "managed";
    const auto raw = writeFile(originals, "scene.nef", "camera original");
    const auto jpeg = writeFile(originals, "scene.jpg", "JPEG companion");
    const auto unrelated = writeFile(managed, "keep.jpg", "unrelated file");
    const MismatchedCopyHasher hasher { managed / jpeg.filename() };
    const FileInspector inspector { hasher };
    SqliteCatalogRepository repository { SqliteDatabase::inMemory() };
    const ImportService importer { inspector, repository };
    const ImportBatchPlanner planner;
    const BatchImportService batch { planner, importer };
    const ImportStorageOptions options { ImportStorageMode::CopyIntoLibrary, managed };

    const auto result = batch.importPaths({ raw, jpeg }, options);

    ASSERT_EQ(result.failures.size(), 1u);
    EXPECT_EQ(result.failures.front().plannedImport.primaryPath, raw);
    EXPECT_EQ(result.failures.front().message, "Copied import file failed content verification.");
    EXPECT_TRUE(result.imported.empty());
    EXPECT_TRUE(repository.listPhotoSummaries(10, std::nullopt).empty());
    EXPECT_FALSE(std::filesystem::exists(managed / raw.filename()));
    EXPECT_FALSE(std::filesystem::exists(managed / jpeg.filename()));
    EXPECT_TRUE(std::filesystem::exists(raw));
    EXPECT_TRUE(std::filesystem::exists(jpeg));
    EXPECT_TRUE(std::filesystem::exists(unrelated));
}

TEST(ManagedCopyImportTests, RepositoryFailureRemovesCopiedFile)
{
    TemporaryDirectory root;

    const auto sourceDirectory = root.path() / "source";

    const auto libraryDirectory = root.path() / "library";

    const auto source = writeFile(sourceDirectory, "IMG_0001.JPG", "photograph");

    Sha256FileHasher hasher;

    FileInspector inspector { hasher };

    FailingCatalogRepository repository;

    ImportService importer { inspector, repository };

    const ImportStorageOptions options { ImportStorageMode::CopyIntoLibrary, libraryDirectory };

    EXPECT_THROW(static_cast<void>(importer.importFile(source, options)), std::runtime_error);

    EXPECT_TRUE(std::filesystem::exists(source));

    EXPECT_FALSE(std::filesystem::exists(libraryDirectory / "IMG_0001.JPG"));
}

TEST(ManagedCopyImportTests, CopiesRawAndAllCompanions)
{
    TemporaryDirectory root;

    const auto sourceDirectory = root.path() / "source";

    const auto libraryDirectory = root.path() / "library";

    const auto raw = writeFile(sourceDirectory, "PICT0001.MRW", "raw contents");

    const auto jpeg = writeFile(sourceDirectory, "PICT0001.JPG", "jpeg contents");

    const auto thumbnail = writeFile(sourceDirectory, "PICT0001.THM", "thumbnail contents");

    Sha256FileHasher hasher;

    FileInspector inspector { hasher };

    SqliteCatalogRepository repository { SqliteDatabase::inMemory() };

    ImportService importer { inspector, repository };

    const ImportStorageOptions options { ImportStorageMode::CopyIntoLibrary, libraryDirectory };

    const GroupedImportResult result = importer.importGroup(raw, { jpeg, thumbnail }, options);

    EXPECT_TRUE(std::filesystem::exists(raw));

    EXPECT_TRUE(std::filesystem::exists(jpeg));

    EXPECT_TRUE(std::filesystem::exists(thumbnail));

    EXPECT_TRUE(std::filesystem::exists(libraryDirectory / "PICT0001.MRW"));

    EXPECT_TRUE(std::filesystem::exists(libraryDirectory / "PICT0001.JPG"));

    EXPECT_TRUE(std::filesystem::exists(libraryDirectory / "PICT0001.THM"));

    const auto assets = repository.findAssetsForPhoto(result.photoId);

    EXPECT_EQ(assets.size(), 3u);
}

TEST(ManagedCopyImportTests, BatchCopyImportsMultiplePhotos)
{
    TemporaryDirectory root;

    const auto sourceDirectory = root.path() / "source";

    const auto libraryDirectory = root.path() / "library";

    const auto first = writeFile(sourceDirectory, "IMG_0001.JPG", "first photograph");

    const auto second = writeFile(sourceDirectory, "IMG_0002.JPG", "second photograph");

    Sha256FileHasher hasher;

    FileInspector inspector { hasher };

    SqliteCatalogRepository repository { SqliteDatabase::inMemory() };

    ImportService importer { inspector, repository };

    ImportBatchPlanner planner;

    BatchImportService batchImporter { planner, importer };

    const ImportStorageOptions options { ImportStorageMode::CopyIntoLibrary, libraryDirectory };

    const BatchImportResult result = batchImporter.importPaths({ first, second }, options);

    EXPECT_EQ(result.imported.size(), 2u);

    EXPECT_TRUE(result.failures.empty());

    EXPECT_TRUE(result.duplicates.empty());

    EXPECT_TRUE(std::filesystem::exists(libraryDirectory / "IMG_0001.JPG"));

    EXPECT_TRUE(std::filesystem::exists(libraryDirectory / "IMG_0002.JPG"));

    // Copy means originals remain.
    EXPECT_TRUE(std::filesystem::exists(first));

    EXPECT_TRUE(std::filesystem::exists(second));
}
