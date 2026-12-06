#include "hub.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace kitvr::hub {

Registry& Registry::instance() {
    static Registry registry;
    return registry;
}

bool Registry::add(IHubInteractable& item) {
    const char* id = item.modeId();
    if (!id || !*id || std::strcmp(id, "hub") == 0 ||
        count_ == items_.size() || find(id)) return false;
    items_[count_++] = &item;
    return true;
}

IHubInteractable* Registry::find(const char* modeId) const {
    if (!modeId) return nullptr;
    for (std::size_t i = 0; i < count_; ++i) {
        if (std::strcmp(items_[i]->modeId(), modeId) == 0) return items_[i];
    }
    return nullptr;
}

Registrar::Registrar(IHubInteractable& item) {
    if (!Registry::instance().add(item)) std::abort();
}

bool intersect(const Ray& ray, const Box& box, float& distance) {
    const float origins[] = {ray.origin.x, ray.origin.y, ray.origin.z};
    const float directions[] = {ray.direction.x, ray.direction.y, ray.direction.z};
    const float centers[] = {box.center.x, box.center.y, box.center.z};
    const float sizes[] = {box.halfSize.x, box.halfSize.y, box.halfSize.z};
    float near = 0.0f;
    float far = 100.0f;
    for (int i = 0; i < 3; ++i) {
        if (!std::isfinite(origins[i]) || !std::isfinite(directions[i]) || sizes[i] <= 0.0f)
            return false;
        if (std::abs(directions[i]) < 1e-6f) {
            if (origins[i] < centers[i] - sizes[i] || origins[i] > centers[i] + sizes[i])
                return false;
        } else {
            float a = (centers[i] - sizes[i] - origins[i]) / directions[i];
            float b = (centers[i] + sizes[i] - origins[i]) / directions[i];
            if (a > b) std::swap(a, b);
            near = std::max(near, a);
            far = std::min(far, b);
            if (near > far) return false;
        }
    }
    distance = near;
    return true;
}

float daylight(int hour, int minute) {
    if (hour < 0 || hour > 23 || minute < 0 || minute > 59) return 1.0f;
    const int minutes = hour * 60 + minute;
    if (minutes < 360 || minutes >= 1200) return 0.0f;
    if (minutes < 480) return (minutes - 360) / 120.0f;
    if (minutes < 1080) return 1.0f;
    return (1200 - minutes) / 120.0f;
}

float floorHeight(float x, float z) {
    if (!std::isfinite(x) || !std::isfinite(z)) return 0.0f;
    const auto ramp = [](float value, float start, float width) {
        return std::clamp((value - start) / width, 0.0f, 1.0f);
    };
    const float stairs = ramp(x, 0.48f, 0.18f) * (1.0f - ramp(x, 1.90f, 0.18f));
    const float steps = 0.15f * (ramp(-z, 1.35f, 0.12f) +
                                  ramp(-z, 1.70f, 0.12f) +
                                  ramp(-z, 2.05f, 0.12f));
    const float upper = 0.45f * ramp(x, 0.30f, 0.20f) * ramp(-z, 2.05f, 0.12f);
    return std::max(stairs * steps, upper);
}

void move(Vec3& offset, Vec3 head, Vec3 forward, float stickX, float stickY, float seconds) {
    if (!std::isfinite(head.x) || !std::isfinite(head.z) ||
        !std::isfinite(forward.x) || !std::isfinite(forward.z) ||
        !std::isfinite(stickX) || !std::isfinite(stickY) ||
        !std::isfinite(seconds) || seconds <= 0.0f) return;
    const float length = std::hypot(stickX, stickY);
    const float headingLength = std::hypot(forward.x, forward.z);
    if (length <= 0.2f || headingLength < 0.01f) return;
    const float amount = (std::min(length, 1.0f) - 0.2f) / 0.8f *
                         (1.2f / roomScale) * std::min(seconds, 0.1f) / length;
    const float fx = forward.x / headingLength, fz = forward.z / headingLength;
    const float dx = (fx * stickY - fz * stickX) * amount;
    const float dz = (fz * stickY + fx * stickX) * amount;
    // Avoid snapping the view if the user physically walks outside the virtual bounds.
    const auto bounded = [](float current, float delta, float limit) {
        return std::clamp(current + delta, std::min(-limit, current), std::max(limit, current)) - current;
    };
    float x = head.x + offset.x, z = head.z + offset.z;
    float nextX = x + bounded(x, dx, 3.45f);
    float nextZ = z + bounded(z, dz, 3.65f);
    struct Obstacle { float minX, maxX, minZ, maxZ; };
    constexpr Obstacle obstacles[] = {
        {-3.25f, -1.05f, -0.95f, -0.05f}, // sofa
        {-0.50f, 0.50f, -1.50f, -0.90f},   // table
        {1.00f, 2.60f, -3.46f, -2.74f},    // workstation
        {0.35f, 0.95f, -3.40f, -2.80f},    // lab centerpiece
        {0.90f, 3.10f, 1.45f, 3.05f},      // bed
        {-2.33f, -2.21f, 0.51f, 0.65f},   // scanner nook posts
        {-2.33f, -2.21f, 1.65f, 1.79f},
    };
    constexpr float radius = 0.18f / roomScale;
    const auto clip = [](float current, float target, float side, float low, float high,
                         float sideLow, float sideHigh) {
        if (side <= sideLow || side >= sideHigh) return target;
        if (current <= low && target > low) return low;
        if (current >= high && target < high) return high;
        return target;
    };
    for (const auto& obstacle : obstacles)
        nextX = clip(x, nextX, z, obstacle.minX - radius, obstacle.maxX + radius,
                     obstacle.minZ - radius, obstacle.maxZ + radius);
    for (const auto& obstacle : obstacles)
        nextZ = clip(z, nextZ, nextX, obstacle.minZ - radius, obstacle.maxZ + radius,
                     obstacle.minX - radius, obstacle.maxX + radius);
    offset.x += nextX - x;
    offset.z += nextZ - z;
}

bool ModeManager::request(const char* modeId) {
    if (!modeId || target_ || std::strcmp(current_, modeId) == 0) return false;
    if (std::strcmp(modeId, "hub") != 0 && !registry_.find(modeId)) return false;
    target_ = std::strcmp(modeId, "hub") == 0 ? "hub" : registry_.find(modeId)->modeId();
    transition_ = 0.0f;
    if (hovered_) hovered_->hover(false);
    hovered_ = nullptr;
    return true;
}

void ModeManager::update(float seconds) {
    if (!target_ || !std::isfinite(seconds) || seconds < 0.0f) return;
    const float before = transition_;
    transition_ += seconds;
    if (before < 0.25f && transition_ >= 0.25f) current_ = target_;
    if (transition_ >= 0.5f) {
        target_ = nullptr;
        transition_ = 0.0f;
    }
}

float ModeManager::fade() const {
    if (!target_) return 0.0f;
    return transition_ < 0.25f ? transition_ * 4.0f : std::max(0.0f, 2.0f - transition_ * 4.0f);
}

void ModeManager::point(const Ray* ray, bool pressed) {
    IHubInteractable* closest = nullptr;
    float best = 100.0f;
    if (ray && !target_ && std::strcmp(current_, "hub") == 0) {
        for (std::size_t i = 0; i < registry_.count(); ++i) {
            float distance = 0.0f;
            auto& item = registry_.at(i);
            if (intersect(*ray, item.bounds(), distance) && distance < best) {
                closest = &item;
                best = distance;
            }
        }
    }
    if (hovered_ != closest) {
        if (hovered_) hovered_->hover(false);
        hovered_ = closest;
        if (hovered_) hovered_->hover(true);
    }
    if (hovered_ && pressed && !buttonDown_) request(hovered_->select());
    // A lost pointer must be released after it reappears before another selection.
    buttonDown_ = !ray || pressed;
}

}  // namespace kitvr::hub
