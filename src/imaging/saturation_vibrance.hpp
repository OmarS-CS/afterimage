#pragma once

#include "core/saturation_vibrance.hpp"
#include "romm_rgb.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace afterimage::imaging {
    inline void applySaturationVibrance(
        LinearRgb* pixels, std::size_t count, SaturationVibrance controls, bool linearSrgb = false)
    {
        if (controls.neutral())
            return;

        const double saturation = 1.0 + controls.saturation() / 100.0;
        const double vibrance = controls.vibrance() / 100.0;
        const auto narrow = [](double value) {
            constexpr auto limit = std::numeric_limits<float>::max();
            constexpr auto infinity = std::numeric_limits<float>::infinity();
            if (value > limit)
                return infinity;
            if (value < -limit)
                return -infinity;
            return static_cast<float>(value);
        };
        for (std::size_t i = 0; i < count; ++i) {
            auto& pixel = pixels[i];
            if ((pixel.red == pixel.green && pixel.green == pixel.blue) || !std::isfinite(pixel.red)
                || !std::isfinite(pixel.green) || !std::isfinite(pixel.blue))
                continue;

            const auto rgb = linearSrgb ? linearSrgbToRomm(pixel) : pixel;
            const double y = rommLuminance(rgb);
            if (saturation == 0.0) {
                const auto grey = static_cast<float>(y);
                pixel = { grey, grey, grey };
                continue;
            }
            const double red = rgb.red - y, green = rgb.green - y, blue = rgb.blue - y;
            double gain = saturation;
            if (vibrance != 0.0 && y != 0.0) {
                const double d = std::max({ std::abs(red), std::abs(green), std::abs(blue) });
                const double q = d / (std::abs(y) + d);
                const double weight = 1.0 - q * q * (3.0 - 2.0 * q);
                gain *= std::exp2(vibrance * weight);
            }
            const LinearRgb adjusted { narrow(y + red * gain), narrow(y + green * gain),
                narrow(y + blue * gain) };
            pixel = linearSrgb ? linearRommToSrgb(adjusted) : adjusted;
        }
    }
}
