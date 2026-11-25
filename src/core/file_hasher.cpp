#include "file_hasher.hpp"

#include <sha256.h>

#include <vector>
#include <fstream>
#include <stdexcept>

namespace darkroom {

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

        FileHash::Digest digest { };

        hasher.getHash(reinterpret_cast<unsigned char*>(digest.data()));

        return FileHash { HashAlgorithm::Sha256, digest };
    }

} // namespace darkroom
