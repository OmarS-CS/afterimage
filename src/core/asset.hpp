#pragma once

#include "file_fingerprint.hpp"
#include "strong_id.hpp"

#include <filesystem>

namespace afterimage {

    enum class AssetRole : std::uint8_t { Primary, Companion };

    enum class AssetAvailability : std::uint8_t { Available, Missing, ModifiedExternally, Unknown };

    class Asset final {
    public:
        Asset(AssetId id, PhotoId photoId, std::filesystem::path path, AssetRole role,
            FileFingerprint fingerprint);

        [[nodiscard]] const AssetId& id() const noexcept;
        [[nodiscard]] const PhotoId& photoId() const noexcept;

        [[nodiscard]] const std::filesystem::path& path() const noexcept;
        [[nodiscard]] AssetRole role() const noexcept;
        [[nodiscard]] AssetAvailability availability() const noexcept;

        [[nodiscard]] const FileFingerprint& fingerprint() const noexcept;

        void setPath(std::filesystem::path path);
        void setRole(AssetRole role) noexcept;
        void setAvailability(AssetAvailability availability) noexcept;
        void setFingerprint(FileFingerprint fingerprint);

    private:
        AssetId id_;
        PhotoId photoId_;

        std::filesystem::path path_;
        AssetRole role_;
        AssetAvailability availability_ { AssetAvailability::Available };

        FileFingerprint fingerprint_;
    };

} // namespace afterimage