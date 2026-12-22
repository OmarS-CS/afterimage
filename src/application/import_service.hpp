#pragma once

#include "application/import_file_placer.hpp"
#include "application/import_batch_planner.hpp"
#include "catalog/catalog_repository.hpp"
#include "core/file_inspector.hpp"
#include "core/strong_id.hpp"

#include <filesystem>
#include <stdexcept>
#include <vector>

namespace afterimage {

    struct ImportResult final {
        PhotoId photoId;
        AssetId assetId;

        std::vector<std::filesystem::path> sourceCleanupFailures;
    };

    struct PairedImportResult final {
        PhotoId photoId;
        AssetId primaryAssetId;
        AssetId companionAssetId;

        std::vector<std::filesystem::path> sourceCleanupFailures;
    };

    struct GroupedImportResult final {
        PhotoId photoId;
        AssetId primaryAssetId;

        std::vector<AssetId> companionAssetIds;

        std::vector<std::filesystem::path> sourceCleanupFailures;
        std::filesystem::path primaryPath;
        std::vector<std::filesystem::path> companionPaths;
        struct SidecarCleanupFailure final {
            // Index in sourceCleanupFailures, including a retained recovery path when needed.
            std::size_t sourceIndex;
            std::filesystem::path owner;
            const char* reason;
        };
        std::vector<SidecarCleanupFailure> sidecarCleanupFailures { };
    };

    enum class RecoveryPathState { NotApplicable, Missing, Present, Unavailable };

    struct ManagedImportRecoveryFileStatus final {
        RecoveryPathState source;
        RecoveryPathState destination;
        RecoveryPathState sourceRecovery;
        RecoveryPathState destinationRecovery;
    };

    struct ManagedImportRecoveryStatus final {
        ManagedImportRecoveryRecord record;
        RecoveryPathState stagingFile;
        std::vector<ManagedImportRecoveryFileStatus> files;
    };

    class DuplicateImportError final : public std::runtime_error {

    public:
        DuplicateImportError(PhotoId existingPhotoId, AssetId existingAssetId);

        [[nodiscard]] const PhotoId& existingPhotoId() const noexcept;

        [[nodiscard]] const AssetId& existingAssetId() const noexcept;

    private:
        PhotoId existingPhotoId_;
        AssetId existingAssetId_;
    };

    class ImportService final {
    public:
        ImportService(const FileInspector& inspector, CatalogRepository& repository) noexcept;

        [[nodiscard]] ImportResult importFile(const std::filesystem::path& path) const;

        [[nodiscard]] ImportResult importFile(
            const std::filesystem::path& path, const ImportStorageOptions& storageOptions) const;

        [[nodiscard]] PairedImportResult importRawCompanionPair(
            const std::filesystem::path& rawPath, const std::filesystem::path& companionPath) const;

        [[nodiscard]] PairedImportResult importRawCompanionPair(
            const std::filesystem::path& rawPath, const std::filesystem::path& companionPath,
            const ImportStorageOptions& storageOptions) const;

        [[nodiscard]] GroupedImportResult importGroup(const std::filesystem::path& primaryPath,
            const std::vector<std::filesystem::path>& companionPaths) const;

        [[nodiscard]] GroupedImportResult importGroup(const std::filesystem::path& primaryPath,
            const std::vector<std::filesystem::path>& companionPaths,
            const ImportStorageOptions& storageOptions) const;

        [[nodiscard]] GroupedImportResult importGroup(
            const PlannedImport& plan, const ImportStorageOptions& storageOptions) const;
        void reviewSources(PlannedImport& plan) const;

        // Inspect at catalog open, before starting managed imports. This is read-only.
        [[nodiscard]] std::vector<ManagedImportRecoveryStatus> inspectManagedImportRecovery() const;
        // Acknowledge a reviewed entry while managed imports are stopped. Only the journal changes.
        void acknowledgeManagedImportRecovery(const PhotoId& photoId) const;

    private:
        const FileInspector& inspector_;
        CatalogRepository& repository_;

        ImportFilePlacer filePlacer_;
    };

    // Allocation is read-only. The returned destination names are part of the approved plan.
    [[nodiscard]] ImportBatchPlan planImportPlacement(
        ImportBatchPlan plan, const ImportStorageOptions& options);

} // namespace afterimage
