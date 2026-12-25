#pragma once

#include <cstdint>
#include <vector>

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include "core/CameraFollow.hpp"
#include "core/Components.hpp"

namespace Supersonic {

// What the screen is shown of a 2D camera rig (S16), of the shake of the 3D rig driving a camera (HU18) and of a first-person camera's feel (HP10, core/CameraFeel.hpp): the
// camera copy the renderer draws and the parallax shift it draws the layers under. PRESENTATION ONLY. Nothing here writes
// CameraComponent or anything a tick reads, nothing is in the state hash or a recording, and a camera with neither a
// CameraFollowComponent nor a CameraFeelComponent is drawn as it is.
//
// The copy is made once per frame where SupersonicApp picks the render camera, from the interpolated pose the frame
// computed (a camera a 3D rig drives takes its shake at the SHAKE step), in this order: FIT (an orthographic height that makes the picture whole pixels, or shows the whole design area),
// SHAKE (the tick's trauma, along the camera's own right and up), the first-person FEEL (bob, field of view kick, a turning
// shake) and SNAP (the position rounded to a whole target pixel).
namespace CameraPresentation {

// The camera to draw `source` as. `cameraEntity` is the entity `source` belongs to (null or without a rig: `source` as it is).
// `targetWidth` and `targetHeight` are the pixels the picture is rasterised at - the SCALED render target, what the GPU
// fills, so that a dynamic resolution moves the grid with it - and 0 for "not known", which skips the fit and the snap. The
// shake's time is read from the registry's SimulationClock: the tick and the frame's alpha, so it is smooth between ticks and
// the same bits for the same tick and alpha.
CameraComponent Make(const entt::registry& registry, entt::entity cameraEntity, const CameraComponent& source,
                     uint32_t targetWidth, uint32_t targetHeight);

// The camera a pointer ray goes through (Raycast::ScreenPointToRay): what Make draws, without a rig's shake unless that rig's
// `shakeAffectsPicking` is set, and never with the first-person feel's shake (its bob and kick are in it). The fit and the snap are in it, because they are what the picture is: a ray through a camera
// the picture was not drawn with lands somewhere else.
CameraComponent PickingCamera(const entt::registry& registry, entt::entity cameraEntity, const CameraComponent& source,
                              uint32_t targetWidth, uint32_t targetHeight);

// The size of one target pixel in world units for a camera that snaps (`drawn.orthoHeight / targetHeight`), or 0 when it does
// not: no rig, the rig's `pixelSnap` off, a perspective camera, or no target height. What the parallax shifts are rounded to.
float PixelStep(const entt::registry& registry, entt::entity cameraEntity, const CameraComponent& drawn, uint32_t targetHeight);

// One world matrix's translation column as it was before a parallax shift, to put back bit for bit.
struct SavedTranslation {
    entt::entity entity{entt::null};
    glm::vec4 translation{0.0f};
};

// Shifts the world matrices of every entity with a ParallaxComponent and of everything under it by
// ParallaxShift(cameraXY, anchor, factor), after the frame's second transform pass and before DrawFrame, and appends what it
// changed to `saved`. A `snapStep` above 0 rounds each shift to a multiple of it (a pixel-snapped picture keeps its layers on
// the grid). The shifts of nested layers add. A shift of zero on both axes saves and changes nothing.
void ApplyParallax(entt::registry& registry, const glm::vec2& cameraXY, float snapStep, std::vector<SavedTranslation>& saved);

// Puts every saved translation back, last applied first, and empties `saved`. After DrawFrame returns, so that nothing a tick
// or the editor reads is ever shifted, and so that it holds whether a later change makes the transform pass incremental or
// not. (The physics debug view is emitted between the two calls and so draws a parallax layer's colliders where the frame
// shows them.)
void RestoreParallax(entt::registry& registry, std::vector<SavedTranslation>& saved);

} // namespace CameraPresentation

} // namespace Supersonic
