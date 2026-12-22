#pragma once

#include "color_management.hpp"

#include <utility>

namespace afterimage::imaging {

    struct JpegColorMetadata final {
        ProfileInput profile;
        unsigned components { };
        std::vector<std::pair<std::size_t, std::size_t>> iccSegments;
    };

    [[nodiscard]] JpegColorMetadata inspectJpegColor(const void* data, std::size_t size);

    // Reads the ICC APP2 segments preceding the first JPEG scan. A declaration
    // with unusable framing returns present=true with an empty profile.
    [[nodiscard]] ProfileInput jpegIccProfile(const void* data, std::size_t size);

} // namespace afterimage::imaging
