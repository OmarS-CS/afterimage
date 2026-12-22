#include "imaging/rgb_histogram.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <iterator>
#include <limits>
#include <numeric>

using namespace afterimage;
using namespace afterimage::imaging;

namespace {

    void expectTotals(const RgbHistogram& histogram, std::uint64_t pixels)
    {
        EXPECT_EQ(histogram.totalPixels, pixels);
        for (const auto* channel : { &histogram.red, &histogram.green, &histogram.blue }) {
            const auto binned
                = std::accumulate(channel->bins.begin(), channel->bins.end(), std::uint64_t {});
            EXPECT_EQ(binned + channel->underRange + channel->overRange + channel->nonFinite,
                pixels);
        }
    }

} // namespace

TEST(RgbHistogramTests, ZeroAndOneOccupyTheEndpointBins)
{
    std::array<LinearRgb, 12> pixels {};
    RgbHistogram zero;
    zero.add(pixels.data(), pixels.size());
    expectTotals(zero, pixels.size());
    EXPECT_EQ(zero.red.bins.front(), pixels.size());
    EXPECT_EQ(zero.green.bins.front(), pixels.size());
    EXPECT_EQ(zero.blue.bins.front(), pixels.size());
    pixels.fill({ 1.0f, 1.0f, 1.0f });
    RgbHistogram one;
    one.add(pixels.data(), pixels.size());
    expectTotals(one, pixels.size());
    EXPECT_EQ(one.red.bins.back(), pixels.size());
    EXPECT_EQ(one.green.bins.back(), pixels.size());
    EXPECT_EQ(one.blue.bins.back(), pixels.size());
    EXPECT_EQ(pixels.front().red, 1.0f);
}

TEST(RgbHistogramTests, BinsLinearBoundariesIndependentlyForEachChannel)
{
    const LinearRgb pixels[] {
        { std::nextafter(1.0f / 256.0f, 0.0f), 1.0f / 256.0f, 0.5f },
        { 0.25f, std::nextafter(0.5f, 0.0f), std::nextafter(1.0f, 0.0f) },
    };
    RgbHistogram histogram;
    histogram.add(pixels, std::size(pixels));
    expectTotals(histogram, std::size(pixels));
    EXPECT_EQ(histogram.red.bins[0], 1u);
    EXPECT_EQ(histogram.red.bins[64], 1u);
    EXPECT_EQ(histogram.green.bins[1], 1u);
    EXPECT_EQ(histogram.green.bins[127], 1u);
    EXPECT_EQ(histogram.blue.bins[128], 1u);
    EXPECT_EQ(histogram.blue.bins[255], 1u);
}

TEST(RgbHistogramTests, RangeCountsDoNotEnterBinsOrCountAPixelTwice)
{
    const LinearRgb pixels[] {
        { std::nextafter(0.0f, -1.0f), -32.0f, -0.5f },
        { std::nextafter(1.0f, 2.0f), 9.0f, 32.0f },
        { -1.0f, 2.0f, 0.5f },
        { 0.25f, 0.0f, 1.0f },
    };
    RgbHistogram histogram;
    histogram.add(pixels, std::size(pixels));
    expectTotals(histogram, std::size(pixels));
    EXPECT_EQ(histogram.red.underRange, 2u);
    EXPECT_EQ(histogram.green.underRange, 1u);
    EXPECT_EQ(histogram.blue.underRange, 1u);
    EXPECT_EQ(histogram.red.overRange, 1u);
    EXPECT_EQ(histogram.green.overRange, 2u);
    EXPECT_EQ(histogram.blue.overRange, 1u);
    EXPECT_EQ(histogram.pixelsWithAnyChannelUnderRange, 2u);
    EXPECT_EQ(histogram.pixelsWithAnyChannelOverRange, 2u);
    EXPECT_EQ(histogram.red.bins.front(), 0u);
    EXPECT_EQ(histogram.red.bins.back(), 0u);
    EXPECT_EQ(histogram.green.bins.front(), 1u);
    EXPECT_EQ(histogram.blue.bins.back(), 1u);
}

TEST(RgbHistogramTests, NonFiniteSamplesAreDiagnosedOutsideTheRangeCounts)
{
    const auto nan = std::numeric_limits<float>::quiet_NaN();
    const auto infinity = std::numeric_limits<float>::infinity();
    const LinearRgb pixels[] {
        { nan, -infinity, infinity },
        { 0.5f, nan, -1.0f },
        { infinity, 2.0f, 1.0f },
    };
    RgbHistogram histogram;
    histogram.add(pixels, std::size(pixels));
    expectTotals(histogram, std::size(pixels));
    EXPECT_EQ(histogram.red.nonFinite, 2u);
    EXPECT_EQ(histogram.green.nonFinite, 2u);
    EXPECT_EQ(histogram.blue.nonFinite, 1u);
    EXPECT_EQ(histogram.pixelsWithAnyChannelUnderRange, 1u);
    EXPECT_EQ(histogram.pixelsWithAnyChannelOverRange, 1u);
    EXPECT_EQ(histogram.red.underRange, 0u);
    EXPECT_EQ(histogram.red.overRange, 0u);
    EXPECT_EQ(histogram.green.underRange, 0u);
    EXPECT_EQ(histogram.green.overRange, 1u);
    EXPECT_EQ(histogram.blue.underRange, 1u);
    EXPECT_EQ(histogram.blue.overRange, 0u);
}

TEST(RgbHistogramTests, RenderedExposureMovesBinsAndRepeatsExactly)
{
    LinearRgb pixels[] { { 0.125f, 0.25f, 0.5f }, { 0.0f, 0.5f, 0.75f } };
    RgbHistogram neutral;
    neutral.add(pixels, std::size(pixels));
    EXPECT_EQ(neutral.red.bins[32], 1u);
    EXPECT_EQ(neutral.green.bins[64], 1u);
    EXPECT_EQ(neutral.blue.bins[192], 1u);
    applyLinearExposure(pixels, std::size(pixels), ExposureAdjustment { 10 });
    RgbHistogram brighter;
    brighter.add(pixels, std::size(pixels));
    expectTotals(brighter, std::size(pixels));
    EXPECT_EQ(brighter.red.bins[64], 1u);
    EXPECT_EQ(brighter.green.bins[128], 1u);
    EXPECT_EQ(brighter.blue.bins.back(), 1u);
    EXPECT_EQ(brighter.blue.overRange, 1u);
    EXPECT_EQ(brighter.blue.nonFinite, 0u);
    EXPECT_EQ(pixels[1].blue, 1.5f);
    RgbHistogram repeated;
    repeated.add(pixels, 1);
    repeated.add(pixels + 1, 1);
    EXPECT_EQ(repeated.red.bins, brighter.red.bins);
    EXPECT_EQ(repeated.green.bins, brighter.green.bins);
    EXPECT_EQ(repeated.blue.bins, brighter.blue.bins);
    EXPECT_EQ(repeated.blue.overRange, brighter.blue.overRange);
    EXPECT_EQ(repeated.pixelsWithAnyChannelOverRange, brighter.pixelsWithAnyChannelOverRange);
    expectTotals(repeated, std::size(pixels));
}
