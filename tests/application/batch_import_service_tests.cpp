#include <gtest/gtest.h>

#include "application/batch_import_service.hpp"
#include "application/import_batch_planner.hpp"
#include "application/import_service.hpp"
#include "core/file_hasher.hpp"
#include "core/uuid.hpp"
#include "persistence/sqlite_catalog_repository.hpp"

#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace afterimage;

namespace {

    class TemporaryFile final {
    public:
        TemporaryFile(
            const std::string& contents, const std::string& extension, const std::string& stem)
        {
            path_ = std::filesystem::temp_directory_path() / ("afterimage-batch-" + stem + extension);

            std::ofstream file { path_, std::ios::binary };

            if (!file) {
                throw std::runtime_error("Failed to create temporary "
                                         "batch import file.");
            }

            file.write(contents.data(), static_cast<std::streamsize>(contents.size()));

            if (!file) {
                throw std::runtime_error("Failed to write temporary "
                                         "batch import file.");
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

    std::string uniqueStem(const std::string& prefix)
    {
        return prefix + "-" + Uuid::generate().toString();
    }

} // namespace

TEST(BatchImportServiceTests, StopsBetweenGroupsAndAllowsResumingThePlan)
{
    Sha256FileHasher hasher;
    FileInspector inspector { hasher };
    SqliteCatalogRepository repository { SqliteDatabase::inMemory() };
    ImportService importer { inspector, repository };
    ImportBatchPlanner planner;
    BatchImportService batch { planner, importer };
    TemporaryFile first { "first original bytes", ".jpg", uniqueStem("cancel-first") };
    TemporaryFile second { "second original bytes", ".jpg", uniqueStem("cancel-second") };
    const ImportBatchPlan plan { { { first.path(), { } }, { second.path(), { } } }, { }, { } };
    std::vector<std::size_t> progress;
    const BatchImportControl control { [&] { return !progress.empty(); },
        [&](std::size_t completed) { progress.push_back(completed); } };
    const auto result = batch.importPlan(plan, { }, control);
    ASSERT_EQ(result.imported.size(), 1u);
    EXPECT_EQ(result.imported[0].plannedImport.primaryPath, first.path());
    EXPECT_EQ(progress, std::vector<std::size_t> { 1 });
    ASSERT_EQ(result.unprocessed.size(), 1u);
    EXPECT_EQ(result.unprocessed[0].primaryPath, second.path());
    EXPECT_EQ(repository.listPhotoSummaries(10, std::nullopt).size(), 1u);

    const auto retry = batch.importPlan({ result.unprocessed, { }, { } }, { });
    EXPECT_EQ(retry.imported.size(), 1u);
    EXPECT_EQ(repository.listPhotoSummaries(10, std::nullopt).size(), 2u);
    EXPECT_TRUE(std::filesystem::exists(first.path()));
    EXPECT_TRUE(std::filesystem::exists(second.path()));
}

TEST(BatchImportServiceTests, ImportsMixedBatch)
{
    const std::string mrwStem = uniqueStem("mrw");

    const std::string cr3Stem = uniqueStem("cr3");

    const std::string nefStem = uniqueStem("nef");

    const std::string jpegStem = uniqueStem("jpeg");

    const std::string ignoredStem = uniqueStem("ignored");

    TemporaryFile mrw { "mrw raw bytes", ".MRW", mrwStem };

    TemporaryFile thm { "mrw thumbnail bytes", ".THM", mrwStem };

    TemporaryFile cr3 { "canon raw bytes", ".CR3", cr3Stem };

    TemporaryFile cr3Jpeg { "canon jpeg bytes", ".JPG", cr3Stem };

    TemporaryFile nef { "nikon raw bytes", ".NEF", nefStem };

    TemporaryFile jpeg { "standalone jpeg bytes", ".JPG", jpegStem };

    TemporaryFile ignored { "this is not a photo", ".txt", ignoredStem };

    Sha256FileHasher hasher;

    FileInspector inspector { hasher };

    SqliteCatalogRepository repository { SqliteDatabase::inMemory() };

    ImportService importer { inspector, repository };

    ImportBatchPlanner planner;

    BatchImportService batchImporter { planner, importer };

    const BatchImportResult result = batchImporter.importPaths({ mrw.path(), thm.path(),

        cr3.path(), cr3Jpeg.path(),

        nef.path(), jpeg.path(),

        ignored.path() });

    EXPECT_EQ(result.imported.size(), 4u);

    EXPECT_TRUE(result.duplicates.empty());

    EXPECT_TRUE(result.failures.empty());

    EXPECT_TRUE(result.ambiguousPaths.empty());

    ASSERT_EQ(result.ignoredPaths.size(), 1u);

    EXPECT_EQ(result.ignoredPaths.front(), ignored.path());

    std::size_t assetCount = 0;

    for (const BatchImportedPhoto& imported : result.imported) {
        const auto photo = repository.findPhoto(imported.result.photoId);

        ASSERT_TRUE(photo.has_value());

        assetCount += repository.findAssetsForPhoto(imported.result.photoId).size();
    }

    // MRW + THM = 2
    // CR3 + JPG = 2
    // NEF       = 1
    // JPG       = 1
    EXPECT_EQ(assetCount, 6u);
}

TEST(BatchImportServiceTests, ImportsRawWithMultipleCompanions)
{
    const std::string stem = uniqueStem("multi-companion");

    TemporaryFile raw { "raw image bytes", ".MRW", stem };

    TemporaryFile jpeg { "full jpeg preview bytes", ".JPG", stem };

    TemporaryFile thumbnail { "small thumbnail bytes", ".THM", stem };

    Sha256FileHasher hasher;

    FileInspector inspector { hasher };

    SqliteCatalogRepository repository { SqliteDatabase::inMemory() };

    ImportService importer { inspector, repository };

    ImportBatchPlanner planner;

    BatchImportService batchImporter { planner, importer };

    const BatchImportResult result
        = batchImporter.importPaths({ raw.path(), jpeg.path(), thumbnail.path() });

    ASSERT_EQ(result.imported.size(), 1u);

    EXPECT_TRUE(result.failures.empty());

    EXPECT_TRUE(result.duplicates.empty());

    const GroupedImportResult& imported = result.imported.front().result;

    EXPECT_EQ(imported.companionAssetIds.size(), 2u);

    const auto assets = repository.findAssetsForPhoto(imported.photoId);

    ASSERT_EQ(assets.size(), 3u);

    EXPECT_EQ(assets[0].role(), AssetRole::Primary);

    EXPECT_EQ(assets[1].role(), AssetRole::Companion);

    EXPECT_EQ(assets[2].role(), AssetRole::Companion);
}

TEST(BatchImportServiceTests, DuplicateDoesNotAbortRestOfBatch)
{
    const std::string duplicateStem = uniqueStem("duplicate");

    const std::string newStem = uniqueStem("new");

    TemporaryFile duplicate { "already imported image", ".JPG", duplicateStem };

    TemporaryFile newFile { "brand new image", ".JPG", newStem };

    Sha256FileHasher hasher;

    FileInspector inspector { hasher };

    SqliteCatalogRepository repository { SqliteDatabase::inMemory() };

    ImportService importer { inspector, repository };

    const ImportResult existing = importer.importFile(duplicate.path());

    ImportBatchPlanner planner;

    BatchImportService batchImporter { planner, importer };

    const BatchImportResult result
        = batchImporter.importPaths({ duplicate.path(), newFile.path() });

    ASSERT_EQ(result.imported.size(), 1u);

    ASSERT_EQ(result.duplicates.size(), 1u);

    EXPECT_TRUE(result.failures.empty());

    EXPECT_EQ(result.duplicates.front().existingPhotoId, existing.photoId);

    EXPECT_EQ(result.duplicates.front().existingAssetId, existing.assetId);

    const auto newlyImportedPhoto = repository.findPhoto(result.imported.front().result.photoId);

    EXPECT_TRUE(newlyImportedPhoto.has_value());
}

TEST(BatchImportServiceTests, MissingFileDoesNotAbortRestOfBatch)
{
    const std::string realStem = uniqueStem("real");

    TemporaryFile realFile { "existing jpeg", ".JPG", realStem };

    const std::filesystem::path missing = std::filesystem::temp_directory_path()
        / ("afterimage-batch-missing-" + Uuid::generate().toString() + ".JPG");

    Sha256FileHasher hasher;

    FileInspector inspector { hasher };

    SqliteCatalogRepository repository { SqliteDatabase::inMemory() };

    ImportService importer { inspector, repository };

    ImportBatchPlanner planner;

    BatchImportService batchImporter { planner, importer };

    const BatchImportResult result = batchImporter.importPaths({ missing, realFile.path() });

    EXPECT_EQ(result.imported.size(), 1u);

    EXPECT_EQ(result.failures.size(), 1u);

    EXPECT_TRUE(result.duplicates.empty());

    EXPECT_EQ(result.failures.front().plannedImport.primaryPath, missing);
}

TEST(BatchImportServiceTests, AmbiguousGroupIsReportedAndNotImported)
{
    const std::string ambiguousStem = uniqueStem("ambiguous");

    const std::string validStem = uniqueStem("valid");

    // These paths intentionally do not need to exist:
    // the planner should refuse to execute this group.
    const std::filesystem::path firstRaw
        = std::filesystem::temp_directory_path() / ("afterimage-batch-" + ambiguousStem + ".CR2");

    const std::filesystem::path secondRaw
        = std::filesystem::temp_directory_path() / ("afterimage-batch-" + ambiguousStem + ".NEF");

    const std::filesystem::path companion
        = std::filesystem::temp_directory_path() / ("afterimage-batch-" + ambiguousStem + ".JPG");

    TemporaryFile valid { "valid standalone jpeg", ".JPG", validStem };

    Sha256FileHasher hasher;

    FileInspector inspector { hasher };

    SqliteCatalogRepository repository { SqliteDatabase::inMemory() };

    ImportService importer { inspector, repository };

    ImportBatchPlanner planner;

    BatchImportService batchImporter { planner, importer };

    const BatchImportResult result
        = batchImporter.importPaths({ firstRaw, secondRaw, companion, valid.path() });

    EXPECT_EQ(result.imported.size(), 1u);

    EXPECT_TRUE(result.failures.empty());

    EXPECT_TRUE(result.duplicates.empty());

    EXPECT_EQ(result.ambiguousPaths.size(), 3u);
}
