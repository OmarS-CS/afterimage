#include "import_service.hpp"
#include "move_source_cleanup.hpp"

#include "core/asset.hpp"
#include "core/photo.hpp"
#include "core/photo_file_type.hpp"

#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace darkroom {

    namespace {

        void throwIfDuplicate(CatalogRepository& repository, const FileHash& hash)
        {
            if (const auto match = repository.findDuplicateByContentHash(hash)) {
                throw DuplicateImportError { match->photoId, match->assetId };
            }
        }

        std::filesystem::path normalizeImportPath(const std::filesystem::path& path)
        {
            return std::filesystem::absolute(path).lexically_normal();
        }

        void verifyPlacedFile(const FileFingerprint& source, const FileFingerprint& placed)
        {
            if (source.sizeBytes != placed.sizeBytes || source.contentHash != placed.contentHash) {
                throw std::runtime_error("Copied import file failed "
                                         "content verification.");
            }
        }

        ManagedImportRecoveryRecord makeRecoveryRecord(const PhotoId& photoId,
            const std::filesystem::path& primary,
            const std::vector<std::filesystem::path>& companions,
            const ImportStorageOptions& options)
        {
            if (options.destinationDirectory.empty()) {
                throw std::invalid_argument("Managed import requires a destination directory.");
            }
            const auto library = normalizeImportPath(options.destinationDirectory);
            const auto id = photoId.toString();
            ManagedImportRecoveryRecord record { photoId,
                library / (".darkroom-import-" + id) / "copy",
                options.mode == ImportStorageMode::MoveIntoLibrary, false, { } };
            record.files.reserve(1u + companions.size());
            const auto addFile = [&](const auto& source) {
                const auto name = source.filename();
                if (name.empty()) {
                    throw std::invalid_argument("Import source has no filename.");
                }
                ManagedImportRecoveryFile file { source, library / name, { }, { } };
#ifdef __linux__
                const auto suffix = id + "-" + std::to_string(record.files.size());
                if (record.moveSources) {
                    file.sourceRecovery
                        = source.parent_path() / (".darkroom-move-" + suffix) / name;
                }
                file.destinationRecovery = library / (".darkroom-rollback-" + suffix) / name;
#endif
                record.files.push_back(std::move(file));
            };
            addFile(primary);
            for (const auto& source : companions) {
                addFile(source);
            }
            return record;
        }

        RecoveryPathState probeRecoveryPath(const std::filesystem::path& path)
        {
            if (path.empty()) {
                return RecoveryPathState::NotApplicable;
            }
            std::error_code error;
            const auto status = std::filesystem::symlink_status(path, error);
            if (status.type() == std::filesystem::file_type::not_found) {
                return RecoveryPathState::Missing;
            }
            return error ? RecoveryPathState::Unavailable : RecoveryPathState::Present;
        }

    } // namespace

    DuplicateImportError::DuplicateImportError(PhotoId existingPhotoId, AssetId existingAssetId)
        : std::runtime_error { "File content is already present "
                               "in the catalog." },
          existingPhotoId_ { std::move(existingPhotoId) },
          existingAssetId_ { std::move(existingAssetId) }
    {
    }

    const PhotoId& DuplicateImportError::existingPhotoId() const noexcept
    {
        return existingPhotoId_;
    }

    const AssetId& DuplicateImportError::existingAssetId() const noexcept
    {
        return existingAssetId_;
    }

    ImportService::ImportService(
        const FileInspector& inspector, CatalogRepository& repository) noexcept
        : inspector_ { inspector }, repository_ { repository }
    {
    }

    ImportResult ImportService::importFile(const std::filesystem::path& path) const
    {
        return importFile(path, ImportStorageOptions { });
    }

    ImportResult ImportService::importFile(
        const std::filesystem::path& path, const ImportStorageOptions& storageOptions) const
    {
        GroupedImportResult result = importGroup(path, { }, storageOptions);

        return ImportResult { result.photoId, result.primaryAssetId,
            std::move(result.sourceCleanupFailures) };
    }

    PairedImportResult ImportService::importRawCompanionPair(
        const std::filesystem::path& rawPath, const std::filesystem::path& companionPath) const
    {
        return importRawCompanionPair(rawPath, companionPath, ImportStorageOptions { });
    }

    PairedImportResult ImportService::importRawCompanionPair(const std::filesystem::path& rawPath,
        const std::filesystem::path& companionPath,
        const ImportStorageOptions& storageOptions) const
    {
        GroupedImportResult result = importGroup(rawPath, { companionPath }, storageOptions);

        if (result.companionAssetIds.size() != 1u) {
            throw std::logic_error("Paired import did not produce "
                                   "exactly one companion asset.");
        }

        return PairedImportResult { result.photoId, result.primaryAssetId,
            result.companionAssetIds.front(), std::move(result.sourceCleanupFailures) };
    }

    GroupedImportResult ImportService::importGroup(const std::filesystem::path& primaryPath,
        const std::vector<std::filesystem::path>& companionPaths) const
    {
        return importGroup(primaryPath, companionPaths, ImportStorageOptions { });
    }

    GroupedImportResult ImportService::importGroup(const std::filesystem::path& primaryPath,
        const std::vector<std::filesystem::path>& companionPaths,
        const ImportStorageOptions& storageOptions) const
    {
        if (primaryPath.empty()) {
            throw std::invalid_argument("Primary import path must not be empty.");
        }

        std::filesystem::path normalizedPrimary = normalizeImportPath(primaryPath);

        std::vector<std::filesystem::path> normalizedCompanions;

        normalizedCompanions.reserve(companionPaths.size());

        std::set<std::filesystem::path> uniquePaths;

        uniquePaths.insert(normalizedPrimary);

        for (const auto& companionPath : companionPaths) {
            if (companionPath.empty()) {
                throw std::invalid_argument("Companion import path must "
                                            "not be empty.");
            }

            const std::filesystem::path normalized = normalizeImportPath(companionPath);

            if (!uniquePaths.insert(normalized).second) {
                throw std::invalid_argument("Import group contains the same "
                                            "path more than once.");
            }

            normalizedCompanions.push_back(normalized);
        }

        if (!normalizedCompanions.empty()) {

            if (classifyPhotoFile(normalizedPrimary) != PhotoFileType::Raw) {
                throw std::invalid_argument("Only a RAW file may have "
                                            "companion assets.");
            }

            for (const auto& companionPath : normalizedCompanions) {
                if (!isRawCompanionPair(normalizedPrimary, companionPath)) {
                    throw std::invalid_argument("Companion file does not "
                                                "belong to the primary RAW file.");
                }
            }
        }

        const bool moveIntoLibrary = storageOptions.mode == ImportStorageMode::MoveIntoLibrary;
        std::optional<MoveSourceState> primaryMoveState;
        std::vector<std::optional<MoveSourceState>> companionMoveStates;
        std::vector<std::filesystem::path> sourceCleanupFailures;
        if (moveIntoLibrary) {
            primaryMoveState = readMoveSourceState(normalizedPrimary);
            companionMoveStates.reserve(normalizedCompanions.size());
            for (const auto& path : normalizedCompanions) {
                companionMoveStates.push_back(readMoveSourceState(path));
            }
            sourceCleanupFailures.reserve(1u + normalizedCompanions.size());
        }

        // Inspect originals before performing any copy.
        const FileFingerprint primaryFingerprint = inspector_.inspect(normalizedPrimary);

        std::vector<FileFingerprint> companionFingerprints;

        companionFingerprints.reserve(normalizedCompanions.size());

        for (const auto& companionPath : normalizedCompanions) {
            companionFingerprints.push_back(inspector_.inspect(companionPath));
        }

        // Reject catalog duplicates before copying anything.
        throwIfDuplicate(repository_, primaryFingerprint.contentHash);

        for (const auto& fingerprint : companionFingerprints) {
            throwIfDuplicate(repository_, fingerprint.contentHash);
        }

        // Existing catalog matches take precedence over duplicates inside this group.
        std::set<std::pair<HashAlgorithm, FileHash::Digest>> companionHashes;
        for (const auto& fingerprint : companionFingerprints) {
            const auto& hash = fingerprint.contentHash;
            if (hash == primaryFingerprint.contentHash) {
                throw std::invalid_argument("Primary and companion files "
                                            "contain identical content.");
            }

            if (!companionHashes.emplace(hash.algorithm(), hash.digest()).second) {
                throw std::invalid_argument("Import group contains duplicate companion content.");
            }
        }

        const PhotoId photoId = PhotoId::generate();
        std::optional<ManagedImportRecoveryRecord> recovery;
        if (moveIntoLibrary || storageOptions.mode == ImportStorageMode::CopyIntoLibrary) {
            recovery = makeRecoveryRecord(
                photoId, normalizedPrimary, normalizedCompanions, storageOptions);
            repository_.beginManagedImport(*recovery);
        }

        // Stage managed copies under rollback protection until
        // verification and catalog persistence both succeed.
        PreparedImportFiles prepared = filePlacer_.prepare(normalizedPrimary, normalizedCompanions,
            storageOptions, recovery ? &*recovery : nullptr);

        FileFingerprint storedPrimaryFingerprint = primaryFingerprint;

        std::vector<FileFingerprint> storedCompanionFingerprints = companionFingerprints;

        if (storageOptions.mode == ImportStorageMode::CopyIntoLibrary || moveIntoLibrary) {
            storedPrimaryFingerprint = inspector_.inspect(prepared.primaryPath());

            verifyPlacedFile(primaryFingerprint, storedPrimaryFingerprint);

            const auto& preparedCompanions = prepared.companionPaths();

            for (std::size_t index = 0; index < preparedCompanions.size(); ++index) {
                storedCompanionFingerprints[index] = inspector_.inspect(preparedCompanions[index]);

                verifyPlacedFile(companionFingerprints[index], storedCompanionFingerprints[index]);
            }
        }

        const AssetId primaryAssetId = AssetId::generate();

        const Photo photo { photoId };

        std::vector<Asset> assets;

        assets.reserve(1u + prepared.companionPaths().size());

        assets.emplace_back(primaryAssetId, photoId, prepared.primaryPath(), AssetRole::Primary,
            storedPrimaryFingerprint);

        std::vector<AssetId> companionAssetIds;

        companionAssetIds.reserve(prepared.companionPaths().size());

        for (std::size_t index = 0; index < prepared.companionPaths().size(); ++index) {
            const AssetId assetId = AssetId::generate();

            companionAssetIds.push_back(assetId);

            assets.emplace_back(assetId, photoId, prepared.companionPaths()[index],
                AssetRole::Companion, storedCompanionFingerprints[index]);
        }

        if (!prepared.destinationsIntact()) {
            throw std::runtime_error("A managed import destination changed before catalog commit.");
        }

        // Capture the cataloged path before commit for the import results view.
        auto storedPrimaryPath = prepared.primaryPath();
        auto storedCompanionPaths = prepared.companionPaths();
        if (const auto duplicate = repository_.addImportedPhotoWithAssets(photo, assets)) {
            throw DuplicateImportError { duplicate->photoId, duplicate->assetId };
        }

        // The database now owns references to these paths,
        // so copied files must no longer be rolled back.
        prepared.commit();

        // A destination may have changed while the catalog was committing.
        const bool destinationsIntact = prepared.destinationsIntact();
        if (moveIntoLibrary) {
            if (!destinationsIntact
                || !cleanupMoveSource(normalizedPrimary, recovery->files.front().sourceRecovery,
                    primaryMoveState, primaryFingerprint, inspector_)) {
                sourceCleanupFailures.push_back(std::move(normalizedPrimary));
            }
            for (std::size_t index = 0; index < normalizedCompanions.size(); ++index) {
                auto& path = normalizedCompanions[index];
                if (!destinationsIntact
                    || !cleanupMoveSource(path, recovery->files[index + 1u].sourceRecovery,
                        companionMoveStates[index], companionFingerprints[index], inspector_)) {
                    sourceCleanupFailures.push_back(std::move(path));
                }
            }
        }

        if (recovery && destinationsIntact && sourceCleanupFailures.empty()) {
            try {
                repository_.finishManagedImport(photoId);
            }
            catch (...) {
                // The successful import stays committed and the journal remains available.
            }
        }

        return GroupedImportResult { photoId, primaryAssetId, std::move(companionAssetIds),
            std::move(sourceCleanupFailures), std::move(storedPrimaryPath),
            std::move(storedCompanionPaths) };
    }

    std::vector<ManagedImportRecoveryStatus> ImportService::inspectManagedImportRecovery() const
    {
        auto records = repository_.pendingManagedImports();
        std::vector<ManagedImportRecoveryStatus> reports;
        reports.reserve(records.size());
        for (auto& record : records) {
            ManagedImportRecoveryStatus report { std::move(record),
                RecoveryPathState::NotApplicable, { } };
            report.stagingFile = probeRecoveryPath(report.record.stagingFile);
            report.files.reserve(report.record.files.size());
            for (const auto& file : report.record.files) {
                report.files.push_back({ probeRecoveryPath(file.source),
                    probeRecoveryPath(file.destination), probeRecoveryPath(file.sourceRecovery),
                    probeRecoveryPath(file.destinationRecovery) });
            }
            reports.push_back(std::move(report));
        }
        return reports;
    }

    void ImportService::acknowledgeManagedImportRecovery(const PhotoId& photoId) const
    {
        repository_.acknowledgeManagedImportRecovery(photoId);
    }

} // namespace darkroom
