#include "managed_render.hpp"
#include "photo_edit.hpp"
#include "photo_preview.hpp"
#include "imaging/romm_rgb.hpp"
#include "imaging/scanline_edits.hpp"
#include "imaging/straightening.hpp"
#include "imaging/noise_reduction.hpp"

#include <QColorSpace>
#include <QColorTransform>
#include <QElapsedTimer>
#include <QThread>
#include <QRgba64>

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
        const imaging::QualificationRowReader* qualificationRows = nullptr,
        bool measureHistogram = true, const QRect& requestedRegion = {},
        const imaging::IccTransform* displayTransform = nullptr,
        std::optional<bool> compatibilityLinearInput = std::nullopt,
        imaging::StraighteningKernel straighteningKernel = imaging::StraighteningKernel::CatmullRom,
        qint64* interpolationNs = nullptr)
    {
        QRect region = requestedRegion;
        const bool spatial = !recipe.noiseReduction.neutral() || !recipe.sharpening.neutral();
        if (spatial && (compatibilityLinearInput || qualificationRows)) return {};
        const bool rotated = recipe.rotation != UserRotation::Identity;
        const bool straightened = recipe.straightening.centidegrees() != 0;
        if (!validRotation(recipe.rotation))
            throw std::invalid_argument("Invalid user rotation.");
        const bool packed = (recipe.crop || rotated || straightened || !region.isEmpty())
            && (encoded.format() == QImage::Format_RGB32
                || encoded.format() == QImage::Format_ARGB32);
        const auto full = qualificationRows ? qualificationSize
            : raw                           ? QSize { raw->width, raw->height }
                                            : encoded.size();
        if (!full.isValid() || full.isEmpty() || full.width() > 16384 || full.height() > 16384
            || (raw
                && static_cast<std::uint64_t>(full.width()) * full.height()
                    != raw->pixels.size())) {
            return {};
        }
        if (recipe.crop && !recipe.crop->matchesGeometry(full.width(), full.height()))
            throw std::invalid_argument("Saved crop does not match the source geometry.");
        if (recipe.negative && (!recipe.negative->matchesGeometry(full.width(),full.height())
                || compatibilityLinearInput || qualificationRows))
            return {};
        auto bounds
            = recipe.crop ? recipe.crop->edges() : CropEdges { 0, 0, full.width(), full.height() };
        const auto geometry = straighteningGeometry(
            bounds.right - bounds.left, bounds.bottom - bounds.top, recipe.straightening);
        if (!geometry || (straightened && qualificationRows))
            return {};
        std::optional<imaging::SpatialPlan> plan;
        if (spatial) {
            const QSize trimmedSize(geometry->width, geometry->height);
            const QRect domain(QPoint {}, swapsAxes(recipe.rotation) ? trimmedSize.transposed() : trimmedSize);
            const QRect output = region.isEmpty() ? domain : region;
            if (!domain.contains(output)) return {};
            plan = imaging::spatialPlan(domain.width(), domain.height(), output.x(), output.y(),
                output.width(), output.height(), recipe.noiseReduction, recipe.sharpening);
            if (!region.isEmpty()) {
                const auto& input = plan->upstream;
                region = QRect(input.x, input.y, input.width, input.height);
            }
        }
        if (!region.isEmpty() && !straightened) {
            QSize composition { bounds.right - bounds.left, bounds.bottom - bounds.top };
            if (swapsAxes(recipe.rotation))
                composition.transpose();
            if (!QRect(QPoint {}, composition).contains(region))
                return {};
            const auto selection
                = rotateEdges({ region.x(), region.y(), region.x() + region.width(),
                                  region.y() + region.height() },
                    composition.width(), composition.height(), inverse(recipe.rotation));
            bounds = { bounds.left + selection.left, bounds.top + selection.top,
                bounds.left + selection.right, bounds.top + selection.bottom };
        }
        const QSize inputSize { bounds.right - bounds.left, bounds.bottom - bounds.top };
        const QSize trimmed = straightened ? QSize(geometry->width, geometry->height) : inputSize;
        const auto composition = swapsAxes(recipe.rotation) ? trimmed.transposed() : trimmed;
        if (straightened && !region.isEmpty() && !QRect(QPoint {}, composition).contains(region))
            return {};
        const auto size = straightened && !region.isEmpty() ? region.size() : composition;
        const bool convertRegion = !straightened && !raw && !packed && !region.isEmpty()
            && encoded.format() != QImage::Format_RGB888;
        const auto rgb = raw || qualificationRows || packed ? QImage {}
            : compatibilityLinearInput.value_or(false)      ? encoded
            : convertRegion ? encoded.copy(QRect(QPoint(bounds.left, bounds.top), inputSize))
                                  .convertToFormat(QImage::Format_RGB888)
                            : encoded.convertToFormat(QImage::Format_RGB888);
        if (!raw && !qualificationRows && !packed && rgb.isNull())
            return {};
        // Only the requested composition enters histogram, monitor and area sampling.
        // The input row also spans the neighbourhood and any running-sum preroll.
        const QSize outputSize = plan ? QSize(plan->output.width, plan->output.height) : size;
        auto target = outputSize;
        if (maxEdge > 0 && std::max(outputSize.width(), outputSize.height()) > maxEdge) {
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
        if (!raw && !qualificationRows && !compatibilityLinearInput) {
            source.emplace(imaging::sourceColorConversion(profile));
        }
        if (recipe.negative) {
            if (source && recipe.negative->profileIdentity()!=negativeProfileKey(source->identity,false)) {
                auto fallback=imaging::sourceColorConversion({true,{}});
                if(recipe.negative->profileIdentity()==negativeProfileKey(fallback.identity,false))
                    source.emplace(std::move(fallback));
            }
            if (recipe.negative->profileIdentity()!=negativeProfileKey(source ? std::optional(source->identity) : std::nullopt,bool(raw)))
                return {};
        }

        const imaging::ScanlineEdits edits { recipe };
        const auto legacyLevels
            = compatibilityLinearInput && recipe.version == RecipeVersion::Legacy
            ? std::optional(imaging::legacyExposureLevels(recipe.exposure))
            : std::nullopt;
        Row row(size.width());
        Row filtered(spatial ? outputSize.width() : 0);
        Row outputRow(target.width());
        for (;;) {
            ManagedRenderResult rendered;
            rendered.image = QImage { target, QImage::Format_RGB888 };
            if (rendered.image.isNull()) {
                return {};
            }
            std::shared_ptr<WorkingPreview> canonical;
            QImage compatibilityFullSize;
            if (retainPreview && !straightened && !destination && size != target) {
                compatibilityFullSize = QImage { size, QImage::Format_RGB888 };
                if (compatibilityFullSize.isNull()) {
                    return {};
                }
            }
            if (retainPreview) {
                canonical = std::make_shared<WorkingPreview>();
                canonical->size = target;
                canonical->pixels.resize(
                    static_cast<std::size_t>(target.width()) * target.height());
            }
            WorkingDownsampler sampler { outputSize, target };
            bool badSource = false;
            // A short output strip and a tile-local source block keep arbitrary
            // rotation bounded without repeatedly decoding or retaining a second full raster.
            constexpr int stripHeight = 16, tileWidth = 32;
            Row strip, block;
            const auto sourcePoint = [&](int x, int y) {
                const auto p = rotationSourcePixel(x + region.x(), y + region.y(), geometry->width,
                    geometry->height, recipe.rotation);
                return geometry->source(p.x, p.y);
            };
            const auto prepareStrip = [&](int top) {
                const int height = std::min(stripHeight, size.height() - top);
                strip.resize(static_cast<std::size_t>(size.width()) * height);
                for (int left = 0; left < size.width(); left += tileWidth) {
                    if (interrupted())
                        return false;
                    const int width = std::min(tileWidth, size.width() - left);
                    const auto a = sourcePoint(left, top), b = sourcePoint(left + width - 1, top);
                    const auto c = sourcePoint(left, top + height - 1),
                               d = sourcePoint(left + width - 1, top + height - 1);
                    const int x0
                        = static_cast<int>(std::floor(std::min({ a.x, b.x, c.x, d.x }))) - 1;
                    const int y0
                        = static_cast<int>(std::floor(std::min({ a.y, b.y, c.y, d.y }))) - 1;
                    const int x1
                        = static_cast<int>(std::floor(std::max({ a.x, b.x, c.x, d.x }))) + 2;
                    const int y1
                        = static_cast<int>(std::floor(std::max({ a.y, b.y, c.y, d.y }))) + 2;
                    if (x0 < 0 || y0 < 0 || x1 >= inputSize.width() || y1 >= inputSize.height())
                        throw std::runtime_error(
                            "Straightening neighbourhood exceeded the retained source.");
                    const int stride = x1 - x0 + 1;
                    block.resize(static_cast<std::size_t>(stride) * (y1 - y0 + 1));
                    for (int y = y0; y <= y1; ++y) {
                        auto* pixels = block.data() + static_cast<std::size_t>(y - y0) * stride;
                        const int sy = y + bounds.top, sx = x0 + bounds.left;
                        if (raw) {
                            std::copy_n(raw->pixels.data()
                                    + static_cast<std::size_t>(sy) * full.width() + sx,
                                stride, pixels);
                        }
                        else {
                            for (int i = 0; i < stride; ++i) {
                                if (compatibilityLinearInput.value_or(false)) {
                                    const auto code = reinterpret_cast<const QRgba64*>(
                                        encoded.constScanLine(sy))[sx + i];
                                    pixels[i] = { code.red() / 65535.0f, code.green() / 65535.0f,
                                        code.blue() / 65535.0f };
                                }
                                else {
                                    int r, g, b;
                                    if (packed) {
                                        const auto code = reinterpret_cast<const QRgb*>(
                                            encoded.constScanLine(sy))[sx + i];
                                        r = qRed(code);
                                        g = qGreen(code);
                                        b = qBlue(code);
                                    }
                                    else {
                                        const auto* code = rgb.constScanLine(sy) + 3 * (sx + i);
                                        r = code[0];
                                        g = code[1];
                                        b = code[2];
                                    }
                                    if (legacyLevels) {
                                        pixels[i] = { static_cast<float>((*legacyLevels)[r].linear),
                                            static_cast<float>((*legacyLevels)[g].linear),
                                            static_cast<float>((*legacyLevels)[b].linear) };
                                    }
                                    else if (compatibilityLinearInput) {
                                        pixels[i] = { imaging::decodeSrgb(r / 255.0f),
                                            imaging::decodeSrgb(g / 255.0f),
                                            imaging::decodeSrgb(b / 255.0f) };
                                    }
                                    else {
                                        pixels[i] = { r / 255.0f, g / 255.0f, b / 255.0f };
                                    }
                                }
                            }
                            if (source && !source->transform.apply(pixels, stride)) {
                                badSource = true;
                                return false;
                            }
                        }
                        if (legacyLevels) {
                            imaging::applyHighlightsShadows(pixels, stride, recipe.highlightsShadows, true);
                            imaging::applySaturationVibrance(pixels, stride, recipe.saturationVibrance, true);
                        }
                        else
                            edits.apply(pixels, stride, nullptr, compatibilityLinearInput.has_value());
                        if (compatibilityLinearInput)
                            for (int i = 0; i < stride; ++i)
                                pixels[i] = imaging::linearSrgbToRomm(pixels[i]);
                    }
                    QElapsedTimer sampleTimer;
                    if (interpolationNs)
                        sampleTimer.start();
                    for (int y = 0; y < height; ++y) {
                        for (int x = 0; x < width; ++x) {
                            const auto p = sourcePoint(left + x, top + y);
                            strip[static_cast<std::size_t>(y) * size.width() + left + x]
                                = imaging::sampleStraightened(
                                    p.x, p.y,
                                    [&](int sx, int sy) {
                                        return block[static_cast<std::size_t>(sy - y0) * stride + sx
                                            - x0];
                                    },
                                    straighteningKernel);
                        }
                    }
                    if (interpolationNs)
                        *interpolationNs += sampleTimer.nsecsElapsed();
                }
                return true;
            };
            const auto readRow = [&](int y) {
                if (interrupted()) return false;
                if (straightened) {
                    if (y % stripHeight == 0 && !prepareStrip(y)) return false;
                    std::copy_n(
                        strip.data() + static_cast<std::size_t>(y % stripHeight) * size.width(),
                        row.size(), row.data());

                }
                else if (qualificationRows) {
                    if (recipe.crop || rotated || !(*qualificationRows)(y, row.data(), row.size()))
                        return false;
                }
                else if (raw) {
                    if (!rotated) {
                        const auto offset
                            = static_cast<std::size_t>(y + bounds.top) * full.width() + bounds.left;
                        std::copy_n(raw->pixels.data() + offset, row.size(), row.data());
                    }
                    else {
                        for (int x = 0; x < size.width(); ++x) {
                            const auto pixel = rotationSourcePixel(
                                x, y, inputSize.width(), inputSize.height(), recipe.rotation);
                            row[x] = raw->pixels[static_cast<std::size_t>(pixel.y + bounds.top)
                                    * full.width()
                                + pixel.x + bounds.left];
                        }
                    }
                }
                else {
                    if (rotated) {
                        for (int x = 0; x < size.width(); ++x) {
                            const auto pixel = rotationSourcePixel(
                                x, y, inputSize.width(), inputSize.height(), recipe.rotation);
                            if (packed) {
                                const auto code
                                    = reinterpret_cast<const QRgb*>(encoded.constScanLine(
                                        pixel.y + bounds.top))[pixel.x + bounds.left];
                                row[x] = { qRed(code) / 255.0f, qGreen(code) / 255.0f,
                                    qBlue(code) / 255.0f };
                            }
                            else {
                                const auto* bytes = convertRegion
                                    ? rgb.constScanLine(pixel.y) + pixel.x * 3
                                    : rgb.constScanLine(pixel.y + bounds.top)
                                        + (pixel.x + bounds.left) * 3;
                                row[x]
                                    = { bytes[0] / 255.0f, bytes[1] / 255.0f, bytes[2] / 255.0f };
                            }
                        }
                    }
                    else if (packed) {
                        const auto* input
                            = reinterpret_cast<const QRgb*>(encoded.constScanLine(y + bounds.top))
                            + bounds.left;
                        for (auto& pixel : row) {
                            const auto code = *input++;
                            pixel = { qRed(code) / 255.0f, qGreen(code) / 255.0f,
                                qBlue(code) / 255.0f };
                        }
                    }
                    else {
                        const auto* bytes = convertRegion
                            ? rgb.constScanLine(y)
                            : rgb.constScanLine(y + bounds.top) + bounds.left * 3;
                        readEncoded(bytes, row);
                    }
                    if (!source->transform.apply(row.data(), row.size())) {
                        badSource = true;
                        return false;
                    }
                }
                if (!straightened)
                    edits.apply(row.data(), row.size(), nullptr);
                return true;
            };
            const auto consumeRow = [&](int y, const Row& composed) {
                if (retainPreview && measureHistogram)
                    rendered.histogram.add(composed.data(), composed.size());
                if (!compatibilityFullSize.isNull()) {
                    writeCompatibilitySrgb(compatibilityFullSize.scanLine(y), composed);
                }
                QElapsedTimer areaTimer;
                if (areaAndOutputNs)
                    areaTimer.start();
                sampler.add(y, composed, [&](int outputY, const Row& pixels) {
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
            };
            if (plan) {
                bool failedRead = false;
                const bool complete = imaging::spatialCompositionRows(*plan, recipe.noiseReduction, recipe.sharpening,
                    [&](int y, LinearRgb* pixels, std::size_t count) {
                        if (!readRow(y)) { failedRead = true; return; }
                        std::copy_n(row.data(), count, pixels);
                    },
                    [&](int y, const LinearRgb*, const LinearRgb* pixels, std::size_t count) {
                        std::copy_n(pixels, count, filtered.data());
                        consumeRow(y, filtered);
                    }, [&] { return failedRead || interrupted(); });
                if (!complete && !badSource) return {};
            }
            else {
                for (int y = 0; y < size.height(); ++y) {
                    if (!readRow(y)) {
                        if (badSource) break;
                        return {};
                    }
                    consumeRow(y, row);
                }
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
            if (recipe.negative) return {};
            source.emplace(imaging::sourceColorConversion({ true, {} }));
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

    static QImage compatibilityInput(QImage image, bool linearInput)
    {
        const QColorSpace srgb { QColorSpace::SRgb };
        if (!linearInput && image.colorSpace().isValid() && image.colorSpace() != srgb)
            image = image.convertedToColorSpace(srgb);
        return image;
    }

    ManagedRenderResult renderStraightenedCompatibilityPhoto(QImage encoded, bool linearInput,
        const EditRecipe& recipe, int maxEdge, bool retainPreview, bool measureHistogram)
    {
        encoded = compatibilityInput(std::move(encoded), linearInput);
        return renderWorkingPhoto(encoded, {}, nullptr, recipe, maxEdge, retainPreview,
            std::nullopt, nullptr, {}, nullptr, measureHistogram, {}, nullptr,
            linearInput && recipe.version != RecipeVersion::Legacy);
    }

    ManagedRenderResult renderStraighteningDraft(
        const WorkingPreview& base, QSize fullCrop, StraighteningAngle angle, UserRotation rotation)
    {
        const auto geometry = straighteningGeometry(fullCrop.width(), fullCrop.height(), angle);
        if (!geometry || base.size.isEmpty())
            return {};
        const QSize composition = swapsAxes(rotation) ? QSize(geometry->height, geometry->width)
                                                      : QSize(geometry->width, geometry->height);
        auto target = composition;
        if (std::max(target.width(), target.height()) > 448)
            target.scale(448, 448, Qt::KeepAspectRatio);
        target = target.expandedTo({ 1, 1 });
        ManagedRenderResult result;
        result.image = QImage(target, QImage::Format_RGB888);
        if (result.image.isNull())
            return {};
        auto working = std::make_shared<WorkingPreview>();
        working->size = target;
        working->pixels.resize(static_cast<std::size_t>(target.width()) * target.height());
        const auto output = imaging::IccTransform::create(
            imaging::workingRommProfile(), imaging::canonicalSrgbProfile(), true);
        if (!output)
            return {};
        Row row(target.width());
        const auto at = [&](int x, int y) {
            return base.pixels[static_cast<std::size_t>(y) * base.size.width() + x];
        };
        for (int y = 0; y < target.height(); ++y) {
            for (int x = 0; x < target.width(); ++x) {
                const double dx = (x + 0.5) * composition.width() / target.width() - 0.5;
                const double dy = (y + 0.5) * composition.height() / target.height() - 0.5;
                double ux = dx, uy = dy;
                switch (rotation) {
                case UserRotation::Clockwise90:
                    ux = dy;
                    uy = geometry->height - 1 - dx;
                    break;
                case UserRotation::Clockwise180:
                    ux = geometry->width - 1 - dx;
                    uy = geometry->height - 1 - dy;
                    break;
                case UserRotation::Clockwise270:
                    ux = geometry->width - 1 - dy;
                    uy = dx;
                    break;
                default:
                    break;
                }
                const auto source = geometry->source(ux, uy);
                // Draft texels already average source areas. Keep their centre
                // coordinates within the reduced raster while preserving exact framing.
                const auto sx
                    = std::clamp((source.x + 0.5) * base.size.width() / fullCrop.width() - 0.5, 0.0,
                        base.size.width() - 1.0);
                const auto sy
                    = std::clamp((source.y + 0.5) * base.size.height() / fullCrop.height() - 0.5,
                        0.0, base.size.height() - 1.0);
                const int ix = static_cast<int>(sx), iy = static_cast<int>(sy);
                const auto a = at(ix, iy), b = at(std::min(ix + 1, base.size.width() - 1), iy);
                const auto c = at(ix, std::min(iy + 1, base.size.height() - 1)),
                           d = at(std::min(ix + 1, base.size.width() - 1),
                               std::min(iy + 1, base.size.height() - 1));
                const double tx = sx - ix, ty = sy - iy;
                const auto mix = [&](float a, float b, float c, float d) {
                    return static_cast<float>(
                        (a * (1 - tx) + b * tx) * (1 - ty) + (c * (1 - tx) + d * tx) * ty);
                };
                row[x] = { mix(a.red, b.red, c.red, d.red), mix(a.green, b.green, c.green, d.green),
                    mix(a.blue, b.blue, c.blue, d.blue) };
            }
            std::copy(row.begin(), row.end(),
                working->pixels.begin() + static_cast<std::size_t>(y) * target.width());
            if (!output->apply(row.data(), row.size()))
                return {};
            writeEncoded(result.image.scanLine(y), row);
        }
        result.image.setColorSpace(QColorSpace { QColorSpace::SRgb });
        result.canonical = std::move(working);
        return result;
    }

    FilmNegative::Base sampleFilmBase(const PhotoPreviewResult& source, CropEdges patch)
    {
        const auto size=source.fullRasterSize();
        if(!source.source || source.proxy || !source.hasManagedRgb()
            || (!source.rawRaster && !source.decodedAtNativeSize) || !patch.fits(size.width(),size.height()))
            throw std::invalid_argument("Film-base sampling requires a verified full-resolution source.");
        std::optional<imaging::SourceColorConversion> input;
        if(!source.rawRaster) {
            const bool fallback=source.source->inputProfile && source.source->inputProfile->status==imaging::InputProfileStatus::InvalidProfileFallbackSRGB;
            input.emplace(imaging::sourceColorConversion(fallback ? imaging::ProfileInput{true,{}} : *source.embeddedProfile));
            if(!source.source->inputProfile || !(input->identity == *source.source->inputProfile))
                throw std::runtime_error("Film-base input profile does not match the verified source.");
        }
        FilmNegative::Base sum{};
        Row row(patch.right-patch.left);
        for(int y=patch.top;y<patch.bottom;++y) {
            if(interrupted()) throw std::runtime_error("Film-base sampling cancelled.");
            if(source.rawRaster)
                std::copy_n(source.rawRaster->pixels.data()+std::size_t(y)*size.width()+patch.left,row.size(),row.data());
            else {
                for(std::size_t x=0;x<row.size();++x) {
                    const auto rgb=source.raster.pixel(patch.left+int(x),y);
                    row[x]={qRed(rgb)/255.f,qGreen(rgb)/255.f,qBlue(rgb)/255.f};
                }
                if(!input->transform.apply(row.data(),row.size())) throw std::runtime_error("Film-base input transform failed.");
            }
            for(const auto pixel:row) {
                const std::array<float,3> values{pixel.red,pixel.green,pixel.blue};
                for(std::size_t c=0;c<3;++c) {
                    if(!std::isfinite(values[c]) || values[c]<=0) throw std::invalid_argument("Film-base patch contains a nonpositive or invalid component.");
                    sum[c]+=values[c];
                }
            }
        }
        const double count=double(row.size())*(patch.bottom-patch.top);
        for(auto& v:sum) v/=count;
        return sum;
    }

    ManagedRenderResult renderTonalDraft(const PhotoPreviewResult& source)
    {
        if (!source.source || !source.hasRaster() || !source.cropMatches() || !source.negativeMatches())
            return {};
        const auto& recipe = source.recipe;
        // Spatial drafts use the same native neighborhood and a smaller final
        // display target. Never apply a scaled-radius approximation to a proxy.
        if (!recipe.noiseReduction.neutral() || !recipe.sharpening.neutral()) {
            if (!source.hasManagedRgb()) return {};
            const imaging::ProfileInput fallback { true, {} }, none {};
            const bool useFallback = source.source->inputProfile
                && source.source->inputProfile->status == imaging::InputProfileStatus::InvalidProfileFallbackSRGB;
            const auto& input = useFallback ? fallback : source.embeddedProfile ? *source.embeddedProfile : none;
            return renderWorkingPhoto(source.raster, input, source.rawRaster.get(), recipe, 320,
                true, true, nullptr, {}, nullptr, false);
        }
        const auto full = source.fullRasterSize();
        const auto bounds
            = recipe.crop ? recipe.crop->edges() : CropEdges { 0, 0, full.width(), full.height() };
        const auto geometry = straighteningGeometry(
            bounds.right - bounds.left, bounds.bottom - bounds.top, recipe.straightening);
        if (!geometry)
            return {};
        const auto composition = source.compositionSize();
        auto target = composition;
        if (std::max(target.width(), target.height()) > 320)
            target = target.scaled(320, 320, Qt::KeepAspectRatio).expandedTo({ 1, 1 });
        ManagedRenderResult result;
        result.image = QImage(target, QImage::Format_RGB888);
        if (result.image.isNull())
            return {};
        auto preview = std::make_shared<WorkingPreview>();
        preview->size = target;
        preview->pixels.resize(static_cast<std::size_t>(target.width()) * target.height());
        const bool compatibility = !source.hasManagedRgb();
        const auto legacy = compatibility && recipe.version == RecipeVersion::Legacy
            ? std::optional(imaging::legacyExposureLevels(recipe.exposure))
            : std::nullopt;
        const auto& encoded = source.raster;
        const QColorSpace srgb { QColorSpace::SRgb };
        const auto compatibilityTransform = compatibility && !source.linearInput
                && encoded.colorSpace().isValid() && encoded.colorSpace() != srgb
            ? std::optional(encoded.colorSpace().transformationToColorSpace(srgb)) : std::nullopt;
        std::optional<imaging::SourceColorConversion> conversion;
        if (!source.rawRaster && !compatibility) {
            const bool fallback = source.source->inputProfile
                && source.source->inputProfile->status
                    == imaging::InputProfileStatus::InvalidProfileFallbackSRGB;
            conversion.emplace(
                imaging::sourceColorConversion(fallback ? imaging::ProfileInput { true, {} }
                        : source.embeddedProfile        ? *source.embeddedProfile
                                                        : imaging::ProfileInput {}));
        }
        if (recipe.negative && recipe.negative->profileIdentity()!=negativeProfileKey(
                conversion ? std::optional(conversion->identity) : std::nullopt, bool(source.rawRaster))) return {};
        auto output = imaging::IccTransform::create(
            imaging::workingRommProfile(), imaging::canonicalSrgbProfile(), true);
        if (!output)
            return {};
        const imaging::ScanlineEdits edits(recipe);
        Row row(target.width());
        // Draft-only point sampling at the centres of the reduced composition.
        // The committed path continues to edit every native source pixel before resampling.
        for (int y = 0; y < target.height(); ++y) {
            if (interrupted())
                return {};
            const int oy = static_cast<int>((y + 0.5) * composition.height() / target.height());
            for (int x = 0; x < target.width(); ++x) {
                const int ox = static_cast<int>((x + 0.5) * composition.width() / target.width());
                const auto rotated = rotationSourcePixel(
                    ox, oy, geometry->width, geometry->height, recipe.rotation);
                const auto point = geometry->source(rotated.x, rotated.y);
                const int sx = bounds.left + static_cast<int>(std::floor(point.x + 0.5));
                const int sy = bounds.top + static_cast<int>(std::floor(point.y + 0.5));
                if (source.rawRaster) {
                    row[x] = source.rawRaster
                                 ->pixels[static_cast<std::size_t>(sy) * full.width() + sx];
                }
                else if (compatibility && source.linearInput && !legacy) {
                    const auto code
                        = reinterpret_cast<const QRgba64*>(encoded.constScanLine(sy))[sx];
                    row[x] = { code.red() / 65535.0f, code.green() / 65535.0f,
                        code.blue() / 65535.0f };
                }
                else {
                    auto code = encoded.pixel(sx, sy);
                    if (compatibilityTransform)
                        code = compatibilityTransform->map(code);
                    if (legacy) {
                        row[x] = { static_cast<float>((*legacy)[qRed(code)].linear),
                            static_cast<float>((*legacy)[qGreen(code)].linear),
                            static_cast<float>((*legacy)[qBlue(code)].linear) };
                    }
                    else if (compatibility) {
                        row[x] = { imaging::decodeSrgb(qRed(code) / 255.0f),
                            imaging::decodeSrgb(qGreen(code) / 255.0f),
                            imaging::decodeSrgb(qBlue(code) / 255.0f) };
                    }
                    else {
                        row[x]
                            = { qRed(code) / 255.0f, qGreen(code) / 255.0f, qBlue(code) / 255.0f };
                    }
                }
            }
            if (conversion && !conversion->transform.apply(row.data(), row.size()))
                return {};
            if (legacy) {
                imaging::applyHighlightsShadows(
                    row.data(), row.size(), recipe.highlightsShadows, true);
                imaging::applySaturationVibrance(row.data(), row.size(), recipe.saturationVibrance, true);
            }
            else
                edits.apply(row.data(), row.size(), nullptr, compatibility);
            if (compatibility)
                for (auto& pixel : row)
                    pixel = imaging::linearSrgbToRomm(pixel);
            std::copy(row.begin(), row.end(),
                preview->pixels.begin() + static_cast<std::size_t>(y) * target.width());
            if (!output->apply(row.data(), row.size()))
                return {};
            writeEncoded(result.image.scanLine(y), row);
        }
        result.image.setColorSpace(QColorSpace { QColorSpace::SRgb });
        result.canonical = std::move(preview);
        return result;
    }

    QImage renderEditedThumbnail(
        const PhotoPreviewResult& source, int edge, qint64* areaAndOutputNs)
    {
        if (!source.source || !source.hasRaster() || edge <= 0 || !source.cropMatches() || !source.negativeMatches())
            return { };
        // Color v1 fixes media-relative ICC with black point compensation.
        if (source.hasManagedRgb() && source.interpretation.managesEncodedRgb()) {
            static const imaging::ProfileInput noProfile;
            return renderWorkingPhoto(source.raster,
                source.embeddedProfile ? *source.embeddedProfile : noProfile,
                source.rawRaster.get(), source.recipe, edge, false, true, areaAndOutputNs)
                .image;
        }
        if ((!source.recipe.noiseReduction.neutral() || !source.recipe.sharpening.neutral()) && !source.hasManagedRgb()) return {};
        if (source.recipe.straightening.centidegrees()) {
            if (source.rawRaster)
                return renderWorkingPhoto({}, {}, source.rawRaster.get(), source.recipe, edge, false,
                    std::nullopt, areaAndOutputNs).image;
            return renderStraightenedCompatibilityPhoto(source.raster, source.linearInput, source.recipe, edge, false).image;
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

    QImage qualifyStraighteningImage(const PhotoPreviewResult& source, int edge,
        imaging::StraighteningKernel kernel, qint64* interpolationNs)
    {
        if (!source.hasManagedRgb() || !source.cropMatches() || !source.negativeMatches() || !source.recipe.straightening.centidegrees()) return {};
        const imaging::ProfileInput empty {};
        return renderWorkingPhoto(source.raster, source.embeddedProfile ? *source.embeddedProfile : empty,
            source.rawRaster.get(), source.recipe, edge, false, true, nullptr, {}, nullptr, false,
            {}, nullptr, std::nullopt, kernel, interpolationNs).image;
    }

    QImage renderPreviewRegion(const PhotoPreviewResult& source, QRect region,
        const imaging::ProfileInput& monitor)
    {
        if (!source.source || !source.hasRaster() || !source.cropMatches() || !source.negativeMatches() || region.isEmpty())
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
        if ((!source.recipe.noiseReduction.neutral() || !source.recipe.sharpening.neutral()) && !source.hasManagedRgb()) return {};
        if (source.recipe.straightening.centidegrees()) {
            const auto input = compatibilityInput(source.raster, source.linearInput);
            return renderWorkingPhoto(input, {}, nullptr, source.recipe, 0, false, std::nullopt,
                nullptr, {}, nullptr, false, region, associated ? &display.transform : nullptr,
                source.linearInput && source.recipe.version != RecipeVersion::Legacy).image;
        }
        const auto crop = source.recipe.crop ? source.recipe.crop->edges() : CropEdges {
            0, 0, source.raster.width(), source.raster.height() };
        QSize composition { crop.right - crop.left, crop.bottom - crop.top };
        if (swapsAxes(source.recipe.rotation))
            composition.transpose();
        if (!QRect(QPoint {}, composition).contains(region))
            return {};
        const auto selection = rotateEdges({ region.x(), region.y(), region.x() + region.width(),
            region.y() + region.height() }, composition.width(), composition.height(), inverse(source.recipe.rotation));
        auto recipe = source.recipe;
        recipe.crop.reset();
        auto encoded = renderPhoto(source.raster.copy(crop.left + selection.left, crop.top + selection.top,
            selection.right - selection.left, selection.bottom - selection.top),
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
