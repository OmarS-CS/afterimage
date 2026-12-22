#include <gtest/gtest.h>

#include "core/file_hasher.hpp"

#include <filesystem>
#include <fstream>
#include <string>

using namespace afterimage;

namespace {

    class TemporaryFile final {
    public:
        TemporaryFile(std::string filename, std::string contents)
        {
            path_ = std::filesystem::temp_directory_path() / filename;

            std::ofstream file { path_, std::ios::binary };

            file.write(contents.data(), static_cast<std::streamsize>(contents.size()));
        }

        ~TemporaryFile()
        {
            std::error_code error;
            std::filesystem::remove(path_, error);
        }

        [[nodiscard]] const std::filesystem::path& path() const noexcept { return path_; }

    private:
        std::filesystem::path path_;
    };

} // namespace

TEST(Sha256FileHasherTests, HashesEmptyFile)
{
    TemporaryFile file { "afterimage-empty-hash-test.bin", "" };

    Sha256FileHasher hasher;

    const FileHash hash = hasher.hashFile(file.path());

    EXPECT_EQ(hash.toHex(),
        "e3b0c44298fc1c149afbf4c8996fb924"
        "27ae41e4649b934ca495991b7852b855");
}

TEST(Sha256FileHasherTests, HashesKnownContents)
{
    TemporaryFile file { "afterimage-known-hash-test.bin", "Hello World" };

    Sha256FileHasher hasher;

    const FileHash hash = hasher.hashFile(file.path());

    EXPECT_EQ(hash.toHex(),
        "a591a6d40bf420404a011733cfb7b190"
        "d62c65bf0bcda32b57b277d9ad9f146e");
}

TEST(Sha256FileHasherTests, HashesLargeFileIncrementally)
{
    std::string contents;

    contents.resize(3 * 1024 * 1024, 'A');
    contents += 'z';

    TemporaryFile file { "afterimage-large-hash-test.bin", contents };

    Sha256FileHasher hasher;

    constexpr auto expected = "3bf8ae0dbd4fbca675cbd6b048c634e6fc044e331dced4b9bcfb7ee4f2066faa";
    for (const auto block : {64u * 1024, 256u * 1024, 1024u * 1024}) {
        std::vector<char> prefix;
        FileHashTiming timing;
        const auto hash = hasher.hashFileWithPrefix(file.path(), block + 1, prefix, {},
            &timing, block);
        ASSERT_TRUE(hash);
        EXPECT_EQ(hash->toHex(), expected);
        EXPECT_EQ(std::string(prefix.begin(), prefix.end()), contents.substr(0, block + 1));
    }
}

TEST(Sha256FileHasherTests, MissingFileThrows)
{
    Sha256FileHasher hasher;

    EXPECT_THROW(
        static_cast<void>(hasher.hashFile("definitely-does-not-exist.bin")), std::runtime_error);
}
