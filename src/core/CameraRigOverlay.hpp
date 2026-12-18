#pragma once

#include <glm/glm.hpp>

namespace Supersonic {

// The rectangles the editor draws over the viewport for a camera that has a rig (S16): where the dead zone is, where the bounds
// are, what the view covers now. Pure arithmetic over the component's numbers, so that what the overlay shows can be held by
// hand numbers without a window (editor/CameraRigGizmo.cpp only projects them and draws).
namespace CameraRigOverlay {

struct Rect {
    glm::vec2 min{0.0f};
    glm::vec2 max{0.0f};
};

// The dead zone about the camera's own position: it is a box of half extents `halfExtent` (a negative or non-finite one is zero)
// whose centre is `camera`, never the look-ahead's goal.
Rect DeadZoneRect(const glm::vec2& camera, const glm::vec2& halfExtent);

// The bounds as the system reads them: `a` and `b` in either order, normalised so that min is below max. False (and `out`
// untouched) when any of the four numbers is not finite.
bool BoundsRect(const glm::vec2& a, const glm::vec2& b, Rect& out);

// What an orthographic view of `orthoHeight` at `aspect` covers about `camera`: the extent CameraFollow::ViewHalfExtent gives the
// bounds clamp, so what is drawn is what the system keeps inside the bounds. A height that is not finite and positive is a point
// at `camera`; an aspect that is not is a view with no width (a vertical line of the view's height).
Rect ViewRect(const glm::vec2& camera, float orthoHeight, float aspect);

// Whether the whole of `inner` is inside `outer` (the edges count).
bool Contains(const Rect& outer, const Rect& inner);

} // namespace CameraRigOverlay

} // namespace Supersonic
