#pragma once

#include "linear_rgb.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

namespace afterimage::imaging {

    struct ChannelHistogram final {
        static constexpr std::size_t binCount = 256;
        std::array<std::uint64_t, binCount> bins {};
        std::uint64_t underRange {};
        std::uint64_t overRange {};
        std::uint64_t nonFinite {};
    };

    // Histogram v1 measures uniformly binned linear RGB over the nominal [0, 1] range.
    struct RgbHistogram final {
        ChannelHistogram red;
        ChannelHistogram green;
        ChannelHistogram blue;
        std::uint64_t totalPixels {};
        std::uint64_t pixelsWithAnyChannelUnderRange {};
        std::uint64_t pixelsWithAnyChannelOverRange {};

        void add(const LinearRgb* pixels, std::size_t count);
        // Accept the legacy evaluator's linear values at their original precision.
        void add(double redValue, double greenValue, double blueValue);
    };

} // namespace afterimage::imaging
