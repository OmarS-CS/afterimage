#pragma once

#include "imaging/color_management.hpp"
#include "imaging/raw_source.hpp"
#include "imaging/rgb_histogram.hpp"
#include "core/edit_recipe.hpp"
#include "imaging/straightening.hpp"

#include <QImage>

namespace afterimage::frontend {
    struct PhotoPreviewResult;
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
    [[nodiscard]] ManagedRenderResult renderStraightenedCompatibilityPhoto(QImage encoded,
        bool linearInput, const EditRecipe& recipe, int maxEdge, bool retainPreview,
        bool measureHistogram = true);
    [[nodiscard]] ManagedRenderResult renderStraighteningDraft(const WorkingPreview& base,
        QSize fullCrop, StraighteningAngle angle, UserRotation rotation);
    [[nodiscard]] ManagedRenderResult renderTonalDraft(const PhotoPreviewResult& source);
    [[nodiscard]] FilmNegative::Base sampleFilmBase(const PhotoPreviewResult& source, CropEdges patch);
    [[nodiscard]] QImage qualifyStraighteningImage(const PhotoPreviewResult& source,
        int edge, imaging::StraighteningKernel kernel, qint64* interpolationNs = nullptr);
    [[nodiscard]] QImage qualifyAhdThumbnailRows(QSize size,
        const imaging::QualificationRowReader& rows, const EditRecipe& recipe, int edge);

    [[nodiscard]] QImage transformDisplay(
        const WorkingPreview& preview, const imaging::IccTransform& transform);
    [[nodiscard]] QImage transformDisplay(QImage encoded, const imaging::IccTransform& transform);
    [[nodiscard]] QImage convertSourceThumbnail(
        QImage encoded, const imaging::ProfileInput& profile);
    [[nodiscard]] QImage renderEditedThumbnail(
        const PhotoPreviewResult& source, int edge, qint64* areaAndOutputNs = nullptr);
    [[nodiscard]] QImage renderPreviewRegion(const PhotoPreviewResult& source, QRect region,
        const imaging::ProfileInput& monitor);
}
