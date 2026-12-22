#include <gtest/gtest.h>

#include "core/file_fingerprint.hpp"
#include "core/file_hash.hpp"

using namespace afterimage;

TEST(FileHashTests, ValidSha256CanBeParsed)
{
    const std::string hex = "e3b0c44298fc1c149afbf4c8996fb924"
                            "27ae41e4649b934ca495991b7852b855";

    const auto hash = FileHash::fromHex(HashAlgorithm::Sha256, hex);

    ASSERT_TRUE(hash.has_value());

    EXPECT_EQ(hash->algorithm(), HashAlgorithm::Sha256);

    EXPECT_EQ(hash->toHex(), hex);
}

TEST(FileHashTests, UppercaseHexNormalizesToLowercase)
{
    const auto hash = FileHash::fromHex(HashAlgorithm::Sha256,
        "E3B0C44298FC1C149AFBF4C8996FB924"
        "27AE41E4649B934CA495991B7852B855");

    ASSERT_TRUE(hash.has_value());

    EXPECT_EQ(hash->toHex(),
        "e3b0c44298fc1c149afbf4c8996fb924"
        "27ae41e4649b934ca495991b7852b855");
}

TEST(FileHashTests, IncorrectLengthFailsToParse)
{
    const auto hash = FileHash::fromHex(HashAlgorithm::Sha256, "1234");

    EXPECT_FALSE(hash.has_value());
}

TEST(FileHashTests, InvalidHexCharactersFailToParse)
{
    const auto hash = FileHash::fromHex(HashAlgorithm::Sha256,
        "g3b0c44298fc1c149afbf4c8996fb924"
        "27ae41e4649b934ca495991b7852b855");

    EXPECT_FALSE(hash.has_value());
}

TEST(FileHashTests, IdenticalHashesCompareEqual)
{
    const std::string hex = "e3b0c44298fc1c149afbf4c8996fb924"
                            "27ae41e4649b934ca495991b7852b855";

    const auto first = FileHash::fromHex(HashAlgorithm::Sha256, hex);

    const auto second = FileHash::fromHex(HashAlgorithm::Sha256, hex);

    ASSERT_TRUE(first.has_value());
    ASSERT_TRUE(second.has_value());

    EXPECT_EQ(*first, *second);
}

TEST(FileHashTests, DifferentHashesCompareUnequal)
{
    FileHash::Digest firstDigest { };
    FileHash::Digest secondDigest { };

    secondDigest[0] = 1;

    const FileHash first { HashAlgorithm::Sha256, firstDigest };

    const FileHash second { HashAlgorithm::Sha256, secondDigest };

    EXPECT_NE(first, second);
}

TEST(FileFingerprintTests, StoresFileState)
{
    FileHash::Digest digest { };

    digest[0] = 0x12;
    digest[1] = 0x34;

    const FileHash hash { HashAlgorithm::Sha256, digest };

    const FileFingerprint fingerprint { 52'428'800, 1'797'000'000'000'000'000LL, hash };

    EXPECT_EQ(fingerprint.sizeBytes, 52'428'800u);

    EXPECT_EQ(fingerprint.modifiedTimeUtcNs, 1'797'000'000'000'000'000LL);

    EXPECT_EQ(fingerprint.contentHash, hash);
}

TEST(FileFingerprintTests, IdenticalFingerprintsCompareEqual)
{
    FileHash::Digest digest { };

    const FileHash hash { HashAlgorithm::Sha256, digest };

    const FileFingerprint first { 100, 500, hash };

    const FileFingerprint second { 100, 500, hash };

    EXPECT_EQ(first, second);
}

TEST(FileFingerprintTests, ChangedMetadataChangesFingerprint)
{
    FileHash::Digest digest { };

    const FileHash hash { HashAlgorithm::Sha256, digest };

    const FileFingerprint first { 100, 500, hash };

    const FileFingerprint second { 101, 500, hash };

    EXPECT_NE(first, second);
}