#pragma once

#include "application/move_source_cleanup.hpp"
#include "core/variant.hpp"
#include "thumbnail_cache.hpp"

#include <functional>

namespace afterimage::frontend {
    struct SourceRevision;
    inline constexpr qint64 editedThumbnailBudget = qint64 { 256 } << 20;
    inline constexpr int editedThumbnailMemoryEntries = 128;

    struct EditedThumbnailSpec final {
        int edge { sourceThumbnailEdge };
        int renderVersion { 1 };
        int colorVersion { 1 };
        FileHash outputProfile;
    };

    [[nodiscard]] bool hasEffectiveEdit(const EditRecipe& recipe) noexcept;
    [[nodiscard]] FileHash thumbnailRecipeFingerprint(const EditRecipe& recipe);
    [[nodiscard]] FileHash editedThumbnailKey(
        const Variant& variant, const SourceRevision& source, const EditedThumbnailSpec& spec);
    [[nodiscard]] ThumbnailCache defaultEditedThumbnailCache();

    struct ThumbnailSourceStamp final {
        std::filesystem::path resolvedPath;
        std::optional<MoveSourceState> fingerprint;

        bool operator==(const ThumbnailSourceStamp& other) const;
    };

    [[nodiscard]] ThumbnailSourceStamp stampThumbnailSource(const std::filesystem::path& path);

    enum class EditedThumbnailOutcome { SourceOnly, Memory, Disk, Rendered, Failed, Stale };

    struct EditedThumbnailObservation final {
        std::optional<Variant> variant;
        std::vector<std::pair<AssetId, ThumbnailSourceStamp>> stamps;
        QImage image;
        std::optional<FileHash> key;
        EditedThumbnailOutcome outcome { EditedThumbnailOutcome::SourceOnly };
        qint64 decodeNs { 0 };
        qint64 finishNs { 0 };
        qint64 renderNs { 0 };
        qint64 areaAndOutputNs { 0 };
        qint64 publishNs { 0 };
    };

    [[nodiscard]] EditedThumbnailObservation loadEditedThumbnail(
        const std::filesystem::path& catalog, const PhotoId& photo, const QString& nameSpace,
        const ThumbnailCache& cache, const EditedThumbnailObservation* previous = nullptr,
        const std::function<void()>& sourceChanged = { }, bool measure = false);
}
