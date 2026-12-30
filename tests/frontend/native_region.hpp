#pragma once

#include "spatial_region.hpp"
#include "core/file_hasher.hpp"
#include "imaging/sharpening.hpp"
#include "../qualification/adaptive_admission.hpp"
#include <utility>

#include <functional>
#include <list>

namespace afterimage::qualification {
    struct NativeRegionResult {
        QImage image;
        double prepareMs = 0, filterMs = 0, displayMs = 0, transformSetupMs = 0;
        std::size_t scratchBytes = 0, cacheBytes = 0;
        int hits = 0, misses = 0, evictions = 0, rows = 0;
        bool rejected = false, fallback = false;
    };

    // One worker owns this disposable LRU and its monitor transform. The caller
    // retains the already admitted and verified source for the duration of render.
    class NativeRegionEvaluator final {
    public:
        static constexpr int patchWidth = 256, patchHeight = 192;
        // Peak explicit pixel payload: 19 sharpening rows (RGB and two doubles),
        // output row, 16-row reader and display strips, straightening block,
        // RGB888 delivery image, transform row and strip, plus bookkeeping.
        static constexpr std::size_t scratchReserve = 512 * 1024;

        // Only --memory-study opts in. Keep the existing fixed-cache experiment
        // available for comparison, including its original entry limit.
        void beginAdaptive(QRect viewport, bool selective = true, std::size_t simulatedLimit = 0,
            memory::Startup startup = memory::Startup::Conservative)
        {
            clear();
            if (viewport.isEmpty())
                throw std::invalid_argument("Empty memory study viewport");
            adaptive_ = std::make_unique<Adaptive>(viewport, selective, simulatedLimit, startup);
        }
        std::size_t adaptiveTarget() const { return adaptive_->ledger.target(); }
        std::size_t adaptiveCharged() const { return adaptive_->ledger.charged(); }
        std::size_t adaptiveEntries() const { return adaptive_->ledger.entries(); }
        std::size_t adaptiveDemand() const { return adaptive_->demand; }
        void simulatePressure(bool pressure) { adaptive_->pressure = pressure; }
        void failNextFill() { adaptive_->fail = true; }

        void clear()
        {
            entries_.clear();
            retained_ = 0;
            identity_.reset();
            monitor_.reset();
            monitorDigest_.reset();
        }

        NativeRegionResult render(const PhotoPreviewResult& source, std::uint64_t verificationEpoch,
            QRect region, const imaging::ProfileInput& monitor, bool useCache,
            const std::function<bool()>& cancelled,
            std::size_t memoryBudgetBytes = 16 * 1024 * 1024)
        {
            NativeRegionResult result;
            const auto stop = [&] { return cancelled && cancelled(); };
            auto key = verifiedPreSpatialIdentity(source, verificationEpoch);
            if (!key || !(source.source->interpretation == source.interpretation)
                || source.incompatibleCrop || source.incompatibleNegative
                || source.incompatibleStraightening || memoryBudgetBytes < scratchReserve) {
                clear();
                result.rejected = true;
                return result;
            }
            const QRect domain(QPoint {}, key->compositionSize);
            if (region.isEmpty() || region.width() > patchWidth || region.height() > patchHeight
                || !domain.contains(region)) {
                result.rejected = true;
                return result;
            }
            if (!identity_ || !(*identity_ == *key)) {
                result.evictions = int(entries_.size());
                entries_.clear();
                retained_ = 0;
                identity_ = std::move(key);
            }
            const std::size_t budget = !useCache ? 0 : adaptive_ ? adaptive_->refresh()
                : std::min(spatialCacheBudget, memoryBudgetBytes - scratchReserve);
            evictTo(budget, result);
            result.cacheBytes = retained_;
            if (stop())
                return result;

            const auto settings = source.recipe.sharpening;
            const int radius = settings.neutral() ? 0 : settings.support();
            const auto expanded = [&](int halo) {
                return region.adjusted(-halo, -halo, halo, halo).intersected(domain);
            };
            const QRect required = expanded(radius);
            // Reserve the maximum sharpening support even for a neutral Before
            // patch. Radius and amount changes never alter pre-spatial pixels.
            const QRect prepared = expanded(Sharpening(100, 30, 0).support());
            QElapsedTimer stage;
            stage.start();
            const Entry* entry = nullptr;
            std::optional<PreSpatialReader> reader;
            if (useCache) {
                auto found = std::find_if(entries_.begin(), entries_.end(),
                    [&](const Entry& item) { return item.rect.contains(required); });
                if (found != entries_.end()) {
                    entries_.splice(entries_.begin(), entries_, found);
                    entry = &entries_.front();
                    ++result.hits;
                }
                else {
                    ++result.misses;
                    const auto cost = byteCount(prepared) + (adaptive_ ? memory::entryOverhead : 0);
                    // In a centre-first pass, keep the first useful subset instead
                    // of immediately evicting it for the next cold edge patch.
                    if (cost <= budget && (!adaptive_ || adaptive_->viewport.contains(region))) {
                        if (!adaptive_ || !adaptive_->selective)
                            evictTo(budget - cost, result);
                        if (!adaptive_ && entries_.size() == maxEntries)
                            evictOne(result);
                        reader.emplace(source);
                        try {
                            Entry fresh { prepared, {}, {} };
                            if (adaptive_)
                                fresh.lease = adaptive_->ledger.acquire(cost);
                            if (!adaptive_ || fresh.lease) {
                                if (adaptive_ && std::exchange(adaptive_->fail, false))
                                    throw std::bad_alloc();
                                fresh.pixels = std::make_unique<LinearRgb[]>(
                                    PreSpatialCache::pixels(prepared));
                                if (!reader->fill(prepared, fresh.pixels.get(), stop) || stop()) {
                                    result.prepareMs = stage.nsecsElapsed() / 1e6;
                                    result.cacheBytes = retained_;
                                    return result;
                                }
                                if (fresh.lease)
                                    fresh.lease->filled();
                                entries_.push_front(std::move(fresh));
                                retained_ += byteCount(prepared);
                                entry = &entries_.front();
                            }
                        } catch (const std::bad_alloc&) {
                            if (!adaptive_)
                                throw;
                            adaptive_->ledger.allocationFailed();
                            evictTo(0, result);
                        }
                    }
                    result.fallback = !entry;
                }
            }
            if (!entry)
                reader.emplace(source);
            result.prepareMs = stage.nsecsElapsed() / 1e6;
            result.cacheBytes = retained_;
            if (stop())
                return result;

            stage.restart();
            const auto digest = monitor.present
                ? std::optional<FileHash>(hashBytes(monitor.bytes.data(), monitor.bytes.size()))
                : std::nullopt;
            if (!monitor_ || monitorDigest_ != digest) {
                monitor_.emplace(imaging::monitorColorConversion(monitor));
                monitorDigest_ = digest;
            }
            result.transformSetupMs = stage.nsecsElapsed() / 1e6;
            result.displayMs = result.transformSetupMs;
            QImage image(region.size(), QImage::Format_RGB888);
            if (image.isNull()) {
                result.rejected = true;
                return result;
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
                if (entry) {
                    const std::size_t offset
                        = std::size_t(required.y() + y - entry->rect.y()) * entry->rect.width()
                        + required.x() - entry->rect.x();
                    std::copy_n(entry->pixels.get() + offset, count, dst);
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
                const auto encoded = frontend::transformDisplay(block, monitor_->transform);
                if (encoded.isNull())
                    throw std::runtime_error("Native region display conversion failed.");
                for (int i = 0; i <= line; ++i)
                    std::copy_n(encoded.constScanLine(i), 3 * region.width(),
                        image.scanLine(outputY - line + i));
                iccMs += display.nsecsElapsed() / 1e6;
            };
            stage.restart();
            const bool complete = imaging::sharpenCompositionRows(required.width(),
                required.height(), settings, read, write, [&] { return interrupted || stop(); });
            result.filterMs = std::max(0., stage.nsecsElapsed() / 1e6 - sourceMs - iccMs);
            result.prepareMs += sourceMs;
            result.displayMs += iccMs;
            result.scratchBytes = scratchReserve;
            if (complete && !interrupted && !stop() && result.rows == region.height())
                result.image = std::move(image);
            return result;
        }

    private:
        struct Adaptive {
            QRect viewport;
            bool selective, pressure = false, fail = false;
            memory::SteadyClock clock;
            memory::Observer observer;
            memory::Admission ledger;
            memory::Plan plan;
            const memory::Bytes demand;
            std::optional<memory::Time> last;

            Adaptive(QRect view, bool keep, std::size_t limit, memory::Startup startup)
                : viewport(view)
                , selective(keep)
                , ledger(clock, 10, startup)
                , plan(memory::regionPlan(view.width(), view.height()))
                , demand(plan.bytes)
            {
                if (limit)
                    plan.bytes = std::min(plan.bytes, memory::Bytes(limit));
            }

            std::size_t refresh()
            {
                if (pressure || !last || clock.now() - *last >= std::chrono::seconds(1)) {
                    const auto sample = observer.observe(clock);
                    auto reading = sample.value;
                    reading.pressure |= pressure;
                    ledger.update({ sample.sampled, reading }, { scratchReserve, scratchReserve }, plan);
                    last = sample.sampled;
                }
                return ledger.target();
            }
        };
        std::unique_ptr<Adaptive> adaptive_;
        struct Entry {
            QRect rect;
            memory::Admission::Lease lease;
            std::unique_ptr<LinearRgb[]> pixels;
        };
        static std::size_t byteCount(QRect rect)
        {
            return PreSpatialCache::pixels(rect) * sizeof(LinearRgb);
        }
        void evictOne(NativeRegionResult& result)
        {
            retained_ -= byteCount(entries_.back().rect);
            entries_.pop_back();
            ++result.evictions;
        }
        void evictTo(std::size_t limit, NativeRegionResult& result)
        {
            while (!entries_.empty() && (adaptive_ ? adaptiveCharged() : retained_) > limit)
                evictOne(result);
        }
        static constexpr std::size_t maxEntries = 32;
        std::list<Entry> entries_;
        std::size_t retained_ = 0;
        std::optional<PreSpatialIdentity> identity_;
        std::optional<imaging::MonitorColorConversion> monitor_;
        std::optional<FileHash> monitorDigest_;
    };
}
