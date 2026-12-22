#include <gtest/gtest.h>

#include "core/asset.hpp"

using namespace afterimage;

namespace {

    FileFingerprint makeFingerprint()
    {
        FileHash::Digest digest { };
        digest[0] = 0xAB;

        return FileFingerprint { 1024, 123456789, FileHash { HashAlgorithm::Sha256, digest } };
    }

} // namespace

TEST(AssetTests, StoresIdentityAndPhotoRelationship)
{
    const AssetId assetId = AssetId::generate();
    const PhotoId photoId = PhotoId::generate();

    const Asset asset { assetId, photoId, "photo.raw", AssetRole::Primary, makeFingerprint() };

    EXPECT_EQ(asset.id(), assetId);
    EXPECT_EQ(asset.photoId(), photoId);
}

TEST(AssetTests, StartsAvailable)
{
    const Asset asset { AssetId::generate(), PhotoId::generate(), "photo.raw", AssetRole::Primary,
        makeFingerprint() };

    EXPECT_EQ(asset.availability(), AssetAvailability::Available);
}

TEST(AssetTests, ChangingPathPreservesIdentity)
{
    const AssetId assetId = AssetId::generate();
    const PhotoId photoId = PhotoId::generate();

    Asset asset { assetId, photoId, "old/photo.raw", AssetRole::Primary, makeFingerprint() };

    asset.setPath("new/location/photo.raw");

    EXPECT_EQ(asset.id(), assetId);
    EXPECT_EQ(asset.photoId(), photoId);

    EXPECT_EQ(asset.path(), std::filesystem::path { "new/location/photo.raw" });
}

TEST(AssetTests, AvailabilityCanChange)
{
    Asset asset { AssetId::generate(), PhotoId::generate(), "photo.raw", AssetRole::Primary,
        makeFingerprint() };

    asset.setAvailability(AssetAvailability::Missing);

    EXPECT_EQ(asset.availability(), AssetAvailability::Missing);
}

TEST(AssetTests, FingerprintCanBeUpdated)
{
    Asset asset { AssetId::generate(), PhotoId::generate(), "photo.raw", AssetRole::Primary,
        makeFingerprint() };

    FileHash::Digest digest { };
    digest[0] = 0xCD;

    const FileFingerprint newFingerprint { 2048, 987654321,
        FileHash { HashAlgorithm::Sha256, digest } };

    asset.setFingerprint(newFingerprint);

    EXPECT_EQ(asset.fingerprint(), newFingerprint);
}