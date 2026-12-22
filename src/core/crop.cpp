#include "crop.hpp"

#include <charconv>
#include <stdexcept>

namespace afterimage {
    Crop::Crop(CropEdges edges, int width, int height, AssetId asset, FileHash digest,
        SourceInterpretation interpretation)
        : edges_(edges), width_(width), height_(height), asset_(asset), digest_(digest),
          interpretation_(interpretation)
    {
    }

    std::optional<Crop> Crop::forSource(CropEdges edges, int width, int height, AssetId asset,
        FileHash digest, SourceInterpretation interpretation)
    {
        if (!edges.fits(width, height) || width > 16384 || height > 16384)
            throw std::invalid_argument("Invalid saved crop bounds.");
        const auto version = static_cast<int>(interpretation.version);
        const auto mode = static_cast<int>(interpretation.mode);
        const auto color = static_cast<int>(interpretation.encodedColor);
        if (version < 1 || version > 3 || mode < 0 || mode > 2 || color < 0 || color > 1
            || (mode != 0 && version != 3))
            throw std::invalid_argument("Invalid saved crop source interpretation.");
        if (edges.fullFrame(width, height))
            return std::nullopt;
        return Crop { edges, width, height, asset, digest, interpretation };
    }

    std::optional<Crop> Crop::fromText(std::string_view text)
    {
        const auto next = [&]() {
            const auto delimiter = text.find(':');
            if (delimiter == std::string_view::npos)
                throw std::invalid_argument("Incomplete saved crop.");
            const auto value = text.substr(0, delimiter);
            text.remove_prefix(delimiter + 1);
            return value;
        };
        const auto integer = [&]() {
            const auto value = next();
            int number = 0;
            const auto parsed = std::from_chars(value.data(), value.data() + value.size(), number);
            if (parsed.ec != std::errc {} || parsed.ptr != value.data() + value.size())
                throw std::invalid_argument("Invalid saved crop number.");
            return number;
        };
        if (integer() != 1)
            throw std::invalid_argument("Unsupported saved crop version.");
        const auto width = integer();
        const auto height = integer();
        const CropEdges edges { integer(), integer(), integer(), integer() };
        const SourceInterpretation interpretation { static_cast<SourceInterpretationVersion>(integer()),
            static_cast<RawSourceMode>(integer()), static_cast<EncodedColorVersion>(integer()) };
        const auto asset = AssetId::parse(next());
        const auto digest = FileHash::fromHex(HashAlgorithm::Sha256, text);
        if (!asset || !digest)
            throw std::invalid_argument("Invalid saved crop source revision.");
        return forSource(edges, width, height, *asset, *digest, interpretation);
    }

    std::string Crop::toText() const
    {
        return "1:" + std::to_string(width_) + ":" + std::to_string(height_) + ":"
            + std::to_string(edges_.left) + ":" + std::to_string(edges_.top) + ":"
            + std::to_string(edges_.right) + ":" + std::to_string(edges_.bottom) + ":"
            + std::to_string(static_cast<int>(interpretation_.version)) + ":"
            + std::to_string(static_cast<int>(interpretation_.mode)) + ":"
            + std::to_string(static_cast<int>(interpretation_.encodedColor)) + ":"
            + asset_.toString() + ":" + digest_.toHex();
    }
}
