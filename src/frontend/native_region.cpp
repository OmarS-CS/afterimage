#include "frontend/native_region.hpp"

#include "core/file_hasher.hpp"
#include "frontend/native_region_detail.hpp"

#include <array>
#include <iterator>
#include <limits>
#include <list>
#include <new>
#include <utility>

namespace afterimage::frontend {
    using native_detail::PreSpatialReader;
    using imaging::LinearRgb;

    std::optional<PreSpatialIdentity> verifiedPreSpatialIdentity(
        const PhotoPreviewResult& source, std::uint64_t epoch)
    {
        if (!epoch || !source.complete || !source.source || source.proxy || !source.hasRaster()
            || !source.hasManagedRgb() || !source.interpretation.managesEncodedRgb()
            || !(source.source->interpretation == source.interpretation)
            || (!source.rawRaster && !source.decodedAtNativeSize) || !source.cropMatches()
            || !source.negativeMatches() || source.compositionSize().isEmpty()
            || source.incompatibleCrop || source.incompatibleNegative
            || source.incompatibleStraightening)
            return std::nullopt;
        const auto full = source.fullRasterSize();
        if (full.isEmpty() || (source.rawRaster
                && std::size_t(full.width()) * full.height() != source.rawRaster->pixels.size()))
            return std::nullopt;
        auto recipe = source.recipe;
        recipe.sharpening = Sharpening {};
        recipe.noiseReduction = NoiseReduction {};
        return PreSpatialIdentity { *source.source, std::move(recipe), full,
            source.compositionSize(), epoch };
    }

    namespace {
        using memory::Bytes;
        constexpr int width = NativeRegionEvaluator::patchWidth;
        constexpr int height = NativeRegionEvaluator::patchHeight;
        static_assert((width + 18) * (height + 18) * sizeof(LinearRgb)
            + memory::entryOverhead == memory::patchCost);

        Bytes checkedAdd(Bytes a, Bytes b)
        {
            if (b > std::numeric_limits<Bytes>::max() - a)
                throw std::overflow_error("Native preview reservation overflow");
            return a + b;
        }

        imaging::SpatialPlan planFor(QRect output, QSize size, NoiseReduction noise, Sharpening sharp)
        {
            return imaging::spatialPlan(size.width(), size.height(), output.x(), output.y(),
                output.width(), output.height(), noise, sharp);
        }

        QRect upstream(const imaging::SpatialPlan& plan)
        {
            const auto& r = plan.upstream;
            return { r.x, r.y, r.width, r.height };
        }

        std::size_t bytes(QRect rect)
        {
            // Only after the checked region and maximum support constraints.
            return std::size_t(rect.width()) * rect.height() * sizeof(LinearRgb);
        }

        struct Pane {
            std::shared_ptr<const PreSpatialIdentity> key;
            QRect visible;
            std::optional<PhotoPreviewResult> source;

            bool guided = false;

            imaging::SpatialPlan required(QRect region) const
            {
                return planFor(region, key->compositionSize, source->recipe.noiseReduction,
                    source->recipe.sharpening);
            }

            // Accommodate radius changes without refilling the same grid.
            // A shared baseline pane can then supply the adjusted pane too.
            QRect prepared(QRect region) const
            {
                const auto noise = guided ? NoiseReduction(100, 100, NoiseReduction::maximumRadius)
                                          : NoiseReduction {};
                return upstream(planFor(region, key->compositionSize, noise, Sharpening(100, 30, 0)));
            }

            bool needs(QRect stored) const
            {
                if (!key || !visible.intersects(stored))
                    return false;
                // Only retain data which can still supply a complete grid patch.
                // Include actual support and anchored prefixes on a pan.
                const auto first = [](int origin, int left, int step) {
                    return origin + (std::max(0, left - origin) + step - 1) / step * step;
                };
                for (int y = first(visible.y(), stored.y(), height);
                     y <= std::min(stored.bottom(), visible.bottom()); y += height) {
                    for (int x = first(visible.x(), stored.x(), width);
                         x <= std::min(stored.right(), visible.right()); x += width) {
                        const auto patch = QRect(x, y, width, height).intersected(visible);
                        if (stored.contains(upstream(required(patch))))
                            return true;
                    }
                }
                return false;
            }
        };

        // The anchored box sums may need different prefixes at different
        // origins. Sum actual prepared rectangles, including clipped prefixes
        // and partial last cells. No viewport-sized buffer or map is needed.
        memory::Plan demand(const Pane& after, const Pane& before)
        {
            memory::Plan plan;
            for (const auto* pane : { &after, &before }) {
                if (!pane->key)
                    continue;
                const auto view = pane->visible;
                for (int y = view.y(); y <= view.bottom(); y += height) {
                    for (int x = view.x(); x <= view.right(); x += width) {
                        const auto cell = QRect(x, y, width, height);
                        const auto patch = cell.intersected(view);
                        if (pane == &before && after.key == before.key
                            && (x - after.visible.x()) % width == 0
                            && (y - after.visible.y()) % height == 0
                            && cell.intersected(after.visible) == patch)
                            continue;
                        // Preserve the sharpening-only allowance, including
                        // the original conservative margins at image edges.
                        const Bytes cost = pane->guided
                            ? checkedAdd(bytes(pane->prepared(patch)), memory::entryOverhead)
                            : memory::regionPlan(patch.width(), patch.height()).bytes;
                        plan.count = checkedAdd(plan.count, 1);
                        plan.bytes = checkedAdd(plan.bytes, cost);
                        plan.maxEntry = std::max(plan.maxEntry, cost);
                    }
                }
            }
            plan.inFlight = 1;
            return plan;
        }

        struct Entry {
            std::shared_ptr<const PreSpatialIdentity> key;
            QRect rect;
            // Reverse destruction order frees the pixel allocation before its charge.
            memory::Admission::Lease lease;
            std::unique_ptr<LinearRgb[]> pixels;
        };
        static_assert(sizeof(Entry) + sizeof(memory::Admission::Charge) < memory::recordAllowance);
    }

    struct NativeRegionEvaluator::State {
        memory::PreviewMemory& budget;
        memory::Reservations display, pending {};
        Bytes scratch = scratchReserve;
        Allocate allocate;
        std::array<Pane, 2> panes;
        memory::Plan plan;
        std::list<Entry> entries;
        std::size_t retained = 0;
        int evictions = 0;
        bool reuse = false;
        std::optional<imaging::MonitorColorConversion> monitor;
        std::optional<FileHash> monitorDigest;

        State(memory::PreviewMemory& memory, memory::Reservations displayReserve, Allocate allocator)
            : budget(memory)
            , display(displayReserve)
            , allocate(std::move(allocator))
        {
        }

        auto evict(std::list<Entry>::iterator it)
        {
            retained -= bytes(it->rect);
            ++evictions;
            return entries.erase(it);
        }

        void drain()
        {
            while (!entries.empty())
                evict(entries.begin());
            budget.drained();
        }

        void prune()
        {
            // Aligned equivalent panes share one slot per cell. A former
            // baseline-only hit must not permanently occupy the slot needed
            // by the wider After neighbourhood when noise reduction starts.
            const bool sharedGrid = panes[0].key == panes[1].key
                && panes[0].visible == panes[1].visible;
            for (auto it = entries.begin(); it != entries.end();) {
                const auto useful = [&](const Pane& pane) {
                    return it->key == pane.key && pane.needs(it->rect);
                };
                if (reuse && (useful(panes[0]) || (!sharedGrid && useful(panes[1]))))
                    ++it;
                else
                    it = evict(it);
            }
        }

        // Reuse an equal upstream identity even when the matching pane changed.
        // Each entry shares a key with a current pane after prune().
        Pane pane(const PhotoPreviewResult& source, QRect view, PreSpatialIdentity key)
        {
            for (const auto& old : panes)
                if (old.key && *old.key == key)
                    return { old.key, view, source };
            return { std::make_shared<PreSpatialIdentity>(std::move(key)), view, source };
        }

        const Entry* lookup(const Pane& pane, QRect required, QRect prepared,
            NativeRegionResult& result, const std::function<bool()>& stop)
        {
            auto found = std::find_if(entries.begin(), entries.end(), [&](const Entry& entry) {
                return entry.key == pane.key && entry.rect.contains(required);
            });
            if (found != entries.end()) {
                ++result.hits;
                return &*found;
            }

            ++result.misses;
            try {
                // Keep the useful centre-first subset when the plan exceeds
                // available headroom. A colder miss must not evict a hot hit.
                const auto payload = bytes(prepared);
                Entry fresh { pane.key, prepared, budget.acquire(payload + memory::entryOverhead), {} };
                if (!fresh.lease || stop())
                    return nullptr;
                const auto count = payload / sizeof(LinearRgb);
                fresh.pixels = allocate ? allocate(count) : std::make_unique<LinearRgb[]>(count);
                if (!fresh.pixels)
                    throw std::bad_alloc();
                PreSpatialReader reader(*pane.source);
                if (!reader.fill(prepared, fresh.pixels.get(), stop) || stop())
                    return nullptr;
                fresh.lease->filled();
                entries.push_back(std::move(fresh));
                retained += payload;
                return &entries.back();
            } catch (const std::bad_alloc&) {
                // The local charge and pixel allocation have already unwound.
                budget.allocationFailed();
                drain();
                return nullptr;
            }
        }

        void prepareDisplay(const imaging::ProfileInput& profile, NativeRegionResult& result)
        {
            QElapsedTimer stage;
            stage.start();
            const auto digest = profile.present
                ? std::optional<FileHash>(hashBytes(profile.bytes.data(), profile.bytes.size()))
                : std::nullopt;
            if (!monitor || monitorDigest != digest) {
                monitor.emplace(imaging::monitorColorConversion(profile));
                monitorDigest = digest;
            }
            result.transformSetupMs = stage.nsecsElapsed() / 1e6;
            result.displayMs = result.transformSetupMs;
        }
    };

    NativeRegionEvaluator::NativeRegionEvaluator(memory::PreviewMemory& memory,
        memory::Reservations displayReserve, Allocate allocate)
        : state_(std::make_unique<State>(memory, displayReserve, std::move(allocate)))
    {
    }

    NativeRegionEvaluator::~NativeRegionEvaluator() = default;

    void NativeRegionEvaluator::maintain()
    {
        auto& s = *state_;
        if (s.budget.drainRequested())
            s.drain();
        if (!s.plan.count)
            return;
        // The uncached path still requires bounded essential scratch.
        const auto limit = s.budget.refresh(s.plan, s.pending);
        while (!s.entries.empty() && (s.entries.size() > s.plan.count
            || s.retained + memory::entryOverhead * s.entries.size() > limit))
            s.evict(std::prev(s.entries.end()));
        if (s.budget.drainRequested())
            s.drain();
    }

    void NativeRegionEvaluator::release()
    {
        for (auto& pane : state_->panes)
            pane.source.reset();
        if (state_->budget.drainRequested())
            state_->drain();
    }

    void NativeRegionEvaluator::clear()
    {
        auto& s = *state_;
        s.drain();
        s.panes = {};
        s.monitor.reset();
        s.monitorDigest.reset();
        s.plan = {};
        s.reuse = false;
        s.budget.refresh({});
    }

    bool NativeRegionEvaluator::begin(const PhotoPreviewResult& after, QRect visible,
        const PhotoPreviewResult* before, QRect beforeVisible,
        std::uint64_t verificationEpoch, bool useCache)
    {
        auto a = verifiedPreSpatialIdentity(after, verificationEpoch);
        auto b = before ? verifiedPreSpatialIdentity(*before, verificationEpoch) : std::nullopt;
        if (!a || visible.isEmpty() || !QRect(QPoint {}, a->compositionSize).contains(visible)
            || (before && (!b || beforeVisible.isEmpty()
                || !QRect(QPoint {}, b->compositionSize).contains(beforeVisible)
                || !(a->source == b->source) || a->nativeSize != b->nativeSize
                || !(a->recipe.crop == b->recipe.crop)
                || !(a->recipe.straightening == b->recipe.straightening)
                || !(a->recipe.rotation == b->recipe.rotation)
                || !(a->recipe.negative == b->recipe.negative)))) {
            clear();
            return false;
        }

        auto& s = *state_;
        const bool shared = b && *a == *b;
        auto first = s.pane(after, visible, std::move(*a));
        Pane second;
        if (before)
            second = shared ? Pane { first.key, beforeVisible, *before }
                            : s.pane(*before, beforeVisible, std::move(*b));
        first.guided = !after.recipe.noiseReduction.neutral();
        second.guided = before && !before->recipe.noiseReduction.neutral();
        if (shared)
            first.guided = second.guided = first.guided || second.guided;
        s.scratch = first.guided || second.guided ? guidedScratchReserve : scratchReserve;
        s.pending = { checkedAdd(s.display.physical, s.scratch), checkedAdd(s.display.commit, s.scratch) };
        s.plan = demand(first, second);
        s.panes = { std::move(first), std::move(second) };
        s.reuse = useCache;
        s.prune();
        maintain();
        return true;
    }

    NativeRegionResult NativeRegionEvaluator::render(bool before, QRect region,
        const imaging::ProfileInput& monitor, const std::function<bool()>& cancelled)
    {
        auto& s = *state_;
        NativeRegionResult result;
        const auto& pane = s.panes[before ? 1 : 0];
        maintain();
        if (!pane.source || region.isEmpty() || region.width() > patchWidth
            || region.height() > patchHeight || !pane.visible.contains(region)
            || !s.budget.scratchAllowed()) {
            result.rejected = true;
            return result;
        }

        const auto settings = pane.source->recipe.sharpening;
        const auto noise = pane.source->recipe.noiseReduction;
        const auto spatial = pane.required(region);
        const auto required = upstream(spatial);
        const auto prepared = pane.prepared(region);
        // Half a MiB covers the input and display strips, straightening block,
        // encoded patch, transform scanline, vector headers and allocator slack.
        constexpr Bytes auxiliary = 512 * 1024;
        if (!prepared.contains(required)
            || imaging::spatialScratchBytes(spatial, noise, settings) > s.scratch - auxiliary) {
            result.rejected = true;
            return result;
        }
        const auto stale = [&] { return cancelled && cancelled(); };
        const auto stopFill = [&] { return stale() || s.budget.drainRequested(); };

        QElapsedTimer timer;
        timer.start();
        const Entry* entry = s.reuse && !stopFill()
            ? s.lookup(pane, required, prepared, result, stopFill) : nullptr;
        result.prepareMs = timer.nsecsElapsed() / 1e6;
        if (!stale()) {
            s.prepareDisplay(monitor, result);
            if (entry)
                native_detail::filterPatch(spatial, noise, settings, entry->rect,
                    entry->pixels.get(), nullptr, s.monitor->transform, stopFill, result);
            // No reader or borrowed cache pointer can survive the drain.
            if (s.budget.drainRequested()) {
                entry = nullptr;
                s.drain();
            }
            if (!entry && result.image.isNull() && !result.rejected && !stale()) {
                result.fallback = s.reuse;
                result.rows = 0;
                timer.restart();
                PreSpatialReader reader(*pane.source);
                result.prepareMs += timer.nsecsElapsed() / 1e6;
                native_detail::filterPatch(spatial, noise, settings, {}, nullptr,
                    &reader, s.monitor->transform, stale, result);
            }
            result.scratchBytes = s.scratch;
        }
        if (s.budget.drainRequested())
            s.drain();
        if (stale())
            result.image = {};
        result.evictions = std::exchange(s.evictions, 0);
        result.cacheBytes = s.retained;
        result.chargedBytes = s.budget.charged();
        return result;
    }
}
