#include "master_tone_curve.hpp"

#include <stdexcept>
#include <utility>

namespace afterimage {

    namespace {
        std::string_view trim(std::string_view text)
        {
            constexpr std::string_view whitespace = " \t\r\n";
            const auto first = text.find_first_not_of(whitespace);
            return first == std::string_view::npos
                ? std::string_view {}
                : text.substr(first, text.find_last_not_of(whitespace) - first + 1);
        }

        int parseCoordinate(std::string_view text)
        {
            text = trim(text);
            if (text.empty() || (text.front() != '0' && text.front() != '1')
                || (text.size() > 1 && (text[1] != '.' || text.size() < 3 || text.size() > 5))) {
                throw std::invalid_argument("Use numbers from 0 to 1 with up to three decimal places.");
            }
            int value = (text.front() - '0') * MasterToneCurve::scale;
            int place = 100;
            for (std::size_t i = 2; i < text.size(); ++i) {
                if (text[i] < '0' || text[i] > '9') {
                    throw std::invalid_argument("Curve coordinates must be decimal numbers.");
                }
                value += (text[i] - '0') * place;
                place /= 10;
            }
            return value;
        }

        std::string formatCoordinate(int value)
        {
            if (value == 0 || value == MasterToneCurve::scale) {
                return value == 0 ? "0" : "1";
            }
            const auto digits = std::to_string(value);
            return "0." + std::string(3 - digits.size(), '0') + digits;
        }
    } // namespace

    MasterToneCurve::MasterToneCurve(std::vector<ToneCurvePoint> points)
        : points_ { std::move(points) }
    {
        if (points_.size() < 2 || points_.size() > maximumPoints) {
            throw std::invalid_argument("A master curve needs 2 to 16 points.");
        }
        if (points_.front().x != 0 || points_.back().x != scale) {
            throw std::invalid_argument("The first input must be 0 and the last must be 1.");
        }
        int previous = -minimumSpacing;
        for (const auto point : points_) {
            if (point.x < 0 || point.x > scale || point.y < 0 || point.y > scale) {
                throw std::invalid_argument("Curve coordinates must be between 0 and 1.");
            }
            if (point.x - previous < minimumSpacing) {
                throw std::invalid_argument("Curve inputs must increase at intervals of at least 0.010.");
            }
            previous = point.x;
        }
    }

    MasterToneCurve MasterToneCurve::fromText(std::string_view text)
    {
        std::vector<ToneCurvePoint> points;
        for (;;) {
            if (points.size() == maximumPoints) {
                throw std::invalid_argument("A master curve can contain at most 16 points.");
            }
            const auto separator = text.find(';');
            const auto pair = text.substr(0, separator);
            const auto comma = pair.find(',');
            if (comma == std::string_view::npos) {
                throw std::invalid_argument("Enter each point as input,output and separate points with semicolons.");
            }
            points.push_back({ parseCoordinate(pair.substr(0, comma)),
                parseCoordinate(pair.substr(comma + 1)) });
            if (separator == std::string_view::npos) {
                return MasterToneCurve { std::move(points) };
            }
            text.remove_prefix(separator + 1);
        }
    }

    std::string MasterToneCurve::toText() const
    {
        std::string text;
        for (const auto point : points_) {
            if (!text.empty()) {
                text += ';';
            }
            text += formatCoordinate(point.x) + ',' + formatCoordinate(point.y);
        }
        return text;
    }

} // namespace afterimage
