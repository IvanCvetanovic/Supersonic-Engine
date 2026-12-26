#include "core/TouchControls.hpp"

#include <algorithm>
#include <cmath>
#include <tuple>

#include "core/Activation.hpp"
#include "core/Components.hpp"
#include "core/UIInput.hpp"
#include "core/ViewportInfo.hpp"

namespace Supersonic {
namespace TouchControls {
namespace {

bool shown(const entt::registry& registry, entt::entity entity, bool visible) { return visible && Activation::IsActive(registry, entity); }

void place(std::vector<Placed>& out, const entt::registry& registry, entt::entity entity, bool stick, UIAnchor anchor, const glm::vec2& offset, float radius,
           const UIRect& area, float scale) {
    Placed placed;
    placed.entity = entity;
    placed.stick = stick;
    if (const auto* order = registry.try_get<UIOrderComponent>(entity)) {
        placed.layer = order->layer;
        placed.z = order->z;
    }
    placed.radius = std::max(radius, 0.0f) * scale;
    const UIRect rect = UICanvas::Place(anchor, offset * scale, glm::vec2(2.0f * placed.radius), area);
    placed.centre = (rect.min + rect.max) * 0.5f;
    out.push_back(placed);
}

bool inside(const Placed& widget, const glm::vec2& point) {
    const glm::vec2 from = point - widget.centre;
    return from.x * from.x + from.y * from.y <= widget.radius * widget.radius;
}

const Contact* contactWith(std::span<const Contact> contacts, int id) {
    for (const Contact& contact : contacts) {
        if (contact.id == id) return &contact;
    }
    return nullptr;
}

// The widget's finger is still its own: down, and not a new finger under an old id.
bool stillHeld(std::span<const Contact> contacts, int id) {
    const Contact* contact = contactWith(contacts, id);
    return contact != nullptr && contact->phase == ContactPhase::Moved;
}

} // namespace

UIRect Area(const UIRect& view, const glm::vec4& safeInsets) {
    UIRect area{view.min + glm::vec2(safeInsets.x, safeInsets.y), view.max - glm::vec2(safeInsets.z, safeInsets.w)};
    area.max = glm::max(area.max, area.min);
    return area;
}

std::vector<Placed> Layout(const entt::registry& registry, const UIRect& view, const glm::vec4& safeInsets, float scale) {
    std::vector<Placed> out;
    if (!UICanvas::HudVisible(registry)) return out;
    const UIRect area = Area(view, safeInsets);
    for (auto [entity, stick] : registry.view<const UIVirtualStickComponent>().each()) {
        if (shown(registry, entity, stick.visible)) place(out, registry, entity, true, stick.anchor, stick.offset, stick.radius, area, scale);
    }
    for (auto [entity, button] : registry.view<const UITouchButtonComponent>().each()) {
        if (shown(registry, entity, button.visible)) place(out, registry, entity, false, button.anchor, button.offset, button.radius, area, scale);
    }
    // Sticks under buttons within a layer and z; the same kind by its key, which a load keeps and a churned process does not change.
    std::sort(out.begin(), out.end(), [&registry](const Placed& a, const Placed& b) {
        return std::make_tuple(a.layer, a.z, a.stick ? 0 : 1, UIInput::ClickKeyOf(registry, a.entity)) <
               std::make_tuple(b.layer, b.z, b.stick ? 0 : 1, UIInput::ClickKeyOf(registry, b.entity));
    });
    return out;
}

glm::vec2 StickValue(const glm::vec2& offset, float radius, float deadZone) {
    const float length = std::sqrt(offset.x * offset.x + offset.y * offset.y);
    if (!(radius > 0.0f) || !(length > 0.0f)) return glm::vec2(0.0f);
    const float dead = std::clamp(deadZone, 0.0f, 0.95f);
    const float pushed = std::min(length / radius, 1.0f);
    if (!(pushed > dead)) return glm::vec2(0.0f);
    const float value = (pushed - dead) / (1.0f - dead);
    return glm::vec2(offset.x / length * value, -offset.y / length * value);
}

void Update(entt::registry& registry, const TouchFrame& frame) {
    auto sticks = registry.view<UIVirtualStickComponent>();
    auto buttons = registry.view<UITouchButtonComponent>();
    // Nothing to hold and nothing held before: a game's own virtual input is not spoken over.
    if (sticks.empty() && buttons.empty() && !Input::HasVirtualInput(VirtualSource::Widgets)) return;
    registry.ctx().insert_or_assign(TouchState{frame.safeInsets});

    const std::vector<Placed> placed =
        frame.active ? Layout(registry, frame.view, frame.safeInsets, frame.scale) : std::vector<Placed>{};
    const auto find = [&placed](entt::entity entity) -> const Placed* {
        for (const Placed& widget : placed) {
            if (widget.entity == entity) return &widget;
        }
        return nullptr;
    };

    // Release what is not shown, not held or not usable any more. The finger stays claimed (Input keeps a claim until it lifts).
    for (auto [entity, stick] : sticks.each()) {
        if (stick.contact >= 0 && (find(entity) == nullptr || !stillHeld(frame.contacts, stick.contact))) stick.contact = -1;
    }
    for (auto [entity, button] : buttons.each()) {
        if (button.contact >= 0 && (find(entity) == nullptr || !button.enabled || !stillHeld(frame.contacts, button.contact))) button.contact = -1;
    }

    VirtualInput held;

    // Capture: a finger that has just landed on a widget, on the one drawn on top of the ones free.
    const auto down = std::count_if(frame.contacts.begin(), frame.contacts.end(), [](const Contact& c) { return c.phase != ContactPhase::Ended; });
    const auto occupied = [&](int id) {
        for (auto [entity, stick] : sticks.each()) {
            if (stick.contact == id) return true;
        }
        for (auto [entity, button] : buttons.each()) {
            if (button.contact == id) return true;
        }
        return false;
    };
    for (const Contact& contact : frame.contacts) {
        if (contact.phase != ContactPhase::Began || occupied(contact.id)) continue;
        if (!frame.pointerOverGame && down == 1) continue;
        for (auto it = placed.rbegin(); it != placed.rend(); ++it) {
            if (!inside(*it, contact.position)) continue;
            auto* stick = it->stick ? registry.try_get<UIVirtualStickComponent>(it->entity) : nullptr;
            auto* button = it->stick ? nullptr : registry.try_get<UITouchButtonComponent>(it->entity);
            if ((stick != nullptr && stick->contact >= 0) || (button != nullptr && button->contact >= 0)) continue;
            // The HUD over the widget keeps the finger: nothing under it can be over the HUD either.
            if (frame.blocked && frame.blocked(contact.position, it->layer, it->z)) break;
            if (stick != nullptr) {
                stick->contact = contact.id;
            } else if (button != nullptr) {
                if (!button->enabled) {
                    held.claimedContacts.push_back(contact.id);   // it covers, and does nothing
                    break;
                }
                button->contact = contact.id;
                if (button->haptic > 0.0f) Input::Vibrate(button->haptic, 1.0f);
            }
            break;
        }
    }

    // What is held, read where the fingers are now.
    for (auto [entity, stick] : sticks.each()) {
        stick.value = glm::vec2(0.0f);
        if (stick.contact < 0) continue;
        const Placed* widget = find(entity);
        const Contact* contact = contactWith(frame.contacts, stick.contact);
        if (widget == nullptr || contact == nullptr) continue;
        stick.value = StickValue(contact->position - widget->centre, widget->radius, stick.deadZone);
        held.claimedContacts.push_back(stick.contact);
        if (!stick.axisX.empty()) held.axes.emplace_back(stick.axisX, stick.value.x);
        if (!stick.axisY.empty()) held.axes.emplace_back(stick.axisY, stick.value.y);
    }
    for (auto [entity, button] : buttons.each()) {
        if (button.contact < 0) continue;
        held.claimedContacts.push_back(button.contact);
        if (!button.action.empty()) held.actions.push_back(button.action);
    }
    Input::SetVirtualInput(held, VirtualSource::Widgets);
}

void UpdateFromInput(entt::registry& registry, const glm::vec4& safeInsets, bool active,
                     const std::function<bool(const glm::vec2&, int32_t, int32_t)>& blocked) {
    const ViewportInfo* viewport = registry.ctx().find<ViewportInfo>();
    TouchFrame frame;
    if (viewport != nullptr) {
        frame.view = viewport->rect;
        frame.scale = UICanvas::ScaleOf(registry, viewport->rect);
        frame.pointerOverGame = viewport->pointerOverGame;
    }
    frame.safeInsets = safeInsets;
    frame.contacts = Input::DeviceContacts();
    frame.active = active && viewport != nullptr && viewport->rect.size().x >= 1.0f && viewport->rect.size().y >= 1.0f;
    frame.blocked = blocked;
    Update(registry, frame);
}

} // namespace TouchControls
} // namespace Supersonic
