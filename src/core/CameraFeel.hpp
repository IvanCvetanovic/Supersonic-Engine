#pragma once

#include <cstdint>

#include <entt/entt.hpp>

namespace Supersonic {

struct CameraComponent;

// What a first-person camera does to the PICTURE (HP10): a shake, a field of view kick and a view bob. PRESENTATION ONLY.
//
// Nothing the simulation reads is written: not the camera it aims through, not the aim (core/PlayerAim.hpp). The numbers here
// are stepped on the tick, because a game says what happens on the tick ("a shot", "a step of two centimetres"), and are read
// only by CameraPresentation, which draws them onto a COPY of the camera. They are in no state hash, no recording and no
// checkpoint, so a run recorded with the feel on replays with it off.
//
// The component sits on the camera's own entity. A camera without it, or one whose numbers are at rest, is drawn bit for bit
// as before.
struct CameraFeelComponent {
    float shakeMaxAngle{0.05f};     // radians of turn at trauma 1; the amplitude goes as trauma squared (CameraFollow::ShakeOffset)
    float shakeFrequency{18.0f};
    uint32_t shakeSeed{1};
    float traumaDecay{1.5f};        // trauma lost a second
    float fovRecovery{10.0f};       // the field of view kick's spring, 1/s; 0 keeps the kick
    float bobHeight{0.05f};         // world units up and down, twice a stride
    float bobWidth{0.03f};          // world units side to side, once a stride
    float bobStride{1.6f};          // world units walked in one whole cycle (two steps)
    float bobFade{8.0f};            // how fast the bob fades in when walking starts and out when it stops, 1/s
    // ---- Running (presentation: not saved, not hashed) ---------------------------------------------------------------
    float trauma{0.0f};
    float fovKick{0.0f};            // degrees added to the field of view
    float fovKickVelocity{0.0f};
    float bobPhase{0.0f};
    float bobAmount{0.0f};          // 0 to 1
    float walked{0.0f};             // distance said since the last Step
    float previousFovKick{0.0f};    // what the last Step started from, for a frame between two ticks
    float previousBobAmount{0.0f};
    float phaseStep{0.0f};
    uint64_t steppedTick{0};
    bool stepped{false};
};

class CameraFeelSystem {
public:
    // One tick for every active entity with the component: the trauma decays, the kick springs back, the bob follows what was
    // walked since the last call. A `dt` that is not positive changes nothing.
    static void Step(entt::registry& registry, float dt);

    // What a game says happened. False, and nothing done, without the component or for a number that is not finite.
    static bool AddTrauma(entt::registry& registry, entt::entity camera, float amount);
    static bool AddFovKick(entt::registry& registry, entt::entity camera, float degrees);
    static bool Walk(entt::registry& registry, entt::entity camera, float distance);

    // Draws the feel onto `drawn`, a copy of the camera: the shake (when asked) turns front, right and up by the noise at the
    // frame's time, the kick widens the field of view and the bob moves the position along the camera's right and the world up.
    // A part whose offset is 0 writes nothing. True when anything was written.
    static bool Present(const entt::registry& registry, entt::entity camera, CameraComponent& drawn, bool withShake);
};

} // namespace Supersonic
