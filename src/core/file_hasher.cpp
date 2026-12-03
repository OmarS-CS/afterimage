#include "file_hasher.hpp"

#include <sha256.h>

#include <algorithm>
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
        std::vector<char> unused;
        return *hashFileWithPrefix(path, 0, unused);
    }

    std::optional<FileHash> Sha256FileHasher::hashFileWithPrefix(const std::filesystem::path& path,
        std::size_t prefixLimit, std::vector<char>& prefix,
        const std::function<bool()>& cancelled) const
    {
        prefix.clear();
        std::ifstream file { path, std::ios::binary };

        if (!file.is_open()) {
            throw std::runtime_error("Failed to open file for hashing.");
        }

        SHA256 hasher;

        // Stream camera originals with a fixed memory cost regardless of file size.
        constexpr std::size_t BUFFER_SIZE = 1024 * 1024;

        std::vector<char> buffer(BUFFER_SIZE);

        while (file) {
            if (cancelled && cancelled())
                return { };

            file.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));

            const std::streamsize bytesRead = file.gcount();

            if (bytesRead > 0) {
                const auto count = static_cast<std::size_t>(bytesRead);
                hasher.add(buffer.data(), count);
                const auto retained = std::min(count, prefixLimit - prefix.size());
                if (retained)
                    prefix.insert(prefix.end(), buffer.data(), buffer.data() + retained);
            }
        }

        if (file.bad() || !file.eof()) {
            throw std::runtime_error("Failed while reading file for hashing.");
        }

        return finishHash(hasher);
    }

} // namespace darkroom
