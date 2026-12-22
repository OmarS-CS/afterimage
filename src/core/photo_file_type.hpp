#pragma once

#include <cstdint>
#include <filesystem>

namespace afterimage {

    enum class PhotoFileType : std::uint8_t { Raw, Jpeg, Thumbnail, Other };

    [[nodiscard]] PhotoFileType classifyPhotoFile(const std::filesystem::path& path);

    [[nodiscard]] bool isRawCompanionPair(
        const std::filesystem::path& rawPath, const std::filesystem::path& companionPath);

} // namespace afterimage