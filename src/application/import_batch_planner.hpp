#pragma once

#include <filesystem>
#include <vector>

namespace darkroom {

    struct PlannedImport final {
        std::filesystem::path primaryPath;
        std::vector<std::filesystem::path> companionPaths;
    };

    struct ImportBatchPlan final {
        std::vector<PlannedImport> imports;

        // Files that aren't independently importable and
        // don't belong to a recognized photo group.
        std::vector<std::filesystem::path> ignoredPaths;

        // Files for which the planner cannot safely determine
        // the intended relationship.
        std::vector<std::filesystem::path> ambiguousPaths;
    };

    class ImportBatchPlanner final {
    public:
        [[nodiscard]] ImportBatchPlan plan(const std::vector<std::filesystem::path>& paths) const;
    };

} // namespace darkroom