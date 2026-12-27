#pragma once

#include <entt/entity/entity.hpp>
#include <glm/glm.hpp>

#include <cstdint>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace Supersonic {

// The numbers the contact solver is tuned by, which used to be file-static constants in PhysicsSystem.cpp. A nested block of PhysicsSettings
// (see there) whose DEFAULTS ARE THOSE CONSTANTS, to the bit, so a scene, a game or a test that says nothing about them steps exactly as it always
// did: nothing is written to a scene file, folded into the state hash or changed in a recording until a value differs from its default.
//
// A plain block of numbers, 52 bytes, and never an allocation, so that the solver can take a sanitised COPY of it at the top of every step
// (`Sanitised()`) without cost, which it must: settings arrive from three places that do not agree about what a safe value is, a scene file, game
// code (a game that assigns a whole fresh PhysicsSettings every tick overwrites this block with its defaults, which is the same as having set none)
// and the Inspector, which edits the object in the registry's context in place, mid-drag, through zero. So the solver and the app read them ONLY
// through Sanitised(), and so does everything that records them (the scene writer and the state hash): what is stored and hashed is what was used.
//
// Several of the numbers are lengths, in metres, and every one of them assumes a world at the scale of a person and a crate; the engine does not
// rescale them, and a game at another scale (a 2D game in pixels, a world a hundred times larger) is expected to set its own.
struct SolverSettings {
    // How many times the velocity solve revisits every contact. One pass resolves each contact as though it were the only one in the world, so a
    // box in a stack is pushed out of the box below it and into the box above and the stack sinks; revisiting lets the contacts reach an
    // arrangement that satisfies them all, which is why a stack settles rather than merely stops. Eight is the usual default, well past the point
    // of visible improvement here, and the cost is that many cheap passes over a list that is already built. Held to 1..64 (a count, not metres).
    // A pile that eight never settles is worked round, today, by putting its bodies to sleep; this is the knob that would settle it.
    int velocityIterations{8};

    // How many times the joint position pass sweeps the joint list. One is enough for a single joint and nowhere near enough for a chain, whose
    // errors are coupled: correcting every link once from the positions they all had at the start is a Jacobi sweep and converges as slowly as one
    // (a five-link rope at 60 Hz left every link stretched by three to five per cent with one pass, and under half a per cent with four, re-reading
    // where each body has just been put). Four rather than eight because the returns fall off after three and the pass re-derives a world matrix
    // per body per sweep. Held to 1..64.
    int jointIterations{4};

    // Metres. How far two bodies may interpenetrate before anything is pushed apart: correcting overlap to exactly zero makes resting stacks
    // vibrate, because floating-point error re-creates the overlap every step. A resting body therefore sits about this deep in its support. A
    // length, so it assumes a metre-scale world (0.005 m is half a centimetre); at 50 pixels to the metre it is a quarter of a pixel. >= 0.
    float slop{0.005f};

    // The fraction of the overlap beyond the slop that one step removes. Under 1 for the same reason as the slop: all of it at once overshoots. A
    // fraction, so it has no scale. Held to 0..1.
    float correction{0.8f};

    // Metres per second. Slower than this along a contact's normal (and slower than twice what gravity adds in one step, whichever is larger: the
    // rest threshold is max(restVelocity, 2|g|dt)) and a bounce is zeroed, or a body settling on a floor jitters for ever. Also the speed under which
    // a body that lands on the world ground plane stops dead. Box2D's own threshold is a fixed 1 m/s. A speed, so it assumes a metre-scale world. >= 0.
    float restVelocity{0.1f};

    // Metres. How far a BOUNCING body (a pair with a restitution) may go into what it meets in the one step that carries it there. A pair that is
    // apart but closing inside this step is a speculative contact, and its bounce used to be applied at once, turning the body round up to a whole
    // step's travel BEFORE it touched; Box2D has no contact until the shapes meet and bounces at the touch. Now such a pair is left alone for the
    // step that closes it, and the positional correction takes the burial out. Deeper than this the old rule stands, because a body that fast could
    // go through what it meets. 0.15 m is 7.5 pixels at 50 a metre. A length, so it assumes a metre-scale world. >= 0.
    float bounceBurial{0.15f};

    // Metres per second and radians per second. Below BOTH of these for `sleepTime` and a body stops being simulated. Well under restVelocity on
    // purpose: a body that is merely at the point where its bounce is being killed has not settled, and sleeping it there would freeze it one step
    // into whatever it was still doing. >= 0.
    float sleepLinearVelocity{0.05f};
    float sleepAngularVelocity{0.05f};

    // Seconds. Half a second: long enough that nothing sleeps at the apex of a bounce (a body thrown up is under the linear threshold for about ten
    // milliseconds) and short enough that a settled scene goes quiet while you are still looking at it. >= 0.
    float sleepTime{0.5f};

    // Metres. How far a sleeping body may be moved before it counts as having been moved by something else (and wakes). Nothing in the solver
    // touches a sleeping body's transform, so this only has to be above the noise of reading the value back. A length. >= 0.
    float sleepWakeDistance{1e-4f};

    // The grip and the bounce of a collider that has NO rigid body and NO PhysicsMaterialComponent: level geometry that never said what it is made
    // of. A rigid body carries its own, and a collider with a material uses that, so this is only ever the missing side of a pair. Friction combines
    // as the geometric mean (a zero on either side is zero: ice against anything is slippery), restitution as the larger of the two, so a bare floor
    // at 0.3 bounces whatever lands on it unless its own restitution is above that; the combine rules clamp restitution to 0..0.99 and friction to 0..4
    // whatever is set here. >= 0.
    float defaultFriction{0.4f};
    float defaultRestitution{0.3f};

    // Hertz. The rate of the SOLVER inside a game tick, which is not the game's: a 20 Hz tick runs three 1/60 steps and a 60 Hz tick runs one, so
    // changing the game's rate does not change how every collision feels. The number of steps is the tick over this step ROUNDED, so a request that
    // does not divide the tick is not honoured: 90 Hz under a 60 Hz tick runs two steps and is really 120 Hz (see Substeps, and the Inspector, which
    // shows the rate that results), and a rate under the tick's own is the tick's own, one step. Only the app's loop applies it (the windowed app
    // and the headless host share it); a driver that calls PhysicsSystem::Update itself chooses its own step. Held to 15..480.
    float stepHz{60.0f};

    // The same block with every value made safe to USE: counts held to 1..64, lengths, times, speeds and the two material numbers to >= 0 (a -0 is
    // +0, which the state hash, reading bits, needs), the correction to 0..1, the step rate to 15..480, and ANY value that is not a finite number
    // (NaN or an infinity, tested with std::isfinite, a classification and not libm maths) back to its own default. In range it returns every field
    // unchanged, so at the defaults it is the identity.
    SolverSettings Sanitised() const;

    // Every field equal, floats with ==: a NaN is never equal to anything, so a block that holds one is not equal to a copy of itself. (Compare
    // Sanitised() values, which hold none.)
    friend bool operator==(const SolverSettings&, const SolverSettings&) = default;

    // Whether this is the block a default-constructed one is, as stored (compare `Sanitised().IsDefault()` for whether it is as USED).
    bool IsDefault() const;

    // How a game tick is shared out among solver steps.
    struct Substep {
        int count;    // how many steps a tick runs, 1..1024
        float step;   // the length of each, in seconds: the tick over the count
    };

    // The number of solver steps a game tick of `gameTick` seconds runs and the length of each: the tick over the step (1 / stepHz) rounded to the
    // nearest whole number, never fewer than one (a tick shorter than a step is one step of its own length, not none, which would be a world that
    // never moves) and never more than 1024. A tick that is not a length (NaN, an infinity, zero, a negative) is the default tick, 1/60. The rate is
    // read sanitised here too, so a NaN in it is 60 Hz and not whatever lround does with it. At the defaults and any tick in range this is the
    // expression the app's loop computed before the rate was a setting: max(1, lround(tick / (1/60))) steps of tick / count, to the bit.
    Substep Substeps(float gameTick) const;
};

// The claims the design rests on, held by the compiler: the block is thirteen four-byte numbers and nothing else (no padding, no pointer, no vector), so that a copy of it
// at the top of every step is 52 bytes of plain memory and never an allocation, and so that a field added to it is noticed by SolverSettingsFields.hpp, which holds the table
// of its rows to the same size: a fourteenth field fails the build there until it has a row (the scene key, the hash fold in StateHash.cpp and the Sanitised rule are the
// other three places it must be added, which test_determinism and test_physics hold by name).
static_assert(std::is_trivially_copyable_v<SolverSettings>, "SolverSettings is a plain block that Sanitised() copies by value every step: no member may allocate");
static_assert(sizeof(SolverSettings) == 13 * sizeof(float), "SolverSettings is thirteen four-byte fields (52 bytes): a field was added or removed, and the table in SolverSettingsFields.hpp, the scene keys, the hash fold and Sanitised must follow");

// World-level physics, stored in the registry's context rather than on an
// entity.
//
// There is exactly one of these per scene and no entity owns it, which is what
// the context is for. `PhysicsSystem::Update` reads it if it is there and falls
// back to these defaults if it is not, so nothing has to install it and no
// existing caller changes.
struct PhysicsSettings {
    // Metres per second squared, in world space. It was a file-static constant,
    // which meant a scene set on the moon, underwater, or in a corridor with
    // gravity pointing sideways was not a tuning problem but an edit to the
    // engine.
    glm::vec3 gravity{0.0f, -9.81f, 0.0f};

    // An unconditional solid plane, applied during integration to every
    // non-kinematic body, whether or not the scene contains a floor.
    //
    // Off by default, and that is the change. It used to exist always and
    // there was no switch: nothing could fall below y = 0, a pit was not
    // possible, a level built below the origin was unreachable, and a body
    // resting on the plane rested on something with the body's own restitution
    // and NO friction at all - so it kept its horizontal speed forever unless
    // damping took it. It also did all of that silently, because there is no
    // entity to select and nothing to see.
    //
    // What it is still good for is a prototype scene with no floor built yet,
    // and a safety net under a level that has holes in it. Both are reasons to
    // ask for it, not reasons for it to be there uninvited.
    bool hasGroundPlane{false};

    // OPT-IN, both off, and both written to a scene file only when on - so every
    // scene, replay and hash that exists is exactly what it was.
    //
    // Which contact points a hull keeps when several are equally deep, and in
    // what order the solver applies them, is simulation state; the sort that
    // picks them leaves equal elements to the C++ library, which differs between
    // them (libstdc++ reorders them above sixteen candidates; MSVC's does not when
    // every one ties, and above thirty-two may when the depths differ). On makes
    // the order the clip's own, the same on every platform. It changes which
    // points are kept for some large manifolds, so turning it on is a
    // re-recording of any baseline that holds one: a decision for a game to make
    // at a moment of its choosing, not one the engine makes for it.
    bool stableContactOrder{false};

    // Contact EXIT events reach a script in ascending pair order rather than in
    // the order of the hash set that tracks them, which differs between standard
    // libraries. A script reads events by index, so this is the same difference.
    bool sortedContactExits{false};

    // OPT-IN, both off, written to a scene only when on, and in the state hash only when on (card HS18). A tick walks several of its pools in the
    // order the pool happens to hold them, which is the order the entities and their components were made in, the holes a destroy left and the order
    // a slot load remade them in. With these on it walks them by stable id (core/CanonicalOrder.hpp), so two worlds with the same ids and state
    // compute the same ticks. canonicalOrder is the solver's bodies and joints, the physics queries, the order contact Exits reach a script
    // (instead of sortedContactExits) and what a full sprite event list drops; canonicalScriptOrder is the order scripts run in. Turning either on
    // changes what a tick computes, so it is a re-recording of a baseline, a game's choice. A game's own layers must order what they walk
    // themselves, and an entity with no id is ordered by its slot, which is history (ARCHITECTURE.md 7x).
    bool canonicalOrder{false};
    bool canonicalScriptOrder{false};

    // The ground plane (hasGroundPlane) stands a capsule, hull, static mesh, terrain or tile map on its own lowest point, and a box or a sphere where
    // the collider's `center` offset puts it, as the solver collides them. Off, the default, it takes every collider that is not a box or a sphere as a
    // unit box around the origin and ignores the offset, which is what every recording and pinned hash with a plane in it was made with.
    bool groundPlaneUsesShapes{false};

    // PRESENTATION, not simulation (card S17, step 4): draw every dynamic body between its last two ticks instead of on them. Off by
    // default and written to a scene only when on. It gives each non-kinematic body that has no parent and no children an
    // InterpolatedTransformComponent marked `automatic` at the start of a tick, and takes those back when it is turned off. It is NOT
    // in the state hash and in no recording. What a tick reads (the transform, and the world matrix a layer or SetParent takes from
    // the cache) and what every PERIODIC checkpoint hashes are the authoritative values either way; a write made to a body outside a
    // tick is kept, as with the switch off. The one place it shows is the FINAL checkpoint, which reads the drawn pose of an
    // interpolated entity (H3): turning the switch on changes that value even at one frame rate, and a replay at another cadence can
    // read as diverged at its last tick. That is held, not repaired: ARCHITECTURE.md, UPGRADING.md and the card's step 5.
    bool interpolateDynamicBodies{false};

    // Where that plane sits, when it is on. Measured against the BOTTOM of a
    // body's collider bounds in world space, not its transform origin.
    float groundPlaneY{0.0f};

    // The contact solver's tuning numbers, appended at the END of this struct and nested rather than thirteen loose members, so that the
    // per-step sanitised copy is the 52 bytes of this block and never the whole of PhysicsSettings (which grows with S1's layer names, a vector of
    // strings). Defaults are the constants the solver always had.
    SolverSettings solver;

    // NAMED COLLISION LAYERS (S1). A collider's `layer` and `collidesWith` are bit sets of 32 layers that have always been bare numbers; this is what a scene calls
    // them. Index = bit, so `layerNames[2]` is the name of layer 2 (mask 4); at most 32 are used (a longer vector is read as its first 32), an empty string is a layer
    // with no name, and the vector may be shorter than 32 (it ends at the last named layer when it is written). LABELS ONLY: nothing the solver does reads them, and the
    // state hash leaves them out, as it leaves out an atlas grid's display. They are written to the scene's Physics block only when any is non-empty, so every scene
    // that names nothing is written byte for byte as it was. A game that assigns a whole fresh PhysicsSettings every tick (Magic Portals does) discards what a scene
    // authored here, which is why the exceptions below live in a context entry of their own.
    std::vector<std::string> layerNames;

    // The mask of the first layer called `name`: 1 << bit, or 0 for an empty name and for a name no layer has (a mask of 0 matches nothing, so a typo is a ray that hits
    // nothing and not one that hits everything; the script ABI warns once per unknown name). The comparison is exact: case and spaces count.
    uint32_t LayerMask(std::string_view name) const;

    // The name of layer `bit` (0..31), or an empty view for a layer with no name and for a bit outside 0..31. Valid until layerNames changes.
    std::string_view LayerName(int bit) const;
};

// PER-PAIR COLLISION EXCEPTIONS (S1): pairs of entities that must pass through each other, a run-time statement by a game ("the thrown crate ignores the thrower for half a
// second") and not scene data. In the registry's CONTEXT, which SURVIVES registry.clear(), so three guards keep a stale pair from reaching the solver or the hash:
//   (i)   applyPhysicsSettings assigns an empty one on every file load, snapshot restore (Play and Stop, undo and redo) and New Scene, so they are never inherited.
//         One thing is put back: a Switch keeps the pairs a KEPT ragdoll holds among its bodies and against its character (core/SceneSwitch.hpp, HP8);
//   (ii)  PhysicsSystem::Update first drops every pair that holds a handle that is no longer valid (an entity destroyed, and a recycled handle is not the old entity), then
//         joins the rest to the jointed pairs it already skips, so an ignored pair never reaches the narrowphase, the contact list or the approaching list, a trigger pair
//         included;
//   (iii) StateHash folds only the pairs whose two handles are BOTH valid in the registry it is handed (it takes a const registry and cannot prune), as an added sum over
//         the pair's stable ids, so a game that rebuilds its world without going through applyPhysicsSettings (Magic Portals' LevelBuilder places entities directly)
//         cannot make a stale pair count.
// A sorted vector of the keys of PhysicsSystem::IgnoreCollision, which is the way to change it; one exception covers every collider pair of the two entities. Never in a
// scene or a replay file, so a game re-establishes them from its own state after a load. The time-travel debugger restores transforms and velocities only: a rewind does not
// restore exceptions.
struct CollisionExceptions {
    // The key of a pair, the same whichever way round it is given: the two FULL handles (index and version) as 32 bits each, the smaller above the larger in the sense of
    // the existing jointed-pair key. A destroyed entity's handle cannot be mistaken for the entity that recycled its slot, because the version is in the key.
    static uint64_t KeyFor(entt::entity a, entt::entity b) {
        const auto low = static_cast<uint32_t>(a < b ? a : b);
        const auto high = static_cast<uint32_t>(a < b ? b : a);
        return (static_cast<uint64_t>(high) << 32) | low;
    }

    std::vector<uint64_t> pairs;
};

} // namespace Supersonic
