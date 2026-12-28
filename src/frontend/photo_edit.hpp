#pragma once

#include "photo_preview.hpp"

#include <filesystem>
#include <vector>

namespace afterimage::frontend {

    struct JpegExportOptions final {
        static constexpr int maxEdge = 16'384;
        int quality { 92 };
        int resizeEdge { 0 };
    };

    enum class JpegExportResult { Published, SourceChanged, CompanionChanged, SourceUnavailable };

    [[nodiscard]] inline imaging::OutputTransformVersion outputVersion(SourceInterpretation source)
    {
        return source.managesEncodedRgb() ? imaging::OutputTransformVersion::IccV1
                                          : imaging::OutputTransformVersion::LegacySrgb;
    }

    [[nodiscard]] QImage renderPhoto(QImage image, bool linearInput, EditRecipe recipe,
        imaging::RgbHistogram* histogram = nullptr);
    [[nodiscard]] QImage renderRawPhoto(const imaging::RawLinearImage& image, EditRecipe recipe,
        imaging::RgbHistogram* histogram = nullptr);

    // Encode a sibling staging file and publish it only when the destination is vacant.
    [[nodiscard]] JpegExportResult exportPhotoJpeg(const std::vector<Asset>& assets,
        EditRecipe recipe, const SourceRevision& previewSource, const std::filesystem::path& path,
        JpegExportOptions options = {},
        const std::shared_ptr<const imaging::RawLinearImage>& approvedRaw = {});

    // Batch export obtains a fresh verified canonical decode instead of a UI preview.
    [[nodiscard]] JpegExportResult exportDecodedPhotoJpeg(PhotoPreviewResult decoded,
        const std::filesystem::path& destination, JpegExportOptions options,
        const std::function<void()>& beforePublication);

} // namespace afterimage::frontend
