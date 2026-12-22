#include "file_publication.hpp"

#include <system_error>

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
#else
#error Unsupported platform for file publication.
#endif

namespace afterimage {

    ScopedStagedFile::ScopedStagedFile(const std::filesystem::path& file)
        : directory_ { file.parent_path() }, file_ { file }
    {
#ifdef _WIN32
        if (CreateDirectoryW(directory_.c_str(), nullptr)) {
            return;
        }
        const std::error_code error { static_cast<int>(GetLastError()), std::system_category() };
#elif defined(__linux__)
        if (::mkdir(directory_.c_str(), S_IRWXU) == 0) {
            return;
        }
        const std::error_code error { errno, std::generic_category() };
#endif
        throw std::filesystem::filesystem_error { "Cannot create private staging directory",
            directory_, error };
    }

    ScopedStagedFile::~ScopedStagedFile() noexcept
    {
        // Remove only the known staging entry and an empty directory.
        std::error_code ignored;
        std::filesystem::remove(file_, ignored);
        std::filesystem::remove(directory_, ignored);
    }

    void publishFileNoReplace(
        const std::filesystem::path& staged, const std::filesystem::path& destination)
    {
#ifdef _WIN32
        // Omit replacement and cross-volume copy flags to keep publication atomic.
        if (MoveFileExW(staged.c_str(), destination.c_str(), 0)) {
            return;
        }
        const auto lastError = GetLastError();
        const auto error = lastError == ERROR_ALREADY_EXISTS || lastError == ERROR_FILE_EXISTS
            ? std::make_error_code(std::errc::file_exists)
            : std::error_code { static_cast<int>(lastError), std::system_category() };
#elif defined(__linux__)
        if (::renameat2(AT_FDCWD, staged.c_str(), AT_FDCWD, destination.c_str(), RENAME_NOREPLACE)
            == 0) {
            return;
        }
        const std::error_code error { errno, std::generic_category() };
#endif
        throw std::filesystem::filesystem_error { "Cannot publish file", staged, destination,
            error };
    }

} // namespace afterimage
