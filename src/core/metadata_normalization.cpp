#include "metadata_normalization.hpp"
#include "metadata_filter.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <numeric>

namespace darkroom {
    namespace {
        std::optional<std::pair<std::uint64_t, std::uint64_t>> metadataRatio(std::string_view text)
        {
            const auto read = [](std::string_view part, std::uint64_t& number) {
                const auto end = part.data() + part.size();
                const auto result = std::from_chars(part.data(), end, number);
                return result.ec == std::errc() && result.ptr == end && number > 0;
            };
            const auto slash = text.find('/');
            std::uint64_t numerator = 0;
            std::uint64_t denominator = 1;
            if (!read(text.substr(0, slash), numerator)
                || (slash != text.npos && !read(text.substr(slash + 1), denominator)))
                return { };
            const auto divisor = std::gcd(numerator, denominator);
            return std::pair { numerator / divisor, denominator / divisor };
        }

        std::optional<double> metadataQuantity(std::string_view text)
        {
            if (const auto ratio = metadataRatio(text))
                return static_cast<double>(ratio->first) / static_cast<double>(ratio->second);
            double value = 0;
            const auto end = text.data() + text.size();
            const auto result = std::from_chars(text.data(), end, value);
            if (result.ec != std::errc() || result.ptr != end || !std::isfinite(value)
                || value <= 0)
                return { };
            return value;
        }

        using Text = std::string_view;
        std::optional<int> whole(Text text)
        {
            if (text.empty())
                return { };
            int n = 0;
            const auto result = std::from_chars(text.data(), text.data() + text.size(), n);
            if (result.ec != std::errc { } || result.ptr != text.data() + text.size())
                return { };
            return n;
        }

        bool digits(Text t)
        {
            return !t.empty()
                && std::all_of(t.begin(), t.end(), [](char c) { return c >= '0' && c <= '9'; });
        }

        bool validClock(Text text)
        {
            return text.size() == 8 && text[2] == ':' && text[5] == ':' && digits(text.substr(0, 2))
                && digits(text.substr(3, 2)) && digits(text.substr(6, 2))
                && *whole(text.substr(0, 2)) < 24 && *whole(text.substr(3, 2)) < 60
                && *whole(text.substr(6, 2)) < 60;
        }

        std::optional<std::string> zone(Text text)
        {
            if (text.empty() || text == "Z")
                return std::string(text);
            if (text.size() != 6 || (text[0] != '+' && text[0] != '-') || text[3] != ':'
                || !digits(text.substr(1, 2)) || !digits(text.substr(4, 2)))
                return { };
            const int hours = *whole(text.substr(1, 2));
            const int minutes = *whole(text.substr(4, 2));
            if (hours > 23 || minutes > 59)
                return { };
            return hours || minutes ? std::string(text) : std::string("Z");
        }

    }

    bool validMetadataUtf8(Text text)
    {
        for (std::size_t i = 0; i < text.size();) {
            auto first = static_cast<unsigned char>(text[i++]);
            if (first < 0x80) {
                if (!first)
                    return false;
                continue;
            }
            const unsigned count = first >= 0xf0 ? 3 : first >= 0xe0 ? 2 : 1;
            if (first < 0xc2 || first > 0xf4 || count > text.size() - i)
                return false;
            unsigned code = first & ((1u << (6 - count)) - 1);
            for (unsigned j = 0; j < count; ++j) {
                auto next = static_cast<unsigned char>(text[i++]);
                if ((next & 0xc0) != 0x80)
                    return false;
                code = (code << 6) | (next & 63);
            }
            if (code < (count == 1   ? 0x80u
                        : count == 2 ? 0x800u
                                     : 0x10000u)
                || code > 0x10ffff || (code >= 0xd800 && code <= 0xdfff))
                return false;
        }
        return true;
    }

    std::string normalizeCaptureTime(Text original, Text fraction, Text offset, bool& malformed)
    {
        if (!isLocalMetadataDate(original.substr(0, 10))
            || (original.size() != 10
                && (original.size() != 19 || original[10] != 'T'
                    || !validClock(original.substr(11))))) {
            malformed = true;
            return { };
        }
        std::string result(original);
        if (original.size() == 10)
            return result;
        if (!fraction.empty()) {
            if (fraction.size() <= 18 && digits(fraction))
                result += '.' + std::string(fraction);
            else
                malformed = true;
        }
        if (const auto normalized = zone(offset))
            result += *normalized;
        else
            malformed = true;
        return result;
    }

    std::string normalizeExifCapture(std::string_view original, std::string_view fraction,
        std::string_view offset, bool& malformed)
    {
        std::string time(original);
        if (time.size() == 19 && time[4] == ':' && time[7] == ':' && time[10] == ' ') {
            time[4] = time[7] = '-';
            time[10] = 'T';
        }
        return normalizeCaptureTime(time, fraction, offset, malformed);
    }

    bool equivalentMetadata(const MetadataValue& left, const MetadataValue& right)
    {
        if (left.field != right.field || left.sensitivityKind != right.sensitivityKind)
            return false;
        if (left.value == right.value)
            return true;
        if (left.field < MetadataField::ExposureTime || left.field > MetadataField::FocalLength)
            return false;
        const auto lRatio = metadataRatio(left.value);
        const auto rRatio = metadataRatio(right.value);
        const auto derived = [](const MetadataOrigin& origin) {
            return origin.property.find(" (APEX)") != std::string::npos;
        };
        const bool approximate = derived(left.winner) || derived(right.winner);
        if (lRatio && rRatio && !approximate)
            return lRatio == rRatio;
        const auto l = metadataQuantity(left.value);
        const auto r = metadataQuantity(right.value);
        return l && r && (approximate ? std::abs(*l - *r) <= std::max(*l, *r) * 1e-8 : *l == *r);
    }
}
