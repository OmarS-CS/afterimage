#pragma once

#include "imaging/romm_rgb.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <vector>

namespace afterimage::qualification {
    using imaging::LinearRgb;

    enum class NoiseMethod { Gaussian, JointBilateral, Guided };
    struct NoiseSettings {
        int luminance = 50, chrominance = 75, radius = 2;
        double sigmaY = .02, sigmaC = .03;
        void validate() const
        {
            if (luminance < 0 || luminance > 100 || chrominance < 0 || chrominance > 100
                || radius < 1 || radius > 4 || !std::isfinite(sigmaY) || !std::isfinite(sigmaC)
                || sigmaY < .001 || sigmaY > .1 || sigmaC < .001 || sigmaC > .1)
                throw std::invalid_argument("Invalid noise-reduction qualification settings.");
        }
        bool neutral() const noexcept { return luminance == 0 && chrominance == 0; }
    };

    struct NoiseComponents {
        double y, u, v;
    };
    inline constexpr double noiseRed = .28807112822929337, noiseGreen = .7118432178101014,
                            noiseBlue = .00008565396060525903;

    inline NoiseComponents noiseDecompose(LinearRgb p)
    {
        if (!std::isfinite(p.red) || !std::isfinite(p.green) || !std::isfinite(p.blue))
            throw std::runtime_error("Non-finite noise-reduction input.");
        const double y = p.red == p.green && p.green == p.blue ? p.red : imaging::rommLuminance(p);
        return { y, double(p.red) - y, double(p.blue) - y };
    }
    inline double noiseChromaSquared(double u, double v)
    {
        const double g = -(noiseRed * u + noiseBlue * v) / noiseGreen;
        return u * u + g * g + v * v;
    }
    inline LinearRgb noiseReconstruct(LinearRgb original, NoiseComponents before,
        NoiseComponents filtered, NoiseSettings settings)
    {
        const double l = settings.luminance / 100.0, c = settings.chrominance / 100.0;
        const double dy = l * (filtered.y - before.y);
        const double du = c * (filtered.u - before.u), dv = c * (filtered.v - before.v);
        const auto finiteFloat = [](double x) {
            if (!std::isfinite(x) || std::abs(x) > std::numeric_limits<float>::max())
                throw std::runtime_error("Noise-reduction output is not representable.");
            return static_cast<float>(x);
        };
        return { finiteFloat(double(original.red) + dy + du),
            finiteFloat(
                double(original.green) + dy - (noiseRed * du + noiseBlue * dv) / noiseGreen),
            finiteFloat(double(original.blue) + dy + dv) };
    }
    inline int noiseReflect(int coordinate, int size) noexcept
    {
        if (size == 1)
            return 0;
        const int period = 2 * (size - 1);
        coordinate %= period;
        if (coordinate < 0)
            coordinate += period;
        return coordinate < size ? coordinate : period - coordinate;
    }

    // Guided local model. The common chroma slope derives from joint luminance
    // and full chromatic-deviation variance, preserving isoluminant edges.
    // Each stage uses reflected horizontal and vertical box means. A pull row
    // reader lets a later spatial operator consume this output without a frame.
    template <typename Reader, typename Cancel> class GuidedNoiseRows final {
        using Values = std::array<double, 5>;
        struct OriginalRow {
            std::vector<LinearRgb> pixels;
            std::vector<NoiseComponents> components;
            std::vector<Values> horizontal;
        };

    public:
        GuidedNoiseRows(int width, int height, NoiseSettings settings, Reader& reader,
            Cancel& cancel, bool runningVertical = true)
            : width_(width), height_(height), settings_(settings), reader_(reader), cancel_(cancel),
              runningVertical_(runningVertical)
        {
            settings_.validate();
            if (width <= 0 || height <= 0 || width > 16384 || height > 16384
                || std::uint64_t(width) * height > 48000000)
                throw std::invalid_argument("Invalid noise-reduction composition dimensions.");
            if (settings_.neutral())
                return;
            radius_ = settings_.radius;
            originals_.resize(std::min(height, 4 * radius_ + 1));
            coefficients_.resize(std::min(height, 2 * radius_ + 1));
            temporary_.resize(width);
            if (runningVertical_) {
                momentTotals_.resize(width);
                coefficientTotals_.resize(width);
            }
            for (auto& row : originals_) {
                row.pixels.resize(width);
                row.components.resize(width);
                row.horizontal.resize(width);
            }
            for (auto& row : coefficients_)
                row.resize(width);
        }
        std::size_t scratchBytes() const noexcept
        {
            std::size_t bytes = originals_.capacity() * sizeof(OriginalRow)
                + coefficients_.capacity() * sizeof(std::vector<Values>)
                + (temporary_.capacity() + momentTotals_.capacity() + coefficientTotals_.capacity())
                    * sizeof(Values);
            for (const auto& row : originals_)
                bytes += row.pixels.capacity() * sizeof(LinearRgb)
                    + row.components.capacity() * sizeof(NoiseComponents)
                    + row.horizontal.capacity() * sizeof(Values);
            for (const auto& row : coefficients_)
                bytes += row.capacity() * sizeof(Values);
            return bytes;
        }
        bool read(int y, LinearRgb* output, std::size_t count)
        {
            if (y != nextOutput_ || y >= height_ || count != std::size_t(width_))
                throw std::invalid_argument("Noise-reduction rows must be consumed sequentially.");
            if (cancel_())
                return false;
            if (settings_.neutral()) {
                if (!reader_(y, output, count))
                    return false;
                ++nextOutput_;
                return !cancel_();
            }
            const bool rebase = y % 64 == 0;
            // Remove the old coefficient row before a new one overwrites its ring slot.
            if (runningVertical_ && !rebase)
                accumulate(coefficientTotals_, coefficientAt(y - radius_ - 1), -1);
            const int required = std::min(height_ - 1, y + radius_);
            while (nextCoefficient_ <= required) {
                if (cancel_() || !prepareCoefficient(nextCoefficient_))
                    return false;
                ++nextCoefficient_;
            }
            if (runningVertical_) {
                if (rebase) {
                    std::fill(coefficientTotals_.begin(), coefficientTotals_.end(), Values {});
                    for (int dy = -radius_; dy <= radius_; ++dy)
                        accumulate(coefficientTotals_, coefficientAt(y + dy), 1);
                }
                else {
                    accumulate(coefficientTotals_, coefficientAt(y + radius_), 1);
                }
            }
            const auto& original = originalAt(y);
            const double side = 2 * radius_ + 1, normalization = 1.0 / (side * side);
            for (int x = 0; x < width_; ++x) {
                Values sum {};
                if (runningVertical_)
                    sum = coefficientTotals_[x];
                else
                    for (int dy = -radius_; dy <= radius_; ++dy) {
                        const auto& v = coefficientAt(y + dy)[x];
                        for (std::size_t i = 0; i < sum.size(); ++i)
                            sum[i] += v[i];
                    }
                const auto p = original.components[x];
                const NoiseComponents filtered { (sum[0] * p.y + sum[1]) * normalization,
                    (sum[2] * p.u + sum[3]) * normalization,
                    (sum[2] * p.v + sum[4]) * normalization };
                output[x] = noiseReconstruct(original.pixels[x], p, filtered, settings_);
            }
            ++nextOutput_;
            return !cancel_();
        }
        int reads() const noexcept { return nextInput_; }

    private:
        OriginalRow& originalAt(int y)
        {
            return originals_[noiseReflect(y, height_) % originals_.size()];
        }
        std::vector<Values>& coefficientAt(int y)
        {
            return coefficients_[noiseReflect(y, height_) % coefficients_.size()];
        }
        template <typename Row> void horizontal(const Row& input, std::vector<Values>& output)
        {
            Values sum {};
            for (int dx = -radius_; dx <= radius_; ++dx) {
                const auto& v = input[noiseReflect(dx, width_)];
                for (std::size_t i = 0; i < sum.size(); ++i)
                    sum[i] += v[i];
            }
            for (int x = 0; x < width_; ++x) {
                output[x] = sum;
                if (x + 1 < width_) {
                    const auto& remove = input[noiseReflect(x - radius_, width_)];
                    const auto& add = input[noiseReflect(x + radius_ + 1, width_)];
                    for (std::size_t i = 0; i < sum.size(); ++i)
                        sum[i] += add[i] - remove[i];
                }
            }
        }
        static void accumulate(
            std::vector<Values>& destination, const std::vector<Values>& row, int sign)
        {
            for (std::size_t x = 0; x < destination.size(); ++x)
                for (std::size_t i = 0; i < destination[x].size(); ++i)
                    destination[x][i] += sign * row[x][i];
        }
        bool prepareCoefficient(int y)
        {
            const int required = std::min(height_ - 1, y + radius_);
            while (nextInput_ <= required) {
                if (cancel_())
                    return false;
                auto& row = originalAt(nextInput_);
                if (!reader_(nextInput_, row.pixels.data(), row.pixels.size()))
                    return false;
                for (int x = 0; x < width_; ++x) {
                    const auto p = row.components[x] = noiseDecompose(row.pixels[x]);
                    temporary_[x] = { p.y, p.u, p.v, p.y * p.y, noiseChromaSquared(p.u, p.v) };
                }
                horizontal(temporary_, row.horizontal);
                ++nextInput_;
            }
            if (runningVertical_) {
                if (y % 64 == 0) {
                    std::fill(momentTotals_.begin(), momentTotals_.end(), Values {});
                    for (int dy = -radius_; dy <= radius_; ++dy)
                        accumulate(momentTotals_, originalAt(y + dy).horizontal, 1);
                }
                else {
                    accumulate(momentTotals_, originalAt(y - radius_ - 1).horizontal, -1);
                    accumulate(momentTotals_, originalAt(y + radius_).horizontal, 1);
                }
            }
            const double side = 2 * radius_ + 1, norm = 1 / (side * side);
            const double epsY = settings_.sigmaY * settings_.sigmaY,
                         epsC = settings_.sigmaC * settings_.sigmaC;
            for (int x = 0; x < width_; ++x) {
                Values sum {};
                if (runningVertical_)
                    sum = momentTotals_[x];
                else
                    for (int dy = -radius_; dy <= radius_; ++dy) {
                        const auto& v = originalAt(y + dy).horizontal[x];
                        for (std::size_t i = 0; i < sum.size(); ++i)
                            sum[i] += v[i];
                    }
                for (auto& v : sum)
                    v *= norm;
                const double vy = std::max(0.0, sum[3] - sum[0] * sum[0]);
                const double vc = std::max(0.0, sum[4] - noiseChromaSquared(sum[1], sum[2]));
                const double ay = vy / (vy + epsY), joint = vy + vc, ac = joint / (joint + epsC);
                temporary_[x] = { ay, (1 - ay) * sum[0], ac, (1 - ac) * sum[1], (1 - ac) * sum[2] };
            }
            horizontal(temporary_, coefficientAt(y));
            return !cancel_();
        }
        int width_, height_, radius_ = 0, nextInput_ = 0, nextCoefficient_ = 0, nextOutput_ = 0;
        NoiseSettings settings_;
        Reader& reader_;
        Cancel& cancel_;
        bool runningVertical_;
        std::vector<OriginalRow> originals_;
        std::vector<std::vector<Values>> coefficients_;
        std::vector<Values> temporary_, momentTotals_, coefficientTotals_;
    };
}
