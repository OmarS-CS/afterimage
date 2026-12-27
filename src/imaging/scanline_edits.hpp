#pragma once

#include "core/edit_recipe.hpp"
#include "linear_rgb.hpp"
#include "master_tone_curve_evaluator.hpp"
#include "rgb_histogram.hpp"
#include "highlights_shadows.hpp"
#include "saturation_vibrance.hpp"
#include "film_negative.hpp"

#include <optional>

namespace afterimage::imaging {
    class ScanlineEdits final {
    public:
        explicit ScanlineEdits(const EditRecipe& recipe) : recipe_ { recipe }
        {
            if (recipe_.negative) negative_.emplace(*recipe_.negative);
            if (recipe_.version == RecipeVersion::MasterPointCurve) {
                curve_.emplace(recipe_.masterCurve);
            }
        }

        void apply(LinearRgb* row, std::size_t width, RgbHistogram* histogram, bool linearSrgb = false) const
        {
            if (negative_) {
                if (linearSrgb) throw std::invalid_argument("Film-negative conversion requires managed ROMM RGB.");
                negative_->apply(row,width);
            }
            if (recipe_.version == RecipeVersion::RenderedRgbWhiteBalance
                || recipe_.version == RecipeVersion::MasterPointCurve) {
                applyRenderedRgbWhiteBalance(row, width, recipe_.whiteBalance);
            }
            applyLinearExposure(row, width, recipe_.exposure);
            applyHighlightsShadows(row, width, recipe_.highlightsShadows, linearSrgb);
            if (curve_) {
                curve_->apply(row, width);
            }
            applySaturationVibrance(row, width, recipe_.saturationVibrance, linearSrgb);
            if (histogram) {
                histogram->add(row, width);
            }
        }

    private:
        EditRecipe recipe_;
        std::optional<MasterToneCurveEvaluator> curve_;
        std::optional<FilmNegativeEvaluator> negative_;
    };
} // namespace afterimage::imaging
