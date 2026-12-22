#pragma once

#include "linear_rgb.hpp"

namespace afterimage::imaging {

    // Linear values on both sides, with Bradford adaptation between D65 and D50.
    [[nodiscard]] LinearRgb linearSrgbToRomm(LinearRgb rgb) noexcept;
    [[nodiscard]] LinearRgb linearRommToSrgb(LinearRgb rgb) noexcept;

} // namespace afterimage::imaging
