#pragma once

#include "file_fingerprint.hpp"
#include "file_hasher.hpp"

#include <filesystem>

namespace afterimage {

    class FileInspector final {
    public:
        explicit FileInspector(const FileHasher& hasher) noexcept;

        [[nodiscard]] FileFingerprint inspect(const std::filesystem::path& path) const;

    private:
        const FileHasher& hasher_;
    };

} // namespace afterimage