#include "batch_import_service.hpp"

#include <exception>
#include <algorithm>
#include <utility>

namespace afterimage {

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
        return importPlan(reviewPlan(planner_.plan(paths), storageOptions), storageOptions);
    }

    ImportBatchPlan BatchImportService::reviewPlan(
        ImportBatchPlan plan, const ImportStorageOptions& options) const
    {
        for (auto& group : plan.imports)
            importer_.reviewSources(group);
        plan.ignoredPaths.erase(
            std::remove_if(plan.ignoredPaths.begin(), plan.ignoredPaths.end(),
                [&](const auto& path) {
                    std::error_code error;
                    const auto absolute = std::filesystem::absolute(path, error).lexically_normal();
                    if (error)
                        return false;
                    const auto canonical = std::filesystem::canonical(absolute.parent_path(), error)
                        / absolute.filename();
                    if (error)
                        return false;
                    for (const auto& group : plan.imports) {
                        for (const auto& image : group.reviewedSources) {
                            const auto& candidates = image.sidecar.candidates;
                            if (std::find(candidates.begin(), candidates.end(), canonical)
                                != candidates.end())
                                return true;
                        }
                    }
                    return false;
                }),
            plan.ignoredPaths.end());
        plan.ambiguousSidecars.clear();
        for (const auto& path : plan.ambiguousPaths) {
            auto sidecar = inspectXmpAssociation(path);
            if (sidecar.status == SidecarStatus::Ambiguous
                && std::find(plan.ambiguousSidecars.begin(), plan.ambiguousSidecars.end(), sidecar)
                    == plan.ambiguousSidecars.end())
                plan.ambiguousSidecars.push_back(std::move(sidecar));
        }
        return planImportPlacement(std::move(plan), options);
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

                GroupedImportResult imported = planned.reviewedSources.empty()
                    ? importer_.importGroup(
                          planned.primaryPath, planned.companionPaths, storageOptions)
                    : importer_.importGroup(planned, storageOptions);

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

} // namespace afterimage
