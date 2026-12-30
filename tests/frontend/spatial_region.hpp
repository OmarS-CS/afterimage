#pragma once

#include "noise_study.hpp"
#include "frontend/native_region_detail.hpp"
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

    using frontend::PreSpatialIdentity;
    using frontend::verifiedPreSpatialIdentity;
    using frontend::native_detail::PreSpatialReader;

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
