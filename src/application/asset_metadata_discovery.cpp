#include "asset_metadata_discovery.hpp"
#include "library_session.hpp"
#include "metadata_reader.hpp"
#include "move_source_cleanup.hpp"
#include "core/file_hasher.hpp"
#include "core/photo_file_type.hpp"

namespace darkroom {
    DiscoveredMetadata discoverAssetMetadata(const std::filesystem::path& catalog,
        const Asset& asset, bool retry, const std::function<bool()>& cancelled)
    {
        const auto interrupted = [&] { return cancelled && cancelled(); };
        if (classifyPhotoFile(asset.path()) != PhotoFileType::Jpeg) {
            return { MetadataStatus::Unsupported, { } };
        }
        std::error_code error;
        const auto resolved = std::filesystem::canonical(asset.path(), error);
        const auto before
            = error ? std::optional<MoveSourceState> { } : readMoveSourceState(resolved);
        if (!before || interrupted())
            return { MetadataStatus::Unavailable, { } };
        std::vector<char> data;
        const auto hash = Sha256FileHasher { }.hashFileWithPrefix(
            resolved, maxMetadataHeaderBytes, data, cancelled);
        const auto stable = [&] {
            if (interrupted())
                return false;
            const auto current = std::filesystem::canonical(asset.path(), error);
            return !error && current == resolved && readMoveSourceState(resolved) == before;
        };
        if (!hash || !stable())
            return { MetadataStatus::Unavailable, { } };
        auto session = LibrarySession::open(catalog);
        if (const auto existing = session->assetMetadata(asset.id()); existing && !retry
            && existing->discoveryVersion == metadataDiscoveryVersion
            && existing->contentHash == *hash) {
            return stable() ? existing->metadata
                            : DiscoveredMetadata { MetadataStatus::Unavailable, { } };
        }
        auto result = jpegMetadataReader()->read(data.data(), data.size());
        if (!stable())
            return { MetadataStatus::Unavailable, { } };
        if (result.status == MetadataStatus::Unsupported)
            result.status = MetadataStatus::Malformed;
        session->saveAssetMetadata(asset, { asset.id(), *hash, metadataDiscoveryVersion, result });
        return result;
    }
}
