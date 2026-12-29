#pragma once

#include "imaging/romm_rgb.hpp"
#include "core/sharpening.hpp"
#include <cstdint>

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <vector>

namespace afterimage::imaging::sharpening_detail {
    using imaging::LinearRgb;

    enum class SharpenHalo { Unrestricted, LocalFivePercent, SoftFivePercent };
    enum class SharpenReconstruction { Additive, BoundedChromaticity };

    struct SharpenSettings final {
        int amountPercent = 100;
        int sigmaTenths = 10;
        int thresholdThousandths = 3;
        SharpenHalo halo = SharpenHalo::LocalFivePercent;
        SharpenReconstruction reconstruction = SharpenReconstruction::BoundedChromaticity;

        void validate() const
        {
            if (amountPercent < 0 || amountPercent > 200 || sigmaTenths < 5 || sigmaTenths > 30
                || thresholdThousandths < 0 || thresholdThousandths > 20
                || (halo != SharpenHalo::Unrestricted && halo != SharpenHalo::LocalFivePercent
                    && halo != SharpenHalo::SoftFivePercent)
                || (reconstruction != SharpenReconstruction::Additive
                    && reconstruction != SharpenReconstruction::BoundedChromaticity))
                throw std::invalid_argument("Invalid sharpening qualification parameters.");
        }
    };

    struct SharpenResult final {
        bool complete = false;
        int rowsRead = 0, rowsWritten = 0;
        std::size_t scratchBytes = 0;
        std::uint64_t thresholdSuppressed = 0, haloLimited = 0, boundedGain = 0;
        double maxOvershoot = 0, maxUndershoot = 0;
    };

    // Whole composition reflection without repeating its outermost sample.
    inline int reflectedPixel(int index, int size) noexcept
    {
        if (size == 1) return 0;
        if (index >= 0 && index < size) return index;
        const int period = 2 * (size - 1);
        index %= period;
        if (index < 0) index += period;
        return index < size ? index : period - index;
    }

    inline std::vector<double> gaussianWeights(int sigmaTenths)
    {
        // Exact integer radius avoids architecture-dependent ceil(3*sigma).
        const int radius = (3 * sigmaTenths + 9) / 10;
        const double sigma = sigmaTenths / 10.0;
        std::vector<double> weights(2 * radius + 1);
        double total = 0;
        for (int k = -radius; k <= radius; ++k) {
            const double value = std::exp(-double(k*k) / (2 * sigma * sigma));
            weights[k + radius] = value;
            total += value;
        }
        for (auto& weight : weights) weight /= total;
        return weights;
    }

    inline float checkedSharpenFloat(double value)
    {
        if (!std::isfinite(value) || std::abs(value) > std::numeric_limits<float>::max())
            throw std::runtime_error("Sharpened working channel is not representable.");
        return static_cast<float>(value);
    }

    inline LinearRgb reconstructSharpened(LinearRgb rgb, double luminance, double target,
        SharpenReconstruction mode, SharpenResult& result)
    {
        if (target == luminance) return rgb;
        double gain = 1;
        if (mode == SharpenReconstruction::BoundedChromaticity && luminance > 1e-6 && target > 0) {
            const double desired = target / luminance;
            gain = std::clamp(desired, 0.5, 2.0);
            if (gain != desired) ++result.boundedGain;
        }
        const double residual = target - gain * luminance;
        return { checkedSharpenFloat(gain * rgb.red + residual),
            checkedSharpenFloat(gain * rgb.green + residual),
            checkedSharpenFloat(gain * rgb.blue + residual) };
    }

    // Each reader call supplies exactly one complete composition row in order.
    // Sink rows are valid until the next call. A cancelled partial stream has
    // no publishable meaning. The caller owns inputs and any output storage.
    template <typename Reader, typename Sink, typename Cancel>
    SharpenResult sharpenRows(int width, int height, SharpenSettings settings,
        Reader&& read, Sink&& sink, Cancel&& cancelled)
    {
        settings.validate();
        if (width <= 0 || height <= 0 || width > 16384 || height > 16384
            || std::uint64_t(width) * height > 48000000)
            throw std::invalid_argument("Invalid sharpening composition dimensions.");
        SharpenResult result;
        if (settings.amountPercent == 0) {
            std::vector<LinearRgb> row(width);
            result.scratchBytes = row.capacity() * sizeof(LinearRgb);
            for (int y = 0; y < height; ++y) {
                if (cancelled()) return result;
                read(y, row.data(), row.size());
                ++result.rowsRead;
                if (cancelled()) return result;
                sink(y, row.data(), row.data(), row.size());
                ++result.rowsWritten;
            }
            result.complete = true;
            return result;
        }

        const auto weights = gaussianWeights(settings.sigmaTenths);
        const int radius = int(weights.size() / 2);
        const int rowSlots = std::min(height, 2 * radius + 1);
        struct Row {
            std::vector<LinearRgb> rgb;
            std::vector<double> luminance, horizontal;
        };
        std::vector<Row> ring(rowSlots);
        std::vector<LinearRgb> output(width);
        std::vector<const double*> vertical(weights.size());
        result.scratchBytes = ring.capacity() * sizeof(Row) + output.capacity() * sizeof(LinearRgb)
            + weights.capacity() * sizeof(double) + vertical.capacity() * sizeof(const double*);
        for (auto& row : ring) {
            row.rgb.resize(width);
            row.luminance.resize(width);
            row.horizontal.resize(width);
            result.scratchBytes += row.rgb.capacity() * sizeof(LinearRgb)
                + (row.luminance.capacity() + row.horizontal.capacity()) * sizeof(double);
        }
        const auto rowAt = [&](int y) -> Row& { return ring[reflectedPixel(y, height) % rowSlots]; };
        const double amount = settings.amountPercent / 100.0;
        const double threshold = settings.thresholdThousandths / 1000.0;
        for (int y = 0; y < height; ++y) {
            if (cancelled()) return result;
            // The largest required real row is at most y+radius, including reflected edges.
            const int required = std::min(height - 1, y + radius);
            while (result.rowsRead <= required) {
                if (cancelled()) return result;
                auto& row = ring[result.rowsRead % rowSlots];
                read(result.rowsRead, row.rgb.data(), row.rgb.size());
                ++result.rowsRead;
                for (int x = 0; x < width; ++x) {
                    const auto pixel = row.rgb[x];
                    if (!std::isfinite(pixel.red) || !std::isfinite(pixel.green) || !std::isfinite(pixel.blue))
                        throw std::runtime_error("Non-finite sharpening input.");
                    row.luminance[x] = imaging::rommLuminance(pixel);
                }
                for (int x = 0; x < width; ++x) {
                    double sum = 0;
                    for (int k = -radius; k <= radius; ++k)
                        sum += weights[k + radius] * row.luminance[reflectedPixel(x + k, width)];
                    row.horizontal[x] = sum;
                }
            }
            if (cancelled()) return result;
            const auto& center = rowAt(y);
            for (int k = -radius; k <= radius; ++k)
                vertical[k + radius] = rowAt(y + k).horizontal.data();
            const double* localRows[] = { rowAt(y-1).luminance.data(), center.luminance.data(), rowAt(y+1).luminance.data() };
            for (int x = 0; x < width; ++x) {
                double blur = 0;
                for (std::size_t k = 0; k < vertical.size(); ++k)
                    blur += weights[k] * vertical[k][x];
                const double luminance = center.luminance[x];
                const double detail = luminance - blur;
                if (std::abs(detail) <= threshold) ++result.thresholdSuppressed;
                const double delta = amount * std::copysign(std::max(0.0, std::abs(detail) - threshold), detail);
                double target = luminance + delta;
                double low = luminance, high = luminance;
                for (const auto* local : localRows) {
                    for (int i = -1; i <= 1; ++i) {
                        const double value = local[reflectedPixel(x+i, width)];
                        low = std::min(low, value);
                        high = std::max(high, value);
                    }
                }
                if (settings.halo == SharpenHalo::LocalFivePercent) {
                    const double margin = 0.05 * (high - low);
                    const double limited = std::clamp(target, low - margin, high + margin);
                    if (limited != target) ++result.haloLimited;
                    target = limited;
                }
                if (settings.halo == SharpenHalo::SoftFivePercent && delta != 0) {
                    const double margin = 0.05 * (high - low);
                    const double cap = delta > 0 ? high - luminance + margin : luminance - low + margin;
                    // Near zero this has unit slope; it approaches the signed local cap
                    // smoothly without creating a hard plateau at the envelope.
                    const double limited = cap > 0 ? cap * delta / std::sqrt(cap*cap + delta*delta) : 0;
                    if (limited != delta) ++result.haloLimited;
                    target = luminance + limited;
                }
                result.maxOvershoot = std::max(result.maxOvershoot, target - high);
                result.maxUndershoot = std::max(result.maxUndershoot, low - target);
                output[x] = reconstructSharpened(center.rgb[x], luminance, target, settings.reconstruction, result);
            }
            if (cancelled()) return result;
            sink(y, center.rgb.data(), output.data(), output.size());
            ++result.rowsWritten;
        }
        result.complete = true;
        return result;
    }
}

namespace afterimage::imaging {
    // All production callers use the fixed, qualified v1 policy.
    template <typename Reader, typename Sink, typename Cancel>
    bool sharpenCompositionRows(int width, int height, Sharpening settings,
        Reader&& read, Sink&& sink, Cancel&& cancelled)
    {
        using namespace sharpening_detail;
        return sharpenRows(width, height,
            { settings.amount(), settings.radiusTenths(), settings.thresholdThousandths(),
                SharpenHalo::SoftFivePercent, SharpenReconstruction::BoundedChromaticity },
            read, sink, cancelled).complete;
    }
}