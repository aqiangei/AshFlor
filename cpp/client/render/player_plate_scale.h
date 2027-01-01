#pragma once

namespace flix {
constexpr double playerPlateTextScale(double zoom) {
    return zoom < 0.75 ? 0.75 : zoom;
}
} // namespace flix
