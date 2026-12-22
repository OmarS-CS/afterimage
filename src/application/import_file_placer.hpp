#pragma once

#include <cstdint>
#include <filesystem>
#include <vector>

namespace afterimage {

    struct ManagedImportRecoveryRecord;

    enum class ImportStorageMode : std::uint8_t { LeaveInPlace, CopyIntoLibrary, MoveIntoLibrary };

    struct ImportStorageOptions final {
        ImportStorageMode mode { ImportStorageMode::LeaveInPlace };

        std::filesystem::path destinationDirectory;
    };

    class PreparedImportFiles final {
    public:
        ~PreparedImportFiles() noexcept;

        PreparedImportFiles(const PreparedImportFiles&) = delete;

        PreparedImportFiles& operator=(const PreparedImportFiles&) = delete;

        PreparedImportFiles(PreparedImportFiles&& other) noexcept;

        PreparedImportFiles& operator=(PreparedImportFiles&& other) noexcept;

        [[nodiscard]] const std::filesystem::path& primaryPath() const noexcept;

        [[nodiscard]] const std::vector<std::filesystem::path>& companionPaths() const noexcept;

        [[nodiscard]] bool destinationsIntact() const noexcept;
        void commit() noexcept;

    private:
        friend class ImportFilePlacer;
        struct PublishedFile;

        PreparedImportFiles(
            std::filesystem::path primaryPath, std::vector<std::filesystem::path> companionPaths);

        void cleanup() noexcept;

        std::filesystem::path primaryPath_;

        std::vector<std::filesystem::path> companionPaths_;

        std::vector<PublishedFile> publishedFiles_;

        bool committed_ { false };
    };

    class ImportFilePlacer final {
    public:
        [[nodiscard]] PreparedImportFiles prepare(const std::filesystem::path& primaryPath,
            const std::vector<std::filesystem::path>& companionPaths,
            const ImportStorageOptions& options, const ManagedImportRecoveryRecord* journal) const;
    };

} // namespace afterimage
