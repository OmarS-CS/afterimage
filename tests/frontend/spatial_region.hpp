#pragma once

#include "noise_study.hpp"
#include "frontend/managed_render.hpp"
#include "frontend/photo_preview.hpp"
#include "imaging/scanline_edits.hpp"
#include "imaging/straightening.hpp"

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>

namespace afterimage::qualification {
    using frontend::PhotoPreviewResult;
    using frontend::SourceRevision;
    using imaging::LinearRgb;

    struct SpatialParameters {
        NoiseSettings noise { 0, 0, 2, .02, .03 };
        Sharpening sharpen {};
        int halo() const noexcept
        {
            return (noise.neutral() ? 0 : 2 * noise.radius)
                + (sharpen.neutral() ? 0 : sharpen.support());
        }
    };
    constexpr int maximumSpatialHalo = 2 * 4 + 9;
    constexpr std::size_t spatialPixelBudget = 1024 * 1024;
    constexpr std::size_t spatialCacheBudget = spatialPixelBudget * sizeof(LinearRgb);

    struct PreSpatialIdentity {
        SourceRevision source;
        EditRecipe recipe;
        QSize nativeSize, compositionSize;
        std::uint64_t verificationEpoch;
        int representation = 1; // signed canonical linear ROMM float32, upright composition
        bool operator==(const PreSpatialIdentity& rhs) const noexcept
        {
            return source == rhs.source && recipe == rhs.recipe && nativeSize == rhs.nativeSize
                && compositionSize == rhs.compositionSize
                && verificationEpoch == rhs.verificationEpoch
                && representation == rhs.representation;
        }
    };
    inline std::optional<PreSpatialIdentity> verifiedPreSpatialIdentity(
        const PhotoPreviewResult& source, std::uint64_t epoch)
    {
        if (!epoch || !source.complete || !source.source || source.proxy || !source.hasRaster()
            || !source.hasManagedRgb() || !source.interpretation.managesEncodedRgb()
            || (!source.rawRaster && !source.decodedAtNativeSize) || !source.cropMatches()
            || !source.negativeMatches() || source.compositionSize().isEmpty())
            return std::nullopt;
        auto recipe = source.recipe;
        recipe.sharpening = Sharpening {};
        return PreSpatialIdentity { *source.source, recipe, source.fullRasterSize(),
            source.compositionSize(), epoch };
    }

    // Qualification-only reader. Uses the same canonical source interpretation,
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
                input_.emplace(
                    imaging::sourceColorConversion(fallback ? imaging::ProfileInput { true, {} }
                            : source.embeddedProfile        ? *source.embeddedProfile
                                                            : imaging::ProfileInput {}));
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

    // Single-owner disposable memory. A miss drops old storage before preparing
    // a replacement. Obsolete/cancelled or unverified generations never reuse it.
    class PreSpatialCache final {
    public:
        template <typename Fill, typename Cancel>
        bool acquire(const std::optional<PreSpatialIdentity>& identity, QRect required, Fill&& fill,
            Cancel&& cancel, bool reuse = true)
        {
            if (!identity) {
                clear();
                return false;
            }
            if (cancel()) {
                if (key_ && !(*key_ == *identity))
                    clear();
                return false;
            }
            const QRect domain(QPoint {}, identity->compositionSize);
            if (required.isEmpty() || !domain.contains(required)
                || pixels(required) > spatialPixelBudget) {
                clear();
                return false;
            }
            if (reuse && key_ && *key_ == *identity && rect_.contains(required)) {
                ++hits;
                return true;
            }
            ++misses;
            clear();
            QRect allocation
                = reuse ? required.adjusted(-48, -48, 48, 48).intersected(domain) : required;
            if (pixels(allocation) > spatialPixelBudget)
                allocation = required;
            data_.resize(pixels(allocation));
            if (bytes() > spatialCacheBudget || !fill(allocation, data_.data(), cancel)
                || cancel()) {
                clear();
                return false;
            }
            rect_ = allocation;
            key_ = *identity;
            return true;
        }
        void read(QRect required, int y, LinearRgb* dst, std::size_t count) const
        {
            if (!key_ || !rect_.contains(required) || y < 0 || y >= required.height()
                || count != std::size_t(required.width()))
                throw std::runtime_error("Pre-spatial cache miss during traversal.");
            const auto offset = std::size_t(required.top() - rect_.top() + y) * rect_.width()
                + required.left() - rect_.left();
            std::copy_n(data_.data() + offset, count, dst);
        }
        void clear()
        {
            key_.reset();
            rect_ = QRect {};
            std::vector<LinearRgb>().swap(data_);
        }
        std::size_t bytes() const noexcept { return data_.capacity() * sizeof(LinearRgb); }
        static std::size_t pixels(QRect r) noexcept
        {
            return r.isEmpty() ? 0 : std::size_t(r.width()) * r.height();
        }
        int hits = 0, misses = 0;

    private:
        std::optional<PreSpatialIdentity> key_;
        QRect rect_;
        std::vector<LinearRgb> data_;
    };

    struct SpatialRun {
        bool complete = false;
        std::size_t scratch = 0;
        int rows = 0;
    };
    template <typename Reader, typename Sink, typename Cancel>
    SpatialRun runSpatialChain(
        QSize size, SpatialParameters params, Reader&& input, Sink&& sink, Cancel&& cancelled)
    {
        SpatialRun out;
        bool failed = false;
        auto reader = [&](int y, LinearRgb* dst, std::size_t n) { return input(y, dst, n); };
        auto stop = [&]() { return failed || cancelled(); };
        GuidedNoiseRows<decltype(reader), decltype(stop)> noise(
            size.width(), size.height(), params.noise, reader, stop);
        out.scratch = noise.scratchBytes();
        if (params.sharpen.neutral()) {
            std::vector<LinearRgb> row(size.width());
            out.scratch += row.capacity() * sizeof(LinearRgb);
            for (int y = 0; y < size.height(); ++y) {
                if (stop() || !noise.read(y, row.data(), row.size()))
                    return out;
                sink(y, row.data(), row.size());
                ++out.rows;
            }
            out.complete = !stop();
            return out;
        }
        const auto result = sharpenRows(
            size.width(), size.height(),
            { params.sharpen.amount(), params.sharpen.radiusTenths(),
                params.sharpen.thresholdThousandths(), SharpenHalo::SoftFivePercent },
            [&](int y, LinearRgb* dst, std::size_t n) {
                if (!noise.read(y, dst, n))
                    failed = true;
            },
            [&](int y, const LinearRgb*, const LinearRgb* p, std::size_t n) {
                if (!stop()) {
                    sink(y, p, n);
                    ++out.rows;
                }
            },
            stop);
        out.scratch += result.scratchBytes;
        out.complete = result.complete && !stop();
        return out;
    }

    struct SpatialRegionResult {
        QImage image;
        std::size_t cacheBytes = 0, scratchBytes = 0;
        double prepareMs = 0, filterMs = 0, displayMs = 0;
        int rows = 0;
    };
    template <typename Fill, typename Cancel>
    SpatialRegionResult spatialRegion(const std::optional<PreSpatialIdentity>& identity,
        QRect requested, SpatialParameters params, PreSpatialCache& cache, Fill&& fill,
        Cancel&& cancel, bool reuse = true, std::vector<LinearRgb>* working = nullptr)
    {
        SpatialRegionResult result;
        if (!identity) {
            cache.clear();
            return result;
        }
        if (cancel())
            return result;
        const QRect domain(QPoint {}, identity->compositionSize);
        if (!domain.contains(requested) || requested.isEmpty())
            return result;
        const int halo = params.halo();
        // Cache the maximum possible halo to make radius changes cache hits.
        const auto required = requested.adjusted(-halo, -halo, halo, halo).intersected(domain);
        const auto prepared = reuse ? requested
                                          .adjusted(-maximumSpatialHalo, -maximumSpatialHalo,
                                              maximumSpatialHalo, maximumSpatialHalo)
                                          .intersected(domain)
                                    : required;
        QElapsedTimer timer;
        timer.start();
        if (!cache.acquire(identity, prepared, fill, cancel, reuse))
            return result;
        result.prepareMs = timer.nsecsElapsed() / 1e6;
        result.cacheBytes = cache.bytes();
        std::vector<LinearRgb> output(PreSpatialCache::pixels(requested));
        timer.restart();
        const auto filtered = runSpatialChain(
            required.size(), params,
            [&](int y, LinearRgb* dst, std::size_t n) {
                cache.read(required, y, dst, n);
                return !cancel();
            },
            [&](int y, const LinearRgb* src, std::size_t) {
                int global = required.top() + y;
                if (global >= requested.top() && global <= requested.bottom())
                    std::copy_n(src + requested.left() - required.left(), requested.width(),
                        output.data() + std::size_t(global - requested.top()) * requested.width());
            },
            cancel);
        result.filterMs = timer.nsecsElapsed() / 1e6;
        result.rows = filtered.rows;
        result.scratchBytes = filtered.scratch + output.capacity() * sizeof(LinearRgb);
        if (!filtered.complete || cancel())
            return result;
        if (working)
            *working = output;
        timer.restart();
        result.image = noiseStudyImage(std::move(output), requested.size());
        result.displayMs = timer.nsecsElapsed() / 1e6;
        if (cancel())
            result.image = {};
        return result;
    }
}
