#pragma once

#include "core/asset_metadata.hpp"

#include <cstddef>
#include <memory>

namespace darkroom {
    inline constexpr std::size_t maxMetadataHeaderBytes = 4 * 1024 * 1024;
    class MetadataReader {
    public:
        virtual ~MetadataReader() = default;
        [[nodiscard]] virtual DiscoveredMetadata read(const void* data, std::size_t size) const = 0;
    };

    [[nodiscard]] std::unique_ptr<MetadataReader> jpegMetadataReader();
}
