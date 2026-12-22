#include "metadata_reader.hpp"
#include "core/metadata_normalization.hpp"
#include "core/metadata_filter.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstring>
#include <numeric>
#include <optional>
#include <string_view>

#define TXMP_STRING_TYPE std::string
#define XMP_INCLUDE_XMPFILES 1
#include <XMP.hpp>
#include <XMP.incl_cpp>
#include <expat.h>
#include "XMPFiles/source/FormatSupport/IPTC_Support.hpp"
#include "XMPFiles/source/FormatSupport/PSIR_Support.hpp"
#include "XMPFiles/source/FormatSupport/TIFF_Support.hpp"
#include "third-party/zuid/interfaces/MD5.h"

namespace afterimage {
    namespace {
        using Field = MetadataField;
        using Standard = MetadataStandard;
        using Text = std::string_view;
        constexpr std::size_t maxFields = 512;
        constexpr std::size_t maxText = 8192;

        bool initializeXmp()
        {
            static const bool initialized
                = SXMPMeta::Initialize() && SXMPFiles::Initialize(kXMPFiles_IgnoreLocalText);
            return initialized;
        }

        bool begins(Text input, Text signature)
        {
            return input.substr(0, signature.size()) == signature;
        }

        unsigned byte(Text input, std::size_t pos)
        {
            return static_cast<unsigned char>(input[pos]);
        }

        std::uint32_t integer(Text data, std::size_t pos, unsigned size, bool little)
        {
            std::uint32_t result = 0;
            for (unsigned i = 0; i < size; ++i) {
                result = (result << 8) | byte(data, pos + (little ? size - i - 1 : i));
            }
            return result;
        }

        std::string legacyIptc(Text text, bool declaredUtf8)
        {
            if (declaredUtf8 || validMetadataUtf8(text))
                return std::string(text);
            std::string result;
            for (std::size_t i = 0; i < text.size(); ++i) {
                const auto c = byte(text, i);
                if (c >= 128) {
                    result.push_back(static_cast<char>(0xc0 | (c >> 6)));
                    result.push_back(static_cast<char>(0x80 | (c & 63)));
                }
                else {
                    result.push_back(static_cast<char>(c));
                }
            }
            return result;
        }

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

        std::optional<double> decimal(Text text)
        {
            if (begins(text, "+"))
                text.remove_prefix(1);
            if (text.empty())
                return { };
            double n = 0;
            const auto result = std::from_chars(
                text.data(), text.data() + text.size(), n, std::chars_format::fixed);
            if (result.ec != std::errc { } || result.ptr != text.data() + text.size()
                || !std::isfinite(n))
                return { };
            return n;
        }

        std::string number(double n)
        {
            std::array<char, 64> out { };
            const auto result = std::to_chars(
                out.data(), out.data() + out.size(), n == 0 ? 0.0 : n, std::chars_format::fixed, 8);
            if (result.ec != std::errc { })
                return { };
            std::string text(out.data(), result.ptr);
            while (!text.empty() && text.back() == '0')
                text.pop_back();
            if (!text.empty() && text.back() == '.')
                text.pop_back();
            return text;
        }

        std::string ratio(std::int64_t n, std::int64_t d)
        {
            if (d <= 0)
                return { };
            const auto gcd = std::gcd(n, d);
            return d / gcd == 1 ? std::to_string(n / gcd)
                                : std::to_string(n / gcd) + '/' + std::to_string(d / gcd);
        }

        std::optional<double> numeric(Text text)
        {
            const auto slash = text.find('/');
            if (slash == Text::npos)
                return decimal(text);
            const auto numerator = decimal(text.substr(0, slash));
            const auto denominator = decimal(text.substr(slash + 1));
            if (!numerator || !denominator || *denominator <= 0)
                return { };
            const auto result = *numerator / *denominator;
            return std::isfinite(result) ? std::optional<double>(result) : std::nullopt;
        }

        int precedence(Field field, Standard standard)
        {
            const bool technical = field <= Field::Flash || field >= Field::Latitude;
            if (technical) {
                return standard == Standard::Exif ? 0 : standard == Standard::Xmp ? 1 : 2;
            }
            return standard == Standard::Xmp ? 0 : standard == Standard::Iptc ? 1 : 2;
        }

        struct Candidates final {
            bool malformed { false };
            std::vector<MetadataValue> values;

            void add(Field field, Standard standard, const char* tag, std::string value)
            {
                if (value.empty())
                    return;
                if (value.size() > maxText || !validMetadataUtf8(value)
                    || values.size() >= maxFields) {
                    malformed = true;
                    return;
                }
                if (value.find_first_not_of(" \t\r\n") == std::string::npos)
                    return;
                values.push_back({ field, std::move(value),
                    { standard, MetadataLocation::Embedded, tag }, false, { } });
            }

            DiscoveredMetadata resolve()
            {
                std::stable_sort(values.begin(), values.end(), [](const auto& a, const auto& b) {
                    if (a.field != b.field)
                        return a.field < b.field;
                    return precedence(a.field, a.winner.standard)
                        < precedence(b.field, b.winner.standard);
                });
                DiscoveredMetadata result;
                for (auto& incoming : values) {
                    const auto keyword = incoming.field == Field::Keyword
                        || incoming.field == Field::HierarchicalKeyword;
                    auto match = std::find_if(
                        result.values.begin(), result.values.end(), [&](const auto& selected) {
                            return selected.field == incoming.field
                                && (!keyword || selected.value == incoming.value);
                        });
                    if (match == result.values.end()) {
                        result.values.push_back(std::move(incoming));
                    }
                    else {
                        if (match->value != incoming.value) {
                            const bool quantity = incoming.field == Field::ExposureTime
                                || incoming.field == Field::Aperture
                                || incoming.field == Field::FocalLength
                                || incoming.field == Field::ExposureCompensation;
                            match->conflict
                                |= !quantity || numeric(match->value) != numeric(incoming.value);
                        }
                        if (!(match->winner == incoming.winner)
                            && std::find(match->otherOrigins.begin(), match->otherOrigins.end(),
                                   incoming.winner)
                                == match->otherOrigins.end()) {
                            match->otherOrigins.push_back(std::move(incoming.winner));
                        }
                    }
                }
                result.status = malformed   ? MetadataStatus::Malformed
                    : result.values.empty() ? MetadataStatus::Absent
                                            : MetadataStatus::Ready;
                return result;
            }
        };

        bool boundedTiff(Text data)
        {
            if (data.size() < 8 || (!begins(data, "II") && !begins(data, "MM")))
                return false;
            const bool little = begins(data, "II");
            if (integer(data, 2, 2, little) != 42)
                return false;
            const auto first = integer(data, 4, 4, little);
            if (first < 8)
                return false;
            std::vector<std::uint32_t> offsets { first };
            for (std::size_t i = 0; i < offsets.size(); ++i) {
                const auto offset = offsets[i];
                if (offsets.size() > 8 || offset < 8 || offset > data.size() - 6)
                    return false;
                const auto count = integer(data, offset, 2, little);
                if (count > 512 || count > (data.size() - offset - 6) / 12)
                    return false;
                const auto push = [&](std::uint32_t child) {
                    if (!child)
                        return true;
                    if (std::find(offsets.begin(), offsets.end(), child) != offsets.end())
                        return false;
                    offsets.push_back(child);
                    return true;
                };
                for (unsigned j = 0; j < count; ++j) {
                    const auto pos = offset + 2 + 12 * j;
                    const auto tag = integer(data, pos, 2, little);
                    const auto type = integer(data, pos + 2, 2, little);
                    const auto elements = integer(data, pos + 4, 4, little);
                    const auto value = integer(data, pos + 8, 4, little);
                    constexpr unsigned sizes[] = { 0, 1, 1, 2, 4, 8, 1, 1, 2, 4, 8, 4, 8, 4 };
                    if (!type || type >= std::size(sizes))
                        continue;
                    const auto bytes = std::uint64_t(elements) * sizes[type];
                    if (bytes > 4 && (value > data.size() || bytes > data.size() - value))
                        return false;
                    if ((tag == 34665 || tag == 34853 || tag == 40965)
                        && (elements != 1 || (type != 4 && type != 13) || !push(value)))
                        return false;
                }
                if (!push(integer(data, offset + 2 + count * 12, 4, little)))
                    return false;
            }
            return true;
        }

        std::string exifText(const TIFF_MemoryReader& tiff, unsigned ifd, unsigned tag)
        {
            XMP_StringPtr text = nullptr;
            XMP_StringLen length = 0;
            if (!tiff.GetTag_ASCII(ifd, tag, &text, &length) || !length)
                return { };
            Text result(text, length);
            while (!result.empty() && result.back() == '\0')
                result.remove_suffix(1);
            return std::string(result);
        }

        void readExif(Text data, Candidates& out)
        {
            if (!boundedTiff(data)) {
                out.malformed = true;
                return;
            }
            TIFF_MemoryReader tiff;
            tiff.ParseMemoryStream(data.data(), static_cast<XMP_Uns32>(data.size()));
            constexpr unsigned primary = kTIFF_PrimaryIFD;
            constexpr unsigned exif = kTIFF_ExifIFD;
            constexpr unsigned gps = kTIFF_GPSInfoIFD;
            struct Tag {
                Field field;
                unsigned ifd, id;
                const char* name;
            };
            constexpr Tag texts[] = { { Field::CameraMake, primary, 271, "Make" },
                { Field::CameraModel, primary, 272, "Model" },
                { Field::LensMake, exif, 42035, "LensMake" },
                { Field::LensModel, exif, 42036, "LensModel" },
                { Field::Caption, primary, 270, "ImageDescription" },
                { Field::Creator, primary, 315, "Artist" },
                { Field::Copyright, primary, 33432, "Copyright" } };
            for (const auto& tag : texts)
                out.add(tag.field, Standard::Exif, tag.name, exifText(tiff, tag.ifd, tag.id));
            auto time = exifText(tiff, exif, 36867);
            if (!time.empty()) {
                out.add(Field::Captured, Standard::Exif,
                    "DateTimeOriginal/SubSecTimeOriginal/OffsetTimeOriginal",
                    normalizeExifCapture(time, exifText(tiff, exif, 37521),
                        exifText(tiff, exif, 36881), out.malformed));
            }
            constexpr Tag ratios[] = { { Field::ExposureTime, exif, 33434, "ExposureTime" },
                { Field::Aperture, exif, 33437, "FNumber" },
                { Field::FocalLength, exif, 37386, "FocalLength" },
                { Field::ExposureCompensation, exif, 37380, "ExposureBiasValue" } };
            for (const auto& tag : ratios) {
                TIFF_Manager::Rational u { };
                TIFF_Manager::SRational s { };
                std::string value;
                if (tiff.GetTag_Rational(tag.ifd, tag.id, &u))
                    value = ratio(u.num, u.denom);
                else if (tiff.GetTag_SRational(tag.ifd, tag.id, &s))
                    value = ratio(s.num, s.denom);
                else
                    continue;
                const auto parsed = numeric(value);
                if (!parsed || (tag.field != Field::ExposureCompensation && *parsed <= 0)) {
                    out.malformed = true;
                    continue;
                }
                out.add(tag.field, Standard::Exif, tag.name, std::move(value));
            }
            XMP_Uns32 n = 0;
            if (tiff.GetTag_Integer(exif, 34855, &n) && n && n != 65535)
                out.add(Field::Iso, Standard::Exif, "PhotographicSensitivity", std::to_string(n));
            else if (tiff.GetTag_Integer(exif, 34867, &n) && n)
                out.add(Field::Iso, Standard::Exif, "ISOSpeed", std::to_string(n));
            if (tiff.GetTag_Integer(exif, 37385, &n))
                out.add(Field::Flash, Standard::Exif, "Flash", (n & 1) ? "1" : "0");
            for (const auto tag : { 2u, 4u, 6u }) {
                TIFF_Manager::TagInfo info;
                if (!tiff.GetTag(gps, tag, &info))
                    continue;
                const auto field = tag == 2 ? Field::Latitude
                    : tag == 4              ? Field::Longitude
                                            : Field::Altitude;
                const auto name = tag == 2 ? "GPSLatitude/GPSLatitudeRef"
                    : tag == 4             ? "GPSLongitude/GPSLongitudeRef"
                                           : "GPSAltitude/GPSAltitudeRef";
                if (info.type != 5 || info.count != (tag == 6 ? 1u : 3u)
                    || info.dataLen != info.count * 8) {
                    out.malformed = true;
                    continue;
                }
                const Text raw(static_cast<const char*>(info.dataPtr), info.dataLen);
                double value = 0;
                bool good = true;
                const auto little = tiff.IsLittleEndian();
                for (unsigned i = 0; i < info.count; ++i) {
                    auto denominator = integer(raw, 8 * i + 4, 4, little);
                    if (!denominator) {
                        good = false;
                        break;
                    }
                    const auto part = double(integer(raw, 8 * i, 4, little)) / denominator;
                    if (i && part >= 60)
                        good = false;
                    value += part / (i == 0 ? 1 : i == 1 ? 60 : 3600);
                }
                if (tag == 6) {
                    XMP_Uns8 ref = 0;
                    if (tiff.GetTag_Byte(gps, 5, &ref) && ref > 1)
                        good = false;
                    if (ref == 1)
                        value = -value;
                }
                else {
                    const auto ref = exifText(tiff, gps, tag - 1);
                    good &= tag == 2 ? (ref == "N" || ref == "S") && value <= 90
                                     : (ref == "E" || ref == "W") && value <= 180;
                    if (ref == "S" || ref == "W")
                        value = -value;
                }
                if (good)
                    out.add(field, Standard::Exif, name, number(value));
                else
                    out.malformed = true;
            }
        }

        bool boundedIptc(Text data)
        {
            for (std::size_t pos = 0, count = 0; pos < data.size();) {
                if (++count > 4096 || data.size() - pos < 5 || byte(data, pos) != 0x1c)
                    return false;
                auto length = integer(data, pos + 3, 2, false);
                pos += 5;
                if (length & 0x8000) {
                    const auto n = length & 0x7fff;
                    if (!n || n > 4 || n > data.size() - pos)
                        return false;
                    length = integer(data, pos, n, false);
                    pos += n;
                }
                if (length > data.size() - pos)
                    return false;
                pos += length;
            }
            return true;
        }

        bool boundedPhotoshopResources(Text data)
        {
            for (std::size_t pos = 0; pos < data.size();) {
                if (data.size() - pos < 12 || !begins(data.substr(pos), "8BIM"))
                    return false;
                const auto nameBytes = 1 + byte(data, pos + 6);
                pos += 6 + nameBytes + (nameBytes % 2);
                if (pos > data.size() || data.size() - pos < 4)
                    return false;
                const auto length = integer(data, pos, 4, false);
                pos += 4;
                const auto padded = std::uint64_t(length) + (length % 2);
                if (padded > data.size() - pos)
                    return false;
                pos += static_cast<std::size_t>(padded);
            }
            return true;
        }

        void readIptc(Text data, Candidates& out)
        {
            if (!boundedPhotoshopResources(data)) {
                out.malformed = true;
                return;
            }
            PSIR_MemoryReader psir;
            psir.ParseMemoryResources(data.data(), static_cast<XMP_Uns32>(data.size()));
            PSIR_Manager::ImgRsrcInfo info;
            if (!psir.GetImgRsrc(kPSIR_IPTC, &info))
                return;
            if (!boundedIptc(Text(reinterpret_cast<const char*>(info.dataPtr), info.dataLen))) {
                out.malformed = true;
                return;
            }
            IPTC_Reader iptc;
            iptc.ParseMemoryDataSets(info.dataPtr, info.dataLen);
            const auto read = [&](unsigned tag) {
                IPTC_Manager::DataSetInfo field;
                return iptc.GetDataSet(tag, &field)
                    ? legacyIptc(Text(reinterpret_cast<const char*>(field.dataPtr), field.dataLen),
                          iptc.UsingUTF8())
                    : std::string { };
            };
            out.add(Field::Title, Standard::Iptc, "2:5", read(5));
            out.add(Field::Creator, Standard::Iptc, "2:80", read(80));
            out.add(Field::Copyright, Standard::Iptc, "2:116", read(116));
            out.add(Field::Caption, Standard::Iptc, "2:120", read(120));
            IPTC_Manager::DataSetInfo keyword;
            for (unsigned i = 0; i < maxFields && iptc.GetDataSet(25, &keyword, i); ++i) {
                out.add(Field::Keyword, Standard::Iptc, "2:25",
                    legacyIptc(
                        Text(reinterpret_cast<const char*>(keyword.dataPtr), keyword.dataLen),
                        iptc.UsingUTF8()));
            }
            const auto date = read(55);
            const auto time = read(60);
            if (date.size() == 8 && (time.empty() || time.size() == 6 || time.size() == 11)) {
                auto wall = date.substr(0, 4) + '-' + date.substr(4, 2) + '-' + date.substr(6, 2);
                auto offset = std::string { };
                if (!time.empty())
                    wall += 'T' + time.substr(0, 2) + ':' + time.substr(2, 2) + ':'
                        + time.substr(4, 2);
                if (time.size() == 11)
                    offset = time.substr(6, 3) + ':' + time.substr(9, 2);
                out.add(Field::Captured, Standard::Iptc, "2:55/2:60",
                    normalizeCaptureTime(wall, { }, offset, out.malformed));
            }
            else if (!date.empty() || !time.empty()) {
                out.malformed = true;
            }
        }

        bool boundedXml(Text data, bool sidecar = false)
        {
            struct Context {
                XML_Parser parser;
                unsigned depth { };
                unsigned elements { };
                bool rdf { };
            };
            const std::unique_ptr<std::remove_pointer_t<XML_Parser>, decltype(&XML_ParserFree)>
                parser(sidecar ? XML_ParserCreateNS(nullptr, '\x1f') : XML_ParserCreate(nullptr),
                    XML_ParserFree);
            if (!parser)
                return false;
            Context context { parser.get() };
            XML_SetUserData(parser.get(), &context);
            XML_SetElementHandler(
                parser.get(),
                [](void* user, const XML_Char* name, const XML_Char**) {
                    auto& ctx = *static_cast<Context*>(user);
                    ctx.rdf |= Text(name) == "http://www.w3.org/1999/02/22-rdf-syntax-ns#\x1f" "RDF";
                    if (++ctx.depth > 32 || ++ctx.elements > 4096)
                        XML_StopParser(ctx.parser, XML_FALSE);
                },
                [](void* user, const XML_Char*) { --static_cast<Context*>(user)->depth; });
            XML_SetStartDoctypeDeclHandler(parser.get(),
                [](void* user, const XML_Char*, const XML_Char*, const XML_Char*, int) {
                    XML_StopParser(static_cast<Context*>(user)->parser, XML_FALSE);
                });
            if (sidecar) {
                XML_SetXmlDeclHandler(parser.get(),
                    [](void* user, const XML_Char*, const XML_Char* encoding, int) {
                        if (!encoding)
                            return;
                        const Text name(encoding);
                        const auto matches = [&](Text expected) {
                            return std::equal(name.begin(), name.end(), expected.begin(),
                                expected.end(), [](char a, char b) {
                                    if (a >= 'a' && a <= 'z')
                                        a = static_cast<char>(a - 'a' + 'A');
                                    return a == b;
                                });
                        };
                        if (!matches("UTF-8") && !matches("UTF-16")
                            && !matches("UTF-16LE") && !matches("UTF-16BE"))
                            XML_StopParser(static_cast<Context*>(user)->parser, XML_FALSE);
                    });
            }
            return XML_Parse(parser.get(), data.data(), static_cast<int>(data.size()), XML_TRUE)
                == XML_STATUS_OK && (!sidecar || context.rdf);
        }

        std::string sidecarUtf16(Text utf8)
        {
            // The pinned Toolkit's UTF-8 repair path rewrites valid short
            // hexadecimal character references. Its UTF-16 path parses them as authored.
            if (begins(utf8, "\xef\xbb\xbf"))
                utf8.remove_prefix(3);
            if (begins(utf8, "<?xml") && utf8.size() > 5
                && Text(" \t\r\n").find(utf8[5]) != Text::npos)
                utf8.remove_prefix(utf8.find("?>") + 2); // Validated by Expat.
            std::string xml("\xff\xfe", 2);
            xml.reserve(2 + utf8.size() * 2);
            const auto append = [&](std::uint32_t unit) {
                xml.push_back(static_cast<char>(unit & 0xff));
                xml.push_back(static_cast<char>(unit >> 8));
            };
            for (std::size_t i = 0; i < utf8.size();) {
                const auto first = byte(utf8, i++);
                std::uint32_t point = first;
                if (first >= 0x80) {
                    const unsigned count = first < 0xe0 ? 1 : first < 0xf0 ? 2 : 3;
                    point = first & (0x7f >> (count + 1));
                    for (unsigned j = 0; j < count; ++j)
                        point = (point << 6) | (byte(utf8, i++) & 0x3f);
                }
                if (point > 0xffff) {
                    point -= 0x10000;
                    append(0xd800 + (point >> 10));
                    point = 0xdc00 + (point & 0x3ff);
                }
                append(point);
            }
            return xml;
        }

        void xmpTime(Text value, const char* tag, Candidates& out)
        {
            if (value.empty())
                return;
            const auto wall = value.substr(0, value.size() >= 19 ? 19 : value.size());
            auto rest = value.substr(wall.size());
            Text fraction;
            if (begins(rest, ".")) {
                rest.remove_prefix(1);
                const auto end = rest.find_first_of("+-Z");
                fraction = rest.substr(0, end);
                rest.remove_prefix(fraction.size());
                if (fraction.empty())
                    out.malformed = true;
            }
            out.add(Field::Captured, Standard::Xmp, tag,
                normalizeCaptureTime(wall, fraction, rest, out.malformed));
        }

        std::string xmpCoordinate(Text text, bool latitude)
        {
            if (text.empty())
                return { };
            const auto direction = text.back();
            if ((latitude && direction != 'N' && direction != 'S')
                || (!latitude && direction != 'E' && direction != 'W'))
                return { };
            text.remove_suffix(1);
            const auto comma = text.find(',');
            if (comma == Text::npos)
                return { };
            const auto degrees = whole(text.substr(0, comma));
            auto remainder = text.substr(comma + 1);
            const auto next = remainder.find(',');
            const auto minutes = decimal(remainder.substr(0, next));
            const auto seconds = next == Text::npos ? std::optional<double>(0)
                                                    : decimal(remainder.substr(next + 1));
            if (!degrees || *degrees < 0 || !minutes || *minutes < 0 || *minutes >= 60 || !seconds
                || *seconds < 0 || *seconds >= 60)
                return { };
            auto value = *degrees + *minutes / 60 + *seconds / 3600;
            if (value > (latitude ? 90 : 180))
                return { };
            if (direction == 'W' || direction == 'S')
                value = -value;
            return number(value);
        }

        struct XmpChunk final {
            Text digest;
            std::uint32_t length;
            std::uint32_t offset;
            Text content;
        };

        std::string extendedXmp(Text digest, const std::vector<XmpChunk>& all)
        {
            if (digest.size() != 32 || digest.find_first_not_of("0123456789ABCDEF") != Text::npos)
                return { };
            std::vector<XmpChunk> chunks;
            for (const auto& chunk : all) {
                if (chunk.digest == digest)
                    chunks.push_back(chunk);
            }
            if (chunks.empty() || chunks.front().length > maxMetadataHeaderBytes)
                return { };
            std::sort(chunks.begin(), chunks.end(),
                [](const XmpChunk& a, const XmpChunk& b) { return a.offset < b.offset; });
            const auto total = chunks.front().length;
            std::string packet;
            for (const auto& chunk : chunks) {
                if (chunk.length != total || chunk.offset != packet.size() || chunk.content.empty()
                    || chunk.content.size() > total - packet.size())
                    return { };
                packet.append(chunk.content);
            }
            if (packet.size() != total)
                return { };
            // Adobe Extended XMP uses the RSA Data Security, Inc.
            // MD5 Message-Digest Algorithm for its packet digest.
            MD5_CTX context;
            std::array<XMP_Uns8, 16> hash { };
            MD5Init(&context);
            MD5Update(&context, reinterpret_cast<XMP_Uns8*>(packet.data()), total);
            MD5Final(hash.data(), &context);
            constexpr Text hex = "0123456789ABCDEF";
            for (std::size_t i = 0; i < hash.size(); ++i) {
                if (digest[2 * i] != hex[hash[i] >> 4] || digest[2 * i + 1] != hex[hash[i] & 15])
                    return { };
            }
            return packet;
        }

        void readXmp(Text data, const std::vector<XmpChunk>& chunks, Candidates& out)
        {
            if (!boundedXml(data)) {
                out.malformed = true;
                return;
            }
            SXMPMeta xmp;
            xmp.ParseFromBuffer(data.data(), static_cast<XMP_StringLen>(data.size()));
            std::string digest;
            if (xmp.GetProperty(kXMP_NS_XMP_Note, "HasExtendedXMP", &digest, nullptr)) {
                const auto packet = extendedXmp(digest, chunks);
                if (packet.empty() || !boundedXml(packet)) {
                    out.malformed = true;
                }
                else {
                    try {
                        SXMPMeta extension;
                        extension.ParseFromBuffer(
                            packet.data(), static_cast<XMP_StringLen>(packet.size()));
                        SXMPUtils::MergeFromJPEG(&xmp, extension);
                    }
                    catch (const XMP_Error&) {
                        out.malformed = true;
                    }
                }
            }
            const auto checkedRead = [&](auto read) {
                try {
                    return read();
                }
                catch (const XMP_Error&) {
                    out.malformed = true;
                    return false;
                }
            };
            const auto get = [&](const char* ns, const char* prop) {
                std::string value;
                XMP_OptionBits options = 0;
                if (!checkedRead([&] { return xmp.GetProperty(ns, prop, &value, &options); }))
                    return std::string { };
                if (!XMP_PropIsSimple(options)) {
                    out.malformed = true;
                    return std::string { };
                }
                return value;
            };
            for (const auto* prop : { "title", "description", "rights" }) {
                std::string lang, value;
                if (checkedRead([&] {
                        return xmp.GetLocalizedText(
                            kXMP_NS_DC, prop, "", "x-default", &lang, &value, nullptr);
                    })) {
                    const auto field = std::strcmp(prop, "title") == 0 ? Field::Title
                        : std::strcmp(prop, "rights") == 0             ? Field::Copyright
                                                                       : Field::Caption;
                    const auto tag = field == Field::Title ? "dc:title"
                        : field == Field::Copyright        ? "dc:rights"
                                                           : "dc:description";
                    out.add(field, Standard::Xmp, tag, std::move(value));
                }
            }
            std::string creator;
            if (checkedRead(
                    [&] { return xmp.GetArrayItem(kXMP_NS_DC, "creator", 1, &creator, nullptr); }))
                out.add(Field::Creator, Standard::Xmp, "dc:creator", std::move(creator));
            const auto keywords = [&](const char* ns, const char* prop, const char* tag,
                                      Field field) {
                XMP_Index count = 0;
                if (!checkedRead([&] {
                        count = xmp.CountArrayItems(ns, prop);
                        return true;
                    }))
                    return;
                if (count > static_cast<XMP_Index>(maxFields))
                    out.malformed = true;
                for (XMP_Index i = 1; i <= count && i <= static_cast<XMP_Index>(maxFields); ++i) {
                    std::string value;
                    if (checkedRead([&] { return xmp.GetArrayItem(ns, prop, i, &value, nullptr); }))
                        out.add(field, Standard::Xmp, tag, std::move(value));
                }
            };
            keywords(kXMP_NS_DC, "subject", "dc:subject", Field::Keyword);
            constexpr auto lr = "http://ns.adobe.com/lightroom/1.0/";
            keywords(
                lr, "hierarchicalSubject", "lr:hierarchicalSubject", Field::HierarchicalKeyword);
            xmpTime(get(kXMP_NS_EXIF, "DateTimeOriginal"), "exif:DateTimeOriginal", out);
            xmpTime(get(kXMP_NS_Photoshop, "DateCreated"), "photoshop:DateCreated", out);
            out.add(Field::CameraMake, Standard::Xmp, "tiff:Make", get(kXMP_NS_TIFF, "Make"));
            out.add(Field::CameraModel, Standard::Xmp, "tiff:Model", get(kXMP_NS_TIFF, "Model"));
            out.add(
                Field::LensMake, Standard::Xmp, "exifEX:LensMake", get(kXMP_NS_ExifEX, "LensMake"));
            out.add(Field::LensModel, Standard::Xmp, "exifEX:LensModel",
                get(kXMP_NS_ExifEX, "LensModel"));
            out.add(Field::LensModel, Standard::Xmp, "aux:Lens",
                get("http://ns.adobe.com/exif/1.0/aux/", "Lens"));
            struct Numeric {
                Field field;
                const char* property;
                const char* tag;
            };
            constexpr Numeric technical[] = { { Field::ExposureTime, "ExposureTime",
                                                  "exif:ExposureTime" },
                { Field::Aperture, "FNumber", "exif:FNumber" },
                { Field::FocalLength, "FocalLength", "exif:FocalLength" },
                { Field::ExposureCompensation, "ExposureBiasValue", "exif:ExposureBiasValue" },
                { Field::Altitude, "GPSAltitude", "exif:GPSAltitude" } };
            for (const auto& item : technical) {
                const auto value = get(kXMP_NS_EXIF, item.property);
                if (value.empty())
                    continue;
                const auto parsed = numeric(value);
                if (!parsed
                    || (item.field != Field::ExposureCompensation && *parsed <= 0
                        && (item.field != Field::Altitude || *parsed != 0))) {
                    out.malformed = true;
                    continue;
                }
                const auto slash = value.find('/');
                std::string normalized;
                if (item.field == Field::Altitude) {
                    const auto ref = get(kXMP_NS_EXIF, "GPSAltitudeRef");
                    if (ref.empty() || ref == "0" || ref == "1")
                        normalized = number(ref == "1" ? -*parsed : *parsed);
                }
                else if (slash != std::string::npos) {
                    const auto n = whole(Text(value).substr(0, slash));
                    const auto d = whole(Text(value).substr(slash + 1));
                    if (n && d && *d > 0)
                        normalized = ratio(*n, *d);
                }
                else {
                    normalized = number(*parsed);
                }
                if (normalized.empty())
                    out.malformed = true;
                out.add(item.field, Standard::Xmp, item.tag, std::move(normalized));
            }
            std::string iso;
            if (checkedRead([&] {
                    return xmp.GetArrayItem(kXMP_NS_EXIF, "ISOSpeedRatings", 1, &iso, nullptr);
                })) {
                if (const auto n = whole(iso); n && *n > 0)
                    out.add(Field::Iso, Standard::Xmp, "exif:ISOSpeedRatings", std::to_string(*n));
                else
                    out.malformed = true;
            }
            std::string fired;
            if (checkedRead([&] {
                    return xmp.GetStructField(
                        kXMP_NS_EXIF, "Flash", kXMP_NS_EXIF, "Fired", &fired, nullptr);
                })) {
                if (fired == "True" || fired == "true" || fired == "1")
                    out.add(Field::Flash, Standard::Xmp, "exif:Flash/exif:Fired", "1");
                else if (fired == "False" || fired == "false" || fired == "0")
                    out.add(Field::Flash, Standard::Xmp, "exif:Flash/exif:Fired", "0");
                else
                    out.malformed = true;
            }
            for (const bool latitude : { true, false }) {
                const auto value = get(kXMP_NS_EXIF, latitude ? "GPSLatitude" : "GPSLongitude");
                if (value.empty())
                    continue;
                const auto normalized = xmpCoordinate(value, latitude);
                if (normalized.empty())
                    out.malformed = true;
                out.add(latitude ? Field::Latitude : Field::Longitude, Standard::Xmp,
                    latitude ? "exif:GPSLatitude" : "exif:GPSLongitude", normalized);
            }
            const auto rating = get(kXMP_NS_XMP, "Rating");
            if (!rating.empty()) {
                const auto n = decimal(rating);
                if (n && (*n == -1 || (*n >= 0 && *n <= 5)))
                    out.add(Field::Rating, Standard::Xmp, "xmp:Rating", number(*n));
                else
                    out.malformed = true;
            }
            out.add(Field::Label, Standard::Xmp, "xmp:Label", get(kXMP_NS_XMP, "Label"));
        }

        class JpegReader final : public MetadataReader {
        public:
            DiscoveredMetadata read(const void* data, std::size_t size) const override
            {
                if (!initializeXmp() || !data || size > maxMetadataHeaderBytes)
                    return { MetadataStatus::Malformed, { } };
                const Text input(static_cast<const char*>(data), size);
                if (!begins(input, Text("\xff\xd8", 2)))
                    return { MetadataStatus::Unsupported, { } };
                Candidates result;
                std::optional<Text> packet;
                std::vector<XmpChunk> extended;
                bool scanReached = false;
                for (std::size_t pos = 2, segments = 0; pos < input.size();) {
                    if (++segments > 4096 || byte(input, pos++) != 0xff) {
                        result.malformed = true;
                        break;
                    }
                    while (pos < input.size() && byte(input, pos) == 0xff)
                        ++pos;
                    if (pos == input.size()) {
                        result.malformed = true;
                        break;
                    }
                    const auto marker = byte(input, pos++);
                    if (marker == 0xda || marker == 0xd9) {
                        scanReached = true;
                        break;
                    }
                    if (marker == 1 || (marker >= 0xd0 && marker <= 0xd7))
                        continue;
                    if (input.size() - pos < 2) {
                        result.malformed = true;
                        break;
                    }
                    const auto length = integer(input, pos, 2, false);
                    if (length < 2 || length > input.size() - pos) {
                        result.malformed = true;
                        break;
                    }
                    const auto payload = input.substr(pos + 2, length - 2);
                    pos += length;
                    constexpr Text exif("Exif\0\0", 6);
                    static constexpr char xmpSignature[] = "http://ns.adobe.com/xap/1.0/";
                    constexpr Text xmp(xmpSignature, sizeof(xmpSignature));
                    static constexpr char extensionSignature[] = "http://ns.adobe.com/xmp/extension/";
                    constexpr Text extension(extensionSignature, sizeof(extensionSignature));
                    constexpr Text iptc("Photoshop 3.0\0", 14);
                    try {
                        if (marker == 0xe1 && begins(payload, exif))
                            readExif(payload.substr(exif.size()), result);
                        else if (marker == 0xe1 && begins(payload, xmp)) {
                            if (packet)
                                result.malformed = true;
                            else
                                packet = payload.substr(xmp.size());
                        }
                        else if (marker == 0xe1 && begins(payload, extension)) {
                            const auto chunk = payload.substr(extension.size());
                            if (chunk.size() <= 40)
                                result.malformed = true;
                            else
                                extended.push_back(
                                    { chunk.substr(0, 32), integer(chunk, 32, 4, false),
                                        integer(chunk, 36, 4, false), chunk.substr(40) });
                        }
                        else if (marker == 0xed && begins(payload, iptc))
                            readIptc(payload.substr(iptc.size()), result);
                    }
                    catch (const XMP_Error&) {
                        result.malformed = true;
                    }
                }
                if (packet) {
                    try {
                        readXmp(*packet, extended, result);
                    }
                    catch (const XMP_Error&) {
                        result.malformed = true;
                    }
                }
                result.malformed |= !scanReached;
                return result.resolve();
            }
        };
    }

    std::unique_ptr<MetadataReader> jpegMetadataReader() { return std::make_unique<JpegReader>(); }

    SidecarMetadata readXmpSidecar(Text packet)
    try {
        if (packet.empty() || packet.size() > maxMetadataHeaderBytes || !initializeXmp()
            || !boundedXml(packet, true))
            return { SidecarStatus::Malformed, { } };
        const auto utf16 = validMetadataUtf8(packet) ? sidecarUtf16(packet) : std::string { };
        if (!utf16.empty())
            packet = utf16;
        SXMPMeta xmp;
        xmp.ParseFromBuffer(packet.data(), static_cast<XMP_StringLen>(packet.size()));
        struct Property {
            Field field;
            const char* ns;
            const char* name;
            const char* tag;
        };
        const std::array properties { Property { Field::Title, kXMP_NS_DC, "title", "dc:title" },
            Property { Field::Caption, kXMP_NS_DC, "description", "dc:description" },
            Property { Field::Creator, kXMP_NS_DC, "creator", "dc:creator" },
            Property { Field::Copyright, kXMP_NS_DC, "rights", "dc:rights" },
            Property { Field::Rating, kXMP_NS_XMP, "Rating", "xmp:Rating" },
            Property { Field::Label, kXMP_NS_XMP, "Label", "xmp:Label" },
            Property { Field::Keyword, kXMP_NS_DC, "subject", "dc:subject" } };
        SidecarMetadata result;
        for (const auto& property : properties) {
            std::string text;
            XMP_OptionBits options = 0;
            if (!xmp.GetProperty(property.ns, property.name, &text, &options))
                continue;
            const bool scalar = property.field == Field::Rating || property.field == Field::Label;
            const bool keywords = property.field == Field::Keyword;
            const bool localized = !scalar && !keywords && property.field != Field::Creator;
            if ((scalar && !XMP_PropIsSimple(options)) || (!scalar && !XMP_PropIsArray(options)))
                return { SidecarStatus::Malformed, { } };
            const auto count = scalar ? 0 : xmp.CountArrayItems(property.ns, property.name);
            if (count < 0 || count > static_cast<XMP_Index>(maxFields))
                return { SidecarStatus::Malformed, { } };
            std::vector<std::string> values;
            if (keywords) {
                std::vector<std::string> keys;
                for (XMP_Index i = 1; i <= count; ++i) {
                    if (!xmp.GetArrayItem(property.ns, property.name, i, &text, &options)
                        || !XMP_PropIsSimple(options) || text.size() > maxText)
                        return { SidecarStatus::Malformed, { } };
                    if (text.find_first_not_of(" \t\r\n") == std::string::npos)
                        continue;
                    auto key = metadataTextKeyV1(text);
                    if (!key)
                        return { SidecarStatus::Malformed, { } };
                    if (std::find(keys.begin(), keys.end(), *key) == keys.end()) {
                        keys.push_back(std::move(*key));
                        values.push_back(std::move(text));
                    }
                }
            }
            else {
                if (!scalar)
                    text.clear();
                if (count && localized) {
                    std::string language;
                    if (!xmp.GetLocalizedText(
                            property.ns, property.name, "", "x-default", &language, &text, nullptr))
                        return { SidecarStatus::Malformed, { } };
                }
                else if (count
                    && (!xmp.GetArrayItem(property.ns, property.name, 1, &text, &options)
                        || !XMP_PropIsSimple(options))) {
                    return { SidecarStatus::Malformed, { } };
                }
                if (property.field == Field::Rating && !text.empty()) {
                    const auto parsed = decimal(text);
                    if (!parsed || (*parsed != -1 && (*parsed < 0 || *parsed > 5)))
                        return { SidecarStatus::Malformed, { } };
                    text = number(*parsed);
                }
                values.push_back(std::move(text));
            }
            if (values.empty())
                values.emplace_back();
            for (auto& value : values) {
                if (value.size() > maxText || !validMetadataUtf8(value)
                    || result.values.size() >= maxFields)
                    return { SidecarStatus::Malformed, { } };
                result.values.push_back({ property.field, std::move(value),
                    { Standard::Xmp, MetadataLocation::Sidecar, property.tag }, false, { } });
            }
        }
        return result;
    }
    catch (const XMP_Error&) {
        return { SidecarStatus::Malformed, { } };
    }
    catch (const std::bad_alloc&) {
        return { SidecarStatus::Unavailable, { } };
    }
}
