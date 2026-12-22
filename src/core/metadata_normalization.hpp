#pragma once

#include "asset_metadata.hpp"

#include <string>
#include <string_view>

namespace afterimage {
    [[nodiscard]] bool validMetadataUtf8(std::string_view text);
    [[nodiscard]] std::string normalizeCaptureTime(std::string_view original,
        std::string_view fraction, std::string_view offset, bool& malformed);
    [[nodiscard]] std::string normalizeExifCapture(std::string_view original,
        std::string_view fraction, std::string_view offset, bool& malformed);
    [[nodiscard]] std::string captureLocalOrderKeyV1(std::string_view normalized);
    [[nodiscard]] bool equivalentMetadata(const MetadataValue& left, const MetadataValue& right);
    [[nodiscard]] PhotoLensMetadata resolvePhotoLens(
        std::optional<AssetMetadataSnapshot> raw, std::optional<AssetMetadataSnapshot> companion);

    struct VendorLensCandidate {
        std::string_view vendor;
        std::uint64_t id;
        unsigned bodyMount;
        unsigned lensMount;
        std::string_view model;
    };
    struct VendorLensMatch {
        LensIdentity identity;
        std::string_view model;
    };
    [[nodiscard]] VendorLensMatch qualifyVendorLens(std::string_view vendor, std::uint64_t id,
        unsigned bodyMount, unsigned lensMount, bool accessory,
        const std::vector<VendorLensCandidate>& candidates);
}
