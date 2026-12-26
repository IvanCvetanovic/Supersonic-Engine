#include "core/PointerGestures.hpp"

#include <algorithm>
#include <cmath>

#include "core/DetMath.hpp"
#include "core/UICanvas.hpp"
#include "core/ViewportInfo.hpp"

namespace Supersonic {

namespace {

const Contact* contactWithId(std::span<const Contact> contacts, int id) {
    for (const Contact& contact : contacts) {
        if (contact.id == id) return &contact;
    }
    return nullptr;
}

// Down, and not a new landing under an id that is already taken (the old contact ended without saying so).
bool stillDown(const Contact* contact) {
    return contact != nullptr && contact->phase == ContactPhase::Moved;
}

GestureEvent event(GestureEvent::Type type, const glm::vec2& position, const glm::vec2& start) {
    GestureEvent out;
    out.type = type;
    out.position = position;
    out.start = start;
    return out;
}

} // namespace

void PointerGestures::stampTwo(GestureEvent& event) const {
    event.scale = m_scale;
    event.rotation = m_rotation;
    event.pinching = m_pinching;
    event.rotating = m_rotating;
}

void PointerGestures::Cancel(std::vector<GestureEvent>& out) {
    using Type = GestureEvent::Type;
    const auto give = [&](Type type, const glm::vec2& position, const glm::vec2& start) {
        GestureEvent end = event(type, position, start);
        end.held = m_held;
        end.cancelled = true;
        out.push_back(end);
    };
    switch (m_state) {
    case State::Holding:
        give(Type::HoldEnd, m_first.last, m_first.start);
        break;
    case State::Dragging:
        give(Type::DragEnd, m_first.last, m_first.start);
        break;
    case State::TwoFinger:
        m_held = false;
        give(Type::TwoFingerEnd, m_twoLast, m_twoStart);
        stampTwo(out.back());
        break;
    default:
        break;
    }
    m_state = State::Idle;
    m_hasLastTap = false;
}

void PointerGestures::Update(std::span<const Contact> contacts, float dt, std::vector<GestureEvent>& out, const MayStart& mayStart) {
    using Type = GestureEvent::Type;
    const float step = std::isfinite(dt) && dt > 0.0f ? dt : 0.0f;
    m_clock += step;

    const auto landed = [&](const Contact& contact) {
        return contact.phase == ContactPhase::Began && (!mayStart || mayStart(contact));
    };
    const auto beyondSlop = [&](const glm::vec2& position) {
        return glm::length(position - m_first.start) > settings.slopPixels;
    };
    const auto beginTwo = [&](const Contact& second) {
        m_second = Finger{second.id, second.position, second.position};
        m_twoStart = m_twoLast = (m_first.last + second.position) * 0.5f;
        m_state = State::TwoFinger;
        m_held = false;
        m_hasLastTap = false;
        m_lastAxis = second.position - m_first.last;
        m_startSpan = glm::length(m_lastAxis);
        m_scale = 1.0f;
        m_rotation = 0.0f;
        m_pinching = m_rotating = false;
        out.push_back(event(Type::TwoFingerBegin, m_twoStart, m_twoStart));
        stampTwo(out.back());
    };
    // Which way the drag that ends at `position` was flicked: far enough, soon enough, and not after a hold.
    const auto swipeOf = [&](const glm::vec2& position) {
        const glm::vec2 moved = position - m_first.start;
        if (!(settings.swipePixels > 0.0f) || m_held || !(glm::length(moved) >= settings.swipePixels)) return SwipeDirection::None;
        if (settings.swipeSeconds > 0.0f && m_clock - m_pressedAt > static_cast<double>(settings.swipeSeconds)) return SwipeDirection::None;
        if (std::abs(moved.x) >= std::abs(moved.y)) return moved.x < 0.0f ? SwipeDirection::Left : SwipeDirection::Right;
        return moved.y < 0.0f ? SwipeDirection::Up : SwipeDirection::Down;
    };
    const auto drag = [&](Type type, const glm::vec2& position, const glm::vec2& delta) {
        GestureEvent moved = event(type, position, m_first.start);
        moved.delta = delta;
        moved.held = m_held;
        if (type == Type::DragEnd) moved.swipe = swipeOf(position);
        out.push_back(moved);
    };
    // The line between the two fingers: how long it is against how long it began, and how far it has turned, one step at a time.
    const auto measureTwo = [&](const glm::vec2& axis) {
        const float span = glm::length(axis);
        m_scale = m_startSpan > 0.0f ? span / m_startSpan : 1.0f;
        if (span > 0.0f) {
            if (glm::length(m_lastAxis) > 0.0f) {
                m_rotation += DetMath::atan2(m_lastAxis.x * axis.y - m_lastAxis.y * axis.x, m_lastAxis.x * axis.x + m_lastAxis.y * axis.y);
            }
            m_lastAxis = axis;
        }
        if (settings.pinchPixels > 0.0f && std::abs(span - m_startSpan) >= settings.pinchPixels) m_pinching = true;
        if (settings.rotateRadians > 0.0f && std::abs(m_rotation) >= settings.rotateRadians) m_rotating = true;
    };

    // What is being waited for, or has just been lifted.
    if (m_state == State::Spent) {
        if (!stillDown(contactWithId(contacts, m_first.id))) m_state = State::Idle;
    } else if (m_state == State::TwoFinger) {
        const Contact* a = contactWithId(contacts, m_first.id);
        const Contact* b = contactWithId(contacts, m_second.id);
        const bool aDown = stillDown(a);
        const bool bDown = stillDown(b);
        if (aDown && bDown) {
            m_first.last = a->position;
            m_second.last = b->position;
            const glm::vec2 middle = (a->position + b->position) * 0.5f;
            GestureEvent moved = event(Type::TwoFingerMove, middle, m_twoStart);
            moved.delta = middle - m_twoLast;
            m_twoLast = middle;
            measureTwo(m_second.last - m_first.last);
            stampTwo(moved);
            out.push_back(moved);
        } else {
            const bool aEnded = a != nullptr && a->phase == ContactPhase::Ended;
            const bool bEnded = b != nullptr && b->phase == ContactPhase::Ended;
            if (aEnded) m_first.last = a->position;
            if (bEnded) m_second.last = b->position;
            GestureEvent end = event(Type::TwoFingerEnd, (m_first.last + m_second.last) * 0.5f, m_twoStart);
            end.cancelled = !aEnded && !bEnded;
            stampTwo(end);
            out.push_back(end);
            // Whichever is left says nothing until it lifts.
            if (bDown) m_first = m_second;
            m_state = aDown || bDown ? State::Spent : State::Idle;
        }
    } else if (m_state != State::Idle) {
        const Contact* contact = contactWithId(contacts, m_first.id);
        if (contact != nullptr && contact->phase == ContactPhase::Ended) {
            const glm::vec2 position = contact->position;
            if (m_state == State::Pressed && !beyondSlop(position)) {
                const bool second = m_hasLastTap && m_pressedAt - m_lastTapAt <= static_cast<double>(settings.doubleTapSeconds) &&
                                    glm::length(m_first.start - m_lastTapStart) <= settings.doubleTapPixels;
                GestureEvent tap = event(Type::Tap, position, m_first.start);
                tap.taps = second ? 2 : 1;
                out.push_back(tap);
                m_hasLastTap = !second;
                m_lastTapAt = m_clock;
                m_lastTapStart = m_first.start;
            } else if (m_state == State::Holding) {
                out.push_back(event(Type::HoldEnd, position, m_first.start));
            } else {
                // Moved and lifted within one frame: a drag all the same.
                if (m_state == State::Pressed) drag(Type::DragBegin, position, position - m_first.start);
                drag(Type::DragEnd, position, m_state == State::Pressed ? glm::vec2(0.0f) : position - m_first.last);
                m_hasLastTap = false;
            }
            m_state = State::Idle;
        } else if (!stillDown(contact)) {
            Cancel(out);
        } else {
            const glm::vec2 position = contact->position;
            const Contact* second = nullptr;
            for (const Contact& other : contacts) {
                if (other.id != m_first.id && landed(other)) {
                    second = &other;
                    break;
                }
            }
            if (second != nullptr) {
                if (m_state == State::Holding || m_state == State::Dragging) Cancel(out);
                m_first.last = position;
                beginTwo(*second);
            } else if (m_state == State::Dragging) {
                drag(Type::DragMove, position, position - m_first.last);
                m_first.last = position;
            } else {
                m_first.last = position;
                if (beyondSlop(position)) {
                    m_held = m_state == State::Holding;
                    m_state = State::Dragging;
                    m_hasLastTap = false;
                    drag(Type::DragBegin, position, position - m_first.start);
                } else if (m_state == State::Pressed) {
                    m_pressSeconds += step;
                    if (m_pressSeconds >= settings.holdSeconds) {
                        m_state = State::Holding;
                        m_hasLastTap = false;
                        out.push_back(event(Type::Hold, position, m_first.start));
                    }
                }
            }
        }
    }

    // A landing: the same frame a gesture ended in, or any later one.
    if (m_state != State::Idle) return;
    for (const Contact& contact : contacts) {
        if (!landed(contact)) continue;
        if (m_state == State::Idle) {
            m_first = Finger{contact.id, contact.position, contact.position};
            m_state = State::Pressed;
            m_held = false;
            m_pressSeconds = 0.0f;
            m_pressedAt = m_clock;
        } else {
            beginTwo(contact);
            return;
        }
    }
}

namespace {

std::vector<Contact> contactsNow() {
    std::vector<Contact> contacts;
    const int count = Input::ContactCount();
    contacts.reserve(static_cast<std::size_t>(count));
    for (int i = 0; i < count; ++i) contacts.push_back(Input::GetContact(i));
    return contacts;
}

// Where a finger may land: inside the view, over the game (a lone contact is the pointer, which pointerOverGame speaks for), and wherever the game says.
PointerGestures::MayStart landingRule(const entt::registry& registry, const std::vector<Contact>& contacts, const PointerGestures::MayStart& also) {
    // Fingers on the screen: one lifted this frame is still in the list, and is not one.
    const auto down = std::count_if(contacts.begin(), contacts.end(), [](const Contact& c) { return c.phase != ContactPhase::Ended; });
    const ViewportInfo* view = registry.ctx().find<ViewportInfo>();
    return [view, down, &also](const Contact& contact) {
        if (view != nullptr) {
            const UIRect& rect = view->rect;
            if (!(contact.position.x >= rect.min.x && contact.position.x <= rect.max.x && contact.position.y >= rect.min.y &&
                  contact.position.y <= rect.max.y)) {
                return false;
            }
            if (down == 1 && !view->pointerOverGame) return false;
        }
        return !also || also(contact);
    };
}

} // namespace

float TickGesturePixelsPerUnit(const entt::registry& registry) {
    const ViewportInfo* view = registry.ctx().find<ViewportInfo>();
    if (view == nullptr) return 1.0f;
    const glm::vec2 size = view->rect.size();
    return size.x >= 1.0f && size.y >= 1.0f ? UICanvas::ScaleFor(size) : 1.0f;
}

void TickGestures::Tick(std::span<const Contact> contacts, float pixelsPerUnit, std::vector<GestureEvent>& out, const PointerGestures::MayStart& mayStart) {
    const float unit = std::isfinite(pixelsPerUnit) && pixelsPerUnit > 0.0f ? pixelsPerUnit : 1.0f;
    // The machine is fed one "second" a tick, so its times are tick counts and its sums exact.
    GestureSettings& machine = m_machine.settings;
    machine.holdSeconds = static_cast<float>(std::max(settings.holdTicks, 0));
    machine.doubleTapSeconds = static_cast<float>(std::max(settings.doubleTapTicks, 0));
    machine.swipeSeconds = static_cast<float>(std::max(settings.swipeTicks, 0));
    machine.slopPixels = settings.slop * unit;
    machine.doubleTapPixels = settings.doubleTapDistance * unit;
    machine.swipePixels = settings.swipeDistance * unit;
    machine.pinchPixels = settings.pinchDistance * unit;
    machine.rotateRadians = settings.rotateRadians;

    // The phases, from what the last tick saw down. A lift is listed by the frame for one frame only, which may have run no tick: a finger that is simply gone has
    // lifted where it was last seen.
    const auto wasDown = [this](int id) { return std::any_of(m_down.begin(), m_down.end(), [id](const Down& d) { return d.id == id; }); };
    std::vector<Contact> list;
    std::vector<Down> down;
    for (const Contact& contact : contacts) {
        Contact seen = contact;
        seen.delta = glm::vec2(0.0f);
        // A lift no tick saw down (or one this frame's earlier tick already took) is passed on as it is: the machine starts nothing on it.
        if (contact.phase != ContactPhase::Ended) {
            seen.phase = wasDown(contact.id) ? ContactPhase::Moved : ContactPhase::Began;
            down.push_back(Down{contact.id, contact.position});
        }
        list.push_back(seen);
    }
    for (const Down& gone : m_down) {
        if (std::none_of(contacts.begin(), contacts.end(), [&](const Contact& c) { return c.id == gone.id; })) {
            list.push_back(Contact{gone.id, gone.position, glm::vec2(0.0f), ContactPhase::Ended});
        }
    }
    m_down = std::move(down);
    m_machine.Update(list, 1.0f, out, mayStart);
}

void TickGesturesFromInput(TickGestures& gestures, const entt::registry& registry, std::vector<GestureEvent>& out, const PointerGestures::MayStart& also) {
    const std::vector<Contact> contacts = contactsNow();
    gestures.Tick(contacts, TickGesturePixelsPerUnit(registry), out, landingRule(registry, contacts, also));
}

void UpdateFromInput(PointerGestures& gestures, const entt::registry& registry, float dt, std::vector<GestureEvent>& out,
                     const PointerGestures::MayStart& also) {
    if (!Input::WindowFocused() || Input::CursorCaptureSuppressed() || Input::EffectiveCursorMode() == CursorMode::Locked) {
        gestures.Cancel(out);
        return;
    }
    const std::vector<Contact> contacts = contactsNow();
    gestures.Update(contacts, dt, out, landingRule(registry, contacts, also));
}

} // namespace Supersonic
