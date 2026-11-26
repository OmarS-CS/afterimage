#include "imaging/linear_rgb.hpp"

#include <gtest/gtest.h>

using namespace darkroom;
using namespace darkroom::imaging;

TEST(LinearRgbTests, RenderedWhiteBalanceDefaultsToExactIdentity)
{
    const LinearRgb source { -0.125f, 0.1234567f, 1.75f };
    auto pixel = source;
    applyRenderedRgbWhiteBalance(&pixel, 1, RenderedRgbGains {});
    EXPECT_EQ(pixel.red, source.red);
    EXPECT_EQ(pixel.green, source.green);
    EXPECT_EQ(pixel.blue, source.blue);
}

TEST(LinearRgbTests, RenderedWhiteBalanceAppliesIndependentGainsToNeutralizeAKnownTarget)
{
    LinearRgb pixel { 0.25f, 0.5f, 0.125f };
    applyRenderedRgbWhiteBalance(&pixel, 1, RenderedRgbGains { 2000, 1000, 4000 });
    EXPECT_EQ(pixel.red, 0.5f);
    EXPECT_EQ(pixel.green, 0.5f);
    EXPECT_EQ(pixel.blue, 0.5f);
}

TEST(LinearRgbTests, RenderedWhiteBalancePreservesHeadroomForExposure)
{
    LinearRgb pixel { 0.75f, 0.25f, -0.125f };
    applyRenderedRgbWhiteBalance(&pixel, 1, RenderedRgbGains { 2000, 1500, 500 });
    EXPECT_EQ(pixel.red, 1.5f);
    EXPECT_EQ(pixel.green, 0.375f);
    EXPECT_EQ(pixel.blue, -0.0625f);
    applyLinearExposure(&pixel, 1, ExposureAdjustment { -10 });
    EXPECT_EQ(pixel.red, 0.75f);
}

TEST(LinearRgbTests, ExposureUsesStopsAndRetainsHeadroom)
{
    const LinearRgb source { 0.75f, 0.125f, 0.0f };
    auto pixel = source;
    applyLinearExposure(&pixel, 1, ExposureAdjustment {});
    EXPECT_FLOAT_EQ(pixel.red, source.red);
    EXPECT_FLOAT_EQ(pixel.green, source.green);
    applyLinearExposure(&pixel, 1, ExposureAdjustment { 10 });
    EXPECT_FLOAT_EQ(pixel.red, 1.5f);
    EXPECT_FLOAT_EQ(pixel.green, 0.25f);
    EXPECT_FLOAT_EQ(pixel.blue, 0.0f);
    EXPECT_EQ(encodeSrgb8(pixel.red), 255);
    applyLinearExposure(&pixel, 1, ExposureAdjustment { -10 });
    EXPECT_FLOAT_EQ(pixel.red, source.red);
    EXPECT_FLOAT_EQ(pixel.green, source.green);
    pixel = source;
    applyLinearExposure(&pixel, 1, ExposureAdjustment { -10 });
    EXPECT_FLOAT_EQ(pixel.red, 0.375f);
}

TEST(LinearRgbTests, LegacyRecipePreservesFixedSrgbSamples)
{
    const auto brighter = legacyExposureLevels(ExposureAdjustment { 10 });
    EXPECT_EQ(brighter[0].encoded, 0);
    EXPECT_EQ(brighter[64].encoded, 90);
    EXPECT_EQ(brighter[128].encoded, 176);
    EXPECT_EQ(brighter[255].encoded, 255);
    EXPECT_EQ(legacyExposureLevels(ExposureAdjustment { -10 })[64].encoded, 44);
}
