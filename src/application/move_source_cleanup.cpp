#include "move_source_cleanup.hpp"

#include <system_error>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#elif defined(__linux__)
#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#else
#error Unsupported platform for managed move cleanup.
#endif

namespace afterimage {

    bool MoveSourceState::sameFile(const MoveSourceState& other) const noexcept
    {
        return volume == other.volume && file == other.file;
    }

    bool MoveSourceState::operator==(const MoveSourceState& other) const noexcept
    {
        return sameFile(other) && size == other.size && modified == other.modified
            && changed == other.changed;
    }

    namespace {
#ifdef _WIN32
        class FileHandle final {
        public:
            FileHandle(const std::filesystem::path& path, DWORD access, DWORD share) noexcept
                : handle_ { CreateFileW(path.c_str(), access, share, nullptr, OPEN_EXISTING,
                      FILE_FLAG_OPEN_REPARSE_POINT, nullptr) }
            {
            }

            ~FileHandle()
            {
                if (handle_ != INVALID_HANDLE_VALUE) {
                    CloseHandle(handle_);
                }
            }

            FileHandle(const FileHandle&) = delete;
            FileHandle& operator=(const FileHandle&) = delete;

            [[nodiscard]] HANDLE get() const noexcept { return handle_; }

        private:
            HANDLE handle_;
        };

        std::optional<MoveSourceState> readState(HANDLE handle) noexcept
        {
            BY_HANDLE_FILE_INFORMATION info { };
            FILE_BASIC_INFO times { };
            if (handle == INVALID_HANDLE_VALUE || !GetFileInformationByHandle(handle, &info)
                || (info.dwFileAttributes
                    & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))
                || !GetFileInformationByHandleEx(handle, FileBasicInfo, &times, sizeof(times))) {
                return std::nullopt;
            }
            const auto fileId
                = (static_cast<std::uint64_t>(info.nFileIndexHigh) << 32) | info.nFileIndexLow;
            if (fileId == 0) {
                return std::nullopt;
            }
            return MoveSourceState { info.dwVolumeSerialNumber, fileId,
                (static_cast<std::uint64_t>(info.nFileSizeHigh) << 32) | info.nFileSizeLow,
                { times.LastWriteTime.QuadPart, 0 },
                { times.ChangeTime.QuadPart, times.CreationTime.QuadPart } };
        }
#elif defined(__linux__)
        std::optional<MoveSourceState> readState(const struct stat& info) noexcept
        {
            if (!S_ISREG(info.st_mode) || info.st_ino == 0 || info.st_size < 0) {
                return std::nullopt;
            }
            return MoveSourceState { static_cast<std::uint64_t>(info.st_dev),
                static_cast<std::uint64_t>(info.st_ino), static_cast<std::uint64_t>(info.st_size),
                { info.st_mtim.tv_sec, info.st_mtim.tv_nsec },
                { info.st_ctim.tv_sec, info.st_ctim.tv_nsec } };
        }
#endif

        std::optional<MoveSourceState> readPinnedState(std::intptr_t handle) noexcept
        {
#ifdef _WIN32
            return readState(reinterpret_cast<HANDLE>(handle));
#elif defined(__linux__)
            struct stat info { };
            return ::fstat(static_cast<int>(handle), &info) == 0 ? readState(info) : std::nullopt;
#endif
        }

        void closePin(std::intptr_t handle) noexcept
        {
            if (handle == -1) {
                return;
            }
#ifdef _WIN32
            CloseHandle(reinterpret_cast<HANDLE>(handle));
#elif defined(__linux__)
            ::close(static_cast<int>(handle));
#endif
        }

#ifdef _WIN32
        bool removeFileWithMatchingState(const std::filesystem::path& path,
            const std::optional<MoveSourceState>& expected) noexcept
        {
            const FileHandle file { path, FILE_READ_ATTRIBUTES | DELETE, FILE_SHARE_READ };
            if (!(readState(file.get()) == expected)) {
                return false;
            }
            FILE_DISPOSITION_INFO disposition { TRUE };
            return SetFileInformationByHandle(
                       file.get(), FileDispositionInfo, &disposition, sizeof(disposition))
                != 0;
        }
#endif

        bool matchesFingerprint(const std::filesystem::path& path,
            const FileFingerprint& fingerprint, const FileInspector& inspector) noexcept
        {
            try {
                return inspector.inspect(path) == fingerprint;
            }
            catch (...) {
                // Reinspection failures are cleanup warnings after catalog commit.
                return false;
            }
        }

#ifdef __linux__
        template <typename CheckContents>
        bool removeFromPrivateDirectory(std::filesystem::path& path,
            const std::filesystem::path& recovery, const MoveSourceState& original,
            CheckContents checkContents)
        {
            // Move the directory entry out of its public name before unlinking.
            // Build both paths before touching the source so recovery cannot
            // fail on allocation.
            auto staged = recovery;
            const auto directory = staged.parent_path();
            if (::mkdir(directory.c_str(), S_IRWXU) != 0) {
                return false;
            }

            if (::renameat2(AT_FDCWD, path.c_str(), AT_FDCWD, staged.c_str(), RENAME_NOREPLACE)
                != 0) {
                ::rmdir(directory.c_str());
                return false;
            }

            // Rename changes ctime, so compare identity here and check the full
            // state again after hashing to detect changes during inspection.
            const auto claimed = readMoveSourceState(staged);
            if (claimed && original.sameFile(*claimed) && claimed->size == original.size
                && claimed->modified == original.modified && checkContents(staged)
                && readMoveSourceState(staged) == claimed && ::unlink(staged.c_str()) == 0) {
                ::rmdir(directory.c_str());
                return true;
            }

            // If the original name is occupied, leave the retained file in
            // the private directory and include that path in the warning.
            if (::renameat2(AT_FDCWD, staged.c_str(), AT_FDCWD, path.c_str(), RENAME_NOREPLACE)
                == 0) {
                ::rmdir(directory.c_str());
            }
            else {
                path = std::move(staged);
            }
            return false;
        }
#endif
    } // namespace

    std::optional<MoveSourceState> readMoveSourceState(const std::filesystem::path& path) noexcept
    {
#ifdef _WIN32
        const FileHandle file { path, FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE };
        return readState(file.get());
#elif defined(__linux__)
        struct stat info { };
        return ::lstat(path.c_str(), &info) == 0 ? readState(info) : std::nullopt;
#endif
    }

    ImportFilePin::ImportFilePin(const std::filesystem::path& path)
        : handle_ {
#ifdef _WIN32
              reinterpret_cast<std::intptr_t>(CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES,
                  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                  FILE_FLAG_OPEN_REPARSE_POINT, nullptr))
#elif defined(__linux__)
              ::open(path.c_str(), O_PATH | O_NOFOLLOW | O_CLOEXEC)
#endif
          }
    {
        if (!readPinnedState(handle_)) {
            closePin(handle_);
            throw std::filesystem::filesystem_error {
                "Cannot track the identity of a staged import file", path,
                std::make_error_code(std::errc::io_error)
            };
        }
    }

    ImportFilePin::~ImportFilePin() noexcept { closePin(handle_); }

    ImportFilePin::ImportFilePin(ImportFilePin&& other) noexcept
        : handle_ { std::exchange(other.handle_, -1) }, publication_ { other.publication_ }
    {
    }

    void ImportFilePin::recordPublication() noexcept { publication_ = readPinnedState(handle_); }

    bool ImportFilePin::matchesPublication(const std::filesystem::path& path) const noexcept
    {
        return publication_ && readMoveSourceState(path) == publication_;
    }

    void ImportFilePin::rollbackPublication(std::filesystem::path& path,
        [[maybe_unused]] const std::filesystem::path& recovery) const noexcept
    {
        if (!matchesPublication(path)) {
            return;
        }
#ifdef _WIN32
        (void)removeFileWithMatchingState(path, publication_);
#elif defined(__linux__)
        try {
            (void)removeFromPrivateDirectory(
                path, recovery, *publication_, [](const auto&) { return true; });
        }
        catch (...) {
            // Best-effort rollback. Preserve files when ownership is uncertain.
        }
#endif
    }

    bool cleanupMoveSource(std::filesystem::path& path,
        [[maybe_unused]] const std::filesystem::path& recovery,
        const std::optional<MoveSourceState>& original, const FileFingerprint& fingerprint,
        const FileInspector& inspector) noexcept
    {
        if (!original || !(readMoveSourceState(path) == original)) {
            // An already absent source requires no cleanup.
            std::error_code error;
            return std::filesystem::symlink_status(path, error).type()
                == std::filesystem::file_type::not_found;
        }
#ifdef _WIN32
        if (!matchesFingerprint(path, fingerprint, inspector)) {
            return false;
        }

        // Deny writes and competing deletes while checking and deleting the
        // same handle. Path replacement cannot redirect this deletion.
        return removeFileWithMatchingState(path, original);
#elif defined(__linux__)
        try {
            return removeFromPrivateDirectory(path, recovery, *original, [&](const auto& staged) {
                return matchesFingerprint(staged, fingerprint, inspector);
            });
        }
        catch (...) {
            return false;
        }
#endif
    }

} // namespace afterimage
