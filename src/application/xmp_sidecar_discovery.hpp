#pragma once

#include "core/asset.hpp"
#include "core/asset_metadata.hpp"

#include <functional>

namespace afterimage {
    class LibrarySession;
    struct SidecarMetadataObservation final {
        SidecarStatus status { SidecarStatus::Missing };
        std::filesystem::path path;
        std::optional<SidecarSnapshot> replacement;
        bool reused { false };
        bool parsed { false };
        std::function<bool()> stillCurrent;
    };

    [[nodiscard]] SidecarMetadataObservation observeXmpSidecar(LibrarySession& session,
        const Asset& asset, bool retry, const std::function<bool()>& cancelled = { });

    void discoverXmpSidecar(LibrarySession& session, const Asset& asset, bool retry,
        const std::function<bool()>& cancelled = { });
    void applyXmpSidecar(DiscoveredMetadata& embedded, const SidecarSnapshot& snapshot);
}
