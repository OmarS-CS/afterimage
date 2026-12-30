#pragma once

#include "variant.hpp"

#include <array>

namespace afterimage {

    enum class EditComponent { WhiteBalance, Exposure, Highlights, Shadows, Curve, Saturation,
        Vibrance, NegativeEndpoints, Sharpening, NoiseReduction, Count };
    using EditComponents = std::array<bool, static_cast<std::size_t>(EditComponent::Count)>;

    class EditClipboard final {
    public:
        static constexpr int semanticVersion = 3;
        EditClipboard(const Variant& source, const EditComponents& selected)
            : version_(source.recipe.version), interpretation_(source.source)
        {
            const auto& recipe = source.recipe;
            const auto includes = [&](EditComponent component) { return selected[static_cast<std::size_t>(component)]; };
            if (includes(EditComponent::WhiteBalance)) whiteBalance_ = recipe.whiteBalance;
            if (includes(EditComponent::Exposure)) exposure_ = recipe.exposure;
            if (includes(EditComponent::Highlights)) highlights_ = recipe.highlightsShadows.highlights();
            if (includes(EditComponent::Shadows)) shadows_ = recipe.highlightsShadows.shadows();
            if (includes(EditComponent::Curve)) curve_ = recipe.masterCurve;
            if (includes(EditComponent::Saturation)) saturation_ = recipe.saturationVibrance.saturation();
            if (includes(EditComponent::Vibrance)) vibrance_ = recipe.saturationVibrance.vibrance();
            if (includes(EditComponent::Sharpening)) {
                if (!source.source.managesEncodedRgb()) throw std::invalid_argument("Sharpening requires managed ROMM RGB.");
                sharpening_ = recipe.sharpening;
            }
            if (includes(EditComponent::NoiseReduction)) {
                if (!source.source.managesEncodedRgb())
                    throw std::invalid_argument("Noise Reduction requires managed ROMM RGB.");
                noiseReduction_ = recipe.noiseReduction;
            }
            if (includes(EditComponent::NegativeEndpoints)) {
                if (!recipe.negative) throw std::invalid_argument("Source negative conversion is disabled.");
                endpoints_ = Endpoints { recipe.negative->mode(), recipe.negative->black(), recipe.negative->white() };
            }
            if (!whiteBalance_ && !exposure_ && !highlights_ && !shadows_ && !curve_
                && !saturation_ && !vibrance_ && !endpoints_ && !sharpening_ && !noiseReduction_)
                throw std::invalid_argument("Select at least one adjustment.");
            if (whiteBalance_ && version_ < RecipeVersion::RenderedRgbWhiteBalance)
                throw std::invalid_argument("Source recipe does not support rendered RGB white balance.");
            if (curve_ && version_ != RecipeVersion::MasterPointCurve)
                throw std::invalid_argument("Source recipe does not support master tone curves.");
        }

        [[nodiscard]] bool hasNegativeEndpoints() const noexcept { return endpoints_.has_value(); }
        [[nodiscard]] EditRecipe paste(const Variant& target) const
        {
            if (target.recipe.version != version_ || target.source != interpretation_)
                throw std::invalid_argument("Source and target use different historical rendering semantics.");
            auto result = target.recipe;
            if (whiteBalance_) result.whiteBalance = *whiteBalance_;
            if (exposure_) result.exposure = *exposure_;
            result.highlightsShadows = HighlightsShadows(
                highlights_.value_or(result.highlightsShadows.highlights()),
                shadows_.value_or(result.highlightsShadows.shadows()));
            if (curve_) result.masterCurve = *curve_;
            result.saturationVibrance = SaturationVibrance(
                saturation_.value_or(result.saturationVibrance.saturation()),
                vibrance_.value_or(result.saturationVibrance.vibrance()));
            if (sharpening_) result.sharpening = *sharpening_;
            if (noiseReduction_) result.noiseReduction = *noiseReduction_;
            if (endpoints_) {
                if (!result.negative || result.negative->mode() != endpoints_->mode)
                    throw std::invalid_argument("Target needs an enabled negative conversion of the same mode.");
                result.negative = result.negative->withEndpoints(endpoints_->black, endpoints_->white);
            }
            return result;
        }

        [[nodiscard]] EditComponents components() const noexcept
        {
            return { bool(whiteBalance_), bool(exposure_), bool(highlights_), bool(shadows_),
                bool(curve_), bool(saturation_), bool(vibrance_), bool(endpoints_), bool(sharpening_),
                bool(noiseReduction_) };
        }
    private:
        struct Endpoints { NegativeMode mode; FilmNegative::Stops black, white; };
        RecipeVersion version_;
        SourceInterpretation interpretation_;
        std::optional<RenderedRgbGains> whiteBalance_;
        std::optional<ExposureAdjustment> exposure_;
        std::optional<int> highlights_, shadows_;
        std::optional<MasterToneCurve> curve_;
        std::optional<int> saturation_, vibrance_;
        std::optional<Endpoints> endpoints_;
        std::optional<afterimage::Sharpening> sharpening_;
        std::optional<afterimage::NoiseReduction> noiseReduction_;
    };
}
