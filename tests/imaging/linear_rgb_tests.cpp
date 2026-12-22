#include "imaging/linear_rgb.hpp"
#include "imaging/romm_rgb.hpp"

#include <gtest/gtest.h>

using namespace afterimage;
using namespace afterimage::imaging;

TEST(LinearRgbTests, BradfordRommConversionPreservesNeutralAndSignedHeadroom)
{
    const auto white = linearSrgbToRomm({ 1, 1, 1 });
    EXPECT_FLOAT_EQ(white.red, 1);
    EXPECT_FLOAT_EQ(white.green, 1);
    EXPECT_FLOAT_EQ(white.blue, 1);
    const auto red = linearSrgbToRomm({ 1, 0, 0 });
    EXPECT_NEAR(red.red, 0.529280406, 1e-7);
    EXPECT_NEAR(red.green, 0.098366222, 1e-7);
    EXPECT_NEAR(red.blue, 0.016875341, 1e-7);
    const auto signedRomm = linearSrgbToRomm({ -0.25f, 0.125f, 1.75f });
    EXPECT_GT(signedRomm.blue, 1);
    const auto rgb = linearRommToSrgb(signedRomm);
    EXPECT_NEAR(rgb.red, -0.25f, 2e-7);
    EXPECT_NEAR(rgb.green, 0.125f, 2e-7);
    EXPECT_NEAR(rgb.blue, 1.75f, 2e-7);
}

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
