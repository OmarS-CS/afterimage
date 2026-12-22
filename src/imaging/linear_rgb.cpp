#include "linear_rgb.hpp"

#include <algorithm>
#include <cmath>

namespace afterimage::imaging {

    namespace {
        double toLinear(double encoded)
        {
            return encoded <= 0.04045 ? encoded / 12.92 : std::pow((encoded + 0.055) / 1.055, 2.4);
        }

        std::uint8_t toByte(double linear)
        {
            linear = std::clamp(linear, 0.0, 1.0);
            const auto encoded = linear <= 0.0031308 ? linear * 12.92
                                                     : 1.055 * std::pow(linear, 1.0 / 2.4) - 0.055;
            return static_cast<std::uint8_t>(std::lround(encoded * 255.0));
        }
    } // namespace

    void applyRenderedRgbWhiteBalance(
        LinearRgb* pixels, std::size_t count, RenderedRgbGains gains)
    {
        if (gains == RenderedRgbGains {}) {
            return;
        }
        constexpr auto scale = static_cast<float>(RenderedRgbGains::identity);
        const float red = static_cast<float>(gains.red()) / scale;
        const float green = static_cast<float>(gains.green()) / scale;
        const float blue = static_cast<float>(gains.blue()) / scale;
        for (std::size_t i = 0; i < count; ++i) {
            pixels[i].red *= red;
            pixels[i].green *= green;
            pixels[i].blue *= blue;
        }
    }

    void applyLinearExposure(LinearRgb* pixels, std::size_t count, ExposureAdjustment exposure)
    {
        const auto gain = static_cast<float>(std::exp2(exposure.tenths() / 10.0));
        for (std::size_t i = 0; i < count; ++i) {
            pixels[i].red *= gain;
            pixels[i].green *= gain;
            pixels[i].blue *= gain;
        }
    }

    float decodeSrgb(float encoded) { return static_cast<float>(toLinear(encoded)); }

    std::uint8_t encodeSrgb8(float linear) { return toByte(linear); }

    std::array<LegacyExposureLevel, 256> legacyExposureLevels(ExposureAdjustment exposure)
    {
        std::array<LegacyExposureLevel, 256> levels {};
        const auto gain = std::exp2(exposure.tenths() / 10.0);
        for (std::size_t i = 0; i < levels.size(); ++i) {
            const auto linear = toLinear(static_cast<double>(i) / 255.0) * gain;
            levels[i] = { linear, toByte(linear) };
        }
        return levels;
    }

} // namespace afterimage::imaging
