#pragma once

#include "asset_metadata.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace darkroom {
    struct MetadataFilter final {
        std::string cameraMake;
        std::string cameraModel;
        std::string flatKeyword;
        std::string fromDate;
        std::string throughDate;

        [[nodiscard]] bool active() const noexcept
        {
            return !cameraMake.empty() || !cameraModel.empty() || !flatKeyword.empty()
                || !fromDate.empty() || !throughDate.empty();
        }
    };

    struct MetadataFilterCounts final {
        std::int64_t matched { };
        std::int64_t knownNonMatch { };
        std::int64_t unknown { };
        std::int64_t malformed { };
        std::int64_t unavailable { };
    };

    [[nodiscard]] std::optional<std::string> metadataTextKeyV1(std::string_view text);
    [[nodiscard]] bool isLocalMetadataDate(std::string_view date) noexcept;
    [[nodiscard]] std::optional<std::string> metadataSearchKeyV1(
        MetadataField field, std::string_view value);
}
