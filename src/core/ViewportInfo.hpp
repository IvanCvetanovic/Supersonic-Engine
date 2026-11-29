#pragma once

#include <glm/glm.hpp>

#include <entt/entt.hpp>

#include "core/Components.hpp"
#include "core/EcsUtils.hpp"
#include "core/UICanvas.hpp"
#include "core/Input.hpp"

namespace Supersonic {

// Where the game is being shown, in the same screen coordinates the pointer is
// reported in.
//
// A game layer could not find this out. It gets a registry and a delta, and
// the rectangle the frame was drawn into was known only to the editor, which
// passed it to UISystem and UIInput and to nothing else. So a layer holding a
// camera it created itself still had no way to turn a pointer position into a
// point in its own world - the one conversion every click in every game needs.
//
// Wolf Brigade is the caller that made it concrete. Its gesture machine was
// ported, tested against the original's own harness, and then called by
// nothing: the header says in as many words that the CALLER converts screen to
// world because it "is the thing that knows which camera drew the frame", and
// there was no way for the caller to know where that frame was.
//
// In the registry's context beside PhysicsSettings and RenderSettings, and
// for a different reason from either: those are scene state and are saved,
// while this is a fact about the window that is republished every frame. It
// lives there because the context is the one place a layer can reach without
// the engine handing it another argument - and adding an argument to
// OnUpdate would put the burden on every layer that does not care.
//
// NOT THE WINDOW. In the editor the game is a panel with a menu bar above it
// and an inspector beside it, so the origin is not zero and the size is not
// the window's; in a packaged game it is the whole window and they coincide.
// A layer that assumed the second is wrong exactly while somebody is editing.
struct ViewportInfo {
    // Top-left and bottom-right, in the coordinates Input reports the pointer
    // in - which is window space in both modes.
    UIRect rect;

    // True while the pointer is over the game rather than over a panel, a menu
    // or another window. A game must not act on a click that landed on the
    // inspector, and it cannot tell from the position alone: a point inside
    // the viewport rectangle can still be under a floating tool window.
    bool pointerOverGame{false};

    glm::vec2 Size() const { return rect.size(); }

    // The pointer in VIEWPORT coordinates, which is what unprojecting wants.
    // Screen coordinates would be out by the panel's origin, and in the editor
    // that is most of the way across the screen.
    glm::vec2 ToLocal(const glm::vec2& screenPosition) const {
        return screenPosition - rect.min;
    }

    bool Contains(const glm::vec2& screenPosition) const {
        return UICanvas::Contains(rect, screenPosition);
    }
};

// --- The recording's half ---------------------------------------------------
//
// Here rather than in Input, for the reason UIInput owns the clicks half of a
// recorded tick: a viewport is a UI fact, and Input does not know what a
// registry or a rectangle is. These are the two ends of the translation, and
// RecordingSession::Step calls one on the way out and the other on the way in (from SimulationDriver's tick).
//
// A POINTER POSITION IS MEANINGLESS WITHOUT THIS. A recorded tick holds where
// the pointer was in screen pixels, and every game turns that into a world
// position through the rectangle it was drawn into. Replay the same pixel
// into a window of another size and it aims somewhere else entirely.

// Copies whatever the frame published into the tick about to be recorded.
inline void CaptureViewportInto(const entt::registry& registry, Input::TickInput& tick) {
    const auto* viewport = registry.ctx().find<ViewportInfo>();
    if (viewport == nullptr) {
        tick.hasViewport = false;
        return;
    }
    tick.hasViewport = true;
    tick.viewportMin = viewport->rect.min;
    tick.viewportSize = viewport->rect.size();
    tick.pointerOverGame = viewport->pointerOverGame;
}

// Installs a recorded tick's viewport, or ERASES the one standing.
//
// The erase is the half that is easy to leave out and hard to see afterwards.
// A tick that had no viewport live must replay as a tick with no viewport, and
// simply skipping the insert leaves the PREVIOUS tick's rectangle in place -
// so a game that correctly did nothing during the recording starts acting
// during the replay, on a rectangle from a tick that has passed.
inline void BeginReplayedTickViewport(entt::registry& registry, const Input::TickInput& tick) {
    if (!tick.hasViewport) {
        registry.ctx().erase<ViewportInfo>();
        return;
    }
    ViewportInfo info;
    info.rect = UIRect{ tick.viewportMin, tick.viewportMin + tick.viewportSize };
    info.pointerOverGame = tick.pointerOverGame;
    registry.ctx().insert_or_assign<ViewportInfo>(std::move(info));
}

// Publishes a VIRTUAL view of the game, for a run with no window (HU17, C4: SimulationDriver::RunFrame): the two writes the editor makes each
// frame when the game fills a window (EditorLayer::DrawGameView), the primary camera's aspect and the ViewportInfo, with the rectangle from the
// origin to (width, height) and the pointer over the game. Placed, in RunFrame, where BuildUI publishes the real one: after the first transform
// pass and before the scene load.
inline void PublishVirtualViewport(entt::registry& registry, float width, float height) {
    if (const auto camera = FindPrimaryCamera(registry); camera != entt::null) {
        registry.get<CameraComponent>(camera).aspect = width / height;
    }
    registry.ctx().insert_or_assign<ViewportInfo>(ViewportInfo{UIRect{glm::vec2(0.0f), glm::vec2(width, height)}, true});
}

} // namespace Supersonic
