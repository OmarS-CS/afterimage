#pragma once

#include "core/exposure_adjustment.hpp"
#include "core/rendered_rgb_gains.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

namespace afterimage::imaging {

    struct LinearRgb final {
        float red;
        float green;
        float blue;
    };

    // Process one span in its existing linear RGB color space without clipping.
    void applyRenderedRgbWhiteBalance(
        LinearRgb* pixels, std::size_t count, RenderedRgbGains gains);
    void applyLinearExposure(LinearRgb* pixels, std::size_t count, ExposureAdjustment exposure);

    [[nodiscard]] float decodeSrgb(float encoded);
    [[nodiscard]] std::uint8_t encodeSrgb8(float linear);
    struct LegacyExposureLevel final {
        double linear;
        std::uint8_t encoded;
    };

    [[nodiscard]] std::array<LegacyExposureLevel, 256> legacyExposureLevels(
        ExposureAdjustment exposure);

} // namespace afterimage::imaging
