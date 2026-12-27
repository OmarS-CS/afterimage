#pragma once

#include "strong_id.hpp"

#include <optional>
#include <string>

namespace afterimage {
    struct FilmRollMetadata final {
        std::string name;
        std::string stock;
        std::string format;
        std::optional<int> nominalIso;
        std::string notes;
    };

    struct FilmRoll final {
        RollId id;
        FilmRollMetadata metadata;
    };

    struct FilmRollMember final {
        PhotoId photo;
        RollId roll;
        std::optional<int> frame;
    };

    struct FrameAssignment final {
        PhotoId photo;
        std::optional<int> previous;
        std::optional<int> frame;
    };
}
