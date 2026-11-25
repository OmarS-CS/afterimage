#include "photo_edit.hpp"
#include "photo_preview.hpp"
#include "qt_path.hpp"
#include "core/file_publication.hpp"
#include "core/uuid.hpp"

#include <QColorSpace>
#include <QFile>
#include <QImageWriter>

#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>
#include <system_error>
#include <utility>

namespace darkroom::frontend {

    QImage applyExposure(QImage image, ExposureAdjustment exposure)
    {
        if (image.isNull()) {
            return { };
        }
        const QColorSpace srgb { QColorSpace::SRgb };
        if (image.colorSpace().isValid() && image.colorSpace() != srgb) {
            image = image.convertedToColorSpace(srgb);
        }
        if (exposure.tenths() == 0) {
            return image;
        }
        // Change exposure in linear light and convert back to the 8-bit sRGB display range.
        const auto gain = std::exp2(exposure.tenths() / 10.0);
        std::array<uchar, 256> levels { };
        for (std::size_t i = 0; i < levels.size(); ++i) {
            const auto encoded = static_cast<double>(i) / 255.0;
            const auto linear
                = encoded <= 0.04045 ? encoded / 12.92 : std::pow((encoded + 0.055) / 1.055, 2.4);
            const auto adjusted = std::min(1.0, linear * gain);
            const auto srgbValue = adjusted <= 0.0031308
                ? adjusted * 12.92
                : 1.055 * std::pow(adjusted, 1.0 / 2.4) - 0.055;
            levels[i] = static_cast<uchar>(std::lround(srgbValue * 255.0));
        }
        image = std::move(image).convertToFormat(QImage::Format_RGB888);
        for (int y = 0; y < image.height(); ++y) {
            auto* row = image.scanLine(y);
            for (int x = 0; x < image.width() * 3; ++x) {
                row[x] = levels[row[x]];
            }
        }
        return image;
    }

    void exportPhotoJpeg(const std::vector<Asset>& assets, ExposureAdjustment exposure,
        const std::filesystem::path& path)
    {
        if (classifyPhotoFile(path) != PhotoFileType::Jpeg) {
            throw std::invalid_argument("Choose a filename ending in .jpg, .jpeg, or .jpe.");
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

        auto image = applyExposure(readPhotoForExport(assets), exposure);
        if (image.isNull()) {
            throw std::runtime_error("Could not decode the selected photo for export.");
        }
        image.setColorSpace(QColorSpace { QColorSpace::SRgb });
        const ScopedStagedFile staging { destination.parent_path()
            / (".darkroom-export-" + Uuid::generate().toString()) / "image.jpg" };
        QFile file { displayPath(staging.file()) };
        if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
            throw std::runtime_error(file.errorString().toUtf8().constData());
        }
        {
            QImageWriter writer { &file, "jpeg" };
            writer.setQuality(92);
            if (!writer.write(image)) {
                throw std::runtime_error(writer.errorString().toUtf8().constData());
            }
        }
        if (!file.flush()) {
            throw std::runtime_error(file.errorString().toUtf8().constData());
        }
        file.close();
        if (file.error() != QFileDevice::NoError) {
            throw std::runtime_error(file.errorString().toUtf8().constData());
        }
        // The destination can become occupied while the encoder is running.
        publishFileNoReplace(staging.file(), destination);
    }

} // namespace darkroom::frontend
