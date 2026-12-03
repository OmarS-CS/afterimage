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
        const auto unavailable = [&] {
            if (!interrupted())
                LibrarySession::open(catalog)->setAssetMetadataUnavailable(asset, true);
            return DiscoveredMetadata { MetadataStatus::Unavailable, { } };
        };
        std::error_code error;
        const auto resolved = std::filesystem::canonical(asset.path(), error);
        const auto before
            = error ? std::optional<MoveSourceState> { } : readMoveSourceState(resolved);
        if (!before || interrupted())
            return unavailable();
        std::vector<char> data;
        std::optional<FileHash> hash;
        try {
            hash = Sha256FileHasher { }.hashFileWithPrefix(
                resolved, maxMetadataHeaderBytes, data, cancelled);
        }
        catch (const std::runtime_error&) {
            return unavailable();
        }
        const auto stable = [&] {
            if (interrupted())
                return false;
            const auto current = std::filesystem::canonical(asset.path(), error);
            return !error && current == resolved && readMoveSourceState(resolved) == before;
        };
        if (!hash || !stable())
            return unavailable();
        auto session = LibrarySession::open(catalog);
        if (const auto existing = session->assetMetadata(asset.id()); existing && !retry
            && existing->discoveryVersion == metadataDiscoveryVersion
            && existing->contentHash == *hash) {
            if (!stable())
                return unavailable();
            session->setAssetMetadataUnavailable(asset, false);
            return existing->metadata;
        }
        auto result = jpegMetadataReader()->read(data.data(), data.size());
        if (!stable())
            return unavailable();
        if (result.status == MetadataStatus::Unsupported)
            result.status = MetadataStatus::Malformed;
        session->saveAssetMetadata(asset, { asset.id(), *hash, metadataDiscoveryVersion, result });
        return result;
    }
}
