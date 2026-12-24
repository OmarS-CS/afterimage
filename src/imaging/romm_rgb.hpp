#pragma once

#include "linear_rgb.hpp"

namespace afterimage::imaging {

    // ROMM RGB D50 matrix Y row, derived from the pinned working profile's chromaticities.
    inline constexpr double rommLuminanceRed = 0.28807112822929337;
    inline constexpr double rommLuminanceGreen = 0.7118432178101014;
    inline constexpr double rommLuminanceBlue = 0.00008565396060525903;

    [[nodiscard]] inline double rommLuminance(LinearRgb rgb) noexcept
    {
        return rommLuminanceRed * rgb.red + rommLuminanceGreen * rgb.green
            + rommLuminanceBlue * rgb.blue;
    }

    // Linear values on both sides, with Bradford adaptation between D65 and D50.
    [[nodiscard]] LinearRgb linearSrgbToRomm(LinearRgb rgb) noexcept;
    [[nodiscard]] LinearRgb linearRommToSrgb(LinearRgb rgb) noexcept;

} // namespace afterimage::imaging
