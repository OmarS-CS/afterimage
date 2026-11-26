#pragma once

#include "file_hash.hpp"

#include <filesystem>
#include <cstddef>

namespace darkroom {

    class FileHasher {
    public:
        virtual ~FileHasher() = default;

        [[nodiscard]] virtual FileHash hashFile(const std::filesystem::path& path) const = 0;
    };

    class Sha256FileHasher final : public FileHasher {
    public:
        [[nodiscard]] FileHash hashFile(const std::filesystem::path& path) const override;
    };

    [[nodiscard]] FileHash hashBytes(const void* bytes, std::size_t count);

} // namespace darkroom
