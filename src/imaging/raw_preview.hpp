#pragma once

#include "core/file_hash.hpp"

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace afterimage::imaging {

    enum class RawStatus { Ready, Unavailable, Unsupported, TooLarge, Unreadable, Cancelled };
    enum class RawRequest { Metadata, Preview };
    enum class RawRendition { Legacy, LinearRgb };

    struct RawMetadata final {
        std::string make;
        std::string model;
        unsigned width;
        unsigned height;
    };

    struct RawBitmap final {
        int width;
        int height;
        int bytesPerLine;
        std::vector<unsigned char> rgb;
        std::vector<std::uint16_t> linearRgb;
    };

    struct RawInspection final {
        RawStatus status;
        std::optional<RawMetadata> metadata;
        std::optional<RawBitmap> image;
        std::optional<FileHash> contentHash;
    };

    // Cancellation is polled during reads and at the decoder's progress boundaries.
    [[nodiscard]] RawInspection inspectRaw(const std::filesystem::path& path, RawRequest request,
        std::function<bool()> cancelled = {}, RawRendition rendition = RawRendition::LinearRgb);

} // namespace afterimage::imaging
