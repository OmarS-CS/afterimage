#include "romm_rgb.hpp"

namespace afterimage::imaging {

    LinearRgb linearSrgbToRomm(LinearRgb c) noexcept
    {
        return { static_cast<float>(0.5292804060 * c.red + 0.3301529857 * c.green + 0.1405666083 * c.blue),
            static_cast<float>(0.0983662220 * c.red + 0.8734639545 * c.green + 0.0281698235 * c.blue),
            static_cast<float>(0.0168753409 * c.red + 0.1176594143 * c.green + 0.8654652448 * c.blue) };
    }

    LinearRgb linearRommToSrgb(LinearRgb c) noexcept
    {
        return { static_cast<float>(2.0343675435 * c.red - 0.7276344742 * c.green - 0.3067330693 * c.blue),
            static_cast<float>(-0.2288267982 * c.red + 1.2317533962 * c.green - 0.0029265980 * c.blue),
            static_cast<float>(-0.0085584243 * c.red - 0.1532682035 * c.green + 1.1618266279 * c.blue) };
    }

} // namespace afterimage::imaging
