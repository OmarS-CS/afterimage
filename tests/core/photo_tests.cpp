#include <gtest/gtest.h>

#include "core/photo.hpp"

#include <stdexcept>

using namespace afterimage;

TEST(PhotoTests, StoresIdentity)
{
    const PhotoId id = PhotoId::generate();

    const Photo photo { id };

    EXPECT_EQ(photo.id(), id);
}

TEST(PhotoTests, StartsWithDefaultCatalogState)
{
    const Photo photo { PhotoId::generate() };

    EXPECT_EQ(photo.rating(), 0);
    EXPECT_FALSE(photo.favourite());

    EXPECT_EQ(photo.pickState(), PickState::None);
}

TEST(PhotoTests, AcceptsValidRatings)
{
    Photo photo { PhotoId::generate() };

    for (int rating = 0; rating <= 5; ++rating) {

        EXPECT_NO_THROW(photo.setRating(rating));

        EXPECT_EQ(photo.rating(), rating);
    }
}

TEST(PhotoTests, RejectsRatingBelowZero)
{
    Photo photo { PhotoId::generate() };

    EXPECT_THROW(photo.setRating(-1), std::invalid_argument);
}

TEST(PhotoTests, RejectsRatingAboveFive)
{
    Photo photo { PhotoId::generate() };

    EXPECT_THROW(photo.setRating(6), std::invalid_argument);

    EXPECT_THROW(photo.setRating(300), std::invalid_argument);

    EXPECT_THROW(photo.setRating(256), std::invalid_argument);
}

TEST(PhotoTests, FavouriteCanBeChanged)
{
    Photo photo { PhotoId::generate() };

    photo.setFavourite(true);

    EXPECT_TRUE(photo.favourite());

    photo.setFavourite(false);

    EXPECT_FALSE(photo.favourite());
}

TEST(PhotoTests, PickStateCanBeChanged)
{
    Photo photo { PhotoId::generate() };

    photo.setPickState(PickState::Picked);

    EXPECT_EQ(photo.pickState(), PickState::Picked);

    photo.setPickState(PickState::Rejected);

    EXPECT_EQ(photo.pickState(), PickState::Rejected);
}