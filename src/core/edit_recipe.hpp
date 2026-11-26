#pragma once

#include "exposure_adjustment.hpp"
#include "rendered_rgb_gains.hpp"

namespace darkroom {

    enum class RecipeVersion { Legacy = 1, LinearRgb = 2, RenderedRgbWhiteBalance = 3 };

    struct EditRecipe final {
        ExposureAdjustment exposure {};
        RecipeVersion version { RecipeVersion::RenderedRgbWhiteBalance };
        RenderedRgbGains whiteBalance {};

        friend bool operator==(EditRecipe lhs, EditRecipe rhs) noexcept
        {
            return lhs.version == rhs.version && lhs.exposure.tenths() == rhs.exposure.tenths()
                && lhs.whiteBalance == rhs.whiteBalance;
        }

        friend bool operator!=(EditRecipe lhs, EditRecipe rhs) noexcept { return !(lhs == rhs); }
    };

} // namespace darkroom
