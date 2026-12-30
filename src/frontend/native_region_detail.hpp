#pragma once

#include "frontend/native_region.hpp"
#include "frontend/managed_render.hpp"
#include "imaging/scanline_edits.hpp"
#include "imaging/sharpening.hpp"
#include "imaging/straightening.hpp"

#include <QElapsedTimer>

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <utility>
#include <vector>

namespace afterimage::frontend::native_detail {
    using imaging::LinearRgb;

    // Use the same canonical source interpretation,
    // scanline edits, geometry mapping and Catmull-Rom sampler as managed_render.
    // No developed full-frame copy; arbitrary straightening uses small source blocks.
    class PreSpatialReader final {
    public:
        explicit PreSpatialReader(const PhotoPreviewResult& source)
            : source_(source), edits_(source.recipe)
        {
            const auto full = source.fullRasterSize();
            bounds_ = source.recipe.crop ? source.recipe.crop->edges()
                                         : CropEdges { 0, 0, full.width(), full.height() };
            geometry_ = straighteningGeometry(bounds_.right - bounds_.left,
                bounds_.bottom - bounds_.top, source.recipe.straightening);
            if (!geometry_)
                throw std::invalid_argument("Invalid pre-spatial geometry.");
            if (!source.rawRaster) {
                const bool fallback = source.source->inputProfile
                    && source.source->inputProfile->status
                        == imaging::InputProfileStatus::InvalidProfileFallbackSRGB;
                const imaging::ProfileInput substitute { fallback, {} };
                input_.emplace(imaging::sourceColorConversion(
                    !fallback && source.embeddedProfile ? *source.embeddedProfile : substitute));
                if (!source.source->inputProfile
                    || !(input_->identity == *source.source->inputProfile))
                    throw std::runtime_error("Unverified pre-spatial input profile.");
            }
        }
        template <typename Cancel> bool fill(QRect rect, LinearRgb* destination, Cancel&& cancel)
        {
            const QRect domain(QPoint {}, source_.compositionSize());
            if (rect.isEmpty() || !domain.contains(rect))
                throw std::invalid_argument("Region outside verified composition.");
            if (source_.recipe.straightening.centidegrees() == 0) {
                for (int y = 0; y < rect.height(); ++y) {
                    if (cancel())
                        return false;
                    auto* row = destination + std::size_t(y) * rect.width();
                    if (source_.rawRaster && source_.recipe.rotation == UserRotation::Identity) {
                        const auto offset
                            = std::size_t(rect.top() + y + bounds_.top) * source_.rawRaster->width
                            + rect.left() + bounds_.left;
                        std::copy_n(source_.rawRaster->pixels.data() + offset, rect.width(), row);
                    }
                    else
                        for (int x = 0; x < rect.width(); ++x) {
                            const auto p = rotationSourcePixel(rect.left() + x, rect.top() + y,
                                geometry_->width, geometry_->height, source_.recipe.rotation);
                            row[x] = pixel(p.x + bounds_.left, p.y + bounds_.top);
                        }
                    edit(row, rect.width());
                }
                return !cancel();
            }
            const auto point = [&](int x, int y) {
                const auto p = rotationSourcePixel(
                    x, y, geometry_->width, geometry_->height, source_.recipe.rotation);
                return geometry_->source(p.x, p.y);
            };
            constexpr int tileWidth = 32, tileHeight = 16;
            std::vector<LinearRgb> block;
            for (int top = rect.top(); top <= rect.bottom(); top += tileHeight)
                for (int left = rect.left(); left <= rect.right(); left += tileWidth) {
                    if (cancel())
                        return false;
                    const int right = std::min(rect.right(), left + tileWidth - 1),
                              bottom = std::min(rect.bottom(), top + tileHeight - 1);
                    const auto a = point(left, top), b = point(right, top), c = point(left, bottom),
                               d = point(right, bottom);
                    const int x0 = int(std::floor(std::min({ a.x, b.x, c.x, d.x }))) - 1,
                              y0 = int(std::floor(std::min({ a.y, b.y, c.y, d.y }))) - 1;
                    const int x1 = int(std::floor(std::max({ a.x, b.x, c.x, d.x }))) + 2,
                              y1 = int(std::floor(std::max({ a.y, b.y, c.y, d.y }))) + 2;
                    if (x0 < 0 || y0 < 0 || x1 >= geometry_->inputWidth
                        || y1 >= geometry_->inputHeight)
                        throw std::runtime_error("Straightening sample outside source crop.");
                    const int stride = x1 - x0 + 1;
                    block.resize(std::size_t(stride) * (y1 - y0 + 1));
                    for (int y = y0; y <= y1; ++y) {
                        auto* row = block.data() + std::size_t(y - y0) * stride;
                        for (int x = x0; x <= x1; ++x)
                            row[x - x0] = pixel(x + bounds_.left, y + bounds_.top);
                        edit(row, stride);
                    }
                    for (int y = top; y <= bottom; ++y)
                        for (int x = left; x <= right; ++x) {
                            const auto p = point(x, y);
                            destination[std::size_t(y - rect.top()) * rect.width() + x
                                - rect.left()]
                                = imaging::sampleStraightened(p.x, p.y, [&](int sx, int sy) {
                                      return block[std::size_t(sy - y0) * stride + sx - x0];
                                  });
                        }
                }
            return !cancel();
        }

    private:
        LinearRgb pixel(int x, int y) const
        {
            if (source_.rawRaster)
                return source_.rawRaster->pixels[std::size_t(y) * source_.rawRaster->width + x];
            const auto p = source_.raster.pixel(x, y);
            return { qRed(p) / 255.f, qGreen(p) / 255.f, qBlue(p) / 255.f };
        }
        void edit(LinearRgb* row, int count)
        {
            if (input_ && !input_->transform.apply(row, count))
                throw std::runtime_error("Pre-spatial source transform failed.");
            edits_.apply(row, count, nullptr);
        }
        const PhotoPreviewResult& source_;
        imaging::ScanlineEdits edits_;
        CropEdges bounds_ {};
        std::optional<StraighteningGeometry> geometry_;
        std::optional<imaging::SourceColorConversion> input_;
    };

    // `required` is the requested region expanded by the exact filter support
    // and clipped against the native composition. Either read from an admitted
    // contiguous patch or pull canonical strips; both paths filter the same rows.
    inline void filterPatch(QRect region, QRect required, Sharpening settings, QRect cachedRect,
        const LinearRgb* cached, PreSpatialReader* reader, const imaging::IccTransform& transform,
        const std::function<bool()>& stop, NativeRegionResult& result)
    {
        QImage image(region.size(), QImage::Format_RGB888);
        if (image.isNull()) {
            result.rejected = true;
            return;
        }

        // The filter sees the same ordered rows with and without storage.
        // Only returned inner pixels are converted, so a patch edge can
        // contribute a reflected sample solely at a true composition edge.
        constexpr int stripRows = 16;
        std::vector<LinearRgb> strip;
        int first = 0, end = 0;
        bool interrupted = false;
        double sourceMs = 0, iccMs = 0;
        const auto read = [&](int y, LinearRgb* dst, std::size_t count) {
            if (cached) {
                const std::size_t offset
                    = std::size_t(required.y() + y - cachedRect.y()) * cachedRect.width()
                    + required.x() - cachedRect.x();
                std::copy_n(cached + offset, count, dst);
                return;
            }
            if (y == end) {
                QElapsedTimer input;
                input.start();
                first = y;
                end = std::min(first + stripRows, required.height());
                strip.resize(count * (end - first));
                interrupted = !reader->fill(
                    QRect(required.x(), required.y() + first, required.width(), end - first),
                    strip.data(), stop);
                sourceMs += input.nsecsElapsed() / 1e6;
            }
            std::copy_n(strip.data() + count * (y - first), count, dst);
        };
        frontend::WorkingPreview block;
        block.pixels.resize(std::size_t(stripRows) * region.width());
        const auto write = [&](int y, const LinearRgb*, const LinearRgb* pixels, std::size_t) {
            const int outputY = required.y() + y - region.y();
            if (outputY < 0 || outputY >= region.height())
                return;
            const int line = outputY % stripRows;
            std::copy_n(pixels + (region.x() - required.x()), region.width(),
                block.pixels.data() + std::size_t(line) * region.width());
            ++result.rows;
            if (line + 1 < stripRows && outputY + 1 < region.height())
                return;
            QElapsedTimer display;
            display.start();
            block.size = { region.width(), line + 1 };
            const auto encoded = frontend::transformDisplay(block, transform);
            if (encoded.isNull())
                throw std::runtime_error("Native region display conversion failed.");
            for (int i = 0; i <= line; ++i)
                std::copy_n(encoded.constScanLine(i), 3 * region.width(),
                    image.scanLine(outputY - line + i));
            iccMs += display.nsecsElapsed() / 1e6;
        };
        QElapsedTimer stage;
        stage.start();
        const bool complete = imaging::sharpenCompositionRows(required.width(),
            required.height(), settings, read, write, [&] { return interrupted || stop(); });
        result.filterMs += std::max(0., stage.nsecsElapsed() / 1e6 - sourceMs - iccMs);
        result.prepareMs += sourceMs;
        result.displayMs += iccMs;
        if (complete && !interrupted && !stop() && result.rows == region.height())
            result.image = std::move(image);
    }
}
