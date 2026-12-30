#pragma once

#include "../qualification/memory_observation.hpp"
#include "native_preview_study.hpp"

#include <algorithm>
#include <iostream>

namespace afterimage::qualification {
    // Same verified source, order, operator and display transform as the native
    // inspection harness. Time only the evaluator, excluding the oracle and
    // byte comparisons. This measures worker cost, not widget paint latency.
    inline void studyAdaptiveRegions(PhotoPreviewResult& source, void (*report)(const char*))
    {
        using Evaluator = NativeRegionEvaluator;
        const auto size = source.compositionSize();
        spatialRequire(size.width() >= 1600 && size.height() >= 900,
            "Memory study requires at least 1600 x 900 native pixels.");
        source.recipe.sharpening = Sharpening(145, 17, 3);
        const imaging::ProfileInput monitor { true, imaging::workingRommProfile() };
        const auto frame = fullNativeReference(source, monitor);
        report("Including native display oracle");

        const memory::SteadyClock clock;
        memory::Observer observer;
        const auto observation = observer.observe(clock);
        const auto& reading = observation.value;
        std::cout << "Physical snapshot valid=" << reading.valid << " pressure=" << reading.pressure
                  << " accounting=" << static_cast<int>(reading.accounting)
                  << " total=" << reading.total << " available=" << reading.available;
        if (reading.systemCommit)
            std::cout << " systemCommit=" << *reading.systemCommit;
        if (reading.processCommit)
            std::cout << " processCommit=" << *reading.processCommit;
        if (reading.containment)
            std::cout << " containment=" << *reading.containment;
        std::cout << " diagnostic=" << reading.diagnostic << std::endl;

        const auto render = [&](Evaluator& evaluator, QRect rect) {
            return evaluator.render(source, 1, rect, monitor, true, {}, Evaluator::scratchReserve);
        };
        const auto verify = [&](const NativeRegionResult& result, QRect rect) {
            spatialRequire(!result.rejected && !result.image.isNull() && result.rows == rect.height()
                    && result.image == frame.copy(rect),
                "Adaptive output differs from the full native display reference.");
        };
        const auto pair = [&](QRect viewport, bool selective, std::size_t simulatedLimit,
                              memory::Startup startup = memory::Startup::Conservative) {
            const auto patches = frontend::NativeInspectionStudy::patches(viewport);
            Evaluator evaluator;
            evaluator.beginAdaptive(viewport, selective, simulatedLimit, startup);
            QElapsedTimer sinceActivation;
            sinceActivation.start();
            qint64 firstRetained = -1;
            for (int pass = 1; pass <= 2; ++pass) {
                int hits = 0, misses = 0, evictions = 0, fallback = 0;
                double elapsed = 0, first = 0, prepare = 0, filter = 0, display = 0;
                std::size_t payload = 0, highWater = 0;
                for (const auto& rect : patches) {
                    QElapsedTimer timer;
                    timer.start();
                    const auto result = render(evaluator, rect);
                    elapsed += timer.nsecsElapsed() / 1e6;
                    if (firstRetained < 0 && result.cacheBytes)
                        firstRetained = sinceActivation.elapsed();
                    if (rect == patches.front())
                        first = elapsed;
                    verify(result, rect);
                    hits += result.hits;
                    misses += result.misses;
                    evictions += result.evictions;
                    fallback += result.fallback;
                    prepare += result.prepareMs;
                    filter += result.filterMs;
                    display += result.displayMs;
                    payload = result.cacheBytes;
                    highWater = std::max(highWater, evaluator.adaptiveCharged());
                }
                std::cout << "Native " << viewport.width() << 'x' << viewport.height()
                          << " mode=" << (selective ? "selective" : "LRU")
                          << " delayed=" << (startup == memory::Startup::Delayed)
                          << " firstRetentionMs=" << firstRetained
                          << " simulatedLimit=" << simulatedLimit << " pass=" << pass
                          << " exact=" << patches.size() << " hits=" << hits << " misses=" << misses
                          << " evictions=" << evictions << " direct=" << fallback
                          << " entries=" << evaluator.adaptiveEntries()
                          << " demand=" << evaluator.adaptiveDemand()
                          << " target=" << evaluator.adaptiveTarget() << " payload=" << payload
                          << " charged=" << evaluator.adaptiveCharged() << " peakCharge=" << highWater
                          << " scratchReserve=" << Evaluator::scratchReserve << " firstMs=" << first
                          << " evalMs=" << elapsed << " prepareMs=" << prepare
                          << " filterMs=" << filter << " displayMs=" << display << std::endl;
                report("End of traversal");
            }
            return patches.front();
        };

        for (const auto extent :
            { QSize(960, 640), QSize(1600, 900), QSize(1920, 1080), QSize(2560, 1440) }) {
            if (extent.width() > size.width() || extent.height() > size.height()) {
                std::cout << "Skipped larger extent " << extent.width() << 'x' << extent.height()
                          << ", source too small.\n";
                continue;
            }
            QRect viewport(QPoint {}, extent);
            viewport.moveCenter(frame.rect().center());
            pair(viewport, true, 0);
            if (extent != QSize(1600, 900))
                continue;

            // Overlay a smaller limit on the real allowance. Never grant
            // optional bytes that the live host policy would have denied.
            constexpr std::size_t reduced = 6 * memory::MiB;
            pair(viewport, true, 0, memory::Startup::Delayed);
            pair(viewport, false, reduced);
            const auto centre = pair(viewport, true, reduced);
            for (bool pressure : { true, false }) {
                Evaluator evaluator;
                evaluator.beginAdaptive(viewport);
                if (pressure) {
                    verify(render(evaluator, centre), centre);
                    evaluator.simulatePressure(true);
                }
                else
                    evaluator.failNextFill();
                const auto result = render(evaluator, centre);
                verify(result, centre);
                spatialRequire(result.fallback && !evaluator.adaptiveCharged()
                        && !evaluator.adaptiveEntries(),
                    "Pressure or failed fill left optional storage active.");
                std::cout << "Direct fallback exact, simulated "
                          << (pressure ? "pressure" : "failed fill if admitted")
                          << " evictions=" << result.evictions << std::endl;
            }
        }
    }
}
