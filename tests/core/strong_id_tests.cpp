#include <gtest/gtest.h>

#include "core/strong_id.hpp"

using namespace afterimage;

TEST(StrongIdTests, GeneratedIdsAreUnique)
{
    const PhotoId first = PhotoId::generate();
    const PhotoId second = PhotoId::generate();

    EXPECT_NE(first, second);
}

TEST(StrongIdTests, GeneratedIdCanRoundTripThroughString)
{
    const PhotoId original = PhotoId::generate();

    const auto parsed = PhotoId::parse(original.toString());

    ASSERT_TRUE(parsed.has_value());
    EXPECT_EQ(original, *parsed);
}

TEST(StrongIdTests, InvalidUuidStringFailsToParse)
{
    const auto parsed = PhotoId::parse("this-is-not-a-uuid");

    EXPECT_FALSE(parsed.has_value());
}

TEST(StrongIdTests, DifferentIdTypesAreIndependentlyGenerated)
{
    const PhotoId photo = PhotoId::generate();
    const AssetId asset = AssetId::generate();

    EXPECT_FALSE(photo.toString().empty());
    EXPECT_FALSE(asset.toString().empty());
}

TEST(StrongIdTests, KnownUuidParsesCorrectly)
{
    const std::string value = "550e8400-e29b-41d4-a716-446655440000";

    const auto parsed = PhotoId::parse(value);

    ASSERT_TRUE(parsed.has_value());
    EXPECT_EQ(parsed->toString(), value);
}

TEST(StrongIdTests, UppercaseUuidNormalizesToLowercase)
{
    const auto parsed = PhotoId::parse("550E8400-E29B-41D4-A716-446655440000");

    ASSERT_TRUE(parsed.has_value());

    EXPECT_EQ(parsed->toString(), "550e8400-e29b-41d4-a716-446655440000");
}