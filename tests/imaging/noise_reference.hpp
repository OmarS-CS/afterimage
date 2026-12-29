#pragma once
#include "noise_candidate.hpp"

namespace afterimage::qualification {
    // Deliberately independent direct 2D neighborhoods and long-double moments.
    // Full-frame storage is restricted to tiny qualification/reference fixtures.
    inline std::vector<LinearRgb> noiseReference(const std::vector<LinearRgb>& input, int width,
        int height, NoiseSettings settings, NoiseMethod method)
    {
        settings.validate();
        if (width <= 0 || height <= 0 || input.size() != std::size_t(width) * height)
            throw std::invalid_argument("Invalid reference raster.");
        if (settings.neutral())
            return input;
        using Triple = std::array<long double, 3>;
        using Coeff = std::array<long double, 5>;
        constexpr long double kr = .28807112822929337L, kg = .7118432178101014L,
                              kb = .00008565396060525903L;
        const auto chroma = [=](long double u, long double v) {
            const auto g = -(kr * u + kb * v) / kg;
            return u * u + g * g + v * v;
        };
        auto reflect = [](int n, int size) {
            if (size == 1)
                return 0;
            while (n < 0 || n >= size) {
                if (n < 0)
                    n = -n;
                else
                    n = 2 * (size - 1) - n;
            }
            return n;
        };
        const auto index = [&](int x, int y) {
            return std::size_t(reflect(y, height)) * width + reflect(x, width);
        };
        std::vector<Triple> components(input.size());
        for (std::size_t i = 0; i < input.size(); ++i) {
            const auto p = input[i];
            const long double y = kr * p.red + kg * p.green + kb * p.blue;
            const auto neutral
                = p.red == p.green && p.green == p.blue ? static_cast<long double>(p.red) : y;
            components[i] = { neutral, p.red - neutral, p.blue - neutral };
        }
        const int r = settings.radius;
        const long double n = (2 * r + 1) * (2 * r + 1),
                          ey = static_cast<long double>(settings.sigmaY) * settings.sigmaY,
                          ec = static_cast<long double>(settings.sigmaC) * settings.sigmaC;
        std::vector<Coeff> model(method == NoiseMethod::Guided ? input.size() : 0);
        if (method == NoiseMethod::Guided)
            for (int y = 0; y < height; ++y)
                for (int x = 0; x < width; ++x) {
                    Triple mean {};
                    for (int dy = -r; dy <= r; ++dy)
                        for (int dx = -r; dx <= r; ++dx) {
                            auto p = components[index(x + dx, y + dy)];
                            for (int c = 0; c < 3; ++c)
                                mean[c] += p[c] / n;
                        }
                    long double vy = 0, vc = 0;
                    for (int dy = -r; dy <= r; ++dy)
                        for (int dx = -r; dx <= r; ++dx) {
                            auto p = components[index(x + dx, y + dy)];
                            vy += (p[0] - mean[0]) * (p[0] - mean[0]) / n;
                            vc += chroma(p[1] - mean[1], p[2] - mean[2]) / n;
                        }
                    const auto ay = vy / (vy + ey), ac = (vy + vc) / (vy + vc + ec);
                    model[index(x, y)]
                        = { ay, (1 - ay) * mean[0], ac, (1 - ac) * mean[1], (1 - ac) * mean[2] };
                }
        std::vector<LinearRgb> output(input.size());
        for (int y = 0; y < height; ++y)
            for (int x = 0; x < width; ++x) {
                const auto i = index(x, y);
                const auto p = components[i];
                Triple filtered {};
                if (method == NoiseMethod::Guided) {
                    for (int dy = -r; dy <= r; ++dy)
                        for (int dx = -r; dx <= r; ++dx) {
                            const auto a = model[index(x + dx, y + dy)];
                            filtered[0] += (a[0] * p[0] + a[1]) / n;
                            filtered[1] += (a[2] * p[1] + a[3]) / n;
                            filtered[2] += (a[2] * p[2] + a[4]) / n;
                        }
                }
                else {
                    long double total = 0;
                    const long double spatial = r / 2.L;
                    for (int dy = -r; dy <= r; ++dy)
                        for (int dx = -r; dx <= r; ++dx) {
                            const auto q = components[index(x + dx, y + dy)];
                            long double exponent = -(dx * dx + dy * dy) / (2 * spatial * spatial);
                            if (method == NoiseMethod::JointBilateral) {
                                const auto delta = q[0] - p[0];
                                exponent -= delta * delta / (2 * ey)
                                    + chroma(q[1] - p[1], q[2] - p[2]) / (2 * ec);
                            }
                            const auto weight = std::exp(exponent);
                            total += weight;
                            for (int c = 0; c < 3; ++c)
                                filtered[c] += weight * q[c];
                        }
                    for (auto& v : filtered)
                        v /= total;
                }
                const auto dy = (filtered[0] - p[0]) * settings.luminance / 100.L;
                const auto du = (filtered[1] - p[1]) * settings.chrominance / 100.L,
                           dv = (filtered[2] - p[2]) * settings.chrominance / 100.L;
                output[i] = { static_cast<float>(input[i].red + dy + du),
                    static_cast<float>(input[i].green + dy - (kr * du + kb * dv) / kg),
                    static_cast<float>(input[i].blue + dy + dv) };
            }
        return output;
    }
}
