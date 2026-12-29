#pragma once

#include <stdexcept>

namespace afterimage {
    class Sharpening final {
    public:
        static constexpr int semanticVersion = 1;
        explicit Sharpening(int amount = 0, int radius = 10, int threshold = 3)
            : amount_(amount), radius_(radius), threshold_(threshold)
        {
            if (amount < 0 || amount > 200 || radius < 5 || radius > 30
                || threshold < 0 || threshold > 20)
                throw std::invalid_argument("Invalid Sharpening v1 parameters.");
        }
        [[nodiscard]] int amount() const noexcept { return amount_; }
        [[nodiscard]] int radiusTenths() const noexcept { return radius_; }
        [[nodiscard]] int thresholdThousandths() const noexcept { return threshold_; }
        [[nodiscard]] bool neutral() const noexcept { return amount_ == 0; }
        [[nodiscard]] int support() const noexcept { return (3 * radius_ + 9) / 10; }
        friend bool operator==(Sharpening a, Sharpening b) noexcept
        { return a.amount_ == b.amount_ && a.radius_ == b.radius_ && a.threshold_ == b.threshold_; }
        friend bool operator!=(Sharpening a, Sharpening b) noexcept { return !(a == b); }
    private:
        int amount_, radius_, threshold_;
    };
}
