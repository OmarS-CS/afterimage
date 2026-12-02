#pragma once

#include "raw_preview.hpp"
#include "linear_rgb.hpp"

#include <array>

namespace darkroom::imaging {

    enum class RawCfa { Unknown, Bayer, XTrans };
    enum class RawCameraBalance { AsShot, Daylight };
    enum class RawDemosaic { Ahd, ModifiedAhd, Dcb, DcbEnhanced };
    enum class RawSourceRequest { Identify, Embedded, Thumbnail, Native };
    inline constexpr std::uint64_t maxRawFileBytes = 128 * 1024 * 1024;
    inline constexpr std::uint64_t maxRawThumbnailFileBytes = 16 * 1024 * 1024;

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
    };

    [[nodiscard]] RawSourceResult processRawSource(const std::filesystem::path& path,
        RawSourceRequest request, const std::function<bool()>& cancelled = {},
        RawDemosaic bayer = RawDemosaic::Ahd);

    [[nodiscard]] bool rawMemoryFits(unsigned rawWidth, unsigned rawHeight, unsigned width,
        unsigned height, std::uint64_t fileBytes, bool x86) noexcept;

} // namespace darkroom::imaging
