#pragma once

#include <filesystem>

namespace afterimage {

    // Owns a staging file and the newly created directory containing it.
    class ScopedStagedFile final {
    public:
        explicit ScopedStagedFile(const std::filesystem::path& file);
        ~ScopedStagedFile() noexcept;
        ScopedStagedFile(const ScopedStagedFile&) = delete;
        ScopedStagedFile& operator=(const ScopedStagedFile&) = delete;

        [[nodiscard]] const std::filesystem::path& file() const noexcept { return file_; }

    private:
        const std::filesystem::path directory_;
        const std::filesystem::path file_;
    };

    // Publish on the same filesystem. An occupied destination is always preserved.
    void publishFileNoReplace(
        const std::filesystem::path& staged, const std::filesystem::path& destination);

} // namespace afterimage
