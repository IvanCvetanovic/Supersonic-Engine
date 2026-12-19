#pragma once

#include <cstdint>

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include "core/ComponentFields.hpp"
#include "core/Components.hpp"

namespace Supersonic {

// A 2D camera rig (S16): follow a target on the tick, with a dead zone, a look-ahead, bounds, a zoom, shake trauma and the
// settings of a pixel-exact picture. It sits on the camera's own entity beside a CameraComponent and is the only thing in the
// engine that moves that camera on a tick; a scene with no CameraFollowComponent draws, saves, hashes and replays exactly as
// it did before this existed.
//
// TWO HALVES. The authored half is what a scene says and the codec writes. The runtime half is what a tick leaves behind and
// the next tick reads, so it is in the state hash (core/StateHash.cpp, only for an entity that has this component) and is
// never written to a scene: Stop and a load start it from nothing. It lives HERE and not in CameraComponent because between
// two ticks CameraComponent holds the interpolated pose the frame draws (InterpolationSystem::Apply), not the simulation's.
//
// WHAT IS NOT STATE. The shake offset, the pixel snap, the integer fit and parallax are made from this component and the
// frame's own numbers where the renderer's camera is picked (core/CameraPresentation.hpp): nothing there is read by a tick,
// hashed or recorded.
struct CameraFollowComponent {
    // How the camera closes on its goal. Instant puts it there; Lag covers half of what is left every `smoothTime` seconds
    // (an exponential, time-independent of the tick length); Damped is the critically damped spring, which never overshoots
    // from rest and whose `smoothTime` is the time constant (about the time to cover most of the gap), not a time to arrive.
    enum class Model : uint8_t { Instant = 0, Lag = 1, Damped = 2 };

    // Where the look-ahead comes from: the target's measured velocity, or the way it faces (the sign of its scale.x).
    enum class LookAhead : uint8_t { None = 0, Velocity = 1, Facing = 2 };

    // How the picture is fitted to the render target. Integer: the largest whole number of target pixels per design pixel that
    // fits, so that a pixel-art game is never resampled unevenly. Contain: the smallest view that shows the whole design area.
    enum class Fit : uint8_t { None = 0, Integer = 1, Contain = 2 };

    // ---- Authored ------------------------------------------------------------------------------------------------
    // The entity to follow, by the stable id a scene can carry. Empty: the rig does not move the camera. A target that is
    // gone, not found or at a position that is not finite HOLDS the camera where it was.
    EntityRef target;
    glm::vec2 offset{0.0f, 0.0f};         // added to the target's world position

    Model model{Model::Damped};
    float smoothTime{0.25f};               // seconds; Lag's half-life, Damped's time constant

    // Half extents of the box about the camera inside which the target can move without the camera following (world units).
    glm::vec2 deadZone{0.0f, 0.0f};

    LookAhead lookAheadSource{LookAhead::None};
    float lookAheadDistance{2.0f};         // the longest the look-ahead gets, world units; 0 turns it off
    float lookAheadTime{0.5f};             // Velocity: how many seconds of the target's velocity it looks ahead
    float lookAheadHalfLife{0.25f};        // seconds; the look-ahead's own smoothing

    // The orthographic view's height the zoom is heading for; 0 leaves the zoom where the camera's own orthoHeight put it. The
    // two limits (0: none) bound both the target and the value.
    float zoomTarget{0.0f};
    float zoomSmoothTime{0.3f};
    float minOrthoHeight{0.0f};
    float maxOrthoHeight{0.0f};

    // The rectangle the VIEW stays inside (world units), when `useBounds`. A rectangle smaller than the view on an axis
    // centres the view on its middle there.
    bool useBounds{false};
    glm::vec2 boundsMin{-100.0f, -100.0f};
    glm::vec2 boundsMax{100.0f, 100.0f};

    // Shake. `traumaDecay` is lost per second of tick time; the offset is shakeMaxOffset * trauma^2 times a smooth noise of
    // `shakeFrequency` Hz seeded by `shakeSeed`. `shakeAffectsPicking`: a pointer ray (CameraPresentation::PickingCamera)
    // goes through the shaken view and not the steady one.
    float shakeMaxOffset{0.5f};
    float traumaDecay{1.5f};
    float shakeFrequency{12.0f};
    uint32_t shakeSeed{1};
    bool shakeAffectsPicking{false};

    // Pixel presentation. `designSize` is the picture the game is made at (pixels), `pixelsPerUnit` how many of its pixels
    // are a world unit. `pixelSnap` rounds the drawn camera to a whole target pixel (orthographic only).
    Fit fit{Fit::None};
    glm::vec2 designSize{320.0f, 180.0f};
    float pixelsPerUnit{16.0f};
    bool pixelSnap{false};

    // ---- Runtime (hashed, never written to a scene) -----------------------------------------------------------------
    bool initialised{false};               // the position has been put on its first goal
    bool zoomInitialised{false};
    bool hasLastTarget{false};
    glm::vec2 position{0.0f, 0.0f};        // the simulation's camera position, world xy
    glm::vec2 velocity{0.0f, 0.0f};
    glm::vec2 lookAheadValue{0.0f, 0.0f};
    glm::vec2 lastTarget{0.0f, 0.0f};      // the target's world position on the last tick, for its velocity
    float zoom{0.0f};                      // the orthoHeight the rig has settled on this tick
    float zoomVelocity{0.0f};
    float trauma{0.0f};                    // 0 to 1
};

// A layer of the world that moves less than the camera does (S16): the entity and everything under it are drawn shifted by
// (camera - anchor) * (1 - factor), per axis, so a factor of 1 is the world, 0 is glued to the screen and 0.5 is half the
// camera's speed. The shift is made on the world matrices for one DrawFrame and undone after it (CameraPresentation), so it is
// presentation only: nothing a tick, the debug view or the editor reads is ever moved, and none of it is in a hash. Only the world MATRICES are
// shifted: the live particles of an emitter under the layer are drawn from their own world-space positions and are not (the emitter's origin is).
struct ParallaxComponent {
    glm::vec2 factor{0.5f, 0.5f};
    glm::vec2 anchor{0.0f, 0.0f};          // the camera position at which the layer appears where it was placed
};

// ---- Pure functions -----------------------------------------------------------------------------------------------
//
// Each is total over any float (a NaN or an infinity in is never a crash and a finite answer where there is one) and uses
// only + - * /, comparisons and DetMath, so that a tick that calls them is the same bits on every compiler the engine builds
// with. They are public so that each can be held on its own by hand numbers.
namespace CameraFollow {

constexpr float kMaxTrauma = 1.0f;

// One step of `value` toward `goal` over `dt` seconds. `velocity` is read and written by Damped only (Instant and Lag leave
// it at zero). A goal that is not finite holds the value, a value that is not finite is replaced by the goal, a `dt` that is
// not positive changes nothing, and a `time` that is not positive is Instant.
float SmoothStep(CameraFollowComponent::Model model, float value, float goal, float& velocity, float time, float dt);

// The camera coordinate that puts `target` on the edge of the dead zone when it is outside it, and `camera` itself when it is
// inside. `halfExtent` below zero or not finite is zero.
float DeadZoneGoal(float camera, float target, float halfExtent);

// The look-ahead the camera is heading for, before its own smoothing. Velocity: `velocity` times `time`, its length capped to
// `distance`. Facing: `facing` taken as a sign (zero: none) times `distance` along x. None, or a `distance` not above zero or
// not finite, is (0, 0).
glm::vec2 LookAheadGoal(CameraFollowComponent::LookAhead source, const glm::vec2& velocity, float facing, float distance,
                        float time);

// The half width and half height of an orthographic view of `orthoHeight` at `aspect` (width over height). Zero on an axis
// where either number is not finite and positive.
glm::vec2 ViewHalfExtent(float orthoHeight, float aspect);

// One axis of the view's centre kept inside [lo, hi] (lo and hi in either order) with `halfView` of the view on each side of
// it. A view wider than the interval is centred on it. Bounds that are not finite, or a value that is not, change nothing.
float ClampAxis(float value, float lo, float hi, float halfView);

// Both axes. `clamped`, when given, says which axis moved.
glm::vec2 ClampToBounds(const glm::vec2& position, const glm::vec2& boundsMin, const glm::vec2& boundsMax,
                        const glm::vec2& halfView, glm::bvec2* clamped = nullptr);

// An orthographic height held to the limits (a limit of 0 or below is no limit; limits given the wrong way round are
// swapped). A height that is not finite is returned as it is.
float ClampZoom(float orthoHeight, float minHeight, float maxHeight);

// Trauma after `amount` more, held to [0, 1]. An amount that is negative or not finite adds nothing.
float AddTrauma(float trauma, float amount);

// Trauma after `dt` seconds of losing `decayPerSecond`, never below 0. A decay or a dt that is negative or not finite is
// no decay; a trauma that is not finite is 0.
float DecayTrauma(float trauma, float decayPerSecond, float dt);

// The shake's displacement along the camera's right and up: shakeMaxOffset * trauma^2 times a smooth noise in [-1, 1] on each
// axis (three DetMath::sin terms whose phases are an integer hash of `seed`, the axis and the term), at time `t` seconds. A
// function of its arguments alone: the same bits for the same numbers. Zero for zero trauma or a zero amplitude.
glm::vec2 ShakeOffset(uint32_t seed, float trauma, float maxOffset, float frequency, double t);

// `value` rounded to the nearest multiple of `step` (a step that is not finite and positive changes nothing). Idempotent.
float SnapToGrid(float value, float step);

// A camera position moved along its own right and up to the nearest multiple of `step` in each (the view plane's grid).
glm::vec3 SnapCameraPosition(const glm::vec3& position, const glm::vec3& right, const glm::vec3& up, float step);

// The orthographic height the fit asks for, or 0 for "leave the camera's own". Integer: targetH / (scale * pixelsPerUnit)
// where scale = max(1, floor(min(targetW / designW, targetH / designH))) (also written to `scaleOut`). Contain: the larger
// of designH / pixelsPerUnit and designW / pixelsPerUnit / (targetW / targetH). 0 for Fit::None and for any size or ratio
// that is not finite and positive.
float FitOrthoHeight(CameraFollowComponent::Fit fit, const glm::vec2& designSize, float pixelsPerUnit, uint32_t targetWidth,
                     uint32_t targetHeight, float* scaleOut = nullptr);

// (camera - anchor) * (1 - factor), per axis; a factor that is not finite, or a product that overflows a float, shifts nothing on its axis.
glm::vec2 ParallaxShift(const glm::vec2& cameraXY, const glm::vec2& anchor, const glm::vec2& factor);

} // namespace CameraFollow

// ---- The system ---------------------------------------------------------------------------------------------------
//
// Runs once per tick inside the `commands` step's block, after the scripts and the queued spawns and destroys they asked for
// and before the tick's events end and the interpolation captures, under the same gate as the audio ledger
// (`tickPlan.runScripts`: a held tick passes no world time and so moves no camera).
class CameraFollowSystem {
public:
    // One tick of every camera that has a CameraFollowComponent, `dt` seconds long. Reads ViewportInfo from the registry's
    // context for the aspect (the recording's, so a replay sees the shape the recorded run did) and never
    // CameraComponent::aspect, which the UI rewrites after the ticks.
    //
    // THE TICKS BEFORE THE FIRST VIEWPORT. A frame publishes its ViewportInfo after its ticks, so the ticks of the first frame
    // run with none and read the view as having no width (the weakest clamp). How many that is depends on the frame rate of a
    // live run: two ticks at frames of 1/30 s, one at 1/60 s, none at 1/120 s or shorter. A recording keeps the viewport per
    // tick, so a replay is the recorded run's. Where a wall presses on the camera the difference is gone at the first tick that
    // has a viewport (the position is clamped and its velocity zeroed); where it does not, it is the spring's own and dies away
    // with it (about a second at a smooth time of a quarter of one). Held by test_camera2d.
    static void Update(entt::registry& registry, float dt);

    // The camera's next tick puts it on its goal exactly (position, velocity and look-ahead cleared, the zoom on its target), and
    // the picture with it: that tick drops the interpolated camera's older pose, so the frames after the jump are drawn on the new
    // spot and not as a slide across it. False for an entity that is not a rig camera.
    static bool Cut(entt::registry& registry, entt::entity camera);

    // More trauma, held to 1. False for an entity that is not a rig camera.
    static bool AddTrauma(entt::registry& registry, entt::entity camera, float amount);

    // The rig's target, by the entity's stable id (an entity with none is given one when the registry is in use). A null or
    // invalid `target` clears it. False for an entity that is not a rig camera.
    static bool SetTarget(entt::registry& registry, entt::entity camera, entt::entity target);

    // The zoom the rig heads for (0: let go of it). False for an entity that is not a rig camera.
    static bool SetZoom(entt::registry& registry, entt::entity camera, float orthoHeight);

    // The world position of an entity at this moment of a tick, composed from the transforms (the cached world matrices are
    // not current inside a tick). False for an entity that does not exist, has no transform, or whose chain of parents is
    // longer than 64 or does not end.
    static bool WorldPosition(const entt::registry& registry, entt::entity entity, glm::vec3& out);
};

} // namespace Supersonic
