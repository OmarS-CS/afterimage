#pragma once

#include "core/noise_reduction.hpp"
#include "imaging/sharpening.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <vector>

namespace afterimage::imaging {
    struct SpatialRect {
        int x, y, width, height;
        friend constexpr bool operator==(SpatialRect a, SpatialRect b) noexcept
        {
            return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
        }
    };

    struct SpatialPlan {
        int width, height; // Full composition, in native pixels.
        SpatialRect output, denoised, upstream;
    };

    inline int spatialSupport(NoiseReduction noise, Sharpening sharp) noexcept
    {
        return noise.support() + (sharp.neutral() ? 0 : sharp.support());
    }

    namespace noise_detail {
        // The qualification rebases each vertical sum every 64 centres.
        // Anchor both horizontal passes as well, so starting a patch at an
        // arbitrary column cannot produce a different floating-point history.
        constexpr int period = 64;
        constexpr int anchor(int coordinate) noexcept { return coordinate / period * period; }
        inline int firstModel(int coordinate, int r) noexcept
        {
            return anchor(std::max(0, anchor(coordinate) - r));
        }
    }

    // Work backwards: sharpening reads denoised pixels; each guided result
    // reads local models; each model reads original moments. A running total
    // must replay its additions from the preceding composition-aligned anchor.
    // Preroll changes evaluation cost, never the mathematical kernel radius.
    inline SpatialPlan spatialPlan(int width, int height, int x, int y, int w, int h,
        NoiseReduction noise, Sharpening sharp)
    {
        if (width <= 0 || height <= 0 || width > 16384 || height > 16384
            || std::uint64_t(width) * height > 48000000 || x < 0 || y < 0
            || w <= 0 || h <= 0 || w > width - x || h > height - y)
            throw std::invalid_argument("Invalid composition or spatial rectangle.");
        const int s = sharp.neutral() ? 0 : sharp.support();
        const int left = std::max(0, x - s), top = std::max(0, y - s);
        const int right = std::min(width, x + w + s), bottom = std::min(height, y + h + s);
        const SpatialRect denoised { left, top, right - left, bottom - top };
        SpatialPlan plan { width, height, { x, y, w, h }, denoised, denoised };
        if (!noise.neutral()) {
            const int r = noise.radius();
            const int x0 = std::max(0, noise_detail::firstModel(left, r) - r);
            const int y0 = std::max(0, noise_detail::firstModel(top, r) - r);
            plan.upstream = { x0, y0, std::min(width, right + noise.support()) - x0,
                std::min(height, bottom + noise.support()) - y0 };
        }
        return plan;
    }

    namespace noise_detail {
        inline void checkPlan(const SpatialPlan& plan, NoiseReduction noise, Sharpening sharp)
        {
            const auto o = plan.output;
            const auto expected = spatialPlan(plan.width, plan.height, o.x, o.y, o.width,
                o.height, noise, sharp);
            if (!(expected.upstream == plan.upstream) || !(expected.denoised == plan.denoised))
                throw std::invalid_argument("Incompatible spatial support.");
        }

        struct Components {
            double y, u, v;
        };
        inline constexpr double red = rommLuminanceRed, green = rommLuminanceGreen,
                                blue = rommLuminanceBlue;
        inline Components decompose(LinearRgb p)
        {
            if (!std::isfinite(p.red) || !std::isfinite(p.green) || !std::isfinite(p.blue))
                throw std::runtime_error("Non-finite noise-reduction input.");
            const double y = p.red == p.green && p.green == p.blue ? p.red : rommLuminance(p);
            return { y, double(p.red) - y, double(p.blue) - y };
        }
        inline double chromaSquared(double u, double v)
        {
            const double g = -(red * u + blue * v) / green;
            return u * u + g * g + v * v;
        }
        inline LinearRgb reconstruct(LinearRgb original, Components before, Components filtered,
            NoiseReduction settings)
        {
            const double l = settings.luminance() / 100.0, c = settings.chrominance() / 100.0;
            const double dy = l * (filtered.y - before.y);
            const double du = c * (filtered.u - before.u), dv = c * (filtered.v - before.v);
            const auto finiteFloat = [](double x) {
                if (!std::isfinite(x) || std::abs(x) > std::numeric_limits<float>::max())
                    throw std::runtime_error("Noise-reduction output is not representable.");
                return static_cast<float>(x);
            };
            return { finiteFloat(double(original.red) + dy + du),
                finiteFloat(double(original.green) + dy - (red * du + blue * dv) / green),
                finiteFloat(double(original.blue) + dy + dv) };
        }

        using Values = std::array<double, 5>;
        struct OriginalRow {
            std::vector<LinearRgb> pixels;
            std::vector<Components> components;
            std::vector<Values> horizontal;
        };

        // A later sharpening row pulls from this stream. Neither stage needs a
        // full working raster. Local indices may reflect only at a true edge:
        // the first model starts at least r from an interior tile boundary,
        // and the final required model ends at least r before its other end.
        template <typename Reader, typename Cancel> class GuidedRows final {
            using Totals = std::vector<Values>;

        public:
            GuidedRows(const SpatialPlan& plan, NoiseReduction settings, Reader& reader,
                Cancel& cancel)
                : input_(plan.upstream)
                , output_(plan.denoised)
                , settings_(settings)
                , reader_(reader)
                , cancel_(cancel)
                , radius_(settings.radius())
                , modelX_(firstModel(output_.x, radius_) - input_.x)
                , outputX_(anchor(output_.x) - input_.x)
                , outputEnd_(output_.x + output_.width - input_.x)
                , modelEnd_(std::min(input_.width, outputEnd_ + radius_))
                , nextCoefficient_(firstModel(output_.y, radius_) - input_.y)
                , nextOutput_(anchor(output_.y) - input_.y)
                , originals_(std::min(input_.height, 4 * radius_ + 1))
                , coefficients_(std::min(input_.height, 2 * radius_ + 1))
                , temporary_(input_.width)
                , momentTotals_(input_.width)
                , coefficientTotals_(input_.width)
            {
                for (auto& row : originals_) {
                    row.pixels.resize(input_.width);
                    row.components.resize(input_.width);
                    row.horizontal.resize(input_.width);
                }
                for (auto& row : coefficients_)
                    row.resize(input_.width);
            }

            // Start each sum at its global anchor. The preroll updates sums
            // only. Reconstruct RGB exclusively inside the denoised rectangle.
            bool read(int row, LinearRgb* dst)
            {
                const int y = output_.y - input_.y + row;
                while (nextOutput_ <= y) {
                    if (cancel_())
                        return false;
                    const int line = nextOutput_++;
                    const bool rebase = (input_.y + line) % period == 0;
                    // Remove before overwriting the outgoing coefficient ring slot.
                    if (!rebase)
                        accumulate(coefficientTotals_, coefficientAt(line - radius_ - 1), -1);
                    const int required = std::min(input_.height - 1, line + radius_);
                    while (nextCoefficient_ <= required) {
                        if (!prepareCoefficient(nextCoefficient_))
                            return false;
                        ++nextCoefficient_;
                    }
                    if (rebase) {
                        std::fill(coefficientTotals_.begin(), coefficientTotals_.end(), Values {});
                        for (int dy = -radius_; dy <= radius_; ++dy)
                            accumulate(coefficientTotals_, coefficientAt(line + dy), 1);
                    } else {
                        accumulate(coefficientTotals_, coefficientAt(line + radius_), 1);
                    }
                }
                const auto& original = originalAt(y);
                const double side = 2 * radius_ + 1, norm = 1.0 / (side * side);
                for (int x = output_.x - input_.x; x < outputEnd_; ++x) {
                    const auto& sum = coefficientTotals_[x];
                    const auto p = original.components[x];
                    const Components filtered { (sum[0] * p.y + sum[1]) * norm,
                        (sum[2] * p.u + sum[3]) * norm, (sum[2] * p.v + sum[4]) * norm };
                    *dst++ = reconstruct(original.pixels[x], p, filtered, settings_);
                }
                return !cancel_();
            }

        private:
            OriginalRow& originalAt(int y)
            {
                return originals_[sharpening_detail::reflectedPixel(y, input_.height)
                    % originals_.size()];
            }

            Totals& coefficientAt(int y)
            {
                return coefficients_[sharpening_detail::reflectedPixel(y, input_.height)
                    % coefficients_.size()];
            }

            void horizontal(Totals& out, int first, int end)
            {
                const auto at = [&](int x) -> const Values& {
                    return temporary_[sharpening_detail::reflectedPixel(x, input_.width)];
                };
                Values sum {};
                for (int x = first; x < end; ++x) {
                    if ((input_.x + x) % period == 0) {
                        sum = {};
                        for (int dx = -radius_; dx <= radius_; ++dx) {
                            const auto& v = at(x + dx);
                            for (std::size_t i = 0; i < sum.size(); ++i)
                                sum[i] += v[i];
                        }
                    } else {
                        const auto& remove = at(x - radius_ - 1);
                        const auto& add = at(x + radius_);
                        for (std::size_t i = 0; i < sum.size(); ++i)
                            sum[i] += add[i] - remove[i];
                    }
                    out[x] = sum;
                }
            }

            static void accumulate(Totals& destination, const Totals& row, int sign)
            {
                for (std::size_t x = 0; x < destination.size(); ++x)
                    for (std::size_t i = 0; i < destination[x].size(); ++i)
                        destination[x][i] += sign * row[x][i];
            }

            bool prepareCoefficient(int y)
            {
                if (cancel_())
                    return false;
                const int required = std::min(input_.height - 1, y + radius_);
                while (nextInput_ <= required) {
                    if (cancel_())
                        return false;
                    auto& row = originalAt(nextInput_);
                    reader_(nextInput_, row.pixels.data(), row.pixels.size());
                    if (cancel_())
                        return false;
                    for (int x = 0; x < input_.width; ++x) {
                        const auto p = row.components[x] = decompose(row.pixels[x]);
                        temporary_[x] = { p.y, p.u, p.v, p.y * p.y, chromaSquared(p.u, p.v) };
                    }
                    horizontal(row.horizontal, modelX_, modelEnd_);
                    ++nextInput_;
                }
                if ((input_.y + y) % period == 0) {
                    std::fill(momentTotals_.begin(), momentTotals_.end(), Values {});
                    for (int dy = -radius_; dy <= radius_; ++dy)
                        accumulate(momentTotals_, originalAt(y + dy).horizontal, 1);
                } else {
                    accumulate(momentTotals_, originalAt(y - radius_ - 1).horizontal, -1);
                    accumulate(momentTotals_, originalAt(y + radius_).horizontal, 1);
                }
                constexpr double epsY = .020 * .020, epsC = .030 * .030;
                const double side = 2 * radius_ + 1, norm = 1.0 / (side * side);
                for (int x = modelX_; x < modelEnd_; ++x) {
                    auto sum = momentTotals_[x];
                    for (auto& v : sum)
                        v *= norm;
                    const double vy = std::max(0.0, sum[3] - sum[0] * sum[0]);
                    const double vc = std::max(0.0, sum[4] - chromaSquared(sum[1], sum[2]));
                    const double ay = vy / (vy + epsY), joint = vy + vc, ac = joint / (joint + epsC);
                    temporary_[x] = { ay, (1 - ay) * sum[0], ac, (1 - ac) * sum[1], (1 - ac) * sum[2] };
                }
                horizontal(coefficientAt(y), outputX_, outputEnd_);
                return !cancel_();
            }

            SpatialRect input_, output_;
            NoiseReduction settings_;
            Reader& reader_;
            Cancel& cancel_;
            int radius_, modelX_, outputX_, outputEnd_, modelEnd_;
            int nextInput_ = 0, nextCoefficient_, nextOutput_;
            std::vector<OriginalRow> originals_;
            std::vector<Totals> coefficients_;
            Totals temporary_, momentTotals_, coefficientTotals_;
        };
    }

    // Dimensions and both radii are validated before multiplication. At the
    // 16384-column limit this is < 38 MiB, including a conservative allowance
    // for vector records, allocation headers and the sharpening kernel. Input,
    // display and output storage belong to the caller.
    inline std::size_t spatialScratchBytes(
        const SpatialPlan& plan, NoiseReduction noise, Sharpening sharp)
    {
        noise_detail::checkPlan(plan, noise, sharp);
        const std::size_t w = plan.upstream.width, h = plan.upstream.height;
        std::size_t bytes = 0;
        if (!noise.neutral()) {
            const auto r = std::size_t(noise.radius());
            bytes += w * (std::min(h, 4 * r + 1)
                                * (sizeof(LinearRgb) + sizeof(noise_detail::Components)
                                    + sizeof(noise_detail::Values))
                            + (std::min(h, 2 * r + 1) + 3) * sizeof(noise_detail::Values));
        }
        const auto d = plan.denoised;
        bytes += std::size_t(d.width) * sizeof(LinearRgb);
        if (!sharp.neutral())
            bytes += std::size_t(d.width) * std::min(d.height, 2 * sharp.support() + 1)
                * (sizeof(LinearRgb) + 2 * sizeof(double));
        // At most 17 original rows, 9 model rows and 19 sharpening rows.
        // Fewer than 128 heap allocations, allowing 256 bytes each.
        return bytes + 128 * 256;
    }

    inline std::size_t spatialScratchBytes(
        int width, int height, NoiseReduction noise, Sharpening sharp)
    {
        return spatialScratchBytes(
            spatialPlan(width, height, 0, 0, width, height, noise, sharp), noise, sharp);
    }

    // The reader supplies complete upstream rows in order, starting at local
    // row zero. Sink coordinates are local to output, and the first pixel
    // pointer holds the denoised centre row (the sharpening input).
    template <typename Reader, typename Sink, typename Cancel>
    bool spatialCompositionRows(const SpatialPlan& plan, NoiseReduction noise, Sharpening sharp,
        Reader&& read, Sink&& sink, Cancel&& cancelled)
    {
        noise_detail::checkPlan(plan, noise, sharp);
        if (cancelled())
            return false;
        const auto d = plan.denoised;
        const auto write = [&](int row, const LinearRgb* input, const LinearRgb* result,
                               std::size_t) {
            const int y = row + d.y - plan.output.y;
            const int x = plan.output.x - d.x;
            if (y >= 0 && y < plan.output.height)
                sink(y, input + x, result + x, std::size_t(plan.output.width));
        };
        if (noise.neutral())
            return sharpenCompositionRows(d.width, d.height, sharp, read, write, cancelled);

        noise_detail::GuidedRows<Reader, Cancel> guided(plan, noise, read, cancelled);
        bool stopped = false;
        const auto next = [&](int y, LinearRgb* dst, std::size_t) {
            if (!guided.read(y, dst))
                stopped = true;
        };
        return sharpenCompositionRows(d.width, d.height, sharp, next, write,
            [&] { return stopped || cancelled(); });
    }

    template <typename Reader, typename Sink, typename Cancel>
    bool spatialCompositionRows(int width, int height, NoiseReduction noise, Sharpening sharp,
        Reader&& read, Sink&& sink, Cancel&& cancelled)
    {
        if (noise.neutral())
            return sharpenCompositionRows(width, height, sharp, read, sink, cancelled);
        return spatialCompositionRows(
            spatialPlan(width, height, 0, 0, width, height, noise, sharp), noise, sharp,
            read, sink, cancelled);
    }
}
