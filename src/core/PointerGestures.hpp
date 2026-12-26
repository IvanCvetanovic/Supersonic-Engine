#pragma once

#include <cstdint>
#include <functional>
#include <span>
#include <vector>

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include "core/Input.hpp"

namespace Supersonic {

// Turns contacts (Input::Contact: fingers, or the left mouse button as contact 0) into taps, holds, drags and a two-finger drag (card HS11).
// Optional: a game that wants other gestures reads Input itself.
//
// It names GESTURES, not meanings: that a quick drag pans and a drag after a hold draws a marquee is the game's to say (it reads `held`).
//
// FRAME level and local: feed it once a rendered frame, from outside the tick (a layer's OnUpdate), with the frame's own seconds. A
// replayed tick is handed recorded contacts; a gesture machine run inside the tick would be read by the simulation, which this is not for.

struct GestureSettings {
    // A press that stays within the slop this long is a hold.
    float holdSeconds{0.5f};
    // Movement past this many pixels from where the press landed is a drag, and no longer a tap or a hold.
    float slopPixels{12.0f};
    // A second tap whose press lands within this long of the first tap's release, and this near the first press, is a double tap.
    float doubleTapSeconds{0.3f};
    float doubleTapPixels{24.0f};

    // Swipes, pinches and turns (card HU14). 0 is off, and then every event is what it was without them.
    float swipePixels{0.0f};     // a drag that ends at least this far from where it was pressed is a swipe...
    float swipeSeconds{0.0f};    // ...when the press lasted no longer than this (0: any length of time)
    float pinchPixels{0.0f};     // `pinching` latches once the distance between the two fingers has changed by this
    float rotateRadians{0.0f};   // `rotating` latches once the two fingers have turned by this
};

// Which way a swipe went, in screen space (y grows downwards, so Up is towards the top). A tie of the two axes is horizontal.
enum class SwipeDirection : uint8_t { None, Left, Right, Up, Down };

struct GestureEvent {
    enum class Type : uint8_t {
        Tap,              // pressed and released within the slop before the hold time; `taps` is 1, or 2 on a double tap
        Hold,             // still within the slop at holdSeconds
        HoldEnd,          // released, or cancelled, while holding
        DragBegin,        // moved past the slop (`held` when it was held first)
        DragMove,         // every update while dragging, moving or not
        DragEnd,
        TwoFingerBegin,   // a second contact landed while one was down; positions are their middle
        TwoFingerMove,
        TwoFingerEnd,     // either of the two lifted
    };
    Type type{Type::Tap};
    glm::vec2 position{0.0f};   // where the contact is (the middle of two)
    glm::vec2 start{0.0f};      // where it was pressed (the middle of two, when the second landed)
    glm::vec2 delta{0.0f};      // since the last Drag or TwoFinger event; DragBegin's is from `start`
    int taps{0};                // Tap only
    bool held{false};           // Drag*: the drag started from a hold
    bool cancelled{false};      // ended without a release: Cancel, a second finger, or a contact that vanished

    // HU14.
    SwipeDirection swipe{SwipeDirection::None};   // DragEnd only: not after a hold and not when cancelled
    float scale{1.0f};          // TwoFinger*: the distance between the fingers over what it was at the begin (1 when that was nothing)
    float rotation{0.0f};       // TwoFinger*: radians turned since the begin, summed, positive clockwise on screen
    bool pinching{false};       // TwoFinger*: past pinchPixels at some point of this gesture (it does not clear until it ends)
    bool rotating{false};       // TwoFinger*: past rotateRadians, the same
};

class PointerGestures {
public:
    // Whether a contact that has just landed may start a gesture (or join one as the second finger). Empty lets all.
    using MayStart = std::function<bool(const Contact&)>;

    GestureSettings settings;

    // Advances by one frame of contacts and `dt` seconds (not finite or negative is 0; the frame a contact lands on does not count),
    // appending what happened.
    void Update(std::span<const Contact> contacts, float dt, std::vector<GestureEvent>& out, const MayStart& mayStart = {});

    // Gives up what is in progress: a hold, drag or two-finger drag ends with `cancelled`, a press is dropped. The contacts still
    // down do nothing until they lift and land again.
    void Cancel(std::vector<GestureEvent>& out);

    // Nothing in progress, and no finger being waited for.
    bool Idle() const { return m_state == State::Idle; }

private:
    enum class State : uint8_t { Idle, Pressed, Holding, Dragging, TwoFinger, Spent };
    struct Finger {
        int id{-1};
        glm::vec2 start{0.0f};
        glm::vec2 last{0.0f};
    };

    // Puts what the two fingers have done on an event.
    void stampTwo(GestureEvent& event) const;

    State m_state{State::Idle};
    Finger m_first;
    Finger m_second;
    glm::vec2 m_twoStart{0.0f};
    glm::vec2 m_twoLast{0.0f};
    float m_pressSeconds{0.0f};
    bool m_held{false};

    // The two fingers (HU14): the distance they began at, the line from the first to the second as it was last, and what has turned.
    float m_startSpan{0.0f};
    glm::vec2 m_lastAxis{0.0f};
    float m_scale{1.0f};
    float m_rotation{0.0f};
    bool m_pinching{false};
    bool m_rotating{false};

    // For the double tap: the clock is seconds of updates, so it runs while nothing is down.
    double m_clock{0.0};
    double m_pressedAt{0.0};
    double m_lastTapAt{0.0};
    glm::vec2 m_lastTapStart{0.0f};
    bool m_hasLastTap{false};
};

// Feeds `gestures` from the engine's input and view: Input's contacts, refused where they land outside ViewportInfo's rect, or over the
// HUD or a panel (a lone contact when !pointerOverGame, which the UI lowers), or where `also` says no. Everything in progress is cancelled while the
// window has no focus, the pointer is locked or the host holds it. With no ViewportInfo in the context, every contact may start.
// FRAME level, once a rendered frame.
void UpdateFromInput(PointerGestures& gestures, const entt::registry& registry, float dt, std::vector<GestureEvent>& out,
                     const PointerGestures::MayStart& also = {});

} // namespace Supersonic
