#pragma once

#include "core/exposure_adjustment.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

namespace darkroom::imaging {

    struct LinearRgb final {
        float red;
        float green;
        float blue;
    };

    // Process one bounded span of linear sRGB pixels without clipping.
    void applyLinearExposure(LinearRgb* pixels, std::size_t count, ExposureAdjustment exposure);

    [[nodiscard]] float decodeSrgb(float encoded);
    [[nodiscard]] std::uint8_t encodeSrgb8(float linear);
    struct LegacyExposureLevel final {
        double linear;
        std::uint8_t encoded;
    };

    [[nodiscard]] std::array<LegacyExposureLevel, 256> legacyExposureLevels(
        ExposureAdjustment exposure);

} // namespace darkroom::imaging
