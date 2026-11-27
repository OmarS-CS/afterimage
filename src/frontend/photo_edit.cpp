#include "photo_edit.hpp"
#include "export_file.hpp"
#include "imaging/linear_rgb.hpp"
#include "imaging/master_tone_curve_evaluator.hpp"
#include "imaging/romm_rgb.hpp"
#include "core/file_hasher.hpp"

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

namespace darkroom::frontend {

    namespace {
        const QColorSpace srgb { QColorSpace::SRgb };

        QImage legacyRender(
            QImage image, ExposureAdjustment exposure, imaging::RgbHistogram* histogram)
        {
            const bool preserveOriginal = exposure.tenths() == 0;
            if (preserveOriginal && !histogram) {
                return image;
            }
            const auto levels = imaging::legacyExposureLevels(exposure);
            auto rgb = preserveOriginal ? image.convertToFormat(QImage::Format_RGB888)
                                        : std::move(image).convertToFormat(QImage::Format_RGB888);
            if (rgb.isNull()) {
                return {};
            }
            for (int y = 0; y < rgb.height(); ++y) {
                if (QThread::currentThread()->isInterruptionRequested()) {
                    return {};
                }
                auto* output = preserveOriginal ? nullptr : rgb.scanLine(y);
                const auto* input = rgb.constScanLine(y);
                for (int x = 0; x < rgb.width() * 3; x += 3) {
                    const auto& red = levels[input[x]];
                    const auto& green = levels[input[x + 1]];
                    const auto& blue = levels[input[x + 2]];
                    if (histogram) {
                        histogram->add(red.linear, green.linear, blue.linear);
                    }
                    if (output) {
                        output[x] = red.encoded;
                        output[x + 1] = green.encoded;
                        output[x + 2] = blue.encoded;
                    }
                }
            }
            return preserveOriginal ? image : rgb;
        }

        class ScanlineEdits final {
        public:
            explicit ScanlineEdits(EditRecipe recipe) : recipe_ { std::move(recipe) }
            {
                if (recipe_.version == RecipeVersion::MasterPointCurve) {
                    curve_.emplace(recipe_.masterCurve);
                }
            }

            void apply(std::vector<imaging::LinearRgb>& row, imaging::RgbHistogram* histogram) const
            {
                if (recipe_.version == RecipeVersion::RenderedRgbWhiteBalance
                    || recipe_.version == RecipeVersion::MasterPointCurve) {
                    imaging::applyRenderedRgbWhiteBalance(row.data(), row.size(), recipe_.whiteBalance);
                }
                imaging::applyLinearExposure(row.data(), row.size(), recipe_.exposure);
                if (curve_) curve_->apply(row.data(), row.size());
                if (histogram) histogram->add(row.data(), row.size());
            }

        private:
            EditRecipe recipe_;
            std::optional<imaging::MasterToneCurveEvaluator> curve_;
        };

        QImage linearRender(QImage image, bool linearInput, EditRecipe recipe,
            imaging::RgbHistogram* histogram)
        {
            if (!linearInput) {
                image = std::move(image).convertToFormat(QImage::Format_RGB888);
            }
            QImage output { image.size(), QImage::Format_RGB888 };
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
            std::vector<imaging::LinearRgb> row(static_cast<std::size_t>(image.width()));
            const ScanlineEdits edits { std::move(recipe) };
            for (int y = 0; y < image.height(); ++y) {
                if (QThread::currentThread()->isInterruptionRequested()) {
                    return {};
                }
                const auto* input = image.constScanLine(y);
                if (linearInput) {
                    const auto* pixels = reinterpret_cast<const QRgba64*>(input);
                    for (int x = 0; x < image.width(); ++x) {
                        const auto pixel = pixels[x];
                        row[x] = { pixel.red() / 65535.0f, pixel.green() / 65535.0f,
                            pixel.blue() / 65535.0f };
                    }
                }
                else {
                    for (int x = 0; x < image.width(); ++x, input += 3) {
                        row[x]
                            = { jpegLevels[input[0]], jpegLevels[input[1]], jpegLevels[input[2]] };
                    }
                }
                edits.apply(row, histogram);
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

        void encodeJpeg(QFile& file, const QImage& image, int quality)
        {
            // Wrap only the pixels, dropping source text and other image attributes.
            QImage output { image.constBits(), image.width(), image.height(), image.bytesPerLine(),
                image.format() };
            output.setColorSpace(srgb);
            QImageWriter writer { &file, "jpeg" };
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
        if (image.isNull()) {
            return {};
        }
        if (!linearInput && image.colorSpace().isValid() && image.colorSpace() != srgb) {
            image = image.convertedToColorSpace(srgb);
        }
        return recipe.version == RecipeVersion::Legacy
            ? legacyRender(std::move(image), recipe.exposure, histogram)
            : linearRender(std::move(image), linearInput, recipe, histogram);
    }

    QImage renderRawPhoto(const imaging::RawLinearImage& image, EditRecipe recipe,
        imaging::RgbHistogram* histogram)
    {
        if (image.width <= 0 || image.height <= 0
            || static_cast<std::uint64_t>(image.width) * image.height != image.pixels.size()) {
            return {};
        }
        QImage output { image.width, image.height, QImage::Format_RGB888 };
        if (output.isNull()) return {};
        std::vector<imaging::LinearRgb> row(static_cast<std::size_t>(image.width));
        const ScanlineEdits edits { std::move(recipe) };
        for (int y = 0; y < image.height; ++y) {
            if (QThread::currentThread()->isInterruptionRequested()) return {};
            std::copy_n(image.pixels.data() + static_cast<std::size_t>(y) * row.size(),
                row.size(), row.data());
            edits.apply(row, histogram);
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

    JpegExportResult exportPhotoJpeg(const std::vector<Asset>& assets, EditRecipe recipe,
        const SourceRevision& previewSource, const std::filesystem::path& path,
        JpegExportOptions options,
        const std::shared_ptr<const imaging::RawLinearImage>& approvedRaw)
    {
        if (classifyPhotoFile(path) != PhotoFileType::Jpeg) {
            throw std::invalid_argument("Choose a filename ending in .jpg, .jpeg, or .jpe.");
        }
        if (options.quality < 0 || options.quality > 100 || options.resizeEdge < 0
            || options.resizeEdge > JpegExportOptions::maxEdge) {
            throw std::invalid_argument("Invalid JPEG quality or resize limit.");
        }
        const auto destination = std::filesystem::absolute(path);
        std::error_code error;
        const auto status = std::filesystem::symlink_status(destination, error);
        if (status.type() != std::filesystem::file_type::not_found) {
            if (error) {
                throw std::filesystem::filesystem_error(
                    "Could not check the export path", destination, error);
            }
            throw std::filesystem::filesystem_error("Export destination is occupied", destination,
                std::make_error_code(std::errc::file_exists));
        }
        QImage image;
        if (approvedRaw && previewSource.decoder == PhotoFileType::Raw
            && previewSource.interpretation == SourceInterpretation {}) {
            const auto primary = std::find_if(assets.begin(), assets.end(),
                [](const Asset& asset) { return asset.role() == AssetRole::Primary; });
            if (primary == assets.end()) return JpegExportResult::SourceUnavailable;
            if (primary->id() != previewSource.asset) return JpegExportResult::CompanionChanged;
            try {
                if (std::filesystem::file_size(primary->path()) > imaging::maxRawFileBytes
                    || Sha256FileHasher {}.hashFile(primary->path()) != previewSource.contentHash) {
                    return JpegExportResult::SourceChanged;
                }
            }
            catch (const std::exception&) {
                return JpegExportResult::SourceUnavailable;
            }
            image = renderRawPhoto(*approvedRaw, recipe);
        }
        else {
            auto decoded = readPhotoForExport(assets, recipe, previewSource.interpretation);
            if (!decoded.source) return JpegExportResult::SourceUnavailable;
            if (decoded.source->asset != previewSource.asset) return JpegExportResult::CompanionChanged;
            if (*decoded.source != previewSource) return JpegExportResult::SourceChanged;
            image = decoded.rawRaster ? renderRawPhoto(*decoded.rawRaster, recipe)
                : renderPhoto(std::move(decoded.raster), decoded.linearInput, recipe);
        }
        if (options.resizeEdge && std::max(image.width(), image.height()) > options.resizeEdge) {
            const auto size
                = image.size().scaled(options.resizeEdge, options.resizeEdge, Qt::KeepAspectRatio);
            image = image.scaled(std::max(1, size.width()), std::max(1, size.height()),
                Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        }
        if (image.isNull()) {
            throw std::runtime_error("Could not render the selected photo for export.");
        }

        publishExportFile(
            destination, [&](QFile& file) { encodeJpeg(file, image, options.quality); },
            [&](const QString& temporary) { validateStagedJpeg(temporary, image.size()); });
        return JpegExportResult::Published;
    }

} // namespace darkroom::frontend
