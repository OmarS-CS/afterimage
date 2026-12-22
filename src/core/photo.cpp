#include "photo.hpp"

#include <utility>

namespace afterimage {

    Photo::Photo(PhotoId id) : id_(std::move(id)) { }

    const PhotoId& Photo::id() const noexcept { return id_; }

    std::uint8_t Photo::rating() const noexcept { return rating_; }

    bool Photo::favourite() const noexcept { return favourite_; }

    PickState Photo::pickState() const noexcept { return pickState_; }

    void Photo::setRating(int rating)
    {
        if (rating < 0 || rating > 5) {
            throw std::invalid_argument("Photo rating must be between 0 and 5.");
        }

        rating_ = static_cast<std::uint8_t>(rating);
    }

    void Photo::setFavourite(bool favourite) noexcept { favourite_ = favourite; }

    void Photo::setPickState(PickState state) noexcept { pickState_ = state; }

} // namespace afterimage