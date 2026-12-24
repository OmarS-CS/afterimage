#pragma once

#include <stdexcept>

namespace afterimage {
    class SaturationVibrance final {
    public:
        static constexpr int maximum = 100;
        explicit SaturationVibrance(int saturation = 0, int vibrance = 0)
            : saturation_(saturation), vibrance_(vibrance)
        {
            if (saturation < -maximum || saturation > maximum || vibrance < -maximum
                || vibrance > maximum)
                throw std::invalid_argument(
                    "Saturation and vibrance must be between -100 and +100.");
        }

        [[nodiscard]] int saturation() const noexcept { return saturation_; }
        [[nodiscard]] int vibrance() const noexcept { return vibrance_; }
        [[nodiscard]] bool neutral() const noexcept { return saturation_ == 0 && vibrance_ == 0; }

        friend bool operator==(SaturationVibrance a, SaturationVibrance b) noexcept
        {
            return a.saturation_ == b.saturation_ && a.vibrance_ == b.vibrance_;
        }
        friend bool operator!=(SaturationVibrance a, SaturationVibrance b) noexcept
        {
            return !(a == b);
        }

    private:
        int saturation_, vibrance_;
    };
}
