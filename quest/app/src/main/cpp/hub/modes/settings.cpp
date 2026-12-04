#include "../prop.h"

namespace {
constexpr kitvr::hub::VisualPart parts[] = {
    {{{0,0,0}, {0.18f,0.08f,0.12f}}, {0.64f,0.40f,0.15f}},
    {{{0,0.082f,-0.01f}, {0.13f,0.006f,0.065f}}, {0.12f,0.56f,0.60f}},
    {{{-0.11f,0.083f,0.086f}, {0.018f,0.007f,0.012f}}, {0.89f,0.28f,0.46f}},
    {{{0.11f,0.083f,0.086f}, {0.018f,0.007f,0.012f}}, {0.94f,0.74f,0.27f}}
};
kitvr::hub::Prop satchel("settings", "SATCHEL V-5", {{0.0f, -0.97f, -1.2f}, {0.18f, 0.08f, 0.12f}},
                         [](kitvr::hub::ModeHost& host) { host.settings(); }, parts, sizeof(parts)/sizeof(parts[0]));
kitvr::hub::Registrar registration(satchel);
}
