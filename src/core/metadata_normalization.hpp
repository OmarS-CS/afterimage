#pragma once

#include <string>
#include <string_view>

namespace darkroom {
    [[nodiscard]] bool validMetadataUtf8(std::string_view text);
    [[nodiscard]] std::string normalizeCaptureTime(std::string_view original,
        std::string_view fraction, std::string_view offset, bool& malformed);
    [[nodiscard]] std::string normalizeExifCapture(std::string_view original,
        std::string_view fraction, std::string_view offset, bool& malformed);
}
