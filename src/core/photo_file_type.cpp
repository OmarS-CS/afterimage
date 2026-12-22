#include "photo_file_type.hpp"

#include <array>
#include <string>
#include <string_view>

namespace afterimage {

    namespace {

        std::string lowercaseAscii(std::string value)
        {
            for (char& character : value) {

                if (character >= 'A' && character <= 'Z') {
                    character = static_cast<char>(character - 'A' + 'a');
                }
            }

            return value;
        }

    } // namespace

    PhotoFileType classifyPhotoFile(const std::filesystem::path& path)
    {
        const std::string extension = lowercaseAscii(path.extension().u8string());

        // Common full-size JPEG companions.
        if (extension == ".jpg" || extension == ".jpeg" || extension == ".jpe") {
            return PhotoFileType::Jpeg;
        }

        // Dedicated camera thumbnail / preview sidecars.
        if (extension == ".thm") {
            return PhotoFileType::Thumbnail;
        }

        // Include the older camera formats that can appear in an archive.
        // Ingestion groups by extension. LibRaw checks the contents when rendering.
        constexpr std::array<std::string_view, 36> RAW_EXTENSIONS { // Adobe / generic
            ".dng", ".raw",

            // Canon
            ".crw", ".cr2", ".cr3",

            // Nikon
            ".nef", ".nrw",

            // Sony / Minolta
            ".arw", ".sr2", ".srf", ".mrw", ".mdc",

            // Fujifilm
            ".raf",

            // Olympus / OM System
            ".orf", ".ori",

            // Panasonic
            ".rw2",

            // Pentax
            ".pef", ".ptx",

            // Sigma / Foveon
            ".x3f",

            // Samsung
            ".srw",

            // Leica
            ".rwl",

            // Epson
            ".erf",

            // Kodak
            ".dcr", ".kdc", ".dc2", ".k25",

            // Casio
            ".bay",

            // Hasselblad / Imacon
            ".3fr", ".fff",

            // Phase One
            ".iiq", ".cap",

            // Mamiya
            ".mef",

            // Leaf
            ".mos",

            // Ricoh
            ".rdc",

            // Rawzor / legacy compressed RAW
            ".rwz",

            // Sony compressed RAW variant
            ".arq"
        };

        for (const std::string_view rawExtension : RAW_EXTENSIONS) {
            if (extension == rawExtension) {
                return PhotoFileType::Raw;
            }
        }

        return PhotoFileType::Other;
    }

    bool isRawCompanionPair(
        const std::filesystem::path& rawPath, const std::filesystem::path& companionPath)
    {
        if (classifyPhotoFile(rawPath) != PhotoFileType::Raw) {
            return false;
        }

        const PhotoFileType companionType = classifyPhotoFile(companionPath);

        if (companionType != PhotoFileType::Jpeg && companionType != PhotoFileType::Thumbnail) {
            return false;
        }

        const auto normalizedRaw = rawPath.lexically_normal();

        const auto normalizedCompanion = companionPath.lexically_normal();

        return normalizedRaw.parent_path() == normalizedCompanion.parent_path()
            && normalizedRaw.stem() == normalizedCompanion.stem();
    }

} // namespace afterimage
