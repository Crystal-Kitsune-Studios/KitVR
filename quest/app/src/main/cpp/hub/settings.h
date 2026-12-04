#pragma once

#include "hub.h"
#include <algorithm>

namespace kitvr::hub {

enum class SettingAction { None, Changed, Pairing, Back };

struct Settings {
    bool dayCycle = true;
    bool bootDesktop = true;
    bool muted = false;
    int volume = 10;
    int hovered = -1;
    bool buttonDown = true;

    static constexpr int rowCount = 7;
    static Box bounds(int row) {
        return {{0, 0.63f - row * 0.22f, -1.55f}, {0.72f, 0.085f, 0.025f}};
    }

    SettingAction point(const Ray* ray, bool pressed) {
        hovered = -1;
        if (ray) {
            float closest = 100.0f;
            for (int i = 0; i < rowCount; ++i) {
                float distance = 0;
                if (intersect(*ray, bounds(i), distance) && distance < closest) {
                    closest = distance;
                    hovered = i;
                }
            }
        }
        SettingAction result = SettingAction::None;
        if (hovered >= 0 && pressed && !buttonDown) {
            switch (hovered) {
            case 0: dayCycle = !dayCycle; result = SettingAction::Changed; break;
            case 1: bootDesktop = !bootDesktop; result = SettingAction::Changed; break;
            case 2: muted = !muted; result = SettingAction::Changed; break;
            case 3: volume = std::max(0, volume - 10); result = SettingAction::Changed; break;
            case 4: volume = std::min(100, volume + 10); result = SettingAction::Changed; break;
            case 5: result = SettingAction::Pairing; break;
            case 6: result = SettingAction::Back; break;
            }
        }
        buttonDown = !ray || pressed;
        return result;
    }
};

}  // namespace kitvr::hub
