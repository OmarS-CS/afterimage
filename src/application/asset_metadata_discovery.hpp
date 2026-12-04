#pragma once

#include "core/asset.hpp"
#include "core/asset_metadata.hpp"

#include <functional>

namespace darkroom {
    class LibrarySession;
    [[nodiscard]] DiscoveredMetadata discoverAssetMetadata(const std::filesystem::path& catalog,
        const Asset& asset, bool retry, const std::function<bool()>& cancelled = { });
    [[nodiscard]] DiscoveredMetadata readResolvedCaptureMetadata(
        LibrarySession& session, const PhotoId& id);
    [[nodiscard]] DiscoveredMetadata resolveAssetDetails(LibrarySession& session,
        const Asset& asset, bool resolvePhoto, DiscoveredMetadata embedded = { });
}
