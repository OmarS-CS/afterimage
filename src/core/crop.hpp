#pragma once

#include "file_hash.hpp"
#include "source_interpretation.hpp"
#include "strong_id.hpp"

namespace afterimage {
    struct CropEdges final {
        int left, top, right, bottom;

        [[nodiscard]] bool fits(int width, int height) const noexcept
        {
            return left >= 0 && top >= 0 && right > left && bottom > top
                && right <= width && bottom <= height;
        }

        [[nodiscard]] bool fullFrame(int width, int height) const noexcept
        {
            return left == 0 && top == 0 && right == width && bottom == height;
        }

        friend bool operator==(CropEdges a, CropEdges b) noexcept
        {
            return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
        }
    };

    class Crop final {
    public:
        static std::optional<Crop> forSource(CropEdges edges, int width, int height, AssetId asset,
            FileHash digest, SourceInterpretation interpretation);
        static std::optional<Crop> fromText(std::string_view text);
        [[nodiscard]] std::string toText() const;
        [[nodiscard]] CropEdges edges() const noexcept { return edges_; }
        [[nodiscard]] bool matchesGeometry(int width, int height) const noexcept
        {
            return width_ == width && height_ == height;
        }
        [[nodiscard]] bool matchesSource(const AssetId& asset, const FileHash& digest,
            SourceInterpretation interpretation) const noexcept
        {
            return asset_ == asset && digest_ == digest && interpretation_ == interpretation;
        }
        friend bool operator==(const Crop& a, const Crop& b) noexcept
        {
            return a.edges_ == b.edges_ && a.matchesGeometry(b.width_, b.height_)
                && a.matchesSource(b.asset_, b.digest_, b.interpretation_);
        }

    private:
        Crop(CropEdges edges, int width, int height, AssetId asset, FileHash digest,
            SourceInterpretation interpretation);
        CropEdges edges_;
        int width_, height_;
        AssetId asset_;
        FileHash digest_;
        SourceInterpretation interpretation_;
    };
}
