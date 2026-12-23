#include "imaging/highlights_shadows.hpp"
#include "imaging/scanline_edits.hpp"

#include <gtest/gtest.h>
#include <array>
#include <cstring>
#include <limits>

using namespace afterimage;
using namespace afterimage::imaging;

namespace {
    // Independent solution of the normalized XYZ primary scaling, followed by
    // a Hermite transition (rather than the production smoothstep expression).
    long double referenceY(LinearRgb rgb)
    {
        const long double blue = (0.2958L / 0.3585L) / (0.9633L / 0.0001L);
        const long double red
            = (0.3457L / 0.3585L - (1 - blue) * 0.1596L / 0.8404L - blue * 0.0366L / 0.0001L)
            / (0.7347L / 0.2653L - 0.1596L / 0.8404L);
        return red * rgb.red + (1 - red - blue) * rgb.green + blue * rgb.blue;
    }

    long double referenceGain(long double y, int highlights, int shadows)
    {
        if (y <= 0)
            return std::pow(2.0L, shadows / 50.0L);
        const auto distance = std::log(y / 0.18L) / (4 * std::log(2.0L));
        const auto t = std::min(std::abs(distance), 1.0L);
        const auto w = 1 - (1 + 2 * t) * (1 - t) * (1 - t);
        return std::pow(2.0L, w * (distance < 0 ? shadows : highlights) / 50.0L);
    }
}

TEST(HighlightsShadowsV1, IndependentReferenceAndExactIdentity)
{
    EXPECT_THROW(HighlightsShadows(101, 0), std::invalid_argument);
    EXPECT_THROW(HighlightsShadows(0, -101), std::invalid_argument);
    const std::array<LinearRgb, 11> colors { { { .18f, .18f, .18f }, { .01f, .01f, .01f },
        { 2, 2, 2 }, { 10, 4, 8 }, { -.1f, .02f, 1 }, { .1f, -1, 3 }, { -1, -2, -3 }, { 0, 0, 0 },
        { 1e-35f, 0, 0 }, { .2f, .4f, .6f }, { 0, 0, 1 } } };
    auto neutral = colors;
    applyHighlightsShadows(neutral.data(), neutral.size(), HighlightsShadows());
    EXPECT_EQ(std::memcmp(neutral.data(), colors.data(), sizeof(colors)), 0);
    for (int h : { -100, -53, 0, 71, 100 }) {
        for (int s : { -100, -57, 0, 43, 100 }) {
            auto actual = colors, repeated = colors;
            applyHighlightsShadows(actual.data(), actual.size(), HighlightsShadows(h, s));
            applyHighlightsShadows(repeated.data(), repeated.size(), HighlightsShadows(h, s));
            EXPECT_EQ(std::memcmp(actual.data(), repeated.data(), sizeof(actual)), 0);
            for (std::size_t i = 0; i < colors.size(); ++i) {
                const auto c = colors[i];
                const auto gain = referenceGain(referenceY(c), h, s);
                for (const auto pair : { std::pair<float, float> { actual[i].red, c.red },
                         { actual[i].green, c.green }, { actual[i].blue, c.blue } }) {
                    const auto expected = static_cast<double>(pair.second * gain);
                    EXPECT_NEAR(pair.first, expected, std::max(1e-37, std::abs(expected) * 2e-7));
                }
            }
        }
    }
    auto invalid = LinearRgb { std::numeric_limits<float>::quiet_NaN(), 1, -2 };
    applyHighlightsShadows(&invalid, 1, HighlightsShadows(100, 100));
    EXPECT_TRUE(std::isnan(invalid.red));
    EXPECT_EQ(invalid.green, 1);
    EXPECT_EQ(invalid.blue, -2);
}

TEST(HighlightsShadowsV1, MonotonicAllControlValuesAndFixedAnchors)
{
    EXPECT_DOUBLE_EQ(highlightsShadowsGain(.18, HighlightsShadows(100, -100)), 1);
    EXPECT_DOUBLE_EQ(highlightsShadowsGain(.18 / 16, HighlightsShadows(0, 100)), 4);
    EXPECT_DOUBLE_EQ(highlightsShadowsGain(.18 * 16, HighlightsShadows(-100, 0)), .25);
    // Only one weight is nonzero on each side of middle grey, so testing each
    // individual parameter across both halves covers every combined setting.
    for (int value = -100; value <= 100; ++value) {
        const HighlightsShadows controls(value, value);
        double previous = 0;
        for (int step = -2048; step <= 2048; ++step) {
            const auto y = .18 * std::exp2(step / 256.0);
            const auto mapped = y * highlightsShadowsGain(y, controls);
            ASSERT_GT(mapped, previous);
            previous = mapped;
        }
    }
    double previous = 0;
    for (int step = -2048; step <= 2048; ++step) {
        const auto y = .18 * std::exp2(step / 256.0);
        const auto mapped = y * highlightsShadowsGain(y, HighlightsShadows(-100, 100));
        ASSERT_GT(mapped, previous);
        previous = mapped;
    }
}

TEST(HighlightsShadowsV1, ScanlineOperationOrdering)
{
    EditRecipe recipe;
    recipe.exposure = ExposureAdjustment(7);
    recipe.whiteBalance = RenderedRgbGains(1300, 900, 1100);
    recipe.masterCurve = MasterToneCurve::fromText("0,0;0.5,0.35;1,1");
    recipe.highlightsShadows = HighlightsShadows(-80, 90);
    LinearRgb actual { .05f, .13f, .8f }, expected = actual;
    applyRenderedRgbWhiteBalance(&expected, 1, recipe.whiteBalance);
    applyLinearExposure(&expected, 1, recipe.exposure);
    const auto gain = referenceGain(referenceY(expected), -80, 90);
    expected = { static_cast<float>(expected.red * gain), static_cast<float>(expected.green * gain),
        static_cast<float>(expected.blue * gain) };
    MasterToneCurveEvaluator(recipe.masterCurve).apply(&expected, 1);
    ScanlineEdits(recipe).apply(&actual, 1, nullptr);
    EXPECT_NEAR(actual.red, expected.red, 2e-7);
    EXPECT_NEAR(actual.green, expected.green, 2e-7);
    EXPECT_NEAR(actual.blue, expected.blue, 2e-7);
}
