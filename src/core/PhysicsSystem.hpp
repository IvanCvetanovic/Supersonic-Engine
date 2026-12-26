#pragma once

#include <cstdint>
#include <vector>

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include "core/SurfaceId.hpp"

namespace Supersonic {

// ---- Query types (S3) ----------------------------------------------------------------
//
// Defined at NAMESPACE scope and not inside PhysicsSystem, which is a conformance rule and
// not taste: a nested class with default member initialisers cannot be the type of a
// default argument inside its enclosing class (the same rule, and the same finding by
// Clang 18, as core/ConvexDecomposition.hpp's Options). Every filter overload below takes
// the filter WITHOUT a default, so a call with the old arguments can never be ambiguous.

// Every layer, which is CollisionLayer::kAll (Components.hpp). Spelled here because this
// header includes neither that one nor anything of the engine's; PhysicsQueries.cpp holds
// the two equal with a static_assert.
inline constexpr uint32_t kQueryAllLayers = 0xFFFFFFFFu;

// What a query is allowed to see, and how exactly it looks. An aggregate: designated
// initialisers work (in declaration order), and a call that passes an entt::entity where a
// filter is wanted does not compile, which is what keeps the old overloads unambiguous.
struct QueryFilter {
    // Which target layers: a collider is seen when (layerMask & its layer) != 0, the test
    // the queries have always made.
    uint32_t layerMask{kQueryAllLayers};

    // A collider that is never seen: the caster, so that a character's own body does not
    // absorb every shot it fires. So are the limbs of a partial ragdoll of it, or of anything
    // under it in the hierarchy (HP8); a whole ragdoll is met.
    entt::entity ignore{entt::null};

    // Whether trigger volumes are seen. A filter makes the choice itself; the old
    // OverlapSphere signature passes true (its default always was) and the old Raycast and
    // IsGrounded signatures pass false.
    bool includeTriggers{false};

    // Non-zero: ALSO require (target.collidesWith & moverLayer) != 0 - the second half of
    // the solver's two-sided rule ((a.collidesWith & b.layer) and (b.collidesWith & a.layer)
    // must both be non-zero; layerMask is the first half). ForMover fills both.
    uint32_t moverLayer{0};

    // The migration switch. True runs the queries as they were before S3, unchanged: a
    // rotated box is its world AABB, a capsule and a hull are the box that holds them, a
    // sphere that holds the origin answers the far surface and a box a +X normal, a tie goes
    // to the LATER collider, and a collider at NaN is hit at distance 0. It is for a game
    // that has goldens to hold while it moves, one call at a time, and it is removed one
    // pin after the games confirm.
    bool approximateShapes{false};

    // A ray that begins inside a solid: true (the default) reports it at distance 0 with the
    // normal opposite the ray, false skips that solid and goes on to the next (Box2D's rule).
    // IsGrounded forces true, because a foot the solver left a few millimetres inside the
    // ground is exactly what it is asked about.
    bool hitFromInside{true};

    // layerMask = what the mover collides with, moverLayer = the layer it is on, ignore = the
    // mover itself: the filter for "what would this body run into" BY LAYERS AND MASKS. It does not
    // read S1's per-pair exceptions (PhysicsSystem::IgnoreCollision) or the pairs a joint holds apart,
    // which the solver honours: a query for a pair the solver was told to ignore still finds it
    // (ARCHITECTURE.md 7l says so and why; the character controller of S2 decides what it does). A mover with no collider
    // sees every layer (and ignores itself). A mover on layer 0 collides with nothing (the solver
    // pairs two bodies only when each one's collidesWith meets the other's layer, and nothing
    // meets 0), so its filter sees nothing.
    static QueryFilter ForMover(const entt::registry& registry, entt::entity mover);
};

// A shape to ask about, without a registry: a value type. EVERY member has an initialiser,
// because glm::vec3 does not zero-initialise in this build (no GLM_FORCE_CTOR_INIT).
struct PhysicsShape {
    enum class Kind : uint8_t { Sphere, Capsule, Box };

    Kind kind{Kind::Sphere};
    glm::vec3 centre{0.0f};

    // The columns are the shape's unit, orthonormal world axes: for a capsule the second
    // column is its axis, for a box they carry halfExtent.
    glm::mat3 orientation{1.0f};

    float radius{0.5f};          // sphere and capsule; CapsuleColliderComponent's default
    float height{2.0f};          // capsule: TOTAL height, caps included, as CapsuleColliderComponent
    glm::vec3 halfExtent{0.5f};  // box, along the orientation's columns

    static PhysicsShape MakeSphere(glm::vec3 centre, float radius);
    static PhysicsShape MakeCapsule(glm::vec3 centre, const glm::mat3& orientation, float radius, float height);
    static PhysicsShape MakeBox(glm::vec3 centre, const glm::mat3& orientation, glm::vec3 halfExtent);

    // The entity's own collider in its current world pose, placed exactly as the solver and
    // the queries place it (parent included): Box, else Capsule, else Sphere, the precedence
    // the solver's gather has. False for an entity with none of those (a hull and a terrain
    // are not a PhysicsShape) or with no transform. It reads the NAMED entity's own collider
    // whether or not the entity is switched on (S5: a read of one entity by name, not a gather,
    // so the walk's switched-off rule does not apply; a pooled entity's spawn point can be cast
    // before it is switched on).
    static bool OfEntity(const entt::registry& registry, entt::entity entity, PhysicsShape& out);
};

// ---- Shape casts (X1) ----------------------------------------------------------------
//
// Defined at namespace scope for the reason QueryFilter is (a nested class with default member initialisers cannot be a
// default argument in its enclosing class under Clang): ShapeCastOptions is the argument of an overload below.

// The floor of a cast's hit tolerance, in metres: a cast reports the shape's pose when it is within this of touching (inside by
// at most it, apart by at most a few times it). The tolerance a cast actually uses is SCALE-AWARE:
// max(kShapeCastTolerance, 16 * FLT_EPSILON * M) with M the largest absolute coordinate among the cast shape, the end of its
// motion and the target's bounds, so it is about 1 mm at 500 m (where one float step is 6e-5 m and an absolute 1e-4 would
// stop converging) and about 2 mm at 1000 m, the documented limit of the supported world. A game with a larger world recentres: the
// tolerance is 0.2 m at 1e5 m and 1.9 m at 1e6 m, where a target that near the start is touching at distance 0 (not refused, not clamped;
// ARCHITECTURE.md 7l, "Measured limits", has this and the other sizes the review pass's oracle found).
inline constexpr float kShapeCastTolerance = 1.0e-4f;

// How deep a shape may sit in what it stands on and still be RESTING on it rather than overlapping it, in metres. The solver lets
// a resting body sink up to the solver's slop (5 mm by default: PhysicsSettings::solver.slop, a scene setting since S32) before it pushes anything apart (PhysicsSystem.cpp), so a cast from a body at rest has to
// call a start inside that band touching: a cast that does not would report a fraction-0 "overlap" on every call from a character
// that is standing on the floor. Fixed by tests/test_shapecast.cpp's settled-body case, which settles a box, a capsule and a
// sphere on a box, a rotated box, a hull and terrain, measures the deepest depth of the last 100 of 300 ticks and prints it;
// the deepest it measured is 5.68 mm (the solver works off only what is past the slop, 5 mm, and a body rests a step's sinking beyond it), and this is
// the smallest round number at or above twice that.
//
// THE BAND FOLLOWS THE SCENE'S SETTINGS (S2, step 0). 0.012 m was measured at the DEFAULT solver settings (slop 5 mm, 60 steps a second, the
// default gravity), and S32 made all three of those scene settings, so a constant would call a body resting 2 cm deep in a scene with a slop of 2 cm an
// overlap on every call. What the solver leaves is a closed form: a resting body sinks g dt^2 into its support in a step's integration, the correction
// takes back `correction` of what is past the slop, and the depth it settles at is slop + ((1 - correction) / correction) g dt^2 (5.681 mm at the defaults,
// the 5.68 mm the settled-body case measured, and 7.04 mm at three times the gravity). RestingBand() is twice that, as the constant was, and NEVER LESS than
// kShapeCastRestDepth: a scene at its defaults, or with a smaller slop, gets the constant to the bit, and only a scene whose settings rest a body deeper
// widens it. ShapeCastOptions::initialOverlapDepth says "the scene's" by being negative, which is its default; the script ABI's shapeCast takes the default
// options and follows the scene with no change of signature. A caller who wants a band of its own sets a number >= 0 (the character controller does:
// its band is its skin, which is the controller's and not the scene's).
//
// What the formula does not know: a body with a gravityScale above 1 (RigidBodyComponent) rests deeper by that factor on the second term, a loaded body deeper
// still (below), and a tick that does not divide into the step rate runs a step other than 1 / stepHz (SolverSettings::Substeps): the band is for the lone body
// at the rate the scene names, which is what the test holds it to at 30, 60, 120 and 240 steps a second, and a caller who stands such a body passes its own.
inline constexpr float kShapeCastSceneRestDepth = -1.0f;

// THE BAND IS A LONE BODY'S. A body that carries a load rests deeper: tests/test_shapecast.cpp's loaded-stack case settles stacks of one to
// five unit boxes of mass 1 and measures the lowest at 5.7, 9.0, 14.1, 5.7 and 9.6 mm, so the stack of three is past the band and a default cast from
// it reports an overlap at fraction 0 (penetration 14 mm, the way out up), exactly as for any depth the band does not cover. It is not a hole of the cast:
// the depth is what the solver left, and it is the caller's to say what it counts as resting. S2's character controller, and anything that stands a
// body under load, passes its own skin through ShapeCastOptions::initialOverlapDepth (3 cm holds every stack measured).
inline constexpr float kShapeCastRestDepth = 0.012f;

// Which PART of a collider a hit or an overlap was with, for a collider that is made of parts: the cell of a tilemap collider (row * width + column,
// TileGrid::kNoCell) or the triangle of a mesh collider (HP11, the index in the welded mesh), kNoPart for every collider that is one shape. Added in S35 so that a controller can tell a one-way cell of a map from its
// solid ones; every reader that existed ignores it.
inline constexpr uint32_t kNoPart = 0xFFFFFFFFu;

// What a cast reports. Defined before ShapeCastOptions, whose accept hook is handed one.
struct ShapeCastHit {
    entt::entity entity{entt::null};

    // 0..1 of the motion travelled when the shape first touches (0 for a shape that starts touching and moves into the surface or
    // starts inside it); 1 is a touch at the very end of the motion.
    float fraction{1.0f};

    // fraction * |motion|, in metres.
    float distance{0.0f};

    // ON THE TARGET, at the contact: the shape's support point along -normal moved onto the target's surface (the centroid of the
    // support set when a face or an edge ties within the tolerance); for terrain, the nearest point of the triangle or the surface
    // vertex. It is NOT the solver's manifold centroid, which for several pairs is not on the target at all. For a shape that
    // starts overlapping, the deepest point of the shape moved out onto the target's surface.
    glm::vec3 point{0.0f};

    // Unit, from the TARGET toward the cast shape (RayHit::normal's convention): the direction the shape would be pushed. When
    // startsOverlapping it is the push-out direction (the narrowphase's, as OverlapShapeHits gives it).
    glm::vec3 normal{0.0f};

    bool hit{false};

    // The shape began deeper in the target than ShapeCastOptions::initialOverlapDepth. The hit is then at fraction 0 and says
    // how to get out; the motion was not swept.
    bool startsOverlapping{false};

    // How deep, in metres, when startsOverlapping; 0 otherwise.
    float penetration{0.0f};

    bool isTrigger{false};

    // False only when the advance or the bisection reached its cap (64 steps, 10 halvings) and the fraction is the last one known
    // to be safe: still a conservative answer (the shape does not reach the target before it), possibly short of the contact.
    bool converged{true};

    // Advance steps the winning sweep took (for the tests and the speed suite's counts).
    uint8_t iterations{0};

    // The part of the target the hit is with: a tilemap's cell, as row * width + column (S35), or a mesh's triangle (HP11); kNoPart for a target that is one shape.
    uint32_t part{kNoPart};

    // The surface of the target (HP14, core/SurfaceId.hpp): its PhysicsMaterialComponent's, 0 without one. Set before `accept` and `acceptPart` are asked.
    SurfaceId surface{kDefaultSurface};
};

struct ShapeCastOptions {
    // True (the default) reports a shape that starts inside a target as a hit at fraction 0; false skips that target, as Unity's
    // casts do, and the cast goes on to the next one.
    bool reportInitialOverlap{true};

    // Depths up to this are RESTING contact: not an overlap, the motion is swept. A cast that moves into the surface it rests on
    // hits at distance 0 with startsOverlapping false; one that moves along it or away does not hit it. NEGATIVE, the default
    // (kShapeCastSceneRestDepth), means the band of the registry's scene settings (PhysicsSystem::RestingBand: kShapeCastRestDepth at the
    // defaults, wider where the settings rest a body deeper); a number >= 0 is the caller's own, and S2's character controller passes its skin.
    float initialOverlapDepth{kShapeCastSceneRestDepth};

    // Asked about every candidate hit, nearest first (ascending fraction, then gather order). Returning false rejects that hit
    // and the cast goes on to the next candidate: a one-way platform, a trigger the caller wants to walk through, the first of two
    // overlapping walls. A rejected TARGET is not swept again at a later fraction. Must be a pure function of its arguments and
    // must not touch the registry or call another query: the cast has to stay deterministic and its walk is not re-entrant.
    // Not exposed to scripts.
    bool (*accept)(void* user, const ShapeCastHit& candidate){nullptr};
    void* acceptUser{nullptr};

    // ONE PART of a map (S35, the review pass). A tile map is many surfaces and a cast reports ONE hit per target, its nearest cell, so a hook that refuses a CELL
    // (a one-way slab the caller is passing: its side, its underside, the one it starts inside) refused the whole map through `accept`, and every solid cell behind
    // the slab along the cast with it. The nearest cell of a tile map is therefore first handed to acceptPart (with the user pointer above), the hit as it would be
    // reported (`part` the cell); false leaves that cell out of the map and the map is cast again, so that what lies behind the slab is still an obstacle; the first
    // cell that is accepted is the map's hit, which `accept` is then asked about as ever. At most kMaxRefusedParts cells of one map are refused in one cast (the
    // cast then reports nothing of that map). A triangle mesh (HP11) is asked too, of every triangle that could be the hit, with no such limit (`part` the
    // triangle). Not asked of any other kind of target. The same rules as
    // `accept`: pure, no registry, no query. Not exposed to scripts.
    bool (*acceptPart)(void* user, const ShapeCastHit& candidate){nullptr};

    static constexpr int kMaxRefusedParts = 16;
};

class PhysicsSystem {
public:
    // One resolved (or merely detected, for triggers) overlap. Returned rather
    // than stored, because systems here are stateless free functions over the
    // registry and a file-static contact list would not survive two scenes.
    struct Contact {
        entt::entity a{entt::null};
        entt::entity b{entt::null};

        // Points from a toward b, so b is pushed along +normal.
        glm::vec3 normal{0.0f, 1.0f, 0.0f};
        float penetration{0.0f};

        // Trigger overlaps are reported and deliberately not resolved.
        bool isTrigger{false};

        // WHERE and HOW HARD, appended in S1 (every reader and positional initialiser that existed still compiles). All three are OUTPUTS of the
        // step, computed from state with ordinary float arithmetic and fed back into nothing: the solve reads none of them, so a world with a list
        // and a world without one step bit for bit alike.
        //
        // The world-space point the narrowphase put the contact at: the centroid of its manifold (the middle of the touching face for two boxes,
        // the one point a sphere has). The same point the solver arms its constraints from.
        glm::vec3 point{0.0f};

        // The normal impulse the solver applied to this contact over THIS step, summed over the manifold's points in constraint order: mass x
        // speed (kg m/s at the engine's units), not a force. Divide by the step for a mean force. The tracker sums it over a tick's substeps.
        // 0 for a trigger (nothing is resolved), for a contact the solver skipped (both sides immovable: a body resting on level geometry while
        // it SLEEPS, since sleeping removes the response and not the report, ARCHITECTURE 7j), and for a step with no constraints at all.
        float impulse{0.0f};

        // How fast the two bodies were closing along the normal when the step began, metres per second and never negative: -(vB - vA) . normal
        // with each body's velocity AT THE POINT (its spin included, a kinematic body's own velocity included), read before the solve and
        // AFTER this step's gravity, so a body resting on a floor reads about g x dt and not 0. It is a closing speed on the step the engine
        // saw, not a physical impact speed: a pair the solver brakes in the step before it touches (a restitution-0 pair, a slow approach) reads
        // the braked speed on the step it first overlaps, which is why Update's `outApproaching` list and ContactTracker's memory exist.
        float approachSpeed{0.0f};

        // What the two colliders are made of (HP14, core/SurfaceId.hpp): `surfaceA` is a's, `surfaceB` b's, 0 for none. Appended, so positional initialisers still compile.
        SurfaceId surfaceA{kDefaultSurface};
        SurfaceId surfaceB{kDefaultSurface};

        // The part of a compound collider on each side (HP12): its index in the component, kNoPart for a collider that is one shape. Appended.
        uint32_t partA{kNoPart};
        uint32_t partB{kNoPart};
    };

    // Advances one fixed step. outContacts, when given, is cleared and filled
    // with this step's overlaps - the editor uses it to show that collision is
    // actually happening rather than requiring you to infer it from motion.
    //
    // outApproaching (S1), when given, is cleared and filled with the pairs the solver SAW but did not report: each SPECULATIVE pair, one that is apart
    // and could meet inside this step (its penetration is negative, minus the gap). Triggers are included. outContacts is unchanged by it (a speculative
    // pair is still not an overlap, and the editor's count and every existing reader see the list they always saw), and it is a second list so no consumer
    // has to learn to filter. It exists for ONE reason: a pair the solver brakes (a combined restitution of 0, or an approach slower than the rest
    // threshold) is held to gap / dt in the speculative step, so the first step it really overlaps reads the BRAKED speed (Contact::approachSpeed) and not
    // the impact's; this list carries the pre-brake speed of the step before. ContactTracker keeps the largest speed of a pair for as long as it keeps appearing and
    // for ContactTracker::ApproachMemoryTicks() quiet ticks after (half a second of the tick, never fewer than 32), and puts the larger on the Enter event.
    // Nothing is read back from it.
    static void Update(entt::registry& registry, float deltaTime,
                       std::vector<Contact>* outContacts = nullptr,
                       std::vector<Contact>* outApproaching = nullptr);

    // PER-PAIR EXCEPTIONS (S1): two entities that pass through each other, in either argument order, while everything else about them is as it was (a third body
    // still collides with both). The state is a CollisionExceptions in the registry's context (core/PhysicsSettings.hpp, which says why it is there and how it is
    // kept honest), covers every collider the two entities have, is never saved, is reset by every scene load, snapshot restore and New Scene, and reaches the hash while
    // a pair of it is valid. An ignored pair is dropped before the narrowphase: it appears in neither list, as a trigger pair or as a solid one.
    //
    // Returns false and changes nothing for a == b and for a handle that is not a live entity; true otherwise (also when the pair was already in the state asked
    // for, which also wakes nobody). A call that CHANGES the pair wakes its two entities (isSleeping and the sleep timer of each that has a rigid body): a sleeper is
    // woken only by pair processing and an ignored pair never reaches it, so a body asleep on its ignored support would otherwise hang in the air, and two sleepers
    // that overlap when an exception is lifted would stay inside each other. A game that mirrors the broadphase's rules in code of its own (Magic Portals' Impacts.cpp copies the mask rule) mirrors this one too.
    static bool IgnoreCollision(entt::registry& registry, entt::entity a, entt::entity b, bool ignore = true);
    static bool IsCollisionIgnored(const entt::registry& registry, entt::entity a, entt::entity b);

    // Broadphase, exposed for testing. Returns candidate pairs by index into
    // the proxy list; a pair here has overlapping bounds and nothing more.
    struct Proxy {
        entt::entity entity{entt::null};

        // Index back into the caller's body list. Carried here because the sweep
        // sorts the proxies, so a pair's indices refer to the sorted order and
        // there would otherwise be no way back that is not a search.
        size_t index{0};
        glm::vec3 min{0.0f};
        glm::vec3 max{0.0f};
        float inverseMass{0.0f};
        bool isTrigger{false};

        // Carried on the proxy so the broadphase can reject a pair before the
        // narrowphase ever sees it, which is the whole point of a mask.
        uint32_t layer{1u};
        uint32_t collidesWith{0xFFFFFFFFu};

        // Whether the entity carries a RigidBodyComponent, which is NOT the same as moving: a kinematic body, and a body of mass 0, have an inverse
        // mass of 0 like level geometry and are still bodies that something owns and moves. The broadphase uses it for ONE decision (S1): two
        // immovable proxies are still a pair when one of them is a trigger and one of them has a body, because a trigger is only ever REPORTED
        // and a kinematic body entering one is exactly what a game wants to hear about. A terrain collider is never a body whatever else is on its
        // entity. False by default, so a caller that builds a Proxy by hand keeps today's rule (two immovable things overlap all they like).
        bool hasBody{false};
    };

    static void SweepAndPrune(std::vector<Proxy>& proxies,
                              std::vector<std::pair<size_t, size_t>>& outPairs);

    // How two surfaces combine, exposed because the rules are choices rather
    // than arithmetic and each is wrong in a way that only shows up in play.
    static float CombineRestitution(float a, float b);
    static float CombineFriction(float a, float b);

    // ---- Queries ----
    //
    // Gameplay had no way to ask the world a question: no ground check, no
    // "what am I looking at", no trigger radius. Raycast in Raycast.cpp exists
    // for editor picking and tests RENDER bounds, which is the wrong shape - a
    // character's visual mesh and its collider are routinely different sizes.
    // These test colliders, which is what physics means by solid.

    struct RayHit {
        entt::entity entity{entt::null};
        glm::vec3 point{0.0f};
        glm::vec3 normal{0.0f};
        float distance{0.0f};
        bool hit{false};

        // The ray began inside this solid (distance 0, normal opposite the ray).
        bool startsInside{false};

        // The collider hit is a trigger volume (only seen when the filter asks for them).
        bool isTrigger{false};

        // The surface of the collider hit (HP14, core/SurfaceId.hpp): 0 for none.
        SurfaceId surface{kDefaultSurface};

        // The part of a compound collider that was hit (HP12), kNoPart for anything else. Appended.
        uint32_t part{kNoPart};
    };

    // One shape overlapping another, as OverlapShapeHits reports it.
    struct OverlapHit {
        entt::entity entity{entt::null};

        // The way to move the PROBE to get it out of this collider, unit length.
        glm::vec3 normal{0.0f};

        // The narrowphase's penetration at the deepest point of its manifold (0 for a touch; 0 too for a
        // pair it found overlapping and gave no points for, which only a box probe against a hull can be).
        // It is NOT a promise that moving the probe by `depth` along `normal` separates it: it is what the
        // solver would call the penetration, which it then works off over several iterations, and the normal
        // is the solver's contact normal, not always the minimum-translation direction. (Measured on 24317
        // random overlaps of a probe with a box or a capsule: a sphere probe, and a capsule against a capsule,
        // always separates; a box against a box fails to in 1 percent, a box against a capsule in a quarter, and
        // a capsule against a box in a little over a third, after moving by depth and a millimetre. A shape cast
        // that needs a true separation has to iterate.)
        float depth{0.0f};
        bool isTrigger{false};

        // The part of the collider the deepest point is on: a tilemap's cell, as row * width + column (S35), or a mesh's triangle (HP11); kNoPart for one shape.
        uint32_t part{kNoPart};

        // The surface of the collider (HP14, core/SurfaceId.hpp): 0 for none.
        SurfaceId surface{kDefaultSurface};
    };

    // ---- The three queries every game has had, and how exact they are -----------------
    //
    // They answer about the shapes the SOLVER collides - an oriented box, a true capsule,
    // a sphere, a hull's faces, terrain - and no longer about the world bounding box of
    // each (a rotated box, a capsule and a hull used to be the box that holds them, so a
    // ray could graze a shoulder or a cut corner and be told it hit). The old signatures
    // below are kept and are wrappers over the filter overloads; QueryFilter::approximateShapes
    // runs the old bodies for a game that needs the old answers while it moves.
    //
    // Raycast: the nearest collider along the ray. Triggers are skipped unless asked for,
    // because a bullet should not stop at a checkpoint volume. A ray that begins INSIDE a
    // solid hits it at distance 0 with the normal opposite the ray (QueryFilter::
    // hitFromInside = false skips it instead). Two hits at exactly the same distance go to
    // the collider gathered first. A hit at exactly maxDistance counts. A non-finite origin
    // or direction, a zero direction and a NaN or non-positive range return no hit; +infinity
    // is an unbounded ray. A collider whose placement is NaN or infinite, or whose size or radius is
    // negative, is never hit; neither is one so far away that its squared distance is not a float
    // (past about 1e19 units). Terrain is the surface of the grid at the largest axis scale, exactly
    // as before S3, whatever its (uneven) scale does to the world box of its matrix. A TRIANGLE MESH (HP11) is a surface: a ray hits either face, whatever
    // `doubleSided` says, the normal toward it, and it cannot slip between two triangles; approximateShapes changes nothing about it.
    static RayHit Raycast(entt::registry& registry, const glm::vec3& origin,
                          const glm::vec3& direction, float maxDistance = 1000.0f,
                          entt::entity ignore = entt::null,
                          bool includeTriggers = false,
                          // Which layers this ray can hit. Defaults to all, so
                          // every existing call behaves exactly as before.
                          uint32_t layerMask = 0xFFFFFFFFu);
    static RayHit Raycast(entt::registry& registry, const glm::vec3& origin,
                          const glm::vec3& direction, float maxDistance, const QueryFilter& filter);
    // The LITERAL entt::null as the fourth argument. EnTT's null_t converts to ANY type (its conversion operator is a
    // template with no constraint), so without this overload `Raycast(r, o, d, 100.0f, entt::null)` - five arguments, a
    // call that has always compiled - would be ambiguous between the entity and the filter. An entt::entity VALUE needs
    // nothing: it converts to the entity and to nothing else. (Same for the two below.)
    static RayHit Raycast(entt::registry& registry, const glm::vec3& origin,
                          const glm::vec3& direction, float maxDistance, entt::null_t);

    // Every collider overlapping a sphere. Appends, so a caller can accumulate
    // across several queries without clearing between them. In the solver's gather order,
    // once per entity. A radius of +infinity is every collider (as it was before S3); NaN, -infinity
    // and zero are none.
    static void OverlapSphere(entt::registry& registry, const glm::vec3& centre, float radius,
                              std::vector<entt::entity>& outEntities,
                              entt::entity ignore = entt::null,
                              bool includeTriggers = true,
                              uint32_t layerMask = 0xFFFFFFFFu);
    static void OverlapSphere(entt::registry& registry, const glm::vec3& centre, float radius,
                              std::vector<entt::entity>& outEntities, const QueryFilter& filter);
    static void OverlapSphere(entt::registry& registry, const glm::vec3& centre, float radius,
                              std::vector<entt::entity>& outEntities, entt::null_t);

    // Whether anything solid sits within `distance` below a point. The check
    // every character controller needs and nobody wants to write twice. The world ground plane
    // counts when the scene has one (PhysicsSettings::hasGroundPlane); no other query sees it. A foot the
    // solver left a few millimetres inside a SOLID is standing on it (the ray is asked with hitFromInside);
    // terrain has no inside, so a foot slightly under a heightfield's surface is not grounded by it, as
    // before S3.
    static bool IsGrounded(entt::registry& registry, const glm::vec3& footPosition,
                           float distance = 0.15f, entt::entity ignore = entt::null,
                           uint32_t layerMask = 0xFFFFFFFFu);
    static bool IsGrounded(entt::registry& registry, const glm::vec3& footPosition,
                           float distance, const QueryFilter& filter);
    static bool IsGrounded(entt::registry& registry, const glm::vec3& footPosition,
                           float distance, entt::null_t);

    // ---- What S3 adds ---------------------------------------------------------------------
    //
    // RaycastAll: every collider the ray meets, ONE hit per entity (its nearest entry; a
    // hull's nearest piece), APPENDED to `out` in ascending order of (distance, gather index)
    // - a strict total order, so the result is the same on every machine and library - and
    // cut to the nearest `maxHits` when that is non-zero. The gather index is the position in
    // the solver's own walk (boxes, capsules, spheres, hulls, terrain, tile maps, meshes, compounds; an entity with
    // several colliders once, as the solver gathers it), which is deterministic for a given
    // registry history and is not history-independent: two registries that reached the same
    // scene by different creation orders can order a TIE differently, unless the scene sets
    // PhysicsSettings::canonicalOrder (HS18), which walks each kind by stable id. Distances never are.
    // includeTriggers adds trigger volumes, flagged in RayHit::isTrigger; hitFromInside =
    // false drops an enclosing solid. With approximateShapes the shapes are the old ones and
    // the ordering and the one-hit-per-entity rule are these.
    static void RaycastAll(entt::registry& registry, const glm::vec3& origin,
                           const glm::vec3& direction, float maxDistance,
                           const QueryFilter& filter, std::vector<RayHit>& out,
                           size_t maxHits = 0);

    // The colliders a shape overlaps, in the solver's gather order and once per entity,
    // appended. Overlap is the narrowphase's own (the very functions the solver collides
    // each pair with, margin 0): a touch counts, as it does for the solver. OverlapShapeHits
    // adds the way out and how far, for the shape as the PROBE, for each collider found.
    // A shape with a non-finite member, a non-positive radius or a negative extent finds
    // nothing; a box probe's half extents are held to at least 1e-4 on every axis (a plate is
    // a thin box, and a hull cannot be asked about a box that is thinner).
    //
    // HOW EXACT. As exact as the narrowphase, and no more: a sphere probe is exact against every kind,
    // and the other pairs inherit the solver's own holes. CollideCapsuleObb and CollideCapsuleHull
    // (and so a capsule probe against a box or a hull, and a box probe against a capsule) miss about
    // one overlapping pair in a thousand on random placements - a capsule through a box at a shallow
    // angle, where its eight-step alternating projection has not converged - and the solver misses
    // the same contacts. A probe finds what the solver would collide with by shape, layer and mask
    // (not by S1's per-pair exceptions or joints, which no query reads); for a pair where the
    // narrowphase has no answer and the shapes truly overlap, it finds nothing. (A box probe against
    // a hull whose faces are exactly parallel to it, which the narrowphase answers with no contact
    // points, is found: the pair is asked the other way round.) A collider with a negative size is
    // no solid, to a probe as to a ray.
    static void OverlapShape(entt::registry& registry, const PhysicsShape& shape,
                             std::vector<entt::entity>& outEntities, const QueryFilter& filter);
    static void OverlapShapeHits(entt::registry& registry, const PhysicsShape& shape,
                                 std::vector<OverlapHit>& out, const QueryFilter& filter);

    // The colliders that contain a point (on the surface counts), in gather order, appended.
    // Terrain contains the points under its surface and within its thickness; a triangle mesh (HP11) contains none. A TILE MAP (S35) is the exception to "on the surface counts" along its cells' shared edges: a point
    // exactly on the line between two cells belongs to the cell on its RIGHT and BELOW, so the right face and the underside of a solid cell (and its bottom-right corner) are not in
    // it when the cell beside or below is empty (ARCHITECTURE.md 7q, limit 10).
    static void OverlapPoint(entt::registry& registry, const glm::vec3& point,
                             std::vector<entt::entity>& outEntities, const QueryFilter& filter);

    // ---- Shape casts (X1) -------------------------------------------------------------------
    //
    // Translate a sphere, a capsule or a box along `motion` and report the first thing it touches (ShapeCast) or everything it
    // touches along the way (ShapeCastAll): where in the motion (a fraction), where on the target, and which way the target faces.
    // It is conservative advancement over the narrowphase functions the solver collides each pair with, and over the solver's own
    // terrain model, so a cast and the solver agree about what TOUCHING is (below). A read: the registry, the state hash and every
    // transform are bit-for-bit as they were, and the same inputs give the same bits on every machine (+ - * / and sqrt only). That holds
    // over a terrain collider's grid too: a generated grid's heights are DetMath's sine and cosine (TerrainGenerator::SampleHeight, since S25 step 1;
    // they were the C library's, whose last place a cast then carried into its fraction, point and normal on a machine with another libm), and a grid
    // whose heights are given (a heightmap) agrees everywhere.
    //
    // WHAT IS SWEPT. Translation only: a shape does not turn along its motion. Targets are STATIC at their current pose, however fast
    // they are moving (a kinematic platform that moves later in the tick is not predicted) and a sleeping body is a target.
    // The world ground plane (PhysicsSettings::hasGroundPlane) is not a target, as for every other query. A collider with no solid
    // shape (a NaN placement, a negative size) is not there. QueryFilter's layerMask, ignore, includeTriggers and moverLayer apply
    // as to a ray; approximateShapes and hitFromInside do not (ShapeCastOptions::reportInitialOverlap is the second).
    //
    // WHAT IS A HIT. The shape's pose at the returned fraction is inside the target by at most the tolerance and apart by at most a few
    // times it (kShapeCastTolerance, scale-aware). A shape that starts within the solver's resting band (ShapeCastOptions::
    // initialOverlapDepth, default: the scene's band, kShapeCastSceneRestDepth, which RestingBand makes kShapeCastRestDepth at the default settings) is TOUCHING, not overlapping: moving into the surface hits at fraction 0, moving
    // along it or away does not hit it. A motion within kGrazingCos (1e-4) of the surface's tangent is sliding, not approaching. A shape that
    // starts deeper is reported at fraction 0 with startsOverlapping, its depth and the push-out normal (or skipped). A hit exactly
    // at the end of the motion counts (fraction 1). Zero, non-finite or sub-1e-8 motion, and a shape OverlapShape cannot ask about
    // (a non-finite number, a non-positive radius, a negative extent), find nothing; a box's half extents are held to at least 1e-4.
    //
    // WHAT IT INHERITS. Whether a shape STARTS overlapping a target is the solver's own question (the function OverlapShapeHits asks), and a hole of
    // the solver's narrowphase there (OverlapShape's header: a capsule against a box or a hull misses about one overlapping pair in a thousand, where
    // its eight-pass projection has not converged) is a hole of the cast's: a shape buried in such a pair is not reported as overlapping, and its motion is swept from
    // inside it (a motion into the target hits at fraction 0, one away from it finds nothing). How often, for a cast: the X1 review pass's independent oracle
    // (3000 random scenes, a capsule started deeper than 16 mm inside its target) found the solver's function not reporting it in 12 of 279 starts inside a box (8 as no
    // hit at all, 4 as a hit at fraction 0 whose depth the solver put within the band) and 4 of 267 inside a hull piece, and a box started inside a capsule in 1 of 247
    // (a hit at 0 with no flag); the other nine pairs (2138 starts) had none. The thousandth of OverlapShape's header is for a random placement, and a capsule that
    // starts DEEP in a box is likelier to be one. A capsule whose axis crosses a plate 1 cm to 1 m thick was found in every one of 9835. It is the solver's hole and is
    // left as it is: the exact test the sweep owns could answer it, and would make a cast disagree with OverlapShapeHits and with what the solver pushes apart.
    // The SWEEP itself does not inherit them: capsule against box, capsule
    // against hull and box against capsule use an exact segment-to-solid distance, because the solver's functions report too large a gap for a capsule lying along a
    // face (ARCHITECTURE.md 7l). A TRIANGLE MESH (HP11) is swept triangle by triangle under its path, seams filtered as the solver filters them; a one-sided
    // one is not met from behind, so a cast and the solver agree there too. TERRAIN is swept in the solver's model: a sphere by its centre, a capsule by its TWO END SPHERES (a capsule lying across a ridge
    // touching neither end is not hit), a box by its eight corners as points against the triangles AND the surface's vertices against the box (a box sliding
    // on terrain meets every grid vertex that enters its side); triangles count from their front side only; the slab under the surface (thickness) is NOT swept - a
    // shape that starts inside it is reported as overlapping, and one below the surface moving up passes through. CONCAVE LEVEL GEOMETRY is a
    // MeshColliderComponent (HP11): a ConvexHullColliderComponent is cast as the pieces the solver collides (the convex decomposition, at most eight),
    // which is the shape the solver stands on and not the mesh it was made from.
    // Cost: still a linear walk over every collider with a swept-bounds reject; no persistent broadphase.
    //
    // ShapeCast returns the nearest accepted hit; ShapeCastAll APPENDS every target the shape touches, ONE hit per entity (its
    // nearest; a hull's nearest piece), in ascending order of (fraction, gather index) - a strict total order, NaN last - cut to the nearest
    // `maxHits` when that is non-zero. `shape.centre` is where the shape starts. Not thread-safe (the placement and shape caches
    // live in the registry's context, as for the other queries), and not re-entrant: ShapeCastOptions::accept must not call a query.
    static ShapeCastHit ShapeCast(entt::registry& registry, const PhysicsShape& shape, const glm::vec3& motion,
                                  const QueryFilter& filter, const ShapeCastOptions& options);

    // The depth a cast with the default options calls resting for THIS scene (S2, step 0): the larger of kShapeCastRestDepth and twice the depth the
    // solver's settings (PhysicsSettings in the registry's context: slop, correction, stepHz and the gravity) settle a lone body at, which is
    // slop + ((1 - correction) / correction) |g| dt^2 with dt = 1 / stepHz. A registry with no settings, and every scene at the defaults, is
    // kShapeCastRestDepth to the bit. Sanitised as the solver does (a NaN is the default), the correction held to at least 0.05 (a correction of 0
    // never works a sunk body out, and its depth has no limit) and the result to at most 1 m. A read: it changes nothing.
    static float RestingBand(const entt::registry& registry);

    // The surface of an entity's collider (HP14, core/SurfaceId.hpp): its PhysicsMaterialComponent's `surface`, 0 without one. What the overlaps that answer with entities
    // alone (OverlapSphere, OverlapShape, OverlapPoint) are read with; every other query and every contact carries it already.
    static SurfaceId SurfaceOf(const entt::registry& registry, entt::entity entity);
    static ShapeCastHit ShapeCast(entt::registry& registry, const PhysicsShape& shape, const glm::vec3& motion,
                                  const QueryFilter& filter) {
        return ShapeCast(registry, shape, motion, filter, ShapeCastOptions{});
    }
    static void ShapeCastAll(entt::registry& registry, const PhysicsShape& shape, const glm::vec3& motion,
                             const QueryFilter& filter, const ShapeCastOptions& options,
                             std::vector<ShapeCastHit>& out, size_t maxHits = 0);

    // ---- Impulses and kinematic moves (S2) ----------------------------------------------------------
    //
    // The first way to push a body that is not a script's addForce (which divides by mass and feeds even a kinematic body a velocity nothing integrates, and is
    // left as it is). An impulse is a change of momentum, in kilogram metres per second: velocity += impulse / mass. All of them are refused (false, or 0) for an
    // entity that is not a live, switched-on entity with a transform and a RigidBodyComponent that is dynamic (not kinematic, mass above 0), and for an argument that
    // is not a finite number; a refusal changes nothing. The per-axis locks apply (a locked axis takes none), and a sleeping body is woken by the next Update through
    // the rule that already woke a body whose velocity was written from outside, with no new wake code.
    static bool AddImpulse(entt::registry& registry, entt::entity entity, const glm::vec3& impulse);

    // An impulse at a world point: the linear part of AddImpulse, and the spin inverseInertia * cross(point - centre, impulse), with the inverse inertia of the
    // body AS THE SOLVER WOULD HAVE IT AWAKE (a sleeping body's tensor is stored as zero while it sleeps, and the solver recomputes it on the step that wakes it, so
    // a sleeper's spin is what the woken body gets and not nothing), the angular lock mask, and `centre` the collider's world centre, which is where the solver's
    // arms start. A body with no collider has no inertia to turn it: the linear part only.
    static bool AddImpulseAtPoint(entt::registry& registry, entt::entity entity, const glm::vec3& impulse, const glm::vec3& worldPoint);

    // A change of angular momentum: spin += inverseInertia * impulse, the same tensor. A frozen or locked rotation takes none.
    static bool AddAngularImpulse(entt::registry& registry, entt::entity entity, const glm::vec3& impulse);

    // An impulse of `impulseAtCentre` along the direction from `centre` to each dynamic body whose collider overlaps the sphere (OverlapSphere's rules: the layer
    // mask, no triggers), scaled by 1 - falloff * (distance / radius): falloff 0 is the same push everywhere inside, 1 is none at the edge, and a value between
    // blends (held to 0..1). Distance is from `centre` to the body's collider centre; a body at the centre is pushed along +Y. Returns how many bodies were pushed.
    // Each is a plain AddImpulse (the centre of mass, no spin), so the order the bodies are visited in cannot matter. A radius or an impulse that is not a finite
    // number, or a radius that is not positive, pushes nothing.
    static int AddRadialImpulse(entt::registry& registry, const glm::vec3& centre, float radius, float impulseAtCentre, float falloff,
                                uint32_t layerMask = kQueryAllLayers);

    // THE WORLD INVERSE INERTIA the three calls above use, exposed so a test can hold it against the solver's: false for an entity with no collider or no body.
    // Computed from the same extents the solver's gather uses and the same functions, but as if the body were awake. `outCentre` is the collider's world centre. (Not const: a hull's decomposition is built on demand into the registry's cache.)
    static bool WorldInverseInertia(entt::registry& registry, entt::entity entity, glm::mat3& outInverseInertia, glm::vec3& outCentre);

    // Moves a KINEMATIC body to `worldTarget` and gives it the velocity that did it: velocity = (target - position) / dt, then position = target, for an
    // unparented body exactly the expression a game that moves its platforms by hand writes (Magic Portals' Mover: the same float arithmetic in the same order, and
    // `dt <= 0` writes the zero vector), so adopting it moves no bit. A parented body is moved by the world delta carried through its parent's matrix the way the solver
    // carries a velocity, and its velocity is the world one.
    //
    // `dt` IS THE TIME UNTIL THIS BODY'S NEXT MOVE, WHICH IS THE GAME TICK (EngineLayer::OnFixedUpdate's fixedDelta, a script's ctx->deltaTime), NOT THE PHYSICS STEP.
    // A tick runs N = lround(tick / step) solver steps of tick / N, and a rider on the body takes its velocity in every one of them and travels velocity x step x N =
    // velocity x tick, so a velocity of displacement / tick carries it by exactly the displacement. Passing the step at a 20 Hz tick (three steps) carries a rider three
    // times too far. Returns false, changing nothing, for an entity that is not kinematic or a target that is not a finite number; true otherwise.
    static bool MoveKinematic(entt::registry& registry, entt::entity entity, const glm::vec3& worldTarget, float dt);

    // The entities the solver will not pair `entity` with, which no query reads: the partners S1's IgnoreCollision named and the bodies a joint holds apart
    // (an enabled, unbroken joint whose collideConnected is false, to or from `entity`; a joint is ignored when either end is switched off, as the solver does).
    // APPENDED to `out`, sorted and without repeats. The character controller casts around them (core/CharacterController.cpp): the solver would let it through, and a
    // controller that stopped at a crate the game said to ignore would be the one thing in the scene that did not.
    static void CollectIgnoredPartners(const entt::registry& registry, entt::entity entity, std::vector<entt::entity>& out);
};

} // namespace Supersonic
