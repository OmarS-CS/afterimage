#include "import_service.hpp"
#include "move_source_cleanup.hpp"

#include "core/asset.hpp"
#include "core/photo.hpp"
#include "core/photo_file_type.hpp"

#include <set>
#include <algorithm>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace afterimage {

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
            const std::vector<std::filesystem::path>& sources,
            const std::vector<std::filesystem::path>& destinations,
            const ImportStorageOptions& options)
        {
            if (options.destinationDirectory.empty()) {
                throw std::invalid_argument("Managed import requires a destination directory.");
            }
            const auto library = normalizeImportPath(options.destinationDirectory);
            const auto id = photoId.toString();
            ManagedImportRecoveryRecord record { photoId,
                library / (".afterimage-import-" + id) / "copy",
                options.mode == ImportStorageMode::MoveIntoLibrary, false, { } };
            record.files.reserve(sources.size());
            for (std::size_t index = 0; index < sources.size(); ++index) {
                const auto& source = sources[index];
                const auto name = source.filename();
                if (name.empty()) {
                    throw std::invalid_argument("Import source has no filename.");
                }
                ManagedImportRecoveryFile file { source, destinations.at(index), { }, { } };
#ifdef __linux__
                const auto suffix = id + "-" + std::to_string(record.files.size());
                if (record.moveSources) {
                    file.sourceRecovery
                        = source.parent_path() / (".afterimage-move-" + suffix) / name;
                }
                file.destinationRecovery
                    = library / (".afterimage-rollback-" + suffix) / file.destination.filename();
#endif
                record.files.push_back(std::move(file));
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

        std::vector<std::filesystem::path> imagePaths(const PlannedImport& plan)
        {
            std::vector<std::filesystem::path> paths { plan.primaryPath };
            paths.insert(paths.end(), plan.companionPaths.begin(), plan.companionPaths.end());
            return paths;
        }

        bool confirmed(const ReviewedImportSource& source)
        {
            return source.sidecar.status == SidecarStatus::Ready;
        }

        std::filesystem::path sidecarDestination(
            const std::filesystem::path& image, const XmpAssociation& sidecar)
        {
            auto name = sidecar.extensionQualified ? image.filename() : image.stem();
            name += sidecar.path.extension().native();
            return image.parent_path() / name;
        }

        bool occupied(const std::filesystem::path& path)
        {
            std::error_code error;
            const auto status = std::filesystem::symlink_status(path, error);
            if (status.type() == std::filesystem::file_type::not_found)
                return false;
            if (error)
                throw std::filesystem::filesystem_error(
                    "Cannot inspect import destination", path, error);
            return true;
        }

        bool sidecarNamespaceOccupied(const std::filesystem::path& path, bool needsStem)
        {
            const auto association = inspectXmpAssociation(path);
            return !association.candidates.empty() || (needsStem && !association.rawOwners.empty());
        }

        std::string destinationKey(const std::filesystem::path& path)
        {
            auto key = path.generic_u8string();
#ifdef _WIN32
            for (auto& c : key) {
                if (c >= 'A' && c <= 'Z')
                    c = static_cast<char>(c - 'A' + 'a');
            }
#endif
            return key;
        }

    } // namespace

    ImportBatchPlan planImportPlacement(ImportBatchPlan plan, const ImportStorageOptions& options)
    {
        for (auto& group : plan.imports)
            group.placement.reset();
        if (options.mode == ImportStorageMode::LeaveInPlace)
            return plan;
        if (options.destinationDirectory.empty())
            throw std::invalid_argument("Managed import requires a destination directory.");
        const auto directory = normalizeImportPath(options.destinationDirectory);
        std::set<std::string> reservedPaths, reservedStems;
        for (const auto& group : plan.imports) {
            if (std::any_of(group.reviewedSources.begin(), group.reviewedSources.end(), confirmed))
                continue;
            for (const auto& image : imagePaths(group))
                reservedPaths.insert(destinationKey(directory / image.filename()));
            reservedStems.insert(destinationKey(directory / group.primaryPath.stem()));
        }
        for (auto& group : plan.imports) {
            const auto images = imagePaths(group);
            const bool hasSidecars = std::any_of(
                group.reviewedSources.begin(), group.reviewedSources.end(), confirmed);
            for (unsigned suffix = 1;; ++suffix) {
                auto stem = group.primaryPath.stem();
                if (suffix > 1)
                    stem += "-" + std::to_string(suffix);
                auto stemKey = destinationKey(directory / stem);
                bool collision = reservedStems.count(stemKey) != 0;
                std::vector<std::filesystem::path> paths;
                for (const auto& image : images) {
                    auto name = suffix == 1 ? image.filename() : stem;
                    if (suffix > 1)
                        name += image.extension().native();
                    paths.push_back(directory / name);
                }
                for (std::size_t i = 0; i < group.reviewedSources.size(); ++i) {
                    const auto& sidecar = group.reviewedSources[i];
                    collision |= sidecarNamespaceOccupied(
                        paths[i], confirmed(sidecar) && !sidecar.sidecar.extensionQualified);
                    if (confirmed(sidecar))
                        paths.push_back(sidecarDestination(paths[i], sidecar.sidecar));
                }
                std::set<std::string> withinGroup;
                for (const auto& path : paths) {
                    const auto key = destinationKey(path);
                    collision |= reservedPaths.count(key) != 0 || !withinGroup.insert(key).second
                        || occupied(path);
                }
                if (!hasSidecars || !collision) {
                    reservedPaths.insert(withinGroup.begin(), withinGroup.end());
                    reservedStems.insert(std::move(stemKey));
                    group.placement = ReviewedImportPlacement { directory, std::move(paths) };
                    break;
                }
                if (suffix == 10000)
                    throw std::runtime_error(
                        "Could not allocate a collision-free sidecar import group.");
            }
        }
        return plan;
    }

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
        PlannedImport group { primaryPath, companionPaths };
        const auto images = imagePaths(group);
        if (std::any_of(images.begin(), images.end(), [](const auto& image) {
                const auto sidecar = inspectXmpAssociation(image);
                return sidecar.status == SidecarStatus::Ready
                    || sidecar.status == SidecarStatus::Ambiguous;
            })) {
            reviewSources(group);
            ImportBatchPlan plan { { group }, { }, { } };
            return importGroup(planImportPlacement(std::move(plan), storageOptions).imports.front(),
                storageOptions);
        }
        return importGroup(group, storageOptions);
    }

    void ImportService::reviewSources(PlannedImport& plan) const
    {
        plan.reviewedSources.clear();
        plan.placement.reset();
        for (const auto& image : imagePaths(plan)) {
            ReviewedImportSource source;
            source.sidecar = inspectXmpAssociation(image);
            try {
                source.image = inspector_.inspect(image);
            }
            catch (const std::exception&) {
                // The unavailable source stays visible in the review.
            }
            if (confirmed(source)) {
                std::error_code error;
                const auto state = std::filesystem::symlink_status(source.sidecar.path, error);
                if (!error && std::filesystem::is_regular_file(state)) {
                    try {
                        source.sidecarRevision = inspector_.inspect(source.sidecar.path);
                    }
                    catch (const std::runtime_error&) {
                        // A named but unreadable sidecar cannot be managed.
                    }
                }
            }
            plan.reviewedSources.push_back(std::move(source));
        }
    }

    GroupedImportResult ImportService::importGroup(
        const PlannedImport& plan, const ImportStorageOptions& storageOptions) const
    {
        const auto& primaryPath = plan.primaryPath;
        const auto& companionPaths = plan.companionPaths;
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
        const bool managed
            = moveIntoLibrary || storageOptions.mode == ImportStorageMode::CopyIntoLibrary;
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

        const auto images = imagePaths({ normalizedPrimary, normalizedCompanions });
        const auto stale = [] {
            throw std::runtime_error(
                "The reviewed image or XMP association changed. Review a fresh import plan.");
        };
        const auto checkAssociations = [&] {
            for (std::size_t i = 0; i < plan.reviewedSources.size(); ++i) {
                if (!(inspectXmpAssociation(images[i]) == plan.reviewedSources[i].sidecar))
                    stale();
            }
        };
        std::vector<std::filesystem::path> sources = images;
        std::vector<std::size_t> sidecarOwners;
        std::vector<std::optional<MoveSourceState>> sidecarMoveStates;
        if (!plan.reviewedSources.empty()) {
            if (plan.reviewedSources.size() != images.size())
                stale();
            checkAssociations();
            for (std::size_t i = 0; i < images.size(); ++i) {
                const auto& reviewed = plan.reviewedSources[i];
                const auto& fingerprint
                    = i == 0 ? primaryFingerprint : companionFingerprints[i - 1];
                if (!reviewed.image || *reviewed.image != fingerprint)
                    stale();
                if (managed && reviewed.sidecar.status == SidecarStatus::Unavailable)
                    throw std::runtime_error(
                        "Could not check XMP association for " + images[i].u8string());
                if (!confirmed(reviewed))
                    continue;
                if (managed && !reviewed.sidecarRevision)
                    throw std::runtime_error("The confirmed XMP sidecar could not be read: "
                        + reviewed.sidecar.path.u8string());
                if (reviewed.sidecarRevision) {
                    std::error_code error;
                    if (!std::filesystem::is_regular_file(
                            std::filesystem::symlink_status(reviewed.sidecar.path, error))
                        || error)
                        stale();
                    const auto before = readMoveSourceState(reviewed.sidecar.path);
                    if (!before
                        || inspector_.inspect(reviewed.sidecar.path) != *reviewed.sidecarRevision
                        || !(readMoveSourceState(reviewed.sidecar.path) == before))
                        stale();
                    if (managed) {
                        sidecarOwners.push_back(i);
                        sources.push_back(reviewed.sidecar.path);
                        sidecarMoveStates.push_back(before);
                    }
                }
            }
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
        std::vector<std::filesystem::path> destinations;
        if (managed) {
            const auto directory = normalizeImportPath(storageOptions.destinationDirectory);
            if (plan.placement) {
                if (plan.placement->directory != directory
                    || plan.placement->destinations.size() != sources.size())
                    stale();
                destinations = plan.placement->destinations;
            }
            else {
                if (!sidecarOwners.empty())
                    throw std::runtime_error(
                        "Review the managed XMP destinations before importing.");
                for (const auto& image : images)
                    destinations.push_back(directory / image.filename());
            }
            for (std::size_t i = 0; i < images.size(); ++i) {
                if (destinations[i].parent_path() != directory
                    || destinations[i].filename().empty())
                    stale();
            }
            for (std::size_t j = 0; j < sidecarOwners.size(); ++j) {
                const auto owner = sidecarOwners[j];
                const auto& sidecar = plan.reviewedSources[owner].sidecar;
                if (destinations[images.size() + j]
                    != sidecarDestination(destinations[owner], sidecar))
                    stale();
            }
            if (!sidecarOwners.empty()) {
                for (const auto& path : destinations) {
                    if (occupied(path))
                        throw std::runtime_error(
                            "A reviewed managed destination is now occupied: " + path.u8string());
                }
            }
            recovery = makeRecoveryRecord(photoId, sources, destinations, storageOptions);
            repository_.beginManagedImport(*recovery);
        }

        // Stage managed copies under rollback protection until
        // verification and catalog persistence both succeed.
        PreparedImportFiles prepared = filePlacer_.prepare(normalizedPrimary, normalizedCompanions,
            storageOptions, recovery ? &*recovery : nullptr);

        FileFingerprint storedPrimaryFingerprint = primaryFingerprint;

        std::vector<FileFingerprint> storedCompanionFingerprints = companionFingerprints;
        const auto managedAssociationsIntact = [&] {
            if (!managed || plan.reviewedSources.empty())
                return true;
            std::size_t index = 0;
            for (std::size_t i = 0; i < images.size(); ++i) {
                const auto selected = inspectXmpAssociation(destinations[i]);
                if (index < sidecarOwners.size() && sidecarOwners[index] == i) {
                    std::error_code error;
                    const auto expected
                        = std::filesystem::canonical(destinations[images.size() + index++], error);
                    if (error || selected.status != SidecarStatus::Ready
                        || selected.path != expected)
                        return false;
                }
                else if (selected.status == SidecarStatus::Ready
                    || selected.status == SidecarStatus::Ambiguous) {
                    return false;
                }
            }
            return true;
        };

        if (storageOptions.mode == ImportStorageMode::CopyIntoLibrary || moveIntoLibrary) {
            storedPrimaryFingerprint = inspector_.inspect(prepared.primaryPath());

            verifyPlacedFile(primaryFingerprint, storedPrimaryFingerprint);

            const auto& preparedCompanions = prepared.companionPaths();

            for (std::size_t index = 0; index < preparedCompanions.size(); ++index) {
                storedCompanionFingerprints[index] = inspector_.inspect(preparedCompanions[index]);

                verifyPlacedFile(companionFingerprints[index], storedCompanionFingerprints[index]);
            }
            for (std::size_t j = 0; j < sidecarOwners.size(); ++j) {
                const auto owner = sidecarOwners[j];
                const auto& destination = destinations[images.size() + j];
                verifyPlacedFile(
                    *plan.reviewedSources[owner].sidecarRevision, inspector_.inspect(destination));
            }
            if (!managedAssociationsIntact())
                throw std::runtime_error(
                    "The managed XMP association changed before catalog commit.");
        }
        checkAssociations();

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
        std::vector<GroupedImportResult::SidecarCleanupFailure> sidecarCleanupFailures;
        sidecarCleanupFailures.reserve(sidecarOwners.size());
        sourceCleanupFailures.reserve(images.size() + sidecarOwners.size());
        std::vector<std::filesystem::path> cleanupOwners;
        for (const auto owner : sidecarOwners)
            cleanupOwners.push_back(images[owner]);
        std::vector<bool> sourceAssociationIntact(sidecarOwners.size(), false);
        if (const auto duplicate = repository_.addImportedPhotoWithAssets(photo, assets)) {
            throw DuplicateImportError { duplicate->photoId, duplicate->assetId };
        }

        // The database now owns references to these paths,
        // so copied files must no longer be rolled back.
        prepared.commit();

        // A destination may have changed while the catalog was committing.
        bool destinationsIntact = false;
        try {
            destinationsIntact = prepared.destinationsIntact() && managedAssociationsIntact();
        }
        catch (...) {
            // Keep originals when the post-commit association cannot be verified.
        }
        if (moveIntoLibrary) {
            for (std::size_t j = 0; j < sidecarOwners.size(); ++j) {
                const auto owner = sidecarOwners[j];
                try {
                    sourceAssociationIntact[j] = inspectXmpAssociation(images[owner])
                        == plan.reviewedSources[owner].sidecar;
                }
                catch (...) {
                    // An unverified source association also preserves its sidecar.
                }
            }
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
            for (std::size_t j = 0; j < sidecarOwners.size(); ++j) {
                const auto owner = sidecarOwners[j];
                auto& path = sources[images.size() + j];
                if (!destinationsIntact || !sourceAssociationIntact[j]
                    || !cleanupMoveSource(path, recovery->files[images.size() + j].sourceRecovery,
                        sidecarMoveStates[j], *plan.reviewedSources[owner].sidecarRevision,
                        inspector_)) {
                    const auto index = sourceCleanupFailures.size();
                    sourceCleanupFailures.push_back(std::move(path));
                    sidecarCleanupFailures.push_back({ index, std::move(cleanupOwners[j]),
                        !destinationsIntact ? "A managed destination changed after catalog commit."
                            : !sourceAssociationIntact[j]
                            ? "The source XMP association changed."
                            : "Source verification or removal failed." });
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
            std::move(storedCompanionPaths), std::move(sidecarCleanupFailures) };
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

} // namespace afterimage
