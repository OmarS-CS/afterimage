#include "file_hasher.hpp"

#include <sha256.h>

#include <algorithm>
#include <chrono>
#include <vector>
#include <fstream>
#include <stdexcept>

namespace afterimage {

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
        const std::function<bool()>& cancelled, FileHashTiming* timing, std::size_t bufferSize) const
    {
        using Clock = std::chrono::steady_clock;
        const auto elapsed = [](auto start) {
            return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start)
                .count();
        };
        if (bufferSize == 0 || bufferSize > 1024 * 1024)
            throw std::invalid_argument("SHA-256 read buffer is outside its bounds.");
        prefix.clear();
        auto start = timing ? Clock::now() : Clock::time_point {};
        std::ifstream file { path, std::ios::binary };
        if (timing)
            timing->readNs += elapsed(start);

        if (!file.is_open()) {
            throw std::runtime_error("Failed to open file for hashing.");
        }

        SHA256 hasher;

        // Stream camera originals with a fixed memory cost regardless of file size.
        std::vector<char> buffer(bufferSize);

        while (file) {
            if (cancelled && cancelled())
                return { };

            if (timing)
                start = Clock::now();
            file.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
            if (timing)
                timing->readNs += elapsed(start);

            const std::streamsize bytesRead = file.gcount();

            if (bytesRead > 0) {
                const auto count = static_cast<std::size_t>(bytesRead);
                if (timing)
                    start = Clock::now();
                hasher.add(buffer.data(), count);
                if (timing)
                    timing->shaNs += elapsed(start);
                const auto retained = std::min(count, prefixLimit - prefix.size());
                if (retained)
                    prefix.insert(prefix.end(), buffer.data(), buffer.data() + retained);
            }
        }

        if (file.bad() || !file.eof()) {
            throw std::runtime_error("Failed while reading file for hashing.");
        }

        if (timing)
            start = Clock::now();
        auto digest = finishHash(hasher);
        if (timing)
            timing->shaNs += elapsed(start);
        return digest;
    }

} // namespace afterimage
