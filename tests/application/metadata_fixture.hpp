#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace afterimage::test {
    inline std::string integerBytes(std::uint32_t value, unsigned count, bool little = true)
    {
        std::string bytes;
        for (unsigned index = 0; index < count; ++index) {
            bytes += static_cast<char>(value >> (8 * (little ? index : count - index - 1)));
        }
        return bytes;
    }

    inline std::string jpegSegment(unsigned marker, std::string payload)
    {
        return std::string(1, '\xff') + static_cast<char>(marker)
            + integerBytes(static_cast<std::uint32_t>(payload.size() + 2), 2, false) + payload;
    }

    inline std::string xmpPacket(std::string_view properties)
    {
        return std::string(R"xml(<x:xmpmeta xmlns:x="adobe:ns:meta/">
            <rdf:RDF xmlns:rdf="http://www.w3.org/1999/02/22-rdf-syntax-ns#">
            <rdf:Description rdf:about="" xmlns:dc="http://purl.org/dc/elements/1.1/"
              xmlns:xmp="http://ns.adobe.com/xap/1.0/" xmlns:exif="http://ns.adobe.com/exif/1.0/"
              xmlns:tiff="http://ns.adobe.com/tiff/1.0/" xmlns:lr="http://ns.adobe.com/lightroom/1.0/">)xml")
            + std::string(properties) + "</rdf:Description></rdf:RDF></x:xmpmeta>";
    }

    inline std::string metadataXmp(std::string_view properties)
    {
        return jpegSegment(
            0xe1, std::string("http://ns.adobe.com/xap/1.0/") + '\0' + xmpPacket(properties));
    }

    inline std::string metadataIptc(std::string datasets)
    {
        auto resource = std::string("8BIM") + integerBytes(0x0404, 2, false) + std::string(2, '\0')
            + integerBytes(static_cast<std::uint32_t>(datasets.size()), 4, false) + datasets;
        if (datasets.size() % 2)
            resource += '\0';
        return jpegSegment(0xed, std::string("Photoshop 3.0") + '\0' + resource);
    }

    inline std::string iptcDataset(unsigned field, const std::string& value)
    {
        return std::string("\x1c\x02", 2) + static_cast<char>(field)
            + integerBytes(static_cast<std::uint32_t>(value.size()), 2, false) + value;
    }

    inline std::string metadataExif(
        std::string offset = "+05:45", std::uint32_t shutterDenominator = 250)
    {
        struct Tag {
            unsigned id, type, count;
            std::string data;
        };
        const auto ascii = [](unsigned id, std::string value) -> Tag {
            value += '\0';
            return { id, 2, static_cast<unsigned>(value.size()), std::move(value) };
        };
        const auto longTag = [](unsigned id, unsigned value) -> Tag {
            return { id, 4, 1, integerBytes(value, 4) };
        };
        const auto rational = [](unsigned id, int n, std::uint32_t d) -> Tag {
            return { id, n < 0 ? 10u : 5u, 1,
                integerBytes(static_cast<std::uint32_t>(n), 4) + integerBytes(d, 4) };
        };
        const auto write = [](std::string& bytes, unsigned pos, const std::string& value) {
            bytes.replace(pos, value.size(), value);
        };
        std::string data(512, '\0');
        write(data, 0, std::string("II") + integerBytes(42, 2) + integerBytes(8, 4));
        const auto ifd = [&](unsigned pos, const std::vector<Tag>& tags) {
            write(data, pos, integerBytes(static_cast<unsigned>(tags.size()), 2));
            pos += 2;
            for (const auto& tag : tags) {
                write(data, pos,
                    integerBytes(tag.id, 2) + integerBytes(tag.type, 2)
                        + integerBytes(tag.count, 4));
                if (tag.data.size() > 4) {
                    write(data, pos + 8, integerBytes(static_cast<unsigned>(data.size()), 4));
                    data += tag.data;
                }
                else {
                    write(data, pos + 8, tag.data);
                }
                pos += 12;
            }
        };
        ifd(8,
            { ascii(270, "EXIF caption"), ascii(271, "Nikon"), ascii(272, "D40"),
                ascii(315, "EXIF artist"), ascii(33432, "EXIF copyright"), longTag(34665, 100),
                longTag(34853, 300) });
        ifd(100,
            { rational(33434, 1, shutterDenominator), rational(33437, 28, 10),
                { 34855, 3, 1, integerBytes(400, 2) }, ascii(36867, "2026:11:27 14:32:17"),
                ascii(36881, std::move(offset)), rational(37380, -1, 3),
                { 37385, 3, 1, integerBytes(1, 2) }, rational(37386, 50, 1), ascii(37521, "0120"),
                ascii(42035, "Nikon"), ascii(42036, "50 mm prime") });
        const auto coordinate = [&](unsigned id, unsigned degree, unsigned minute) -> Tag {
            return { id, 5, 3,
                rational(id, degree, 1).data + rational(id, minute, 1).data
                    + rational(id, 0, 1).data };
        };
        ifd(300,
            { ascii(1, "N"), coordinate(2, 43, 30), ascii(3, "W"), coordinate(4, 79, 15),
                { 5, 1, 1, std::string(1, '\1') }, rational(6, 25, 2) });
        return jpegSegment(0xe1, std::string("Exif\0\0", 6) + data);
    }

    inline std::string metadataJpeg(std::string segments)
    {
        return std::string("\xff\xd8", 2) + segments + std::string("\xff\xd9", 2);
    }
}
