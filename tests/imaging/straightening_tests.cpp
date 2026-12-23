#include "core/straightening.hpp"
#include "imaging/straightening.hpp"

#include <gtest/gtest.h>
#include <array>
#include <cmath>

using namespace afterimage;
using namespace afterimage::imaging;

TEST(StraighteningV1, CentidegreeGeometryAndSafeNeighbourhoods)
{
    EXPECT_THROW(StraighteningAngle(4501), std::invalid_argument);
    EXPECT_THROW(StraighteningAngle(-4501), std::invalid_argument);
    const auto zero = straighteningGeometry(1, 1, StraighteningAngle {});
    ASSERT_TRUE(zero);
    EXPECT_EQ(zero->width, 1);
    EXPECT_EQ(zero->height, 1);
    EXPECT_FALSE(straighteningGeometry(4, 100, StraighteningAngle(1)));
    constexpr std::array<std::array<int, 2>, 8> sizes { { { 401, 251 }, { 251, 401 }, { 400, 250 },
        { 5, 5 }, { 9, 16384 }, { 16384, 9 }, { 17, 53 }, { 6024, 4020 } } };
    constexpr long double pi = 3.141592653589793238462643383279502884L;
    for (const auto size : sizes) {
        for (int angle = -4500; angle <= 4500; ++angle) {
            const auto geometry
                = straighteningGeometry(size[0], size[1], StraighteningAngle(angle));
            const auto c = std::cos(angle * pi / 18000), s = std::sin(angle * pi / 18000);
            const auto scale = std::min((size[0] - 4) / (c * size[0] + std::abs(s) * size[1]),
                (size[1] - 4) / (std::abs(s) * size[0] + c * size[1]));
            if (!geometry) {
                EXPECT_TRUE(scale * size[0] < 1.001L || scale * size[1] < 1.001L);
                continue;
            }
            EXPECT_GT(geometry->width, 0);
            EXPECT_GT(geometry->height, 0);
            if (!angle) {
                EXPECT_EQ(geometry->width, size[0]);
                EXPECT_EQ(geometry->height, size[1]);
                continue;
            }
            EXPECT_NEAR(geometry->cosine, static_cast<double>(c), 1e-8);
            EXPECT_NEAR(geometry->sine, static_cast<double>(s), 1e-8);
            EXPECT_NEAR(geometry->width, static_cast<double>(std::floor(scale * size[0])), 1.0);
            EXPECT_NEAR(geometry->height, static_cast<double>(std::floor(scale * size[1])), 1.0);
            for (const int x : { 0, geometry->width - 1 }) {
                for (const int y : { 0, geometry->height - 1 }) {
                    const auto point = geometry->source(x, y);
                    EXPECT_GE(std::floor(point.x) - 1, 0);
                    EXPECT_LT(std::floor(point.x) + 2, size[0]);
                    EXPECT_GE(std::floor(point.y) - 1, 0);
                    EXPECT_LT(std::floor(point.y) + 2, size[1]);
                    const auto dx = x - (geometry->width - 1) * 0.5L;
                    const auto dy = y - (geometry->height - 1) * 0.5L;
                    EXPECT_NEAR(point.x,
                        static_cast<double>(c * dx + s * dy + (size[0] - 1) * 0.5L), 0.001);
                    EXPECT_NEAR(point.y,
                        static_cast<double>(-s * dx + c * dy + (size[1] - 1) * 0.5L), 0.001);
                }
            }
        }
    }
}

TEST(StraighteningV1, IndependentCatmullRomReferenceAndSignedHeadroom)
{
    // Independent scalar Hermite construction with derivatives derived from
    // the central finite differences. The renderer uses distance weights.
    const auto cubic
        = [](long double a, long double b, long double c, long double d, long double t) {
              const auto m0 = (c - a) / 2, m1 = (d - b) / 2;
              const auto t2 = t * t, t3 = t2 * t;
              return (2 * t3 - 3 * t2 + 1) * b + (t3 - 2 * t2 + t) * m0 + (-2 * t3 + 3 * t2) * c
                  + (t3 - t2) * m1;
          };
    const auto signal = [](int x, int y) {
        return LinearRgb { (x - 4) * 0.13f + (y % 3) * 0.21f, (x + y) % 2 ? -0.6f : 1.8f,
            (x - y) * 0.19f };
    };
    for (int j = 0; j < 31; ++j) {
        for (int i = 0; i < 37; ++i) {
            const auto x = 4 + i / 37.0, y = 7 + j / 31.0;
            const auto result = sampleStraightened(x, y, signal);
            for (const auto channel : { &LinearRgb::red, &LinearRgb::green, &LinearRgb::blue }) {
                std::array<long double, 4> rows {};
                for (int k = 0; k < 4; ++k)
                    rows[k] = cubic(signal(3, 6 + k).*channel, signal(4, 6 + k).*channel,
                        signal(5, 6 + k).*channel, signal(6, 6 + k).*channel, x - 4);
                EXPECT_NEAR(result.*channel,
                    static_cast<double>(cubic(rows[0], rows[1], rows[2], rows[3], y - 7)), 2e-6);
            }
            for (const auto kernel : { StraighteningKernel::CatmullRom,
                     StraighteningKernel::Bilinear, StraighteningKernel::MitchellNetravali }) {
                const auto constant = sampleStraightened(
                    x, y,
                    [](int, int) {
                        return LinearRgb { -0.125f, 1.75f, 0.4f };
                    },
                    kernel);
                EXPECT_NEAR(constant.red, -0.125f, 1e-7);
                EXPECT_NEAR(constant.green, 1.75f, 1e-7);
                EXPECT_NEAR(constant.blue, 0.4f, 1e-7);
            }
        }
    }
    const auto step = [](int x, int) {
        const auto v = x < 0 ? 0.0f : 1.0f;
        return LinearRgb { v, v, v };
    };
    EXPECT_GT(sampleStraightened(0.33, 0.25, step).red, 1.0f);
    EXPECT_LT(sampleStraightened(-1.33, 0.25, step).red, 0.0f);
}
