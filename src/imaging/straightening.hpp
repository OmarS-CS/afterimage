#pragma once

#include "core/straightening.hpp"
#include "linear_rgb.hpp"
#include <array>
#include <cmath>

namespace afterimage::imaging {
    enum class StraighteningKernel { CatmullRom, Bilinear, MitchellNetravali };

    [[nodiscard]] inline std::array<double, 4> straighteningWeights(
        double fraction, StraighteningKernel kernel = StraighteningKernel::CatmullRom) noexcept
    {
        if (kernel == StraighteningKernel::Bilinear)
            return { 0, 1 - fraction, fraction, 0 };
        const double b = kernel == StraighteningKernel::CatmullRom ? 0 : 1.0 / 3;
        const double c = kernel == StraighteningKernel::CatmullRom ? 0.5 : 1.0 / 3;
        const auto weight = [=](double x) {
            x = std::abs(x);
            if (x < 1)
                return (((12 - 9 * b - 6 * c) * x + (-18 + 12 * b + 6 * c)) * x * x + 6 - 2 * b)
                    / 6;
            if (x < 2)
                return (((-b - 6 * c) * x + (6 * b + 30 * c)) * x + (-12 * b - 48 * c)) * x / 6
                    + (8 * b + 24 * c) / 6;
            return 0.0;
        };
        return { weight(fraction + 1), weight(fraction), weight(1 - fraction),
            weight(2 - fraction) };
    }

    // The caller provides a safe four-by-four neighbourhood. Accumulate in
    // double and convert once to working float; neither sign nor headroom is clipped.
    template <typename Pixel>
    [[nodiscard]] LinearRgb sampleStraightened(double x, double y, Pixel&& pixel,
        StraighteningKernel kernel = StraighteningKernel::CatmullRom)
    {
        const int ix = static_cast<int>(std::floor(x)), iy = static_cast<int>(std::floor(y));
        const auto wx = straighteningWeights(x - ix, kernel),
                   wy = straighteningWeights(y - iy, kernel);
        std::array<double, 3> sum {};
        for (int j = 0; j < 4; ++j) {
            for (int i = 0; i < 4; ++i) {
                const auto p = pixel(ix + i - 1, iy + j - 1);
                const auto weight = wx[i] * wy[j];
                sum[0] += p.red * weight;
                sum[1] += p.green * weight;
                sum[2] += p.blue * weight;
            }
        }
        return { static_cast<float>(sum[0]), static_cast<float>(sum[1]),
            static_cast<float>(sum[2]) };
    }
}
