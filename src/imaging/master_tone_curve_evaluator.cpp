#include "master_tone_curve_evaluator.hpp"

#include <algorithm>
#include <cmath>

namespace afterimage::imaging {

    namespace {
        double endpointTangent(double width, double nextWidth, double slope, double nextSlope)
        {
            const auto tangent = ((2 * width + nextWidth) * slope - width * nextSlope)
                / (width + nextWidth);
            if (slope == 0 || std::signbit(tangent) != std::signbit(slope)) {
                return 0;
            }
            // PCHIP endpoint adjustment followed by the recipe's extrapolation limit.
            const auto shapeLimit = std::signbit(slope) != std::signbit(nextSlope)
                ? 3 * std::abs(slope)
                : std::abs(tangent);
            const auto magnitude = std::min({ std::abs(tangent), shapeLimit, 4.0 });
            return std::copysign(magnitude, tangent);
        }
    } // namespace

    MasterToneCurveEvaluator::MasterToneCurveEvaluator(const MasterToneCurve& curve)
        : count_ { curve.points().size() }
    {
        const auto& points = curve.points();
        for (std::size_t i = 0; i < count_; ++i) {
            x_[i] = points[i].x / static_cast<double>(MasterToneCurve::scale);
            y_[i] = points[i].y / static_cast<double>(MasterToneCurve::scale);
            identity_ = identity_ && points[i].x == points[i].y;
        }
        if (identity_) {
            return;
        }
        std::array<double, MasterToneCurve::maximumPoints - 1> width {};
        std::array<double, MasterToneCurve::maximumPoints - 1> slope {};
        for (std::size_t i = 0; i + 1 < count_; ++i) {
            width[i] = x_[i + 1] - x_[i];
            slope[i] = (y_[i + 1] - y_[i]) / width[i];
        }
        if (count_ == 2) {
            tangent_[0] = tangent_[1] = slope[0];
            return;
        }
        const auto last = count_ - 1;
        tangent_[0] = endpointTangent(width[0], width[1], slope[0], slope[1]);
        tangent_[last] = endpointTangent(width[last - 1], width[last - 2],
            slope[last - 1], slope[last - 2]);
        for (std::size_t i = 1; i < last; ++i) {
            const auto left = slope[i - 1];
            const auto right = slope[i];
            if (left != 0 && right != 0 && std::signbit(left) == std::signbit(right)) {
                const auto w1 = 2 * width[i] + width[i - 1];
                const auto w2 = width[i] + 2 * width[i - 1];
                tangent_[i] = (w1 + w2) / (w1 / left + w2 / right);
            }
        }
    }

    double MasterToneCurveEvaluator::evaluate(double value) const noexcept
    {
        if (identity_ || !std::isfinite(value)) {
            return value;
        }
        const auto last = count_ - 1;
        if (value <= 0) {
            return y_[0] + value * tangent_[0];
        }
        if (value >= 1) {
            return y_[last] + (value - 1) * tangent_[last];
        }
        const auto right = static_cast<std::size_t>(
            std::lower_bound(x_.data() + 1, x_.data() + count_, value) - x_.data());
        if (value == x_[right]) {
            return y_[right];
        }
        const auto left = right - 1;
        const auto width = x_[right] - x_[left];
        const auto t = (value - x_[left]) / width;
        const auto u = 1 - t;
        return u * u * ((1 + 2 * t) * y_[left] + t * width * tangent_[left])
            + t * t * ((3 - 2 * t) * y_[right] - u * width * tangent_[right]);
    }

    void MasterToneCurveEvaluator::apply(LinearRgb* pixels, std::size_t count) const noexcept
    {
        if (identity_) {
            return;
        }
        for (std::size_t i = 0; i < count; ++i) {
            pixels[i].red = static_cast<float>(evaluate(pixels[i].red));
            pixels[i].green = static_cast<float>(evaluate(pixels[i].green));
            pixels[i].blue = static_cast<float>(evaluate(pixels[i].blue));
        }
    }

} // namespace afterimage::imaging
