#pragma once

#include "file_hash.hpp"

#include <filesystem>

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

} // namespace darkroom