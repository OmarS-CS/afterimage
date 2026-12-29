#pragma once

#include "sharpening_candidate.hpp"

namespace afterimage::qualification {
    // Independent direct two-dimensional convolution of the complete image.
    // No separable pass, shared reconstruction helper or ring-buffer indexing.
    inline std::vector<LinearRgb> sharpeningReference(const std::vector<LinearRgb>& input,
        int width, int height, const SharpenSettings& settings)
    {
        settings.validate();
        if (width <= 0 || height <= 0 || input.size() != std::size_t(width) * height)
            throw std::invalid_argument("Invalid reference dimensions.");
        if (!settings.amountPercent) return input;
        const long double sigma = settings.sigmaTenths / 10.L;
        const int support = static_cast<int>(std::ceil(3 * sigma - 1e-12L));
        const auto reflect = [](int value, int count) {
            if (count == 1) return 0;
            while (value < 0 || value >= count) {
                if (value < 0) value = -value;
                if (value >= count) value = 2 * (count - 1) - value;
            }
            return value;
        };
        std::vector<long double> luminance(input.size());
        for (std::size_t i = 0; i < input.size(); ++i) {
            const auto p = input[i];
            luminance[i] = 0.28807112822929337L * p.red + 0.7118432178101014L * p.green
                + 0.00008565396060525903L * p.blue;
        }
        std::vector<long double> kernel;
        long double normalization = 0;
        for (int dy = -support; dy <= support; ++dy) for (int dx = -support; dx <= support; ++dx) {
            const long double weight = std::exp(-(dx*dx + dy*dy) / (2.L * sigma * sigma));
            kernel.push_back(weight);
            normalization += weight;
        }
        const auto sample = [&](int x, int y) { return luminance[std::size_t(reflect(y,height))*width+reflect(x,width)]; };
        std::vector<LinearRgb> output(input.size());
        for (int y = 0; y < height; ++y) for (int x = 0; x < width; ++x) {
            const auto index = std::size_t(y)*width+x;
            long double gaussian = 0;
            std::size_t k = 0;
            for (int dy = -support; dy <= support; ++dy) for (int dx = -support; dx <= support; ++dx)
                gaussian += kernel[k++] * sample(x+dx,y+dy);
            gaussian /= normalization;
            const long double original = luminance[index];
            const long double raw = original-gaussian;
            const long double threshold = settings.thresholdThousandths / 1000.L;
            const long double detail = raw > threshold ? raw-threshold : raw < -threshold ? raw+threshold : 0;
            long double target = original + settings.amountPercent/100.L * detail;
            if (settings.halo != SharpenHalo::Unrestricted) {
                long double minimum = original, maximum = original;
                for (int j = y-1; j <= y+1; ++j) for (int i = x-1; i <= x+1; ++i) {
                    minimum = std::min(minimum, sample(i,j));
                    maximum = std::max(maximum, sample(i,j));
                }
                const long double extension = (maximum-minimum)/20.L;
                if (settings.halo == SharpenHalo::LocalFivePercent)
                    target = std::max(minimum-extension, std::min(maximum+extension,target));
                else if (target != original) {
                    const long double difference=target-original;
                    const long double extent=difference>0?maximum+extension-original:original-(minimum-extension);
                    target=extent>0?original+difference/std::sqrt(1.L+(difference/extent)*(difference/extent)):original;
                }
            }
            long double scale = 1;
            if (settings.reconstruction == SharpenReconstruction::BoundedChromaticity
                && original > 0.000001L && target > 0) {
                scale = std::max(0.5L, std::min(2.L, target/original));
            }
            const auto channel = [&](float value) { return static_cast<float>(target + scale*(value-original)); };
            const auto p = input[index];
            output[index] = {channel(p.red),channel(p.green),channel(p.blue)};
        }
        return output;
    }
}
