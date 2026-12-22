#pragma once

#include "raw_preview.hpp"
#include "linear_rgb.hpp"

#include <array>

namespace afterimage::imaging {

    enum class RawCfa { Unknown, Bayer, XTrans };
    enum class RawCameraBalance { AsShot, Daylight };
    enum class RawDemosaic { Ahd, ModifiedAhd, Dcb, DcbEnhanced };
    enum class RawSourceRequest { Identify, Embedded, Thumbnail, Native, HalfSizeQualification };
    inline constexpr std::uint64_t maxRawFileBytes = 128 * 1024 * 1024;
    inline constexpr std::uint64_t maxRawThumbnailFileBytes = 16 * 1024 * 1024;
    inline constexpr std::uint64_t halfSizeQualificationLimit = 384 * 1024 * 1024;

    struct EmbeddedRawPreview final {
        unsigned width;
        unsigned height;
        unsigned bytes;
    };

    struct RawSensorMetadata final {
        RawMetadata camera;
        unsigned rawWidth;
        unsigned rawHeight;
        unsigned leftMargin;
        unsigned topMargin;
        int orientation;
        unsigned bits;
        float iso;
        RawCfa cfa;
        unsigned cfaPeriod;
        std::array<unsigned char, 36> pattern {};
        double black;
        std::array<double, 4> channelBlack {};
        unsigned blackRows;
        unsigned blackColumns;
        std::vector<double> repeatedBlack;
        std::array<double, 4> white {};
        std::array<double, 4> asShot {};
        std::array<double, 4> daylight {};
        std::array<std::array<double, 4>, 3> cameraToSrgb {};
        bool hasEmbeddedProfile;
        bool hasCameraMatrix;
        bool cameraBalanceAlreadyApplied;
        std::vector<EmbeddedRawPreview> previews;
        unsigned warnings;
    };

    struct RawLinearImage final {
        int width;
        int height;
        RawCameraBalance balance;
        std::vector<LinearRgb> pixels;
    };

    struct RawSourceResult final {
        RawStatus status { RawStatus::Unreadable };
        std::optional<RawSensorMetadata> metadata;
        std::optional<FileHash> contentHash;
        std::vector<unsigned char> embeddedJpeg;
        std::optional<RawLinearImage> image;
        std::array<double, 3> qualificationMilliseconds { }; // Unpack, normalize/pack, ROMM/orient.
        std::uint64_t qualificationEstimate { };
    };

    // Synchronous qualification only. The row reader is valid during the consumer call.
    using QualificationRowReader = std::function<bool(int, LinearRgb*, std::size_t)>;
    using QualificationRowConsumer
        = std::function<bool(int, int, const QualificationRowReader&)>;
    using RawQualificationCheckpoint = std::function<void(const char*)>;

    [[nodiscard]] RawSourceResult qualifyAhdThumbnailSource(const std::filesystem::path& path,
        const QualificationRowConsumer& rows, const RawQualificationCheckpoint& checkpoint,
        const std::function<bool()>& cancelled = {});

    [[nodiscard]] RawSourceResult processRawSource(const std::filesystem::path& path,
        RawSourceRequest request, const std::function<bool()>& cancelled = {},
        RawDemosaic bayer = RawDemosaic::Ahd);

    [[nodiscard]] bool rawMemoryFits(unsigned rawWidth, unsigned rawHeight, unsigned width,
        unsigned height, std::uint64_t fileBytes, bool x86) noexcept;
    [[nodiscard]] std::optional<std::uint64_t> halfSizeQualificationEstimate(unsigned rawWidth,
        unsigned rawHeight, unsigned width, unsigned height, std::uint64_t fileBytes) noexcept;

} // namespace afterimage::imaging
