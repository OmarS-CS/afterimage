#pragma once

#include "exposure_adjustment.hpp"
#include "crop.hpp"
#include "master_tone_curve.hpp"
#include "rendered_rgb_gains.hpp"
#include "rotation.hpp"
#include "straightening.hpp"
#include "highlights_shadows.hpp"
#include "saturation_vibrance.hpp"
#include "film_negative.hpp"
#include "noise_reduction.hpp"
#include "sharpening.hpp"

namespace afterimage {

    enum class RecipeVersion {
        Legacy = 1, LinearRgb = 2, RenderedRgbWhiteBalance = 3, MasterPointCurve = 4
    };

    struct EditRecipe final {
        ExposureAdjustment exposure {};
        RecipeVersion version { RecipeVersion::MasterPointCurve };
        RenderedRgbGains whiteBalance {};
        MasterToneCurve masterCurve {};
        std::optional<Crop> crop {};
        UserRotation rotation { UserRotation::Identity };
        StraighteningAngle straightening {};
        HighlightsShadows highlightsShadows {};
        SaturationVibrance saturationVibrance {};
        std::optional<FilmNegative> negative {};
        Sharpening sharpening {};
        NoiseReduction noiseReduction {};

        friend bool operator==(const EditRecipe& lhs, const EditRecipe& rhs) noexcept
        {
            return lhs.version == rhs.version && lhs.exposure.tenths() == rhs.exposure.tenths()
                && lhs.whiteBalance == rhs.whiteBalance && lhs.masterCurve == rhs.masterCurve
                && lhs.crop == rhs.crop && lhs.rotation == rhs.rotation
                && lhs.straightening == rhs.straightening
                && lhs.highlightsShadows == rhs.highlightsShadows
                && lhs.saturationVibrance == rhs.saturationVibrance && lhs.negative == rhs.negative
                && lhs.sharpening == rhs.sharpening && lhs.noiseReduction == rhs.noiseReduction;
        }

        friend bool operator!=(const EditRecipe& lhs, const EditRecipe& rhs) noexcept
        {
            return !(lhs == rhs);
        }
    };

    inline EditRecipe comparisonBaseline(EditRecipe recipe)
    {
        recipe.exposure = ExposureAdjustment {};
        recipe.whiteBalance = RenderedRgbGains {};
        recipe.highlightsShadows = HighlightsShadows {};
        recipe.masterCurve = MasterToneCurve {};
        recipe.saturationVibrance = SaturationVibrance {};
        recipe.noiseReduction = NoiseReduction(0, 0, recipe.noiseReduction.radius());
        recipe.sharpening = Sharpening(0, recipe.sharpening.radiusTenths(), recipe.sharpening.thresholdThousandths());
        return recipe;
    }

    inline bool hasSourceBoundRecipe(const EditRecipe& recipe) noexcept
    {
        return recipe.crop.has_value() || recipe.negative.has_value();
    }

    inline bool matchesRecipeSource(const EditRecipe& recipe, const AssetId& asset,
        const FileHash& digest, SourceInterpretation source) noexcept
    {
        return (!recipe.crop || recipe.crop->matchesSource(asset, digest, source))
            && (!recipe.negative || recipe.negative->matchesSource(asset, digest, source));
    }

} // namespace afterimage
