#include "metadata_filter.hpp"

#include <utf8proc.h>

#include <memory>
#include <stdexcept>
#include <unordered_set>

namespace afterimage {
    namespace {
        using UnicodeBuffer = std::unique_ptr<utf8proc_uint8_t, decltype(&utf8proc_free)>;

        std::optional<std::string> map(std::string_view text, unsigned flags)
        {
            utf8proc_uint8_t* output = nullptr;
            const auto length = utf8proc_map(reinterpret_cast<const utf8proc_uint8_t*>(text.data()),
                static_cast<utf8proc_ssize_t>(text.size()), &output, flags);
            const UnicodeBuffer buffer(output, utf8proc_free);
            if (length == UTF8PROC_ERROR_NOMEM)
                throw std::bad_alloc { };
            if (length < 0)
                return { };
            if (length == 0)
                return std::string { };
            return std::string(
                reinterpret_cast<const char*>(buffer.get()), static_cast<std::size_t>(length));
        }
    }

    std::optional<std::string> normalizedMetadataTextV1(std::string_view text)
    {
        if (text.empty())
            return std::string { };
        if (text.find('\0') != std::string_view::npos)
            return { };
        const auto decomposed = map(text, UTF8PROC_STABLE | UTF8PROC_DECOMPOSE);
        if (!decomposed)
            return { };
        return map(*decomposed, UTF8PROC_STABLE | UTF8PROC_COMPOSE | UTF8PROC_CASEFOLD);
    }

    std::optional<std::string> metadataTextKeyV1(std::string_view text)
    {
        return text.size() <= 8192 ? normalizedMetadataTextV1(text) : std::nullopt;
    }

    std::vector<DescriptiveTokenV1> descriptiveTokensV1(std::string_view normalized)
    {
        std::vector<DescriptiveTokenV1> tokens;
        std::size_t start = 0;
        bool inToken = false;
        bool afterLetter = false;
        for (std::size_t offset = 0; offset < normalized.size();) {
            utf8proc_int32_t codepoint;
            const auto size = utf8proc_iterate(
                reinterpret_cast<const utf8proc_uint8_t*>(normalized.data() + offset),
                static_cast<utf8proc_ssize_t>(normalized.size() - offset), &codepoint);
            if (size < 0)
                throw std::invalid_argument("Descriptive search text is not valid UTF-8.");
            const auto category = utf8proc_category(codepoint);
            const bool letter
                = category >= UTF8PROC_CATEGORY_LU && category <= UTF8PROC_CATEGORY_LO;
            const bool number
                = category >= UTF8PROC_CATEGORY_ND && category <= UTF8PROC_CATEGORY_NO;
            const bool mark = category >= UTF8PROC_CATEGORY_MN && category <= UTF8PROC_CATEGORY_ME;
            if (letter || number || (mark && afterLetter)) {
                if (!inToken)
                    start = offset;
                inToken = true;
                afterLetter = letter || mark;
            }
            else {
                if (inToken)
                    tokens.push_back({ start, offset });
                inToken = false;
                afterLetter = false;
            }
            offset += static_cast<std::size_t>(size);
        }
        if (inToken)
            tokens.push_back({ start, normalized.size() });
        return tokens;
    }

    DescriptiveSearch::DescriptiveSearch(std::string query) : query_(std::move(query))
    {
        constexpr std::size_t maxQueryBytes = 4096;
        constexpr std::size_t maxQueryTokens = 64;
        if (query_.size() > maxQueryBytes)
            throw std::invalid_argument("Descriptive search accepts at most 4096 UTF-8 bytes.");
        const auto normalized = metadataTextKeyV1(query_);
        if (!normalized)
            throw std::invalid_argument("Descriptive search requires valid UTF-8 without NUL.");
        const auto spans = descriptiveTokensV1(*normalized);
        if (spans.size() > maxQueryTokens)
            throw std::invalid_argument("Descriptive search accepts at most 64 tokens.");
        std::unordered_set<std::string> seen;
        for (const auto& span : spans) {
            auto token = normalized->substr(span.begin, span.end - span.begin);
            if (seen.insert(token).second)
                tokens_.push_back(std::move(token));
        }
    }

    bool isLocalMetadataDate(std::string_view date) noexcept
    {
        if (date.size() != 10 || date[4] != '-' || date[7] != '-')
            return false;
        const auto part = [date](unsigned start, unsigned length) {
            unsigned value = 0;
            for (unsigned i = start; i < start + length; ++i) {
                if (date[i] < '0' || date[i] > '9')
                    return 0u;
                value = value * 10 + static_cast<unsigned>(date[i] - '0');
            }
            return value;
        };
        const auto year = part(0, 4);
        const auto month = part(5, 2);
        const auto day = part(8, 2);
        constexpr unsigned days[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
        return year && month && month <= 12 && day
            && day <= days[month - 1]
                + (month == 2 && year % 4 == 0 && (year % 100 != 0 || year % 400 == 0));
    }

    std::optional<std::string> metadataSearchKeyV1(MetadataField field, std::string_view value)
    {
        switch (field) {
        case MetadataField::Captured: {
            const auto date = value.substr(0, 10);
            if (isLocalMetadataDate(date)
                && (value.size() == 10 || (value.size() >= 19 && value[10] == 'T')))
                return std::string(date);
            return { };
        }
        case MetadataField::CameraMake:
        case MetadataField::CameraModel:
        case MetadataField::Keyword:
            return metadataTextKeyV1(value);
        default:
            return { };
        }
    }
}
