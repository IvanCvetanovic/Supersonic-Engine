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

// The centre of the box the system keeps the target inside: the camera's position LESS its look-ahead (a look-ahead that is not
// finite is none on that axis). The system takes the dead zone about the camera without the look-ahead (CameraFollow.cpp), so that
// the look-ahead shifts the picture and never pushes the target out of the box; an overlay drawn about the position itself sits
// that far off the box the system uses (the review of S16).
glm::vec2 DeadZoneCentre(const glm::vec2& cameraPosition, const glm::vec2& lookAhead);

// The dead zone: a box of half extents `halfExtent` (a negative or non-finite one is zero) about `centre`, which is
// DeadZoneCentre of the camera and never the look-ahead's goal.
Rect DeadZoneRect(const glm::vec2& centre, const glm::vec2& halfExtent);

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
