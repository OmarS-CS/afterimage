#include <gtest/gtest.h>

#include "core/photo_file_type.hpp"

using namespace afterimage;

TEST(PhotoFileTypeTests, RecognizesCommonRawExtensions)
{
    EXPECT_EQ(classifyPhotoFile("photo.CR3"), PhotoFileType::Raw);

    EXPECT_EQ(classifyPhotoFile("photo.nef"), PhotoFileType::Raw);

    EXPECT_EQ(classifyPhotoFile("photo.ARW"), PhotoFileType::Raw);

    EXPECT_EQ(classifyPhotoFile("photo.dng"), PhotoFileType::Raw);

    EXPECT_EQ(classifyPhotoFile("photo.RAF"), PhotoFileType::Raw);

    EXPECT_EQ(classifyPhotoFile("photo.RW2"), PhotoFileType::Raw);
}

TEST(PhotoFileTypeTests, RecognizesLegacyAndUncommonRawExtensions)
{
    EXPECT_EQ(classifyPhotoFile("photo.MRW"), PhotoFileType::Raw);

    EXPECT_EQ(classifyPhotoFile("photo.MDC"), PhotoFileType::Raw);

    EXPECT_EQ(classifyPhotoFile("photo.KDC"), PhotoFileType::Raw);

    EXPECT_EQ(classifyPhotoFile("photo.DCR"), PhotoFileType::Raw);

    EXPECT_EQ(classifyPhotoFile("photo.MEF"), PhotoFileType::Raw);

    EXPECT_EQ(classifyPhotoFile("photo.MOS"), PhotoFileType::Raw);

    EXPECT_EQ(classifyPhotoFile("photo.IIQ"), PhotoFileType::Raw);

    EXPECT_EQ(classifyPhotoFile("photo.ORI"), PhotoFileType::Raw);

    EXPECT_EQ(classifyPhotoFile("photo.3FR"), PhotoFileType::Raw);

    EXPECT_EQ(classifyPhotoFile("photo.X3F"), PhotoFileType::Raw);
}

TEST(PhotoFileTypeTests, RawExtensionMatchingIsCaseInsensitive)
{
    EXPECT_EQ(classifyPhotoFile("photo.mrw"), PhotoFileType::Raw);

    EXPECT_EQ(classifyPhotoFile("photo.MrW"), PhotoFileType::Raw);

    EXPECT_EQ(classifyPhotoFile("photo.CR3"), PhotoFileType::Raw);
}

TEST(PhotoFileTypeTests, RecognizesJpegExtensions)
{
    EXPECT_EQ(classifyPhotoFile("photo.JPG"), PhotoFileType::Jpeg);

    EXPECT_EQ(classifyPhotoFile("photo.jpeg"), PhotoFileType::Jpeg);

    EXPECT_EQ(classifyPhotoFile("photo.JPE"), PhotoFileType::Jpeg);
}

TEST(PhotoFileTypeTests, RecognizesCameraThumbnail)
{
    EXPECT_EQ(classifyPhotoFile("PICT0001.THM"), PhotoFileType::Thumbnail);

    EXPECT_EQ(classifyPhotoFile("PICT0001.thm"), PhotoFileType::Thumbnail);
}

TEST(PhotoFileTypeTests, UnknownExtensionIsOther)
{
    EXPECT_EQ(classifyPhotoFile("photo.txt"), PhotoFileType::Other);

    EXPECT_EQ(classifyPhotoFile("photo.png"), PhotoFileType::Other);

    EXPECT_EQ(classifyPhotoFile("photo"), PhotoFileType::Other);
}

TEST(PhotoFileTypeTests, RawAndJpegCanFormPair)
{
    EXPECT_TRUE(isRawCompanionPair("roll/IMG_0123.CR3", "roll/IMG_0123.JPG"));
}

TEST(PhotoFileTypeTests, MrwAndThmCanFormPair)
{
    EXPECT_TRUE(isRawCompanionPair("camera/PICT0001.MRW", "camera/PICT0001.THM"));
}

TEST(PhotoFileTypeTests, DifferentStemsAreNotPaired)
{
    EXPECT_FALSE(isRawCompanionPair("roll/IMG_0123.CR3", "roll/IMG_0124.JPG"));
}

TEST(PhotoFileTypeTests, SameStemInDifferentFoldersIsNotPaired)
{
    EXPECT_FALSE(isRawCompanionPair("roll1/IMG_0123.CR3", "roll2/IMG_0123.JPG"));
}

TEST(PhotoFileTypeTests, RawFilesAreNotPairedWithOtherRawFiles)
{
    EXPECT_FALSE(isRawCompanionPair("roll/IMG_0123.CR3", "roll/IMG_0123.NEF"));
}

TEST(PhotoFileTypeTests, RawFilesAreNotPairedWithUnknownFiles)
{
    EXPECT_FALSE(isRawCompanionPair("roll/IMG_0123.CR3", "roll/IMG_0123.TXT"));
}

TEST(PhotoFileTypeTests, JpegCannotBePrimaryRawInPair)
{
    EXPECT_FALSE(isRawCompanionPair("roll/IMG_0123.JPG", "roll/IMG_0123.CR3"));
}