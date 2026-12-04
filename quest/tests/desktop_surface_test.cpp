#include "desktop_surface.h"

#include <cassert>
#include <cmath>

int main() {
    kitvr::DesktopSurface surface{};
    assert(!kitvr::curvedDesktopSurface(false, true, false, 1920, 1080, surface));
    assert(!kitvr::curvedDesktopSurface(true, false, false, 1920, 1080, surface));
    assert(!kitvr::curvedDesktopSurface(true, true, true, 1920, 1080, surface));
    assert(!kitvr::curvedDesktopSurface(true, true, false, 0, 1080, surface));
    assert(!kitvr::curvedDesktopSurface(true, true, false, 1920, 0, surface));
    assert(kitvr::curvedDesktopSurface(true, true, false, 1920, 1080, surface));
    assert(std::abs(surface.centralAngle - 3.14159265f) < 0.0001f);
    assert(std::abs(surface.aspectRatio - 16.0f / 9.0f) < 0.0001f);
    assert(surface.radius > 0.0f);
    assert(!kitvr::theaterSurface(false, false, 1920, 1080, surface));
    assert(!kitvr::theaterSurface(true, true, 1920, 1080, surface));
    assert(!kitvr::theaterSurface(true, false, 0, 1080, surface));
    assert(kitvr::theaterSurface(true, false, 1920, 1080, surface));
    assert(std::abs(surface.radius - 2.8f) < 0.0001f);
    assert(std::abs(surface.centralAngle - 1.2f) < 0.0001f);
    assert(std::abs(surface.aspectRatio - 16.0f / 9.0f) < 0.0001f);
}
