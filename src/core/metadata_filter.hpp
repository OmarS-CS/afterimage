#pragma once

#include "asset_metadata.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace afterimage {
    // Offsets refer to normalized UTF-8. Descriptive Search v1 does not highlight source text.
    struct DescriptiveTokenV1 final {
        std::size_t begin;
        std::size_t end;
    };

    [[nodiscard]] std::vector<DescriptiveTokenV1> descriptiveTokensV1(std::string_view normalized);

    class DescriptiveSearch final {
    public:
        DescriptiveSearch() = default;
        explicit DescriptiveSearch(std::string query);

        [[nodiscard]] const std::string& query() const noexcept { return query_; }
        [[nodiscard]] const std::vector<std::string>& tokens() const noexcept { return tokens_; }

    private:
        std::string query_;
        std::vector<std::string> tokens_;
    };

    struct MetadataFilter final {
        std::string cameraMake;
        std::string cameraModel;
        std::string flatKeyword;
        std::string fromDate;
        std::string throughDate;
        DescriptiveSearch descriptive { };

        [[nodiscard]] bool facetsActive() const noexcept
        {
            return !cameraMake.empty() || !cameraModel.empty() || !flatKeyword.empty()
                || !fromDate.empty() || !throughDate.empty();
        }

        [[nodiscard]] bool active() const noexcept
        {
            return facetsActive() || !descriptive.tokens().empty();
        }
    };

    struct MetadataFilterCounts final {
        std::int64_t matched { };
        std::int64_t knownNonMatch { };
        std::int64_t unknown { };
        std::int64_t malformed { };
        std::int64_t unavailable { };
    };

    [[nodiscard]] std::optional<std::string> normalizedMetadataTextV1(std::string_view text);
    [[nodiscard]] std::optional<std::string> metadataTextKeyV1(std::string_view text);
    [[nodiscard]] bool isLocalMetadataDate(std::string_view date) noexcept;
    [[nodiscard]] std::optional<std::string> metadataSearchKeyV1(
        MetadataField field, std::string_view value);
}
