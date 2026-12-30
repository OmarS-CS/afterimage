#pragma once

#include "core/preview_memory.hpp"
#include "frontend/photo_preview.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>

namespace afterimage::frontend {
    // An upstream working-pixel identity, independent of the display transform
    // and both spatial adjustments. The source owner's verification epoch
    // makes revalidation a prerequisite even when the digest is unchanged.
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

    [[nodiscard]] std::optional<PreSpatialIdentity> verifiedPreSpatialIdentity(
        const PhotoPreviewResult& source, std::uint64_t verificationEpoch);

    struct NativeRegionResult {
        QImage image;
        double prepareMs = 0, filterMs = 0, displayMs = 0, transformSetupMs = 0;
        std::size_t scratchBytes = 0, cacheBytes = 0, chargedBytes = 0;
        int hits = 0, misses = 0, evictions = 0, rows = 0;
        bool rejected = false, fallback = false;
    };

    // One serial preview worker owns the evaluator. Only display images and
    // accounting cross the worker boundary, never source or optional leases.
    class NativeRegionEvaluator final {
    public:
        static constexpr int patchWidth = 256, patchHeight = 192;
        // 19 sharpening rows (RGB and two doubles), two 16-row strips, a
        // straightening block, RGB888 patch and ICC strip/row, with headroom.
        static constexpr std::size_t scratchReserve = 1024 * 1024;
        // Also covers guided statistics, coefficients and deterministic preroll.
        static constexpr std::size_t guidedScratchReserve = 2 * 1024 * 1024;
        using Allocate = std::function<std::unique_ptr<imaging::LinearRgb[]>(std::size_t)>;

        explicit NativeRegionEvaluator(memory::PreviewMemory& memory,
            memory::Reservations displayReserve = {}, Allocate allocate = {});
        ~NativeRegionEvaluator();
        NativeRegionEvaluator(const NativeRegionEvaluator&) = delete;
        NativeRegionEvaluator& operator=(const NativeRegionEvaluator&) = delete;

        [[nodiscard]] bool begin(const PhotoPreviewResult& after, QRect visible,
            const PhotoPreviewResult* before, QRect beforeVisible,
            std::uint64_t verificationEpoch, bool useCache);
        [[nodiscard]] NativeRegionResult render(bool before, QRect region,
            const imaging::ProfileInput& monitor, const std::function<bool()>& cancelled);

        void maintain(); // Poll even when idle or waiting for display credit.
        void release(); // Release active source snapshots but retain eligible input patches.
        void clear(); // Discard both upstream and display state.

    private:
        struct State;
        std::unique_ptr<State> state_;
    };
}
