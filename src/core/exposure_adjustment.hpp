#pragma once

#include <stdexcept>

namespace afterimage {

    class ExposureAdjustment final {
    public:
        static constexpr int maxTenths = 50;

        explicit ExposureAdjustment(int tenths = 0) : tenths_ { tenths }
        {
            if (tenths < -maxTenths || tenths > maxTenths) {
                throw std::invalid_argument("Exposure must be between -5.0 and +5.0 EV.");
            }
        }

        [[nodiscard]] int tenths() const noexcept { return tenths_; }

    private:
        int tenths_;
    };

} // namespace afterimage
