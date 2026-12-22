#pragma once

#include <stdexcept>

namespace afterimage {

    // User-edit multipliers on rendered linear RGB, stored in thousandths.
    class RenderedRgbGains final {
    public:
        static constexpr int identity = 1000;
        static constexpr int minimum = 250;
        static constexpr int maximum = 4000;

        RenderedRgbGains() = default;
        RenderedRgbGains(int red, int green, int blue)
            : red_ { red }, green_ { green }, blue_ { blue }
        {
            if (red < minimum || red > maximum || green < minimum || green > maximum
                || blue < minimum || blue > maximum) {
                throw std::invalid_argument("Rendered RGB gains must be between 0.250 and 4.000.");
            }
        }

        [[nodiscard]] int red() const noexcept { return red_; }
        [[nodiscard]] int green() const noexcept { return green_; }
        [[nodiscard]] int blue() const noexcept { return blue_; }

        friend bool operator==(RenderedRgbGains lhs, RenderedRgbGains rhs) noexcept
        {
            return lhs.red_ == rhs.red_ && lhs.green_ == rhs.green_ && lhs.blue_ == rhs.blue_;
        }

        friend bool operator!=(RenderedRgbGains lhs, RenderedRgbGains rhs) noexcept
        {
            return !(lhs == rhs);
        }

    private:
        int red_ { identity };
        int green_ { identity };
        int blue_ { identity };
    };

} // namespace afterimage
