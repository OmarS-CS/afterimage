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
#include <memory>
#include <string_view>

namespace darkroom::imaging {
    namespace {
        static_assert(LIBRAW_VERSION == LIBRAW_MAKE_VERSION(0, 22, 3));
        constexpr std::array captureTags { 0x9003, 0x9291, 0x9011 };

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
        };

        struct CaptureCandidates {
            std::array<CaptureGroup, 8> groups { };
            std::size_t count { };
            bool malformed { };
        };

        void collectCapture(
            void* context, int tag, int type, int length, unsigned int, void* input, INT64 base)
        {
            // LibRaw prefixes the first TIFF directory with 0x100000. Keep it
            // separate from Exif IFD groups and ignore other callback namespaces.
            const bool firstTiffDirectory = (tag & ~0xffff) == 0x100000;
            const int originalTag = firstTiffDirectory ? tag & 0xffff : tag;
            const auto found = std::find(captureTags.begin(), captureTags.end(), originalTag);
            if (found == captureTags.end())
                return;
            auto& candidates = *static_cast<CaptureCandidates*>(context);
            CaptureText text;
            if (!input || type != 2 || length <= 0
                || static_cast<std::size_t>(length) > text.bytes.size()) {
                candidates.malformed = true;
                return;
            }
            auto& stream = *static_cast<LibRaw_abstract_datastream*>(input);
            const auto position = stream.tell();
            const auto size = stream.size();
            if (position < 0 || size < position || length > size - position
                || stream.read(text.bytes.data(), 1, static_cast<std::size_t>(length)) != length) {
                candidates.malformed = true;
                return;
            }
            text.length = static_cast<std::size_t>(length);
            while (text.length && text.bytes[text.length - 1] == '\0')
                --text.length;
            text.seen = true;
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
            auto& destination
                = group->fields[static_cast<std::size_t>(found - captureTags.begin())];
            if (destination.seen && destination.value() != text.value()) {
                candidates.malformed = true;
                group->ambiguous = true;
                return;
            }
            destination = text;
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
        CaptureCandidates captures;
        auto decoder = std::make_unique<LibRaw>();
        decoder->set_exifparser_handler(collectCapture, &captures);
        decoder->set_dataerror_handler(nullptr, nullptr);
        decoder->imgdata.rawparams.max_raw_memory_mb = 256;
        const auto code = decoder->open_buffer(bytes, size);
        if (code == LIBRAW_FILE_UNSUPPORTED)
            return { MetadataStatus::Unsupported, { } };
        if (code != LIBRAW_SUCCESS)
            return { MetadataStatus::Malformed, { } };

        DiscoveredMetadata result;
        const auto& camera = decoder->imgdata.idata;
        addIdentity(result, MetadataField::CameraMake, camera.make, "imgdata.idata.make",
            captures.malformed);
        addIdentity(result, MetadataField::CameraModel, camera.model, "imgdata.idata.model",
            captures.malformed);

        const auto end = captures.groups.begin() + captures.count;
        std::sort(captures.groups.begin(), end, [](const CaptureGroup& a, const CaptureGroup& b) {
            if (a.firstTiffDirectory != b.firstTiffDirectory)
                return !a.firstTiffDirectory;
            return a.base < b.base;
        });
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
