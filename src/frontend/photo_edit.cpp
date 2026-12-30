#include "photo_edit.hpp"
#include "export_file.hpp"
#include "managed_render.hpp"
#include "imaging/jpeg_icc.hpp"
#include "imaging/linear_rgb.hpp"
#include "imaging/scanline_edits.hpp"
#include "imaging/romm_rgb.hpp"
#include "core/file_hasher.hpp"
#include "core/preview_memory.hpp"

#include <QColorSpace>
#include <QFile>
#include <QImageReader>
#include <QImageWriter>
#include <QRgba64>
#include <QThread>

#include <algorithm>
#include <stdexcept>
#include <system_error>
#include <utility>

namespace afterimage::frontend {

    namespace {
        const QColorSpace srgb { QColorSpace::SRgb };

        QImage legacyRender(
            QImage image, ExposureAdjustment exposure, imaging::RgbHistogram* histogram,
            UserRotation rotation, HighlightsShadows controls, SaturationVibrance chroma)
        {
            const bool preserveOriginal = exposure.tenths() == 0 && controls.neutral() && chroma.neutral();
            const bool rotated = rotation != UserRotation::Identity;
            if (preserveOriginal && !histogram && !rotated) {
                return image;
            }
            const auto levels = imaging::legacyExposureLevels(exposure);
            auto rgb = preserveOriginal ? image.convertToFormat(QImage::Format_RGB888)
                                        : std::move(image).convertToFormat(QImage::Format_RGB888);
            if (rgb.isNull()) {
                return {};
            }
            const auto editPixel = [&](const unsigned char* input, unsigned char* output) {
                const auto& red = levels[input[0]];
                const auto& green = levels[input[1]];
                const auto& blue = levels[input[2]];
                if (controls.neutral() && chroma.neutral()) {
                    if (histogram) histogram->add(red.linear, green.linear, blue.linear);
                    if (output) {
                        output[0] = red.encoded;
                        output[1] = green.encoded;
                        output[2] = blue.encoded;
                    }
                    return;
                }
                imaging::LinearRgb pixel { static_cast<float>(red.linear),
                    static_cast<float>(green.linear), static_cast<float>(blue.linear) };
                imaging::applyHighlightsShadows(&pixel, 1, controls, true);
                imaging::applySaturationVibrance(&pixel, 1, chroma, true);
                if (histogram) histogram->add(pixel.red, pixel.green, pixel.blue);
                output[0] = imaging::encodeSrgb8(pixel.red);
                output[1] = imaging::encodeSrgb8(pixel.green);
                output[2] = imaging::encodeSrgb8(pixel.blue);
            };
            if (rotated) {
                QImage output(swapsAxes(rotation) ? rgb.size().transposed() : rgb.size(), QImage::Format_RGB888);
                if (output.isNull())
                    return {};
                for (int y = 0; y < output.height(); ++y) {
                    if (QThread::currentThread()->isInterruptionRequested()) return {};
                    auto* bytes = output.scanLine(y);
                    for (int x = 0; x < output.width(); ++x) {
                        const auto pixel = rotationSourcePixel(x, y, rgb.width(), rgb.height(), rotation);
                        const auto* input = rgb.constScanLine(pixel.y) + pixel.x * 3;
                        editPixel(input, preserveOriginal ? nullptr : bytes);
                        if (preserveOriginal) std::copy_n(input, 3, bytes);
                        bytes += 3;
                    }
                }
                output.setColorSpace(rgb.colorSpace());
                return output;
            }
            for (int y = 0; y < rgb.height(); ++y) {
                if (QThread::currentThread()->isInterruptionRequested()) {
                    return {};
                }
                auto* output = preserveOriginal ? nullptr : rgb.scanLine(y);
                const auto* input = rgb.constScanLine(y);
                for (int x = 0; x < rgb.width() * 3; x += 3) {
                    editPixel(input + x, output ? output + x : nullptr);
                }
            }
            return preserveOriginal ? image : rgb;
        }

        QImage linearRender(QImage image, bool linearInput, EditRecipe recipe,
            imaging::RgbHistogram* histogram)
        {
            if (!linearInput) {
                image = std::move(image).convertToFormat(QImage::Format_RGB888);
            }
            QImage output { swapsAxes(recipe.rotation) ? image.size().transposed() : image.size(), QImage::Format_RGB888 };
            if (output.isNull()) {
                return {};
            }
            static const auto jpegLevels = [] {
                std::array<float, 256> levels {};
                for (std::size_t i = 0; i < levels.size(); ++i) {
                    levels[i] = imaging::decodeSrgb(static_cast<float>(i) / 255.0f);
                }
                return levels;
            }();
            // One scanline bounds the floating-point storage for full-size x86 exports.
            std::vector<imaging::LinearRgb> row(static_cast<std::size_t>(output.width()));
            const imaging::ScanlineEdits edits { recipe };
            for (int y = 0; y < output.height(); ++y) {
                if (QThread::currentThread()->isInterruptionRequested()) {
                    return {};
                }
                if (recipe.rotation != UserRotation::Identity) {
                    for (int x = 0; x < output.width(); ++x) {
                        const auto point = rotationSourcePixel(x, y, image.width(), image.height(), recipe.rotation);
                        if (linearInput) {
                            const auto pixel = reinterpret_cast<const QRgba64*>(image.constScanLine(point.y))[point.x];
                            row[x] = { pixel.red() / 65535.0f, pixel.green() / 65535.0f, pixel.blue() / 65535.0f };
                        } else {
                            const auto* code = image.constScanLine(point.y) + point.x * 3;
                            row[x] = { jpegLevels[code[0]], jpegLevels[code[1]], jpegLevels[code[2]] };
                        }
                    }
                }
                else if (linearInput) {
                    const auto* input = image.constScanLine(y);
                    const auto* pixels = reinterpret_cast<const QRgba64*>(input);
                    for (int x = 0; x < image.width(); ++x) {
                        const auto pixel = pixels[x];
                        row[x] = { pixel.red() / 65535.0f, pixel.green() / 65535.0f,
                            pixel.blue() / 65535.0f };
                    }
                }
                else {
                    const auto* input = image.constScanLine(y);
                    for (int x = 0; x < image.width(); ++x, input += 3) {
                        row[x]
                            = { jpegLevels[input[0]], jpegLevels[input[1]], jpegLevels[input[2]] };
                    }
                }
                edits.apply(row.data(), row.size(), histogram, true);
                auto* bytes = output.scanLine(y);
                for (const auto& pixel : row) {
                    *bytes++ = imaging::encodeSrgb8(pixel.red);
                    *bytes++ = imaging::encodeSrgb8(pixel.green);
                    *bytes++ = imaging::encodeSrgb8(pixel.blue);
                }
            }
            output.setColorSpace(srgb);
            return output;
        }

        class JpegProfileWriter final : public QIODevice {
        public:
            explicit JpegProfileWriter(QFile& file) : file_ { file } { open(WriteOnly); }
            bool isSequential() const override { return true; }

        protected:
            qint64 readData(char*, qint64) override { return -1; }

            qint64 writeData(const char* data, qint64 size) override
            {
                qint64 consumed = 0;
                if (start_.size() < 2) {
                    consumed = std::min<qint64>(size, 2 - start_.size());
                    start_.append(data, static_cast<int>(consumed));
                    if (start_.size() < 2) {
                        return size;
                    }
                    if (start_ != QByteArray("\xff\xd8", 2) || file_.write(start_) != 2
                        || !writeProfile()) {
                        return -1;
                    }
                }
                const auto remaining = size - consumed;
                return !remaining || file_.write(data + consumed, remaining) == remaining ? size
                                                                                          : -1;
            }

        private:
            bool writeProfile()
            {
                const auto& profile = imaging::canonicalSrgbProfile();
                constexpr std::size_t header = 14;
                if (profile.size() > 65535 - header - 2) {
                    return false;
                }
                const auto length = profile.size() + header + 2;
                QByteArray bytes("\xff\xe2", 2);
                bytes.append(static_cast<char>(length >> 8));
                bytes.append(static_cast<char>(length & 255));
                bytes.append("ICC_PROFILE\0\x01\x01", static_cast<int>(header));
                return file_.write(bytes) == bytes.size()
                    && file_.write(reinterpret_cast<const char*>(profile.data()), profile.size())
                    == static_cast<qint64>(profile.size());
            }

            QFile& file_;
            QByteArray start_;
        };

        void encodeJpeg(QFile& file, const QImage& image, int quality)
        {
            // Wrap only the pixels, dropping source text and other image attributes.
            QImage output { image.constBits(), image.width(), image.height(), image.bytesPerLine(),
                image.format() };
            JpegProfileWriter withIcc { file };
            QImageWriter writer { &withIcc, "jpeg" };
            writer.setQuality(quality);
            if (!writer.write(output)) {
                throw std::runtime_error(writer.errorString().toUtf8().constData());
            }
        }

        void validateStagedJpeg(const QString& path, QSize dimensions)
        {
            QFile staged { path };
            if (!staged.open(QIODevice::ReadOnly)) {
                throw std::runtime_error(staged.errorString().toUtf8().constData());
            }
            const auto head
                = staged.peek(static_cast<qint64>(imaging::canonicalSrgbProfile().size()) + 20);
            const auto profile = imaging::jpegIccProfile(head.constData(), head.size());
            if (!profile.present || profile.bytes != imaging::canonicalSrgbProfile()) {
                throw std::runtime_error("The staged JPEG has an unexpected sRGB profile.");
            }
            QImageReader reader { &staged, "jpeg" };
            if (reader.size() != dimensions || staged.size() < 2 || !staged.seek(staged.size() - 2)
                || staged.read(2) != QByteArray("\xff\xd9", 2)) {
                throw std::runtime_error(
                    "The staged JPEG is incomplete or has unexpected dimensions.");
            }
        }
    } // namespace

    QImage renderPhoto(
        QImage image, bool linearInput, EditRecipe recipe, imaging::RgbHistogram* histogram)
    {
        if (image.isNull() || !validRotation(recipe.rotation) || !recipe.noiseReduction.neutral() || !recipe.sharpening.neutral()) {
            return {};
        }
        if (recipe.straightening.centidegrees()) {
            auto rendered = renderStraightenedCompatibilityPhoto(std::move(image), linearInput, recipe, 0, histogram != nullptr);
            if (histogram) *histogram = rendered.histogram;
            return rendered.image;
        }
        if (recipe.crop) {
            if (!recipe.crop->matchesGeometry(image.width(), image.height()))
                return {};
            const auto edges = recipe.crop->edges();
            image = image.copy(edges.left, edges.top, edges.right - edges.left, edges.bottom - edges.top);
            if (image.isNull())
                return {};
        }
        if (!linearInput && image.colorSpace().isValid() && image.colorSpace() != srgb) {
            image = image.convertedToColorSpace(srgb);
        }
        return recipe.version == RecipeVersion::Legacy
            ? legacyRender(std::move(image), recipe.exposure, histogram, recipe.rotation,
                recipe.highlightsShadows, recipe.saturationVibrance)
            : linearRender(std::move(image), linearInput, recipe, histogram);
    }

    QImage renderRawPhoto(const imaging::RawLinearImage& image, EditRecipe recipe,
        imaging::RgbHistogram* histogram)
    {
        if (recipe.straightening.centidegrees() || !recipe.noiseReduction.neutral() || !recipe.sharpening.neutral()) {
            auto rendered = renderManagedPhoto({}, {}, &image, recipe, 0, histogram != nullptr,
                imaging::OutputTransformVersion::LegacySrgb);
            if (histogram) *histogram = rendered.histogram;
            return rendered.image;
        }
        if (!validRotation(recipe.rotation) || image.width <= 0 || image.height <= 0
            || static_cast<std::uint64_t>(image.width) * image.height != image.pixels.size()) {
            return {};
        }
        if (recipe.crop && !recipe.crop->matchesGeometry(image.width, image.height))
            return {};
        const auto edges = recipe.crop ? recipe.crop->edges()
                                       : CropEdges { 0, 0, image.width, image.height };
        const QSize inputSize { edges.right - edges.left, edges.bottom - edges.top };
        QImage output { swapsAxes(recipe.rotation) ? inputSize.transposed() : inputSize, QImage::Format_RGB888 };
        if (output.isNull()) return {};
        std::vector<imaging::LinearRgb> row(static_cast<std::size_t>(output.width()));
        const imaging::ScanlineEdits edits { recipe };
        for (int y = 0; y < output.height(); ++y) {
            if (QThread::currentThread()->isInterruptionRequested()) return {};
            if (recipe.rotation == UserRotation::Identity) {
                const auto offset = static_cast<std::size_t>(y + edges.top) * image.width + edges.left;
                std::copy_n(image.pixels.data() + offset, row.size(), row.data());
            } else {
                for (int x = 0; x < output.width(); ++x) {
                    const auto pixel = rotationSourcePixel(x, y, inputSize.width(), inputSize.height(), recipe.rotation);
                    row[x] = image.pixels[static_cast<std::size_t>(pixel.y + edges.top) * image.width + pixel.x + edges.left];
                }
            }
            edits.apply(row.data(), row.size(), histogram);
            auto* bytes = output.scanLine(y);
            for (auto pixel : row) {
                pixel = imaging::linearRommToSrgb(pixel);
                *bytes++ = imaging::encodeSrgb8(pixel.red);
                *bytes++ = imaging::encodeSrgb8(pixel.green);
                *bytes++ = imaging::encodeSrgb8(pixel.blue);
            }
        }
        output.setColorSpace(srgb);
        return output;
    }

    namespace {
        void validateExportRequest(const std::filesystem::path& path, JpegExportOptions options)
        {
            if (classifyPhotoFile(path) != PhotoFileType::Jpeg) {
                throw std::invalid_argument("Choose a filename ending in .jpg, .jpeg, or .jpe.");
            }
            if (options.quality < 0 || options.quality > 100 || options.resizeEdge < 0
                || options.resizeEdge > JpegExportOptions::maxEdge) {
                throw std::invalid_argument("Invalid JPEG quality or resize limit.");
            }
        }

        std::filesystem::path checkExportDestination(const std::filesystem::path& path)
        {
            const auto destination = std::filesystem::absolute(path);
            std::error_code error;
            const auto status = std::filesystem::symlink_status(destination, error);
            if (status.type() != std::filesystem::file_type::not_found) {
                if (error) {
                    throw std::filesystem::filesystem_error(
                        "Could not check the export path", destination, error);
                }
                throw std::filesystem::filesystem_error("Export destination is occupied",
                    destination, std::make_error_code(std::errc::file_exists));
            }
            return destination;
        }

        QImage renderDecodedForExport(PhotoPreviewResult& decoded, JpegExportOptions options)
        {
            const auto version = outputVersion(decoded.interpretation);
            static const imaging::ProfileInput noProfile;
            if (version == imaging::OutputTransformVersion::IccV1 && decoded.hasManagedRgb()) {
                auto rendered = renderManagedPhoto(decoded.raster,
                    decoded.embeddedProfile ? *decoded.embeddedProfile : noProfile,
                    decoded.rawRaster.get(), decoded.recipe, options.resizeEdge, false, version);
                decoded.source->inputProfile = std::move(rendered.input);
                return std::move(rendered.image);
            }
            return decoded.rawRaster
                ? renderRawPhoto(*decoded.rawRaster, decoded.recipe)
                : renderPhoto(std::move(decoded.raster), decoded.linearInput, decoded.recipe);
        }

        void finishExport(QImage image, bool managed, const std::filesystem::path& destination,
            JpegExportOptions options, const std::function<void()>& beforePublication = {})
        {
            if (!managed && options.resizeEdge
                && std::max(image.width(), image.height()) > options.resizeEdge) {
                const auto size = image.size().scaled(
                    options.resizeEdge, options.resizeEdge, Qt::KeepAspectRatio);
                image = image.scaled(std::max(1, size.width()), std::max(1, size.height()),
                    Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
            }
            if (image.isNull())
                throw std::runtime_error("Could not render the selected photo for export.");
            publishExportFile(
                destination, [&](QFile& file) { encodeJpeg(file, image, options.quality); },
                [&](const QString& temporary) {
                    validateStagedJpeg(temporary, image.size());
                    if (beforePublication)
                        beforePublication();
                });
        }
    }

    JpegExportResult exportPhotoJpeg(const std::vector<Asset>& assets, EditRecipe recipe,
        const SourceRevision& previewSource, const std::filesystem::path& path,
        JpegExportOptions options,
        const std::shared_ptr<const imaging::RawLinearImage>& approvedRaw)
    {
        validateExportRequest(path, options);
        // Even the retained RAW fast path needs a full destination and JPEG
        // encoder. Drain optional native retention before allocating either.
        memory::EssentialWork exportWork;
        if (recipe.crop
            && !recipe.crop->matchesSource(
                previewSource.asset, previewSource.contentHash, previewSource.interpretation))
            return JpegExportResult::SourceChanged;
        if (recipe.negative
            && (!recipe.negative->matchesSource(
                    previewSource.asset, previewSource.contentHash, previewSource.interpretation)
                || recipe.negative->profileIdentity()
                    != negativeProfileKey(
                        previewSource.inputProfile, previewSource.decoder == PhotoFileType::Raw)))
            return JpegExportResult::SourceChanged;
        const auto destination = checkExportDestination(path);
        QImage image;
        const auto version = outputVersion(previewSource.interpretation);
        const bool managed = version == imaging::OutputTransformVersion::IccV1;
        static const imaging::ProfileInput noProfile;
        if (approvedRaw && previewSource.decoder == PhotoFileType::Raw
            && previewSource.interpretation.version == SourceInterpretationVersion::RawNativeV1
            && previewSource.interpretation.mode == RawSourceMode::Canonical) {
            const auto primary = std::find_if(assets.begin(), assets.end(),
                [](const Asset& asset) { return asset.role() == AssetRole::Primary; });
            if (primary == assets.end())
                return JpegExportResult::SourceUnavailable;
            if (primary->id() != previewSource.asset)
                return JpegExportResult::CompanionChanged;
            try {
                if (std::filesystem::file_size(primary->path()) > imaging::maxRawFileBytes
                    || Sha256FileHasher {}.hashFile(primary->path()) != previewSource.contentHash) {
                    return JpegExportResult::SourceChanged;
                }
            }
            catch (const std::exception&) {
                return JpegExportResult::SourceUnavailable;
            }
            image = managed ? renderManagedPhoto({}, noProfile, approvedRaw.get(), recipe,
                        options.resizeEdge, false, version)
                                  .image
                            : renderRawPhoto(*approvedRaw, recipe);
        }
        else {
            auto decoded = readPhotoForExport(assets, recipe, previewSource.interpretation);
            if (!decoded.source)
                return JpegExportResult::SourceUnavailable;
            if (decoded.source->asset != previewSource.asset)
                return JpegExportResult::CompanionChanged;
            if (!decoded.source->matchesFile(previewSource))
                return JpegExportResult::SourceChanged;
            if (!decoded.cropMatches() || !decoded.negativeMatches())
                return JpegExportResult::SourceChanged;
            image = renderDecodedForExport(decoded, options);
            if (*decoded.source != previewSource)
                return JpegExportResult::SourceChanged;
        }
        finishExport(std::move(image), managed, destination, options);
        return JpegExportResult::Published;
    }

    JpegExportResult exportDecodedPhotoJpeg(PhotoPreviewResult decoded,
        const std::filesystem::path& path, JpegExportOptions options,
        const std::function<void()>& beforePublication)
    {
        validateExportRequest(path, options);
        if (!decoded.source || !decoded.hasRaster() || decoded.proxy || !decoded.complete)
            return JpegExportResult::SourceUnavailable;
        if (!decoded.cropMatches() || !decoded.negativeMatches())
            return JpegExportResult::SourceChanged;
        const auto destination = checkExportDestination(path);
        auto image = renderDecodedForExport(decoded, options);
        if (decoded.recipe.negative
            && decoded.recipe.negative->profileIdentity()
                != negativeProfileKey(
                    decoded.source->inputProfile, decoded.source->decoder == PhotoFileType::Raw))
            return JpegExportResult::SourceChanged;
        const bool managed
            = outputVersion(decoded.interpretation) == imaging::OutputTransformVersion::IccV1;
        decoded = {};
        finishExport(std::move(image), managed, destination, options, beforePublication);
        return JpegExportResult::Published;
    }

} // namespace afterimage::frontend
