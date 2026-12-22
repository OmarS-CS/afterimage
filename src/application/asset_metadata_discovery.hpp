#pragma once

#include "core/asset.hpp"
#include "core/asset_metadata.hpp"

#include <functional>

namespace afterimage {
    class LibrarySession;
    struct EmbeddedMetadataObservation final {
        MetadataStatus status { MetadataStatus::Unavailable };
        std::optional<AssetMetadataSnapshot> snapshot;
        bool reused { false };
        bool parsed { false };
        std::function<bool()> stillCurrent;
    };

    [[nodiscard]] EmbeddedMetadataObservation observeAssetMetadata(LibrarySession& session,
        const Asset& asset, bool retry, const std::function<bool()>& cancelled = { });
    [[nodiscard]] DiscoveredMetadata discoverAssetMetadata(const std::filesystem::path& catalog,
        const Asset& asset, bool retry, const std::function<bool()>& cancelled = { });
    [[nodiscard]] DiscoveredMetadata readResolvedCaptureMetadata(
        LibrarySession& session, const PhotoId& id);
    [[nodiscard]] DiscoveredMetadata resolveAssetDetails(LibrarySession& session,
        const Asset& asset, bool resolvePhoto, DiscoveredMetadata embedded = { });
}
