#include "rgb_histogram.hpp"

#include <cmath>

namespace afterimage::imaging {

    namespace {
        void countSample(ChannelHistogram& channel, double value, bool& under, bool& over)
        {
            if (!std::isfinite(value)) {
                ++channel.nonFinite;
            }
            else if (value < 0.0) {
                ++channel.underRange;
                under = true;
            }
            else if (value > 1.0) {
                ++channel.overRange;
                over = true;
            }
            else {
                constexpr auto binCount = ChannelHistogram::binCount;
                const auto bin = value == 1.0 ? binCount - 1
                                              : static_cast<std::size_t>(value * binCount);
                ++channel.bins[bin];
            }
        }
    } // namespace

    void RgbHistogram::add(const LinearRgb* pixels, std::size_t count)
    {
        for (std::size_t i = 0; i < count; ++i) {
            add(pixels[i].red, pixels[i].green, pixels[i].blue);
        }
    }

    void RgbHistogram::add(double redValue, double greenValue, double blueValue)
    {
        bool under = false;
        bool over = false;
        countSample(red, redValue, under, over);
        countSample(green, greenValue, under, over);
        countSample(blue, blueValue, under, over);
        ++totalPixels;
        pixelsWithAnyChannelUnderRange += under;
        pixelsWithAnyChannelOverRange += over;
    }

} // namespace afterimage::imaging
