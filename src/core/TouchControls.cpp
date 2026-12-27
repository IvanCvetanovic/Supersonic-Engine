#include "core/TouchControls.hpp"

#include <algorithm>
#include <climits>
#include <cmath>
#include <utility>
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

// What the scene authored, kept the first time anything moves or sizes a widget.
void noteAuthored(UIVirtualStickComponent& stick) {
    if (!stick.authored) stick.authored = UIAuthoredPlacement{stick.anchor, stick.offset, stick.radius, stick.knobRadius};
}
void noteAuthored(UITouchButtonComponent& button) {
    if (!button.authored) button.authored = UIAuthoredPlacement{button.anchor, button.offset, button.radius, 0.0f};
}

// The offset that keeps the centre where it is when the radius grows by `by`: an offset is measured inward to the widget's edge, except on an axis the anchor
// centres. An edge does not go past the edge it is anchored to.
glm::vec2 offsetAboutCentre(UIAnchor anchor, const glm::vec2& offset, float by) {
    const UIRect screen{glm::vec2(0.0f), glm::vec2(2.0f)};
    const glm::vec2 point = UICanvas::Place(anchor, glm::vec2(0.0f), glm::vec2(0.0f), screen).min;
    glm::vec2 out = offset;
    if (point.x != 1.0f) out.x = std::max(out.x - by, std::min(offset.x, 0.0f));
    if (point.y != 1.0f) out.y = std::max(out.y - by, std::min(offset.y, 0.0f));
    return out;
}

// The size of one widget, its stick's knob keeping the share it had. The offset is the caller's.
void setRadius(entt::registry& registry, entt::entity widget, float radius) {
    if (auto* stick = registry.try_get<UIVirtualStickComponent>(widget)) {
        noteAuthored(*stick);
        if (stick->radius > 0.0f) stick->knobRadius *= radius / stick->radius;
        stick->radius = radius;
    } else if (auto* button = registry.try_get<UITouchButtonComponent>(widget)) {
        noteAuthored(*button);
        button->radius = radius;
    }
}

// Every named widget with the key a layout finds it by, in the order a load keeps.
struct Keyed {
    ControlPlacement key;
    entt::entity entity{entt::null};
};

std::vector<Keyed> keyedWidgets(const entt::registry& registry) {
    std::vector<Keyed> out;
    const auto add = [&](entt::entity entity, bool stick, const std::string& name, UIAnchor anchor, const glm::vec2& offset, float radius) {
        if (!name.empty()) out.push_back(Keyed{ControlPlacement{stick, name, 0, anchor, offset, radius}, entity});
    };
    for (auto [entity, stick] : registry.view<const UIVirtualStickComponent>().each()) {
        add(entity, true, stick.name, stick.anchor, stick.offset, stick.radius);
        if (!stick.name.empty() && stick.authored && stick.knobRadius != stick.authored->knobRadius) out.back().key.knob = stick.knobRadius;
    }
    for (auto [entity, button] : registry.view<const UITouchButtonComponent>().each()) add(entity, false, button.name, button.anchor, button.offset, button.radius);
    std::sort(out.begin(), out.end(), [&registry](const Keyed& a, const Keyed& b) {
        return std::make_tuple(a.key.stick ? 0 : 1, a.key.name, UIInput::ClickKeyOf(registry, a.entity)) <
               std::make_tuple(b.key.stick ? 0 : 1, b.key.name, UIInput::ClickKeyOf(registry, b.entity));
    });
    for (std::size_t i = 1; i < out.size(); ++i) {
        if (out[i - 1].key.stick == out[i].key.stick && out[i - 1].key.name == out[i].key.name) out[i].key.nth = out[i - 1].key.nth + 1;
    }
    return out;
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

glm::vec2 OffsetFor(UIAnchor anchor, const glm::vec2& centre, float radius, const UIRect& area, float scale) {
    const glm::vec2 size(2.0f * std::max(radius, 0.0f) * scale);
    const UIRect base = UICanvas::Place(anchor, glm::vec2(0.0f), size, area);
    // Which way an offset moves at this anchor: inward, so +1 or -1 on each axis.
    const glm::vec2 inward = UICanvas::Place(anchor, glm::vec2(1.0f), size, area).min - base.min;
    if (!(scale > 0.0f)) return glm::vec2(0.0f);
    return (centre - (base.min + base.max) * 0.5f) * inward / scale;
}

std::vector<ControlPlacement> CurrentLayout(const entt::registry& registry) {
    std::vector<ControlPlacement> out;
    for (const Keyed& widget : keyedWidgets(registry)) out.push_back(widget.key);
    return out;
}

int ApplyLayout(entt::registry& registry, std::span<const ControlPlacement> layout) {
    int applied = 0;
    for (const Keyed& widget : keyedWidgets(registry)) {
        const auto found = std::find_if(layout.begin(), layout.end(), [&widget](const ControlPlacement& p) {
            return p.stick == widget.key.stick && p.name == widget.key.name && p.nth == widget.key.nth;
        });
        if (found == layout.end()) continue;
        if (widget.key.stick) {
            auto& stick = registry.get<UIVirtualStickComponent>(widget.entity);
            noteAuthored(stick);
            stick.anchor = found->anchor;
            stick.offset = found->offset;
            stick.radius = found->radius;
            stick.knobRadius = found->knob > 0.0f ? found->knob : stick.authored->knobRadius;
        } else {
            auto& button = registry.get<UITouchButtonComponent>(widget.entity);
            noteAuthored(button);
            button.anchor = found->anchor;
            button.offset = found->offset;
            button.radius = found->radius;
        }
        ++applied;
    }
    return applied;
}

Json::Value LayoutToJson(std::span<const ControlPlacement> layout) {
    Json::Array widgets;
    for (const ControlPlacement& p : layout) {
        Json::Object entry;
        entry.emplace("Kind", Json::Value(std::string(p.stick ? "stick" : "button")));
        entry.emplace("Name", Json::Value(p.name));
        if (p.nth > 0) entry.emplace("Nth", Json::Value(static_cast<double>(p.nth)));
        entry.emplace("Anchor", Json::Value(static_cast<double>(static_cast<int>(p.anchor))));
        entry.emplace("Offset", Json::Value(Json::Array{Json::Value(static_cast<double>(p.offset.x)), Json::Value(static_cast<double>(p.offset.y))}));
        entry.emplace("Radius", Json::Value(static_cast<double>(p.radius)));
        if (p.knob > 0.0f) entry.emplace("Knob", Json::Value(static_cast<double>(p.knob)));
        widgets.emplace_back(std::move(entry));
    }
    Json::Object out;
    out.emplace("Widgets", Json::Value(std::move(widgets)));
    return Json::Value(std::move(out));
}

std::optional<std::vector<ControlPlacement>> LayoutFromJson(const Json::Value& value) {
    if (!value["Widgets"].IsArray()) return std::nullopt;
    const auto whole = [](const Json::Value& v, double most, double fallback) {
        const double n = v.AsNumber(fallback);
        return n >= 0.0 && n <= most && n == std::floor(n) ? n : -1.0;
    };
    const auto finite = [](const Json::Value& v) { return v.IsNumber() && std::isfinite(v.AsFloat()); };
    std::vector<ControlPlacement> out;
    for (const Json::Value& entry : value["Widgets"].AsArray()) {
        const std::string kind = entry["Kind"].AsString();
        const std::string name = entry["Name"].AsString();
        const double anchor = whole(entry["Anchor"], 8.0, -1.0);
        const double nth = whole(entry["Nth"], 1024.0, 0.0);
        const Json::Array& offset = entry["Offset"].AsArray();
        if ((kind != "stick" && kind != "button") || name.empty() || anchor < 0.0 || nth < 0.0) continue;
        if (offset.size() != 2 || !finite(offset[0]) || !finite(offset[1]) || !finite(entry["Radius"]) || entry["Radius"].AsFloat() < 0.0f) continue;
        // A knob that does not read is the scene's own.
        const float knob = finite(entry["Knob"]) ? std::max(entry["Knob"].AsFloat(), 0.0f) : 0.0f;
        out.push_back(ControlPlacement{kind == "stick", name, static_cast<uint32_t>(nth), static_cast<UIAnchor>(static_cast<int>(anchor)),
                                       {offset[0].AsFloat(), offset[1].AsFloat()}, entry["Radius"].AsFloat(), knob});
    }
    return out;
}

entt::entity Selected(const entt::registry& registry) {
    const auto* state = registry.ctx().find<TouchState>();
    return state != nullptr && state->editing && registry.valid(state->selected) ? state->selected : entt::entity{entt::null};
}

bool Resize(entt::registry& registry, entt::entity widget, float radius) {
    if (!std::isfinite(radius) || !registry.valid(widget)) return false;
    const float to = std::clamp(radius, kMinRadius, kMaxRadius);
    if (auto* stick = registry.try_get<UIVirtualStickComponent>(widget)) {
        const float by = to - stick->radius;
        setRadius(registry, widget, to);
        stick->offset = offsetAboutCentre(stick->anchor, stick->offset, by);
        return true;
    }
    if (auto* button = registry.try_get<UITouchButtonComponent>(widget)) {
        const float by = to - button->radius;
        setRadius(registry, widget, to);
        button->offset = offsetAboutCentre(button->anchor, button->offset, by);
        return true;
    }
    return false;
}

int ResetLayout(entt::registry& registry) {
    int reset = 0;
    const auto back = [&reset](auto& widget) {
        if (!widget.authored) return false;
        widget.anchor = widget.authored->anchor;
        widget.offset = widget.authored->offset;
        widget.radius = widget.authored->radius;
        ++reset;
        return true;
    };
    for (auto [entity, stick] : registry.view<UIVirtualStickComponent>().each()) {
        if (!back(stick)) continue;
        stick.knobRadius = stick.authored->knobRadius;
        stick.authored.reset();
    }
    for (auto [entity, button] : registry.view<UITouchButtonComponent>().each()) {
        if (back(button)) button.authored.reset();
    }
    return reset;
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
    const auto* settings = registry.ctx().find<TouchControlSettings>();
    const bool editing = settings != nullptr && settings->editing;
    const auto* before = registry.ctx().find<TouchState>();
    const bool switched = before != nullptr && before->editing != editing;
    // Written before anything returns: the captions keep above the safe area in a scene with no widget too.
    TouchState state{frame.safeInsets, editing};
    state.resize = editing && settings->resize;
    if (editing && !switched && before != nullptr) {
        state.selected = registry.valid(before->selected) ? before->selected : entt::entity{entt::null};
        state.pinch = state.resize ? before->pinch : -1;
        state.pinchDistance = before->pinchDistance;
        state.pinchRadius = before->pinchRadius;
    }
    TouchState& kept = registry.ctx().insert_or_assign(state);
    // Nothing to hold and nothing held before: a game's own virtual input is not spoken over.
    if (sticks.empty() && buttons.empty() && !Input::HasVirtualInput(VirtualSource::Widgets)) return;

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
        if (stick.contact >= 0 && (switched || find(entity) == nullptr || !stillHeld(frame.contacts, stick.contact))) stick.contact = -1;
    }
    for (auto [entity, button] : buttons.each()) {
        if (button.contact >= 0 && (switched || find(entity) == nullptr || (!editing && !button.enabled) || !stillHeld(frame.contacts, button.contact))) {
            button.contact = -1;
        }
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
        bool covered = false;   // a held widget is under the finger: without a free one to take it, the game still sees no tap through it
        bool taken = false;     // a widget got it, or the HUD over one keeps it
        for (auto it = placed.rbegin(); it != placed.rend(); ++it) {
            if (!inside(*it, contact.position)) continue;
            // The HUD over the widget keeps the finger: nothing under it can be over the HUD either.
            if (frame.blocked && frame.blocked(contact.position, it->layer, it->z)) {
                taken = true;
                break;
            }
            auto* stick = it->stick ? registry.try_get<UIVirtualStickComponent>(it->entity) : nullptr;
            auto* button = it->stick ? nullptr : registry.try_get<UITouchButtonComponent>(it->entity);
            if ((stick != nullptr && stick->contact >= 0) || (button != nullptr && button->contact >= 0)) {
                covered = true;
                continue;
            }
            covered = false;
            taken = true;
            if (editing) kept.selected = it->entity;
            if (stick != nullptr) {
                stick->contact = contact.id;
                stick->grab = contact.position - it->centre;
            } else if (button != nullptr) {
                if (editing) {
                    button->contact = contact.id;   // a disabled one is placed too, and nothing buzzes
                    button->grab = contact.position - it->centre;
                    break;
                }
                if (!button->enabled) {
                    held.claimedContacts.push_back(contact.id);   // it covers, and does nothing
                    break;
                }
                button->contact = contact.id;
                if (button->haptic > 0.0f) Input::Vibrate(button->haptic, 1.0f);
            }
            break;
        }
        // A second finger of a layout screen that resizes, on nothing that takes it, pinches the selected widget while a finger holds it.
        if (!taken && kept.resize && kept.pinch < 0 && !(frame.blocked && frame.blocked(contact.position, INT_MIN, INT_MIN))) {
            const auto* stick = registry.valid(kept.selected) ? registry.try_get<UIVirtualStickComponent>(kept.selected) : nullptr;
            const auto* button = registry.valid(kept.selected) ? registry.try_get<UITouchButtonComponent>(kept.selected) : nullptr;
            const int first = stick != nullptr ? stick->contact : button != nullptr ? button->contact : -1;
            const Contact* holding = first >= 0 ? contactWith(frame.contacts, first) : nullptr;
            const float apart = holding != nullptr ? glm::length(contact.position - holding->position) : 0.0f;
            if (apart >= 1.0f) {
                kept.pinch = contact.id;
                kept.pinchDistance = apart;
                kept.pinchRadius = stick != nullptr ? stick->radius : button->radius;
                covered = true;
            }
        }
        if (covered) held.claimedContacts.push_back(contact.id);
    }

    if (editing) {
        const UIRect area = Area(frame.view, frame.safeInsets);
        // The pinch, before the widget follows its finger, so it is placed at its new size.
        if (kept.pinch >= 0) {
            const auto* stick = registry.valid(kept.selected) ? registry.try_get<UIVirtualStickComponent>(kept.selected) : nullptr;
            const auto* button = registry.valid(kept.selected) ? registry.try_get<UITouchButtonComponent>(kept.selected) : nullptr;
            const int first = stick != nullptr ? stick->contact : button != nullptr ? button->contact : -1;
            const Contact* holding = first >= 0 ? contactWith(frame.contacts, first) : nullptr;
            const Contact* second = contactWith(frame.contacts, kept.pinch);
            if (holding == nullptr || second == nullptr || second->phase == ContactPhase::Ended) {
                kept.pinch = -1;
            } else {
                held.claimedContacts.push_back(kept.pinch);
                if (second->phase != ContactPhase::Began) {
                    const float times = glm::length(second->position - holding->position) / kept.pinchDistance;
                    setRadius(registry, kept.selected, std::clamp(kept.pinchRadius * times, kMinRadius, kMaxRadius));
                }
            }
        }
        const auto follow = [&](auto& widget) {
            const Contact* contact = contactWith(frame.contacts, widget.contact);
            if (contact == nullptr) return;
            held.claimedContacts.push_back(widget.contact);
            if (contact->phase == ContactPhase::Began) return;   // a tap leaves the authored numbers as they are
            // Inside the safe area; a widget wider than it sits at its start.
            const float radius = std::max(widget.radius, 0.0f) * frame.scale;
            const glm::vec2 centre = glm::max(area.min + radius, glm::min(contact->position - widget.grab, area.max - radius));
            noteAuthored(widget);
            widget.offset = OffsetFor(widget.anchor, centre, widget.radius, area, frame.scale);
        };
        for (auto [entity, stick] : sticks.each()) {
            stick.value = glm::vec2(0.0f);
            if (stick.contact >= 0 && find(entity) != nullptr) follow(stick);
        }
        for (auto [entity, button] : buttons.each()) {
            if (button.contact >= 0 && find(entity) != nullptr) follow(button);
        }
        Input::SetVirtualInput(held, VirtualSource::Widgets);
        return;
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
