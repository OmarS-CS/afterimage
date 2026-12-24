#include "imaging/saturation_vibrance.hpp"
#include "imaging/scanline_edits.hpp"

#include <gtest/gtest.h>
#include <array>
#include <cstring>

using namespace afterimage;
using namespace afterimage::imaging;

namespace {
    long double referenceY(LinearRgb p)
    {
        const auto b = (.2958L / .3585L) / (.9633L / .0001L);
        const auto r = (.3457L / .3585L - (1 - b) * .1596L / .8404L - b * .0366L / .0001L)
            / (.7347L / .2653L - .1596L / .8404L);
        return r * p.red + (1 - r - b) * p.green + b * p.blue;
    }

    std::array<long double, 3> reference(LinearRgb p, int s, int v)
    {
        const auto y = referenceY(p);
        const std::array<long double, 3> c { p.red - y, p.green - y, p.blue - y };
        const auto d = std::max({ std::abs(c[0]), std::abs(c[1]), std::abs(c[2]) });
        if (!d)
            return { p.red, p.green, p.blue };
        const auto neutralFraction = std::abs(y) / (d + std::abs(y));
        const auto weight = neutralFraction * neutralFraction * (3 - 2 * neutralFraction);
        const auto gain = (100 + s) / 100.0L * std::pow(2.0L, v * weight / 100.0L);
        return { y + c[0] * gain, y + c[1] * gain, y + c[2] * gain };
    }

    LinearRgb evaluated(LinearRgb p, int saturation, int vibrance)
    {
        applySaturationVibrance(&p, 1, SaturationVibrance(saturation, vibrance));
        return p;
    }
}

TEST(SaturationVibranceV1, IndependentReferenceLuminanceAndDirection)
{
    EXPECT_THROW(SaturationVibrance(101, 0), std::invalid_argument);
    EXPECT_THROW(SaturationVibrance(0, -101), std::invalid_argument);
    const std::array<LinearRgb, 12> samples { { { 0, -0.0f, 0 }, { .18f, .18f, .18f },
        { -2, -2, -2 }, { 3, 3, 3 }, { .07f, .06f, .051f }, { .8f, .01f, .01f },
        { -1, .4046975f, -5 }, { -1, -.1f, -.5f }, { 5, 2, -1 }, { 1e-35f, -2e-35f, 3e-35f },
        { 0, 0, 1 }, { .21f, .18f, .16f } } };
    for (auto p : samples) {
        const auto neutral = evaluated(p, 0, 0);
        EXPECT_EQ(std::memcmp(&p, &neutral, sizeof(p)), 0);
        const double scale
            = std::max({ std::abs(p.red), std::abs(p.green), std::abs(p.blue), 1e-37f });
        for (int s : { -100, -50, 0, 40, 100 }) {
            for (int v : { -100, -28, 0, 62, 100 }) {
                const auto actual = evaluated(p, s, v), repeated = evaluated(p, s, v);
                const auto expected = reference(p, s, v);
                EXPECT_EQ(std::memcmp(&actual, &repeated, sizeof(actual)), 0);
                if (p.red == p.green && p.green == p.blue)
                    EXPECT_EQ(std::memcmp(&p, &actual, sizeof(actual)), 0);
                EXPECT_NEAR(actual.red, static_cast<double>(expected[0]), scale * 4e-7);
                EXPECT_NEAR(actual.green, static_cast<double>(expected[1]), scale * 4e-7);
                EXPECT_NEAR(actual.blue, static_cast<double>(expected[2]), scale * 4e-7);
                EXPECT_NEAR(static_cast<double>(referenceY(actual)),
                    static_cast<double>(referenceY(p)), scale * 2e-7);
                if (s == -100) {
                    EXPECT_EQ(actual.red, actual.green);
                    EXPECT_EQ(actual.red, actual.blue);
                    EXPECT_EQ(actual.red, evaluated(p, -100, 0).red);
                }
            }
        }
    }
    const auto invalid = evaluated({ std::numeric_limits<float>::quiet_NaN(), 1, -2 }, 100, 100);
    EXPECT_TRUE(std::isnan(invalid.red));
    EXPECT_EQ(invalid.green, 1);
    EXPECT_EQ(invalid.blue, -2);
    const auto overflow = evaluated({ std::numeric_limits<float>::max(), 0, 0 }, 100, 100);
    EXPECT_EQ(overflow.red, std::numeric_limits<float>::infinity());
}

TEST(SaturationVibranceV1, FixedLuminanceMonotonicityAndAttenuation)
{
    const auto input = [](double y, double d) {
        return LinearRgb { static_cast<float>(y + d),
            static_cast<float>(y - d * .28807112822929337 / .7118432178101014),
            static_cast<float>(y) };
    };
    for (int v = -100; v <= 100; ++v) {
        for (double y : { -.18, 0.0, .18 }) {
            double previous = 0;
            for (int step = -512; step <= 512; ++step) {
                const auto p = input(y, std::exp2(step / 64.0));
                const auto result = evaluated(p, 0, v);
                const double chroma = result.red - result.blue;
                ASSERT_GT(chroma, previous);
                previous = chroma;
            }
        }
    }
    double previous = 2;
    for (int step = -256; step <= 256; ++step) {
        const auto p = input(.18, std::exp2(step / 64.0));
        const auto result = evaluated(p, 0, 100);
        const double gain = (result.red - result.blue) / (p.red - p.blue);
        EXPECT_LT(gain, previous);
        previous = gain;
    }
}

TEST(SaturationVibranceV1, ScanlineOrdering)
{
    EditRecipe recipe;
    recipe.exposure = ExposureAdjustment(7);
    recipe.whiteBalance = RenderedRgbGains(1290, 970, 880);
    recipe.highlightsShadows = HighlightsShadows(-56, 57);
    recipe.masterCurve = MasterToneCurve::fromText("0,0;0.5,0.32;1,1");
    recipe.saturationVibrance = SaturationVibrance(-37, 64);
    LinearRgb p { .05f, .13f, .8f }, actual = p;
    auto base = recipe;
    base.saturationVibrance = SaturationVibrance {};
    ScanlineEdits(base).apply(&p, 1, nullptr);
    ScanlineEdits(recipe).apply(&actual, 1, nullptr);
    const auto expected = reference(p, -37, 64);
    EXPECT_NEAR(actual.red, static_cast<double>(expected[0]), 4e-7);
    EXPECT_NEAR(actual.green, static_cast<double>(expected[1]), 4e-7);
    EXPECT_NEAR(actual.blue, static_cast<double>(expected[2]), 4e-7);
}
