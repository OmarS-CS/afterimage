#pragma once

#include "core/highlights_shadows.hpp"
#include "linear_rgb.hpp"
#include "romm_rgb.hpp"

#include <algorithm>
#include <cmath>

namespace afterimage::imaging {
    // ROMM RGB D50 matrix Y row, pinned for Highlights/Shadows v1.
    // Derived from the exact chromaticities of the existing working profile.
    inline constexpr double rommLuminanceRed = 0.28807112822929337;
    inline constexpr double rommLuminanceGreen = 0.7118432178101014;
    inline constexpr double rommLuminanceBlue = 0.00008565396060525903;

    [[nodiscard]] inline double highlightsShadowsGain(double luminance, HighlightsShadows controls)
    {
        if (controls.neutral() || !std::isfinite(luminance))
            return 1.0;
        const auto smooth = [](double t) { return t * t * (3.0 - 2.0 * t); };
        if (luminance <= 0.0)
            return std::exp2(controls.shadows() / 50.0);
        const double x = std::log2(luminance / 0.18);
        const double shadow = smooth(std::clamp(-x / 4.0, 0.0, 1.0));
        const double highlight = smooth(std::clamp(x / 4.0, 0.0, 1.0));
        return std::exp2((controls.shadows() * shadow + controls.highlights() * highlight) / 50.0);
    }

    inline void applyHighlightsShadows(
        LinearRgb* pixels, std::size_t count, HighlightsShadows controls, bool linearSrgb = false)
    {
        if (controls.neutral())
            return;
        for (std::size_t i = 0; i < count; ++i) {
            auto& pixel = pixels[i];
            if (!std::isfinite(pixel.red) || !std::isfinite(pixel.green)
                || !std::isfinite(pixel.blue))
                continue;
            // Historical encoded recipes still apply their existing other edits in
            // linear sRGB. A common gain commutes with the linear color transform.
            const auto rgb = linearSrgb ? linearSrgbToRomm(pixel) : pixel;
            const double y = rommLuminanceRed * rgb.red + rommLuminanceGreen * rgb.green
                + rommLuminanceBlue * rgb.blue;
            const double gain = highlightsShadowsGain(y, controls);
            pixel = { static_cast<float>(pixel.red * gain), static_cast<float>(pixel.green * gain),
                static_cast<float>(pixel.blue * gain) };
        }
    }
}
