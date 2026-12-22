#include "raw_source.hpp"
#include "romm_rgb.hpp"
#include "core/file_hasher.hpp"

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4251)
#endif
#include <libraw/libraw.h>
#ifdef _MSC_VER
#pragma warning(pop)
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>
#include <memory>

namespace afterimage::imaging {

    namespace {
        static_assert(LIBRAW_VERSION == LIBRAW_MAKE_VERSION(0, 22, 3),
            "Requalify RAW-native-v1 before changing LibRaw versions");
        constexpr std::uint64_t mib = 1024 * 1024;
        constexpr std::uint64_t maxEmbedded = 32 * mib;
        constexpr unsigned maxEdge = 16'384;
        constexpr std::uint64_t maxPixels = 48'000'000;
        constexpr double largestDemosaicCode = 65535;

        bool validDimensions(unsigned width, unsigned height)
        {
            return width && height && width <= maxEdge && height <= maxEdge
                && static_cast<std::uint64_t>(width) * height <= maxPixels;
        }

        bool isCancelled(const std::function<bool()>& cancelled)
        {
            return cancelled && cancelled();
        }

        int progress(void* context, LibRaw_progress, int, int)
        {
            return isCancelled(*static_cast<const std::function<bool()>*>(context)) ? 1 : 0;
        }

        RawStatus status(int code)
        {
            switch (code) {
            case LIBRAW_SUCCESS: return RawStatus::Ready;
            case LIBRAW_FILE_UNSUPPORTED: return RawStatus::Unsupported;
            case LIBRAW_TOO_BIG:
            case LIBRAW_UNSUFFICIENT_MEMORY: return RawStatus::TooLarge;
            case LIBRAW_CANCELLED_BY_CALLBACK: return RawStatus::Cancelled;
            default: return RawStatus::Unreadable;
            }
        }

        template <std::size_t N> std::string fixedString(const char (&value)[N])
        {
            return { value, std::find(value, value + N, '\0') };
        }

        class RawDecoder final : public LibRaw {
        public:
            bool hasUncorrectedMosaic()
            {
                // raw2image applies a separate black correction to compressed Phase One data.
                return !is_phaseone_compressed() && !is_fuji_rotated();
            }

            void demosaic(RawCfa cfa, RawDemosaic bayer)
            {
                pre_interpolate();
                if (cfa == RawCfa::XTrans) {
                    xtrans_interpolate(3);
                    return;
                }
                switch (bayer) {
                case RawDemosaic::Ahd: ahd_interpolate(); break;
                case RawDemosaic::ModifiedAhd: aahd_interpolate(); break;
                case RawDemosaic::Dcb: dcb(0, 0); break;
                case RawDemosaic::DcbEnhanced: dcb(2, 1); break;
                }
            }

            void prepareHalfSize() { pre_interpolate(); }
        };

        RawSensorMetadata readMetadata(RawDecoder& decoder)
        {
            const auto& data = decoder.imgdata;
            const auto& sizes = data.sizes;
            const auto& color = data.color;
            RawSensorMetadata result {};
            result.camera = { fixedString(data.idata.make), fixedString(data.idata.model),
                sizes.width, sizes.height };
            result.rawWidth = sizes.raw_width;
            result.rawHeight = sizes.raw_height;
            result.leftMargin = sizes.left_margin;
            result.topMargin = sizes.top_margin;
            result.orientation = sizes.flip;
            result.bits = color.raw_bps;
            result.iso = data.other.iso_speed;
            result.hasEmbeddedProfile = color.profile_length != 0;
            result.hasCameraMatrix
                = decoder.get_internal_data_pointer()->internal_output_params.raw_color == 0;
            result.cameraBalanceAlreadyApplied = color.as_shot_wb_applied != 0;
            result.warnings = data.process_warnings;
            if (data.idata.colors == 3 && data.idata.filters == LIBRAW_XTRANS) {
                result.cfa = RawCfa::XTrans;
                result.cfaPeriod = 6;
            }
            else if (data.idata.colors == 3 && data.idata.filters > 1000) {
                const auto channel = [&](int row, int col) {
                    const int c = decoder.COLOR(row, col);
                    return c == 3 ? 1 : c;
                };
                const auto red = (channel(0, 0) == 0) + (channel(0, 1) == 0)
                    + (channel(1, 0) == 0) + (channel(1, 1) == 0);
                const auto blue = (channel(0, 0) == 2) + (channel(0, 1) == 2)
                    + (channel(1, 0) == 2) + (channel(1, 1) == 2);
                bool bayer = red == 1 && blue == 1 && channel(0, 0) != channel(0, 1)
                    && channel(1, 0) != channel(1, 1) && channel(0, 0) != channel(1, 0)
                    && channel(0, 1) != channel(1, 1);
                for (int y = 0; y < 8 && bayer; ++y) {
                    for (int x = 0; x < 2 && bayer; ++x) {
                        bayer = channel(y, x) == channel(y % 2, x);
                    }
                }
                if (bayer) {
                    result.cfa = RawCfa::Bayer;
                    result.cfaPeriod = 2;
                }
            }
            for (unsigned y = 0; y < result.cfaPeriod; ++y) {
                for (unsigned x = 0; x < result.cfaPeriod; ++x) {
                    result.pattern[y * result.cfaPeriod + x] = static_cast<unsigned char>(
                        decoder.COLOR(static_cast<int>(y), static_cast<int>(x)));
                }
            }
            if (result.cfa == RawCfa::XTrans
                && (std::count(result.pattern.begin(), result.pattern.end(), 0) != 8
                    || std::count(result.pattern.begin(), result.pattern.end(), 1) != 20
                    || std::count(result.pattern.begin(), result.pattern.end(), 2) != 8)) {
                result.cfa = RawCfa::Unknown;
                result.cfaPeriod = 0;
            }

            const auto& levels = color.dng_levels;
            const bool preciseBlack = data.idata.dng_version && color.black == levels.dng_black
                && std::equal(color.cblack, color.cblack + LIBRAW_CBLACK_SIZE, levels.dng_cblack);
            result.black = preciseBlack ? static_cast<double>(levels.dng_fblack) : color.black;
            result.blackRows = color.cblack[4];
            result.blackColumns = color.cblack[5];
            const auto corrections = static_cast<std::uint64_t>(result.blackRows)
                * result.blackColumns;
            if (corrections <= LIBRAW_CBLACK_SIZE - 6) {
                for (std::size_t i = 0; i < corrections; ++i) {
                    result.repeatedBlack.push_back(preciseBlack
                        ? static_cast<double>(levels.dng_fcblack[6 + i]) : color.cblack[6 + i]);
                }
            }
            for (int channel = 0; channel < 4; ++channel) {
                result.channelBlack[channel] = preciseBlack
                    ? static_cast<double>(levels.dng_fcblack[channel]) : color.cblack[channel];
                result.white[channel] = data.idata.dng_version && levels.dng_whitelevel[channel]
                    ? levels.dng_whitelevel[channel] : color.maximum;
                result.asShot[channel] = color.cam_mul[channel];
                result.daylight[channel] = color.pre_mul[channel];
                for (int i = 0; i < 3; ++i) {
                    result.cameraToSrgb[i][channel] = color.rgb_cam[i][channel];
                }
            }
            for (int i = 0; i < data.thumbs_list.thumbcount && i < LIBRAW_THUMBNAIL_MAXCOUNT; ++i) {
                const auto& thumb = data.thumbs_list.thumblist[i];
                result.previews.push_back({ thumb.twidth, thumb.theight, thumb.tlength });
            }
            if (result.previews.empty() && data.thumbnail.tlength) {
                result.previews.push_back({ data.thumbnail.twidth, data.thumbnail.theight,
                    data.thumbnail.tlength });
            }
            return result;
        }

        bool validMatrix(const RawSensorMetadata& metadata)
        {
            const auto& m = metadata.cameraToSrgb;
            for (const auto& row : m) {
                for (int c = 0; c < 3; ++c) {
                    if (!std::isfinite(row[c]) || std::abs(row[c]) > 32) {
                        return false;
                    }
                }
            }
            const double det = m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1])
                - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0])
                + m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
            return std::abs(det) >= 1e-6;
        }

        bool normalizeBalance(std::array<double, 4>& gains)
        {
            if (!std::all_of(gains.begin(), gains.begin() + 3,
                    [](double value) { return std::isfinite(value) && value > 0; })) {
                return false;
            }
            if (!std::isfinite(gains[3]) || gains[3] <= 0) {
                gains[3] = gains[1];
            }
            const double green = gains[1];
            for (auto& gain : gains) {
                gain /= green;
                if (gain < 1.0 / 32 || gain > 32) {
                    return false;
                }
            }
            return true;
        }

        bool validLevels(const RawSensorMetadata& m)
        {
            const auto count = static_cast<std::uint64_t>(m.blackRows) * m.blackColumns;
            if (count != m.repeatedBlack.size() || (m.blackRows == 0) != (m.blackColumns == 0)
                || !std::isfinite(m.black)) {
                return false;
            }
            for (unsigned c = 0; c < 4; ++c) {
                const auto valid = [&](double correction) {
                    const double black = m.black + m.channelBlack[c] + correction;
                    return std::isfinite(black) && black >= -65535 && m.white[c] <= 65535
                        && m.white[c] > 0 && m.white[c] - black >= 1;
                };
                if (m.repeatedBlack.empty() ? !valid(0)
                    : !std::all_of(m.repeatedBlack.begin(), m.repeatedBlack.end(), valid)) {
                    return false;
                }
            }
            return true;
        }

        double balancedSample(const RawSensorMetadata& m, const std::array<double, 4>& gains,
            unsigned y, unsigned x, unsigned c, unsigned sample)
        {
            const auto repeat = m.repeatedBlack.empty()
                ? 0
                : m.repeatedBlack[(y % m.blackRows) * m.blackColumns + x % m.blackColumns];
            const auto black = m.black + m.channelBlack[c] + repeat;
            return std::max(0.0, (sample - black) / (m.white[c] - black) * gains[c]);
        }

        std::optional<std::uint64_t> ahdQualificationEstimate(unsigned rawWidth,
            unsigned rawHeight, unsigned width, unsigned height, std::uint64_t encodedSize)
        {
            if (!validDimensions(rawWidth, rawHeight) || !validDimensions(width, height)
                || width > rawWidth || height > rawHeight || encodedSize > maxRawFileBytes) {
                return {};
            }
            const auto sensor = static_cast<std::uint64_t>(rawWidth) * (rawHeight + 8);
            const auto active = static_cast<std::uint64_t>(width) * height;
            const auto mosaic = 2 * sensor + 64 * (rawHeight + 8);
            // Full packed image, one pinned AHD scratch tile and process/worker reserve.
            constexpr std::uint64_t tile = 26ull * LIBRAW_AHD_TILE * LIBRAW_AHD_TILE;
            return 96 * mib + mosaic
                + std::max(encodedSize + 4 * sensor, 8 * active + tile);
        }

        RawStatus buildNative(RawDecoder& decoder, RawSourceResult& result, RawDemosaic bayer,
            std::vector<unsigned char>& encoded, const std::function<bool()>& cancelled,
            const QualificationRowConsumer& consumeRows, const RawQualificationCheckpoint& checkpoint)
        {
            const auto mark = [&](const char* stage) {
                if (checkpoint)
                    checkpoint(stage);
            };
            const auto fits = [&](unsigned rawWidth, unsigned rawHeight, unsigned width, unsigned height) {
                if (!consumeRows)
                    return rawMemoryFits(rawWidth, rawHeight, width, height, encoded.size(),
                        sizeof(void*) == 4);
                const auto estimate = ahdQualificationEstimate(rawWidth, rawHeight, width, height,
                    encoded.size());
                result.qualificationEstimate = estimate.value_or(0);
                return estimate && *estimate <= halfSizeQualificationLimit;
            };
            if (result.metadata->cfa == RawCfa::Unknown || !decoder.hasUncorrectedMosaic()) {
                return RawStatus::Unsupported;
            }
            const auto& initial = *result.metadata;
            if (consumeRows && initial.cfa != RawCfa::Bayer)
                return RawStatus::Unsupported;
            if (!fits(initial.rawWidth, initial.rawHeight, initial.camera.width,
                    initial.camera.height)) {
                return RawStatus::TooLarge;
            }
            const auto unpacked = status(decoder.unpack());
            mark("unpack");
            if (unpacked != RawStatus::Ready) {
                return unpacked;
            }
            if (decoder.error_count() != 0) {
                return RawStatus::Unreadable;
            }
            if (!decoder.imgdata.rawdata.raw_image) {
                return RawStatus::Unsupported;
            }
            const auto& sizes = decoder.imgdata.rawdata.sizes;
            if (!fits(sizes.raw_width, sizes.raw_height, sizes.width, sizes.height)) {
                return RawStatus::TooLarge;
            }
            if (sizes.width < 16 || sizes.height < 16 || sizes.flip < 0 || sizes.flip > 7
                || sizes.pixel_aspect != 1.0
                || sizes.width + sizes.left_margin > sizes.raw_width
                || sizes.height + sizes.top_margin > sizes.raw_height
                || sizes.raw_pitch % 2 || sizes.raw_pitch < 2u * sizes.raw_width
                || sizes.raw_pitch > 2u * sizes.raw_width + 64) {
                return RawStatus::Unsupported;
            }
            if (consumeRows) {
                if (decoder.imgdata.idata.colors != 3 || decoder.imgdata.rawdata.color3_image
                    || decoder.imgdata.rawdata.color4_image || decoder.imgdata.rawdata.float_image
                    || decoder.imgdata.rawdata.float3_image || decoder.imgdata.rawdata.float4_image)
                    return RawStatus::Unsupported;
                result.contentHash = hashBytes(encoded.data(), encoded.size());
                decoder.recycle_datastream();
                std::vector<unsigned char>().swap(encoded);
                mark("release-encoded");
            }
            const auto copied = status(decoder.raw2image());
            mark("pack");
            if (copied != RawStatus::Ready) {
                return copied;
            }
            result.metadata = readMetadata(decoder);
            const auto& m = *result.metadata;
            if (m.cameraBalanceAlreadyApplied) {
                return RawStatus::Unsupported;
            }
            auto gains = m.asShot;
            auto balance = RawCameraBalance::AsShot;
            if (!normalizeBalance(gains)) {
                gains = m.daylight;
                balance = RawCameraBalance::Daylight;
                if (!normalizeBalance(gains)) {
                    return RawStatus::Unreadable;
                }
            }
            if (m.cfa == RawCfa::Unknown || !m.hasCameraMatrix || !validLevels(m) || !validMatrix(m)) {
                return RawStatus::Unreadable;
            }

            auto* mosaic = decoder.imgdata.image;
            const auto width = m.camera.width;
            const auto height = m.camera.height;
            const auto normalized = [&](unsigned y, unsigned x, unsigned c, unsigned sample) {
                return balancedSample(m, gains, y, x, c, sample);
            };
            // The pinned demosaicers consume unsigned 16-bit samples. Reserve their
            // range for the largest measured value without clipping at nominal white.
            double ceiling = 1.0;
            for (unsigned y = 0; y < height; ++y) {
                if (isCancelled(cancelled)) return RawStatus::Cancelled;
                for (unsigned x = 0; x < width; ++x) {
                    const unsigned c = m.pattern[(y % m.cfaPeriod) * m.cfaPeriod + x % m.cfaPeriod];
                    const auto pixel = static_cast<std::size_t>(y) * width + x;
                    ceiling = std::max(ceiling, normalized(y, x, c, mosaic[pixel][c]));
                }
            }
            const double scale = largestDemosaicCode / (1.25 * ceiling);
            for (unsigned y = 0; y < height; ++y) {
                if (isCancelled(cancelled)) return RawStatus::Cancelled;
                for (unsigned x = 0; x < width; ++x) {
                    const unsigned c = m.pattern[(y % m.cfaPeriod) * m.cfaPeriod + x % m.cfaPeriod];
                    const auto pixel = static_cast<std::size_t>(y) * width + x;
                    mosaic[pixel][c] = static_cast<unsigned short>(
                        std::lround(normalized(y, x, c, mosaic[pixel][c]) * scale));
                }
            }

            mark("normalize");
            decoder.demosaic(m.cfa, bayer);
            mark("demosaic");
            mosaic = decoder.imgdata.image;
            const auto flip = m.orientation;
            const auto outWidth = flip & 4 ? height : width;
            const auto outHeight = flip & 4 ? width : height;
            const auto readRow = [&](int row, LinearRgb* output, std::size_t count) {
                if (isCancelled(cancelled) || row < 0 || static_cast<unsigned>(row) >= outHeight
                    || count != outWidth)
                    return false;
                const auto y = static_cast<unsigned>(row);
                for (unsigned x = 0; x < outWidth; ++x) {
                    const unsigned srcY = flip & 4 ? x : y;
                    const unsigned srcX = flip & 4 ? y : x;
                    const auto index = static_cast<std::size_t>(flip & 2 ? height - 1 - srcY : srcY)
                        * width + (flip & 1 ? width - 1 - srcX : srcX);
                    const auto& pixel = mosaic[index];
                    const auto channel = [&](const auto& row) {
                        return static_cast<float>((row[0] * pixel[0] + row[1] * pixel[1]
                            + row[2] * pixel[2]) / scale);
                    };
                    output[x] = linearSrgbToRomm(
                        { channel(m.cameraToSrgb[0]), channel(m.cameraToSrgb[1]),
                            channel(m.cameraToSrgb[2]) });
                }
                return true;
            };
            if (consumeRows) {
                const bool complete = consumeRows(static_cast<int>(outWidth),
                    static_cast<int>(outHeight), readRow);
                mark("consume");
                return complete ? RawStatus::Ready : RawStatus::Cancelled;
            }
            RawLinearImage output { static_cast<int>(outWidth), static_cast<int>(outHeight),
                balance, {} };
            output.pixels.resize(static_cast<std::size_t>(outWidth) * outHeight);
            mark("allocate-romm");
            for (unsigned y = 0; y < outHeight; ++y) {
                if (!readRow(static_cast<int>(y), output.pixels.data() + std::size_t(y) * outWidth,
                        outWidth))
                    return RawStatus::Cancelled;
            }
            mark("orient-romm");
            result.image.emplace(std::move(output));
            return RawStatus::Ready;
        }

        RawStatus buildHalfSizeCandidate(RawDecoder& decoder, RawSourceResult& result,
            std::uint64_t encodedSize, const std::function<bool()>& cancelled)
        {
            using Clock = std::chrono::steady_clock;
            const auto elapsed = [](auto start) {
                return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
            };
            const auto estimate = [&](const auto& metadata) {
                return halfSizeQualificationEstimate(metadata.rawWidth, metadata.rawHeight,
                    metadata.camera.width, metadata.camera.height, encodedSize);
            };
            const auto admitted = [&](const auto& metadata) {
                const auto bytes = estimate(metadata);
                result.qualificationEstimate = bytes.value_or(0);
                return bytes && *bytes <= halfSizeQualificationLimit;
            };
            if (result.metadata->cfa == RawCfa::Unknown || !decoder.hasUncorrectedMosaic())
                return RawStatus::Unsupported;
            if (!admitted(*result.metadata))
                return RawStatus::TooLarge;
            auto start = Clock::now();
            const auto unpacked = status(decoder.unpack());
            result.qualificationMilliseconds[0] = elapsed(start);
            if (unpacked != RawStatus::Ready)
                return unpacked;
            if (decoder.error_count() != 0)
                return RawStatus::Unreadable;
            const auto& raw = decoder.imgdata.rawdata;
            const auto& sizes = raw.sizes;
            if (!raw.raw_image || raw.color3_image || raw.color4_image || raw.float_image
                || raw.float3_image || raw.float4_image || sizes.width < 16 || sizes.height < 16
                || sizes.flip < 0 || sizes.flip > 7 || sizes.pixel_aspect != 1.0
                || sizes.width + sizes.left_margin > sizes.raw_width
                || sizes.height + sizes.top_margin > sizes.raw_height || sizes.raw_pitch % 2
                || sizes.raw_pitch < 2u * sizes.raw_width
                || sizes.raw_pitch > 2u * sizes.raw_width + 64)
                return RawStatus::Unsupported;

            result.metadata = readMetadata(decoder);
            const auto& m = *result.metadata;
            if (!admitted(m) || sizes.raw_width != m.rawWidth || sizes.raw_height != m.rawHeight
                || sizes.width != m.camera.width || sizes.height != m.camera.height)
                return RawStatus::TooLarge;
            if (m.cfa == RawCfa::Unknown || m.cameraBalanceAlreadyApplied || !m.hasCameraMatrix
                || !validLevels(m) || !validMatrix(m))
                return RawStatus::Unsupported;
            auto gains = m.asShot;
            auto balance = RawCameraBalance::AsShot;
            if (!normalizeBalance(gains)) {
                gains = m.daylight;
                balance = RawCameraBalance::Daylight;
                if (!normalizeBalance(gains))
                    return RawStatus::Unreadable;
            }

            start = Clock::now();
            const unsigned width = sizes.width;
            const unsigned height = sizes.height;
            const unsigned halfWidth = (width + 1) / 2;
            const unsigned halfHeight = (height + 1) / 2;
            const auto site = [&](unsigned y, unsigned x) -> unsigned short& {
                return raw.raw_image[static_cast<std::size_t>(y + sizes.top_margin)
                        * (sizes.raw_pitch / 2)
                    + x + sizes.left_margin];
            };
            const auto channel = [&](unsigned y, unsigned x) -> unsigned {
                return m.pattern[(y % m.cfaPeriod) * m.cfaPeriod + x % m.cfaPeriod];
            };
            double ceiling = 1.0;
            for (unsigned y = 0; y < height; ++y) {
                if (isCancelled(cancelled))
                    return RawStatus::Cancelled;
                for (unsigned x = 0; x < width; ++x)
                    ceiling = std::max(
                        ceiling, balancedSample(m, gains, y, x, channel(y, x), site(y, x)));
            }
            const double scale = largestDemosaicCode / (1.25 * ceiling);
            for (unsigned y = 0; y < height; ++y) {
                if (isCancelled(cancelled))
                    return RawStatus::Cancelled;
                for (unsigned x = 0; x < width; ++x)
                    site(y, x) = static_cast<unsigned short>(std::lround(
                        balancedSample(m, gains, y, x, channel(y, x), site(y, x)) * scale));
            }
            const auto packed = status(decoder.raw2image());
            if (packed != RawStatus::Ready)
                return packed;
            if (decoder.imgdata.sizes.iwidth != halfWidth
                || decoder.imgdata.sizes.iheight != halfHeight)
                return RawStatus::Unsupported;
            decoder.prepareHalfSize();
            result.qualificationMilliseconds[1] = elapsed(start);

            start = Clock::now();
            const auto flip = sizes.flip;
            const auto outWidth = flip & 4 ? halfHeight : halfWidth;
            const auto outHeight = flip & 4 ? halfWidth : halfHeight;
            RawLinearImage output { static_cast<int>(outWidth), static_cast<int>(outHeight),
                balance, { } };
            output.pixels.resize(static_cast<std::size_t>(outWidth) * outHeight);
            for (unsigned y = 0; y < outHeight; ++y) {
                if (isCancelled(cancelled))
                    return RawStatus::Cancelled;
                for (unsigned x = 0; x < outWidth; ++x) {
                    const auto row = flip & 4 ? x : y;
                    const auto col = flip & 4 ? y : x;
                    const auto sy = flip & 2 ? halfHeight - 1 - row : row;
                    const auto sx = flip & 1 ? halfWidth - 1 - col : col;
                    const auto& pixel
                        = decoder.imgdata.image[static_cast<std::size_t>(sy) * halfWidth + sx];
                    double rgb[] = { static_cast<double>(pixel[0]), static_cast<double>(pixel[1]),
                        static_cast<double>(pixel[2]) };
                    if (m.cfa == RawCfa::Bayer) {
                        // Read both green sites even when the CFA uses the same slot.
                        // An odd edge repeats the nearest site of the same CFA phase.
                        rgb[1] = 0;
                        for (unsigned dy = 0; dy < 2; ++dy) {
                            for (unsigned dx = 0; dx < 2; ++dx) {
                                auto ry = 2 * sy + dy;
                                auto rx = 2 * sx + dx;
                                if (ry >= height)
                                    ry -= 2;
                                if (rx >= width)
                                    rx -= 2;
                                const auto c = channel(ry, rx);
                                if (c == 1 || c == 3)
                                    rgb[1] += site(ry, rx) / 2.0;
                                else if (2 * sy + dy >= height || 2 * sx + dx >= width)
                                    rgb[c] = site(ry, rx);
                            }
                        }
                    }
                    const auto convert = [&](const auto& r) {
                        return static_cast<float>(
                            (r[0] * rgb[0] + r[1] * rgb[1] + r[2] * rgb[2]) / scale);
                    };
                    output.pixels[static_cast<std::size_t>(y) * outWidth + x]
                        = linearSrgbToRomm({ convert(m.cameraToSrgb[0]), convert(m.cameraToSrgb[1]),
                            convert(m.cameraToSrgb[2]) });
                }
            }
            result.qualificationMilliseconds[2] = elapsed(start);
            result.image.emplace(std::move(output));
            return RawStatus::Ready;
        }

        void extractEmbedded(RawDecoder& decoder, RawSourceResult& result)
        {
            // Only unpack bounded JPEG thumbnails. Other tagged encodings remain metadata.
            auto& data = decoder.imgdata;
            const auto limit = std::min(data.thumbs_list.thumbcount, LIBRAW_THUMBNAIL_MAXCOUNT);
            std::vector<int> candidates;
            for (int i = 0; i < limit; ++i) {
                const auto& thumb = data.thumbs_list.thumblist[i];
                if (thumb.tformat == LIBRAW_INTERNAL_THUMBNAIL_JPEG && thumb.tlength
                    && thumb.tlength <= maxEmbedded) {
                    candidates.push_back(i);
                }
            }
            std::stable_sort(candidates.begin(), candidates.end(), [&](int a, int b) {
                return data.thumbs_list.thumblist[a].tlength > data.thumbs_list.thumblist[b].tlength;
            });
            for (const int i : candidates) {
                if (decoder.unpack_thumb_ex(i) != LIBRAW_SUCCESS) continue;
                const auto& thumb = data.thumbnail;
                if (thumb.tformat == LIBRAW_THUMBNAIL_JPEG && thumb.thumb && thumb.tlength
                    && thumb.tlength <= maxEmbedded) {
                    result.embeddedJpeg.assign(thumb.thumb, thumb.thumb + thumb.tlength);
                    return;
                }
            }
        }
    } // namespace

    bool rawMemoryFits(unsigned rawWidth, unsigned rawHeight, unsigned width, unsigned height,
        std::uint64_t fileBytes, bool x86) noexcept
    {
        if (fileBytes > maxRawFileBytes || !validDimensions(rawWidth, rawHeight)
            || !validDimensions(width, height)) {
            return false;
        }
        const auto rawPixels = static_cast<std::uint64_t>(rawWidth) * rawHeight;
        const auto visiblePixels = static_cast<std::uint64_t>(width) * height;
        // Allow unpack buffers, LibRaw demosaic scratch, floats, output, and runtime overhead.
        const auto concurrentOutput = x86 ? 160 * mib : 704 * mib;
        const auto peak = fileBytes + 16 * rawPixels + 48 * visiblePixels + 96 * mib
            + concurrentOutput;
        return peak <= (x86 ? 768 : 4096) * mib;
    }

    std::optional<std::uint64_t> halfSizeQualificationEstimate(unsigned rawWidth,
        unsigned rawHeight, unsigned width, unsigned height, std::uint64_t fileBytes) noexcept
    {
        if (fileBytes > maxRawFileBytes || !validDimensions(rawWidth, rawHeight)
            || !validDimensions(width, height) || width > rawWidth || height > rawHeight)
            return { };
        const auto raw = static_cast<std::uint64_t>(rawWidth) * (rawHeight + 8);
        const auto halfWidth = (width + 1) / 2;
        const auto halfHeight = (height + 1) / 2;
        const auto packed = 8 * static_cast<std::uint64_t>(halfWidth + 6) * (halfHeight + 6);
        const auto romm = 12 * static_cast<std::uint64_t>(halfWidth) * halfHeight;
        // Full mosaic with pitch allowance, codec scratch (including CRX planes),
        // or packed mosaic plus reduced ROMM, with a shared process reserve.
        const auto mosaic = 2 * raw + 64 * (rawHeight + 8);
        return fileBytes + mosaic + std::max(4 * raw, packed + romm) + 96 * mib;
    }

    static RawSourceResult processRaw(const std::filesystem::path& path, RawSourceRequest request,
        const std::function<bool()>& cancelled, RawDemosaic bayer,
        const QualificationRowConsumer& consumeRows, const RawQualificationCheckpoint& checkpoint)
    {
        RawSourceResult result;
        try {
            std::error_code error;
            if (!std::filesystem::is_regular_file(path, error)) {
                result.status = RawStatus::Unavailable;
                return result;
            }
            std::ifstream input { path, std::ios::binary | std::ios::ate };
            const auto size = static_cast<std::streamoff>(input.tellg());
            const auto byteLimit = request == RawSourceRequest::Thumbnail ? maxRawThumbnailFileBytes
                                                                          : maxRawFileBytes;
            if (size <= 0 || static_cast<std::uint64_t>(size) > byteLimit) {
                result.status = size < 0 ? RawStatus::Unavailable
                    : size == 0 ? RawStatus::Unsupported : RawStatus::TooLarge;
                return result;
            }
            std::vector<unsigned char> encoded(static_cast<std::size_t>(size));
            input.seekg(0);
            for (std::size_t offset = 0; offset < encoded.size();) {
                if (isCancelled(cancelled)) {
                    result.status = RawStatus::Cancelled;
                    return result;
                }
                const auto count = std::min(static_cast<std::size_t>(mib), encoded.size() - offset);
                if (!input.read(reinterpret_cast<char*>(encoded.data() + offset),
                        static_cast<std::streamsize>(count))) {
                    return result;
                }
                offset += count;
            }
            input.close();
            if (checkpoint)
                checkpoint("read");
            if (LibRaw::versionNumber() != LIBRAW_VERSION) {
                result.status = RawStatus::Unsupported;
                return result;
            }
            auto decoder = std::make_unique<RawDecoder>();
            decoder->set_progress_handler(progress, const_cast<std::function<bool()>*>(&cancelled));
            decoder->set_dataerror_handler(nullptr, nullptr);
            decoder->imgdata.rawparams.max_raw_memory_mb = sizeof(void*) == 4 ? 256 : 768;
            if (request == RawSourceRequest::HalfSizeQualification) {
                decoder->imgdata.params.half_size = 1;
                decoder->imgdata.rawparams.max_raw_memory_mb = 192;
            }
            if (consumeRows)
                decoder->imgdata.rawparams.max_raw_memory_mb = 192;
            result.status = status(decoder->open_buffer(encoded.data(), encoded.size()));
            if (checkpoint)
                checkpoint("identify");
            if (result.status != RawStatus::Ready) return result;
            result.metadata = readMetadata(*decoder);
            if (request == RawSourceRequest::Native) {
                result.status
                    = buildNative(*decoder, result, bayer, encoded, cancelled, consumeRows, checkpoint);
            }
            else if (request == RawSourceRequest::HalfSizeQualification) {
                result.status = buildHalfSizeCandidate(*decoder, result, encoded.size(), cancelled);
            }
            else if (request == RawSourceRequest::Embedded || request == RawSourceRequest::Thumbnail) {
                extractEmbedded(*decoder, result);
                result.status = result.embeddedJpeg.empty() ? RawStatus::Unsupported : RawStatus::Ready;
            }
            if (isCancelled(cancelled)) {
                result.status = RawStatus::Cancelled;
                result.image.reset();
                result.embeddedJpeg.clear();
            }
            if (result.status != RawStatus::Ready)
                result.contentHash.reset();
            if (!result.contentHash && result.status == RawStatus::Ready
                && (request == RawSourceRequest::Embedded || request == RawSourceRequest::Native
                    || request == RawSourceRequest::Thumbnail
                    || request == RawSourceRequest::HalfSizeQualification)) {
                result.contentHash = hashBytes(encoded.data(), encoded.size());
            }
        }
        catch (const std::bad_alloc&) {
            result.status = RawStatus::TooLarge;
        }
        catch (LibRaw_exceptions exception) {
            result.status = exception == LIBRAW_EXCEPTION_CANCELLED_BY_CALLBACK
                ? RawStatus::Cancelled : (exception == LIBRAW_EXCEPTION_ALLOC
                || exception == LIBRAW_EXCEPTION_TOOBIG || exception == LIBRAW_EXCEPTION_MEMPOOL)
                ? RawStatus::TooLarge : RawStatus::Unreadable;
        }
        if (checkpoint)
            checkpoint("release-decoder");
        return result;
    }

    RawSourceResult processRawSource(const std::filesystem::path& path, RawSourceRequest request,
        const std::function<bool()>& cancelled, RawDemosaic bayer)
    {
        return processRaw(path, request, cancelled, bayer, {}, {});
    }

    RawSourceResult qualifyAhdThumbnailSource(const std::filesystem::path& path,
        const QualificationRowConsumer& rows, const RawQualificationCheckpoint& checkpoint,
        const std::function<bool()>& cancelled)
    {
        return processRaw(path, RawSourceRequest::Native, cancelled, RawDemosaic::Ahd,
            rows, checkpoint);
    }

} // namespace afterimage::imaging
