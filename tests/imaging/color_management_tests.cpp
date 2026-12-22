#include "imaging/color_management.hpp"
#include "imaging/jpeg_icc.hpp"
#include "imaging/romm_rgb.hpp"

#include <gtest/gtest.h>
#include <lcms2.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

using namespace afterimage::imaging;

namespace {
    IccBytes copyProfile(cmsHPROFILE profile)
    {
        EXPECT_NE(profile, nullptr);
        if (!profile)
            return { };
        cmsUInt32Number size = 0;
        EXPECT_TRUE(cmsSaveProfileToMem(profile, nullptr, &size));
        IccBytes bytes(size);
        EXPECT_TRUE(cmsSaveProfileToMem(profile, bytes.data(), &size));
        cmsCloseProfile(profile);
        return bytes;
    }

    IccBytes fixtureRgb(const cmsCIExyYTRIPLE& primaries, double gamma)
    {
        const cmsCIExyY d65 { .3127, .3290, 1 };
        auto* curve = cmsBuildGamma(nullptr, gamma);
        cmsToneCurve* curves[] { curve, curve, curve };
        auto* profile = cmsCreateRGBProfile(&d65, &primaries, curves);
        cmsFreeToneCurve(curve);
        return copyProfile(profile);
    }

    void expectRgb(LinearRgb actual, LinearRgb expected, double tolerance)
    {
        EXPECT_NEAR(actual.red, expected.red, tolerance);
        EXPECT_NEAR(actual.green, expected.green, tolerance);
        EXPECT_NEAR(actual.blue, expected.blue, tolerance);
    }
}

TEST(ColorManagement, SelectsEmbeddedV2AndV4OrRecordsTheExactSrgbFallback)
{
    EXPECT_EQ(workingRommFingerprint().toHex(),
        "37fba35552308548e9c9d99bbe7f1bd9e643802fb02a0e13a052a0336b687256");
    EXPECT_EQ(canonicalSrgbFingerprint().toHex(),
        "384b832de3412066743b52a75ee906b6fb9fb8d9e09e936fc2c43223815c6e0a");
    auto v2 = sourceColorConversion({ true, canonicalSrgbProfile() });
    EXPECT_EQ(v2.identity.status, InputProfileStatus::EmbeddedProfile);
    EXPECT_EQ(v2.identity.fingerprint, canonicalSrgbFingerprint());
    EXPECT_EQ(canonicalSrgbProfile().at(8), 2);
    auto v4 = sourceColorConversion({ true, workingRommProfile() });
    EXPECT_EQ(workingRommProfile().at(8), 4);
    EXPECT_EQ(v4.identity.status, InputProfileStatus::EmbeddedProfile);
    EXPECT_EQ(v4.identity.fingerprint, workingRommFingerprint());
    EXPECT_EQ(sourceColorConversion({ }).identity.status, InputProfileStatus::AssumedSRGB);
    auto truncated = canonicalSrgbProfile();
    truncated.pop_back();
    const cmsCIExyY d50 { .3457, .3585, 1 };
    auto* grayCurve = cmsBuildGamma(nullptr, 2.2);
    auto gray = copyProfile(cmsCreateGrayProfile(&d50, grayCurve));
    cmsFreeToneCurve(grayCurve);
    for (const auto* invalid : { &truncated, &gray }) {
        const auto rejected = sourceColorConversion({ true, *invalid });
        EXPECT_EQ(rejected.identity.status, InputProfileStatus::InvalidProfileFallbackSRGB);
        EXPECT_EQ(rejected.identity.fingerprint, canonicalSrgbFingerprint());
    }
    EXPECT_EQ(sourceColorConversion({ true, { 1, 2, 3 } }).identity.status,
        InputProfileStatus::InvalidProfileFallbackSRGB);
    EXPECT_EQ(sourceColorConversion({ true, IccBytes(maxIccBytes + 1) }).identity.status,
        InputProfileStatus::InvalidProfileFallbackSRGB);
}

TEST(ColorManagement, JpegProfileReassemblesChunksAndDistinguishesBrokenDeclarations)
{
    IccBytes jpeg { 0xff, 0xd8 };
    const auto add = [&](unsigned sequence, unsigned count, std::uint8_t value) {
        const std::uint8_t marker[] { 0xff, 0xe2, 0, 17, 'I', 'C', 'C', '_', 'P', 'R', 'O', 'F',
            'I', 'L', 'E', 0, static_cast<std::uint8_t>(sequence), static_cast<std::uint8_t>(count),
            value };
        jpeg.insert(jpeg.end(), std::begin(marker), std::end(marker));
    };
    EXPECT_FALSE(jpegIccProfile(jpeg.data(), jpeg.size()).present);
    add(2, 2, 12);
    EXPECT_TRUE(jpegIccProfile(jpeg.data(), jpeg.size()).present);
    EXPECT_TRUE(jpegIccProfile(jpeg.data(), jpeg.size()).bytes.empty());
    add(1, 2, 20);
    const auto profile = inspectJpegColor(jpeg.data(), jpeg.size());
    EXPECT_EQ(profile.profile.bytes, (IccBytes { 20, 12 }));
    EXPECT_EQ(profile.iccSegments.size(), 2);
    add(2, 2, 33);
    EXPECT_TRUE(jpegIccProfile(jpeg.data(), jpeg.size()).present);
    EXPECT_TRUE(jpegIccProfile(jpeg.data(), jpeg.size()).bytes.empty());
}

TEST(ColorManagement, ConvertsKnownSrgbAndWideGamutPatchesToLinearRomm)
{
    const std::array<LinearRgb, 8> encoded { LinearRgb { 0, 0, 0 }, { .012f, .012f, .012f },
        { .5f, .5f, .5f }, { .99f, .99f, .99f }, { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 },
        { .76f, .1f, .49f } };
    auto converted = encoded;
    auto srgb = sourceColorConversion({ });
    ASSERT_TRUE(srgb.transform.apply(converted.data(), converted.size()));
    for (std::size_t i = 0; i < converted.size(); ++i) {
        const auto p = encoded[i];
        expectRgb(converted[i],
            linearSrgbToRomm({ decodeSrgb(p.red), decodeSrgb(p.green), decodeSrgb(p.blue) }),
            0.00040);
    }

    const cmsCIExyYTRIPLE p3 { { .68, .32, 1 }, { .265, .69, 1 }, { .15, .06, 1 } };
    const cmsCIExyYTRIPLE adobe { { .64, .33, 1 }, { .21, .71, 1 }, { .15, .06, 1 } };
    auto wideP3 = sourceColorConversion({ true, fixtureRgb(p3, 1) });
    auto wideAdobe = sourceColorConversion({ true, fixtureRgb(adobe, 563.0 / 256.0) });
    EXPECT_EQ(wideP3.identity.status, InputProfileStatus::EmbeddedProfile);
    EXPECT_EQ(wideAdobe.identity.status, InputProfileStatus::EmbeddedProfile);
    LinearRgb p3Red { 1, 0, 0 };
    LinearRgb adobeGreen { 0, 1, 0 };
    ASSERT_TRUE(wideP3.transform.apply(&p3Red, 1));
    ASSERT_TRUE(wideAdobe.transform.apply(&adobeGreen, 1));
    // Independent linear primary matrices with D65-to-D50 Bradford adaptation.
    expectRgb(p3Red, { .63169f, .08320f, -.00127f }, .0010);
    expectRgb(adobeGreen, { .11328f, .83307f, .07378f }, .0010);
}

TEST(ColorManagement, PinnedDestinationMatchesIndependentBoundedSrgbReference)
{
    const auto config = jpegOutputColor(OutputTransformVersion::IccV1);
    auto transform = IccTransform::create(
        workingRommProfile(), canonicalSrgbProfile(), config.blackPointCompensation);
    ASSERT_TRUE(transform);
    const auto encode = [](float linear) {
        const auto v = std::clamp(linear, 0.0f, 1.0f);
        return v <= .0031308f ? 12.92f * v : 1.055f * std::pow(v, 1.0f / 2.4f) - .055f;
    };
    for (auto pixel : { LinearRgb { .0005f, .0005f, .0005f }, LinearRgb { .2f, .2f, .2f },
             LinearRgb { .98f, .98f, .98f }, LinearRgb { .6f, .16f, .36f },
             LinearRgb { -.1f, .21f, 1.3f } }) {
        const auto linear = linearRommToSrgb(pixel);
        ASSERT_TRUE(transform->apply(&pixel, 1));
        expectRgb(pixel, { encode(linear.red), encode(linear.green), encode(linear.blue) }, .0012);
    }
}

TEST(ColorManagement, FloatMatrixPathRetainsSignedRangeAndRejectsNonFiniteInput)
{
    auto linear = IccTransform::create(workingRommProfile(), workingRommProfile(), false);
    ASSERT_TRUE(linear);
    LinearRgb extended { -.15f, .23f, 1.65f };
    ASSERT_TRUE(linear->apply(&extended, 1));
    expectRgb(extended, { -.15f, .23f, 1.65f }, 0.00003);
    LinearRgb invalid { std::numeric_limits<float>::quiet_NaN(), 0, 0 };
    EXPECT_FALSE(linear->apply(&invalid, 1));
}

TEST(ColorManagement, MonitorSelectionChangesDestinationWithoutChangingWorkingPixels)
{
    const auto fixed = monitorColorConversion({ });
    EXPECT_EQ(fixed.status, MonitorProfileStatus::MissingFallbackSRGB);
    const auto invalid = monitorColorConversion({ true, { 0 } });
    EXPECT_EQ(invalid.status, MonitorProfileStatus::InvalidFallbackSRGB);
    EXPECT_EQ(invalid.destination, fixed.destination);
    const auto associated = monitorColorConversion({ true, workingRommProfile() });
    EXPECT_EQ(associated.status, MonitorProfileStatus::AssociatedProfile);
    EXPECT_NE(associated.destination, fixed.destination);
    const LinearRgb canonical { .17f, .2f, .23f };
    auto displayOne = canonical;
    auto displayTwo = canonical;
    ASSERT_TRUE(fixed.transform.apply(&displayOne, 1));
    ASSERT_TRUE(associated.transform.apply(&displayTwo, 1));
    expectRgb(displayTwo, canonical, .00003);
    EXPECT_GT(displayOne.green, displayTwo.green + .1f);
    auto output = jpegOutputColor(OutputTransformVersion::IccV1);
    EXPECT_EQ(output.destination, canonicalSrgbFingerprint());
    EXPECT_EQ(output.intent, RenderingIntent::MediaRelativeColorimetric);
    EXPECT_TRUE(output.blackPointCompensation);
    EXPECT_TRUE(output.embedDestination);
    EXPECT_EQ(output.engine, qualifiedCmm);
}
