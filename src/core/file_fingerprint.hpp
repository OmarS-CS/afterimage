#pragma once

#include "file_hash.hpp"

#include <cstdint>

namespace afterimage {

    struct FileFingerprint final {
        // File size at the time the fingerprint was recorded.
        std::uint64_t sizeBytes;

        // Last-modified timestamp normalized to nanoseconds
        // since the Unix epoch (UTC).
        std::int64_t modifiedTimeUtcNs;

        // Full content hash calculated at import/verification time.
        FileHash contentHash;

        friend bool operator==(const FileFingerprint& lhs, const FileFingerprint& rhs) noexcept
        {
            return lhs.sizeBytes == rhs.sizeBytes && lhs.modifiedTimeUtcNs == rhs.modifiedTimeUtcNs
                && lhs.contentHash == rhs.contentHash;
        }

        friend bool operator!=(const FileFingerprint& lhs, const FileFingerprint& rhs) noexcept
        {
            return !(lhs == rhs);
        }
    };

} // namespace afterimage