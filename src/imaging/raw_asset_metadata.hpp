#pragma once

#include "core/asset_metadata.hpp"
#include "raw_source.hpp"

#include <cstddef>

namespace afterimage::imaging {
    inline constexpr std::size_t maxRawMetadataBytes = maxRawFileBytes;

    // Opens the encoded bytes for identification. The supplied memory remains owned by the caller.
    [[nodiscard]] DiscoveredMetadata readRawAssetMetadata(void* bytes, std::size_t size);
}
