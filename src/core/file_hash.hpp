#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace afterimage {

    enum class HashAlgorithm : std::uint8_t { Sha256 };

    class FileHash final {
    public:
        using Digest = std::array<std::uint8_t, 32>;

        FileHash(HashAlgorithm algorithm, Digest digest) noexcept;

        static std::optional<FileHash> fromHex(HashAlgorithm algorithm, std::string_view hex);

        [[nodiscard]] HashAlgorithm algorithm() const noexcept;
        [[nodiscard]] const Digest& digest() const noexcept;
        [[nodiscard]] std::string toHex() const;

        friend bool operator==(const FileHash& lhs, const FileHash& rhs) noexcept
        {
            return lhs.algorithm_ == rhs.algorithm_ && lhs.digest_ == rhs.digest_;
        }

        friend bool operator!=(const FileHash& lhs, const FileHash& rhs) noexcept
        {
            return !(lhs == rhs);
        }

    private:
        HashAlgorithm algorithm_;
        Digest digest_;
    };

} // namespace afterimage