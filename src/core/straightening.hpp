#pragma once

#include <algorithm>
#include <cstdint>
#include <optional>
#include <stdexcept>

namespace afterimage {
    class StraighteningAngle final {
    public:
        static constexpr int maximum = 4500;
        explicit StraighteningAngle(int centidegrees = 0) : value_(centidegrees)
        {
            if (value_ < -maximum || value_ > maximum)
                throw std::invalid_argument("Straightening must be between -45 and +45 degrees.");
        }
        [[nodiscard]] int centidegrees() const noexcept { return value_; }
        friend bool operator==(StraighteningAngle a, StraighteningAngle b) noexcept
        {
            return a.value_ == b.value_;
        }
        friend bool operator!=(StraighteningAngle a, StraighteningAngle b) noexcept
        {
            return !(a == b);
        }

    private:
        int value_;
    };

    struct StraighteningGeometry final {
        int inputWidth, inputHeight, width, height;
        double cosine, sine;

        struct Point {
            double x, y;
        };
        // Output pixel centres have integer indices. The image centre is (size-1)/2.
        [[nodiscard]] Point source(double x, double y) const noexcept
        {
            const double dx = x - (width - 1) * 0.5;
            const double dy = y - (height - 1) * 0.5;
            return { cosine * dx + sine * dy + (inputWidth - 1) * 0.5,
                -sine * dx + cosine * dy + (inputHeight - 1) * 0.5 };
        }
    };

    // V1 uses deterministic Q30 coefficients. Integer Taylor recurrence and
    // truncation are fixed independently of the platform's libm and FP mode.
    [[nodiscard]] inline std::optional<StraighteningGeometry> straighteningGeometry(
        int width, int height, StraighteningAngle angle) noexcept
    {
        if (width <= 0 || height <= 0 || width > 16384 || height > 16384)
            return std::nullopt;
        if (angle.centidegrees() == 0)
            return StraighteningGeometry { width, height, width, height, 1, 0 };
        if (width <= 4 || height <= 4)
            return std::nullopt;
        constexpr std::int64_t unit = std::int64_t { 1 } << 30;
        constexpr std::int64_t pi = 3373259426LL;
        const auto value = angle.centidegrees();
        const auto radians = (pi * (value < 0 ? -value : value) + 9000) / 18000;
        const auto square = radians * radians / unit;
        auto cosTerm = unit, sinTerm = radians;
        auto cos = cosTerm, sin = sinTerm;
        for (int n = 1; n <= 7; ++n) {
            cosTerm = -(cosTerm * square / unit) / ((2 * n - 1) * (2 * n));
            sinTerm = -(sinTerm * square / unit) / ((2 * n) * (2 * n + 1));
            cos += cosTerm;
            sin += sinTerm;
        }
        const auto widthLimit = (width - 4) * unit;
        const auto heightLimit = (height - 4) * unit;
        const auto denominatorW = cos * width + sin * height;
        const auto denominatorH = sin * width + cos * height;
        // Floor each dimension using the smaller of the two rational limits.
        // All products below are bounded by 2^59.
        auto scaled = [&](int dimension) {
            return static_cast<int>(std::min(
                dimension * widthLimit / denominatorW, dimension * heightLimit / denominatorH));
        };
        const int outputWidth = scaled(width), outputHeight = scaled(height);
        if (outputWidth < 1 || outputHeight < 1
            || cos * outputWidth + sin * outputHeight > widthLimit
            || sin * outputWidth + cos * outputHeight > heightLimit)
            return std::nullopt;
        return StraighteningGeometry { width, height, outputWidth, outputHeight,
            static_cast<double>(cos) / unit, static_cast<double>(value < 0 ? -sin : sin) / unit };
    }
}
