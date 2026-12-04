#pragma once

#include "file_hash.hpp"
#include "strong_id.hpp"

#include <optional>
#include <string>
#include <vector>

namespace darkroom {
    inline constexpr int metadataDiscoveryVersion = 1;
    inline constexpr int rawMetadataDiscoveryVersion = 2;

    // These ordinals are persisted in catalog snapshots.
    enum class MetadataField {
        Captured,
        CameraMake,
        CameraModel,
        LensMake,
        LensModel,
        ExposureTime,
        Aperture,
        Iso,
        FocalLength,
        ExposureCompensation,
        Flash,
        Title,
        Caption,
        Creator,
        Copyright,
        Rating,
        Label,
        Keyword,
        HierarchicalKeyword,
        Latitude,
        Longitude,
        Altitude
    };

    enum class MetadataStandard { Exif, Iptc, Xmp, LibRaw };
    enum class MetadataContainer { Jpeg, Raw };
    enum class MetadataLocation { Embedded, Sidecar };
    enum class MetadataStatus { Ready, Absent, Malformed, Unavailable, Unsupported };
    // Exif SensitivityType may identify more than one ISO 12232 measurement.
    enum class SensitivityKind {
        Legacy = 0,
        StandardOutput = 1,
        RecommendedExposure = 2,
        IsoSpeed = 4
    };

    struct MetadataOrigin final {
        MetadataStandard standard;
        MetadataLocation location;
        std::string property;

        friend bool operator==(const MetadataOrigin& left, const MetadataOrigin& right)
        {
            return left.standard == right.standard && left.location == right.location
                && left.property == right.property;
        }
    };

    struct MetadataValue final {
        MetadataField field;
        // Canonical UTF-8. Capture time has an ISO calendar value, fractional digits if known,
        // and a zone suffix only when known. Numeric values use ASCII decimal or a reduced ratio.
        std::string value;
        MetadataOrigin winner;
        bool conflict { false };
        std::vector<MetadataOrigin> otherOrigins;
        SensitivityKind sensitivityKind { SensitivityKind::Legacy };
    };

    struct DiscoveredMetadata final {
        MetadataStatus status { MetadataStatus::Absent };
        std::vector<MetadataValue> values;
        bool captureSettingsMalformed { false };
    };

    struct AssetMetadataSnapshot final {
        AssetId asset;
        FileHash contentHash;
        int discoveryVersion { metadataDiscoveryVersion };
        DiscoveredMetadata metadata;
        MetadataContainer container { MetadataContainer::Jpeg };
    };

    struct ResolvedMetadataValue final {
        AssetId asset;
        MetadataContainer container;
        MetadataValue value;
    };

    struct PhotoMetadataField final {
        ResolvedMetadataValue selected;
        std::optional<ResolvedMetadataValue> companion;
    };
}
