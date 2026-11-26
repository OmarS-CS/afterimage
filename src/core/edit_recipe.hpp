#pragma once

#include "exposure_adjustment.hpp"

namespace darkroom {

    enum class RecipeVersion { Legacy = 1, LinearRgb = 2 };

    struct EditRecipe final {
        ExposureAdjustment exposure {};
        RecipeVersion version { RecipeVersion::LinearRgb };

        friend bool operator==(EditRecipe lhs, EditRecipe rhs) noexcept
        {
            return lhs.version == rhs.version && lhs.exposure.tenths() == rhs.exposure.tenths();
        }

        friend bool operator!=(EditRecipe lhs, EditRecipe rhs) noexcept { return !(lhs == rhs); }
    };

} // namespace darkroom
