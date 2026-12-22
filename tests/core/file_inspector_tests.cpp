#include <gtest/gtest.h>

#include "core/file_inspector.hpp"
#include "core/uuid.hpp"

#include <filesystem>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <string>

#ifdef __linux__
#include <fcntl.h>
#include <sys/stat.h>
#endif

using namespace afterimage;

namespace {

    class TemporaryFile final {
    public:
        explicit TemporaryFile(const std::string& contents)
        {
            path_ = std::filesystem::temp_directory_path()
                / ("afterimage-inspector-" + Uuid::generate().toString() + ".bin");

            std::ofstream file { path_, std::ios::binary };

            if (!file) {
                throw std::runtime_error("Failed to create temporary test file.");
            }

            file.write(contents.data(), static_cast<std::streamsize>(contents.size()));

            if (!file) {
                throw std::runtime_error("Failed to write temporary test file.");
            }
        }

        ~TemporaryFile()
        {
            std::error_code error;

            std::filesystem::remove(path_, error);
        }

        [[nodiscard]] const std::filesystem::path& path() const noexcept { return path_; }

        void append(const std::string& contents)
        {
            std::ofstream file { path_, std::ios::binary | std::ios::app };

            if (!file) {
                throw std::runtime_error("Failed to open temporary test file.");
            }

            file.write(contents.data(), static_cast<std::streamsize>(contents.size()));
        }

    private:
        std::filesystem::path path_;
    };

    class MutatingFileHasher final : public FileHasher {

    public:
        [[nodiscard]] FileHash hashFile(const std::filesystem::path& path) const override
        {
            std::ofstream file { path, std::ios::binary | std::ios::app };

            file.put('X');

            FileHash::Digest digest { };

            return FileHash { HashAlgorithm::Sha256, digest };
        }
    };

} // namespace

TEST(FileInspectorTests, ProducesCompleteFingerprint)
{
    TemporaryFile file { "Hello World" };

    Sha256FileHasher hasher;
    FileInspector inspector { hasher };

    const FileFingerprint fingerprint = inspector.inspect(file.path());

    EXPECT_EQ(fingerprint.sizeBytes, 11u);

    EXPECT_EQ(fingerprint.contentHash.toHex(),
        "a591a6d40bf420404a011733cfb7b190"
        "d62c65bf0bcda32b57b277d9ad9f146e");
}

TEST(FileInspectorTests, RepeatedInspectionIsStable)
{
    TemporaryFile file { "Afterimage" };

    Sha256FileHasher hasher;
    FileInspector inspector { hasher };

    const FileFingerprint first = inspector.inspect(file.path());

    const FileFingerprint second = inspector.inspect(file.path());

    EXPECT_EQ(first, second);
}

TEST(FileInspectorTests, ChangedFileProducesNewFingerprint)
{
    TemporaryFile file { "original" };

    Sha256FileHasher hasher;
    FileInspector inspector { hasher };

    const FileFingerprint before = inspector.inspect(file.path());

    file.append(" changed");

    const FileFingerprint after = inspector.inspect(file.path());

    EXPECT_NE(before, after);

    EXPECT_NE(before.sizeBytes, after.sizeBytes);

    EXPECT_NE(before.contentHash, after.contentHash);
}

TEST(FileInspectorTests, MissingFileThrows)
{
    Sha256FileHasher hasher;
    FileInspector inspector { hasher };

    EXPECT_THROW(static_cast<void>(inspector.inspect("afterimage-file-that-does-not-exist.bin")),
        std::system_error);
}

TEST(FileInspectorTests, DirectoryIsRejected)
{
    Sha256FileHasher hasher;
    FileInspector inspector { hasher };

    EXPECT_THROW(static_cast<void>(inspector.inspect(std::filesystem::temp_directory_path())),
        std::invalid_argument);
}

TEST(FileInspectorTests, RejectsFileChangedDuringHashing)
{
    TemporaryFile file { "original contents" };

    MutatingFileHasher hasher;
    FileInspector inspector { hasher };

    EXPECT_THROW(static_cast<void>(inspector.inspect(file.path())), std::runtime_error);
}

#ifdef __linux__
TEST(FileInspectorTests, ChecksSubsecondOverflowAtUpperTimestampLimit)
{
    TemporaryFile file { "Afterimage" };
    constexpr auto latest = std::numeric_limits<std::int64_t>::max();
    constexpr auto nsPerSecond = 1'000'000'000;
    timespec times[] = { { 0, UTIME_OMIT }, { latest / nsPerSecond, latest % nsPerSecond } };
    if (::utimensat(AT_FDCWD, file.path().c_str(), times, 0) != 0) {
        GTEST_SKIP() << "The temporary filesystem cannot set the boundary timestamp.";
    }
    struct stat metadata { };
    ASSERT_EQ(::stat(file.path().c_str(), &metadata), 0);
    if (metadata.st_mtim.tv_sec != times[1].tv_sec
        || metadata.st_mtim.tv_nsec != times[1].tv_nsec) {
        GTEST_SKIP() << "The temporary filesystem clamps or rounds the boundary timestamp.";
    }

    Sha256FileHasher hasher;
    FileInspector inspector { hasher };
    EXPECT_EQ(inspector.inspect(file.path()).modifiedTimeUtcNs, latest);
    ++times[1].tv_nsec;
    ASSERT_EQ(::utimensat(AT_FDCWD, file.path().c_str(), times, 0), 0);
    EXPECT_THROW(static_cast<void>(inspector.inspect(file.path())), std::overflow_error);
}
#endif
