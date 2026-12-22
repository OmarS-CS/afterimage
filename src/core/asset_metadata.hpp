#pragma once

#include "file_hash.hpp"
#include "strong_id.hpp"

#include <optional>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace afterimage {
    inline constexpr int metadataDiscoveryVersion = 1;
    inline constexpr int rawMetadataDiscoveryVersion = 3;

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

    enum class LensIdentity { Unknown, Standard, MakerNote, UnqualifiedId, Ambiguous, QualifiedId };
    // These keys are persisted. Numeric observations are unsigned decimal text.
    enum class LensEvidenceKey {
        State,
        Malformed,
        MakerNoteModel,
        LensId,
        CameraId,
        CameraMount,
        LensMount,
        CameraFormat,
        LensFormat,
        MinFocal,
        MaxFocal,
        MaxApertureAtMin,
        MaxApertureAtMax,
        TeleconverterId,
        Teleconverter,
        AdapterId,
        Adapter,
        AttachmentId,
        Attachment
    };

    struct LensEvidence final {
        LensIdentity identity { LensIdentity::Unknown };
        bool malformed { false };
        std::vector<std::pair<LensEvidenceKey, std::string>> observations;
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

    inline constexpr int sidecarDiscoveryVersion = 1;
    enum class SidecarStatus { Ready, Missing, Malformed, Unavailable, Ambiguous };

    struct SidecarMetadata final {
        SidecarStatus status { SidecarStatus::Ready };
        // A row with an empty value claims the property without supplying a value.
        std::vector<MetadataValue> values;
    };

    struct SidecarSnapshot final {
        std::filesystem::path path;
        std::optional<FileHash> contentHash;
        int discoveryVersion { sidecarDiscoveryVersion };
        SidecarMetadata metadata;
    };

    constexpr bool isSidecarDescriptiveField(MetadataField field)
    {
        return field >= MetadataField::Title && field <= MetadataField::Keyword;
    }

    struct DiscoveredMetadata final {
        MetadataStatus status { MetadataStatus::Absent };
        std::vector<MetadataValue> values;
        bool captureSettingsMalformed { false };
        std::optional<LensEvidence> lens { };
        std::optional<SidecarStatus> sidecarStatus { };
        std::vector<MetadataValue> sidecarEmbeddedCandidates { };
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

    struct PhotoLensMetadata final {
        std::optional<AssetMetadataSnapshot> raw;
        std::optional<AssetMetadataSnapshot> companion;
        std::vector<PhotoMetadataField> fields;
    };
}
