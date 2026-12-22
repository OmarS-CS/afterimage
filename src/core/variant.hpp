#pragma once

#include "edit_recipe.hpp"
#include "source_interpretation.hpp"
#include "strong_id.hpp"

#include <cstdint>

namespace afterimage {

    struct VariantKey final {
        PhotoId photoId;
        VariantId id;

        friend bool operator==(const VariantKey& lhs, const VariantKey& rhs) noexcept
        {
            return lhs.photoId == rhs.photoId && lhs.id == rhs.id;
        }

        friend bool operator!=(const VariantKey& lhs, const VariantKey& rhs) noexcept
        {
            return !(lhs == rhs);
        }
    };

    struct Variant final {
        VariantKey key;
        std::int64_t copyNumber;
        EditRecipe recipe;
        SourceInterpretation source;

        [[nodiscard]] bool isDefault() const noexcept { return copyNumber == 0; }
    };

} // namespace afterimage
