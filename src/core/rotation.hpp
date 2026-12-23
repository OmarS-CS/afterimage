#pragma once

#include "crop.hpp"

namespace afterimage {
    // Rotation v1 is a clockwise quarter-turn of an upright raster.
    enum class UserRotation { Identity = 0, Clockwise90 = 1, Clockwise180 = 2, Clockwise270 = 3 };

    [[nodiscard]] constexpr bool validRotation(UserRotation rotation) noexcept
    {
        return static_cast<int>(rotation) >= 0 && static_cast<int>(rotation) <= 3;
    }

    [[nodiscard]] constexpr UserRotation turn(UserRotation rotation, int quarterTurns) noexcept
    {
        return static_cast<UserRotation>((static_cast<int>(rotation) + quarterTurns % 4 + 4) % 4);
    }

    [[nodiscard]] constexpr UserRotation inverse(UserRotation rotation) noexcept
    {
        return turn(UserRotation::Identity, -static_cast<int>(rotation));
    }

    [[nodiscard]] constexpr bool swapsAxes(UserRotation rotation) noexcept
    {
        return rotation == UserRotation::Clockwise90 || rotation == UserRotation::Clockwise270;
    }

    // Pixel edges, including the far exclusive boundaries, transform exactly.
    [[nodiscard]] inline CropEdges rotateEdges(CropEdges edges, int width, int height,
        UserRotation rotation) noexcept
    {
        switch (rotation) {
        case UserRotation::Clockwise90:
            return { height - edges.bottom, edges.left, height - edges.top, edges.right };
        case UserRotation::Clockwise180:
            return { width - edges.right, height - edges.bottom, width - edges.left, height - edges.top };
        case UserRotation::Clockwise270:
            return { edges.top, width - edges.right, edges.bottom, width - edges.left };
        default:
            return edges;
        }
    }

    struct PixelCoordinate final { int x, y; };

    // Map an output pixel centre to its unrotated input pixel index.
    [[nodiscard]] inline PixelCoordinate rotationSourcePixel(int x, int y, int width, int height,
        UserRotation rotation) noexcept
    {
        switch (rotation) {
        case UserRotation::Clockwise90: return { y, height - 1 - x };
        case UserRotation::Clockwise180: return { width - 1 - x, height - 1 - y };
        case UserRotation::Clockwise270: return { width - 1 - y, x };
        default: return { x, y };
        }
    }
}
