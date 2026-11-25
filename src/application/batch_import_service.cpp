#include "batch_import_service.hpp"

#include <exception>
#include <utility>

namespace darkroom {

    BatchImportService::BatchImportService(
        const ImportBatchPlanner& planner, const ImportService& importer) noexcept
        : planner_ { planner }, importer_ { importer }
    {
    }

    BatchImportResult BatchImportService::importPaths(
        const std::vector<std::filesystem::path>& paths) const
    {
        return importPaths(paths, ImportStorageOptions { });
    }

    BatchImportResult BatchImportService::importPaths(
        const std::vector<std::filesystem::path>& paths,
        const ImportStorageOptions& storageOptions) const
    {
        return importPlan(planner_.plan(paths), storageOptions);
    }

    BatchImportResult BatchImportService::importPlan(const ImportBatchPlan& plan,
        const ImportStorageOptions& storageOptions, const BatchImportControl& control) const
    {
        BatchImportResult result;

        result.ignoredPaths = plan.ignoredPaths;

        result.ambiguousPaths = plan.ambiguousPaths;

        result.imported.reserve(plan.imports.size());

        std::size_t completed = 0;
        for (auto group = plan.imports.begin(); group != plan.imports.end(); ++group) {
            // Cancel between groups so an active commit and its cleanup can finish together.
            if (control.stopRequested && control.stopRequested()) {
                result.unprocessed.assign(group, plan.imports.end());
                break;
            }
            const auto& planned = *group;
            try {

                // Allocate the result's path copies before the group can commit.
                auto importedPlan = planned;

                GroupedImportResult imported = importer_.importGroup(
                    planned.primaryPath, planned.companionPaths, storageOptions);

                result.imported.push_back(
                    BatchImportedPhoto { std::move(importedPlan), std::move(imported) });
            }
            catch (const DuplicateImportError& error) {

                result.duplicates.push_back(BatchDuplicateImport {
                    planned, error.existingPhotoId(), error.existingAssetId() });
            }
            catch (const std::exception& error) {

                result.failures.push_back(BatchFailedImport { planned, error.what() });
            }
            ++completed;
            if (control.groupCompleted) {
                control.groupCompleted(completed);
            }
        }

        return result;
    }

} // namespace darkroom
