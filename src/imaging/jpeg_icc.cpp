#include "jpeg_icc.hpp"

#include <array>
#include <cstring>

namespace afterimage::imaging {

    JpegColorMetadata inspectJpegColor(const void* data, std::size_t size)
    {
        constexpr char identifier[] = "ICC_PROFILE";
        constexpr std::size_t headerSize = sizeof(identifier) + 2;
        const auto* bytes = static_cast<const std::uint8_t*>(data);
        JpegColorMetadata metadata;
        auto& result = metadata.profile;
        if (!bytes || size < 2 || bytes[0] != 0xff || bytes[1] != 0xd8) {
            return metadata;
        }
        struct Chunk {
            const std::uint8_t* data { };
            std::size_t size { };
        };
        std::array<Chunk, 256> chunks { };
        unsigned totalChunks = 0;
        std::size_t totalBytes = 0;
        bool invalid = false;
        for (std::size_t pos = 2; pos < size && bytes[pos] == 0xff;) {
            const auto markerStart = pos;
            do {
                ++pos;
            } while (pos < size && bytes[pos] == 0xff);
            if (pos == size) {
                break;
            }
            const auto marker = bytes[pos++];
            if (marker == 0xda || marker == 0xd9) {
                break;
            }
            if (marker == 1 || (marker >= 0xd0 && marker <= 0xd7)) {
                continue;
            }
            if (size - pos < 2) {
                break;
            }
            const auto length = (std::size_t { bytes[pos] } << 8) | bytes[pos + 1];
            const auto* payload = bytes + pos + 2;
            const auto available = size - pos - 2;
            if (marker == 0xe2 && available >= sizeof(identifier)
                && length >= 2 + sizeof(identifier)
                && std::memcmp(payload, identifier, sizeof(identifier)) == 0) {
                result.present = true;
                if (length > size - pos) {
                    return metadata;
                }
                metadata.iccSegments.emplace_back(markerStart, pos + length);
                if (length < 2 + headerSize) {
                    invalid = true;
                }
                else if (!invalid) {
                    const auto sequence = payload[sizeof(identifier)];
                    const auto count = payload[sizeof(identifier) + 1];
                    const auto bytesInChunk = length - 2 - headerSize;
                    invalid = !sequence || sequence > count || (totalChunks && count != totalChunks)
                        || chunks[sequence].data || bytesInChunk > maxIccBytes - totalBytes;
                    if (!invalid) {
                        totalChunks = count;
                        totalBytes += bytesInChunk;
                        chunks[sequence] = { payload + headerSize, bytesInChunk };
                    }
                }
            }
            if (length < 2 || length > size - pos) {
                break;
            }
            if (marker >= 0xc0 && marker <= 0xcf && marker != 0xc4 && marker != 0xc8
                && marker != 0xcc && length >= 8) {
                metadata.components = payload[5];
            }
            pos += length;
        }
        if (invalid) {
            return metadata;
        }
        for (unsigned i = 1; i <= totalChunks; ++i) {
            if (!chunks[i].data) {
                return metadata;
            }
        }
        result.bytes.reserve(totalBytes);
        for (unsigned i = 1; i <= totalChunks; ++i) {
            const auto& chunk = chunks[i];
            result.bytes.insert(result.bytes.end(), chunk.data, chunk.data + chunk.size);
        }
        return metadata;
    }

    ProfileInput jpegIccProfile(const void* data, std::size_t size)
    {
        return inspectJpegColor(data, size).profile;
    }

} // namespace afterimage::imaging
