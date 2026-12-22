#include "file_hash.hpp"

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

    FileHash::FileHash(HashAlgorithm algorithm, Digest digest) noexcept
        : algorithm_(algorithm), digest_(digest)
    {
    }

    std::optional<FileHash> FileHash::fromHex(HashAlgorithm algorithm, std::string_view hex)
    {
        constexpr std::size_t SHA256_HEX_LENGTH = 64;

        if (algorithm != HashAlgorithm::Sha256) {
            return std::nullopt;
        }

        if (hex.size() != SHA256_HEX_LENGTH) {
            return std::nullopt;
        }

        Digest digest { };

        for (std::size_t i = 0; i < digest.size(); ++i) {

            const int high = hexValue(hex[i * 2]);
            const int low = hexValue(hex[(i * 2) + 1]);

            if (high < 0 || low < 0) {
                return std::nullopt;
            }

            digest[i] = static_cast<std::uint8_t>((high << 4) | low);
        }

        return FileHash { algorithm, digest };
    }

    HashAlgorithm FileHash::algorithm() const noexcept { return algorithm_; }

    const FileHash::Digest& FileHash::digest() const noexcept { return digest_; }

    std::string FileHash::toHex() const
    {
        std::string result;

        result.reserve(digest_.size() * 2);

        for (const std::uint8_t byte : digest_) {

            result.push_back(HEX_DIGITS[(byte >> 4) & 0x0F]);

            result.push_back(HEX_DIGITS[byte & 0x0F]);
        }

        return result;
    }

} // namespace afterimage