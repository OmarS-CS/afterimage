#include "file_inspector.hpp"

#include <cstdint>
#include <limits>
#include <stdexcept>
#include <system_error>

#ifdef _WIN32

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <Windows.h>

#elif defined(__linux__)

#include <cerrno>
#include <sys/stat.h>

#else

#error Unsupported platform for file inspection.

#endif

namespace afterimage {

    namespace {

        struct FileMetadata final {
            std::uint64_t sizeBytes;
            std::int64_t modifiedTimeUtcNs;

            friend bool operator==(const FileMetadata& lhs, const FileMetadata& rhs) noexcept
            {
                return lhs.sizeBytes == rhs.sizeBytes
                    && lhs.modifiedTimeUtcNs == rhs.modifiedTimeUtcNs;
            }

            friend bool operator!=(const FileMetadata& lhs, const FileMetadata& rhs) noexcept
            {
                return !(lhs == rhs);
            }
        };

#ifdef _WIN32

        FileMetadata readMetadata(const std::filesystem::path& path)
        {
            WIN32_FILE_ATTRIBUTE_DATA data { };

            if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) {

                throw std::system_error(static_cast<int>(GetLastError()), std::system_category(),
                    "Failed to read file metadata");
            }

            if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
                throw std::invalid_argument("Cannot inspect a directory as a file.");
            }

            ULARGE_INTEGER size { };

            size.HighPart = data.nFileSizeHigh;
            size.LowPart = data.nFileSizeLow;

            ULARGE_INTEGER fileTime { };

            fileTime.HighPart = data.ftLastWriteTime.dwHighDateTime;

            fileTime.LowPart = data.ftLastWriteTime.dwLowDateTime;

            // Windows FILETIME:
            // 100 ns intervals since 1601-01-01 UTC.
            //
            // Unix epoch:
            // 1970-01-01 UTC.
            constexpr std::uint64_t WINDOWS_TO_UNIX_EPOCH = 116444736000000000ULL;

            constexpr std::uint64_t NS_PER_FILETIME_TICK = 100ULL;

            std::int64_t modifiedTimeUtcNs { };

            if (fileTime.QuadPart >= WINDOWS_TO_UNIX_EPOCH) {

                const std::uint64_t unixTicks = fileTime.QuadPart - WINDOWS_TO_UNIX_EPOCH;

                if (unixTicks > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())
                        / NS_PER_FILETIME_TICK) {
                    throw std::overflow_error("File modification time is outside "
                                              "the supported range.");
                }

                modifiedTimeUtcNs = static_cast<std::int64_t>(unixTicks * NS_PER_FILETIME_TICK);
            }
            else {

                const std::uint64_t ticksBeforeEpoch = WINDOWS_TO_UNIX_EPOCH - fileTime.QuadPart;

                if (ticksBeforeEpoch
                    > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())
                        / NS_PER_FILETIME_TICK) {
                    throw std::overflow_error("File modification time is outside "
                                              "the supported range.");
                }

                modifiedTimeUtcNs
                    = -static_cast<std::int64_t>(ticksBeforeEpoch * NS_PER_FILETIME_TICK);
            }

            return FileMetadata { size.QuadPart, modifiedTimeUtcNs };
        }

#elif defined(__linux__)

        FileMetadata readMetadata(const std::filesystem::path& path)
        {
            struct stat fileStat { };

            if (::stat(path.c_str(), &fileStat) != 0) {

                throw std::system_error(
                    errno, std::system_category(), "Failed to read file metadata");
            }

            if (!S_ISREG(fileStat.st_mode)) {
                throw std::invalid_argument("Cannot inspect a non-regular file.");
            }

            if (fileStat.st_size < 0) {
                throw std::runtime_error("File reports a negative size.");
            }

            constexpr std::int64_t NS_PER_SECOND = 1'000'000'000LL;

            const auto seconds = static_cast<std::int64_t>(fileStat.st_mtim.tv_sec);

            const auto nanoseconds = static_cast<std::int64_t>(fileStat.st_mtim.tv_nsec);

            constexpr auto latest = std::numeric_limits<std::int64_t>::max();
            constexpr auto earliest = std::numeric_limits<std::int64_t>::min();
            constexpr auto earliestSecond = earliest / NS_PER_SECOND - 1;
            constexpr auto earliestNanosecond = NS_PER_SECOND + earliest % NS_PER_SECOND;
            if (seconds > latest / NS_PER_SECOND
                || (seconds == latest / NS_PER_SECOND && nanoseconds > latest % NS_PER_SECOND)
                || seconds < earliestSecond
                || (seconds == earliestSecond && nanoseconds < earliestNanosecond)) {
                throw std::overflow_error("File modification time is outside "
                                          "the supported range.");
            }

            // Linux uses a non-negative subsecond field even before the Unix epoch.
            // At the lower limit, multiply from the next second to avoid underflow.
            const auto modifiedTimeUtcNs = seconds == earliestSecond
                ? (seconds + 1) * NS_PER_SECOND - (NS_PER_SECOND - nanoseconds)
                : seconds * NS_PER_SECOND + nanoseconds;
            return FileMetadata { static_cast<std::uint64_t>(fileStat.st_size),

                modifiedTimeUtcNs };
        }

#endif

    } // namespace

    FileInspector::FileInspector(const FileHasher& hasher) noexcept : hasher_(hasher) { }

    FileFingerprint FileInspector::inspect(const std::filesystem::path& path) const
    {
        const FileMetadata before = readMetadata(path);

        const FileHash hash = hasher_.hashFile(path);

        const FileMetadata after = readMetadata(path);

        if (before != after) {
            throw std::runtime_error("File changed while it was being inspected.");
        }

        return FileFingerprint { after.sizeBytes, after.modifiedTimeUtcNs, hash };
    }

} // namespace afterimage
