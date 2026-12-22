#pragma once

#include "strong_id.hpp"

#include <cstddef>
#include <string>
#include <string_view>

namespace afterimage {
    inline constexpr std::size_t maxCollectionNameBytes = 256;

    struct CollectionName final {
        std::string display;
        std::string key;
    };

    struct Collection final {
        CollectionId id;
        CollectionName name;
    };

    [[nodiscard]] CollectionName collectionNameV1(std::string_view input);
}
