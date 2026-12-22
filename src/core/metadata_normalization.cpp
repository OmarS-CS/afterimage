#include "metadata_normalization.hpp"
#include "metadata_filter.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>
#include <numeric>

namespace afterimage {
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
        constexpr std::size_t maxCaptureFractionDigits = 18;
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
            if (fraction.size() <= maxCaptureFractionDigits && digits(fraction))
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

    std::string captureLocalOrderKeyV1(Text normalized)
    {
        if (!isLocalMetadataDate(normalized.substr(0, 10)))
            return { };
        if (normalized.size() == 10)
            return std::string(normalized);
        if (normalized.size() < 19 || normalized[10] != 'T'
            || !validClock(normalized.substr(11, 8)))
            return { };
        auto tail = normalized.substr(19);
        Text fraction;
        if (!tail.empty() && tail.front() == '.') {
            const auto offset = tail.find_first_of("+-Z");
            fraction = tail.substr(1, offset == Text::npos ? offset : offset - 1);
            if (fraction.size() > maxCaptureFractionDigits || !digits(fraction))
                return { };
            tail.remove_prefix(1 + fraction.size());
        }
        if (!zone(tail))
            return { };
        std::string key(normalized.substr(0, 19));
        key += '.';
        key += fraction;
        key.append(maxCaptureFractionDigits - fraction.size(), '0');
        return key;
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

    PhotoLensMetadata resolvePhotoLens(
        std::optional<AssetMetadataSnapshot> raw, std::optional<AssetMetadataSnapshot> companion)
    {
        PhotoLensMetadata result { std::move(raw), std::move(companion), { } };
        const auto value = [](const std::optional<AssetMetadataSnapshot>& snapshot,
                               MetadataField field) -> std::optional<ResolvedMetadataValue> {
            if (!snapshot)
                return { };
            const auto& fields = snapshot->metadata.values;
            const auto found = std::find_if(fields.begin(), fields.end(),
                [field](const auto& entry) { return entry.field == field; });
            if (found == fields.end())
                return { };
            return ResolvedMetadataValue { snapshot->asset, snapshot->container, *found };
        };
        const auto equal
            = [](const ResolvedMetadataValue& left, const ResolvedMetadataValue& right) {
                  const auto key = metadataTextKeyV1(left.value.value);
                  return key && key == metadataTextKeyV1(right.value.value);
              };
        auto rawModel = value(result.raw, MetadataField::LensModel);
        auto rawMake = value(result.raw, MetadataField::LensMake);
        auto jpegModel = value(result.companion, MetadataField::LensModel);
        auto jpegMake = value(result.companion, MetadataField::LensMake);
        const bool modelsAgree = rawModel && jpegModel && equal(*rawModel, *jpegModel);
        const bool makesConflict = rawMake && jpegMake && !equal(*rawMake, *jpegMake);
        if (rawModel) {
            rawModel->value.conflict |= (jpegModel && !modelsAgree) || makesConflict;
            if (rawMake) {
                rawMake->value.conflict |= makesConflict;
                result.fields.push_back({ *rawMake, jpegMake });
            }
            else if (modelsAgree && jpegMake) {
                result.fields.push_back({ *jpegMake, { } });
            }
            result.fields.push_back({ *rawModel, jpegModel });
        }
        else if (jpegModel) {
            // Adopt the companion pair together. Keep any partial RAW evidence
            // on its own Asset, including a conflicting manufacturer.
            jpegModel->value.conflict |= makesConflict;
            if (jpegMake) {
                jpegMake->value.conflict |= makesConflict;
                result.fields.push_back({ *jpegMake, { } });
            }
            result.fields.push_back({ *jpegModel, { } });
        }
        else if (rawMake || jpegMake) {
            if (rawMake) {
                rawMake->value.conflict |= makesConflict;
                result.fields.push_back({ *rawMake, jpegMake });
            }
            else {
                result.fields.push_back({ *jpegMake, { } });
            }
        }
        return result;
    }

    VendorLensMatch qualifyVendorLens(std::string_view vendor, std::uint64_t id, unsigned bodyMount,
        unsigned lensMount, bool accessory, const std::vector<VendorLensCandidate>& candidates)
    {
        if (!id || id == std::numeric_limits<std::uint64_t>::max())
            return { LensIdentity::Unknown, { } };
        std::string_view model;
        for (const auto& entry : candidates) {
            if (entry.vendor != vendor || entry.id != id || entry.model.empty())
                continue;
            if (accessory || !bodyMount || !lensMount)
                return { LensIdentity::Ambiguous, { } };
            if (entry.bodyMount != bodyMount || entry.lensMount != lensMount)
                continue;
            if (!model.empty() && model != entry.model)
                return { LensIdentity::Ambiguous, { } };
            model = entry.model;
        }
        return { model.empty() ? LensIdentity::UnqualifiedId : LensIdentity::QualifiedId, model };
    }
}
