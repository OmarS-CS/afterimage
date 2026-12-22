#pragma once

#include "core/file_fingerprint.hpp"
#include "core/xmp_association.hpp"

#include <filesystem>
#include <optional>
#include <vector>

namespace afterimage {
    struct ReviewedImportSource final {
        std::optional<FileFingerprint> image;
        XmpAssociation sidecar;
        std::optional<FileFingerprint> sidecarRevision;
    };

    struct ReviewedImportPlacement final {
        std::filesystem::path directory;
        // Image paths in Asset order followed by confirmed sidecars in owner order.
        std::vector<std::filesystem::path> destinations;
    };

    struct PlannedImport final {
        std::filesystem::path primaryPath;
        std::vector<std::filesystem::path> companionPaths;
        std::vector<ReviewedImportSource> reviewedSources { };
        std::optional<ReviewedImportPlacement> placement { };
    };

    struct ImportBatchPlan final {
        std::vector<PlannedImport> imports;

        // Files that aren't independently importable and
        // don't belong to a recognized photo group.
        std::vector<std::filesystem::path> ignoredPaths;

        // Files for which the planner cannot safely determine
        // the intended relationship.
        std::vector<std::filesystem::path> ambiguousPaths;
        std::vector<XmpAssociation> ambiguousSidecars { };
    };

    class ImportBatchPlanner final {
    public:
        [[nodiscard]] ImportBatchPlan plan(const std::vector<std::filesystem::path>& paths) const;
    };

} // namespace afterimage
