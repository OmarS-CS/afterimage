#pragma once

#include "core/asset.hpp"
#include "core/exposure_adjustment.hpp"

#include <QImage>

#include <filesystem>
#include <vector>

namespace darkroom::frontend {

    [[nodiscard]] QImage applyExposure(QImage image, ExposureAdjustment exposure);

    // Encode a sibling staging file and publish it only when the destination is vacant.
    void exportPhotoJpeg(const std::vector<Asset>& assets, ExposureAdjustment exposure,
        const std::filesystem::path& path);

} // namespace darkroom::frontend
