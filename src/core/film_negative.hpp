#pragma once

#include "crop.hpp"

#include <array>

namespace afterimage {
    enum class NegativeMode { Monochrome = 1, Color = 2 };

    // Absence of this record is the exact historical/disabled identity.
    class FilmNegative final {
    public:
        using Stops = std::array<int, 3>;
        using Base = std::array<double, 3>;
        static constexpr int minimumStop = -40000, maximumStop = 160000, minimumSpan = 1250;

        FilmNegative(NegativeMode mode, Base base, Stops black, Stops white, CropEdges patch,
            int width, int height, AssetId asset, FileHash digest, SourceInterpretation interpretation,
            std::string profileIdentity);
        static FilmNegative fromText(std::string_view text);
        [[nodiscard]] std::string toText() const;
        [[nodiscard]] NegativeMode mode() const noexcept { return mode_; }
        [[nodiscard]] const Base& base() const noexcept { return base_; }
        [[nodiscard]] const Stops& black() const noexcept { return black_; }
        [[nodiscard]] const Stops& white() const noexcept { return white_; }
        [[nodiscard]] FilmNegative withEndpoints(Stops black, Stops white) const
        {
            return FilmNegative(mode_, base_, black, white, patch_, width_, height_, asset_,
                digest_, interpretation_, profileIdentity_);
        }
        [[nodiscard]] CropEdges patch() const noexcept { return patch_; }
        [[nodiscard]] const std::string& profileIdentity() const noexcept { return profileIdentity_; }
        [[nodiscard]] bool matchesGeometry(int width, int height) const noexcept { return width_ == width && height_ == height; }
        [[nodiscard]] bool matchesSource(const AssetId& asset, const FileHash& digest, SourceInterpretation interpretation) const noexcept
        { return asset_ == asset && digest_ == digest && interpretation_ == interpretation; }
        friend bool operator==(const FilmNegative& a, const FilmNegative& b) noexcept
        {
            return a.mode_ == b.mode_ && a.base_ == b.base_ && a.black_ == b.black_ && a.white_ == b.white_
                && a.patch_ == b.patch_ && a.matchesGeometry(b.width_,b.height_)
                && a.matchesSource(b.asset_,b.digest_,b.interpretation_) && a.profileIdentity_ == b.profileIdentity_;
        }
    private:
        NegativeMode mode_;
        Base base_;
        Stops black_, white_;
        CropEdges patch_;
        int width_, height_;
        AssetId asset_;
        FileHash digest_;
        SourceInterpretation interpretation_;
        std::string profileIdentity_;
    };
}
