#pragma once

#include "application/batch_import_service.hpp"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <vector>

namespace darkroom {

    // Owns one catalog connection and its Qt-free application services.
    // Use the session on one thread at a time.
    class LibrarySession final {
    public:
        [[nodiscard]] static std::unique_ptr<LibrarySession> open(
            const std::filesystem::path& path);
        [[nodiscard]] static std::unique_ptr<LibrarySession> create(
            const std::filesystem::path& path);

        LibrarySession(const LibrarySession&) = delete;
        LibrarySession& operator=(const LibrarySession&) = delete;

        [[nodiscard]] const std::filesystem::path& catalogPath() const noexcept;
        [[nodiscard]] std::vector<CatalogPhotoSummary> listPhotos(std::uint32_t limit = 100,
            const std::optional<PhotoId>& afterId = std::nullopt,
            const CatalogPhotoFilter& filter = { }) const;
        [[nodiscard]] std::uint32_t countPhotosThrough(
            const PhotoId& id, const CatalogPhotoFilter& filter) const;
        [[nodiscard]] Photo updatePhotoCulling(
            const PhotoId& id, const PhotoCullingChange& change) const;
        [[nodiscard]] ExposureAdjustment photoExposure(const PhotoId& id) const;
        void setPhotoExposure(const PhotoId& id, ExposureAdjustment exposure) const;
        [[nodiscard]] std::vector<Asset> assetsForPhoto(const PhotoId& id) const;
        [[nodiscard]] Asset relinkMissingAsset(
            const Asset& expected, const std::filesystem::path& replacement) const;

        // Preview groups by filename. Execution rechecks the files and catalog.
        [[nodiscard]] ImportBatchPlan previewImport(
            const std::vector<std::filesystem::path>& paths) const;
        [[nodiscard]] BatchImportResult importPlan(const ImportBatchPlan& plan,
            const ImportStorageOptions& options = { },
            const BatchImportControl& control = { }) const;

        [[nodiscard]] bool hasPendingImportRecovery() const;
        [[nodiscard]] std::vector<ManagedImportRecoveryStatus> inspectImportRecovery() const;
        void acknowledgeImportRecovery(const PhotoId& id) const;

    private:
        LibrarySession(std::filesystem::path path, std::unique_ptr<CatalogRepository> repository);

        const std::filesystem::path path_;
        std::unique_ptr<CatalogRepository> repository_;
        Sha256FileHasher hasher_;
        FileInspector inspector_;
        ImportBatchPlanner planner_;
        ImportService importer_;
        BatchImportService batch_;
    };

} // namespace darkroom
