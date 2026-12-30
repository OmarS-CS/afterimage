#include <gtest/gtest.h>
#include "noise_reference.hpp"
#include "imaging/noise_reduction.hpp"
#include "imaging/sharpening.hpp"
#include <cstring>
#include <iostream>
#include <random>

using namespace afterimage::qualification;
namespace {
    std::vector<LinearRgb> guided(const std::vector<LinearRgb>& input, int w, int h,
        NoiseSettings s, bool runningVertical = true)
    {
        std::vector<LinearRgb> out(input.size());
        int next = 0;
        auto reader = [&](int y, LinearRgb* row, std::size_t n) {
            EXPECT_EQ(y, next++);
            std::copy_n(input.data() + std::size_t(y) * w, n, row);
            return true;
        };
        auto cancel = []() { return false; };
        GuidedNoiseRows<decltype(reader), decltype(cancel)> stream(
            w, h, s, reader, cancel, runningVertical);
        for (int y = 0; y < h; ++y)
            EXPECT_TRUE(stream.read(y, out.data() + std::size_t(y) * w, w));
        EXPECT_EQ(next, h);
        return out;
    }
    double difference(const std::vector<LinearRgb>& a, const std::vector<LinearRgb>& b)
    {
        double max = 0;
        for (std::size_t i = 0; i < a.size(); ++i)
            for (const auto& p : { std::pair<float, float> { a[i].red, b[i].red },
                     { a[i].green, b[i].green }, { a[i].blue, b[i].blue } }) {
                const double d = std::abs(double(p.first) - p.second);
                max = std::max(max, d);
                EXPECT_LE(d, 3e-6 * std::max(1.0, std::abs(double(p.second))));
            }
        return max;
    }
    LinearRgb pixel(double y, double u = 0, double v = 0)
    {
        return { float(y + u), float(y - (noiseRed * u + noiseBlue * v) / noiseGreen),
            float(y + v) };
    }
    struct Error {
        double luma = 0, chroma = 0;
    };
    Error error(const std::vector<LinearRgb>& actual, const std::vector<LinearRgb>& clean, int w,
        int left, int right, int top, int bottom)
    {
        Error e;
        int n = 0;
        for (int y = top; y < bottom; ++y)
            for (int x = left; x < right; ++x) {
                const auto a = noiseDecompose(actual[y * w + x]),
                           b = noiseDecompose(clean[y * w + x]);
                e.luma += (a.y - b.y) * (a.y - b.y);
                e.chroma += noiseChromaSquared(a.u - b.u, a.v - b.v) / 3;
                ++n;
            }
        return { std::sqrt(e.luma / n), std::sqrt(e.chroma / n) };
    }
    std::vector<LinearRgb> cropped(
        const std::vector<LinearRgb>& pixels, int width, int left, int top, int w, int h)
    {
        std::vector<LinearRgb> result(std::size_t(w) * h);
        for (int y = 0; y < h; ++y)
            std::copy_n(pixels.data() + std::size_t(top + y) * width + left, w,
                result.data() + std::size_t(y) * w);
        return result;
    }
    std::vector<LinearRgb> combinedNoise(const std::vector<LinearRgb>& source, int width,
        int height, NoiseSettings settings, afterimage::Sharpening sharp)
    {
        std::vector<LinearRgb> result(source.size());
        auto reader = [&](int y, LinearRgb* dst, std::size_t n) {
            std::copy_n(source.data() + std::size_t(y) * width, n, dst);
            return true;
        };
        auto cancel = []() { return false; };
        GuidedNoiseRows<decltype(reader), decltype(cancel)> rows(
            width, height, settings, reader, cancel);
        auto next = [&](int y, LinearRgb* dst, std::size_t n) {
            const bool ready = rows.read(y, dst, n);
            EXPECT_TRUE(ready);
        };
        auto sink = [&](int y, const LinearRgb*, const LinearRgb* p, std::size_t n) {
            std::copy_n(p, n, result.data() + std::size_t(y) * width);
        };
        const bool complete
            = afterimage::imaging::sharpenCompositionRows(width, height, sharp, next, sink, cancel);
        EXPECT_TRUE(complete);
        return result;
    }

    using afterimage::NoiseReduction;
    using afterimage::Sharpening;
    using afterimage::imaging::spatialCompositionRows;
    using afterimage::imaging::SpatialPlan;
    using afterimage::imaging::spatialPlan;
    using afterimage::imaging::spatialScratchBytes;

    std::vector<LinearRgb> productionNoise(const std::vector<LinearRgb>& input,
        const SpatialPlan& plan, NoiseReduction noise, Sharpening sharp)
    {
        const auto source = plan.upstream;
        const auto region = plan.output;
        std::vector<LinearRgb> output(std::size_t(region.width) * region.height);
        int reads = 0, writes = 0;
        const bool complete = spatialCompositionRows(plan, noise, sharp,
            [&](int y, LinearRgb* row, std::size_t count) {
                EXPECT_EQ(y, reads++);
                EXPECT_EQ(count, std::size_t(source.width));
                const auto first = std::size_t(source.y + y) * plan.width + source.x;
                std::copy_n(input.data() + first, count, row);
            },
            [&](int y, const LinearRgb*, const LinearRgb* row, std::size_t count) {
                EXPECT_EQ(y, writes++);
                EXPECT_EQ(count, std::size_t(region.width));
                std::copy_n(row, count, output.data() + std::size_t(y) * region.width);
            },
            [] { return false; });
        EXPECT_TRUE(complete);
        EXPECT_EQ(reads, source.height);
        EXPECT_EQ(writes, region.height);
        return output;
    }

    std::vector<LinearRgb> productionNoise(const std::vector<LinearRgb>& input,
        int w, int h, NoiseReduction noise, Sharpening sharp = Sharpening {})
    {
        return productionNoise(input, spatialPlan(w, h, 0, 0, w, h, noise, sharp), noise, sharp);
    }
}

TEST(NoiseQualification, GuidedIndependentReferenceAndSignedBoundaries)
{
    double max = 0;
    for (const auto& size : { std::pair<int, int> { 1, 1 }, { 1, 11 }, { 13, 1 }, { 2, 3 },
             { 7, 5 }, { 33, 21 }, { 11, 137 } }) {
        const int w = size.first, h = size.second;
        std::vector<LinearRgb> input(std::size_t(w) * h);
        for (std::size_t i = 0; i < input.size(); ++i)
            input[i] = pixel(
                double(i % 17) * .23 - .7, double(i % 5) * .21 - .4, double(i % 11) * .12 - .5);
        for (int r : { 1, 2, 4 })
            for (auto settings : { NoiseSettings { 100, 100, r, .02, .03 },
                     NoiseSettings { 50, 0, r, .04, .06 }, NoiseSettings { 0, 75, r, .02, .03 } }) {
                auto actual = guided(input, w, h, settings);
                auto ref = noiseReference(input, w, h, settings, NoiseMethod::Guided);
                max = std::max(max, difference(actual, ref));
                difference(actual, guided(input, w, h, settings, false));
                const auto repeat = guided(input, w, h, settings);
                EXPECT_EQ(
                    std::memcmp(actual.data(), repeat.data(), actual.size() * sizeof(LinearRgb)),
                    0);
            }
    }
    std::cout << "Guided maximum reference difference=" << max << '\n';
}

TEST(NoiseQualification, IdentityIndependentControlsAndNeutrality)
{
    std::vector<LinearRgb> input(81);
    for (int i = 0; i < 81; ++i)
        input[i] = pixel(.3 + (i % 3) * .006, (i % 5) * .005, (i % 7) * .003);
    const auto zero = guided(input, 9, 9, { 0, 0, 4, .04, .06 });
    EXPECT_EQ(std::memcmp(zero.data(), input.data(), input.size() * sizeof(LinearRgb)), 0);
    auto onlyY = guided(input, 9, 9, { 100, 0, 3, .02, .03 }),
         onlyC = guided(input, 9, 9, { 0, 100, 3, .02, .03 });
    for (std::size_t i = 0; i < input.size(); ++i) {
        const auto a = noiseDecompose(input[i]), b = noiseDecompose(onlyY[i]),
                   c = noiseDecompose(onlyC[i]);
        EXPECT_NEAR(a.u, b.u, 1e-7);
        EXPECT_NEAR(a.v, b.v, 1e-7);
        EXPECT_NEAR(a.y, c.y, 1e-7);
    }
    for (int i = 0; i < 81; ++i)
        input[i] = pixel(double(i % 11) * .3 - .6);
    const auto neutral = guided(input, 9, 9, { 100, 100, 4, .02, .03 });
    for (const auto p : neutral) {
        EXPECT_EQ(p.red, p.green);
        EXPECT_EQ(p.red, p.blue);
    }
    input.assign(81, { 2.f, -.7f, .8f });
    const auto flat = guided(input, 9, 9, { 100, 100, 4, .02, .03 });
    difference(flat, input);
    input[0].red = std::numeric_limits<float>::quiet_NaN();
    EXPECT_THROW(guided(input, 9, 9, {}), std::runtime_error);
    const auto bypass = guided(input, 9, 9, { 0, 0, 2, .02, .03 });
    EXPECT_EQ(std::memcmp(bypass.data(), input.data(), input.size() * sizeof(LinearRgb)), 0);
    EXPECT_THROW(guided(input, 9, 9, { 101, 0, 2, .02, .03 }), std::invalid_argument);
}

TEST(NoiseQualification, CleanSignalNoiseEdgesAndTexture)
{
    constexpr int w = 100, h = 64;
    std::vector<LinearRgb> clean(w * h), noisy(w * h);
    std::mt19937 gen(42);
    auto noise = [&]() { return (double(gen() % 20001) / 10000. - 1.); };
    // Four horizontal target bands: uniform, luminance step, isoluminant
    // chromatic step, fine periodic detail. Deterministic independent noise.
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            double l = .3, u = .02, v = -.01;
            if (y >= 16 && y < 32)
                l = x < 50 ? .15 : .7;
            if (y >= 32 && y < 48) {
                u = x < 50 ? -.12 : .12;
                v = -u;
            }
            if (y >= 48)
                l = .3 + .025 * std::sin(x * 1.57);
            clean[y * w + x] = pixel(l, u, v);
            noisy[y * w + x] = pixel(l + .025 * noise(), u + .018 * noise(), v + .018 * noise());
        }
    const auto baseline = error(noisy, clean, w, 8, 92, 4, 12);
    const auto textureAmplitude = [&](const std::vector<LinearRgb>& raster) {
        double sum = 0, denominator = 0;
        for (int y = 54; y < 60; ++y)
            for (int x = 8; x < 92; ++x) {
                const double wave = std::sin(x * 1.57);
                sum += (noiseDecompose(raster[y * w + x]).y - .3) * wave;
                denominator += wave * wave;
            }
        return sum / denominator;
    };
    std::cout << "Original stepY=" << error(noisy, clean, w, 47, 53, 20, 28).luma
              << " colorC=" << error(noisy, clean, w, 47, 53, 36, 44).chroma
              << " textureY=" << error(noisy, clean, w, 8, 92, 54, 60).luma
              << " textureAmplitude clean/noisy=" << textureAmplitude(clean) << '/'
              << textureAmplitude(noisy) << '\n';
    std::cout << "Original flat RMS Y=" << baseline.luma << " C=" << baseline.chroma << '\n';
    for (auto settings : { NoiseSettings { 50, 75, 2, .02, .03 },
             NoiseSettings { 100, 100, 4, .04, .06 }, NoiseSettings { 100, 100, 4, .02, .03 } }) {
        for (auto method :
            { NoiseMethod::Gaussian, NoiseMethod::JointBilateral, NoiseMethod::Guided }) {
            auto result = method == NoiseMethod::Guided
                ? guided(noisy, w, h, settings)
                : noiseReference(noisy, w, h, settings, method);
            if (method == NoiseMethod::Guided && settings.sigmaY == .02) {
                const auto actual = productionNoise(noisy, w, h,
                    NoiseReduction(settings.luminance, settings.chrominance, settings.radius));
                difference(actual, result);
                difference(actual, noiseReference(noisy, w, h, settings, method));
                result = actual;
                std::cout << "Production guided ";
            }
            const auto flat = error(result, clean, w, 8, 92, 4, 12),
                       step = error(result, clean, w, 47, 53, 20, 28),
                       color = error(result, clean, w, 47, 53, 36, 44),
                       texture = error(result, clean, w, 8, 92, 54, 60);
            const auto cleanStep
                = noiseDecompose(result[24 * w + 50]).y - noiseDecompose(result[24 * w + 49]).y;
            const auto colorStep
                = noiseDecompose(result[40 * w + 50]).u - noiseDecompose(result[40 * w + 49]).u;
            std::cout << "Method=" << int(method) << " strength=" << settings.luminance
                      << " sigmaY=" << settings.sigmaY << " sigmaC=" << settings.sigmaC
                      << " flatY=" << flat.luma << " flatC=" << flat.chroma
                      << " stepY=" << step.luma << " colorC=" << color.chroma
                      << " textureY=" << texture.luma << " edgeY=" << cleanStep
                      << " textureAmplitude=" << textureAmplitude(result) << " edgeU=" << colorStep
                      << '\n';
            EXPECT_LT(flat.luma, baseline.luma);
            EXPECT_LT(flat.chroma, baseline.chroma);
            if (method == NoiseMethod::Guided) {
                EXPECT_GT(cleanStep, .48);
                EXPECT_GT(colorStep, .19);
            }
        }
    }
}

TEST(NoiseQualification, CombinedHaloRegionAndCancellation)
{
    constexpr int w = 81, h = 67;
    std::vector<LinearRgb> input(w * h);
    for (std::size_t i = 0; i < input.size(); ++i)
        input[i] = pixel(
            .3 + double(i % 27) * .013, double(i % 17) * .03 - .2, double(i % 8) * .04 - .2);
    const NoiseSettings settings { 100, 100, 4, .04, .06 };
    const afterimage::Sharpening sharp(150, 20, 3);
    const auto full = combinedNoise(input, w, h, settings, sharp);
    const int halo = 2 * settings.radius + sharp.support();
    for (const auto p : { std::pair<int, int> { 0, 0 }, { 26, 23 }, { w - 6, h - 7 } }) {
        const int x = p.first, y = p.second, rw = 6, rh = 7;
        const int left = std::max(0, x - halo), top = std::max(0, y - halo),
                  right = std::min(w, x + rw + halo), bottom = std::min(h, y + rh + halo);
        const auto sub = combinedNoise(cropped(input, w, left, top, right - left, bottom - top),
            right - left, bottom - top, settings, sharp);
        difference(
            cropped(full, w, x, y, rw, rh), cropped(sub, right - left, x - left, y - top, rw, rh));
    }
    int calls = 0;
    auto reader = [&](int y, LinearRgb* row, std::size_t n) {
        ++calls;
        std::copy_n(input.data() + std::size_t(y) * w, n, row);
        return true;
    };
    auto cancel = [&]() { return calls >= 6; };
    GuidedNoiseRows<decltype(reader), decltype(cancel)> stream(w, h, settings, reader, cancel);
    std::vector<LinearRgb> row(w);
    EXPECT_FALSE(stream.read(0, row.data(), w));
    EXPECT_EQ(calls, 6);
}

TEST(NoiseProduction, OracleIdentityIsolationAndSignedValues)
{
    double oracleError = 0, candidateError = 0;
    for (const auto& size : { std::pair<int, int> { 1, 1 }, { 1, 137 }, { 135, 1 },
             { 2, 3 }, { 5, 9 }, { 139, 133 } }) {
        const int w = size.first, h = size.second;
        std::vector<LinearRgb> input(std::size_t(w) * h);
        for (std::size_t i = 0; i < input.size(); ++i) {
            const double ramp = double(i % w) / w;
            input[i] = pixel(-.3 + 1.8 * ramp, double(i % 3) * .012, -.02 * double(i % 5));
            if (i % 59 == 0)
                input[i] = { 4.2f, -.6f, 2.7f };
        }
        for (int r : { 1, 2, 3, 4 }) {
            const auto zero = productionNoise(input, w, h, NoiseReduction(0, 0, r));
            EXPECT_EQ(std::memcmp(zero.data(), input.data(), input.size() * sizeof(LinearRgb)), 0);
            for (const auto noise : { NoiseReduction(100, 0, r), NoiseReduction(0, 100, r),
                     NoiseReduction(50, 75, r), NoiseReduction(100, 100, r) }) {
                const NoiseSettings settings { noise.luminance(), noise.chrominance(), r };
                const auto actual = productionNoise(input, w, h, noise);
                const auto ref = noiseReference(input, w, h, settings, NoiseMethod::Guided);
                oracleError = std::max(oracleError, difference(actual, ref));
                candidateError = std::max(candidateError, difference(actual, guided(input, w, h, settings)));
                for (std::size_t i = 0; i < input.size(); ++i) {
                    const auto a = noiseDecompose(input[i]), b = noiseDecompose(actual[i]);
                    if (!noise.luminance())
                        ASSERT_NEAR(a.y, b.y, 3e-7);
                    if (!noise.chrominance()) {
                        ASSERT_NEAR(a.u, b.u, 5e-7);
                        ASSERT_NEAR(a.v, b.v, 5e-7);
                    }
                }
            }
        }
        for (std::size_t i = 0; i < input.size(); ++i)
            input[i] = pixel(.63 * (i % 7) - 1.);
        for (const auto p : productionNoise(input, w, h, NoiseReduction(100, 100, 4))) {
            EXPECT_EQ(p.red, p.green);
            EXPECT_EQ(p.red, p.blue);
        }
    }
    std::cout << "Production guided maximum oracle error=" << oracleError
              << " prior running-sum maximum difference=" << candidateError << '\n';
}

TEST(NoiseProduction, RegionAndFullCompositionAgreeBitForBit)
{
    constexpr int w = 493, h = 436;
    std::vector<LinearRgb> input(w * h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            // Low-contrast edges around the sharpening threshold, signed ramps
            // and saturated transitions across both kinds of sum anchors.
            const double detail = ((x + y) & 1) ? .003000001 : -.002999999;
            input[y * w + x] = pixel(-.05 + .001 * y + detail, (x % 7) * .003,
                x % 64 == 0 ? 1.2 : -.03);
        }
    std::size_t regions = 0;
    for (const auto sharp : { Sharpening {}, Sharpening(100, 17, 3), Sharpening(200, 30, 0) })
        for (const auto noise : { NoiseReduction(0, 0, 4), NoiseReduction(50, 75, 2),
                 NoiseReduction(100, 0, 1), NoiseReduction(0, 75, 3), NoiseReduction(100, 100, 4) }) {
            const auto full = productionNoise(input, w, h, noise, sharp);
            if (noise.neutral()) {
                const auto legacy = combinedNoise(input, w, h, { 0, 0, 4 }, sharp);
                ASSERT_EQ(std::memcmp(full.data(), legacy.data(), full.size() * sizeof(LinearRgb)), 0);
            }
            for (const auto box : { afterimage::imaging::SpatialRect { 0, 0, 17, 17 },
                     { 1, 64, 71, 4 }, { 63, 127, 3, 19 }, { 129, 192, 67, 57 },
                     { 200, 200, 256, 192 }, { 256, 192, 237, 192 }, { 491, 434, 2, 2 },
                     { 288, 399, 1, 37 }, { 436, 127, 57, 1 } }) {
                const auto plan = spatialPlan(w, h, box.x, box.y, box.width, box.height, noise, sharp);
                const auto region = productionNoise(input, plan, noise, sharp);
                const auto expected = cropped(full, w, box.x, box.y, box.width, box.height);
                ASSERT_EQ(std::memcmp(expected.data(), region.data(), region.size() * sizeof(LinearRgb)), 0)
                    << "at " << box.x << "," << box.y << " r=" << noise.radius()
                    << " sharpening=" << sharp.amount();
                ++regions;
            }
        }
    std::cout << "Production spatial exact working region checks=" << regions << '\n';
}

TEST(NoiseProduction, SupportScratchCancellationAndInvalidInputs)
{
    const NoiseReduction noise(100, 100, 4);
    const Sharpening sharp(200, 30, 0);
    const auto plan = spatialPlan(1024, 1024, 200, 200, 256, 192, noise, sharp);
    EXPECT_EQ(afterimage::imaging::spatialSupport(noise, sharp), 17);
    EXPECT_EQ(plan.denoised.width, 274);
    EXPECT_EQ(plan.denoised.height, 210);
    EXPECT_EQ(plan.upstream.width, 413);
    EXPECT_EQ(plan.upstream.height, 349);
    const auto scratch = spatialScratchBytes(plan, noise, sharp);
    EXPECT_LT(scratch, 1024u * 1024);
    const auto canonical = spatialScratchBytes(16384, 2500, noise, sharp);
    EXPECT_EQ(canonical, spatialScratchBytes(16384, 96, noise, sharp));
    EXPECT_LT(canonical, 38u * 1024 * 1024);
    std::cout << "Max native guided+sharp filter allowance=" << scratch
              << " 16384-wide allowance=" << canonical << '\n';
    EXPECT_THROW(spatialPlan(3, 3, 1, 1, std::numeric_limits<int>::max(), 2, noise, sharp),
        std::invalid_argument);
    EXPECT_THROW(spatialScratchBytes(16384, 16384, noise, sharp), std::invalid_argument);
    EXPECT_THROW(spatialScratchBytes(plan, NoiseReduction(50, 75, 1), sharp), std::invalid_argument);

    std::vector<LinearRgb> invalid(1, { -0.f, 1.f, std::numeric_limits<float>::quiet_NaN() });
    EXPECT_THROW(productionNoise(invalid, 1, 1, noise), std::runtime_error);
    const auto bypass = productionNoise(invalid, 1, 1, NoiseReduction {});
    EXPECT_EQ(std::memcmp(bypass.data(), invalid.data(), sizeof(LinearRgb)), 0);

    int reads = 0, writes = 0;
    const bool done = spatialCompositionRows(plan, noise, sharp,
        [&](int, LinearRgb* p, std::size_t n) {
            ++reads;
            std::fill_n(p, n, LinearRgb {});
        },
        [&](int, const LinearRgb*, const LinearRgb*, std::size_t) { ++writes; },
        [&] { return reads >= 6; });
    EXPECT_FALSE(done);
    EXPECT_EQ(reads, 6);
    EXPECT_EQ(writes, 0);
}
