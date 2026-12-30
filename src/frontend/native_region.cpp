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

        // Adjacent panes may have different partial last columns or rows.
        // Count identical patch requests just once when both grids align.
        memory::Plan demand(QRect after, QRect before, bool shared)
        {
            auto plan = memory::regionPlan(after.width(), after.height());
            if (!before.isEmpty()) {
                const auto other = memory::regionPlan(before.width(), before.height());
                plan.count = checkedAdd(plan.count, other.count);
                plan.bytes = checkedAdd(plan.bytes, other.bytes);
                const auto overlap = after.intersected(before);
                if (shared && !overlap.isEmpty() && (after.x() - before.x()) % width == 0
                    && (after.y() - before.y()) % height == 0) {
                    int w = overlap.width(), h = overlap.height();
                    if (after.right() != before.right())
                        w -= w % width;
                    if (after.bottom() != before.bottom())
                        h -= h % height;
                    if (w && h) {
                        const auto common = memory::regionPlan(w, h);
                        plan.count -= common.count;
                        plan.bytes -= common.bytes;
                    }
                }
            }
            plan.inFlight = 1; // One serial worker, even for comparison.
            return plan;
        }

        QRect support(QRect region, int halo, QSize composition)
        {
            return region.adjusted(-halo, -halo, halo, halo)
                .intersected(QRect(QPoint {}, composition));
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

            bool needs(QRect stored) const
            {
                if (!key || !visible.intersects(stored))
                    return false;
                // Only retain data which can still supply a complete grid patch.
                // Even after a pan, a stored patch can span at most two new
                // grid origins per axis. Include support, not just visible RGB.
                const auto first = [](int origin, int left, int step) {
                    return origin + (std::max(0, left - origin) + step - 1) / step * step;
                };
                const auto settings = source->recipe.sharpening;
                const auto halo = settings.neutral() ? 0 : settings.support();
                for (int y = first(visible.y(), stored.y(), height);
                     y <= std::min(stored.bottom(), visible.bottom()); y += height) {
                    for (int x = first(visible.x(), stored.x(), width);
                         x <= std::min(stored.right(), visible.right()); x += width) {
                        const auto patch = QRect(x, y, width, height).intersected(visible);
                        if (stored.contains(support(patch, halo, key->compositionSize)))
                            return true;
                    }
                }
                return false;
            }
        };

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
        memory::Reservations pending;
        Allocate allocate;
        std::array<Pane, 2> panes;
        memory::Plan plan;
        std::list<Entry> entries;
        std::size_t retained = 0;
        int evictions = 0;
        bool reuse = false;
        std::optional<imaging::MonitorColorConversion> monitor;
        std::optional<FileHash> monitorDigest;

        State(memory::PreviewMemory& memory, memory::Reservations display, Allocate allocator)
            : budget(memory)
            , pending { checkedAdd(display.physical, scratchReserve),
                checkedAdd(display.commit, scratchReserve) }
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
            for (auto it = entries.begin(); it != entries.end();) {
                const auto useful = [&](const Pane& pane) {
                    return it->key == pane.key && pane.needs(it->rect);
                };
                if (reuse && (useful(panes[0]) || useful(panes[1])))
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
        s.plan = demand(visible, before ? beforeVisible : QRect {}, shared);
        auto first = s.pane(after, visible, std::move(*a));
        Pane second;
        if (before)
            second = shared ? Pane { first.key, beforeVisible, *before }
                            : s.pane(*before, beforeVisible, std::move(*b));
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
        const auto size = pane.key->compositionSize;
        const auto required = support(region, settings.neutral() ? 0 : settings.support(), size);
        // Reserve all qualified radii, even when this pane is currently neutral.
        const auto prepared = support(region, Sharpening(100, 30, 0).support(), size);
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
                native_detail::filterPatch(region, required, settings, entry->rect,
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
                native_detail::filterPatch(region, required, settings, {}, nullptr,
                    &reader, s.monitor->transform, stale, result);
            }
            result.scratchBytes = scratchReserve;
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
