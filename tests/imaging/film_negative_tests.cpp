#include "film_negative_candidate.hpp"

#include <gtest/gtest.h>
#include <algorithm>

using namespace afterimage::qualification;
using afterimage::imaging::LinearRgb;

namespace {
    long double reference(NegativeModel model, long double sample, long double base,
        long double black, long double white)
    {
        const auto ratio = sample / base;
        if (model == NegativeModel::Linear) {
            const auto b = std::pow(2.L, -black), w = std::pow(2.L, -white);
            return (b - ratio) / (b - w);
        }
        if (model == NegativeModel::SoftDensity) {
            const auto coordinate = [](long double t) {
                const auto x=std::abs(t)*256.L;
                return std::copysign(std::log(x+std::sqrt(1.L+x*x)),t);
            };
            const auto b=coordinate(std::pow(2.L,-black)), w=coordinate(std::pow(2.L,-white));
            return (b-coordinate(ratio))/(b-w);
        }
        const auto knee = std::pow(2.L, -16.L);
        const auto coordinate = ratio >= knee ? -std::log(ratio) / std::log(2.L)
            : 16.L + (1.L - ratio / knee) / std::log(2.L);
        return (coordinate - black) / (white - black);
    }
}

TEST(FilmNegativeQualification, IndependentReferenceAndMonotonicity)
{
    NegativeSettings settings;
    settings.base = { .82, .31, .047 };
    settings.black = { -.5, .25, .75 };
    settings.white = { 4.5, 6.25, 8.75 };
    for (const auto model : {NegativeModel::Linear, NegativeModel::Density, NegativeModel::SoftDensity}) {
        NegativeCandidate candidate(model, settings);
        NegativeDiagnostics diagnostics;
        LinearRgb previous { std::numeric_limits<float>::infinity(),
            std::numeric_limits<float>::infinity(), std::numeric_limits<float>::infinity() };
        for (int step = 0; step <= 10000; ++step) {
            const double ratio = -.002 + step * .0002;
            const LinearRgb input { float(settings.base[0]*ratio), float(settings.base[1]*ratio), float(settings.base[2]*ratio) };
            LinearRgb output {};
            ASSERT_TRUE(candidate.convert(input, output, diagnostics));
            const auto actual = components(output), source = components(input), preceding = components(previous);
            for (std::size_t i = 0; i < 3; ++i) {
                const auto expected = double(reference(model, source[i], settings.base[i], settings.black[i], settings.white[i]));
                EXPECT_NEAR(actual[i], expected, 2e-6 * std::max(1.0, std::abs(expected)));
                EXPECT_LE(actual[i], preceding[i]);
            }
            previous = output;
        }
        EXPECT_GT(diagnostics.nonpositive, 0u);
        EXPECT_GT(diagnostics.aboveBase, 0u);
        EXPECT_GT(diagnostics.aboveWhite, 0u);
        EXPECT_GT(diagnostics.belowBlack, 0u);
        EXPECT_EQ(diagnostics.invalid, 0u);
    }
}

TEST(FilmNegativeQualification, EndpointsNeutralityAndSignedContinuation)
{
    NegativeSettings settings;
    settings.base = { .5, .25, .125 };
    settings.black.fill(0); settings.white.fill(4);
    for (const auto model : {NegativeModel::Linear, NegativeModel::Density, NegativeModel::SoftDensity}) {
        for (const auto mode : {NegativeMode::Monochrome, NegativeMode::Color}) {
            settings.mode = mode;
            NegativeCandidate candidate(model, settings);
            NegativeDiagnostics counts;
            LinearRgb black {}, white {}, neutral {}, extended {}, zero {};
            ASSERT_TRUE(candidate.convert({.5f,.25f,.125f}, black, counts));
            ASSERT_TRUE(candidate.convert({.03125f,.015625f,.0078125f}, white, counts));
            ASSERT_TRUE(candidate.convert({.125f,.0625f,.03125f}, neutral, counts));
            EXPECT_EQ(black.red, 0); EXPECT_EQ(black.green, 0); EXPECT_EQ(black.blue, 0);
            EXPECT_EQ(white.red, 1); EXPECT_EQ(white.green, 1); EXPECT_EQ(white.blue, 1);
            EXPECT_EQ(neutral.red, neutral.green); EXPECT_EQ(neutral.blue, neutral.green);
            ASSERT_TRUE(candidate.convert({0,0,0}, zero, counts));
            ASSERT_TRUE(candidate.convert({-.00001f,-.00001f,-.00001f}, extended, counts));
            EXPECT_GT(extended.red, zero.red);
            EXPECT_GT(zero.red, 1);
            const LinearRgb mixed { -.03f, .13f, .4f };
            ASSERT_TRUE(candidate.convert(mixed, extended, counts));
            if (mode == NegativeMode::Monochrome) {
                EXPECT_EQ(extended.red, extended.green); EXPECT_EQ(extended.blue, extended.green);
            }
        }
    }
}

TEST(FilmNegativeQualification, BaseValidationSensitivityAndDiscontinuity)
{
    FilmBaseSample samples;
    ASSERT_TRUE(samples.add({.5f,.25f,.125f}));
    ASSERT_TRUE(samples.add({.75f,.5f,.25f}));
    const auto average = samples.mean();
    EXPECT_EQ(average[0], .625); EXPECT_EQ(average[1], .375); EXPECT_EQ(average[2], .1875);
    EXPECT_FALSE(samples.add({1,0,1}));
    EXPECT_THROW((void)samples.mean(), std::invalid_argument);
    NegativeSettings settings;
    settings.base[0] = 0;
    EXPECT_THROW(NegativeCandidate(NegativeModel::Density, settings), std::invalid_argument);
    settings.base[0] = 1; settings.white[0] = 0;
    EXPECT_THROW(NegativeCandidate(NegativeModel::Density, settings), std::invalid_argument);
    settings.white[0] = 6;
    NegativeCandidate exact(NegativeModel::Density, settings);
    settings.base[0] *= 1.01;
    NegativeCandidate perturbed(NegativeModel::Density, settings);
    NegativeDiagnostics counts;
    LinearRgb a{}, b{};
    ASSERT_TRUE(exact.convert({.25f,.25f,.25f}, a, counts));
    ASSERT_TRUE(perturbed.convert({.25f,.25f,.25f}, b, counts));
    EXPECT_NEAR(b.red-a.red, std::log2(1.01)/6, 1e-7);
    EXPECT_FALSE(exact.convert({std::numeric_limits<float>::infinity(),0,0}, b, counts));
    EXPECT_EQ(counts.invalid, 1u);
    EXPECT_NEAR(relativeDensity(densityKnee * (1-1e-7)), 16, 2e-7);
    EXPECT_NEAR(relativeDensity(densityKnee * (1+1e-7)), 16, 2e-7);
}

TEST(FilmNegativeQualification, MixingChannelsDoesNotPreservePhysicalRatios)
{
    // A positive 2-channel mixing example. Both base and sample are admissible,
    // but channel-wise normalization after the matrix cannot recover the ratios.
    const double a = .8, b = .2, t1 = .125, t2 = .75;
    const double mixed = (.7*a*t1+.3*b*t2)/(.7*a+.3*b);
    EXPECT_GT(std::abs(mixed-t1), .05);
    EXPECT_GT(std::abs(relativeDensity(mixed)-relativeDensity(t1)), .5);
}

TEST(FilmNegativeQualification, SyntheticDensityPatchRecoveryAndResidualColorCorrection)
{
    NegativeSettings calibrated;
    calibrated.base = { .8, .28, .065 };
    calibrated.black = { .15, .35, .7 };
    calibrated.white = { 4.2, 5.4, 6.1 };
    NegativeCandidate density(NegativeModel::Density, calibrated);
    NegativeCandidate linear(NegativeModel::Linear, calibrated);
    auto common = calibrated;
    common.black.fill(0); common.white.fill(5);
    NegativeCandidate uncorrected(NegativeModel::Density, common);
    for (const auto positive : {LinearRgb{0,0,0}, LinearRgb{.1f,.1f,.1f}, LinearRgb{.5f,.5f,.5f},
             LinearRgb{.02f,.6f,.9f}, LinearRgb{1,1,1}, LinearRgb{1.1f,.3f,.7f}}) {
        const auto p=components(positive);
        std::array<float,3> scan{};
        for(std::size_t i=0;i<3;++i)
            scan[i]=float(calibrated.base[i]*std::pow(2.L,-(calibrated.black[i]+p[i]*(calibrated.white[i]-calibrated.black[i]))));
        NegativeDiagnostics counts;
        LinearRgb recovered{}, baseline{}, noCorrection{};
        const LinearRgb input{scan[0],scan[1],scan[2]};
        ASSERT_TRUE(density.convert(input,recovered,counts));
        ASSERT_TRUE(linear.convert(input,baseline,counts));
        ASSERT_TRUE(uncorrected.convert(input,noCorrection,counts));
        const auto result=components(recovered);
        for(std::size_t i=0;i<3;++i) EXPECT_NEAR(result[i],p[i],2e-6);
        if(positive.red==.5f && positive.green==.5f) {
            EXPECT_GT(std::abs(baseline.red-.5f),.25f);
            EXPECT_GT(std::abs(noCorrection.red-noCorrection.blue),.15f);
        }
    }
}
