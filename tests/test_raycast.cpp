// Regression tests for viewport picking.
//
// Two independent bugs made selection unusable: the ray builder applied the
// OpenGL NDC convention on top of an already Y-flipped Vulkan projection, and
// the slab test never clamped the near parameter on the Z axis.

#include "TestHarness.hpp"
#include <cmath>

#include "core/Activation.hpp"
#include "core/Raycast.hpp"
#include "core/TransformSystem.hpp"

using namespace Supersonic;

static CameraComponent makeCamera() {
    CameraComponent cam;
    cam.fov = 45.0f;
    cam.aspect = 1.0f;
    cam.nearPlane = 0.1f;
    cam.farPlane = 100.0f;
    cam.position = glm::vec3(0.0f, 0.0f, 5.0f);
    cam.yaw = -90.0f;
    cam.pitch = 0.0f;
    cam.updateCameraVectors();
    return cam;
}

static void testRayCentreIsForward() {
    const CameraComponent cam = makeCamera();
    const Ray ray = Raycast::ScreenPointToRay({50.0f, 50.0f}, {100.0f, 100.0f}, cam);

    CHECK_NEAR(ray.direction.x, 0.0f);
    CHECK_NEAR(ray.direction.y, 0.0f);
    CHECK_MSG(ray.direction.z < 0.0f, "centre of viewport must look down -Z");
    CHECK_NEAR(glm::length(ray.direction), 1.0f);
}

static void testRayIsNotVerticallyMirrored() {
    const CameraComponent cam = makeCamera();

    // Screen Y grows downward, so the top of the viewport must produce a ray
    // aimed at world +Y. The old code negated this and mirrored every pick
    // about the horizontal centreline.
    const Ray top = Raycast::ScreenPointToRay({50.0f, 5.0f}, {100.0f, 100.0f}, cam);
    const Ray bottom = Raycast::ScreenPointToRay({50.0f, 95.0f}, {100.0f, 100.0f}, cam);

    CHECK_MSG(top.direction.y > 0.0f, "clicking near the top must aim upward (+Y)");
    CHECK_MSG(bottom.direction.y < 0.0f, "clicking near the bottom must aim downward (-Y)");
}

static void testRayHorizontalOrientation() {
    const CameraComponent cam = makeCamera();
    const Ray right = Raycast::ScreenPointToRay({95.0f, 50.0f}, {100.0f, 100.0f}, cam);
    const Ray left = Raycast::ScreenPointToRay({5.0f, 50.0f}, {100.0f, 100.0f}, cam);

    CHECK_MSG(right.direction.x > 0.0f, "clicking right of centre must aim toward +X");
    CHECK_MSG(left.direction.x < 0.0f, "clicking left of centre must aim toward -X");
}

static void testSlabEntryDistanceIsExact() {
    // A unit box centred at the origin, hit head-on from z = +5. The true entry
    // parameter is 4.5. Omitting the Z clamp left tNear at the X/Y slab value,
    // which for an axis-aligned ray is -infinity.
    const glm::vec3 boundsMin(-0.5f), boundsMax(0.5f);
    float tNear = 0.0f, tFar = 0.0f;

    const bool hit = Raycast::IntersectRayAABB(
        glm::vec3(0.0f, 0.0f, 5.0f), glm::vec3(0.0f, 0.0f, -1.0f),
        boundsMin, boundsMax, tNear, tFar);

    CHECK(hit);
    CHECK_NEAR(tNear, 4.5f);
    CHECK_NEAR(tFar, 5.5f);
}

static void testDepthSortOrderingIsCorrect() {
    // Two boxes along the same ray. The near one must report the smaller entry
    // distance, which is exactly what a missing clamp used to break.
    float nearT = 0.0f, nearFar = 0.0f, farT = 0.0f, farFar = 0.0f;

    const bool a = Raycast::IntersectRayAABB(
        glm::vec3(0.0f, 0.0f, 10.0f), glm::vec3(0.0f, 0.0f, -1.0f),
        glm::vec3(-0.5f, -0.5f, 1.5f), glm::vec3(0.5f, 0.5f, 2.5f), nearT, nearFar);

    const bool b = Raycast::IntersectRayAABB(
        glm::vec3(0.0f, 0.0f, 10.0f), glm::vec3(0.0f, 0.0f, -1.0f),
        glm::vec3(-0.5f, -0.5f, -2.5f), glm::vec3(0.5f, 0.5f, -1.5f), farT, farFar);

    CHECK(a);
    CHECK(b);
    CHECK_MSG(nearT < farT, "nearer box must have the smaller entry distance");
}

static void testRayOriginInsideBox() {
    // The camera sitting inside the X and Y slabs used to make the whole test
    // reject, so clicking an object dead ahead selected nothing.
    float tNear = 0.0f, tFar = 0.0f;
    const bool hit = Raycast::IntersectRayAABB(
        glm::vec3(0.0f), glm::vec3(0.0f, 0.0f, -1.0f),
        glm::vec3(-1.0f), glm::vec3(1.0f), tNear, tFar);

    CHECK(hit);
    CHECK_MSG(tNear < 0.0f, "origin inside the box means a negative entry parameter");
    CHECK_NEAR(tFar, 1.0f);
}

static void testParallelRayMisses() {
    // Parallel to the Z slab and outside it. Substituting a tiny epsilon
    // divisor instead produced a huge finite t and a bogus hit.
    float tNear = 0.0f, tFar = 0.0f;
    const bool hit = Raycast::IntersectRayAABB(
        glm::vec3(0.0f, 0.0f, 10.0f), glm::vec3(1.0f, 0.0f, 0.0f),
        glm::vec3(-0.5f), glm::vec3(0.5f), tNear, tFar);

    CHECK_MSG(!hit, "ray parallel to and outside a slab must miss");
}

static void testBoxBehindRayMisses() {
    float tNear = 0.0f, tFar = 0.0f;
    const bool hit = Raycast::IntersectRayAABB(
        glm::vec3(0.0f, 0.0f, 10.0f), glm::vec3(0.0f, 0.0f, 1.0f),
        glm::vec3(-0.5f), glm::vec3(0.5f), tNear, tFar);

    CHECK_MSG(!hit, "a box entirely behind the ray must not be picked");
}

static void testPickHonoursRotation() {
    entt::registry registry;

    const auto entity = registry.create();
    auto& transform = registry.emplace<TransformComponent>(entity);
    transform.position = glm::vec3(0.0f, 0.0f, 0.0f);
    transform.scale = glm::vec3(1.0f, 1.0f, 8.0f); // long along Z
    registry.emplace<RenderableComponent>(entity);

    // Aim at a point far along +X. Unrotated, the thin box does not reach it.
    const Ray ray{ glm::vec3(3.0f, 0.0f, 10.0f), glm::vec3(0.0f, 0.0f, -1.0f) };
    TransformSystem::UpdateWorldTransforms(registry);
    CHECK_MSG(Raycast::PickEntity(registry, ray) == entt::null,
              "unrotated thin box should not be under the ray");

    // Rotating 90 degrees about Y swings its long axis onto X, bringing it
    // under the ray. A world-space AABB built from position +/- scale ignores
    // rotation entirely and cannot distinguish these two cases.
    transform.rotation = glm::vec3(0.0f, glm::radians(90.0f), 0.0f);
    TransformSystem::UpdateWorldTransforms(registry);
    CHECK_MSG(Raycast::PickEntity(registry, ray) == entity,
              "rotated box should now be under the ray");
}

static void testPickUsesColliderSize() {
    entt::registry registry;

    const auto entity = registry.create();
    auto& transform = registry.emplace<TransformComponent>(entity);
    transform.position = glm::vec3(0.0f);
    registry.emplace<RenderableComponent>(entity);

    const Ray ray{ glm::vec3(2.0f, 0.0f, 10.0f), glm::vec3(0.0f, 0.0f, -1.0f) };
    TransformSystem::UpdateWorldTransforms(registry);
    CHECK(Raycast::PickEntity(registry, ray) == entt::null);

    // BoxColliderComponent::size used to be an editor control that affected
    // nothing at all.
    auto& box = registry.emplace<BoxColliderComponent>(entity);
    box.size = glm::vec3(6.0f, 1.0f, 1.0f);
    TransformSystem::UpdateWorldTransforms(registry);
    CHECK_MSG(Raycast::PickEntity(registry, ray) == entity,
              "widening the collider must widen the pick volume");
}

static void testPickFollowsParenting() {
    // Picking reads world matrices, so a child must be selectable where its
    // parent has moved it to, not at its local offset.
    entt::registry registry;

    const auto parent = registry.create();
    registry.emplace<TransformComponent>(parent, glm::vec3(6.0f, 0.0f, 0.0f));

    const auto child = registry.create();
    registry.emplace<TransformComponent>(child, glm::vec3(0.0f));
    registry.emplace<RenderableComponent>(child);
    registry.emplace<HierarchyComponent>(child, parent);

    TransformSystem::UpdateWorldTransforms(registry);

    const Ray atParent{ glm::vec3(6.0f, 0.0f, 10.0f), glm::vec3(0.0f, 0.0f, -1.0f) };
    const Ray atOrigin{ glm::vec3(0.0f, 0.0f, 10.0f), glm::vec3(0.0f, 0.0f, -1.0f) };

    CHECK_MSG(Raycast::PickEntity(registry, atParent) == child,
              "the child must be pickable where its parent placed it");
    CHECK_MSG(Raycast::PickEntity(registry, atOrigin) == entt::null,
              "and not at its local origin");
}

// --- orthographic ---------------------------------------------------------
//
// The engine was perspective-only, and the picking code encodes that: it
// unprojects a DIRECTION and hangs it off camera.position. Under an
// orthographic projection that is exactly inverted - the direction is constant
// and the origin varies - so running the perspective arithmetic on an
// orthographic camera resolves every pick as though it were taken from the
// centre of the screen. Invisible in the middle of the viewport, worse toward
// the edges.

static CameraComponent makeOrthoCamera() {
    CameraComponent cam = makeCamera();
    cam.projection = CameraComponent::Projection::Orthographic;
    cam.orthoHeight = 10.0f;
    cam.updateCameraVectors();
    return cam;
}

static void testOrthographicRaysAreParallel() {
    const CameraComponent cam = makeOrthoCamera();

    const Ray left = Raycast::ScreenPointToRay({10.0f, 50.0f}, {100.0f, 100.0f}, cam);
    const Ray right = Raycast::ScreenPointToRay({90.0f, 50.0f}, {100.0f, 100.0f}, cam);

    // The defining property. Two rays from opposite sides of the viewport point
    // exactly the same way.
    CHECK_NEAR(left.direction.x, right.direction.x);
    CHECK_NEAR(left.direction.y, right.direction.y);
    CHECK_NEAR(left.direction.z, right.direction.z);

    // And the origins differ, which is where the parallax went. The camera
    // looks down -Z with +X to its right, so the right-hand pixel starts
    // further along +X.
    CHECK_MSG(right.origin.x > left.origin.x + 1.0f,
              "an orthographic ray must start where the pixel is, not at the eye");
}

static void testPerspectiveRaysAreNotParallel() {
    // The control. Without it, the assertion above is satisfied by a picking
    // function that returns a constant direction for every camera.
    const CameraComponent cam = makeCamera();

    const Ray left = Raycast::ScreenPointToRay({10.0f, 50.0f}, {100.0f, 100.0f}, cam);
    const Ray right = Raycast::ScreenPointToRay({90.0f, 50.0f}, {100.0f, 100.0f}, cam);

    CHECK_MSG(std::fabs(left.direction.x - right.direction.x) > 0.1f,
              "perspective rays must still diverge, or the ortho branch caught everything");
    CHECK_NEAR(left.origin.x, right.origin.x);
}

static void testOrthographicSpanIsTheAuthoredHeight() {
    // orthoHeight is a promise about the world, so measure it in the world: the
    // vertical distance between the ray through the top edge and the one
    // through the bottom edge IS the authored height.
    CameraComponent cam = makeOrthoCamera();
    cam.orthoHeight = 7.0f;

    const Ray top = Raycast::ScreenPointToRay({50.0f, 0.0f}, {100.0f, 100.0f}, cam);
    const Ray bottom = Raycast::ScreenPointToRay({50.0f, 100.0f}, {100.0f, 100.0f}, cam);

    CHECK_NEAR(std::fabs(top.origin.y - bottom.origin.y), 7.0f);

    // Width follows from aspect rather than being authored separately, so a
    // wider window shows more world instead of stretching it.
    cam.aspect = 2.0f;
    const Ray left = Raycast::ScreenPointToRay({0.0f, 50.0f}, {100.0f, 100.0f}, cam);
    const Ray right = Raycast::ScreenPointToRay({100.0f, 50.0f}, {100.0f, 100.0f}, cam);
    CHECK_NEAR(std::fabs(right.origin.x - left.origin.x), 14.0f);
}

static void testPerspectiveProjectionIsUnchanged() {
    // The property that made this safe to land: a camera that never mentions
    // the new field builds exactly the matrix it always did.
    CameraComponent cam = makeCamera();
    const glm::mat4 built = cam.getProjectionMatrix();

    glm::mat4 expected = glm::perspective(glm::radians(cam.fov), cam.aspect, cam.nearPlane,
                                          cam.farPlane);
    expected[1][1] *= -1.0f;

    int differing = 0;
    for (int col = 0; col < 4; ++col) {
        for (int row = 0; row < 4; ++row) {
            if (built[col][row] != expected[col][row]) ++differing;
        }
    }
    CHECK_MSG(differing == 0, "the perspective matrix must not have moved by one bit");
}


// --- the collider's own place: its centre offset, capsules, and collider-only entities (card S22b) ---------------

static Ray downZAt(float x, float y = 0.0f) { return Ray{glm::vec3(x, y, 20.0f), glm::vec3(0.0f, 0.0f, -1.0f)}; }

static void testPickHonoursAColliderCentreOffset() {
    // A box collider tested at the entity's origin ignored `center`: a door whose collider sits on its hinge side was selectable where
    // the collider was NOT and not where it was.
    entt::registry registry;
    const auto entity = registry.create();
    registry.emplace<TransformComponent>(entity);
    registry.emplace<RenderableComponent>(entity);
    BoxColliderComponent& box = registry.emplace<BoxColliderComponent>(entity);
    box.size = glm::vec3(1.0f);
    box.center = glm::vec3(3.0f, 0.0f, 0.0f);
    TransformSystem::UpdateWorldTransforms(registry);

    CHECK_MSG(Raycast::PickEntity(registry, downZAt(3.0f)) == entity, "a ray at x = 3 picks the entity: the collider is there");
    CHECK_MSG(Raycast::PickEntity(registry, downZAt(0.0f)) == entt::null, "a ray at x = 0 does not: the collider is not");

    // The offset is in the entity's LOCAL space and goes through the whole world matrix: rotated a quarter turn about Z and scaled, the
    // collider swings to +Y and its centre stretches with the scale.
    registry.get<TransformComponent>(entity).rotation = glm::vec3(0.0f, 0.0f, glm::radians(90.0f));
    registry.get<TransformComponent>(entity).scale = glm::vec3(2.0f);
    TransformSystem::UpdateWorldTransforms(registry);
    CHECK_MSG(Raycast::PickEntity(registry, downZAt(0.0f, 6.0f)) == entity, "turned and doubled, the collider is at y = 6");
    CHECK_MSG(Raycast::PickEntity(registry, downZAt(6.0f, 0.0f)) == entt::null, "and no longer at x = 6");

    // A sphere collider's centre counts too.
    entt::registry spheres;
    const auto ball = spheres.create();
    spheres.emplace<TransformComponent>(ball);
    spheres.emplace<RenderableComponent>(ball);
    SphereColliderComponent& sphere = spheres.emplace<SphereColliderComponent>(ball);
    sphere.radius = 0.5f;
    sphere.center = glm::vec3(0.0f, -4.0f, 0.0f);
    TransformSystem::UpdateWorldTransforms(spheres);
    CHECK(Raycast::PickEntity(spheres, downZAt(0.0f, -4.0f)) == ball);
    CHECK(Raycast::PickEntity(spheres, downZAt(0.0f, 0.0f)) == entt::null);
}

static void testPickCoversCapsuleColliders() {
    // A capsule used to fall back to the mesh bounds (a unit cube for a quad), so a tall capsule could not be picked above the cube.
    entt::registry registry;
    const auto entity = registry.create();
    registry.emplace<TransformComponent>(entity);
    registry.emplace<RenderableComponent>(entity);
    CapsuleColliderComponent& capsule = registry.emplace<CapsuleColliderComponent>(entity);
    capsule.radius = 0.5f;
    capsule.height = 4.0f;
    capsule.center = glm::vec3(0.0f, 1.0f, 0.0f);
    TransformSystem::UpdateWorldTransforms(registry);

    CHECK_MSG(Raycast::PickEntity(registry, downZAt(0.0f, 2.8f)) == entity, "the capsule's top cap is pickable, 3 above the origin (centre 1, half height 2)");
    CHECK_MSG(Raycast::PickEntity(registry, downZAt(0.0f, -0.9f)) == entity, "and its bottom, which is 1 below it");
    CHECK_MSG(Raycast::PickEntity(registry, downZAt(0.0f, 3.6f)) == entt::null, "nothing above the cap");
    CHECK_MSG(Raycast::PickEntity(registry, downZAt(0.8f, 1.0f)) == entt::null, "and nothing beside it");

    // The solver's order: a capsule beats a sphere on the same entity, and a box beats both.
    registry.emplace<SphereColliderComponent>(entity).radius = 9.0f;
    CHECK_MSG(Raycast::PickEntity(registry, downZAt(5.0f, 0.0f)) == entt::null, "a sphere of 9 is shadowed by the capsule");
    registry.emplace<BoxColliderComponent>(entity).size = glm::vec3(0.5f);
    CHECK_MSG(Raycast::PickEntity(registry, downZAt(0.0f, 2.8f)) == entt::null, "and the capsule by a box");
}

static void testPickCanSeeAColliderOnlyTrigger() {
    entt::registry registry;
    const auto trigger = registry.create();
    registry.emplace<TransformComponent>(trigger, glm::vec3(2.0f, 0.0f, 0.0f));
    BoxColliderComponent& box = registry.emplace<BoxColliderComponent>(trigger);
    box.size = glm::vec3(2.0f);
    box.isTrigger = true;
    TransformSystem::UpdateWorldTransforms(registry);

    PickOptions withVolumes;
    withVolumes.includeColliderOnly = true;
    CHECK_MSG(Raycast::PickEntity(registry, downZAt(2.0f)) == entt::null, "an invisible trigger is not picked by default");
    CHECK_MSG(Raycast::PickEntity(registry, downZAt(2.0f), PickOptions{}) == entt::null, "nor with the options spelled out");
    CHECK_MSG(Raycast::PickEntity(registry, downZAt(2.0f), withVolumes) == trigger, "and is picked when volumes are asked for");
    CHECK_MSG(Raycast::PickEntity(registry, downZAt(4.5f), withVolumes) == entt::null, "but only where it is");

    // Rotated and non-uniformly scaled: the oriented box, not an axis-aligned one around it.
    registry.get<TransformComponent>(trigger).rotation = glm::vec3(0.0f, 0.0f, glm::radians(45.0f));
    registry.get<TransformComponent>(trigger).scale = glm::vec3(3.0f, 0.5f, 1.0f);
    TransformSystem::UpdateWorldTransforms(registry);
    // Local half sizes (3, 0.5): a long thin bar turned 45 degrees. A point 1.5 along its long axis from the centre is in it; the
    // same distance along world X is outside it (it is 1.06 from the bar's axis, past its half width of 0.5).
    const glm::vec3 along = glm::vec3(std::cos(glm::radians(45.0f)), std::sin(glm::radians(45.0f)), 0.0f) * 1.5f;
    CHECK(Raycast::PickEntity(registry, downZAt(2.0f + along.x, along.y), withVolumes) == trigger);
    CHECK(Raycast::PickEntity(registry, downZAt(2.0f + 1.5f, 0.0f), withVolumes) == entt::null);

    // A sphere and a capsule are tested as the shapes they are, not as the box around them: a ray through the corner of the bounding
    // box misses a sphere, and clips only the cap of a capsule.
    entt::registry shapes;
    const auto ball = shapes.create();
    shapes.emplace<TransformComponent>(ball);
    shapes.emplace<SphereColliderComponent>(ball).radius = 1.0f;
    const auto pill = shapes.create();
    shapes.emplace<TransformComponent>(pill, glm::vec3(10.0f, 0.0f, 0.0f));
    CapsuleColliderComponent& capsule = shapes.emplace<CapsuleColliderComponent>(pill);
    capsule.radius = 0.5f;
    capsule.height = 3.0f;
    TransformSystem::UpdateWorldTransforms(shapes);
    CHECK(Raycast::PickEntity(shapes, downZAt(0.0f, 0.0f), withVolumes) == ball);
    CHECK_MSG(Raycast::PickEntity(shapes, downZAt(0.9f, 0.9f), withVolumes) == entt::null, "the corner of a sphere's bounding box is not the sphere");
    CHECK(Raycast::PickEntity(shapes, downZAt(10.0f, 1.4f), withVolumes) == pill);
    CHECK_MSG(Raycast::PickEntity(shapes, downZAt(10.4f, 1.4f), withVolumes) == entt::null, "the corner of the capsule's box is not the capsule");
    CHECK(Raycast::PickEntity(shapes, downZAt(10.4f, 0.0f), withVolumes) == pill);

    // A sphere under a non-uniform scale is the sphere the solver collides as: the longest column's radius, round.
    shapes.get<TransformComponent>(ball).scale = glm::vec3(1.0f, 3.0f, 2.0f);
    TransformSystem::UpdateWorldTransforms(shapes);
    CHECK_MSG(Raycast::PickEntity(shapes, downZAt(0.0f, 2.9f), withVolumes) == ball, "radius 1 under scale (1, 3, 2) is 3 across every axis");
    CHECK_MSG(Raycast::PickEntity(shapes, downZAt(2.9f, 0.0f), withVolumes) == ball, "and so reaches 3 along X, past the 1 the entity's own X scale gives");
}

// "Selected only" (card S22a) shows one selection's colliders: an invisible volume outside it is not on screen, so a click does not reach it.
static void testColliderOnlyCanBeKeptToOneEntityAndWhatIsUnderIt() {
    entt::registry registry;
    const auto volume = [&](float x) {
        const auto entity = registry.create();
        registry.emplace<TransformComponent>(entity, glm::vec3(x, 0.0f, 0.0f));
        registry.emplace<BoxColliderComponent>(entity).size = glm::vec3(2.0f);
        return entity;
    };
    const auto parent = volume(0.0f);
    const auto child = volume(5.0f);
    registry.emplace<HierarchyComponent>(child).parent = parent;
    const auto other = volume(10.0f);
    TransformSystem::UpdateWorldTransforms(registry);

    PickOptions within;
    within.includeColliderOnly = true;
    within.colliderOnlyWithin = parent;
    CHECK_MSG(Raycast::PickEntity(registry, downZAt(0.0f), within) == parent, "the entity itself");
    CHECK_MSG(Raycast::PickEntity(registry, downZAt(5.0f), within) == child, "and what is under it");
    CHECK_MSG(Raycast::PickEntity(registry, downZAt(10.0f), within) == entt::null, "and nothing else");
    within.colliderOnlyWithin = entt::null;
    CHECK_MSG(Raycast::PickEntity(registry, downZAt(10.0f), within) == other, "no restriction: every volume, as before");
}

static void testColliderOnlyCompetesByDistanceAndSkipsWhatIsSwitchedOff() {
    entt::registry registry;
    // A visible crate at z = -5 and an invisible trigger in front of it, at z = 5, on the same line of sight.
    const auto crate = registry.create();
    registry.emplace<TransformComponent>(crate, glm::vec3(0.0f, 0.0f, -5.0f));
    registry.emplace<RenderableComponent>(crate);
    const auto trigger = registry.create();
    registry.emplace<TransformComponent>(trigger, glm::vec3(0.0f, 0.0f, 5.0f));
    registry.emplace<BoxColliderComponent>(trigger).size = glm::vec3(2.0f);
    TransformSystem::UpdateWorldTransforms(registry);

    PickOptions withVolumes;
    withVolumes.includeColliderOnly = true;
    CHECK_MSG(Raycast::PickEntity(registry, downZAt(0.0f)) == crate, "without volumes the crate is what is under the ray");
    CHECK_MSG(Raycast::PickEntity(registry, downZAt(0.0f), withVolumes) == trigger, "with volumes the nearer one is");
    registry.get<TransformComponent>(trigger).position.z = -9.0f;
    TransformSystem::UpdateWorldTransforms(registry);
    CHECK_MSG(Raycast::PickEntity(registry, downZAt(0.0f), withVolumes) == crate, "and the crate when it is the nearer");

    // Switched off (card S5), the volume is not in the world and is not picked: neither itself nor under an inactive parent.
    registry.get<TransformComponent>(trigger).position.z = 5.0f;
    TransformSystem::UpdateWorldTransforms(registry);
    CHECK(Raycast::PickEntity(registry, downZAt(0.0f), withVolumes) == trigger);
    Activation::SetActive(registry, trigger, false);
    CHECK_MSG(Raycast::PickEntity(registry, downZAt(0.0f), withVolumes) == crate, "a switched-off trigger is not picked");
    Activation::SetActive(registry, trigger, true);

    const auto holder = registry.create();
    registry.emplace<TransformComponent>(holder);
    registry.emplace<HierarchyComponent>(trigger).parent = holder;
    TransformSystem::UpdateWorldTransforms(registry);
    CHECK(Raycast::PickEntity(registry, downZAt(0.0f), withVolumes) == trigger);
    Activation::SetActive(registry, holder, false);
    CHECK_MSG(Raycast::PickEntity(registry, downZAt(0.0f), withVolumes) == crate, "nor one whose parent is switched off");

    // An entity with a renderable that is hidden is not picked as collider-only (it is not collider-only), and an entity with no world
    // transform has nothing to be picked at.
    entt::registry hidden;
    const auto ghost = hidden.create();
    hidden.emplace<TransformComponent>(ghost);
    hidden.emplace<RenderableComponent>(ghost).isVisible = false;
    hidden.emplace<BoxColliderComponent>(ghost);
    TransformSystem::UpdateWorldTransforms(hidden);
    CHECK_MSG(Raycast::PickEntity(hidden, downZAt(0.0f), withVolumes) == entt::null, "an invisible renderable is not made pickable by its collider");
    const auto bare = hidden.create();
    hidden.emplace<BoxColliderComponent>(bare);
    CHECK(Raycast::PickEntity(hidden, downZAt(0.0f), withVolumes) == entt::null);
}

static void testTheNearestEntryWinsWhenOneVolumeContainsAnother() {
    // A big trigger with a small crate inside it, on one line of sight: the ray enters the big volume first, so it is what is under the
    // cursor; by the far surface the crate would win (it is left first). The distance is where the ray ENTERS, as for a drawable.
    entt::registry registry;
    const auto zone = registry.create();
    registry.emplace<TransformComponent>(zone);
    registry.emplace<BoxColliderComponent>(zone).size = glm::vec3(10.0f);
    const auto crate = registry.create();
    registry.emplace<TransformComponent>(crate);
    registry.emplace<RenderableComponent>(crate);
    TransformSystem::UpdateWorldTransforms(registry);
    PickOptions withVolumes;
    withVolumes.includeColliderOnly = true;
    CHECK_MSG(Raycast::PickEntity(registry, downZAt(0.0f), withVolumes) == zone, "entered first: the big volume");
    // From inside the volume, the first surface AHEAD is what counts: the crate's, 2.5 ahead, against the volume's exit, 8 ahead.
    const Ray inside{glm::vec3(0.0f, 0.0f, 3.0f), glm::vec3(0.0f, 0.0f, -1.0f)};
    CHECK_MSG(Raycast::PickEntity(registry, inside, withVolumes) == crate, "from inside the volume the first surface ahead is the crate's");
}

static float markSdfCapsule(const glm::vec3& p, const glm::vec3& a, const glm::vec3& b, float radius) {
    const glm::vec3 ab = b - a;
    const float len2 = glm::dot(ab, ab);
    const float t = len2 > 0.0f ? glm::clamp(glm::dot(p - a, ab) / len2, 0.0f, 1.0f) : 0.0f;
    return glm::length(p - (a + ab * t)) - radius;
}

static void testRaySphereAndCapsuleAreExact() {
    float tNear = 0.0f;
    float tFar = 0.0f;
    // Head on at a sphere of radius 1 at the origin, from 5 away.
    CHECK(Raycast::IntersectRaySphere(glm::vec3(0.0f, 0.0f, 5.0f), glm::vec3(0.0f, 0.0f, -1.0f), glm::vec3(0.0f), 1.0f, tNear, tFar));
    CHECK_NEAR(tNear, 4.0f);
    CHECK_NEAR(tFar, 6.0f);
    // The parameters scale with the direction's length.
    CHECK(Raycast::IntersectRaySphere(glm::vec3(0.0f, 0.0f, 5.0f), glm::vec3(0.0f, 0.0f, -2.0f), glm::vec3(0.0f), 1.0f, tNear, tFar));
    CHECK_NEAR(tNear, 2.0f);
    CHECK_NEAR(tFar, 3.0f);
    // From inside: a negative entry, the exit ahead.
    CHECK(Raycast::IntersectRaySphere(glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.0f), 2.0f, tNear, tFar));
    CHECK_NEAR(tNear, -2.0f);
    CHECK_NEAR(tFar, 2.0f);
    CHECK_MSG(!Raycast::IntersectRaySphere(glm::vec3(0.0f, 3.0f, 5.0f), glm::vec3(0.0f, 0.0f, -1.0f), glm::vec3(0.0f), 1.0f, tNear, tFar), "a miss");
    CHECK_MSG(!Raycast::IntersectRaySphere(glm::vec3(0.0f, 0.0f, 5.0f), glm::vec3(0.0f, 0.0f, 1.0f), glm::vec3(0.0f), 1.0f, tNear, tFar), "a sphere behind the ray");
    CHECK_MSG(!Raycast::IntersectRaySphere(glm::vec3(0.0f, 0.0f, 5.0f), glm::vec3(0.0f), glm::vec3(0.0f), 1.0f, tNear, tFar), "a ray with no direction");

    // A capsule from (0,-1,0) to (0,1,0), radius 0.5: side, cap, end on, from inside, a miss.
    const glm::vec3 a(0.0f, -1.0f, 0.0f);
    const glm::vec3 b(0.0f, 1.0f, 0.0f);
    CHECK(Raycast::IntersectRayCapsule(glm::vec3(0.0f, 0.0f, 5.0f), glm::vec3(0.0f, 0.0f, -1.0f), a, b, 0.5f, tNear, tFar));
    CHECK_NEAR(tNear, 4.5f);
    CHECK_NEAR(tFar, 5.5f);
    CHECK(Raycast::IntersectRayCapsule(glm::vec3(0.0f, 5.0f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f), a, b, 0.5f, tNear, tFar));
    CHECK_NEAR(tNear, 3.5f);
    CHECK_NEAR(tFar, 6.5f);
    // Through the top cap's shoulder: at y = 1.3 the cap's circle has half width sqrt(0.25 - 0.09) = 0.4.
    CHECK(Raycast::IntersectRayCapsule(glm::vec3(0.0f, 1.3f, 5.0f), glm::vec3(0.0f, 0.0f, -1.0f), a, b, 0.5f, tNear, tFar));
    CHECK_NEAR(tNear, 4.6f);
    CHECK_MSG(!Raycast::IntersectRayCapsule(glm::vec3(0.0f, 1.6f, 5.0f), glm::vec3(0.0f, 0.0f, -1.0f), a, b, 0.5f, tNear, tFar), "past the cap");
    CHECK(Raycast::IntersectRayCapsule(glm::vec3(0.0f), glm::vec3(1.0f, 0.0f, 0.0f), a, b, 0.5f, tNear, tFar));
    CHECK_NEAR(tNear, -0.5f);
    CHECK_NEAR(tFar, 0.5f);
    // A ray across the capsule's axis and BEYOND its end passes through the infinite cylinder the side belongs to and not through the capsule:
    // at y = 3 the ball on the top (up to 1.5) is far below. From inside that cylinder's radius, so that the cylinder's roots straddle the origin.
    CHECK_MSG(!Raycast::IntersectRayCapsule(glm::vec3(0.2f, 3.0f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f), a, b, 0.5f, tNear, tFar), "across the axis, past the end: a miss");
    CHECK_MSG(!Raycast::IntersectRayCapsule(glm::vec3(0.2f, -3.0f, 0.0f), glm::vec3(-1.0f, 0.0f, 0.0f), a, b, 0.5f, tNear, tFar), "and past the other end");
    CHECK_MSG(Raycast::IntersectRayCapsule(glm::vec3(0.2f, 0.5f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f), a, b, 0.5f, tNear, tFar), "while the same ray between the ends is a hit");
    // A capsule of no length is a sphere.
    CHECK(Raycast::IntersectRayCapsule(glm::vec3(0.0f, 0.0f, 5.0f), glm::vec3(0.0f, 0.0f, -1.0f), glm::vec3(0.0f), glm::vec3(0.0f), 1.0f, tNear, tFar));
    CHECK_NEAR(tNear, 4.0f);
    // Along the axis, off the axis, parallel to it: no divide by zero.
    CHECK(Raycast::IntersectRayCapsule(glm::vec3(0.2f, -5.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f), a, b, 0.5f, tNear, tFar));
    CHECK_NEAR(tFar, 5.0f + 1.0f + std::sqrt(0.25f - 0.04f));
    CHECK(!Raycast::IntersectRayCapsule(glm::vec3(0.7f, -5.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f), a, b, 0.5f, tNear, tFar));

    // The analytic answer against a march along the ray, for rays from all around: the first and last t at which the signed distance to
    // the capsule is not positive. The march's step bounds the difference.
    unsigned state = 7u;
    const auto random = [&state](float low, float high) {
        state = state * 1664525u + 1013904223u;
        return low + (high - low) * (static_cast<float>((state >> 8) & 0xFFFFFFu) / 16777216.0f);
    };
    // Each draw in its own statement, in order: C++ leaves the order of a call's arguments unspecified (GCC right to left, Clang left to right), so
    // a vec3 built from three calls would be a different stream on each compiler.
    const auto random3 = [&random](float lowX, float highX, float lowY, float highY, float lowZ, float highZ) {
        const float x = random(lowX, highX);
        const float y = random(lowY, highY);
        const float z = random(lowZ, highZ);
        return glm::vec3(x, y, z);
    };
    int hits = 0;
    int misses = 0;
    for (int i = 0; i < 300; ++i) {
        const glm::vec3 p = random3(-1.0f, 1.0f, -2.0f, 2.0f, -1.0f, 1.0f);
        const glm::vec3 q = random3(-1.0f, 1.0f, -2.0f, 2.0f, -1.0f, 1.0f);
        const float radius = random(0.2f, 0.8f);
        const glm::vec3 origin = random3(-4.0f, 4.0f, -4.0f, 4.0f, -4.0f, 4.0f);
        // Aimed at a point near the capsule, so that about half of the rays meet it and the other half graze or miss.
        const glm::vec3 aim = (p + q) * 0.5f + random3(-1.0f, 1.0f, -1.0f, 1.0f, -1.0f, 1.0f);
        const glm::vec3 direction = glm::normalize(aim - origin);
        float first = 1e30f;
        float last = -1e30f;
        const float step = 0.002f;
        for (float t = -12.0f; t <= 12.0f; t += step) {
            if (markSdfCapsule(origin + direction * t, p, q, radius) <= 0.0f) {
                first = std::min(first, t);
                last = std::max(last, t);
            }
        }
        float enter = 0.0f;
        float leave = 0.0f;
        const bool hit = Raycast::IntersectRayCapsule(origin, direction, p, q, radius, enter, leave);
        const bool marched = last >= first && last >= 0.0f;
        CHECK_MSG(hit == marched, "the analytic test and the march agree on whether the ray meets the capsule");
        if (hit && marched) {
            ++hits;
            CHECK_MSG(std::fabs(enter - first) < 0.02f && std::fabs(leave - last) < 0.02f,
                      "and where: entry " + std::to_string(enter) + " against " + std::to_string(first) + ", exit " + std::to_string(leave) +
                          " against " + std::to_string(last));
        } else {
            ++misses;
        }
    }
    CHECK_MSG(hits > 30 && misses > 30, "the random rays both hit and miss: " + std::to_string(hits) + " and " + std::to_string(misses));
}

static void runTests() {
    testRayCentreIsForward();
    testRayIsNotVerticallyMirrored();
    testRayHorizontalOrientation();
    testSlabEntryDistanceIsExact();
    testDepthSortOrderingIsCorrect();
    testRayOriginInsideBox();
    testParallelRayMisses();
    testBoxBehindRayMisses();
    testPickHonoursRotation();
    testPickUsesColliderSize();
    testPickFollowsParenting();
    testOrthographicRaysAreParallel();
    testPerspectiveRaysAreNotParallel();
    testOrthographicSpanIsTheAuthoredHeight();
    testPerspectiveProjectionIsUnchanged();
    testPickHonoursAColliderCentreOffset();
    testPickCoversCapsuleColliders();
    testPickCanSeeAColliderOnlyTrigger();
    testColliderOnlyCanBeKeptToOneEntityAndWhatIsUnderIt();
    testColliderOnlyCompetesByDistanceAndSkipsWhatIsSwitchedOff();
    testTheNearestEntryWinsWhenOneVolumeContainsAnother();
    testRaySphereAndCapsuleAreExact();
}

TEST_MAIN("test_raycast", 530)
