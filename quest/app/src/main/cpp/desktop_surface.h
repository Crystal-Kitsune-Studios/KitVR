#pragma once

#include <cstdint>

namespace kitvr {

struct DesktopSurface {
    float radius;
    float centralAngle;
    float aspectRatio;
};

inline bool curvedDesktopSurface(bool requested, bool supported, bool stereo,
                                 uint32_t width, uint32_t height, DesktopSurface& surface) {
    if (!requested || !supported || stereo || width == 0 || height == 0) return false;
    surface = {1.15f, 3.14159265358979323846f,
               static_cast<float>(width) / static_cast<float>(height)};
    return true;
}

inline bool theaterSurface(bool supported, bool stereo, uint32_t width, uint32_t height,
                           DesktopSurface& surface) {
    if (!supported || stereo || width == 0 || height == 0) return false;
    surface = {2.8f, 1.2f, static_cast<float>(width) / static_cast<float>(height)};
    return true;
}

}  // namespace kitvr
