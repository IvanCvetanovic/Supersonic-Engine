#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace Supersonic {

// WHAT THE SIMULATION'S SYSTEMS DID, IN QUANTITIES, when somebody asked.
//
// RenderSystem::Stats says what a frame drew. Nothing said what the frame SIMULATED: how many
// bodies the solver gathered, how many pairs the broad phase found, how many matrices the
// transform pass composed. A millisecond figure that moved could not be told from a workload
// that moved, and a workload is the one thing a smoke alarm can assert exactly - the same scene
// gives the same counts on every machine, which no timing does (tools/speed.py, test_speed).
//
// A plain struct in the registry's context, found by type and written only when it is there:
//
//     if (auto* sim = registry.ctx().find<SimCounts>()) sim->broadphasePairs += pairs.size();
//
// A game that never asks pays one context lookup per system per call. SupersonicApp puts one in
// for a --frames run and for the editor, so a shipped game pays nothing; a test or a tool may
// emplace its own. NOTHING READS IT BACK IN THE SIMULATION: it is not in StateHash, not in a
// recording, and a system never branches on a value in it, so a run is bit for bit the run it
// was with the object absent (test_speed pins that on 120 physics steps).
//
// TWO KINDS OF FIELD, and the difference matters because the transform pass runs twice a frame
// and the physics step once per substep (a tick of 1/20 s runs three):
//
//   GAUGES are ASSIGNED by each call and mean "what the last call saw". A gauge that were added
//   to would triple with the substeps; one that is assigned says how many colliders the step
//   had, however many steps the frame ran.
//   FLOWS are ADDED to by each call and mean "the sum over every call since Reset()". A flow
//   that were assigned would depend on which call happened to be last (the second transform pass
//   of a frame, the last substep), and a count of work is exactly the sum of the work.
//
// Reset() is the frame boundary: the app calls it where the finished frame's sample is taken
// (SupersonicApp::Run), so a field is one frame's. A system that did not run in a frame (edit
// mode steps no physics) leaves its fields at zero, which is what "did nothing" should read.
//
// The fields are filled AT THE POINT EACH NUMBER BECOMES KNOWN and not by a scope object on the
// way out, so the early returns (a step with nothing to solve) report whatever was known by
// then; a call that exits before it has looked at anything (a delta of zero) writes nothing.
struct SimCounts {
    // ---- GAUGES: assigned by each call ----

    // Bodies the physics step gathered: every collider of every kind that has a transform.
    uint32_t colliders{0};
    // Of those: with no rigid body (level geometry), with a kinematic one, awake and dynamic,
    // asleep. They add up to `colliders`.
    uint32_t staticBodies{0};
    uint32_t kinematicBodies{0};
    uint32_t awakeBodies{0};
    uint32_t sleepingBodies{0};
    // Joints the step built a constraint for (enabled, not broken, with something that can move).
    uint32_t joints{0};
    // Emitters and the particles alive in them after the last ParticleSystem::Update.
    uint32_t particleEmitters{0};
    uint32_t particlesLive{0};

    // ---- FLOWS: added to by each call, summed since Reset() ----

    // Physics steps that ran (a delta of zero is not one).
    uint32_t physicsSteps{0};
    // Candidate pairs the broad phase handed the narrow phase.
    uint32_t broadphasePairs{0};
    // Contact points that became solver constraints (a pair of boxes face to face is up to four).
    uint32_t contactPoints{0};
    // Trigger overlaps reported: pairs where either collider is a trigger and they really overlap.
    uint32_t triggerOverlaps{0};
    // UpdateWorldTransforms calls, and the world matrices they composed.
    uint32_t transformPasses{0};
    uint32_t transformsResolved{0};
    // Animators whose clock moved, and poses sampled and composed.
    uint32_t animatorsAdvanced{0};
    uint32_t posesEvaluated{0};
    // Script updates that ran (an enabled script that resolved to code, or the native flicker).
    uint32_t scriptsRun{0};

    void Reset() { *this = SimCounts{}; }

    friend bool operator==(const SimCounts&, const SimCounts&) = default;
};

// Every field once, in the order the [Sim] block prints them: its key (the camelCase name, which tools/speed/counts.json uses),
// its label (what the block prints), the member, and whether it is a gauge. One table, so the report, the speed suite's counts
// file and the tests cannot disagree about which fields exist.
struct SimCountsField {
    const char* key;
    const char* label;
    uint32_t SimCounts::*member;
    bool gauge;
};

inline constexpr std::array<SimCountsField, 17> kSimCountsFields = {{
    {"colliders", "Colliders", &SimCounts::colliders, true},
    {"staticBodies", "Static bodies", &SimCounts::staticBodies, true},
    {"kinematicBodies", "Kinematic bodies", &SimCounts::kinematicBodies, true},
    {"awakeBodies", "Awake bodies", &SimCounts::awakeBodies, true},
    {"sleepingBodies", "Sleeping bodies", &SimCounts::sleepingBodies, true},
    {"joints", "Joints", &SimCounts::joints, true},
    {"particleEmitters", "Particle emitters", &SimCounts::particleEmitters, true},
    {"particlesLive", "Particles live", &SimCounts::particlesLive, true},
    {"physicsSteps", "Physics steps", &SimCounts::physicsSteps, false},
    {"broadphasePairs", "Broadphase pairs", &SimCounts::broadphasePairs, false},
    {"contactPoints", "Contact points", &SimCounts::contactPoints, false},
    {"triggerOverlaps", "Trigger overlaps", &SimCounts::triggerOverlaps, false},
    {"transformPasses", "Transform passes", &SimCounts::transformPasses, false},
    {"transformsResolved", "Transforms resolved", &SimCounts::transformsResolved, false},
    {"animatorsAdvanced", "Animators advanced", &SimCounts::animatorsAdvanced, false},
    {"posesEvaluated", "Poses evaluated", &SimCounts::posesEvaluated, false},
    {"scriptsRun", "Scripts run", &SimCounts::scriptsRun, false},
}};

} // namespace Supersonic
