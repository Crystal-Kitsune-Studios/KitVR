#include "hub/hub.h"
#include "hub/settings.h"

#include <cassert>
#include <cmath>
#include <cstring>

using namespace kitvr::hub;

struct Item final : IHubInteractable {
    bool hovered = false;
    const char* modeId() const override { return "desktop"; }
    const char* label() const override { return "Desk"; }
    Box bounds() const override { return {{0, 0, -2}, {0.5f, 0.5f, 0.5f}}; }
    void hover(bool value) override { hovered = value; }
    const char* select() override { return modeId(); }
    void enter(ModeHost&) override {}
};

struct Host final : ModeHost {
    int streams = 0;
    bool theater = false;
    int settingsCalls = 0, scannerCalls = 0, quitCalls = 0;
    void stream(bool value) override { ++streams; theater = value; }
    void settings() override { ++settingsCalls; }
    void scanner() override { ++scannerCalls; }
    void quit() override { ++quitCalls; }
};

int main() {
    Vec3 offset{};
    const Vec3 head{};
    const Vec3 forward{0, 0, -1};
    move(offset, head, forward, 0.1f, 0.0f, 0.1f);
    assert(offset.x == 0 && offset.z == 0);
    move(offset, head, forward, 0.0f, 1.0f, 0.1f);
    assert(std::abs(offset.z + 0.15f) < 0.0001f);
    move(offset, head, {1, 0, 0}, 0.0f, 1.0f, 0.1f);
    assert(std::abs(offset.x - 0.15f) < 0.0001f);
    offset = {3.44f, 0, 0};
    move(offset, head, forward, 1, 0, 0.1f);
    assert(std::abs(offset.x - 3.45f) < 0.0001f);
    offset = {4, 0, 0};
    move(offset, head, forward, 1, 0, 0.1f);
    assert(offset.x == 4);
    move(offset, head, forward, -1, 0, 0.1f);
    assert(offset.x < 4);
    offset = {};
    move(offset, head, {0, 1, 0}, 0, 1, 0.1f);
    assert(offset.x == 0 && offset.z == 0);
    offset = {0, 0, -0.65f};
    move(offset, head, forward, 0, 1, 0.1f);
    assert(std::abs(offset.z + 0.675f) < 0.0001f); // stop at the table
    move(offset, head, forward, 1, 1, 0.1f);
    assert(offset.x > 0 && std::abs(offset.z + 0.675f) < 0.0001f); // slide along it
    offset = {0, 0, -1.20f};
    move(offset, head, forward, 1, 0, 0.1f);
    assert(offset.x > 0); // physical tracking inside furniture can move back out
    offset = {-2.0f, 0, 1.10f};
    move(offset, head, forward, -1, 0, 0.1f);
    assert(offset.x < -2.10f); // the scanner nook entrance is open
    offset = {-1.95f, 0, 0.58f};
    move(offset, head, forward, -1, 0, 0.1f);
    assert(std::abs(offset.x + 1.985f) < 0.0001f); // the doorway post is solid
    assert(floorHeight(1.0f, -1.0f) == 0.0f);
    assert(std::abs(floorHeight(1.0f, -1.52f) - 0.15f) < 0.0001f);
    assert(std::abs(floorHeight(1.0f, -1.90f) - 0.30f) < 0.0001f);
    assert(std::abs(floorHeight(1.0f, -2.30f) - 0.45f) < 0.0001f);
    assert(std::abs(floorHeight(2.5f, -2.30f) - 0.45f) < 0.0001f);
    assert(floorHeight(0.0f, -2.30f) == 0.0f);
    const float ramp = floorHeight(1.0f, -1.41f);
    assert(ramp > 0.0f && ramp < 0.15f);
    offset = {0.9f, 0, -1.5f};
    for (int i = 0; i < 5; ++i) move(offset, head, forward, 0, 1, 0.1f);
    assert(offset.z < -2.2f && floorHeight(offset.x, offset.z) > 0.44f);
    assert(daylight(0, 0) == 0.0f);
    assert(daylight(7, 0) == 0.5f);
    assert(daylight(12, 0) == 1.0f);
    assert(daylight(19, 0) == 0.5f);
    assert(daylight(24, 0) == 1.0f);
    Registry registry;
    Item item;
    assert(registry.add(item));
    assert(!registry.add(item));
    ModeManager modes(registry);
    Ray ray{{0, 0, 0}, {0, 0, -1}};
    modes.point(&ray, false);
    assert(item.hovered);
    // Both the eye and controller ray move by the same world offset.
    Vec3 moved{};
    move(moved, head, forward, 1, 0, 0.1f);
    Ray movedRay{{moved.x, moved.y, moved.z}, {0, 0, -1}};
    modes.point(&movedRay, false);
    assert(modes.hovered() == &item);
    modes.point(&ray, true);
    assert(!item.hovered && modes.fade() == 0.0f);
    modes.update(0.25f);
    assert(std::strcmp(modes.mode(), "desktop") == 0 && modes.fade() == 1.0f);
    modes.update(0.25f);
    assert(modes.fade() == 0.0f);
    assert(!modes.request("unknown"));
    assert(modes.request("hub"));
    modes.update(0.5f);
    assert(std::strcmp(modes.mode(), "hub") == 0);
    ray.direction = {0, 1, 0};
    modes.point(&ray, false);
    assert(!item.hovered);
    ray.direction = {0, 0, -1};
    modes.point(nullptr, false);
    modes.point(&ray, true);
    assert(!modes.transitioning());
    modes.point(&ray, false);
    modes.point(&ray, true);
    assert(modes.transitioning());

    Host host;
    Registry& registered = Registry::instance();
    for (const char* id : {"theater", "desktop", "interactive", "settings", "exit"}) {
        assert(registered.find(id));
        assert(registered.find(id)->partCount() > 0);
        registered.find(id)->enter(host);
        const auto center = registered.find(id)->bounds().center;
        const Ray target{{0, 0, 0}, center};
        ModeManager layout(registered);
        layout.point(&target, false);
        assert(layout.hovered() == registered.find(id));
    }
    {
        ModeManager layout(registered);
        const Ray scannerFromEntrance{{-1.5f, 0, 1.1f}, {-1.5f, -0.25f, -0.65f}};
        layout.point(&scannerFromEntrance, false);
        assert(layout.hovered() == registered.find("interactive"));
        const Ray doorFromRoom{{0, 0, 1}, {-1.75f, -0.35f, 2.78f}};
        layout.point(&doorFromRoom, false);
        assert(layout.hovered() == registered.find("exit"));
    }
    assert(host.streams == 2 && !host.theater);
    assert(host.scannerCalls == 1 && host.settingsCalls == 1 && host.quitCalls == 1);

    Settings settings;
    const auto select = [&](int row) {
        Ray target{{0, 0, 0}, {0, Settings::bounds(row).center.y / 1.55f, -1}};
        settings.point(&target, false);
        return settings.point(&target, true);
    };
    assert(select(0) == SettingAction::Changed && !settings.dayCycle);
    assert(select(1) == SettingAction::Changed && !settings.bootDesktop);
    assert(select(2) == SettingAction::Changed && settings.muted);
    assert(select(3) == SettingAction::Changed && settings.volume == 0);
    assert(select(3) == SettingAction::Changed && settings.volume == 0);
    assert(select(4) == SettingAction::Changed && settings.volume == 10);
    settings.volume = 100;
    assert(select(4) == SettingAction::Changed && settings.volume == 100);
    assert(select(5) == SettingAction::Pairing);
    assert(select(6) == SettingAction::Back);
    settings.point(nullptr, false);
    Ray row{{0, 0, 0}, {0, Settings::bounds(0).center.y / 1.55f, -1}};
    assert(settings.point(&row, true) == SettingAction::None);
    assert(!settings.dayCycle);
}
