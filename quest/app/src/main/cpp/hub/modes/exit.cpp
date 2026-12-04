#include "../prop.h"

namespace {
constexpr kitvr::hub::VisualPart parts[] = {
    {{{0,0,0}, {0.48f,1.20f,0.07f}}, {0.11f,0.17f,0.20f}},
    {{{0,0,-0.08f}, {0.38f,1.08f,0.012f}}, {0.24f,0.35f,0.37f}},
    {{{-0.44f,0,-0.09f}, {0.045f,1.16f,0.04f}}, {0.56f,0.67f,0.59f}},
    {{{0.44f,0,-0.09f}, {0.045f,1.16f,0.04f}}, {0.56f,0.67f,0.59f}},
    {{{0,1.12f,-0.09f}, {0.48f,0.055f,0.04f}}, {0.56f,0.67f,0.59f}},
    {{{0,0.80f,-0.10f}, {0.31f,0.025f,0.008f}}, {0.96f,0.78f,0.35f}},
    {{{0.27f,-0.05f,-0.10f}, {0.035f,0.10f,0.012f}}, {0.92f,0.47f,0.24f}},
    {{{0,-0.45f,-0.10f}, {0.29f,0.02f,0.008f}}, {0.19f,0.69f,0.70f}}
};
kitvr::hub::Prop door("exit", "EXIT", {{-1.75f, -0.35f, 3.78f}, {0.48f, 1.2f, 0.1f}},
                      [](kitvr::hub::ModeHost& host) { host.quit(); }, parts, sizeof(parts)/sizeof(parts[0]));
kitvr::hub::Registrar registration(door);
}
