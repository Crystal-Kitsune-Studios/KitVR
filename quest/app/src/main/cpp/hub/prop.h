#pragma once

#include "hub.h"

namespace kitvr::hub {

class Prop final : public IHubInteractable {
public:
    using Enter = void (*)(ModeHost&);
    Prop(const char* id, const char* text, Box box, Enter enter,
         const VisualPart* parts = nullptr, std::size_t count = 0)
        : id_(id), text_(text), box_(box), enter_(enter), parts_(parts), count_(count) {}
    const char* modeId() const override { return id_; }
    const char* label() const override { return text_; }
    Box bounds() const override { return box_; }
    std::size_t partCount() const override { return count_; }
    VisualPart part(std::size_t index) const override { return parts_[index]; }
    void hover(bool value) override { hovered_ = value; }
    const char* select() override { return id_; }
    void enter(ModeHost& host) override { enter_(host); }
    bool hovered() const { return hovered_; }
private:
    const char* id_;
    const char* text_;
    Box box_;
    Enter enter_;
    const VisualPart* parts_;
    std::size_t count_;
    bool hovered_ = false;
};

}  // namespace kitvr::hub
