#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace kitvr::hub {

struct Vec3 { float x, y, z; };
struct Box { Vec3 center, halfSize; };
enum class Shape { Box, Cylinder };
struct VisualPart { Box relative; Vec3 color; Shape shape = Shape::Box; };

struct ModeHost {
    virtual ~ModeHost() = default;
    virtual void stream(bool theater) = 0;
    virtual void settings() = 0;
    virtual void scanner() = 0;
    virtual void quit() = 0;
};

struct IHubInteractable {
    virtual ~IHubInteractable() = default;
    virtual const char* modeId() const = 0;
    virtual const char* label() const = 0;
    virtual Box bounds() const = 0;
    virtual std::size_t partCount() const { return 0; }
    virtual VisualPart part(std::size_t) const { return {}; }
    virtual void hover(bool hovered) = 0;
    virtual const char* select() = 0;
    virtual void enter(ModeHost& host) = 0;
};

class Registry {
public:
    static Registry& instance();
    bool add(IHubInteractable& item);
    std::size_t count() const { return count_; }
    IHubInteractable& at(std::size_t index) const { return *items_[index]; }
    IHubInteractable* find(const char* modeId) const;
private:
    std::array<IHubInteractable*, 32> items_{};
    std::size_t count_ = 0;
};

struct Registrar {
    explicit Registrar(IHubInteractable& item);
};

struct Ray { Vec3 origin, direction; };
bool intersect(const Ray& ray, const Box& box, float& distance);
float daylight(int hour, int minute);

constexpr float roomScale = 0.8f;
float floorHeight(float x, float z);
// Offset is in Hub world space; head and forward are in OpenXR local space.
void move(Vec3& offset, Vec3 head, Vec3 forward, float stickX, float stickY, float seconds);

class ModeManager {
public:
    explicit ModeManager(Registry& registry) : registry_(registry) {}
    bool request(const char* modeId);
    void update(float seconds);
    void point(const Ray* ray, bool pressed);
    const char* mode() const { return current_; }
    float fade() const;
    bool transitioning() const { return target_ != nullptr; }
    IHubInteractable* hovered() const { return hovered_; }
private:
    Registry& registry_;
    const char* current_ = "hub";
    const char* target_ = nullptr;
    float transition_ = 0.0f;
    bool buttonDown_ = false;
    IHubInteractable* hovered_ = nullptr;
};

class Scanner {
public:
    virtual ~Scanner() = default;
    virtual bool available() const = 0;
    virtual void begin() = 0;
    virtual void end() = 0;
};

// TODO: connect a real spatial window and tracking implementation.
class ScannerStub final : public Scanner {
public:
    bool available() const override { return false; }
    void begin() override {}
    void end() override {}
};

}  // namespace kitvr::hub
