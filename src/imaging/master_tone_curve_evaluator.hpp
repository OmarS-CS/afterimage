#pragma once

#include "core/master_tone_curve.hpp"
#include "linear_rgb.hpp"

#include <array>
#include <cstddef>

namespace afterimage::imaging {

    // Recipe 4's master RGB curve. Changes to this geometry require a new recipe.
    class MasterToneCurveEvaluator final {
    public:
        explicit MasterToneCurveEvaluator(const MasterToneCurve& curve);
        [[nodiscard]] double evaluate(double value) const noexcept;
        void apply(LinearRgb* pixels, std::size_t count) const noexcept;

    private:
        std::array<double, MasterToneCurve::maximumPoints> x_ {};
        std::array<double, MasterToneCurve::maximumPoints> y_ {};
        std::array<double, MasterToneCurve::maximumPoints> tangent_ {};
        std::size_t count_;
        bool identity_ { true };
    };

} // namespace afterimage::imaging
