#include "managed_render.hpp"
#include "photo_edit.hpp"
#include "photo_preview.hpp"
#include "imaging/romm_rgb.hpp"
#include "imaging/scanline_edits.hpp"

#include <QColorSpace>
#include <QElapsedTimer>
#include <QThread>

#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>

namespace afterimage::frontend {
    namespace {
        using imaging::LinearRgb;
        using Row = std::vector<LinearRgb>;
        using Sum = std::array<double, 3>;

        // Separable area averaging of edited linear pixels. Only a destination
        // scanline and its accumulation are needed for resized exports.
        class WorkingDownsampler final {
        public:
            WorkingDownsampler(QSize source, QSize target)
                : source_ { source }, target_ { target }, horizontal_(target.width()),
                  vertical_(target.width()), row_(target.width())
            {
            }

            template <typename Sink> void add(int y, const Row& input, Sink&& sink)
            {
                if (source_ == target_) {
                    sink(y, input);
                    return;
                }
                const int sw = source_.width();
                const int tw = target_.width();
                for (int x = 0; x < tw; ++x) {
                    int pos = x * sw;
                    const int end = pos + sw;
                    Sum pixel { };
                    while (pos < end) {
                        const int sx = pos / tw;
                        const int boundary = std::min(end, (sx + 1) * tw);
                        addWeighted(pixel, input[sx], static_cast<double>(boundary - pos) / sw);
                        pos = boundary;
                    }
                    horizontal_[x] = asFloat(pixel);
                }

                const int sh = source_.height();
                const int th = target_.height();
                int pos = y * th;
                const int end = pos + th;
                while (pos < end) {
                    const int ty = pos / sh;
                    const int rowEnd = (ty + 1) * sh;
                    const int boundary = std::min(end, rowEnd);
                    const auto fraction = static_cast<double>(boundary - pos) / sh;
                    for (int x = 0; x < tw; ++x) {
                        addWeighted(vertical_[x], horizontal_[x], fraction);
                    }
                    if (boundary == rowEnd) {
                        for (int x = 0; x < tw; ++x) {
                            row_[x] = asFloat(vertical_[x]);
                            vertical_[x] = { };
                        }
                        sink(ty, row_);
                    }
                    pos = boundary;
                }
            }

        private:
            static void addWeighted(Sum& dest, LinearRgb input, double weight)
            {
                dest[0] += input.red * weight;
                dest[1] += input.green * weight;
                dest[2] += input.blue * weight;
            }

            static LinearRgb asFloat(const Sum& v)
            {
                return { static_cast<float>(v[0]), static_cast<float>(v[1]),
                    static_cast<float>(v[2]) };
            }

            QSize source_;
            QSize target_;
            Row horizontal_;
            std::vector<Sum> vertical_;
            Row row_;
        };

        void readEncoded(const unsigned char* source, Row& row)
        {
            for (auto& pixel : row) {
                pixel = { source[0] / 255.0f, source[1] / 255.0f, source[2] / 255.0f };
                source += 3;
            }
        }

        std::uint8_t quantize(float encoded)
        {
            return static_cast<std::uint8_t>(std::lround(std::clamp(encoded, 0.0f, 1.0f) * 255.0f));
        }

        void writeEncoded(unsigned char* dest, const Row& row)
        {
            for (const auto& pixel : row) {
                *dest++ = quantize(pixel.red);
                *dest++ = quantize(pixel.green);
                *dest++ = quantize(pixel.blue);
            }
        }

        void writeCompatibilitySrgb(unsigned char* dest, const Row& row)
        {
            for (auto pixel : row) {
                pixel = imaging::linearRommToSrgb(pixel);
                *dest++ = imaging::encodeSrgb8(pixel.red);
                *dest++ = imaging::encodeSrgb8(pixel.green);
                *dest++ = imaging::encodeSrgb8(pixel.blue);
            }
        }

        bool interrupted() { return QThread::currentThread()->isInterruptionRequested(); }
    }

    static ManagedRenderResult renderWorkingPhoto(const QImage& encoded,
        const imaging::ProfileInput& profile, const imaging::RawLinearImage* raw,
        const EditRecipe& recipe, int maxEdge, bool retainPreview, std::optional<bool> outputBpc,
        qint64* areaAndOutputNs = nullptr, QSize qualificationSize = {},
        const imaging::QualificationRowReader* qualificationRows = nullptr, bool measureHistogram = true,
        const QRect& region = {}, const imaging::IccTransform* displayTransform = nullptr)
    {
        const bool packed = (recipe.crop || !region.isEmpty()) && (encoded.format() == QImage::Format_RGB32
            || encoded.format() == QImage::Format_ARGB32);
        const auto full = qualificationRows ? qualificationSize
            : raw                           ? QSize { raw->width, raw->height }
                                            : encoded.size();
        if (!full.isValid() || full.isEmpty() || full.width() > 16384 || full.height() > 16384
            || (raw
                && static_cast<std::uint64_t>(full.width()) * full.height()
                    != raw->pixels.size())) {
            return { };
        }
        if (recipe.crop && !recipe.crop->matchesGeometry(full.width(), full.height()))
            throw std::invalid_argument("Saved crop does not match the source geometry.");
        auto bounds = recipe.crop ? recipe.crop->edges()
                                        : CropEdges { 0, 0, full.width(), full.height() };
        if (!region.isEmpty()) {
            if (!QRect(0, 0, bounds.right - bounds.left, bounds.bottom - bounds.top).contains(region))
                return {};
            bounds = { bounds.left + region.x(), bounds.top + region.y(),
                bounds.left + region.x() + region.width(), bounds.top + region.y() + region.height() };
        }
        const QSize size { bounds.right - bounds.left, bounds.bottom - bounds.top };
        const bool convertRegion = !raw && !packed && !region.isEmpty()
            && encoded.format() != QImage::Format_RGB888;
        const auto rgb = raw || qualificationRows || packed ? QImage {}
            : convertRegion
                ? encoded.copy(QRect(QPoint(bounds.left, bounds.top), size))
                      .convertToFormat(QImage::Format_RGB888)
                : encoded.convertToFormat(QImage::Format_RGB888);
        if (!raw && !qualificationRows && !packed && rgb.isNull())
            return {};
        auto target = size;
        if (maxEdge > 0 && std::max(size.width(), size.height()) > maxEdge) {
            target.scale(maxEdge, maxEdge, Qt::KeepAspectRatio);
            target = target.expandedTo({ 1, 1 });
        }

        std::optional<imaging::IccTransform> destination;
        if (outputBpc) {
            destination = imaging::IccTransform::create(
                imaging::workingRommProfile(), imaging::canonicalSrgbProfile(), *outputBpc);
            if (!destination) {
                throw std::runtime_error("Could not create the pinned output color transform.");
            }
        }
        std::optional<imaging::SourceColorConversion> source;
        if (!raw && !qualificationRows) {
            source.emplace(imaging::sourceColorConversion(profile));
        }

        const imaging::ScanlineEdits edits { recipe };
        Row row(size.width());
        Row outputRow(target.width());
        for (;;) {
            ManagedRenderResult rendered;
            rendered.image = QImage { target, QImage::Format_RGB888 };
            if (rendered.image.isNull()) {
                return { };
            }
            std::shared_ptr<WorkingPreview> canonical;
            QImage compatibilityFullSize;
            if (retainPreview && !destination && size != target) {
                compatibilityFullSize = QImage { size, QImage::Format_RGB888 };
                if (compatibilityFullSize.isNull()) {
                    return { };
                }
            }
            if (retainPreview) {
                canonical = std::make_shared<WorkingPreview>();
                canonical->size = target;
                canonical->pixels.resize(
                    static_cast<std::size_t>(target.width()) * target.height());
            }
            WorkingDownsampler sampler { size, target };
            bool badSource = false;
            for (int y = 0; y < size.height(); ++y) {
                if (interrupted()) {
                    return { };
                }
                if (qualificationRows) {
                    if (recipe.crop || !(*qualificationRows)(y, row.data(), row.size()))
                        return { };
                }
                else if (raw) {
                    const auto offset = static_cast<std::size_t>(y + bounds.top) * full.width()
                        + bounds.left;
                    std::copy_n(raw->pixels.data() + offset,
                        row.size(), row.data());
                }
                else {
                    if (packed) {
                        const auto* input = reinterpret_cast<const QRgb*>(encoded.constScanLine(y + bounds.top))
                            + bounds.left;
                        for (auto& pixel : row) {
                            const auto code = *input++;
                            pixel = { qRed(code) / 255.0f, qGreen(code) / 255.0f, qBlue(code) / 255.0f };
                        }
                    }
                    else {
                        const auto* bytes = convertRegion ? rgb.constScanLine(y)
                            : rgb.constScanLine(y + bounds.top) + bounds.left * 3;
                        readEncoded(bytes, row);
                    }
                    if (!source->transform.apply(row.data(), row.size())) {
                        badSource = true;
                        break;
                    }
                }
                edits.apply(row.data(), row.size(),
                    retainPreview && measureHistogram ? &rendered.histogram : nullptr);
                if (!compatibilityFullSize.isNull()) {
                    writeCompatibilitySrgb(compatibilityFullSize.scanLine(y), row);
                }
                QElapsedTimer areaTimer;
                if (areaAndOutputNs)
                    areaTimer.start();
                sampler.add(y, row, [&](int outputY, const Row& pixels) {
                    if (canonical) {
                        std::copy(pixels.begin(), pixels.end(),
                            canonical->pixels.data()
                                + static_cast<std::size_t>(outputY) * pixels.size());
                    }
                    auto* dest = rendered.image.scanLine(outputY);
                    if (destination || displayTransform) {
                        std::copy(pixels.begin(), pixels.end(), outputRow.begin());
                        const auto& transform = displayTransform ? *displayTransform : *destination;
                        if (!transform.apply(outputRow.data(), outputRow.size())) {
                            throw std::runtime_error(
                                "The export or display transform produced a non-finite pixel.");
                        }
                        writeEncoded(dest, outputRow);
                    }
                    else if (compatibilityFullSize.isNull()) {
                        writeCompatibilitySrgb(dest, pixels);
                    }
                });
                if (areaAndOutputNs)
                    *areaAndOutputNs += areaTimer.nsecsElapsed();
            }
            if (!badSource) {
                if (!compatibilityFullSize.isNull()) {
                    rendered.image = compatibilityFullSize.scaled(
                        target, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
                }
                if (source) {
                    rendered.input = source->identity;
                }
                rendered.canonical = std::move(canonical);
                if (!displayTransform)
                    rendered.image.setColorSpace(QColorSpace { QColorSpace::SRgb });
                return rendered;
            }
            if (source->identity.status != imaging::InputProfileStatus::EmbeddedProfile) {
                throw std::runtime_error("The sRGB source transform produced a non-finite pixel.");
            }
            // Discard the partial image and histogram before replaying with the fallback.
            source.emplace(imaging::sourceColorConversion({ true, { } }));
        }
    }

    QImage qualifyAhdThumbnailRows(QSize size, const imaging::QualificationRowReader& rows,
        const EditRecipe& recipe, int edge)
    {
        return renderWorkingPhoto({}, {}, nullptr, recipe, edge, false, true, nullptr, size, &rows)
            .image;
    }

    ManagedRenderResult renderManagedPhoto(const QImage& encoded,
        const imaging::ProfileInput& profile, const imaging::RawLinearImage* raw,
        const EditRecipe& recipe, int maxEdge, bool retainPreview,
        imaging::OutputTransformVersion outputVersion, bool measureHistogram)
    {
        const auto outputBpc = outputVersion == imaging::OutputTransformVersion::IccV1
            ? std::optional<bool> { imaging::jpegOutputColor(outputVersion).blackPointCompensation }
            : std::nullopt;
        return renderWorkingPhoto(encoded, profile, raw, recipe, maxEdge, retainPreview, outputBpc,
            nullptr, {}, nullptr, measureHistogram);
    }

    QImage renderEditedThumbnail(
        const PhotoPreviewResult& source, int edge, qint64* areaAndOutputNs)
    {
        if (!source.source || !source.hasRaster() || edge <= 0 || !source.cropMatches())
            return { };
        // Color v1 fixes media-relative ICC with black point compensation.
        if (source.hasManagedRgb() && source.interpretation.managesEncodedRgb()) {
            static const imaging::ProfileInput noProfile;
            return renderWorkingPhoto(source.raster,
                source.embeddedProfile ? *source.embeddedProfile : noProfile,
                source.rawRaster.get(), source.recipe, edge, false, true, areaAndOutputNs)
                .image;
        }
        // Preserve the established compatibility renderer including its output
        // quantization. Then filter the resulting sRGB codes in linear light.
        auto rendered = source.rawRaster
            ? renderRawPhoto(*source.rawRaster, source.recipe)
            : renderPhoto(source.raster, source.linearInput, source.recipe);
        if (rendered.isNull() || std::max(rendered.width(), rendered.height()) <= edge)
            return rendered;
        return renderWorkingPhoto(rendered, { }, nullptr, { }, edge, false, true, areaAndOutputNs)
            .image;
    }

    QImage renderPreviewRegion(const PhotoPreviewResult& source, QRect region,
        const imaging::ProfileInput& monitor)
    {
        if (!source.source || !source.hasRaster() || !source.cropMatches() || region.isEmpty())
            return {};
        auto display = imaging::monitorColorConversion(monitor);
        const bool associated = display.status == imaging::MonitorProfileStatus::AssociatedProfile
            && display.destination != imaging::canonicalSrgbFingerprint();
        if (source.hasManagedRgb()) {
            const imaging::ProfileInput fallback { true, {} };
            const imaging::ProfileInput none {};
            const auto useFallback = source.source->inputProfile
                && source.source->inputProfile->status == imaging::InputProfileStatus::InvalidProfileFallbackSRGB;
            const auto& profile = useFallback ? fallback
                : source.embeddedProfile ? *source.embeddedProfile : none;
            const auto version = outputVersion(source.interpretation);
            const auto bpc = !associated && version == imaging::OutputTransformVersion::IccV1
                ? std::optional<bool>(imaging::jpegOutputColor(version).blackPointCompensation)
                : std::nullopt;
            return renderWorkingPhoto(source.raster, profile, source.rawRaster.get(),
                source.recipe, 0, false, bpc, nullptr, {}, nullptr, false,
                region, associated ? &display.transform : nullptr).image;
        }
        const auto crop = source.recipe.crop ? source.recipe.crop->edges() : CropEdges {
            0, 0, source.raster.width(), source.raster.height() };
        if (!QRect(0, 0, crop.right - crop.left, crop.bottom - crop.top).contains(region))
            return {};
        auto recipe = source.recipe;
        recipe.crop.reset();
        auto encoded = renderPhoto(source.raster.copy(region.translated(crop.left, crop.top)),
            source.linearInput, recipe);
        if (associated) {
            const auto transform = imaging::IccTransform::create(
                imaging::canonicalSrgbProfile(), monitor.bytes, true);
            if (transform) {
                auto transformed = transformDisplay(encoded, *transform);
                if (!transformed.isNull())
                    return transformed;
            }
        }
        return encoded.convertToFormat(QImage::Format_RGB888);
    }

    QImage transformDisplay(const WorkingPreview& preview, const imaging::IccTransform& transform)
    {
        QImage image { preview.size, QImage::Format_RGB888 };
        if (image.isNull()) {
            return { };
        }
        Row row(preview.size.width());
        for (int y = 0; y < image.height(); ++y) {
            std::copy_n(preview.pixels.data() + static_cast<std::size_t>(y) * row.size(),
                row.size(), row.begin());
            if (!transform.apply(row.data(), row.size())) {
                return { };
            }
            writeEncoded(image.scanLine(y), row);
        }
        return image;
    }

    QImage convertSourceThumbnail(QImage encoded, const imaging::ProfileInput& profile)
    {
        const auto rgb = encoded.convertToFormat(QImage::Format_RGB888);
        if (!profile.present) {
            return rgb;
        }
        const auto source = imaging::sourceColorConversion(profile);
        // A thumbnail already in the pinned output space can keep its decoded codes.
        if (source.identity.fingerprint == imaging::canonicalSrgbFingerprint()) {
            return rgb;
        }
        const auto output = imaging::IccTransform::create(
            imaging::workingRommProfile(), imaging::canonicalSrgbProfile(), true);
        if (!output) {
            return { };
        }
        QImage image(rgb.size(), QImage::Format_RGB888);
        if (image.isNull()) {
            return { };
        }
        Row row(rgb.width());
        for (int y = 0; y < rgb.height(); ++y) {
            readEncoded(rgb.constScanLine(y), row);
            if (!source.transform.apply(row.data(), row.size())) {
                return rgb; // Reinterpret the complete thumbnail as assumed sRGB.
            }
            if (!output->apply(row.data(), row.size())) {
                return { };
            }
            writeEncoded(image.scanLine(y), row);
        }
        return image;
    }

    QImage transformDisplay(QImage encoded, const imaging::IccTransform& transform)
    {
        const auto rgb = encoded.convertToFormat(QImage::Format_RGB888);
        QImage image { rgb.size(), QImage::Format_RGB888 };
        if (image.isNull()) {
            return { };
        }
        Row row(rgb.width());
        for (int y = 0; y < rgb.height(); ++y) {
            readEncoded(rgb.constScanLine(y), row);
            if (!transform.apply(row.data(), row.size())) {
                return { };
            }
            writeEncoded(image.scanLine(y), row);
        }
        return image;
    }
}
