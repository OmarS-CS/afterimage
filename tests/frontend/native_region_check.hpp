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

    inline void checkNativeRegions()
    {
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
            for (int y = 0; y < domain.height(); y += 41) {
                for (int x = 0; x < domain.width(); x += 31) {
                    const QRect rect = QRect(x, y, 31, 41).intersected(domain);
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
