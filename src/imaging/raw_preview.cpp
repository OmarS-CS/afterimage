#include "raw_preview.hpp"
#include "core/file_hasher.hpp"

#ifdef _MSC_VER
// The shared LibRaw header exposes datastream members which this adapter does
// not use. Keep the DLL-interface diagnostic enabled for Afterimage code.
#pragma warning(push)
#pragma warning(disable : 4251)
#endif
#include <libraw/libraw.h>
#ifdef _MSC_VER
#pragma warning(pop)
#endif

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <memory>
#include <new>
#include <utility>

namespace afterimage::imaging {

    namespace {
        constexpr std::uint64_t maxEncodedBytes = 128 * 1024 * 1024;
        constexpr unsigned maxEdge = 16'384;
        constexpr std::uint64_t maxRawPixels = 48'000'000;
        constexpr std::uint64_t maxBitmapPixels = 12'000'000;
        constexpr unsigned maxDecoderAllocationMiB = 256;
        constexpr std::size_t readChunk = 1024 * 1024;

        bool isCancelled(const std::function<bool()>& cancelled)
        {
            return cancelled && cancelled();
        }

        int checkProgress(void* context, LibRaw_progress, int, int)
        {
            return isCancelled(*static_cast<const std::function<bool()>*>(context)) ? 1 : 0;
        }

        bool fits(unsigned width, unsigned height, std::uint64_t pixels)
        {
            return width && height && width <= maxEdge && height <= maxEdge
                && static_cast<std::uint64_t>(width) * height <= pixels;
        }

        RawStatus decoderStatus(int code, bool identifying = false)
        {
            switch (code) {
            case LIBRAW_SUCCESS:
                return RawStatus::Ready;
            case LIBRAW_FILE_UNSUPPORTED:
                return identifying ? RawStatus::Unsupported : RawStatus::Unreadable;
            case LIBRAW_TOO_BIG:
            case LIBRAW_UNSUFFICIENT_MEMORY:
                return RawStatus::TooLarge;
            case LIBRAW_CANCELLED_BY_CALLBACK:
                return RawStatus::Cancelled;
            default:
                return RawStatus::Unreadable;
            }
        }

        template <std::size_t N> std::string readCameraName(const char (&value)[N])
        {
            return { value, std::find(value, value + N, '\0') };
        }

        RawStatus makeBitmap(LibRaw& decoder, RawInspection& result)
        {
            int width = 0;
            int height = 0;
            int colors = 0;
            int bits = 0;
            decoder.get_mem_image_format(&width, &height, &colors, &bits);
            if (width <= 0 || height <= 0 || colors != 3 || (bits != 8 && bits != 16)) {
                return RawStatus::Unreadable;
            }
            if (!fits(
                    static_cast<unsigned>(width), static_cast<unsigned>(height), maxBitmapPixels)) {
                return RawStatus::TooLarge;
            }
            // Align each RGB scanline so the frontend can read it without repacking.
            const int stride = (width * 3 * (bits / 8) + 3) & ~3;
            RawBitmap bitmap { width, height, stride, {}, {} };
            const auto bytes = static_cast<std::size_t>(stride) * height;
            void* pixels;
            if (bits == 16) {
                bitmap.linearRgb.resize(bytes / sizeof(std::uint16_t));
                pixels = bitmap.linearRgb.data();
            }
            else {
                bitmap.rgb.resize(bytes);
                pixels = bitmap.rgb.data();
            }
            const auto status = decoderStatus(decoder.copy_mem_image(pixels, stride, 0));
            if (status == RawStatus::Ready) {
                result.image = std::move(bitmap);
            }
            return status;
        }
    } // namespace

    RawInspection inspectRaw(const std::filesystem::path& path, RawRequest request,
        std::function<bool()> cancelled, RawRendition rendition)
    {
        RawInspection result { RawStatus::Unreadable, {}, {}, {} };
        try {
            if (isCancelled(cancelled)) {
                return { RawStatus::Cancelled, {}, {}, {} };
            }
            std::error_code error;
            if (!std::filesystem::is_regular_file(path, error)) {
                return { RawStatus::Unavailable, {}, {}, {} };
            }
            std::ifstream input { path, std::ios::binary | std::ios::ate };
            const std::streamoff size = input.tellg();
            if (size < 0) {
                return { RawStatus::Unavailable, {}, {}, {} };
            }
            if (static_cast<std::uint64_t>(size) > maxEncodedBytes) {
                return { RawStatus::TooLarge, {}, {}, {} };
            }
            if (size == 0) {
                return { RawStatus::Unsupported, {}, {}, {} };
            }

            // LibRaw's memory stream borrows this buffer until it is destroyed.
            std::vector<unsigned char> encoded(static_cast<std::size_t>(size));
            input.seekg(0);
            for (std::size_t offset = 0; offset < encoded.size();) {
                if (isCancelled(cancelled)) {
                    return { RawStatus::Cancelled, {}, {}, {} };
                }
                const auto count = std::min(readChunk, encoded.size() - offset);
                if (!input.read(reinterpret_cast<char*>(encoded.data() + offset),
                        static_cast<std::streamsize>(count))) {
                    return result;
                }
                offset += count;
            }

            // Hash the exact bytes before handing their storage to the decoder.
            const auto contentHash = request == RawRequest::Preview
                ? std::optional<FileHash> { hashBytes(encoded.data(), encoded.size()) }
                : std::nullopt;
            if (isCancelled(cancelled)) {
                return { RawStatus::Cancelled, {}, {}, {} };
            }
            auto decoder = std::make_unique<LibRaw>();
            decoder->set_progress_handler(checkProgress, &cancelled);
            // Preview failures are returned to the caller for display.
            decoder->set_dataerror_handler(nullptr, nullptr);
            decoder->imgdata.rawparams.max_raw_memory_mb = maxDecoderAllocationMiB;
            decoder->imgdata.params.half_size = 1;
            decoder->imgdata.params.output_bps = 8;
            decoder->imgdata.params.output_color = 1;
            if (rendition == RawRendition::LinearRgb) {
                decoder->imgdata.params.output_bps = 16;
                decoder->imgdata.params.gamm[0] = 1.0;
                decoder->imgdata.params.gamm[1] = 1.0;
                decoder->imgdata.params.no_auto_bright = 1;
            }
            result.status
                = decoderStatus(decoder->open_buffer(encoded.data(), encoded.size()), true);
            if (isCancelled(cancelled)) {
                return { RawStatus::Cancelled, {}, {}, {} };
            }
            if (result.status != RawStatus::Ready) {
                return result;
            }

            const auto& sizes = decoder->imgdata.sizes;
            if (!fits(sizes.raw_width, sizes.raw_height, maxRawPixels)
                || !fits(sizes.width, sizes.height, maxRawPixels)) {
                return { RawStatus::TooLarge, { }, { } };
            }
            const auto& camera = decoder->imgdata.idata;
            result.metadata = RawMetadata { readCameraName(camera.make),
                readCameraName(camera.model), sizes.width, sizes.height };
            if (request == RawRequest::Metadata) {
                return result;
            }

            result.status = decoderStatus(decoder->unpack());
            if (result.status == RawStatus::Ready && !isCancelled(cancelled)) {
                result.status = decoderStatus(decoder->dcraw_process());
            }
            if (result.status == RawStatus::Ready && !isCancelled(cancelled)) {
                result.status = makeBitmap(*decoder, result);
                if (result.status == RawStatus::Ready) {
                    result.contentHash = contentHash;
                }
            }
            if (isCancelled(cancelled) || result.status == RawStatus::Cancelled) {
                return { RawStatus::Cancelled, {}, {}, {} };
            }
            return result;
        }
        catch (const std::bad_alloc&) {
            result.status = RawStatus::TooLarge;
            return result;
        }
    }

} // namespace afterimage::imaging
