#pragma once

#include "imaging/romm_rgb.hpp"

#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>

namespace afterimage::qualification {

    // Experimental only. Density is a relative working-space coordinate in stops,
    // not a measurement of physical optical density.
    enum class NegativeModel { Linear, Density, SoftDensity };
    enum class NegativeMode { Monochrome, Color };
    inline constexpr double densityKnee = 1.0 / 65536.0;
    inline constexpr double softDensityScale = 1.0 / 256.0;
    inline constexpr double ln2 = 0.69314718055994530942;

    struct NegativeSettings final {
        NegativeMode mode { NegativeMode::Color };
        std::array<double, 3> base { 1, 1, 1 };
        std::array<double, 3> black { 0, 0, 0 }; // relative density stops
        std::array<double, 3> white { 6, 6, 6 };
    };

    struct NegativeDiagnostics final {
        std::uint64_t nonpositive {}, aboveBase {}, extended {}, belowBlack {}, aboveWhite {}, invalid {};
    };

    inline std::array<double, 3> components(imaging::LinearRgb rgb)
    {
        return { rgb.red, rgb.green, rgb.blue };
    }

    inline double luminance(const std::array<double, 3>& v)
    {
        return imaging::rommLuminanceRed * v[0] + imaging::rommLuminanceGreen * v[1]
            + imaging::rommLuminanceBlue * v[2];
    }

    inline double relativeDensity(double ratio)
    {
        // The tangent continuation preserves order and distinguishes signed
        // samples. It never claims that such samples have physical density.
        return ratio >= densityKnee ? -std::log2(ratio)
            : 16.0 - (ratio - densityKnee) / (densityKnee * ln2);
    }

    inline double softDensity(double ratio)
    {
        // Bounded derivative and signed continuation, with logarithmic
        // asymptotics for ratios large relative to the explicit scale.
        static const double base = std::asinh(1.0 / softDensityScale);
        return (base - std::asinh(ratio / softDensityScale)) / ln2;
    }

    class NegativeCandidate final {
    public:
        NegativeCandidate(NegativeModel model, const NegativeSettings& settings)
            : model_(model), monochrome_(settings.mode == NegativeMode::Monochrome), base_(settings.base)
        {
            for (const auto value : base_)
                if (!std::isfinite(value) || value <= 0)
                    throw std::invalid_argument("Film base must contain finite positive components.");
            if (monochrome_) base_.fill(luminance(base_));
            for (std::size_t i = 0; i < 3; ++i) {
                const auto b = settings.black[monochrome_ ? 0 : i];
                const auto w = settings.white[monochrome_ ? 0 : i];
                if (!std::isfinite(b) || !std::isfinite(w) || b < -4 || w > 16 || w - b < .125)
                    throw std::invalid_argument("Density endpoints require -4 to 16 stops and a span of at least 0.125.");
                origin_[i] = coordinate(std::exp2(-b));
                const auto endpoint = coordinate(std::exp2(-w));
                span_[i] = endpoint - origin_[i];
            }
        }

        [[nodiscard]] bool convert(imaging::LinearRgb input, imaging::LinearRgb& output,
            NegativeDiagnostics& diagnostics) const
        {
            auto values = components(input);
            for (const auto value : values) {
                if (!std::isfinite(value)) { ++diagnostics.invalid; return false; }
            }
            if (monochrome_) values[0] = luminance(values);
            const auto channels = monochrome_ ? 1u : 3u;
            std::array<float, 3> result {};
            for (std::size_t i = 0; i < channels; ++i) {
                const auto ratio = values[i] / base_[i];
                diagnostics.nonpositive += ratio <= 0;
                diagnostics.aboveBase += ratio > 1;
                diagnostics.extended += model_ == NegativeModel::Density && ratio < densityKnee;
                diagnostics.extended += model_ == NegativeModel::SoftDensity && std::abs(ratio) < softDensityScale;
                const auto value = (coordinate(ratio) - origin_[i]) / span_[i];
                if (!std::isfinite(value) || std::abs(value) > std::numeric_limits<float>::max()) {
                    ++diagnostics.invalid;
                    return false;
                }
                diagnostics.belowBlack += value < 0;
                diagnostics.aboveWhite += value > 1;
                result[i] = static_cast<float>(value);
            }
            if (monochrome_) result.fill(result[0]);
            output = { result[0], result[1], result[2] };
            return true;
        }

    private:
        double coordinate(double ratio) const
        {
            switch (model_) {
            case NegativeModel::Linear: return -ratio;
            case NegativeModel::Density: return relativeDensity(ratio);
            case NegativeModel::SoftDensity: return softDensity(ratio);
            }
            throw std::invalid_argument("Unknown experimental model.");
        }

        NegativeModel model_;
        bool monochrome_;
        std::array<double, 3> base_, origin_ {}, span_ {};
    };

    // The study and any future production design must sample the unedited
    // upright raster. Reject an invalid patch rather than discarding its pixels.
    class FilmBaseSample final {
    public:
        bool add(imaging::LinearRgb pixel)
        {
            const auto values = components(pixel);
            for (const auto v : values)
                if (!std::isfinite(v) || v <= 0) { valid_ = false; return false; }
            for (std::size_t i = 0; i < 3; ++i) sum_[i] += values[i];
            ++count_;
            return true;
        }

        [[nodiscard]] std::array<double, 3> mean() const
        {
            if (!valid_ || !count_) throw std::invalid_argument("Invalid film-base patch.");
            return { sum_[0] / count_, sum_[1] / count_, sum_[2] / count_ };
        }

    private:
        bool valid_ { true };
        std::array<double, 3> sum_ {};
        std::uint64_t count_ {};
    };
}
