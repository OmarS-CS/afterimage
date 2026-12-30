#pragma once

#include "native_region.hpp"
#include "core/file_hasher.hpp"

#include <iostream>
#include <stdexcept>

namespace afterimage::qualification {
    inline frontend::PhotoPreviewResult nativeFixture(QSize size)
    {
        frontend::PhotoPreviewResult source;
        source.raster = QImage(size, QImage::Format_RGB32);
        if (source.raster.isNull())
            throw std::runtime_error("Could not allocate the native inspection fixture.");
        for (int y = 0; y < size.height(); ++y) {
            for (int x = 0; x < size.width(); ++x) {
                source.raster.setPixel(x, y,
                    qRgb((17 * x + 3 * y) % 256, (29 * y + 5 * x) % 256,
                        ((x ^ y) * 11 + 7 * y) % 256));
            }
        }
        source.embeddedProfile = std::make_shared<imaging::ProfileInput>();
        source.decodedAtNativeSize = true;
        const auto digest = hashBytes(
            source.raster.constBits(), static_cast<std::size_t>(source.raster.sizeInBytes()));
        source.source.emplace(frontend::SourceRevision { AssetId::generate(), digest,
            PhotoFileType::Jpeg, source.interpretation,
            imaging::sourceColorConversion(*source.embeddedProfile).identity });
        return source;
    }

    // The same object used by the Darkroom worker, driven synchronously here
    // so transition and cancellation checks are independent of queued signals.
    inline void checkProductionNativeRegions()
    {
        namespace mem = ::afterimage::memory;
        using Production = frontend::NativeRegionEvaluator;
        const auto require = [](bool ok, const char* message) {
            if (!ok)
                throw std::runtime_error(message);
        };
        const auto healthy = [](const mem::Clock& clock) {
            mem::Reading r;
            r.total = 8192 * mem::MiB;
            r.available = 4096 * mem::MiB;
            r.systemCommit = r.processCommit = r.available;
            r.accounting = mem::Accounting::Windows;
            r.valid = true;
            return mem::Observation { clock.now(), r };
        };
        const auto reference = [](const PhotoPreviewResult& source,
                                   const imaging::ProfileInput& profile = {}) {
            return frontend::renderPreviewRegion(
                source, QRect(QPoint {}, source.compositionSize()), profile);
        };
        int comparisons = 0;
        const auto exact = [&](const NativeRegionResult& result, const QImage& image, QRect rect) {
            require(!image.isNull() && !result.rejected && image.rect().contains(rect)
                    && result.rows == rect.height() && result.image == image.copy(rect),
                "Production native patch differs from full-frame rendering.");
            ++comparisons;
        };
        auto after = nativeFixture({ 533, 399 });
        const auto before = after;
        after.recipe.sharpening = Sharpening(200, 30, 0);
        const QRect view(6, 5, 516, 387);
        const QRect first(view.topLeft(), QSize(Production::patchWidth, Production::patchHeight));
        const auto oracle = reference(after);
        const auto baseline = reference(before);
        {
            // A worst-offset native patch exercises the full two-stage prefix
            // and a partially visible last row and column. Test both panes
            // against independent full-composition traversals and count leases.
            mem::PreviewMemory budget({}, healthy);
            Production worker(budget);
            const auto original = nativeFixture({ 739, 619 });
            auto combined = original;
            combined.recipe.noiseReduction = NoiseReduction(100, 100, 4);
            combined.recipe.sharpening = Sharpening(200, 30, 1);
            const QRect requested(200, 200, 516, 387);
            const QRect centre(requested.topLeft(), first.size());
            const auto full = reference(combined);
            const auto unchanged = reference(original);
            // Keep slow full-image oracle traversals outside the live retention
            // interval. They do not service the worker's memory observer.
            auto singleChannel = [&](NoiseReduction setting) {
                auto adjusted = combined;
                adjusted.recipe.noiseReduction = setting;
                adjusted.recipe.sharpening = Sharpening {};
                return adjusted;
            };
            const auto luma = singleChannel(NoiseReduction(50, 0, 1));
            const auto chroma = singleChannel(NoiseReduction(0, 75, 3));
            const auto lumaReference = reference(luma);
            const auto chromaReference = reference(chroma);
            require(worker.begin(combined, requested, &original, requested, 1, true),
                "Combined production request was rejected.");
            mem::Bytes expected = 0;
            for (int y = requested.y(); y <= requested.bottom(); y += Production::patchHeight) {
                for (int x = requested.x(); x <= requested.right(); x += Production::patchWidth) {
                    const auto rect = requested.intersected(
                        QRect(x, y, Production::patchWidth, Production::patchHeight));
                    const auto cold = worker.render(false, rect, {}, {});
                    exact(cold, full, rect);
                    if (rect == centre) {
                        // Independent arithmetic: (200-9) floors to 128, the
                        // model starts at 64, first sample is 60, end is 473/409.
                        require(cold.cacheBytes == 413u * 349u * sizeof(LinearRgb)
                                && cold.scratchBytes == Production::guidedScratchReserve,
                            "Combined support or scratch reservation changed.");
                    }
                    const auto shared = worker.render(true, rect, {}, {});
                    exact(shared, unchanged, rect);
                    require(cold.misses == 1 && !cold.fallback && shared.hits == 1
                            && shared.chargedBytes == cold.chargedBytes,
                        "Paired spatial controls duplicated input or exceeded checked demand.");
                    ++expected;
                }
            }
            require(budget.entries() == expected, "Guided plan did not retain its active grid.");
            const auto checkReuse = [&](const auto& adjusted, const QImage& expectedFrame) {
                require(worker.begin(adjusted, requested, nullptr, {}, 1, true),
                    "Single-channel noise reduction was rejected.");
                const auto changed = worker.render(false, centre, {}, {});
                exact(changed, expectedFrame, centre);
                require(changed.hits == 1, "Spatial-only change discarded equivalent input.");
            };
            checkReuse(luma, lumaReference);
            checkReuse(chroma, chromaReference);
            // The old sharpening-only allocation is too small for guided
            // preroll. Whether read through a new lease or direct, never use it.
            worker.clear();
            require(worker.begin(original, requested, nullptr, {}, 1, true),
                "Neutral request was rejected.");
            const auto old = worker.render(false, centre, {}, {});
            exact(old, unchanged, centre);
            require(!old.fallback && old.scratchBytes == Production::scratchReserve
                    && old.chargedBytes == mem::patchCost,
                "Neutral noise reduction changed sharpening-only demand.");
            require(worker.begin(combined, requested, &original, requested, 1, true)
                    && !budget.entries(),
                "Insufficient baseline coverage occupied the shared guided slot.");
            const auto expanded = worker.render(false, centre, {}, {});
            exact(expanded, full, centre);
            require(expanded.misses == 1 && !expanded.hits,
                "Guided support reused an insufficient sharpening-only rectangle.");
            require(worker.begin(combined, requested, nullptr, {}, 1, false),
                "Direct combined rendering was rejected.");
            const auto panned = centre.translated(7, 3);
            const auto direct = worker.render(false, panned, {}, {});
            exact(direct, full, panned);
            require(!direct.chargedBytes, "Uncached noise reduction retained input.");
        }
        {
            mem::PreviewMemory budget({}, healthy);
            Production worker(budget);
            require(worker.begin(after, view, &before, view, 1, true),
                "Verified production comparison was rejected.");
            int patches = 0;
            for (int y = view.top(); y <= view.bottom(); y += Production::patchHeight) {
                for (int x = view.left(); x <= view.right(); x += Production::patchWidth) {
                    const auto rect = QRect(x, y, Production::patchWidth, Production::patchHeight)
                                          .intersected(view);
                    const auto cold = worker.render(false, rect, {}, {});
                    exact(cold, oracle, rect);
                    const auto shared = worker.render(true, rect, {}, {});
                    exact(shared, baseline, rect);
                    require(shared.hits == 1 && shared.chargedBytes == cold.chargedBytes,
                        "Before duplicated equivalent upstream pixels.");
                    ++patches;
                }
            }
            require(budget.entries() <= static_cast<std::size_t>(patches)
                    && budget.charged() <= mem::regionPlan(view.width(), view.height()).bytes,
                "Shared comparison exceeded active plan.");
            worker.release();
            require(worker.render(false, first, {}, {}).rejected,
                "Released source allowed a cached native read.");
            auto changed = after;
            changed.recipe.sharpening = Sharpening(80, 5, 3);
            const auto moved = view.translated(3, 2);
            const auto shifted = first.translated(3, 2);
            const imaging::ProfileInput monitor { true, imaging::workingRommProfile() };
            require(worker.begin(changed, moved, nullptr, {}, 1, true),
                "Panned production request was rejected.");
            const auto reused = worker.render(false, shifted, monitor, {});
            exact(reused, reference(changed, monitor), shifted);
            require(reused.hits == 1, "Valid panned support or monitor-only reuse was lost.");

            changed.recipe.exposure = ExposureAdjustment(4);
            require(worker.begin(changed, moved, &before, moved, 1, true),
                "Distinct upstream recipes were rejected.");
            const auto edited = worker.render(false, shifted, {}, {});
            require(edited.misses == 1, "Edited pane reused baseline working pixels.");
            exact(edited, reference(changed), shifted);
            exact(worker.render(true, shifted, {}, {}), baseline, shifted);

            require(worker.begin(after, moved, nullptr, {}, 1, true),
                "Larger radius was rejected.");
            const auto widened = worker.render(false, shifted, {}, {});
            require(widened.misses == 1, "Pan reused insufficient halo after increasing radius.");
            exact(widened, oracle, shifted);
            require(worker.begin(after, view, nullptr, {}, 2, true),
                "New verified generation was rejected.");
            int polls = 0;
            const auto interrupted = worker.render(false, first, {}, [&] { return ++polls >= 6; });
            require(interrupted.image.isNull() && !budget.charged(), "Cancelled fill survived.");
            const auto fresh = worker.render(false, first, {}, {});
            exact(fresh, oracle, first);
            require(fresh.misses == 1 && fresh.cacheBytes > 0, "Cancelled fill became a hit.");

            // Trigger suspension from inside a cache hit. The caller is still
            // interested, so the same patch must be retried exactly once uncached.
            polls = 0;
            const auto recovered = worker.render(false, first, {}, [&] {
                if (++polls == 7)
                    budget.allocationFailed();
                return false;
            });
            exact(recovered, oracle, first);
            require(recovered.hits == 1 && recovered.fallback && !budget.charged()
                    && !budget.drainRequested(),
                "Interrupted pinned read failed to drain and resume uncached.");
            auto bad = after;
            bad.proxy = RawSourceMode::Embedded;
            require(!worker.begin(bad, view, nullptr, {}, 2, true)
                    && !worker.begin(after, view, nullptr, {}, 0, true),
                "Temporary or unverified source was accepted.");
            bad = after;
            bad.source->contentHash = hashBytes("new", 3);
            require(!worker.begin(after, view, &bad, view, 2, true),
                "Comparison accepted two source revisions.");
        }
        {
            mem::PreviewMemory failed({}, [](const mem::Clock& clock) {
                return mem::Observation { clock.now(), {} };
            });
            Production worker(failed);
            require(worker.begin(after, view, nullptr, {}, 1, true),
                "Missing observation invalidated essential rendering.");
            const auto fallback = worker.render(false, first, {}, {});
            exact(fallback, oracle, first);
            require(fallback.fallback && !fallback.chargedBytes,
                "Invalid observation admitted optional storage.");
        }
        {
            mem::PreviewMemory exhausted({}, [&](const mem::Clock& clock) {
                auto r = healthy(clock).value;
                r.available = 1;
                return mem::Observation { clock.now(), r };
            });
            Production worker(exhausted);
            require(worker.begin(after, view, nullptr, {}, 1, true)
                    && worker.render(false, first, {}, {}).rejected && !exhausted.charged(),
                "Unavailable essential scratch was admitted.");
        }
        {
            mem::PreviewMemory reduced({}, [&](const mem::Clock& clock) {
                auto r = healthy(clock).value;
                r.available = Production::guidedScratchReserve - 1;
                return mem::Observation { clock.now(), r };
            });
            auto active = after;
            active.recipe.noiseReduction = NoiseReduction(50, 75, 4);
            Production worker(reduced);
            require(worker.begin(active, view, nullptr, {}, 1, true)
                    && worker.render(false, first, {}, {}).rejected && !reduced.charged(),
                "Guided processing silently downgraded when scratch was denied.");
        }
        // Small true edges, non-aligned internal seams and right/bottom
        // partial cells. No cache or settling time is needed to be exact.
        for (QSize size : { QSize(1, 1), QSize(2, 31), QSize(269, 213) }) {
            auto narrow = nativeFixture(size);
            narrow.recipe.noiseReduction = NoiseReduction(50, 75, 4);
            narrow.recipe.sharpening = Sharpening(100, 30, 3);
            narrow.recipe.rotation = UserRotation::Clockwise90;
            if (size.width() > 2) {
                narrow.recipe.crop = Crop::forSource(CropEdges { 3, 4, 265, 209 },
                    size.width(), size.height(), narrow.source->asset,
                    narrow.source->contentHash, narrow.interpretation);
                narrow.recipe.straightening = StraighteningAngle(-437);
            }
            const auto frame = reference(narrow);
            const QRect whole(QPoint {}, narrow.compositionSize());
            mem::PreviewMemory budget({}, healthy);
            Production worker(budget);
            require(worker.begin(narrow, whole, nullptr, {}, 1, false),
                "Combined tiny or straightened request was rejected.");
            for (int y = 0; y < whole.height(); y += 137)
                for (int x = 0; x < whole.width(); x += 77) {
                    const auto edge = whole.intersected(QRect(x, y, 77, 137));
                    exact(worker.render(false, edge, {}, {}), frame, edge);
                }
        }
        std::cout << "Production native display comparisons=" << comparisons
                  << " including two panes, changed support, memory drain and uncached recovery.\n";
    }

    inline void checkNativeRegions()
    {
        checkProductionNativeRegions();
        const auto check = [](bool ok, const char* message) {
            if (!ok)
                throw std::runtime_error(message);
        };
        const auto running = [] { return false; };
        NativeRegionEvaluator evaluator;
        int comparisons = 0;
        const auto compare
            = [&](const NativeRegionResult& result, const QImage& frame, QRect rect) {
                  check(!frame.isNull() && !result.rejected && frame.rect().contains(rect)
                          && result.image == frame.copy(rect),
                      "Native display pixels differ from full-composition rendering.");
                  check(result.cacheBytes <= 12 * 1024 * 1024, "Working cache exceeded 12 MiB.");
                  ++comparisons;
              };
        // Render the entire native composition once per case, including pixels
        // outside the region. Compare every displayed byte across patch seams.
        for (int fixture = 0; fixture < 5; ++fixture) {
            auto source = nativeFixture(fixture == 0 ? QSize(1, 1)
                    : fixture == 1                   ? QSize(2, 31)
                                                     : QSize(121, 89));
            auto& recipe = source.recipe;
            recipe.sharpening = Sharpening(200, 30, 0);
            recipe.exposure = ExposureAdjustment(4);
            recipe.saturationVibrance = SaturationVibrance(18, -7);
            if (fixture > 1) {
                recipe.crop = Crop::forSource(CropEdges { 3, 4, fixture == 2 ? 5 : 118, 84 }, 121,
                    89, source.source->asset, source.source->contentHash, source.interpretation);
                recipe.rotation = UserRotation::Clockwise90;
                if (fixture == 4)
                    recipe.straightening = StraighteningAngle(-437);
            }
            const QRect domain(QPoint {}, source.compositionSize());
            const auto frame = frontend::renderPreviewRegion(source, domain, {});
            check(!domain.isEmpty() && frame.size() == domain.size(), "Invalid native oracle.");
            ::afterimage::memory::PreviewMemory memory;
            frontend::NativeRegionEvaluator directWorker(memory);
            check(directWorker.begin(source, domain, nullptr, {}, 1, false),
                "Production uncached geometry was rejected.");
            for (int y = 0; y < domain.height(); y += 41) {
                for (int x = 0; x < domain.width(); x += 31) {
                    const QRect rect = QRect(x, y, 31, 41).intersected(domain);
                    compare(directWorker.render(false, rect, {}, running), frame, rect);
                    compare(evaluator.render(source, 1, rect, {}, false, running), frame, rect);
                    compare(evaluator.render(source, 1, rect, {}, true, running), frame, rect);
                    const auto warm = evaluator.render(source, 1, rect, {}, true, running);
                    check(warm.hits == 1, "Repeated native request missed the cache.");
                    compare(warm, frame, rect);
                }
            }
        }

        auto source = nativeFixture({ 201, 143 });
        const QRect domain(QPoint {}, source.compositionSize());
        const QRect patch(10, 16, 47, 41);
        const QRect other = patch.translated(115, 63);
        const imaging::ProfileInput monitor { true, imaging::workingRommProfile() };
        auto sample = [&](QRect rect, std::uint64_t epoch, const imaging::ProfileInput& profile,
                          std::size_t budget) {
            const auto result
                = evaluator.render(source, epoch, rect, profile, true, running, budget);
            compare(result, frontend::renderPreviewRegion(source, domain, profile), rect);
            return result;
        };
        constexpr std::size_t normal = 16 * 1024 * 1024;
        constexpr std::size_t direct = NativeRegionEvaluator::scratchReserve;
        // Two 65 x 59 expanded regions cannot coexist in the spare 52 KiB.
        constexpr std::size_t onePatch = direct + 52 * 1024;
        source.recipe.sharpening = Sharpening(40, 5, 3);
        evaluator.clear();
        check(sample(patch, 1, {}, onePatch).misses == 1, "Cold region was not prepared.");
        source.recipe.sharpening = Sharpening(187, 30, 16);
        const auto warm = sample(patch, 1, {}, onePatch);
        check(warm.hits == 1, "Sharpening change discarded reusable working pixels.");
        const auto changedMonitor = sample(patch, 1, monitor, onePatch);
        check(changedMonitor.hits == 1 && changedMonitor.image != warm.image,
            "Monitor change failed to preserve working pixels and replace display pixels.");
        source.recipe.sharpening = Sharpening(0, 30, 16);
        check(sample(patch, 1, {}, onePatch).hits == 1,
            "Disabling sharpening discarded compatible working pixels.");
        source.recipe.sharpening = Sharpening(187, 30, 16);
        check(sample(other, 1, {}, onePatch).evictions > 0, "Cache pressure did not evict.");
        check(sample(patch, 1, {}, onePatch).misses == 1, "Evicted region did not refill.");
        sample(patch, 1, {}, normal);
        source.recipe.exposure = ExposureAdjustment(-3);
        check(sample(patch, 1, {}, normal).misses == 1, "Changed exposure reused stale pixels.");
        source.raster.setPixel(22, 26, qRgb(255, 0, 0));
        source.source->contentHash = hashBytes(
            source.raster.constBits(), static_cast<std::size_t>(source.raster.sizeInBytes()));
        check(sample(patch, 1, {}, normal).misses == 1, "Replaced source reused stale pixels.");
        check(sample(patch, 2, {}, normal).misses == 1, "New verification epoch reused a region.");
        const auto uncached = sample(patch, 2, {}, direct);
        check(uncached.fallback && !uncached.cacheBytes, "Direct fallback retained cached pixels.");
        const auto refused = evaluator.render(source, 2, patch, {}, true, running, direct - 1);
        check(refused.rejected && refused.image.isNull(), "Insufficient scratch was admitted.");
        check(evaluator.render(source, 0, patch, {}, true, running).image.isNull(),
            "Unverified source was admitted.");
        source.proxy = RawSourceMode::Embedded;
        check(evaluator.render(source, 2, patch, {}, true, running).image.isNull(),
            "Temporary proxy was admitted.");
        source.proxy.reset();
        evaluator.clear();
        int polls = 0;
        const auto interrupted
            = evaluator.render(source, 2, patch, {}, true, [&] { return ++polls >= 5; });
        check(interrupted.image.isNull() && polls >= 5, "Cancelled fill completed.");
        check(sample(patch, 2, {}, normal).misses == 1, "Cancelled fill was reused.");
        std::cout << "Exact native display comparisons=" << comparisons
                  << " including cache pressure, cancellation and monitor changes.\n";
    }
}
