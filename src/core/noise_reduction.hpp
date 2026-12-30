#pragma once

#include <stdexcept>

namespace afterimage {
    // Strengths are integral percentages. Radius is the native-pixel radius
    // of each of the two successive guided-filter windows.
    class NoiseReduction final {
    public:
        static constexpr int semanticVersion = 1;
        static constexpr int maximumRadius = 4;

        explicit NoiseReduction(int luminance = 0, int chrominance = 0, int radius = 2)
            : luminance_(luminance), chrominance_(chrominance), radius_(radius)
        {
            if (luminance < 0 || luminance > 100 || chrominance < 0 || chrominance > 100
                || radius < 1 || radius > maximumRadius)
                throw std::invalid_argument("Invalid Noise Reduction v1 parameters.");
        }

        [[nodiscard]] int luminance() const noexcept { return luminance_; }
        [[nodiscard]] int chrominance() const noexcept { return chrominance_; }
        [[nodiscard]] int radius() const noexcept { return radius_; }
        [[nodiscard]] bool neutral() const noexcept { return !luminance_ && !chrominance_; }
        [[nodiscard]] int support() const noexcept { return neutral() ? 0 : 2 * radius_; }

        friend bool operator==(NoiseReduction a, NoiseReduction b) noexcept
        {
            return a.luminance_ == b.luminance_ && a.chrominance_ == b.chrominance_
                && a.radius_ == b.radius_;
        }
        friend bool operator!=(NoiseReduction a, NoiseReduction b) noexcept { return !(a == b); }

    private:
        int luminance_, chrominance_, radius_;
    };
}
