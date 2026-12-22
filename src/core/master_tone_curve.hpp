#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace afterimage {

    struct ToneCurvePoint final {
        int x;
        int y;

        friend bool operator==(ToneCurvePoint lhs, ToneCurvePoint rhs) noexcept
        {
            return lhs.x == rhs.x && lhs.y == rhs.y;
        }
    };

    // Authored coordinates are integer thousandths of the normalized range.
    class MasterToneCurve final {
    public:
        static constexpr int scale = 1000;
        static constexpr int minimumSpacing = 10;
        static constexpr std::size_t maximumPoints = 16;
        static constexpr std::string_view identityText = "0,0;1,1";

        MasterToneCurve() = default;
        explicit MasterToneCurve(std::vector<ToneCurvePoint> points);

        [[nodiscard]] static MasterToneCurve fromText(std::string_view text);
        [[nodiscard]] std::string toText() const;
        [[nodiscard]] const std::vector<ToneCurvePoint>& points() const noexcept { return points_; }

        friend bool operator==(const MasterToneCurve& lhs, const MasterToneCurve& rhs) noexcept
        {
            return lhs.points_ == rhs.points_;
        }

    private:
        std::vector<ToneCurvePoint> points_ { { 0, 0 }, { scale, scale } };
    };

} // namespace afterimage
