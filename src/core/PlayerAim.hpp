#pragma once

#include <cstdint>
#include <vector>

#include <entt/entt.hpp>
#include <glm/glm.hpp>

namespace Supersonic {

// First-person aim and recoil (HP10): where the player is looking, kept as SIMULATION state, stepped on the tick from the
// movement that tick was handed, hashed, checkpointed and replayed. What the screen shows on top of it (shake, a field of view
// kick, view bob) is core/CameraFeel.hpp, which nothing here reads.
//
// Both components sit on the camera's own entity, beside its CameraComponent. A scene without them draws, saves, hashes and
// replays exactly as it did before they existed.
//
// ANGLES are in radians and in the camera's own convention: yaw 0 looks along +X, -pi/2 along -Z, growing turns to the right;
// pitch up is positive. A body that faces where the aim does is turned by -yaw - pi/2 about +Y.

// Authored and running at once: the tick writes `yaw` and `pitch`, and a scene save writes what they are.
struct PlayerAimComponent {
    float yaw{-1.5707964f};                 // the default camera's direction (-Z)
    float pitch{0.0f};
    float mouseSensitivity{0.0020943952f};  // radians per pixel of movement: 0.12 degrees
    float stickRate{3.1415927f};            // radians per second at full deflection of LookX / LookY
    float pitchLimit{1.5533431f};           // how far up and down, at most 89.9 degrees (PlayerAim::PitchLimit)
    bool invertPitch{false};
    bool readsInput{true};                  // false: only Look() turns it (a split screen, an AI, a cutscene)
    bool driveCamera{true};                 // mirror the aim into this entity's CameraComponent
};

// Recoil: an offset that springs back to zero, critically damped, stepped exactly on the tick. It is added to the aim a shot
// goes along and never written into it, so what the player pulls against it stays.
struct RecoilComponent {
    float recovery{12.0f};         // the spring's omega, 1/s; 0 keeps the offset where the kicks left it
    uint32_t resetTicks{15};       // ticks without a kick after which the shot count starts again
    // The authored pattern PlayerAimSystem::Fire walks: the kick of the first shot, of the second, ... each radians (right, up). Past its end the last one again; `shots`
    // starts it over after `resetTicks` quiet ticks. Empty: the game kicks by its own rule (Kick).
    std::vector<glm::vec2> pattern;
    // ---- Running (hashed and checkpointed, not written by a scene) ---------------------------------------------------
    float pitch{0.0f};             // radians, up positive
    float yaw{0.0f};               // radians, right positive
    float pitchVelocity{0.0f};
    float yawVelocity{0.0f};
    uint32_t shots{0};             // kicks since the last quiet spell: a game indexes its own pattern table with it
    uint32_t quietTicks{0};
};

// The pure functions. Total over any float (a NaN or an infinity in is never a crash) and made of + - * /, sqrt, fmod (which is
// exact), comparisons and DetMath only, so that a tick that calls them gives the same bits on every compiler the engine builds
// with.
namespace PlayerAim {

constexpr float kMaxPitch = 1.5690509f;   // 89.9 degrees: past it `right` is no longer defined

// `radians` brought into [-pi, pi). A value already there is returned as it is, bit for bit; one that is not finite is 0.
float WrapAngle(float radians);

// The pitch limit in force for a component that asks for `requested`: inside [0, kMaxPitch], the default 89 degrees for a
// number that is not finite.
float PitchLimit(float requested);

// One exact step of a critically damped spring at rest at 0: the value and its velocity after `dt` seconds with angular
// frequency `omega`. A `dt` that is not positive changes nothing, an `omega` that is not positive is no spring (the value
// drifts at its velocity), and a value and velocity below 1e-6 and 1e-5 become exactly 0.
void SpringStep(float& value, float& velocity, float omega, float dt);

// The unit vector of an aim.
glm::vec3 Forward(float yaw, float pitch);

// A direction inside the cone of `halfAngle` radians about `forward` (a unit vector), uniform over the cap, from two numbers
// in [0, 1). A half angle of 0 or less returns `forward`; one past pi is pi.
glm::vec3 SpreadCone(const glm::vec3& forward, float halfAngle, float u1, float u2);

} // namespace PlayerAim

// What a game's layer calls in OnFixedUpdate. Every function is a no-op, false or untouched for an entity without the
// components it needs. Activation is honoured: a switched-off entity is not stepped.
class PlayerAimSystem {
public:
    // The entity's PlayerAimComponent, added when it has none, looking where its camera looks now (so that adding one does
    // not turn the view).
    static PlayerAimComponent& Attach(entt::registry& registry, entt::entity entity);

    // One tick for every active entity with a PlayerAimComponent. It reads this tick's mouse movement
    // (Input::TickMouseDelta) and the axes LookX and LookY (LookY +1 is up), turns the aim, keeps the pitch inside the
    // limit, springs the recoil offset back over `dt` seconds (0 or less leaves it), and mirrors the result into the
    // camera. It gates on nothing else: not on the cursor mode, which a recording does not hold, and not on time control,
    // which the layer that calls it decides.
    static void Update(entt::registry& registry, float dt);

    // Turns an aim by angles in radians, right and up positive; the pitch is clamped and the yaw wrapped. A part that is
    // not finite is ignored. For an aim that does not read input: an AI, a cutscene, a test.
    static void Look(PlayerAimComponent& aim, float yawRight, float pitchUp);

    // A shot's kick: adds to the recoil offset (up and right positive), counts a shot and restarts the quiet count. False
    // for an entity without both a PlayerAimComponent and a RecoilComponent.
    static bool Kick(entt::registry& registry, entt::entity entity, float pitchUp, float yawRight);

    // The next shot's kick from the recoil's pattern, times `scale` (aiming down sights, say): its entry `shots`, the last one past the end, then as Kick. False, and no shot counted,
    // for an entity without both components, with an empty pattern, or a scale that is not finite.
    static bool Fire(entt::registry& registry, entt::entity entity, float scale = 1.0f);

    // Where a shot goes now: the aim plus the recoil offset, its pitch clamped to the limit. False without an aim.
    static bool Direction(const entt::registry& registry, entt::entity entity, glm::vec3& out);

    // A direction uniformly inside the cone of `halfAngle` radians about Direction, from the simulation stream "aim.spread"
    // salted by the entity (core/RandomService.hpp). ALWAYS two draws, whatever the angle. False without an aim, and then
    // nothing is drawn.
    static bool Spread(entt::registry& registry, entt::entity entity, float halfAngle, glm::vec3& out);

    // Writes the aim plus the recoil into the entity's CameraComponent (yaw and pitch in degrees, the vectors with DetMath),
    // when the aim drives it. Update and Kick call it.
    static void MirrorCamera(entt::registry& registry, entt::entity entity);

    // MirrorCamera for a camera that a checkpoint has just read back, which the scene's loader gave vectors made with libm: done again only where the
    // camera's degrees are the ones the aim and the recoil give, bit for bit. A camera that stands anywhere else was not where the mirror left it.
    static void RestoreCamera(entt::registry& registry, entt::entity entity);
};

} // namespace Supersonic
