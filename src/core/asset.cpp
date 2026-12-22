#include "asset.hpp"

#include <utility>

namespace afterimage {

    Asset::Asset(AssetId id, PhotoId photoId, std::filesystem::path path, AssetRole role,
        FileFingerprint fingerprint)
        : id_(std::move(id)), photoId_(std::move(photoId)), path_(std::move(path)), role_(role),
          fingerprint_(std::move(fingerprint))
    {
    }

    const AssetId& Asset::id() const noexcept { return id_; }

    const PhotoId& Asset::photoId() const noexcept { return photoId_; }

    const std::filesystem::path& Asset::path() const noexcept { return path_; }

    AssetRole Asset::role() const noexcept { return role_; }

    AssetAvailability Asset::availability() const noexcept { return availability_; }

    const FileFingerprint& Asset::fingerprint() const noexcept { return fingerprint_; }

    void Asset::setPath(std::filesystem::path path) { path_ = std::move(path); }

    void Asset::setRole(AssetRole role) noexcept { role_ = role; }

    void Asset::setAvailability(AssetAvailability availability) noexcept
    {
        availability_ = availability;
    }

    void Asset::setFingerprint(FileFingerprint fingerprint)
    {
        fingerprint_ = std::move(fingerprint);
    }

} // namespace afterimage