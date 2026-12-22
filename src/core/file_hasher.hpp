#pragma once

#include "file_hash.hpp"

#include <filesystem>
#include <cstddef>
#include <functional>
#include <vector>

namespace afterimage {
    struct FileHashTiming final {
        std::int64_t readNs {};
        std::int64_t shaNs {};
    };

    class FileHasher {
    public:
        virtual ~FileHasher() = default;

        [[nodiscard]] virtual FileHash hashFile(const std::filesystem::path& path) const = 0;
    };

    class Sha256FileHasher final : public FileHasher {
    public:
        [[nodiscard]] FileHash hashFile(const std::filesystem::path& path) const override;
        [[nodiscard]] std::optional<FileHash> hashFileWithPrefix(const std::filesystem::path& path,
            std::size_t prefixLimit, std::vector<char>& prefix,
            const std::function<bool()>& cancelled = { }, FileHashTiming* timing = nullptr,
            std::size_t bufferSize = 1024 * 1024) const;
    };

    [[nodiscard]] FileHash hashBytes(const void* bytes, std::size_t count);

} // namespace afterimage
