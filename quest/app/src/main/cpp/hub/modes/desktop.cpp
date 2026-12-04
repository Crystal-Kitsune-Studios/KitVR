#include "../prop.h"

namespace {
constexpr kitvr::hub::VisualPart parts[] = {
    {{{0,0,0}, {0.65f,0.38f,0.07f}}, {0.10f,0.12f,0.16f}},
    {{{0,0,0.08f}, {0.59f,0.32f,0.012f}}, {0.07f,0.17f,0.22f}},
    {{{0,0.12f,0.10f}, {0.38f,0.018f,0.008f}}, {0.22f,0.75f,0.79f}},
    {{{-0.18f,-0.02f,0.10f}, {0.19f,0.018f,0.008f}}, {0.77f,0.27f,0.55f}},
    {{{0,-0.34f,0.10f}, {0.40f,0.01f,0.008f}}, {0.39f,0.68f,0.68f}}
};
kitvr::hub::Prop pc("desktop", "DESKTOP", {{1.8f, 0.10f, -3.1f}, {0.65f, 0.38f, 0.12f}},
                    [](kitvr::hub::ModeHost& host) { host.stream(false); }, parts, sizeof(parts)/sizeof(parts[0]));
kitvr::hub::Registrar registration(pc);
}
