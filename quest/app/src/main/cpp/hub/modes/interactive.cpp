#include "../prop.h"

namespace {
constexpr kitvr::hub::VisualPart parts[] = {
    {{{-0.44f,0,0}, {0.06f,1.10f,0.18f}}, {0.36f,0.57f,0.55f}},
    {{{0.44f,0,0}, {0.06f,1.10f,0.18f}}, {0.36f,0.57f,0.55f}},
    {{{0,1.03f,0}, {0.50f,0.07f,0.18f}}, {0.54f,0.65f,0.58f}},
    {{{0,-1.03f,0}, {0.50f,0.07f,0.25f}}, {0.40f,0.53f,0.50f}},
    {{{-0.35f,0,0.19f}, {0.012f,0.80f,0.01f}}, {0.23f,0.85f,0.78f}},
    {{{0.35f,0,0.19f}, {0.012f,0.80f,0.01f}}, {0.23f,0.85f,0.78f}},
    {{{0,0.83f,0.19f}, {0.20f,0.035f,0.01f}}, {0.96f,0.68f,0.22f}},
    {{{-0.44f,0,0.19f}, {0.025f,0.60f,0.012f}}, {0.15f,0.75f,0.78f}},
    {{{0.44f,0,0.19f}, {0.025f,0.60f,0.012f}}, {0.15f,0.75f,0.78f}}
};
kitvr::hub::Prop scanner("interactive", "SCANNER", {{-3.0f, -0.25f, 0.45f}, {0.5f, 1.1f, 0.3f}},
                         [](kitvr::hub::ModeHost& host) { host.scanner(); }, parts, sizeof(parts)/sizeof(parts[0]));
kitvr::hub::Registrar registration(scanner);
}
