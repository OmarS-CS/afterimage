#include "core/master_tone_curve.hpp"
#include "imaging/master_tone_curve_evaluator.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <limits>
#include <stdexcept>

using namespace afterimage;
using namespace afterimage::imaging;

TEST(MasterToneCurveTests, IdentityIsExactInsideAndOutsideTheDomain)
{
    const MasterToneCurveEvaluator identity { MasterToneCurve {} };
    const MasterToneCurveEvaluator diagonal {
        MasterToneCurve::fromText("0,0; 0.023,0.023; 0.777,0.777; 1,1")
    };
    for (const double x : { -2.0, -0.0, 0.0, 0.12345, 0.5, 1.0, 1.5, 128.0 }) {
        EXPECT_EQ(identity.evaluate(x), x);
        EXPECT_EQ(diagonal.evaluate(x), x);
    }
    EXPECT_TRUE(std::signbit(identity.evaluate(-0.0)));
}

TEST(MasterToneCurveTests, PassesThroughKnotsAndUsesKnownPchipValues)
{
    const MasterToneCurveEvaluator curve { MasterToneCurve::fromText("0,0; 0.5,0.25; 1,1") };
    EXPECT_EQ(curve.evaluate(0.0), 0.0);
    EXPECT_EQ(curve.evaluate(0.5), 0.25);
    EXPECT_EQ(curve.evaluate(1.0), 1.0);
    EXPECT_DOUBLE_EQ(curve.evaluate(0.25), 0.078125);
    EXPECT_DOUBLE_EQ(curve.evaluate(0.75), 0.546875);
    constexpr double step = 0.00001;
    const auto leftSlope = (curve.evaluate(0.5) - curve.evaluate(0.5 - step)) / step;
    const auto rightSlope = (curve.evaluate(0.5 + step) - curve.evaluate(0.5)) / step;
    EXPECT_NEAR(leftSlope, 0.75, 0.0001);
    EXPECT_NEAR(rightSlope, 0.75, 0.0001);
}

TEST(MasterToneCurveTests, PreservesShapeAcrossUnequalIntervalsAndReversals)
{
    for (const auto* text : { "0,0;0.015,0.4;0.4,0.4;0.95,0.8;1,1",
             "0,1;0.02,0.8;0.7,0.5;1,0",
             "0,0;0.48,0.95;0.52,0.05;1,0.9" }) {
        SCOPED_TRACE(text);
        const auto model = MasterToneCurve::fromText(text);
        const MasterToneCurveEvaluator curve { model };
        for (std::size_t i = 1; i < model.points().size(); ++i) {
            const auto a = model.points()[i - 1];
            const auto b = model.points()[i];
            const auto start = a.x / 1000.0;
            const auto end = b.x / 1000.0;
            double previous = curve.evaluate(start);
            for (int step = 1; step < 100; ++step) {
                const auto value = curve.evaluate(start + (end - start) * step / 100.0);
                if (b.y >= a.y) {
                    EXPECT_GE(value + 1e-12, previous);
                    EXPECT_LE(value, b.y / 1000.0 + 1e-12);
                }
                else {
                    EXPECT_LE(value, previous + 1e-12);
                    EXPECT_GE(value + 1e-12, b.y / 1000.0);
                }
                previous = value;
            }
        }
    }
}

TEST(MasterToneCurveTests, ExtrapolatesWithActualBoundedEndpointTangents)
{
    const MasterToneCurveEvaluator curve { MasterToneCurve::fromText("0,0.1;0.5,0.4;1,0.9") };
    EXPECT_DOUBLE_EQ(curve.evaluate(0), 0.1);
    EXPECT_DOUBLE_EQ(curve.evaluate(1), 0.9);
    EXPECT_NEAR(curve.evaluate(-0.5), -0.1, 1e-12);
    EXPECT_NEAR(curve.evaluate(1.5), 1.5, 1e-12);

    const MasterToneCurveEvaluator steep { MasterToneCurve::fromText("0,0;0.01,0.8;0.99,0.2;1,1") };
    EXPECT_DOUBLE_EQ(steep.evaluate(-0.5), -2.0);
    EXPECT_DOUBLE_EQ(steep.evaluate(1.5), 3.0);
    constexpr double step = 1e-8;
    EXPECT_NEAR((steep.evaluate(step) - steep.evaluate(0)) / step, 4, 0.001);
    EXPECT_NEAR((steep.evaluate(1) - steep.evaluate(1 - step)) / step, 4, 0.001);
}

TEST(MasterToneCurveTests, AppliesAfterExposureWithoutClippingHeadroom)
{
    const MasterToneCurveEvaluator curve { MasterToneCurve::fromText("0,0;0.5,0.25;1,1") };
    LinearRgb pixel { 0.75f, 0.25f, -0.125f };
    applyLinearExposure(&pixel, 1, ExposureAdjustment { 10 });
    curve.apply(&pixel, 1);
    EXPECT_EQ(pixel.red, 2.0f);
    EXPECT_EQ(pixel.green, 0.25f);
    EXPECT_EQ(pixel.blue, 0.0f);
    EXPECT_TRUE(std::isnan(curve.evaluate(std::numeric_limits<double>::quiet_NaN())));
    EXPECT_EQ(curve.evaluate(std::numeric_limits<double>::infinity()),
        std::numeric_limits<double>::infinity());
}

TEST(MasterToneCurveTests, ValidatesAndRoundTripsAuthoredPoints)
{
    const auto curve = MasterToneCurve::fromText(" 0,0 ; 0.50,0.25 ; 1,1 ");
    EXPECT_EQ(curve.toText(), "0,0;0.500,0.250;1,1");
    EXPECT_EQ(MasterToneCurve::fromText(curve.toText()), curve);
    EXPECT_EQ(MasterToneCurve {}.toText(), MasterToneCurve::identityText);
    for (const auto* text : { "0,0;0.5,0.4;0.5,0.6;1,1", "0,0;0.7,0.4;0.3,0.5;1,1",
             "0,0;0.5,NaN;1,1", "0,0;0.5,inf;1,1", "0,0", "0,0;1,1.01", "0,0;0.5,-0.1;1,1",
             "0,0;0.001,0.99;1,1", "0,0;0.1234,0.5;1,1", "0.1,0;1,1", "0,0;1,1;" }) {
        SCOPED_TRACE(text);
        EXPECT_THROW((void)MasterToneCurve::fromText(text), std::invalid_argument);
    }
    std::vector<ToneCurvePoint> tooMany(17, { 500, 500 });
    EXPECT_THROW((void)MasterToneCurve(tooMany), std::invalid_argument);
}
