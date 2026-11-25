#pragma once

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace darkroom::imaging {

    enum class RawStatus { Ready, Unavailable, Unsupported, TooLarge, Unreadable, Cancelled };
    enum class RawRequest { Metadata, Preview };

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
    };

    struct RawInspection final {
        RawStatus status;
        std::optional<RawMetadata> metadata;
        std::optional<RawBitmap> image;
    };

    // Cancellation is polled during reads and at the decoder's progress boundaries.
    [[nodiscard]] RawInspection inspectRaw(const std::filesystem::path& path, RawRequest request,
        std::function<bool()> cancelled = { });

} // namespace darkroom::imaging
