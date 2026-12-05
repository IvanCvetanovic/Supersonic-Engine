#pragma once

#include <cstdint>
#include <vector>

#include <entt/entt.hpp>
#include <glm/glm.hpp>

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
    // absorb every shot it fires.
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
    // mover itself: the filter for "what would this body run into". A mover with no collider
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
    // are not a PhysicsShape) or with no transform.
    static bool OfEntity(const entt::registry& registry, entt::entity entity, PhysicsShape& out);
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
    };

    // Advances one fixed step. outContacts, when given, is cleared and filled
    // with this step's overlaps - the editor uses it to show that collision is
    // actually happening rather than requiring you to infer it from motion.
    static void Update(entt::registry& registry, float deltaTime,
                       std::vector<Contact>* outContacts = nullptr);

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
    // as before S3, whatever its (uneven) scale does to the world box of its matrix.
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
    // the solver's own walk (boxes, capsules, spheres, hulls, then terrain; an entity with
    // several colliders once, as the solver gathers it), which is deterministic for a given
    // registry history and is not history-independent: two registries that reached the same
    // scene by different creation orders can order a TIE differently. Distances never are.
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
    // the same contacts. A probe finds what the solver would collide with; for a pair where the
    // narrowphase has no answer and the shapes truly overlap, it finds nothing. (A box probe against
    // a hull whose faces are exactly parallel to it, which the narrowphase answers with no contact
    // points, is found: the pair is asked the other way round.) A collider with a negative size is
    // no solid, to a probe as to a ray.
    static void OverlapShape(entt::registry& registry, const PhysicsShape& shape,
                             std::vector<entt::entity>& outEntities, const QueryFilter& filter);
    static void OverlapShapeHits(entt::registry& registry, const PhysicsShape& shape,
                                 std::vector<OverlapHit>& out, const QueryFilter& filter);

    // The colliders that contain a point (on the surface counts), in gather order, appended.
    // Terrain contains the points under its surface and within its thickness.
    static void OverlapPoint(entt::registry& registry, const glm::vec3& point,
                             std::vector<entt::entity>& outEntities, const QueryFilter& filter);
};

} // namespace Supersonic
