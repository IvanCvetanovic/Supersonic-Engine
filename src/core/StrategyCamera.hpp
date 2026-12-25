#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>

#include <glm/glm.hpp>

#include "core/Components.hpp"

namespace Supersonic {

// A STRATEGY GAME'S CAMERA (HS19): it looks down at a FOCUS on the ground from `distance` away and pans, zooms, turns and tilts about it, held in a ground rectangle.
//
// It is PRESENTATION: a game keeps a state of its own, updates it once a frame from a layer (StrategyCameraSystem::Drive does it all) and writes it to its camera. It is no
// component: nothing saves it, hashes it or replays it, and no tick reads it. A command the game sends carries the picked POINT (TerrainPick), never the camera. A camera a
// rig or an interpolation drives (HU18, S16) is theirs; this one is for a camera nothing else writes. Turn the fly camera off (flyControlsEnabled) on it.
//
// This file is the arithmetic: no registry and no Input, so a test or a game can call any part of it.
struct StrategyCameraSettings {
    // ---- pan ----
    float panSpeed{12.0f};             // world units a second, at referenceDistance
    float referenceDistance{20.0f};    // the pan speed is panSpeed * distance / this; 0 or less: never scaled
    bool edgeScroll{true};             // the pointer at the edge of the game view pans
    float edgeMargin{8.0f};            // pixels

    // ---- turn ----
    float turnSpeed{120.0f};           // degrees a second for turn and tilt
    float dragTurn{0.2f};              // degrees a pixel while rotating with the mouse
    float minPitch{-80.0f};            // degrees; a negative pitch looks down
    float maxPitch{-25.0f};

    // ---- zoom ----
    float zoomStep{0.15f};             // one notch closer multiplies the distance by 1 - zoomStep (at most 0.9)
    float zoomKeySpeed{6.0f};          // notches a second for zoomRate
    float zoomHalfLife{0.08f};         // seconds: the distance covers half of what is left in this long (0: at once)
    float minDistance{4.0f};
    float maxDistance{60.0f};

    // ---- the focus ----
    float focusHalfLife{0.08f};        // the focus eases to its goal as the zoom does (0: at once)
    bool useBounds{false};             // hold the FOCUS (not the visible ground) in the rectangle below, on x and z
    glm::vec2 boundsMin{0.0f, 0.0f};
    glm::vec2 boundsMax{0.0f, 0.0f};

    // ---- the ground ----
    bool followGround{false};          // the focus height follows the terrain under it
    float groundHalfLife{0.15f};
    float groundPlaneHeight{0.0f};     // the ground where there is no terrain: for taking a camera over and dragging

    // ---- shake (S16's noise, core/CameraFollow.hpp) ----
    float shakeMaxOffset{0.3f};        // world units at full trauma
    float shakeFrequency{20.0f};
    float shakeDecay{1.5f};            // trauma a second
    uint32_t shakeSeed{1};

    // ---- the input names StrategyCameraSystem reads (an empty name is nothing) ----
    std::string panXAxis{"MoveX"};
    std::string panYAxis{"MoveY"};
    std::string turnAxis{"LookX"};
    std::string tiltAxis{};
    std::string zoomAxis{"LookY"};
    std::string rotateAction{"AltFire"};   // held: the mouse turns and tilts
    std::string dragAction{"CameraDrag"};  // held: the pointer grabs the ground (bind it, or use the middle button)
    bool dragWithMiddleButton{true};
};

struct StrategyCameraState {
    bool initialised{false};           // StrategyCameraSystem takes the camera over on its first call
    glm::vec3 focus{0.0f};             // what the camera looks at now
    glm::vec3 focusGoal{0.0f};         // and where it is easing to
    float yaw{-90.0f};                 // degrees, as CameraComponent keeps them
    float pitch{-55.0f};
    float distance{20.0f};
    float distanceGoal{20.0f};
    float trauma{0.0f};                // 0 to 1
    double time{0.0};                  // seconds updated, the shake's clock
    float orthoHeight{0.0f};           // an orthographic camera's height, taken over at orthoDistance: it zooms with the distance. 0: the lens's own
    float orthoDistance{0.0f};
    bool rotating{false};              // a turn or a drag that started over the view, held until the button is let go
    bool dragging{false};
    bool rotateHeld{false};            // the button was down last frame, so that only a press over the view starts one
    bool dragHeld{false};
};

// What one frame's controls ask.
struct StrategyCameraInput {
    glm::vec2 pan{0.0f};               // the view's ground axes: x right, y forward; with the edge scroll, no longer than 1
    float turn{0.0f};                  // -1 to 1: turning right at turnSpeed
    float tilt{0.0f};                  // -1 to 1: looking up at turnSpeed
    float notches{0.0f};               // wheel notches: positive is closer
    float zoomRate{0.0f};              // -1 to 1: closer at zoomKeySpeed
    bool rotating{false};
    glm::vec2 mouseDelta{0.0f};        // pixels, this frame
    glm::vec3 drag{0.0f};              // a world offset on the ground (DragOffset), taken at once
    glm::vec2 pointer{0.0f};           // pixels from the view's top left
    glm::vec2 viewSize{0.0f};
    bool pointerInView{false};         // the pointer is the game's, over its view
    bool pointerConfined{false};       // held in the window (S9): past the view's edge it counts as on it
};

namespace StrategyCamera {

// Put the camera somewhere at once: the focus held in the bounds, the angles and the distance in their limits, and the state initialised.
void Place(StrategyCameraState& state, const StrategyCameraSettings& settings, const glm::vec3& focus, float yaw, float pitch, float distance);

// One frame of `dt` seconds. A dt that is not above zero moves nothing by time; the wheel, the drag and the mouse still count.
void Update(StrategyCameraState& state, const StrategyCameraSettings& settings, const StrategyCameraInput& input, float dt);

// Ease the focus height toward the ground under it (settings.followGround; call it after Update with the height under focusGoal).
void FollowGround(StrategyCameraState& state, const StrategyCameraSettings& settings, float groundHeight, float dt);

// Look at a point: eased (snap false) or at once. The distance and the angles stay. False for a point that is not finite.
bool Focus(StrategyCameraState& state, const StrategyCameraSettings& settings, const glm::vec3& point, bool snap = false);

// Look at the middle of the bounds of a set of points (a selection). False, changing nothing, when none of them is finite.
bool Focus(StrategyCameraState& state, const StrategyCameraSettings& settings, std::span<const glm::vec3> points, bool snap = false);

// More shake, held to 1.
void AddTrauma(StrategyCameraState& state, float amount);

// `lens` (its projection, field of view, planes and aspect) posed where the state is: CameraRig3D's basis, an orthographic height scaled with the distance, and,
// when `shaken`, the shake. A pick goes through the camera that is not shaken.
CameraComponent Apply(const CameraComponent& lens, const StrategyCameraState& state, const StrategyCameraSettings& settings, bool shaken = true);

// The offset on the plane y = planeHeight that keeps the ground that was under the pointer at `before` under it at `now` (grab and drag), for a camera drawn in a view of
// `viewSize` pixels. Nothing when a pointer's ray runs level or upward.
std::optional<glm::vec3> DragOffset(const CameraComponent& camera, const glm::vec2& viewSize, const glm::vec2& before, const glm::vec2& now, float planeHeight);

} // namespace StrategyCamera

} // namespace Supersonic
