#pragma once

#include "application/library_session.hpp"
#include "edited_thumbnail.hpp"
#include "photo_edit.hpp"

namespace afterimage::frontend {
    enum class BatchExportNaming { SourceBasename, RollFrame };
    enum class BatchExportCollision { Skip, Suffix };
    enum class BatchExportStatus { Exported, Skipped, Failed, Cancelled };

    struct BatchExportSource final {
        Asset asset;
        ThumbnailSourceStamp observation;
    };

    struct BatchExportItem final {
        PhotoId photo;
        std::optional<Variant> variant;
        std::optional<FileHash> recipeFingerprint;
        std::vector<Asset> assets;
        std::vector<BatchExportSource> sources;
        std::filesystem::path destination;
        QString issue;
        bool disambiguated { false };
    };

    struct BatchExportPlan final {
        std::filesystem::path catalog, directory;
        JpegExportOptions options;
        std::vector<BatchExportItem> items;
    };

    struct BatchExportItemResult final {
        PhotoId photo;
        std::filesystem::path destination;
        BatchExportStatus status;
        QString detail;
    };

    [[nodiscard]] QString safeExportBasename(QString name);
    [[nodiscard]] bool canUseRollFrameNames(
        const LibrarySession& library, const std::vector<PhotoId>& photos);
    [[nodiscard]] BatchExportPlan planBatchExport(const LibrarySession& library,
        std::vector<PhotoId> photos, const std::filesystem::path& directory,
        JpegExportOptions options, BatchExportNaming naming, BatchExportCollision collision);
    using BatchExportProgress = std::function<void(const BatchExportItemResult&)>;
    [[nodiscard]] std::vector<BatchExportItemResult> executeBatchExport(const BatchExportPlan& plan,
        const std::function<bool()>& cancelled = {}, const BatchExportProgress& progress = {});
}
