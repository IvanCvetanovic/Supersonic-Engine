#pragma once

#include <cstdint>

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include "core/ComponentFields.hpp"
#include "core/Components.hpp"
#include "core/EntityIds.hpp"

namespace Supersonic {

// THE 3D CAMERA RIG (HU18): a virtual camera that follows, orbits, pans like a strategy game's, sits at a head or rides a spline, and takes over from the one before it
// with a blend counted in ticks. It is the 3D half of what S16's CameraFollowComponent is for a 2D camera (core/CameraFollow.hpp), and it moves a camera on the TICK,
// so a layer that aims through it reads the same numbers in a replay. A scene with no CameraRig3DComponent draws, saves, hashes and replays exactly as it did before.
//
// A rig may sit on any entity. For each camera the highest `priority` ACTIVE rig wins, and a tie goes to the lower stable id; only the winner is stepped, reads input and
// writes the camera (core/CameraRig3DSystem.hpp). The camera components it writes are `position`, `yaw`, `pitch`, `front`, `right`, `up` and, when it asks, the lens.
//
// TWO HALVES, as S16's: the authored half is what a scene says (core/CameraRig3DCodec.cpp), the runtime half `state` is what a tick leaves behind, in the state hash and a
// Runtime checkpoint and never in a scene. The shake offset is not state: it is presentation (core/CameraPresentation.cpp).

enum class CameraRigMode : uint8_t { Follow = 0, Orbit = 1, Rts = 2, FirstPerson = 3, Rail = 4 };

constexpr uint8_t kCameraRigModes = 5;

// A camera's pose as a rig writes it, and what a blend is between.
struct CameraRigPose {
    glm::vec3 position{0.0f};
    float yaw{-90.0f};   // degrees, as CameraComponent keeps them
    float pitch{0.0f};
    float fov{45.0f};
    float orthoHeight{10.0f};
};

struct CameraRigState {
    bool live{false};          // this rig is the one driving its camera
    bool initialised{false};   // the pivot (follow, orbit) or the focus (RTS) has been set
    bool anglesSet{false};     // yaw, pitch and distance below were taken from the authored ones
    uint32_t blendTick{0};     // ticks of the blend done, out of blendTicks
    uint32_t blendTicks{0};    // taken at the takeover, so that an edit of the authored one mid-blend changes nothing
    CameraRigPose blendFrom;
    float blendTurn{0.0f};     // the yaw the blend turns through, unwrapped: a goal that goes on past half a turn is followed round and not flipped to the short way
    CameraRigPose pose;        // the last pose written
    glm::vec3 pivot{0.0f};     // the damped pivot, or the RTS focus
    glm::vec3 pivotVelocity{0.0f};
    float yaw{0.0f};           // orbit and RTS, degrees
    float pitch{0.0f};
    float distance{0.0f};
    float boom{1.0f};          // the share of the way out the push-in allows the camera
    float railDistance{0.0f};
    float trauma{0.0f};
};

struct CameraRig3DComponent {
    // ---- Authored ----------------------------------------------------------------------------------------------------
    CameraRigMode mode{CameraRigMode::Follow};
    int32_t priority{0};
    // The camera to drive. Empty: the CameraComponent on this entity, else the primary camera. A reference that finds no camera: the rig drives nothing.
    EntityRef camera;
    // What it looks at. Empty: this entity, unless this entity is the camera (then nothing).
    EntityRef target;

    // The blend INTO this rig: its length in ticks (0 is a cut) and its easing curve (core/Easing.hpp kinds; 15 is InOutSine).
    uint32_t blendTicks{30};
    uint32_t blendEase{15};

    // Follow: the camera from the pivot; first person: the eye from the target. x right, y up, z back (of the target's own yaw, for first person and `followYaw`; a target faces
    // its local +Z, as a path follower turns it).
    glm::vec3 offset{0.0f, 2.0f, 6.0f};
    glm::vec3 lookOffset{0.0f, 1.0f, 0.0f};   // the pivot from the target
    bool followYaw{false};
    float damping{0.15f};                     // seconds for the pivot to all but catch up; 0 puts it there
    float fov{0.0f};                          // degrees; 0 leaves the camera's authored fov

    // Orbit, RTS and (pitch) first person: degrees, and world units.
    float yaw{-90.0f};
    float pitch{-25.0f};
    float distance{8.0f};
    float minDistance{2.0f};
    float maxDistance{40.0f};
    float minPitch{-80.0f};
    float maxPitch{60.0f};

    // Input (orbit and RTS), from the tick's recorded input.
    bool readsInput{true};
    float turnSpeed{120.0f};           // degrees a second on LookX and LookY
    float mouseSensitivity{0.2f};      // degrees a pixel while AltFire is held
    float zoomStep{1.0f};              // units of distance a scroll notch

    // RTS.
    float panSpeed{12.0f};             // world units a second
    bool edgePan{true};
    float edgeMargin{8.0f};            // pixels of the game view
    bool useBounds{false};
    glm::vec2 boundsMin{-50.0f, -50.0f};   // world x and z
    glm::vec2 boundsMax{50.0f, 50.0f};
    bool confinePointer{false};        // ask for CursorMode::Confined on takeover

    // Rail.
    EntityRef rail;                    // an entity with a SplineComponent
    float railSpeed{0.0f};             // units a second when not tracking the target
    bool railTracksTarget{true};

    // Push-in (follow, orbit, RTS).
    bool collision{false};
    float collisionRadius{0.25f};
    float recoverTime{0.25f};          // the half-life of easing back out, seconds
    uint32_t collisionMask{0xFFFFFFFFu};

    // Shake, as S16's: the offset is shakeMaxOffset * trauma^2 times a smooth noise (CameraFollow::ShakeOffset).
    float shakeMaxOffset{0.2f};
    float traumaDecay{1.5f};
    float shakeFrequency{18.0f};
    uint32_t shakeSeed{1};
    bool shakeAffectsPicking{false};

    // ---- Runtime -----------------------------------------------------------------------------------------------------
    CameraRigState state;
};

// A camera a rig has driven. From then on its basis is built with DetMath and not libm (core/InterpolationSystem.cpp), so that what a layer reads at the start of a tick is
// what the rig wrote; a camera without it is untouched, bit for bit. It keeps the lens the camera had before the first rig took it, which a rig with `fov` 0 and an
// orthographic zoom work from. Runtime state: hashed and in a Runtime checkpoint, never in a scene.
struct RiggedCameraComponent {
    float fov{45.0f};
    float orthoHeight{10.0f};
    // The angles are HP10's (a first-person rig writes only where the eye is): the drawn picture takes the newest angles and not a blend of two ticks, so that looking
    // is as immediate as without smoothing.
    bool aimAngles{false};
    // What the rig last wrote to the camera. While the camera still has it, a scene written from the registry keeps the authored lens above and not the driven one, so that a
    // saved and loaded camera is not zoomed again by the rig that takes it over.
    float drivenFov{45.0f};
    float drivenOrthoHeight{10.0f};
    // A cut asked for (CameraRig3DSystem::Cut) and not made yet: it goes with the camera, to whatever rig next poses it.
    bool cutNext{false};
};

// ---- Pure functions, the same bits on every platform (no libm trigonometry) --------------------------------------------
namespace CameraRig3D {

// The view direction of a yaw and pitch in degrees, a unit vector: the formula of CameraComponent::updateCameraVectors, with DetMath.
glm::vec3 Forward(float yawDegrees, float pitchDegrees);

// Writes front, right and up from the camera's yaw and pitch (and worldUp), with DetMath.
void SetBasis(CameraComponent& camera);

// The yaw and pitch (degrees) that look from `from` to `to`. False, and the angles untouched, when the two are (nearly) the same point or not numbers.
bool LookAngles(const glm::vec3& from, const glm::vec3& to, float& yawDegrees, float& pitchDegrees);

// The turn from one yaw to another in degrees, the short way round: (-180, 180].
float ShortestDegrees(float from, float to);

// The turn from `from` to `to` that goes on from `previousTurn`: the whole circles nearest to it, so that a goal turning past half a turn is followed the same way round.
float ContinueTurn(float from, float to, float previousTurn);

// How far a blend of `ticks` has got after `done` of them: 0 at 0, 1 at the end and ever after (and with no ticks).
float BlendWeight(uint32_t done, uint32_t ticks, uint32_t ease);

// Between two poses at `weight`: yaw the short way, everything else straight. Weight 0 is `from` to the bit and 1 is `to`.
CameraRigPose Blend(const CameraRigPose& from, const CameraRigPose& to, float weight);

// The same, turning the yaw through `yawTurn` degrees (ContinueTurn) and not the short way.
CameraRigPose Blend(const CameraRigPose& from, const CameraRigPose& to, float weight, float yawTurn);

// The way the pointer at the edge of a view of `size` pixels pans: x to the right, y forward (up the screen), each -1, 0 or 1. Outside the view, nothing.
glm::vec2 EdgePan(const glm::vec2& pointer, const glm::vec2& size, float margin);

// A pan given in the view's ground axes (x right, y forward) at a yaw in degrees, as a world offset on the ground (HS19 shares it with the RTS rig).
glm::vec3 GroundPan(float yawDegrees, const glm::vec2& pan);

// The focus held inside the bounds on x and z (a pair that is the wrong way round, or not numbers, holds nothing).
glm::vec3 ClampFocus(const glm::vec3& focus, const glm::vec2& boundsMin, const glm::vec2& boundsMax);

} // namespace CameraRig3D

} // namespace Supersonic
