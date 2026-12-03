#pragma once

#include "core/asset.hpp"
#include "core/asset_metadata.hpp"

#include <functional>

namespace darkroom {
    [[nodiscard]] DiscoveredMetadata discoverAssetMetadata(const std::filesystem::path& catalog,
        const Asset& asset, bool retry, const std::function<bool()>& cancelled = { });
}
