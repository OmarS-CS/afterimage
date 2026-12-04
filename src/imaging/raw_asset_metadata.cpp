#include "raw_asset_metadata.hpp"
#include "core/metadata_normalization.hpp"

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4251)
#endif
#include <libraw/libraw.h>
#ifdef _MSC_VER
#pragma warning(pop)
#endif

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <memory>
#include <numeric>
#include <string_view>

namespace darkroom::imaging {
    namespace {
        static_assert(LIBRAW_VERSION == LIBRAW_MAKE_VERSION(0, 22, 3));
        constexpr std::array captureTags { 0x9003, 0x9291, 0x9011 };
        struct SettingTag {
            int id;
            int type;
            unsigned bytes;
            const char* name;
        };
        enum SettingIndex {
            Exposure,
            Tv,
            Aperture,
            Av,
            FocalLength,
            Sensitivity,
            Type,
            Sos,
            Rei,
            IsoSpeed
        };
        constexpr std::array settingTags { SettingTag { 0x829a, 5, 8, "ExposureTime" },
            SettingTag { 0x9201, 10, 8, "ShutterSpeedValue (APEX)" },
            SettingTag { 0x829d, 5, 8, "FNumber" },
            SettingTag { 0x9202, 5, 8, "ApertureValue (APEX)" },
            SettingTag { 0x920a, 5, 8, "FocalLength" },
            SettingTag { 0x8827, 3, 2, "PhotographicSensitivity" },
            SettingTag { 0x8830, 3, 2, "SensitivityType" },
            SettingTag { 0x8831, 4, 4, "StandardOutputSensitivity" },
            SettingTag { 0x8832, 4, 4, "RecommendedExposureIndex" },
            SettingTag { 0x8833, 4, 4, "ISOSpeed" } };

        struct CaptureText {
            std::array<char, 64> bytes { };
            std::size_t length { };
            bool seen { };

            [[nodiscard]] std::string_view value() const { return { bytes.data(), length }; }
        };

        struct CaptureGroup {
            INT64 base;
            bool firstTiffDirectory { };
            std::array<CaptureText, captureTags.size()> fields;
            bool ambiguous { };
            struct Number {
                std::int64_t numerator { };
                std::int64_t denominator { 1 };
                bool seen { };
                bool ambiguous { };

                [[nodiscard]] bool valid() const { return seen && !ambiguous; }
                [[nodiscard]] double value() const
                {
                    return static_cast<double>(numerator) / static_cast<double>(denominator);
                }
            };
            std::array<Number, settingTags.size()> settings;
        };

        struct CaptureCandidates {
            std::array<CaptureGroup, 8> groups { };
            std::size_t count { };
            bool malformed { };
        };

        struct CallbackCandidates {
            CaptureCandidates time;
            CaptureCandidates settings;
        };

        void collectCapture(void* context, int tag, int type, int count, unsigned int order,
            void* input, INT64 base)
        {
            // LibRaw prefixes the first TIFF directory with 0x100000. Keep it
            // separate from Exif IFD groups and ignore other callback namespaces.
            const bool firstTiffDirectory = (tag & ~0xffff) == 0x100000;
            const int originalTag = firstTiffDirectory ? tag & 0xffff : tag;
            const auto found = std::find(captureTags.begin(), captureTags.end(), originalTag);
            const auto setting = std::find_if(settingTags.begin(), settingTags.end(),
                [originalTag](const auto& item) { return item.id == originalTag; });
            if (found == captureTags.end() && setting == settingTags.end())
                return;
            auto& callback = *static_cast<CallbackCandidates*>(context);
            auto& candidates = setting == settingTags.end() ? callback.time : callback.settings;
            CaptureText text;
            unsigned length = 0;
            if (setting != settingTags.end()) {
                // Older files can repeat a SHORT sensitivity. There is only
                // one normalized value when the repeated readings agree.
                const int limit = originalTag == 0x8827 ? 32 : 1;
                if (type == setting->type && count > 0 && count <= limit
                    && (order == 0x4949 || order == 0x4d4d))
                    length = setting->bytes * static_cast<unsigned>(count);
            }
            else if (type == 2 && count > 0 && static_cast<unsigned>(count) <= text.bytes.size()) {
                length = static_cast<unsigned>(count);
            }
            if (!input || !length) {
                candidates.malformed = true;
                return;
            }
            auto& stream = *static_cast<LibRaw_abstract_datastream*>(input);
            const auto position = stream.tell();
            const auto size = stream.size();
            if (position < 0 || size < position || length > size - position
                || stream.read(text.bytes.data(), 1, length) != static_cast<int>(length)) {
                candidates.malformed = true;
                return;
            }
            const auto end = candidates.groups.begin() + candidates.count;
            auto group = std::find_if(
                candidates.groups.begin(), end, [&](const CaptureGroup& current) {
                    return current.base == base && current.firstTiffDirectory == firstTiffDirectory;
                });
            if (group == end) {
                if (end == candidates.groups.end()) {
                    candidates.malformed = true;
                    return;
                }
                group->base = base;
                group->firstTiffDirectory = firstTiffDirectory;
                ++candidates.count;
            }
            if (setting != settingTags.end()) {
                const auto integer = [&](unsigned offset, unsigned width) -> std::int64_t {
                    std::uint32_t value = 0;
                    for (unsigned i = 0; i < width; ++i) {
                        const auto byte = static_cast<unsigned char>(text.bytes[offset + i]);
                        const auto shift = 8 * (order == 0x4949 ? i : width - 1 - i);
                        value |= static_cast<std::uint32_t>(byte) << shift;
                    }
                    if (type == 10 && value >= 0x80000000u)
                        return static_cast<std::int64_t>(value) - 0x100000000ll;
                    return value;
                };
                auto& number
                    = group->settings[static_cast<std::size_t>(setting - settingTags.begin())];
                const auto numerator = integer(0, type == 3 ? 2 : 4);
                const auto denominator = setting->bytes == 8 ? integer(4, 4) : 1;
                if ((type == 10 ? !denominator : denominator <= 0)
                    || (type != 10 && numerator <= 0 && originalTag != 0x8830
                        && originalTag != 0x9202)) {
                    candidates.malformed = true;
                    return;
                }
                const auto divisor = std::gcd(numerator, denominator);
                const auto sign = denominator < 0 ? -1 : 1;
                const auto n = sign * (numerator / divisor);
                const auto d = sign * (denominator / divisor);
                bool disagreement = number.ambiguous
                    || (number.seen && (number.numerator != n || number.denominator != d));
                for (unsigned offset = setting->bytes; offset < length; offset += setting->bytes)
                    disagreement |= integer(offset, 2) != numerator;
                candidates.malformed |= disagreement;
                number = { n, d, true, disagreement };
                return;
            }
            text.length = length;
            while (text.length && text.bytes[text.length - 1] == '\0')
                --text.length;
            text.seen = true;
            auto& destination
                = group->fields[static_cast<std::size_t>(found - captureTags.begin())];
            if (destination.seen && destination.value() != text.value()) {
                candidates.malformed = true;
                group->ambiguous = true;
                return;
            }
            destination = text;
        }

        MetadataValue settingValue(const CaptureGroup& group, SettingIndex index,
            MetadataField field, std::string value, SensitivityKind kind = SensitivityKind::Legacy)
        {
            return { field, std::move(value),
                { MetadataStandard::Exif, MetadataLocation::Embedded,
                    std::string(group.firstTiffDirectory ? "IFD0:" : "ExifIFD:")
                        + settingTags[index].name },
                false, { }, kind };
        }

        std::string ratioString(const CaptureGroup::Number& value)
        {
            auto numerator = std::to_string(value.numerator);
            if (value.denominator != 1)
                numerator += '/' + std::to_string(value.denominator);
            return numerator;
        }

        std::string decimalString(double value)
        {
            std::array<char, 64> buffer;
            const auto converted = std::to_chars(
                buffer.data(), buffer.data() + buffer.size(), value, std::chars_format::general);
            return { buffer.data(), converted.ptr };
        }

        void addSetting(
            DiscoveredMetadata& result, MetadataValue value, bool corroboratingSensitivity = false)
        {
            const auto prior = std::find_if(result.values.begin(), result.values.end(),
                [&](const auto& item) { return item.field == value.field; });
            if (prior == result.values.end()) {
                result.values.push_back(std::move(value));
                return;
            }
            prior->conflict |= !equivalentMetadata(*prior, value)
                && !(corroboratingSensitivity && prior->value == value.value
                    && (static_cast<int>(prior->sensitivityKind)
                           & static_cast<int>(value.sensitivityKind))
                        == static_cast<int>(value.sensitivityKind));
            if (!(prior->winner == value.winner)
                && std::find(prior->otherOrigins.begin(), prior->otherOrigins.end(), value.winner)
                    == prior->otherOrigins.end())
                prior->otherOrigins.push_back(std::move(value.winner));
        }

        void addQuantity(DiscoveredMetadata& result, const CaptureCandidates& captures,
            MetadataField field, SettingIndex direct, std::optional<SettingIndex> apex,
            bool& malformed)
        {
            // Consider every direct value before any derived value, including
            // when the decoder exposes both an Exif IFD and a TIFF IFD0.
            for (const auto candidateIndex : { std::optional<SettingIndex>(direct), apex }) {
                if (!candidateIndex)
                    break;
                const auto index = *candidateIndex;
                for (std::size_t i = 0; i < captures.count; ++i) {
                    const auto& group = captures.groups[i];
                    const auto& candidate = group.settings[index];
                    if (!candidate.valid())
                        continue;
                    double value = candidate.value();
                    if (index == Tv || index == Av) {
                        // Values outside this exponent bound cannot produce
                        // an accepted duration or f-number.
                        if (std::abs(value) > 64) {
                            malformed = true;
                            continue;
                        }
                        value = std::exp2(index == Tv ? -value : value / 2);
                        const bool plausible = index == Tv ? value >= 1e-9 && value <= 604800
                                                           : value >= 0.1 && value <= 1024;
                        if (!plausible || !std::isfinite(value)) {
                            malformed = true;
                            continue;
                        }
                    }
                    addSetting(result,
                        settingValue(group, index, field,
                            index == direct ? ratioString(candidate) : decimalString(value)));
                }
            }
        }

        void addSensitivity(
            DiscoveredMetadata& result, const CaptureCandidates& captures, bool& malformed)
        {
            constexpr std::array kinds { 0, 1, 2, 4, 3, 5, 6, 7 };
            for (std::size_t i = 0; i < captures.count; ++i) {
                const auto& group = captures.groups[i];
                const auto& type = group.settings[Type];
                const auto& sensitivity = group.settings[Sensitivity];
                if (type.valid() && type.numerator >= static_cast<std::int64_t>(kinds.size()))
                    malformed = true;
                const auto mask
                    = type.valid() && type.numerator < static_cast<std::int64_t>(kinds.size())
                    ? kinds[static_cast<std::size_t>(type.numerator)]
                    : 0;
                const auto publish = [&](SettingIndex tag, int kind) {
                    addSetting(result,
                        settingValue(group, tag, MetadataField::Iso,
                            ratioString(group.settings[tag]), static_cast<SensitivityKind>(kind)),
                        tag != Sensitivity);
                };
                if (sensitivity.valid() && sensitivity.numerator < 65535) {
                    publish(Sensitivity, mask);
                }
                // Exif 3.1 requires a recognized SensitivityType to interpret
                // the saturated SHORT. Explicit LONG tags also stand alone
                // when the SHORT is absent and the type is unspecified.
                if (sensitivity.valid() && !mask)
                    continue;
                for (const auto tag : { IsoSpeed, Rei, Sos }) {
                    const auto bit = 1 << (tag - Sos);
                    const auto& extended = group.settings[tag];
                    if ((mask == 0 || (mask & bit)) && extended.valid()
                        && (!sensitivity.valid() || sensitivity.numerator < 65535
                            || extended.numerator >= 65535))
                        publish(tag, bit);
                }
            }
        }

        template <std::size_t N>
        void addIdentity(DiscoveredMetadata& metadata, MetadataField field, const char (&text)[N],
            const char* property, bool& malformed)
        {
            const std::string value(text, std::find(text, text + N, '\0'));
            if (value.find_first_not_of(" \t\r\n") == std::string::npos)
                return;
            if (!validMetadataUtf8(value)) {
                malformed = true;
                return;
            }
            metadata.values.push_back({ field, value,
                { MetadataStandard::LibRaw, MetadataLocation::Embedded, property }, false, { } });
        }
    }

    DiscoveredMetadata readRawAssetMetadata(void* bytes, std::size_t size)
    try {
        if (!bytes || !size || size > maxRawMetadataBytes
            || LibRaw::versionNumber() != LIBRAW_VERSION)
            return { MetadataStatus::Unsupported, { } };
        CallbackCandidates callback;
        auto decoder = std::make_unique<LibRaw>();
        decoder->set_exifparser_handler(collectCapture, &callback);
        decoder->set_dataerror_handler(nullptr, nullptr);
        decoder->imgdata.rawparams.max_raw_memory_mb = 256;
        const auto code = decoder->open_buffer(bytes, size);
        if (code == LIBRAW_FILE_UNSUPPORTED)
            return { MetadataStatus::Unsupported, { } };
        if (code != LIBRAW_SUCCESS)
            return { MetadataStatus::Malformed, { } };

        DiscoveredMetadata result;
        auto& captures = callback.time;
        const auto& camera = decoder->imgdata.idata;
        addIdentity(result, MetadataField::CameraMake, camera.make, "imgdata.idata.make",
            captures.malformed);
        addIdentity(result, MetadataField::CameraModel, camera.model, "imgdata.idata.model",
            captures.malformed);

        const auto end = captures.groups.begin() + captures.count;
        const auto priority = [](const CaptureGroup& a, const CaptureGroup& b) {
            if (a.firstTiffDirectory != b.firstTiffDirectory)
                return !a.firstTiffDirectory;
            return a.base < b.base;
        };
        std::sort(captures.groups.begin(), end, priority);
        std::optional<MetadataValue> captured;
        for (auto group = captures.groups.begin(); group != end; ++group) {
            if (group->ambiguous || !group->fields[0].seen || !group->fields[0].length)
                continue;
            auto time = normalizeExifCapture(group->fields[0].value(), group->fields[1].value(),
                group->fields[2].value(), captures.malformed);
            if (time.empty())
                continue;
            const MetadataOrigin origin { MetadataStandard::Exif, MetadataLocation::Embedded,
                group->firstTiffDirectory
                    ? "IFD0:DateTimeOriginal/SubSecTimeOriginal/OffsetTimeOriginal"
                    : "ExifIFD:DateTimeOriginal/SubSecTimeOriginal/OffsetTimeOriginal" };
            if (captured) {
                captured->conflict |= captured->value != time;
                auto& others = captured->otherOrigins;
                if (!(origin == captured->winner)
                    && std::find(others.begin(), others.end(), origin) == others.end())
                    others.push_back(origin);
                continue;
            }
            captured
                = MetadataValue { MetadataField::Captured, std::move(time), origin, false, { } };
        }
        if (captured)
            result.values.insert(result.values.begin(), std::move(*captured));
        auto& settings = callback.settings;
        std::sort(settings.groups.begin(), settings.groups.begin() + settings.count, priority);
        addQuantity(
            result, settings, MetadataField::ExposureTime, Exposure, Tv, settings.malformed);
        addQuantity(result, settings, MetadataField::Aperture, Aperture, Av, settings.malformed);
        addQuantity(
            result, settings, MetadataField::FocalLength, FocalLength, { }, settings.malformed);
        addSensitivity(result, settings, settings.malformed);
        result.captureSettingsMalformed = settings.malformed;
        result.status = captures.malformed ? MetadataStatus::Malformed
            : result.values.empty()        ? MetadataStatus::Absent
                                           : MetadataStatus::Ready;
        return result;
    }
    catch (LibRaw_exceptions) {
        return { MetadataStatus::Malformed, { } };
    }
    catch (const std::bad_alloc&) {
        return { MetadataStatus::Unavailable, { } };
    }
}
