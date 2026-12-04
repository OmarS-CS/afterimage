#pragma once

#include "core/asset.hpp"
#include "core/asset_metadata.hpp"

#include <functional>

namespace darkroom {
    class LibrarySession;

    void discoverXmpSidecar(LibrarySession& session, const Asset& asset, bool retry,
        const std::function<bool()>& cancelled = { });
    void applyXmpSidecar(DiscoveredMetadata& embedded, const SidecarSnapshot& snapshot);
}
