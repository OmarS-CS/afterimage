#include <gtest/gtest.h>

#include "application/batch_import_service.hpp"
#include "application/import_service.hpp"
#include "core/file_hasher.hpp"
#include "core/uuid.hpp"
#include "persistence/sqlite_catalog_repository.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <iterator>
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
                / ("afterimage-move-import-" + Uuid::generate().toString());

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
        explicit FailingCatalogRepository(
            std::function<void()> beforeFailure = { }, std::function<void()> beforePlacement = { })
            : beforeFailure_ { std::move(beforeFailure) },
              beforePlacement_ { std::move(beforePlacement) }
        {
        }

        void addPhotoWithAssets(const Photo&, const std::vector<Asset>&) override
        {
            if (beforeFailure_) {
                beforeFailure_();
            }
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

        void beginManagedImport(const ManagedImportRecoveryRecord&) override
        {
            if (beforePlacement_)
                beforePlacement_();
        }

    private:
        const std::function<void()> beforeFailure_;
        const std::function<void()> beforePlacement_;
    };

    class MismatchedCopyHasher final : public FileHasher {
    public:
        MismatchedCopyHasher(const std::filesystem::path& destination,
            const std::filesystem::path& differentContents)
            : destination_ { destination }, differentContents_ { differentContents }
        {
        }

        FileHash hashFile(const std::filesystem::path& path) const override
        {
            return hasher_.hashFile(path == destination_ ? differentContents_ : path);
        }

    private:
        const std::filesystem::path destination_;
        const std::filesystem::path differentContents_;
        Sha256FileHasher hasher_;
    };

    class AfterCommitRepository final : public CatalogRepository {
    public:
        explicit AfterCommitRepository(std::function<void()> afterCommit,
            SqliteDatabase database = SqliteDatabase::inMemory(),
            std::function<void()> beforeImportWrite = { })
            : afterCommit_ { std::move(afterCommit) },
              beforeImportWrite_ { std::move(beforeImportWrite) },
              repository_ { std::move(database) }
        {
        }

        void addPhotoWithAssets(const Photo& photo, const std::vector<Asset>& assets) override
        {
            repository_.addPhotoWithAssets(photo, assets);

            if (afterCommit_) {
                afterCommit_();
            }
        }

        std::optional<CatalogDuplicate> addImportedPhotoWithAssets(
            const Photo& photo, const std::vector<Asset>& assets) override
        {
            if (beforeImportWrite_) {
                beforeImportWrite_();
            }
            auto duplicate = repository_.addImportedPhotoWithAssets(photo, assets);
            if (!duplicate && afterCommit_) {
                afterCommit_();
            }
            return duplicate;
        }

        std::vector<CatalogPhotoSummary> listPhotoSummaries(std::uint32_t,
            const std::optional<CatalogPhotoCursor>&, const CatalogPhotoFilter&) override
        {
            return { };
        }

        std::optional<Photo> findPhoto(const PhotoId& id) override
        {
            return repository_.findPhoto(id);
        }

        std::vector<Asset> findAssetsForPhoto(const PhotoId& id) override
        {
            return repository_.findAssetsForPhoto(id);
        }

        std::vector<Asset> findAssetsByContentHash(const FileHash& hash) override
        {
            return repository_.findAssetsByContentHash(hash);
        }

        void beginManagedImport(const ManagedImportRecoveryRecord& record) override
        {
            repository_.beginManagedImport(record);
        }

        void finishManagedImport(const PhotoId& id) override
        {
            repository_.finishManagedImport(id);
        }

    private:
        const std::function<void()> afterCommit_;
        const std::function<void()> beforeImportWrite_;
        SqliteCatalogRepository repository_;
    };

} // namespace

TEST(ManagedMoveImportTests, RejectsUnverifiedCompanionBeforeCatalogCommit)
{
    TemporaryDirectory root;
    const auto sourceDirectory = root.path() / "source";
    const auto library = root.path() / "library";
    const auto raw = writeFile(sourceDirectory, "capture.CR2", "RAW content");
    const auto jpeg = writeFile(sourceDirectory, "capture.JPG", "JPEG content");
    const auto rawCopy = library / raw.filename();
    const auto jpegCopy = library / jpeg.filename();
    const Sha256FileHasher hasher;
    const auto rawHash = hasher.hashFile(raw);
    const auto jpegHash = hasher.hashFile(jpeg);

    const MismatchedCopyHasher mismatchedHasher { jpegCopy, raw };
    const FileInspector inspector { mismatchedHasher };
    SqliteCatalogRepository repository { SqliteDatabase::inMemory() };
    const ImportService importer { inspector, repository };
    const ImportStorageOptions options { ImportStorageMode::MoveIntoLibrary, library };

    EXPECT_THROW((void)importer.importRawCompanionPair(raw, jpeg, options), std::runtime_error);
    ASSERT_TRUE(std::filesystem::exists(raw));
    ASSERT_TRUE(std::filesystem::exists(jpeg));
    EXPECT_EQ(hasher.hashFile(raw), rawHash);
    EXPECT_EQ(hasher.hashFile(jpeg), jpegHash);
    EXPECT_FALSE(std::filesystem::exists(rawCopy));
    EXPECT_FALSE(std::filesystem::exists(jpegCopy));
    EXPECT_TRUE(repository.findAssetsByContentHash(rawHash).empty());
    EXPECT_TRUE(repository.findAssetsByContentHash(jpegHash).empty());
}

TEST(ManagedMoveImportTests, ReportsCleanupFailuresThroughImportEntryPoints)
{
    const auto checkMove = [](const char* entryPoint, const auto& import) {
        SCOPED_TRACE(entryPoint);
        TemporaryDirectory root;
        const auto sourceDirectory = root.path() / "source";
        const auto library = root.path() / "library";
        const auto raw = writeFile(sourceDirectory, "capture.CR2", "RAW content");
        const auto jpeg = writeFile(sourceDirectory, "capture.JPG", "JPEG content");
        const Sha256FileHasher hasher;
        const FileInspector inspector { hasher };
        const auto originalHash = hasher.hashFile(raw);
        AfterCommitRepository repository { [&] {
            std::filesystem::remove(raw);
            writeFile(raw, "blocker.txt", "keep the replacement directory");
        } };
        const ImportService importer { inspector, repository };
        const ImportStorageOptions options { ImportStorageMode::MoveIntoLibrary, library };

        const auto result = import(importer, raw, jpeg, options);
        EXPECT_EQ(result.sourceCleanupFailures, std::vector<std::filesystem::path> { raw });
        EXPECT_TRUE(repository.findPhoto(result.photoId).has_value());
        EXPECT_TRUE(std::filesystem::is_directory(raw));
        const auto destination = library / raw.filename();
        ASSERT_TRUE(std::filesystem::exists(destination));
        EXPECT_EQ(hasher.hashFile(destination), originalHash);
    };

    checkMove(
        "single", [](const auto& importer, const auto& raw, const auto&, const auto& options) {
            return importer.importFile(raw, options);
        });
    checkMove(
        "paired", [](const auto& importer, const auto& raw, const auto& jpeg, const auto& options) {
            return importer.importRawCompanionPair(raw, jpeg, options);
        });
    checkMove("grouped",
        [](const auto& importer, const auto& raw, const auto& jpeg, const auto& options) {
            return importer.importGroup(raw, { jpeg }, options);
        });
    checkMove(
        "batch", [](const auto& importer, const auto& raw, const auto& jpeg, const auto& options) {
            const ImportBatchPlanner planner;
            const BatchImportService batch { planner, importer };
            const auto result = batch.importPaths({ raw, jpeg }, options);
            EXPECT_TRUE(result.failures.empty());
            EXPECT_EQ(result.imported.size(), 1u);
            return result.imported.at(0).result;
        });
}

TEST(ManagedMoveImportTests, MovesFileIntoLibrary)
{
    TemporaryDirectory root;

    const auto sourceDirectory = root.path() / "source";

    const auto libraryDirectory = root.path() / "library";

    const auto source = writeFile(sourceDirectory, "IMG_0001.JPG", "photograph contents");

    Sha256FileHasher hasher;

    FileInspector inspector { hasher };

    const FileFingerprint originalFingerprint = inspector.inspect(source);

    SqliteCatalogRepository repository { SqliteDatabase::inMemory() };

    ImportService importer { inspector, repository };

    const ImportStorageOptions options { ImportStorageMode::MoveIntoLibrary, libraryDirectory };

    const ImportResult result = importer.importFile(source, options);

    const std::filesystem::path destination
        = std::filesystem::absolute(libraryDirectory / "IMG_0001.JPG").lexically_normal();

    EXPECT_FALSE(std::filesystem::exists(source));

    EXPECT_TRUE(std::filesystem::exists(destination));

    EXPECT_TRUE(result.sourceCleanupFailures.empty());

    const auto assets = repository.findAssetsForPhoto(result.photoId);

    ASSERT_EQ(assets.size(), 1u);

    EXPECT_EQ(assets.front().path(), destination);

    EXPECT_EQ(assets.front().fingerprint().contentHash, originalFingerprint.contentHash);
}

TEST(ManagedMoveImportTests, RepositoryFailurePreservesOriginal)
{
    TemporaryDirectory root;

    const auto sourceDirectory = root.path() / "source";

    const auto libraryDirectory = root.path() / "library";

    const auto source = writeFile(sourceDirectory, "IMG_0001.JPG", "photograph");

    Sha256FileHasher hasher;

    FileInspector inspector { hasher };

    FailingCatalogRepository repository;

    ImportService importer { inspector, repository };

    const ImportStorageOptions options { ImportStorageMode::MoveIntoLibrary, libraryDirectory };

    EXPECT_THROW(static_cast<void>(importer.importFile(source, options)), std::runtime_error);

    // The original must never disappear if persistence
    // failed.
    EXPECT_TRUE(std::filesystem::exists(source));

    // The staged managed copy must be rolled back.
    EXPECT_FALSE(std::filesystem::exists(libraryDirectory / "IMG_0001.JPG"));
}

TEST(ManagedMoveImportTests, MovesRawAndCompanionsTogether)
{
    TemporaryDirectory root;

    const auto sourceDirectory = root.path() / "source";

    const auto libraryDirectory = root.path() / "library";

    const auto raw = writeFile(sourceDirectory, "PICT0001.MRW", "raw bytes");

    const auto jpeg = writeFile(sourceDirectory, "PICT0001.JPG", "jpeg bytes");

    const auto thumbnail = writeFile(sourceDirectory, "PICT0001.THM", "thumbnail bytes");

    Sha256FileHasher hasher;

    FileInspector inspector { hasher };

    SqliteCatalogRepository repository { SqliteDatabase::inMemory() };

    ImportService importer { inspector, repository };

    const ImportStorageOptions options { ImportStorageMode::MoveIntoLibrary, libraryDirectory };

    const GroupedImportResult result = importer.importGroup(raw, { jpeg, thumbnail }, options);

    EXPECT_FALSE(std::filesystem::exists(raw));

    EXPECT_FALSE(std::filesystem::exists(jpeg));

    EXPECT_FALSE(std::filesystem::exists(thumbnail));

    EXPECT_TRUE(std::filesystem::exists(libraryDirectory / "PICT0001.MRW"));

    EXPECT_TRUE(std::filesystem::exists(libraryDirectory / "PICT0001.JPG"));

    EXPECT_TRUE(std::filesystem::exists(libraryDirectory / "PICT0001.THM"));

    EXPECT_TRUE(result.sourceCleanupFailures.empty());

    const auto assets = repository.findAssetsForPhoto(result.photoId);

    EXPECT_EQ(assets.size(), 3u);
}

TEST(ManagedMoveImportTests, DestinationCollisionDoesNotTouchOriginal)
{
    TemporaryDirectory root;

    const auto sourceDirectory = root.path() / "source";

    const auto libraryDirectory = root.path() / "library";

    const auto source = writeFile(sourceDirectory, "IMG_0001.JPG", "new photograph");

    const auto destination = writeFile(libraryDirectory, "IMG_0001.JPG", "existing photograph");

    Sha256FileHasher hasher;

    FileInspector inspector { hasher };

    const FileFingerprint before = inspector.inspect(destination);

    SqliteCatalogRepository repository { SqliteDatabase::inMemory() };

    ImportService importer { inspector, repository };

    const ImportStorageOptions options { ImportStorageMode::MoveIntoLibrary, libraryDirectory };

    EXPECT_THROW(
        static_cast<void>(importer.importFile(source, options)), std::filesystem::filesystem_error);

    EXPECT_TRUE(std::filesystem::exists(source));

    const FileFingerprint after = inspector.inspect(destination);

    EXPECT_EQ(before, after);
}

TEST(ManagedMoveImportTests, ConcurrentMovesPublishOnlyOneFileAtASharedDestination)
{
    TemporaryDirectory root;
    const auto first = writeFile(root.path() / "first", "capture.JPG", "first photo");
    const auto second = writeFile(root.path() / "second", "capture.JPG", "second photo");
    const auto library = root.path() / "library";
    const ImportStorageOptions options { ImportStorageMode::MoveIntoLibrary, library };
    const Sha256FileHasher hasher;
    const auto firstHash = hasher.hashFile(first);
    const auto secondHash = hasher.hashFile(second);
    std::promise<void> start;
    const auto ready = start.get_future().share();

    const auto move = [&](const std::filesystem::path& source) {
        SqliteCatalogRepository repository { SqliteDatabase::inMemory() };
        const FileInspector inspector { hasher };
        const ImportService importer { inspector, repository };
        if (ready.wait_for(std::chrono::seconds { 5 }) != std::future_status::ready) {
            throw std::runtime_error("Timed out waiting to start concurrent imports.");
        }
        try {
            const auto result = importer.importFile(source, options);
            EXPECT_TRUE(result.sourceCleanupFailures.empty());
            EXPECT_TRUE(repository.findPhoto(result.photoId).has_value());
            EXPECT_TRUE(importer.inspectManagedImportRecovery().empty());
            return true;
        }
        catch (const std::filesystem::filesystem_error& error) {
            EXPECT_EQ(error.code(), std::errc::file_exists);
            EXPECT_TRUE(repository.findAssetsByContentHash(hasher.hashFile(source)).empty());
            return false;
        }
    };

    auto firstImport = std::async(std::launch::async, move, first);
    auto secondImport = std::async(std::launch::async, move, second);
    start.set_value();
    const bool firstWon = firstImport.get();
    const bool secondWon = secondImport.get();

    ASSERT_NE(firstWon, secondWon);
    EXPECT_EQ(hasher.hashFile(library / first.filename()), firstWon ? firstHash : secondHash);
    EXPECT_EQ(std::distance(std::filesystem::directory_iterator { library },
                  std::filesystem::directory_iterator { }),
        1);
    EXPECT_EQ(std::filesystem::exists(first), !firstWon);
    EXPECT_EQ(std::filesystem::exists(second), !secondWon);
    EXPECT_EQ(hasher.hashFile(firstWon ? second : first), firstWon ? secondHash : firstHash);
}

TEST(ManagedMoveImportTests, ConcurrentImportsRejectLateDuplicateCompanion)
{
    TemporaryDirectory root;
    const auto catalog = root.path() / "catalog.db";
    const auto library = root.path() / "library";
    const auto firstSource = root.path() / "first";
    const auto secondSource = root.path() / "second";
    const auto firstRaw = writeFile(firstSource, "first.CR2", "first RAW");
    const auto firstJpeg = writeFile(firstSource, "first.JPG", "shared JPEG");
    const auto secondRaw = writeFile(secondSource, "second.CR2", "second RAW");
    const auto secondJpeg = writeFile(secondSource, "second.JPG", "shared JPEG");
    const ImportStorageOptions options { ImportStorageMode::MoveIntoLibrary, library };
    const Sha256FileHasher hasher;
    const auto sharedHash = hasher.hashFile(firstJpeg);
    const auto firstRawHash = hasher.hashFile(firstRaw);
    const auto secondRawHash = hasher.hashFile(secondRaw);
    SqliteCatalogRepository catalogReader { SqliteDatabase { catalog } };
    std::promise<void> firstAtWrite;
    std::promise<void> secondAtWrite;
    std::promise<void> allowWrite;
    auto firstReady = firstAtWrite.get_future();
    auto secondReady = secondAtWrite.get_future();
    const auto writeGate = allowWrite.get_future().share();
    const auto timeout = std::chrono::seconds { 10 };

    const auto run = [&](const std::filesystem::path& raw, const std::filesystem::path& jpeg,
                         std::promise<void>& atWrite) {
        AfterCommitRepository repository { { }, SqliteDatabase { catalog },
            [&] {
                // Both imports must finish the early lookup and publish their files
                // before either enters the final database write.
                atWrite.set_value();
                if (writeGate.wait_for(timeout) != std::future_status::ready) {
                    throw std::runtime_error("Timed out waiting for the other import.");
                }
            } };
        const FileInspector inspector { hasher };
        const ImportService importer { inspector, repository };
        const ImportBatchPlanner planner;
        const BatchImportService batch { planner, importer };
        return batch.importPaths({ raw, jpeg }, options);
    };

    auto firstImport
        = std::async(std::launch::async, run, firstRaw, firstJpeg, std::ref(firstAtWrite));
    auto secondImport
        = std::async(std::launch::async, run, secondRaw, secondJpeg, std::ref(secondAtWrite));
    const bool bothAtWrite = firstReady.wait_for(timeout) == std::future_status::ready
        && secondReady.wait_for(timeout) == std::future_status::ready;
    allowWrite.set_value();
    ASSERT_TRUE(bothAtWrite);

    const auto first = firstImport.get();
    const auto second = secondImport.get();
    EXPECT_TRUE(first.failures.empty());
    EXPECT_TRUE(second.failures.empty());
    ASSERT_EQ(first.imported.size() + second.imported.size(), 1u);
    ASSERT_EQ(first.duplicates.size() + second.duplicates.size(), 1u);
    const bool firstWon = !first.imported.empty();
    const auto& winner = firstWon ? first : second;
    const auto& loser = firstWon ? second : first;
    ASSERT_EQ(loser.duplicates.size(), 1u);
    const auto& imported = winner.imported.front().result;
    ASSERT_EQ(imported.companionAssetIds.size(), 1u);
    EXPECT_EQ(loser.duplicates.front().existingPhotoId, imported.photoId);
    EXPECT_EQ(loser.duplicates.front().existingAssetId, imported.companionAssetIds.front());

    const auto& winnerRaw = firstWon ? firstRaw : secondRaw;
    const auto& winnerJpeg = firstWon ? firstJpeg : secondJpeg;
    const auto& loserRaw = firstWon ? secondRaw : firstRaw;
    const auto& loserJpeg = firstWon ? secondJpeg : firstJpeg;
    EXPECT_FALSE(std::filesystem::exists(winnerRaw));
    EXPECT_FALSE(std::filesystem::exists(winnerJpeg));
    EXPECT_TRUE(std::filesystem::exists(loserRaw));
    EXPECT_TRUE(std::filesystem::exists(loserJpeg));
    EXPECT_TRUE(std::filesystem::exists(library / winnerRaw.filename()));
    EXPECT_TRUE(std::filesystem::exists(library / winnerJpeg.filename()));
    EXPECT_FALSE(std::filesystem::exists(library / loserRaw.filename()));
    EXPECT_FALSE(std::filesystem::exists(library / loserJpeg.filename()));
    EXPECT_EQ(catalogReader.findAssetsByContentHash(sharedHash).size(), 1u);
    EXPECT_TRUE(
        catalogReader.findAssetsByContentHash(firstWon ? secondRawHash : firstRawHash).empty());
    const auto pending = catalogReader.pendingManagedImports();
    ASSERT_EQ(pending.size(), 1u);
    EXPECT_FALSE(pending.front().catalogCommitted);
    EXPECT_FALSE(catalogReader.findPhoto(pending.front().photoId).has_value());
}

TEST(ManagedMoveImportTests, RollbackPreservesReplacementAndRemovesOwnedCompanion)
{
    TemporaryDirectory root;
    const auto source = root.path() / "source";
    const auto library = root.path() / "library";
    const auto raw = writeFile(source, "capture.CR2", "RAW content");
    const auto jpeg = writeFile(source, "capture.JPG", "JPEG content");
    const auto destination = library / raw.filename();
    const auto relocated = library / "relocated.CR2";
    const Sha256FileHasher hasher;
    const FileInspector inspector { hasher };
    FailingCatalogRepository repository { [&] {
        std::filesystem::rename(destination, relocated);
        writeFile(library, "capture.CR2", "replacement");
    } };
    const ImportService importer { inspector, repository };
    const ImportStorageOptions options { ImportStorageMode::MoveIntoLibrary, library };

    EXPECT_THROW((void)importer.importRawCompanionPair(raw, jpeg, options), std::runtime_error);

    ASSERT_TRUE(std::filesystem::exists(destination));
    EXPECT_NE(hasher.hashFile(destination), hasher.hashFile(raw));
    EXPECT_EQ(hasher.hashFile(relocated), hasher.hashFile(raw));
    EXPECT_FALSE(std::filesystem::exists(library / jpeg.filename()));
    EXPECT_TRUE(std::filesystem::exists(jpeg));
}

TEST(ManagedMoveImportTests, DestinationReplacementDuringCommitKeepsOriginal)
{
    TemporaryDirectory root;
    const auto source = writeFile(root.path() / "source", "capture.JPG", "photo");
    const auto library = root.path() / "library";
    const auto destination = library / source.filename();
    const Sha256FileHasher hasher;
    const FileInspector inspector { hasher };
    AfterCommitRepository repository { [&] {
        std::filesystem::rename(destination, library / "relocated.JPG");
        writeFile(library, "capture.JPG", "replacement");
    } };
    const ImportService importer { inspector, repository };
    const ImportStorageOptions options { ImportStorageMode::MoveIntoLibrary, library };

    const auto result = importer.importFile(source, options);

    EXPECT_EQ(result.sourceCleanupFailures, std::vector<std::filesystem::path> { source });
    EXPECT_TRUE(repository.findPhoto(result.photoId).has_value());
    ASSERT_TRUE(std::filesystem::exists(source));
    EXPECT_NE(hasher.hashFile(destination), hasher.hashFile(source));
}

TEST(ManagedMoveImportTests, RecoveryReportsInterruptedPlacementAfterReopeningCatalog)
{
    TemporaryDirectory root;
    const auto databasePath = root.path() / "catalog.db";
    const auto library = root.path() / "library";
    const auto source = writeFile(root.path() / "source", "capture.JPG", "original");
    const auto id = PhotoId::generate();
    const auto staging = library / (".afterimage-import-" + id.toString()) / "copy";
    const auto destination = library / source.filename();
    const auto rollback = library / ".afterimage-rollback" / source.filename();

    {
        SqliteCatalogRepository repository { SqliteDatabase { databasePath } };
        repository.beginManagedImport(
            { id, staging, true, false, { { source, destination, { }, rollback } } });
        // Model the filesystem left behind when a process stops mid-import.
        writeFile(staging.parent_path(), "copy", "unfinished copy");
        writeFile(library, "capture.JPG", "file requiring ownership review");
        writeFile(rollback.parent_path(), "capture.JPG", "file needing recovery");
    }

    SqliteCatalogRepository repository { SqliteDatabase { databasePath } };
    const Sha256FileHasher hasher;
    const FileInspector inspector { hasher };
    const ImportService importer { inspector, repository };
    const auto report = importer.inspectManagedImportRecovery();
    ASSERT_EQ(report.size(), 1u);
    EXPECT_EQ(report.front().record.photoId, id);
    EXPECT_FALSE(report.front().record.catalogCommitted);
    EXPECT_TRUE(report.front().record.moveSources);
    EXPECT_EQ(report.front().record.stagingFile, staging);
    EXPECT_EQ(report.front().stagingFile, RecoveryPathState::Present);
    ASSERT_EQ(report.front().files.size(), 1u);
    EXPECT_EQ(report.front().files.front().source, RecoveryPathState::Present);
    EXPECT_EQ(report.front().files.front().destination, RecoveryPathState::Present);
    EXPECT_EQ(report.front().files.front().sourceRecovery, RecoveryPathState::NotApplicable);
    EXPECT_EQ(report.front().files.front().destinationRecovery, RecoveryPathState::Present);
    EXPECT_EQ(report.front().record.files.front().destinationRecovery, rollback);

    importer.acknowledgeManagedImportRecovery(id);
    EXPECT_TRUE(importer.inspectManagedImportRecovery().empty());
    EXPECT_TRUE(std::filesystem::exists(source));
    EXPECT_TRUE(std::filesystem::exists(destination));
    EXPECT_TRUE(std::filesystem::exists(staging));
    EXPECT_TRUE(std::filesystem::exists(rollback));
}

TEST(ManagedMoveImportTests, RecoveryDistinguishesCommittedMoveFromUncommittedPlacement)
{
    TemporaryDirectory root;
    const auto databasePath = root.path() / "catalog.db";
    const auto library = root.path() / "library";
    const auto source = writeFile(root.path() / "source", "capture.JPG", "original");
    const auto destination = library / source.filename();
    const Sha256FileHasher hasher;
    const FileInspector inspector { hasher };
    const ImportStorageOptions options { ImportStorageMode::MoveIntoLibrary, library };

    const auto result = [&] {
        AfterCommitRepository repository { [&] {
                                              std::filesystem::remove(source);
                                              writeFile(source, "blocker.txt",
                                                  "keep replacement directory");
                                          },
            SqliteDatabase { databasePath } };
        const ImportService importer { inspector, repository };
        return importer.importFile(source, options);
    }();

    SqliteCatalogRepository repository { SqliteDatabase { databasePath } };
    const ImportService importer { inspector, repository };
    const auto report = importer.inspectManagedImportRecovery();
    ASSERT_EQ(report.size(), 1u);
    EXPECT_EQ(report.front().record.photoId, result.photoId);
    EXPECT_TRUE(report.front().record.catalogCommitted);
    EXPECT_TRUE(repository.findPhoto(result.photoId).has_value());
    EXPECT_EQ(report.front().stagingFile, RecoveryPathState::Missing);
    ASSERT_EQ(report.front().files.size(), 1u);
    EXPECT_EQ(report.front().record.files.front().source, source);
    EXPECT_EQ(report.front().record.files.front().destination, destination);
    EXPECT_EQ(report.front().files.front().source, RecoveryPathState::Present);
    EXPECT_EQ(report.front().files.front().destination, RecoveryPathState::Present);
    EXPECT_EQ(result.sourceCleanupFailures, std::vector<std::filesystem::path> { source });
    EXPECT_TRUE(std::filesystem::is_directory(source));
    EXPECT_TRUE(std::filesystem::exists(destination));
}

TEST(ManagedMoveImportTests, PreservesChangedAndReplacedSourcesAfterCommit)
{
    TemporaryDirectory root;
    const auto source = root.path() / "source";
    const auto library = root.path() / "library";
    const auto raw = writeFile(source, "capture.CR2", "RAW content");
    const auto jpeg = writeFile(source, "capture.JPG", "JPEG content");
    const auto thumbnail = writeFile(source, "capture.THM", "thumbnail");
    const auto originalJpeg = source / "original-jpeg.bak";

    const Sha256FileHasher hasher;
    const FileInspector inspector { hasher };
    const auto rawHash = hasher.hashFile(raw);
    const auto jpegFingerprint = inspector.inspect(jpeg);
    const auto rawTime = std::filesystem::last_write_time(raw);
    const auto jpegTime = std::filesystem::last_write_time(jpeg);
    AfterCommitRepository repository { [&] {
        writeFile(source, "capture.CR2", "RAW changed");
        std::filesystem::last_write_time(raw, rawTime);

        // Keep the old file alive so the identical replacement has a
        // different file identity even though its fingerprint matches.
        std::filesystem::rename(jpeg, originalJpeg);
        writeFile(source, "capture.JPG", "JPEG content");
        std::filesystem::last_write_time(jpeg, jpegTime);
    } };
    const ImportService importer { inspector, repository };
    const ImportStorageOptions options { ImportStorageMode::MoveIntoLibrary, library };

    const auto result = importer.importGroup(raw, { jpeg, thumbnail }, options);

    const std::vector<std::filesystem::path> retainedPaths { raw, jpeg };
    EXPECT_EQ(result.sourceCleanupFailures, retainedPaths);
    ASSERT_TRUE(std::filesystem::exists(raw));
    EXPECT_NE(hasher.hashFile(raw), rawHash);
    ASSERT_TRUE(std::filesystem::exists(jpeg));
    EXPECT_EQ(inspector.inspect(jpeg), jpegFingerprint);
    EXPECT_TRUE(std::filesystem::exists(originalJpeg));
    EXPECT_FALSE(std::filesystem::exists(thumbnail));
    EXPECT_EQ(hasher.hashFile(library / raw.filename()), rawHash);
    EXPECT_EQ(hasher.hashFile(library / jpeg.filename()), jpegFingerprint.contentHash);
    EXPECT_TRUE(std::filesystem::exists(library / thumbnail.filename()));
    EXPECT_EQ(repository.findAssetsForPhoto(result.photoId).size(), 3u);
}

TEST(SidecarIngestion, RollsBackImagesAndXmpOnVerificationPublicationOrCatalogFailure)
{
    for (const auto failure : { 0, 1, 2 }) {
        TemporaryDirectory root;
        const auto source = writeFile(root.path() / "source", "photo.NEF", "RAW source");
        const auto sidecar = writeFile(source.parent_path(), "photo.xmp", "XMP source");
        const auto other = writeFile(source.parent_path(), "other.txt", "different bytes");
        const auto destination = root.path() / "managed";
        const auto finalSidecar = destination / sidecar.filename();
        Sha256FileHasher sha;
        MismatchedCopyHasher mismatch(finalSidecar, other);
        const FileHasher& hasher = failure == 0 ? static_cast<const FileHasher&>(mismatch) : sha;
        const FileInspector inspector(hasher);
        bool reachedCatalog = false;
        FailingCatalogRepository catalog(
            [&] {
                reachedCatalog = true;
                EXPECT_EQ(sha.hashFile(finalSidecar), sha.hashFile(sidecar));
                EXPECT_TRUE(std::filesystem::exists(source));
            },
            [&] {
                if (failure == 1)
                    (void)writeFile(destination, "photo.xmp", "late external file");
            });
        const ImportService importer(inspector, catalog);
        EXPECT_THROW((void)importer.importGroup(
                         source, { }, { ImportStorageMode::MoveIntoLibrary, destination }),
            std::runtime_error);
        EXPECT_EQ(reachedCatalog, failure == 2);
        EXPECT_FALSE(std::filesystem::exists(destination / source.filename()));
        EXPECT_EQ(std::filesystem::exists(finalSidecar), failure == 1);
        if (failure == 1)
            EXPECT_EQ(sha.hashFile(finalSidecar), hashBytes("late external file", 18));
        EXPECT_EQ(sha.hashFile(source), hashBytes("RAW source", 10));
        EXPECT_EQ(sha.hashFile(sidecar), hashBytes("XMP source", 10));
    }
}

TEST(SidecarIngestion, ReportsSidecarCleanupFailureAfterSuccessfulCatalogCommit)
{
    TemporaryDirectory root;
    const auto source = writeFile(root.path() / "source", "photo.NEF", "RAW source");
    const auto sidecar = writeFile(source.parent_path(), "photo.xmp", "XMP source");
    const auto destination = root.path() / "managed";
    Sha256FileHasher sha;
    const FileInspector inspector(sha);
    AfterCommitRepository catalog([&] {
        EXPECT_TRUE(std::filesystem::exists(source));
        EXPECT_EQ(sha.hashFile(destination / sidecar.filename()), sha.hashFile(sidecar));
        (void)writeFile(source.parent_path(), "photo.xmp", "changed after catalog commit");
    });
    const ImportService importer(inspector, catalog);
    const auto result
        = importer.importGroup(source, { }, { ImportStorageMode::MoveIntoLibrary, destination });
    EXPECT_TRUE(catalog.findPhoto(result.photoId));
    EXPECT_FALSE(std::filesystem::exists(source));
    EXPECT_TRUE(std::filesystem::exists(sidecar));
    EXPECT_EQ(sha.hashFile(destination / sidecar.filename()), hashBytes("XMP source", 10));
    ASSERT_EQ(result.sidecarCleanupFailures.size(), 1u);
    EXPECT_EQ(result.sourceCleanupFailures.at(result.sidecarCleanupFailures.front().sourceIndex)
                  .filename(),
        "photo.xmp");
    EXPECT_EQ(result.sidecarCleanupFailures.front().owner, source);
    EXPECT_STRNE(result.sidecarCleanupFailures.front().reason, "");
}
