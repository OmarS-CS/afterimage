#pragma once

#include "core/edit_recipe.hpp"
#include "linear_rgb.hpp"
#include "master_tone_curve_evaluator.hpp"
#include "rgb_histogram.hpp"

#include <optional>

namespace afterimage::imaging {
    class ScanlineEdits final {
    public:
        explicit ScanlineEdits(const EditRecipe& recipe) : recipe_ { recipe }
        {
            if (recipe_.version == RecipeVersion::MasterPointCurve) {
                curve_.emplace(recipe_.masterCurve);
            }
        }

        void apply(LinearRgb* row, std::size_t width, RgbHistogram* histogram) const
        {
            if (recipe_.version == RecipeVersion::RenderedRgbWhiteBalance
                || recipe_.version == RecipeVersion::MasterPointCurve) {
                applyRenderedRgbWhiteBalance(row, width, recipe_.whiteBalance);
            }
            applyLinearExposure(row, width, recipe_.exposure);
            if (curve_) {
                curve_->apply(row, width);
            }
            if (histogram) {
                histogram->add(row, width);
            }
        }

    private:
        EditRecipe recipe_;
        std::optional<MasterToneCurveEvaluator> curve_;
    };
} // namespace afterimage::imaging
