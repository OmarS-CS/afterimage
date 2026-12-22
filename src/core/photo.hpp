#pragma once

#include "strong_id.hpp"

#include <cstdint>
#include <stdexcept>

namespace afterimage {

    enum class PickState : std::uint8_t { None, Picked, Rejected };

    class Photo final {
    public:
        explicit Photo(PhotoId id);

        [[nodiscard]] const PhotoId& id() const noexcept;

        [[nodiscard]] std::uint8_t rating() const noexcept;
        [[nodiscard]] bool favourite() const noexcept;
        [[nodiscard]] PickState pickState() const noexcept;

        void setRating(int rating);
        void setFavourite(bool favourite) noexcept;
        void setPickState(PickState state) noexcept;

    private:
        PhotoId id_;

        std::uint8_t rating_ { 0 };
        bool favourite_ { false };
        PickState pickState_ { PickState::None };
    };

} // namespace afterimage