#pragma once

#include "application/import_batch_planner.hpp"
#include "application/import_service.hpp"

#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace afterimage {

    struct BatchImportedPhoto final {
        PlannedImport plannedImport;
        GroupedImportResult result;
    };

    struct BatchDuplicateImport final {
        PlannedImport plannedImport;
        PhotoId existingPhotoId;
        AssetId existingAssetId;
    };

    struct BatchFailedImport final {
        PlannedImport plannedImport;
        std::string message;
    };

    struct BatchImportResult final {
        std::vector<BatchImportedPhoto> imported;
        std::vector<BatchDuplicateImport> duplicates;
        std::vector<BatchFailedImport> failures;

        std::vector<std::filesystem::path> ignoredPaths;
        std::vector<std::filesystem::path> ambiguousPaths;
        std::vector<PlannedImport> unprocessed;
    };

    struct BatchImportControl final {
        std::function<bool()> stopRequested;
        std::function<void(std::size_t)> groupCompleted;
    };

    class BatchImportService final {
    public:
        BatchImportService(
            const ImportBatchPlanner& planner, const ImportService& importer) noexcept;

        [[nodiscard]] BatchImportResult importPaths(
            const std::vector<std::filesystem::path>& paths) const;

        [[nodiscard]] BatchImportResult importPaths(const std::vector<std::filesystem::path>& paths,
            const ImportStorageOptions& storageOptions) const;

        [[nodiscard]] BatchImportResult importPlan(const ImportBatchPlan& plan,
            const ImportStorageOptions& storageOptions,
            const BatchImportControl& control = { }) const;
        [[nodiscard]] ImportBatchPlan reviewPlan(
            ImportBatchPlan plan, const ImportStorageOptions& options = { }) const;

    private:
        const ImportBatchPlanner& planner_;
        const ImportService& importer_;
    };

} // namespace afterimage
