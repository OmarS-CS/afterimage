#include "file_hasher.hpp"

#include <sha256.h>

#include <vector>
#include <fstream>
#include <stdexcept>

namespace darkroom {

    namespace {
        FileHash finishHash(SHA256& hasher)
        {
            FileHash::Digest digest {};
            hasher.getHash(digest.data());
            return FileHash { HashAlgorithm::Sha256, digest };
        }
    } // namespace

    FileHash hashBytes(const void* bytes, std::size_t count)
    {
        SHA256 hasher;
        if (count != 0) {
            hasher.add(bytes, count);
        }
        return finishHash(hasher);
    }

    FileHash Sha256FileHasher::hashFile(const std::filesystem::path& path) const
    {
        std::ifstream file { path, std::ios::binary };

        if (!file.is_open()) {
            throw std::runtime_error("Failed to open file for hashing.");
        }

        SHA256 hasher;

        // Stream camera originals with a fixed memory cost regardless of file size.
        constexpr std::size_t BUFFER_SIZE = 1024 * 1024;

        std::vector<char> buffer(BUFFER_SIZE);

        while (file) {

            file.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));

            const std::streamsize bytesRead = file.gcount();

            if (bytesRead > 0) {
                hasher.add(buffer.data(), static_cast<std::size_t>(bytesRead));
            }
        }

        if (file.bad() || !file.eof()) {
            throw std::runtime_error("Failed while reading file for hashing.");
        }

        return finishHash(hasher);
    }

} // namespace darkroom
