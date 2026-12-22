#pragma once

#include "imaging/color_management.hpp"
#include "imaging/raw_source.hpp"
#include "imaging/rgb_histogram.hpp"
#include "core/edit_recipe.hpp"

#include <QImage>

namespace afterimage::frontend {
    struct WorkingPreview final {
        QSize size;
        std::vector<imaging::LinearRgb> pixels;
    };

    struct ManagedRenderResult final {
        QImage image;
        std::shared_ptr<const WorkingPreview> canonical;
        std::optional<imaging::InputProfileIdentity> input;
        imaging::RgbHistogram histogram;
    };

    [[nodiscard]] ManagedRenderResult renderManagedPhoto(const QImage& encoded,
        const imaging::ProfileInput& profile, const imaging::RawLinearImage* raw,
        const EditRecipe& recipe, int maxEdge, bool retainPreview,
        imaging::OutputTransformVersion outputVersion, bool measureHistogram = true);
    [[nodiscard]] QImage qualifyAhdThumbnailRows(QSize size,
        const imaging::QualificationRowReader& rows, const EditRecipe& recipe, int edge);

    [[nodiscard]] QImage transformDisplay(
        const WorkingPreview& preview, const imaging::IccTransform& transform);
    [[nodiscard]] QImage transformDisplay(QImage encoded, const imaging::IccTransform& transform);
    [[nodiscard]] QImage convertSourceThumbnail(
        QImage encoded, const imaging::ProfileInput& profile);
    struct PhotoPreviewResult;
    [[nodiscard]] QImage renderEditedThumbnail(
        const PhotoPreviewResult& source, int edge, qint64* areaAndOutputNs = nullptr);
    [[nodiscard]] QImage renderPreviewRegion(const PhotoPreviewResult& source, QRect region,
        const imaging::ProfileInput& monitor);
}
