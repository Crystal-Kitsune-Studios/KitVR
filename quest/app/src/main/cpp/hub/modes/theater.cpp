#include "../prop.h"

namespace {
constexpr kitvr::hub::VisualPart parts[] = {
    {{{0,0,0}, {0.80f,0.48f,0.07f}}, {0.08f,0.10f,0.14f}},
    {{{0,0,0.08f}, {0.73f,0.40f,0.012f}}, {0.045f,0.07f,0.10f}},
    {{{0,-0.43f,0.09f}, {0.68f,0.013f,0.008f}}, {0.13f,0.72f,0.78f}},
    {{{0.68f,-0.43f,0.10f}, {0.015f,0.015f,0.008f}}, {0.92f,0.34f,0.49f}}
};
kitvr::hub::Prop tv("theater", "THEATER", {{-2.2f, -0.15f, -2.7f}, {0.8f, 0.48f, 0.1f}},
                    [](kitvr::hub::ModeHost& host) { host.stream(true); }, parts, sizeof(parts)/sizeof(parts[0]));
kitvr::hub::Registrar registration(tv);
}
