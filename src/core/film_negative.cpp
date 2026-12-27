#include "film_negative.hpp"

#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>
#include <stdexcept>

namespace afterimage {
    FilmNegative::FilmNegative(NegativeMode mode, Base base, Stops black, Stops white, CropEdges patch,
        int width, int height, AssetId asset, FileHash digest, SourceInterpretation interpretation,
        std::string profileIdentity)
        : mode_(mode), base_(base), black_(black), white_(white), patch_(patch), width_(width), height_(height),
          asset_(asset), digest_(digest), interpretation_(interpretation), profileIdentity_(std::move(profileIdentity))
    {
        if ((mode != NegativeMode::Monochrome && mode != NegativeMode::Color)
            || !patch.fits(width,height) || width>16384 || height>16384
            || !interpretation.managesEncodedRgb() || interpretation.mode != RawSourceMode::Canonical
            || profileIdentity_.empty() || profileIdentity_.find_first_of(" \t\r\n") != std::string::npos)
            throw std::invalid_argument("Invalid film-negative sampling provenance.");
        for (std::size_t i=0;i<3;++i) {
            if (!std::isfinite(base[i]) || base[i]<std::numeric_limits<float>::denorm_min()
                || base[i]>std::numeric_limits<float>::max() || black[i]<minimumStop || black[i]>maximumStop
                || white[i]<minimumStop || white[i]>maximumStop || white[i]-black[i]<minimumSpan)
                throw std::invalid_argument("Invalid film-negative base or endpoints.");
        }
        if (mode==NegativeMode::Monochrome && (black[0]!=black[1] || black[0]!=black[2]
                || white[0]!=white[1] || white[0]!=white[2]))
            throw std::invalid_argument("Monochrome endpoints must agree.");
    }

    std::string FilmNegative::toText() const
    {
        std::ostringstream out;
        out.imbue(std::locale::classic());
        out << "1 " << int(mode_) << ' ' << width_ << ' ' << height_ << ' ' << patch_.left << ' '
            << patch_.top << ' ' << patch_.right << ' ' << patch_.bottom << ' '
            << int(interpretation_.version) << ' ' << int(interpretation_.mode) << ' '
            << int(interpretation_.encodedColor) << ' ' << asset_.toString() << ' ' << digest_.toHex()
            << ' ' << profileIdentity_ << std::setprecision(std::numeric_limits<double>::max_digits10);
        for(auto v:base_) out << ' ' << v;
        for(auto v:black_) out << ' ' << v;
        for(auto v:white_) out << ' ' << v;
        return out.str();
    }

    FilmNegative FilmNegative::fromText(std::string_view text)
    {
        std::istringstream in{std::string(text)};
        in.imbue(std::locale::classic());
        int version=0,mode=0,width=0,height=0,source=0,raw=0,color=0;
        CropEdges patch{};
        std::string assetText,digestText,profile;
        Base base{}; Stops black{},white{};
        in >> version >> mode >> width >> height >> patch.left >> patch.top >> patch.right >> patch.bottom
            >> source >> raw >> color >> assetText >> digestText >> profile;
        for(auto& v:base) in >> v;
        for(auto& v:black) in >> v;
        for(auto& v:white) in >> v;
        const auto asset=AssetId::parse(assetText);
        const auto digest=FileHash::fromHex(HashAlgorithm::Sha256,digestText);
        if(!in || version!=1 || !asset || !digest)
            throw std::invalid_argument("Invalid saved film-negative conversion.");
        in >> std::ws;
        if(!in.eof()) throw std::invalid_argument("Trailing film-negative data.");
        return FilmNegative(static_cast<NegativeMode>(mode),base,black,white,patch,width,height,*asset,*digest,
            {static_cast<SourceInterpretationVersion>(source),static_cast<RawSourceMode>(raw),static_cast<EncodedColorVersion>(color)},profile);
    }
}
