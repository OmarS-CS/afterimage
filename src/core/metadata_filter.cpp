#include "metadata_filter.hpp"

#include <utf8proc.h>

#include <memory>
#include <stdexcept>

namespace darkroom {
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

    std::optional<std::string> metadataTextKeyV1(std::string_view text)
    {
        if (text.empty())
            return std::string { };
        if (text.size() > 8192 || text.find('\0') != std::string_view::npos)
            return { };
        const auto decomposed = map(text, UTF8PROC_STABLE | UTF8PROC_DECOMPOSE);
        if (!decomposed)
            return { };
        return map(*decomposed, UTF8PROC_STABLE | UTF8PROC_COMPOSE | UTF8PROC_CASEFOLD);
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
