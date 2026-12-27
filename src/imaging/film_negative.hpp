#pragma once

#include "core/film_negative.hpp"
#include "romm_rgb.hpp"

#include <cmath>
#include <limits>
#include <stdexcept>

namespace afterimage::imaging {
    // Film Negative v1 operates on interpreted signed ROMM working pixels.
    // Cancelling the common offset and ln(2) is algebraically equivalent to
    // the qualified relative-density expression.
    class FilmNegativeEvaluator final {
    public:
        explicit FilmNegativeEvaluator(const FilmNegative& settings)
            : monochrome_(settings.mode()==NegativeMode::Monochrome), base_(settings.base())
        {
            if(monochrome_) base_.fill(rommLuminanceRed*base_[0]+rommLuminanceGreen*base_[1]+rommLuminanceBlue*base_[2]);
            for(std::size_t c=0;c<3;++c) {
                origin_[c]=std::asinh(256.0*std::exp2(-settings.black()[c]/10000.0));
                span_[c]=origin_[c]-std::asinh(256.0*std::exp2(-settings.white()[c]/10000.0));
            }
        }

        void apply(LinearRgb* row,std::size_t count) const
        {
            for(std::size_t i=0;i<count;++i) {
                const auto pixel=row[i];
                if(!std::isfinite(pixel.red)||!std::isfinite(pixel.green)||!std::isfinite(pixel.blue))
                    throw std::runtime_error("Film-negative input is non-finite.");
                if(monochrome_) {
                    const auto value=convert(rommLuminance(pixel),0);
                    row[i]={value,value,value};
                } else {
                    row[i]={convert(pixel.red,0),convert(pixel.green,1),convert(pixel.blue,2)};
                }
            }
        }
    private:
        float convert(double value,std::size_t c) const
        {
            const auto result=(origin_[c]-std::asinh(256.0*(value/base_[c])))/span_[c];
            if(!std::isfinite(result)||std::abs(result)>std::numeric_limits<float>::max())
                throw std::runtime_error("Film-negative output is not finite float data.");
            return static_cast<float>(result);
        }
        bool monochrome_;
        FilmNegative::Base base_,origin_{},span_{};
    };
}
