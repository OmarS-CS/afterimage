#include "uuid.hpp"

#include <array>
#include <stdexcept>

#ifdef _WIN32

#include <objbase.h>

#elif defined(__linux__)

#include <uuid/uuid.h>

#else

#error Unsupported platform for UUID generation.

#endif

namespace afterimage {

    namespace {

        constexpr char HEX_DIGITS[] = "0123456789abcdef";

        int hexValue(char character) noexcept
        {
            if (character >= '0' && character <= '9') {
                return character - '0';
            }

            if (character >= 'a' && character <= 'f') {
                return character - 'a' + 10;
            }

            if (character >= 'A' && character <= 'F') {
                return character - 'A' + 10;
            }

            return -1;
        }

    } // namespace

    Uuid::Uuid(Bytes bytes) noexcept : bytes_(bytes) { }

    Uuid Uuid::generate()
    {
        Bytes bytes { };

#ifdef _WIN32

        GUID guid { };

        const HRESULT result = CoCreateGuid(&guid);

        if (FAILED(result)) {
            throw std::runtime_error("Failed to generate UUID using CoCreateGuid.");
        }

        // Store bytes in canonical UUID order rather than the
        // in-memory byte order of the Windows GUID structure.
        bytes[0] = static_cast<std::uint8_t>((guid.Data1 >> 24) & 0xFF);
        bytes[1] = static_cast<std::uint8_t>((guid.Data1 >> 16) & 0xFF);
        bytes[2] = static_cast<std::uint8_t>((guid.Data1 >> 8) & 0xFF);
        bytes[3] = static_cast<std::uint8_t>(guid.Data1 & 0xFF);

        bytes[4] = static_cast<std::uint8_t>((guid.Data2 >> 8) & 0xFF);
        bytes[5] = static_cast<std::uint8_t>(guid.Data2 & 0xFF);

        bytes[6] = static_cast<std::uint8_t>((guid.Data3 >> 8) & 0xFF);
        bytes[7] = static_cast<std::uint8_t>(guid.Data3 & 0xFF);

        for (std::size_t i = 0; i < 8; ++i) {
            bytes[8 + i] = guid.Data4[i];
        }

#elif defined(__linux__)

        uuid_t uuid { };

        uuid_generate_random(uuid);

        for (std::size_t i = 0; i < bytes.size(); ++i) {
            bytes[i] = uuid[i];
        }

#endif

        return Uuid { bytes };
    }

    std::optional<Uuid> Uuid::parse(std::string_view text)
    {
        // Canonical UUID:
        // xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx

        if (text.size() != 36) {
            return std::nullopt;
        }

        constexpr std::array<std::size_t, 4> hyphens { 8, 13, 18, 23 };

        for (const auto position : hyphens) {
            if (text[position] != '-') {
                return std::nullopt;
            }
        }

        Bytes bytes { };
        std::size_t byteIndex = 0;

        for (std::size_t i = 0; i < text.size();) {

            if (text[i] == '-') {
                ++i;
                continue;
            }

            if (i + 1 >= text.size()) {
                return std::nullopt;
            }

            const int high = hexValue(text[i]);
            const int low = hexValue(text[i + 1]);

            if (high < 0 || low < 0) {
                return std::nullopt;
            }

            if (byteIndex >= bytes.size()) {
                return std::nullopt;
            }

            bytes[byteIndex] = static_cast<std::uint8_t>((high << 4) | low);

            ++byteIndex;
            i += 2;
        }

        if (byteIndex != bytes.size()) {
            return std::nullopt;
        }

        return Uuid { bytes };
    }

    std::string Uuid::toString() const
    {
        std::string result;

        result.reserve(36);

        for (std::size_t i = 0; i < bytes_.size(); ++i) {

            if (i == 4 || i == 6 || i == 8 || i == 10) {
                result.push_back('-');
            }

            const std::uint8_t byte = bytes_[i];

            result.push_back(HEX_DIGITS[(byte >> 4) & 0x0F]);

            result.push_back(HEX_DIGITS[byte & 0x0F]);
        }

        return result;
    }

    const Uuid::Bytes& Uuid::bytes() const noexcept { return bytes_; }

} // namespace afterimage