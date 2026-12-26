// Regression tests for the fly camera that runs in Play.
//
// What made these possible: CameraSystem used to poll glfwGetKey directly, so
// it could not be called at all without a real window - and it was therefore
// the one system with no coverage, while being the one that reaches into a
// shipped game. A packaged game goes straight into Play and this system runs in
// Play, so the editor's fly controls were bolted to exactly the keys the
// default bindings give a player: MoveX is D/A, MoveY is W/S, Jump is Space,
// Sprint is Left Shift. Pressing W walked the character forward and flew the
// view through the wall behind it, and nothing could turn the second one off.
//
// Everything here drives Input's snapshot, which is the same thing the polling
// layer fills from glfwGetKey earlier in the frame.

#include "TestHarness.hpp"

#include "core/Activation.hpp"
#include "core/AssetRefs.hpp"
#include "core/CameraSystem.hpp"
#include "core/Components.hpp"
#include "core/EntityIds.hpp"
#include "core/Input.hpp"
#include "core/PrefabSerializer.hpp"
#include "core/Raycast.hpp"
#include "core/SceneSerializer.hpp"
#include "core/TransformSystem.hpp"
#include "core/WorldShapes.hpp"
#include "editor/EditHistory.hpp"
#include "editor/EditorCamera.hpp"
#include "editor/PlacementCommands.hpp"
#include "editor/PlacementMath.hpp"
#include "renderer/SceneDepth.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <set>
#include <fstream>
#include <string>
#include <vector>

using namespace Supersonic;

namespace {

void frame(const RawInputState& state) { Input::Update(state); }

// Bindings AND devices AND the look latch.
//
// s_looking is a file-static that outlives a registry, so a case that leaves a
// right-drag in progress would hand it to the next one. Two released frames put
// it back through the only door there is.
void reset() {
    Input::ClearBindings();
    Input::SetCursorMode(CursorMode::Normal);
    Input::SuppressCursorCapture(false);
    Input::SetWindowFocused(true);
    Input::SetTextCaptureActive(false);

    frame(RawInputState{});
    frame(RawInputState{});

    // Two updates with no button held, which is what ends a latched look.
    entt::registry scratch;
    CameraSystem::Update(scratch, 0.0f);
    CameraSystem::Update(scratch, 0.0f);
}

RawInputState withKey(int key) {
    RawInputState state{};
    state.keys[key] = true;
    return state;
}

entt::entity addCamera(entt::registry& registry, bool flyControls = true) {
    const auto entity = registry.create();
    auto& camera = registry.emplace<CameraComponent>(entity);
    camera.isPrimary = true;
    camera.flyControlsEnabled = flyControls;
    camera.position = glm::vec3(0.0f);
    camera.updateCameraVectors();
    return entity;
}

// A mouse that has moved, which takes two frames: Input rebases the delta on
// the frame the cursor mode changes, so a one-frame test reads a delta of zero
// and passes for the wrong reason.
void moveMouseTo(const glm::vec2& first, const glm::vec2& second) {
    RawInputState a{};
    a.mousePosition = first;
    frame(a);

    RawInputState b{};
    b.mousePosition = second;
    frame(b);
}

} // namespace

static void testACameraAimedAtNothingStillHasAView() {
    // A scene can say "Pitch": 1e999, which parses to infinity, and a script can write
    // NaN. sin and cos of either are NaN, so front, right and up all were - a NaN view
    // matrix, which is a black screen with nothing in the log. (Pitch of +-90 does
    // NOT do this in float arithmetic: cos(radians(90)) is about -4e-8, not zero, and
    // the vectors stay finite. Only a non-number does.)
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    for (const float bad : {nan, inf, -inf}) {
        CameraComponent camera;
        camera.pitch = bad;
        camera.yaw = bad;
        camera.updateCameraVectors();
        const glm::vec3 all[] = {camera.front, camera.right, camera.up};
        for (const glm::vec3& v : all) {
            CHECK_MSG(std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z),
                      "front, right and up are real vectors even when the angles are not numbers");
        }
    }

    // And a camera that is fine is exactly what it was.
    CameraComponent ordinary;
    ordinary.yaw = -90.0f;
    ordinary.pitch = 0.0f;
    ordinary.updateCameraVectors();
    CHECK_NEAR(ordinary.front.z, -1.0f);
    CHECK_NEAR(ordinary.up.y, 1.0f);
}

static void testWasdFliesTheCameraByDefault() {
    // The behaviour every existing scene has and must keep. Also the control
    // for the case below - without it, a test that asserts a disabled camera
    // does not move would pass with the flag unimplemented, because a camera
    // nobody pushed does not move either.
    reset();
    entt::registry registry;
    const auto entity = addCamera(registry);

    frame(withKey(Key::W));
    CameraSystem::Update(registry, 1.0f);

    const auto& camera = registry.get<CameraComponent>(entity);
    CHECK_MSG(std::fabs(camera.position.z) > 0.1f,
              "W must fly the camera forward when fly controls are on");
}

static void testTheSameKeyLeavesADisabledCameraExactlyWhereItWas() {
    // THE HEADLINE CLAIM, and it is written as a pair on purpose: the same
    // injected keystroke, the same one call, and the only difference between
    // the two cameras is the field. Asserted as bit equality rather than a
    // tolerance, because "did not move" is not a question about how far.
    reset();
    entt::registry registry;
    const auto flying = addCamera(registry, true);
    const glm::vec3 before = registry.get<CameraComponent>(flying).position;

    frame(withKey(Key::W));
    CameraSystem::Update(registry, 1.0f);
    const glm::vec3 moved = registry.get<CameraComponent>(flying).position;
    CHECK_MSG(moved != before, "the control camera moved");

    reset();
    entt::registry still;
    const auto welded = addCamera(still, false);
    const glm::vec3 start = still.get<CameraComponent>(welded).position;

    frame(withKey(Key::W));
    CameraSystem::Update(still, 1.0f);

    CHECK_MSG(still.get<CameraComponent>(welded).position == start,
              "the same key must not move a camera whose fly controls are off");
}

static void testACameraWithFlyControlsOffIsNotTurnedByTheMouse() {
    // The half a movement-only gate would silently pass. A game that has turned
    // the flycam off and can still have its view spun by a right-drag has not
    // turned it off.
    reset();
    Input::SetCursorMode(CursorMode::Locked);   // a locked pointer IS the look

    entt::registry registry;
    const auto entity = addCamera(registry, false);
    const float yaw = registry.get<CameraComponent>(entity).yaw;
    const float pitch = registry.get<CameraComponent>(entity).pitch;

    moveMouseTo(glm::vec2(100.0f, 100.0f), glm::vec2(400.0f, 300.0f));
    CameraSystem::Update(registry, 1.0f);

    const auto& camera = registry.get<CameraComponent>(entity);
    CHECK_MSG(camera.yaw == yaw, "a disabled camera does not yaw");
    CHECK_MSG(camera.pitch == pitch, "nor pitch");

    Input::SetCursorMode(CursorMode::Normal);
}

static void testAMouseThatTurnsAnEnabledCameraIsTheSameMouse() {
    // The control for the case above, for the same reason the keyboard has one.
    reset();
    Input::SetCursorMode(CursorMode::Locked);

    entt::registry registry;
    const auto entity = addCamera(registry, true);
    const float yaw = registry.get<CameraComponent>(entity).yaw;

    moveMouseTo(glm::vec2(100.0f, 100.0f), glm::vec2(400.0f, 300.0f));
    CameraSystem::Update(registry, 1.0f);

    CHECK_MSG(registry.get<CameraComponent>(entity).yaw != yaw,
              "the identical mouse movement turns a camera that allows it");

    Input::SetCursorMode(CursorMode::Normal);
}

static void testAFocusedTextFieldStillStopsTheFlyCamera() {
    // The veto the caller passes, which the switch from GLFW to Input must not
    // be taken to have made redundant. Input's RAW key queries are deliberately
    // ungated - only actions and axes fall silent while a name is being typed -
    // so this camera still has to be told.
    reset();
    entt::registry registry;
    const auto entity = addCamera(registry);
    const glm::vec3 start = registry.get<CameraComponent>(entity).position;

    frame(withKey(Key::W));
    CameraSystem::Update(registry, 1.0f, /*allowKeyboard=*/false);

    CHECK_MSG(registry.get<CameraComponent>(entity).position == start,
              "a camera whose keyboard is vetoed does not move");
}

static void testOnlyThePrimaryCameraFlies() {
    // Driving every CameraComponent in lockstep broke as soon as a scene had
    // two, and the gate must not have reintroduced a second entry point that
    // forgets it.
    reset();
    entt::registry registry;

    const auto primary = addCamera(registry, true);
    const auto secondary = registry.create();
    auto& other = registry.emplace<CameraComponent>(secondary);
    other.isPrimary = false;
    other.flyControlsEnabled = true;
    other.position = glm::vec3(0.0f);
    other.updateCameraVectors();
    const glm::vec3 secondaryStart = other.position;

    frame(withKey(Key::W));
    CameraSystem::Update(registry, 1.0f);

    CHECK_MSG(registry.get<CameraComponent>(primary).position != glm::vec3(0.0f),
              "the primary camera flew");
    CHECK_MSG(registry.get<CameraComponent>(secondary).position == secondaryStart,
              "and the other one stayed where it was");
}

static void testASceneWrittenBeforeTheFlagExistedStillFlies() {
    // The compatibility claim, and the one a careless AsBool(false) breaks: it
    // would turn every camera in every existing scene to stone with no error
    // message anywhere. Built by serialising a real camera and deleting the
    // line, rather than by typing JSON from memory - a hand-guessed shape that
    // failed to parse would make this pass through the fallback path without
    // testing anything.
    entt::registry authored;
    addCamera(authored, true);
    std::string text = SceneSerializer::SerializeToString(authored);

    const std::string key = "\"FlyControls\"";
    const size_t at = text.find(key);
    CHECK_MSG(at != std::string::npos, "the field is written at all");
    if (at == std::string::npos) return;

    const size_t lineStart = text.rfind('\n', at) + 1;
    const size_t lineEnd = text.find('\n', at);
    text.erase(lineStart, lineEnd - lineStart + 1);
    CHECK_MSG(text.find(key) == std::string::npos, "and the line is gone from the copy");

    entt::registry loaded;
    const SerializationResult result = SceneSerializer::DeserializeFromString(loaded, text);
    CHECK_MSG(result.ok, "a scene without the field must still parse: " + result.message);

    bool sawCamera = false;
    for (auto [entity, camera] : loaded.view<CameraComponent>().each()) {
        sawCamera = true;
        CHECK_MSG(camera.flyControlsEnabled,
                  "a scene authored before the flag existed keeps its fly camera");
    }
    CHECK_MSG(sawCamera, "the scene really did carry a camera");
}

static void testTheFlagSurvivesBeingSavedAndLoaded() {
    // The other direction: a game turns it off, and the answer has to be in the
    // file. This is what makes the inspector checkbox the shipped switch rather
    // than an editor session's opinion.
    entt::registry authored;
    addCamera(authored, false);

    entt::registry loaded;
    const SerializationResult result = SceneSerializer::DeserializeFromString(
        loaded, SceneSerializer::SerializeToString(authored));
    CHECK_MSG(result.ok, result.message);

    for (auto [entity, camera] : loaded.view<CameraComponent>().each()) {
        CHECK_MSG(!camera.flyControlsEnabled,
                  "flyControlsEnabled must come back false, not default back to true");
    }
}

// --- the editor's own eye ---------------------------------------------------
//
// A different camera from the one above: this one belongs to the viewport, not
// to the scene, and until now it could only be a pyramid. Everything a 2D
// author needs was already in CameraComponent and none of it was reachable, so
// a 2D scene could be built and could not be looked at.
//
// Only the framing arithmetic is testable here. The pan and the zoom read GLFW
// directly, the way the fly camera did before CameraSystem was moved onto
// Input's snapshot - which is the same gap, in the same shape, one level out.

static void testSwitchingToTwoDimensionsFramesWhatWasAlreadyOnScreen() {
    // The toggle must not throw away where you were looking. Half the vertical
    // span of a frustum at distance d is tan(fov/2) * d, so an ortho height of
    // twice that shows the same amount of world.
    EditorCamera camera;
    const float fov = camera.Get().fov;
    const float distance = glm::length(camera.Get().position);

    camera.SetOrthographic(true);

    CHECK_MSG(camera.IsOrthographic(), "the viewport must actually change projection");
    CHECK_NEAR(camera.Get().orthoHeight,
               2.0f * std::tan(glm::radians(fov) * 0.5f) * distance);
}

static void testGoingBackToPerspectiveReturnsToWhereTheEyeWas() {
    // An orthographic pan walks the eye a long way sideways and the depth it
    // sits at stops meaning anything, so without restoring the position the
    // toggle is one-way in practice.
    EditorCamera camera;
    const glm::vec3 before = camera.Get().position;
    const float fov = camera.Get().fov;

    camera.SetOrthographic(true);
    CHECK_MSG(camera.Get().position == before,
              "switching does not move the eye by itself");

    camera.SetOrthographic(false);

    CHECK_MSG(!camera.IsOrthographic(), "and it must switch back");
    CHECK_MSG(camera.Get().position == before, "to the position it left");
    CHECK_NEAR(camera.Get().fov, fov);
}

static void testAskingForTheProjectionItAlreadyHasChangesNothing() {
    // The guard that makes the restore correct. Without it, a second
    // SetOrthographic(true) would overwrite the saved perspective position with
    // wherever the pan had reached, and going back would land there instead.
    EditorCamera camera;
    const glm::vec3 home = camera.Get().position;

    camera.SetOrthographic(true);

    // MOVED IN BETWEEN, which is the whole point: without something changing
    // here, a second save would write back the same value and a missing guard
    // would pass. This is what a pan does in the real viewport.
    camera.FocusOn(glm::vec3(120.0f, -40.0f, 3.0f), 2.0f);
    CHECK_MSG(camera.Get().position != home, "the pan has to actually move the eye");

    camera.SetOrthographic(true);
    camera.SetOrthographic(false);

    CHECK_MSG(camera.Get().position == home,
              "a repeated switch must not overwrite the position being held for the way back");
}

static void testTheFramedHeightIsClampedRatherThanUnbounded() {
    // The zoom is multiplicative, so a height of zero is a fixed point it can
    // never leave and the world-per-pixel conversion divides by nothing.
    EditorCamera camera;
    camera.FocusOn(glm::vec3(0.0f), 0.0f);   // eye exactly on the target
    camera.SetOrthographic(true);

    CHECK_MSG(camera.Get().orthoHeight > 0.0f,
              "a camera standing on its own target must still frame something");
}

static void testDraggingCarriesTheWorldWithThePointer() {
    // A SIGN, which is the one thing here a screenshot cannot show and a person
    // notices in the first second: get it backwards and the scene runs away
    // from the cursor. The eye moves against the drag so the world moves with
    // it and whatever was under the pointer stays there.
    const glm::vec3 right(1.0f, 0.0f, 0.0f);
    const glm::vec3 up(0.0f, 1.0f, 0.0f);

    // Ten pixels right, at a tenth of a world unit each.
    const glm::vec3 dragRight = EditorCamera::PanOffset(0.1f, 10.0f, 0.0f, right, up);
    CHECK_MSG(dragRight.x < 0.0f, "dragging right moves the EYE left, so the scene goes right");
    CHECK_NEAR(dragRight.x, -1.0f);

    // Screen Y grows DOWN, so a positive dy is a downward drag - and the eye
    // rising is what carries the scene down with the hand.
    const glm::vec3 dragDown = EditorCamera::PanOffset(0.1f, 0.0f, 10.0f, right, up);
    CHECK_MSG(dragDown.y > 0.0f, "dragging down moves the eye up");
    CHECK_NEAR(dragDown.y, 1.0f);
}

static void testAPanIsMeasuredInWhatAPixelIsWorth() {
    // What makes a drag stick to the thing under the pointer: the same gesture
    // must cross the same fraction of the screen at any zoom, which means the
    // offset scales with the world-per-pixel and nothing else.
    const glm::vec3 right(1.0f, 0.0f, 0.0f);
    const glm::vec3 up(0.0f, 1.0f, 0.0f);

    const glm::vec3 near = EditorCamera::PanOffset(0.01f, 50.0f, 0.0f, right, up);
    const glm::vec3 far = EditorCamera::PanOffset(0.10f, 50.0f, 0.0f, right, up);
    CHECK_NEAR(far.x, near.x * 10.0f);

    // And it uses the axes it is handed rather than the world's, so a rolled or
    // turned view pans along what the viewer sees.
    const glm::vec3 turned =
        EditorCamera::PanOffset(0.1f, 10.0f, 0.0f, glm::vec3(0.0f, 0.0f, 1.0f), up);
    CHECK_NEAR(turned.z, -1.0f);
    CHECK_MSG(turned.x == 0.0f, "and not along an axis nobody passed");
}

static void testScrollingUpZoomsIn() {
    // The direction every tool in existence means by a positive notch. Inverted,
    // the wheel still works and does the opposite of what the hand expects,
    // which is a complaint rather than a crash and therefore easy to ship.
    const float closer = EditorCamera::ZoomedHeight(10.0f, 1.0f);
    const float wider = EditorCamera::ZoomedHeight(10.0f, -1.0f);

    CHECK_MSG(closer < 10.0f, "scrolling up shrinks the span, so the world gets bigger");
    CHECK_MSG(wider > 10.0f, "and scrolling down widens it");
}

static void testTheZoomIsProportionalRatherThanAdditive() {
    // An additive zoom crawls when you are far out and jumps when you are close
    // in. A ratio moves by the same proportion of what you are looking at
    // either way, which is the property being asserted.
    const float fromTen = EditorCamera::ZoomedHeight(10.0f, 1.0f) / 10.0f;
    const float fromThousand = EditorCamera::ZoomedHeight(1000.0f, 1.0f) / 1000.0f;
    CHECK_NEAR(fromTen, fromThousand);

    CHECK_MSG(EditorCamera::ZoomedHeight(10.0f, 0.0f) == 10.0f,
              "and no notch is no change at all");
}

static void testTheZoomCannotReachZeroOrRunAway() {
    // Zero is a FIXED POINT of a multiplication, so a zoom that reaches it can
    // never climb back out - and the world-per-pixel conversion the pan rests on
    // would then be dividing by it.
    float height = 10.0f;
    for (int i = 0; i < 500; ++i) height = EditorCamera::ZoomedHeight(height, 1.0f);
    CHECK_MSG(height > 0.0f, "five hundred notches in must still frame something");

    for (int i = 0; i < 1000; ++i) height = EditorCamera::ZoomedHeight(height, -1.0f);
    CHECK_MSG(height < 1e6f, "and a thousand notches out must not swallow the far plane");
}

static void testTheProjectionSaysWhichKindItIsInItsFourthDiagonal() {
    // THE PREMISE A SHADER RESTS ON, checked where a shader cannot be.
    //
    // sky.vert has to know whether the camera has an eye point: under a
    // perspective projection the rays through the image fan out from one and
    // it recovers the fan from proj[0][0], while under a parallel projection
    // there is no eye, no field of view, and every ray is the same one. It
    // reads the difference straight out of the matrix - proj[3][3] is one for
    // an orthographic projection and zero for a perspective one, which is
    // exactly the entry that decides whether the w-divide does anything.
    //
    // Written down here because the alternative is a shader that assumes a
    // property of a matrix built four files away, with nothing between them
    // that would notice if the convention moved. GLM builds both, the engine
    // negates proj[1][1] afterwards for Vulkan's flipped clip space, and this
    // asserts that the flip leaves the entry the shader reads alone.
    CameraComponent camera;
    camera.aspect = 16.0f / 9.0f;
    camera.fov = 50.0f;
    camera.nearPlane = 0.1f;
    camera.farPlane = 100.0f;

    camera.projection = CameraComponent::Projection::Perspective;
    const glm::mat4 perspective = camera.getProjectionMatrix();
    CHECK_MSG(perspective[3][3] == 0.0f,
              "a perspective projection divides by w, so its fourth diagonal is zero");
    CHECK_MSG(perspective[2][3] != 0.0f, "and the w it divides by comes from the depth row");

    camera.projection = CameraComponent::Projection::Orthographic;
    camera.orthoHeight = 12.0f;
    const glm::mat4 orthographic = camera.getProjectionMatrix();
    CHECK_MSG(orthographic[3][3] == 1.0f,
              "an orthographic projection divides by nothing, so its fourth diagonal is one");
    CHECK_MSG(orthographic[2][3] == 0.0f, "and its depth row contributes no w at all");

    // The Y flip is the one thing done to both matrices after GLM builds them,
    // and it must not be what this test is reading.
    CHECK_MSG(perspective[1][1] < 0.0f && orthographic[1][1] < 0.0f,
              "both are flipped for Vulkan");
    CHECK_MSG(orthographic[3][3] == 1.0f && perspective[3][3] == 0.0f,
              "and the flip touches neither of the entries above");

    // And the number the perspective path actually uses is not something an
    // orthographic matrix can be asked for: there proj[0][0] is two over the
    // width, so reading it as one over a tangent gives a fan that widens as
    // the camera zooms out. That is the defect, stated as a number.
    CHECK_MSG(std::fabs(1.0f / orthographic[0][0]) > 1e-6f,
              "an orthographic proj[0][0] is a scale, not a tangent, and inverting it "
              "silently produces a plausible wrong answer rather than an error");
}

// ====================================================================================================================
// S23: placement, snapping, pivots, navigation (editor/PlacementMath.hpp, PlacementCommands.hpp, EditorCamera's statics).
//
// None of it needs a window: the rules are arithmetic, and the one thing arithmetic cannot say - that a real pointer drags a real gizmo
// the way these numbers expect - is the handoff's (docs/planning/2026-12-19-s23-local-handoff.md), recorded as NOT DONE there.
// ====================================================================================================================

namespace {

bool near3(const glm::vec3& a, const glm::vec3& b, float eps = 1e-3f) {
    return std::fabs(a.x - b.x) <= eps && std::fabs(a.y - b.y) <= eps && std::fabs(a.z - b.z) <= eps;
}

bool sameBits(float a, float b) { return std::memcmp(&a, &b, sizeof(float)) == 0; }

bool sameBits3(const glm::vec3& a, const glm::vec3& b) { return sameBits(a.x, b.x) && sameBits(a.y, b.y) && sameBits(a.z, b.z); }

// A camera that looks straight down -Z (Front) or +Z (Back) through a box: the 2D authoring view.
CameraComponent planeCamera(bool back = false, float height = 10.0f, float aspect = 1.0f, glm::vec2 centre = glm::vec2(0.0f)) {
    CameraComponent camera;
    camera.projection = CameraComponent::Projection::Orthographic;
    camera.orthoHeight = height;
    camera.aspect = aspect;
    camera.position = glm::vec3(centre.x, centre.y, back ? -10.0f : 10.0f);
    camera.yaw = back ? 90.0f : -90.0f;
    camera.pitch = 0.0f;
    camera.updateCameraVectors();
    return camera;
}

CameraComponent poseCamera(const glm::vec3& position, float yaw, float pitch) {
    CameraComponent camera;
    camera.position = position;
    camera.yaw = yaw;
    camera.pitch = pitch;
    camera.updateCameraVectors();
    return camera;
}

// Where `world` is in the camera's view space.
glm::vec3 inView(const CameraComponent& camera, const glm::vec3& world) {
    return glm::vec3(camera.getViewMatrix() * glm::vec4(world, 1.0f));
}

struct Line {
    glm::vec3 a;
    glm::vec3 b;
    glm::vec4 colour;
};

std::vector<Line> linesOf(const WorldShapes& shapes) {
    std::vector<Line> lines;
    const auto& vertices = shapes.Vertices();
    for (size_t i = 0; i + 1 < vertices.size(); i += 2) lines.push_back({vertices[i].position, vertices[i + 1].position, vertices[i].color});
    return lines;
}

bool vertical(const Line& line) { return line.a.x == line.b.x && line.a.y != line.b.y; }
bool horizontal(const Line& line) { return line.a.y == line.b.y && line.a.x != line.b.x; }

struct SceneFile {
    std::string path;
    explicit SceneFile(std::string name) : path(std::move(name)) { std::remove(path.c_str()); }
    ~SceneFile() { std::remove(path.c_str()); }
};

} // namespace

// ---- Snapping ---------------------------------------------------------------------------------------------------------

static void testSnapValueRoundsToTheLatticeHalvesAwayFromZero() {
    CHECK_NEAR(Placement::SnapValue(0.37f, 1.0f), 0.0f);
    CHECK_NEAR(Placement::SnapValue(0.5f, 1.0f), 1.0f);
    CHECK_NEAR(Placement::SnapValue(-0.5f, 1.0f), -1.0f);
    CHECK_NEAR(Placement::SnapValue(1.49f, 1.0f), 1.0f);
    CHECK_NEAR(Placement::SnapValue(1.5f, 1.0f), 2.0f);
    CHECK_NEAR(Placement::SnapValue(-1.5f, 1.0f), -2.0f);
    CHECK_NEAR(Placement::SnapValue(0.37f, 0.25f), 0.25f);
    CHECK_NEAR(Placement::SnapValue(7.3f, 0.5f), 7.5f);
    CHECK_NEAR(Placement::SnapValue(-7.3f, 0.5f), -7.5f);
    CHECK_NEAR(Placement::SnapValue(123.4f, 10.0f), 120.0f);
}

static void testSnapValuePassesThroughWhatItCannotRound() {
    // A lattice that cannot be built is no lattice, and a position must never become NaN because a step field was cleared.
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    CHECK(sameBits(Placement::SnapValue(0.37f, 0.0f), 0.37f));
    CHECK(sameBits(Placement::SnapValue(0.37f, -1.0f), 0.37f));
    CHECK(sameBits(Placement::SnapValue(0.37f, nan), 0.37f));
    CHECK(sameBits(Placement::SnapValue(0.37f, inf), 0.37f));
    CHECK(std::isnan(Placement::SnapValue(nan, 1.0f)));
    CHECK(Placement::SnapValue(inf, 1.0f) == inf);
    CHECK(Placement::SnapValue(-inf, 1.0f) == -inf);
}

static void testSnapMovedAxesRoundsOnlyWhatTheDragMoved() {
    const glm::vec3 before(0.37f, 2.5f, -3.2f);
    const glm::vec3 xDragged(1.81f, 2.5f, -3.2f);
    const glm::vec3 snapped = Placement::SnapMovedAxes(before, xDragged, glm::vec3(1.0f), glm::mat4(1.0f));
    CHECK_NEAR(snapped.x, 2.0f);
    CHECK_MSG(sameBits(snapped.y, 2.5f) && sameBits(snapped.z, -3.2f),
              "the axes the drag did not touch keep exactly the value they had, off the lattice or not");

    const glm::vec3 yzDragged(0.37f, 4.4f, -6.9f);
    const glm::vec3 other = Placement::SnapMovedAxes(before, yzDragged, glm::vec3(1.0f), glm::mat4(1.0f));
    CHECK_MSG(sameBits(other.x, 0.37f), "grabbing the Y and Z handles leaves X alone");
    CHECK_NEAR(other.y, 4.0f);
    CHECK_NEAR(other.z, -7.0f);

    // A step per axis.
    const glm::vec3 stepped = Placement::SnapMovedAxes(glm::vec3(0.0f), glm::vec3(1.3f, 1.3f, 1.3f), glm::vec3(0.5f, 1.0f, 2.0f), glm::mat4(1.0f));
    CHECK_NEAR(stepped.x, 1.5f);
    CHECK_NEAR(stepped.y, 1.0f);
    CHECK_NEAR(stepped.z, 2.0f);
}

static void testNothingMovedIsReturnedBitForBit() {
    // Pressing a handle (IsUsing is true on the click frame with a zero delta) must not jump the object onto the lattice.
    const glm::vec3 here(0.37f, 2.5f, -3.2f);
    CHECK_MSG(sameBits3(Placement::SnapMovedAxes(here, here, glm::vec3(1.0f), glm::mat4(1.0f)), here), "no move, no change");

    // And a move below a hundred-thousandth of the value is the rounding noise of a matrix round trip, not a drag.
    const glm::vec3 noisy(0.37f + 1e-7f, 2.5f, -3.2f - 1e-7f);
    CHECK_MSG(sameBits3(Placement::SnapMovedAxes(here, noisy, glm::vec3(1.0f), glm::mat4(1.0f)), noisy),
              "a difference of an ulp or two is not a move");
}

static void testSnapInALocalFrameRoundsTheNumbersTheInspectorShows() {
    // A parent turned 45 degrees about Z: the lattice lies along ITS axes. The child's local position (0.37, 0, 0) is dragged to (1.4, 0.2, 0).
    const glm::mat4 frame = glm::rotate(glm::mat4(1.0f), glm::radians(45.0f), glm::vec3(0.0f, 0.0f, 1.0f));
    const glm::vec3 before = glm::vec3(frame * glm::vec4(0.37f, 0.0f, 0.0f, 1.0f));
    const glm::vec3 after = glm::vec3(frame * glm::vec4(1.4f, 0.2f, 0.0f, 1.0f));

    const glm::vec3 local = Placement::SnapMovedAxes(before, after, glm::vec3(1.0f), frame);
    const glm::vec3 expected = glm::vec3(frame * glm::vec4(1.0f, 0.0f, 0.0f, 1.0f));
    CHECK_MSG(near3(local, expected, 1e-4f), "local (1.4, 0.2) rounds to local (1, 0) and is carried back through the frame");

    const glm::vec3 world = Placement::SnapMovedAxes(before, after, glm::vec3(1.0f), glm::mat4(1.0f));
    CHECK_MSG(!near3(world, expected, 1e-2f), "a World frame rounds the world numbers instead, and lands somewhere else");
    CHECK_NEAR(world.x, 1.0f);
    CHECK_NEAR(world.y, 1.0f);
}

static void testASingularFrameReturnsTheMoveUnchanged() {
    const glm::mat4 flat = glm::scale(glm::mat4(1.0f), glm::vec3(0.0f, 1.0f, 1.0f));
    const glm::vec3 before(0.37f, 0.0f, 0.0f);
    const glm::vec3 after(1.4f, 0.2f, 0.0f);
    CHECK(sameBits3(Placement::SnapMovedAxes(before, after, glm::vec3(1.0f), flat), after));
    glm::mat4 broken(1.0f);
    broken[0][0] = std::numeric_limits<float>::quiet_NaN();
    CHECK(sameBits3(Placement::SnapMovedAxes(before, after, glm::vec3(1.0f), broken), after));
}

static void testCtrlInvertsTheToolbarsSnap() {
    Placement::SnapSettings settings;
    CHECK_MSG(!settings.enabled, "off by default: an editor that never asked for rounding does not start doing it");
    CHECK(!Placement::SnapActive(settings, false));
    CHECK(Placement::SnapActive(settings, true));
    settings.enabled = true;
    CHECK(Placement::SnapActive(settings, false));
    CHECK(!Placement::SnapActive(settings, true));
}

static void testTheStepsHandedToImGuizmo() {
    Placement::SnapSettings settings;
    CHECK_NEAR(settings.step.x, 1.0f);
    CHECK_NEAR(settings.rotateDegrees, 15.0f);
    CHECK_NEAR(settings.scaleStep, 0.1f);

    for (const auto kind : {Placement::GizmoKind::Translate, Placement::GizmoKind::Rotate, Placement::GizmoKind::Scale}) {
        CHECK_MSG(Placement::RelativeSnap(settings, false, kind) == 0.0f, "inactive snapping hands ImGuizmo nothing");
    }
    CHECK_MSG(Placement::RelativeSnap(settings, true, Placement::GizmoKind::Translate) == 0.0f,
              "translate is rounded absolutely by SnapMovedAxes, never by ImGuizmo's start-relative snap");
    CHECK_NEAR(Placement::RelativeSnap(settings, true, Placement::GizmoKind::Rotate), 15.0f);
    CHECK_NEAR(Placement::RelativeSnap(settings, true, Placement::GizmoKind::Scale), 0.1f);

    settings.rotateDegrees = 22.5f;
    settings.scaleStep = 0.25f;
    CHECK_NEAR(Placement::RelativeSnap(settings, true, Placement::GizmoKind::Rotate), 22.5f);
    CHECK_NEAR(Placement::RelativeSnap(settings, true, Placement::GizmoKind::Scale), 0.25f);

    settings.rotateDegrees = std::numeric_limits<float>::quiet_NaN();
    settings.scaleStep = -1.0f;
    CHECK(Placement::RelativeSnap(settings, true, Placement::GizmoKind::Rotate) == 0.0f);
    CHECK(Placement::RelativeSnap(settings, true, Placement::GizmoKind::Scale) == 0.0f);
}

// ---- Pivots ------------------------------------------------------------------------------------------------------------

static glm::mat4 turnedAndStretched() {
    return glm::translate(glm::mat4(1.0f), glm::vec3(5.0f, 0.0f, 0.0f)) *
           glm::rotate(glm::mat4(1.0f), glm::radians(90.0f), glm::vec3(0.0f, 1.0f, 0.0f)) *
           glm::scale(glm::mat4(1.0f), glm::vec3(2.0f, 1.0f, 1.0f));
}

static void testThePivotIsTheOriginOrTheCentreOfTheBounds() {
    const glm::mat4 world = turnedAndStretched();
    CHECK_MSG(near3(Placement::PivotPoint(Placement::PivotMode::Origin, world, true, glm::vec3(0.0f), glm::vec3(2.0f)), glm::vec3(5.0f, 0.0f, 0.0f), 1e-6f),
              "the origin pivot is the world matrix's last column");

    // Local centre (1, 1, 1): scaled to (2, 1, 1), turned a quarter about Y to (1, 1, -2), moved by (5, 0, 0).
    const glm::vec3 centre = Placement::PivotPoint(Placement::PivotMode::Center, world, true, glm::vec3(0.0f), glm::vec3(2.0f));
    CHECK_MSG(near3(centre, glm::vec3(6.0f, 1.0f, -2.0f), 1e-4f), "the world image of the bounds' middle, through rotation and scale");
}

static void testThePivotFallsBackToTheOriginWhenItHasNoCentre() {
    const glm::mat4 world = turnedAndStretched();
    const glm::vec3 origin(5.0f, 0.0f, 0.0f);
    const float nan = std::numeric_limits<float>::quiet_NaN();

    CHECK(near3(Placement::PivotPoint(Placement::PivotMode::Center, world, false, glm::vec3(0.0f), glm::vec3(2.0f)), origin, 1e-6f));
    CHECK_MSG(near3(Placement::PivotPoint(Placement::PivotMode::Center, world, true, glm::vec3(2.0f), glm::vec3(0.0f)), origin, 1e-6f), "inverted bounds");
    CHECK_MSG(near3(Placement::PivotPoint(Placement::PivotMode::Center, world, true, glm::vec3(nan), glm::vec3(2.0f)), origin, 1e-6f), "bounds that are not a number");
    const glm::mat4 flat = glm::translate(glm::mat4(1.0f), origin) * glm::scale(glm::mat4(1.0f), glm::vec3(1.0f, 0.0f, 1.0f));
    CHECK_MSG(near3(Placement::PivotPoint(Placement::PivotMode::Center, flat, true, glm::vec3(0.0f), glm::vec3(2.0f)), origin, 1e-6f),
              "a world matrix with no inverse has no centre to draw a gizmo at");
}

// The gizmo as the editor draws it for the Center pivot: the entity's own axes, at the pivot.
static glm::mat4 gizmoAt(const glm::mat4& entityWorld, const glm::vec3& pivot) {
    glm::mat4 gizmo = entityWorld;
    gizmo[3] = glm::vec4(pivot, 1.0f);
    return gizmo;
}

static void testTheOriginPivotWritesBackWhatImGuizmoGaveExactly() {
    const glm::mat4 world = turnedAndStretched();
    const glm::mat4 after = glm::rotate(world, glm::radians(33.0f), glm::vec3(0.3f, 0.5f, 0.8f));
    const glm::mat4 result = Placement::ApplyGizmoDelta(world, world, after);
    CHECK_MSG(result == after, "no round trip through an inverse: the entity gets ImGuizmo's matrix bit for bit, as it always did");
}

static void testARotationAboutThePivotKeepsThePivotWhereItIs() {
    const glm::mat4 world = turnedAndStretched();
    const glm::vec3 localCentre(1.0f);
    const glm::vec3 pivot = Placement::PivotPoint(Placement::PivotMode::Center, world, true, glm::vec3(0.0f), glm::vec3(2.0f));
    const glm::mat4 before = gizmoAt(world, pivot);

    // ImGuizmo's local rotation turns the gizmo about its own Z.
    const glm::mat4 rotation = glm::rotate(glm::mat4(1.0f), glm::radians(30.0f), glm::vec3(0.0f, 0.0f, 1.0f));
    const glm::mat4 after = before * rotation;
    const glm::mat4 moved = Placement::ApplyGizmoDelta(world, before, after);

    CHECK_MSG(near3(glm::vec3(moved * glm::vec4(localCentre, 1.0f)), pivot, 1e-3f), "the middle of the thing stays where it was: it turned about it");

    // The origin went round the pivot by the same turn: pivot + A R A^-1 (origin - pivot).
    const glm::mat3 axes(before);
    const glm::vec3 expectedOrigin = pivot + axes * glm::mat3(rotation) * glm::inverse(axes) * (glm::vec3(world[3]) - pivot);
    CHECK_MSG(near3(glm::vec3(moved[3]), expectedOrigin, 1e-3f), "and the origin, which is not at the pivot, swung round it");
    CHECK_MSG(!near3(glm::vec3(moved[3]), glm::vec3(world[3]), 1e-2f), "so it really did move");
}

static void testATranslationOfTheGizmoIsATranslationOfTheEntity() {
    const glm::mat4 world = turnedAndStretched();
    const glm::vec3 pivot = Placement::PivotPoint(Placement::PivotMode::Center, world, true, glm::vec3(0.0f), glm::vec3(2.0f));
    CHECK_MSG(!near3(pivot, glm::vec3(world[3]), 0.5f), "the premise: the pivot is not the origin");
    const glm::mat4 before = gizmoAt(world, pivot);
    glm::mat4 after = before;
    after[3] += glm::vec4(1.0f, 2.0f, 3.0f, 0.0f);

    const glm::mat4 moved = Placement::ApplyGizmoDelta(world, before, after);
    CHECK(near3(glm::vec3(moved[3]), glm::vec3(world[3]) + glm::vec3(1.0f, 2.0f, 3.0f), 1e-3f));
    for (int column = 0; column < 3; ++column) CHECK_MSG(near3(glm::vec3(moved[column]), glm::vec3(world[column]), 1e-4f), "its axes are untouched");
}

static void testAScaleAboutThePivotKeepsThePivot() {
    const glm::mat4 world = turnedAndStretched();
    const glm::vec3 pivot = Placement::PivotPoint(Placement::PivotMode::Center, world, true, glm::vec3(0.0f), glm::vec3(2.0f));
    const glm::mat4 before = gizmoAt(world, pivot);
    const glm::mat4 after = before * glm::scale(glm::mat4(1.0f), glm::vec3(2.0f, 2.0f, 2.0f));

    const glm::mat4 moved = Placement::ApplyGizmoDelta(world, before, after);
    CHECK(near3(glm::vec3(moved * glm::vec4(1.0f, 1.0f, 1.0f, 1.0f)), pivot, 1e-3f));
    CHECK_MSG(glm::length(glm::vec3(moved[0])) > 3.99f && glm::length(glm::vec3(moved[0])) < 4.01f, "twice the 2 it had on X");
}

static void testAGizmoThatDidNotMoveLeavesTheEntityBitForBit() {
    // The click frame of a drag: ImGuizmo hands back the matrix it was given. Through an inverse that is world to within an ulp or two,
    // and a write-back of that is an undo step for a click that moved nothing.
    const glm::mat4 world = turnedAndStretched();
    const glm::vec3 pivot = Placement::PivotPoint(Placement::PivotMode::Center, world, true, glm::vec3(0.0f), glm::vec3(2.0f));
    const glm::mat4 before = gizmoAt(world, pivot);
    CHECK_MSG(before != world, "the premise: this pivot is not the origin, so the exact-write path is not the one taken");
    CHECK(Placement::ApplyGizmoDelta(world, before, before) == world);
}

static void testAGizmoWithNoInverseMovesNothing() {
    const glm::mat4 world = turnedAndStretched();
    const glm::mat4 flat = glm::scale(glm::mat4(1.0f), glm::vec3(1.0f, 0.0f, 1.0f));
    CHECK(Placement::ApplyGizmoDelta(world, flat, glm::translate(flat, glm::vec3(1.0f, 0.0f, 0.0f))) == world);
}

// ---- 2D ------------------------------------------------------------------------------------------------------------------

static void testAPlaneViewIsOrthographicAndSquareToZ() {
    CHECK(Placement::IsPlaneView2D(planeCamera(false)));
    CHECK(Placement::IsPlaneView2D(planeCamera(true)));

    CameraComponent perspective = planeCamera(false);
    perspective.projection = CameraComponent::Projection::Perspective;
    CHECK_MSG(!Placement::IsPlaneView2D(perspective), "a perspective camera is not a plane view however it is aimed");

    CameraComponent top = planeCamera(false);
    top.pitch = -89.99f;
    top.updateCameraVectors();
    CHECK_MSG(!Placement::IsPlaneView2D(top), "a Top view is square to Y, not Z: its three axes all mean something");

    CameraComponent tilted = planeCamera(false);
    tilted.pitch = 1.0f;
    tilted.updateCameraVectors();
    CHECK_MSG(!Placement::IsPlaneView2D(tilted), "a degree off square is not a plane view");
    tilted.pitch = 0.3f;
    tilted.updateCameraVectors();
    CHECK_MSG(Placement::IsPlaneView2D(tilted), "within half a degree is");
}

static void testThePlaneViewHidesTheZAxisOfTheGizmo() {
    const glm::bvec3 plane = Placement::GizmoAxisMask(planeCamera(false));
    CHECK(!plane.x && !plane.y && plane.z);
    const glm::bvec3 back = Placement::GizmoAxisMask(planeCamera(true));
    CHECK(!back.x && !back.y && back.z);

    CameraComponent perspective;
    const glm::bvec3 none = Placement::GizmoAxisMask(perspective);
    CHECK(!none.x && !none.y && !none.z);

    CameraComponent top = planeCamera(false);
    top.pitch = -89.99f;
    top.updateCameraVectors();
    const glm::bvec3 topMask = Placement::GizmoAxisMask(top);
    CHECK_MSG(!topMask.x && !topMask.y && !topMask.z, "a Top view keeps all three axes");
}

// ---- Axis views and the projection toggle -------------------------------------------------------------------------------

static void testEachAxisViewLooksAlongItsAxis() {
    struct Row {
        EditorCamera::AxisView view;
        glm::vec3 front;
        glm::vec3 right;
        glm::vec3 up;
    };
    const Row rows[] = {
        {EditorCamera::AxisView::Front, {0, 0, -1}, {1, 0, 0}, {0, 1, 0}},
        {EditorCamera::AxisView::Back, {0, 0, 1}, {-1, 0, 0}, {0, 1, 0}},
        {EditorCamera::AxisView::Left, {1, 0, 0}, {0, 0, 1}, {0, 1, 0}},
        {EditorCamera::AxisView::Right, {-1, 0, 0}, {0, 0, -1}, {0, 1, 0}},
        {EditorCamera::AxisView::Top, {0, -1, 0}, {1, 0, 0}, {0, 0, -1}},
        {EditorCamera::AxisView::Bottom, {0, 1, 0}, {1, 0, 0}, {0, 0, 1}},
    };
    for (const Row& row : rows) {
        const EditorCamera::Angles angles = EditorCamera::AxisAngles(row.view);
        const CameraComponent camera = poseCamera(glm::vec3(0.0f), angles.yaw, angles.pitch);
        CHECK_MSG(near3(camera.front, row.front, 2e-3f), "front");
        CHECK_MSG(near3(camera.right, row.right, 2e-3f), "right");
        CHECK_MSG(near3(camera.up, row.up, 2e-3f), "up");
        CHECK_MSG(std::isfinite(camera.right.x + camera.right.y + camera.right.z + camera.up.x + camera.up.y + camera.up.z),
                  "no NaN, which a pitch of exactly 90 degrees gives");
        CHECK_NEAR(glm::length(camera.right), 1.0f);
        CHECK_NEAR(glm::dot(camera.front, camera.right), 0.0f);
    }
}

static void testAnAxisViewIsRecognisedAndNothingElseIs() {
    const EditorCamera::AxisView all[] = {EditorCamera::AxisView::Front, EditorCamera::AxisView::Back, EditorCamera::AxisView::Left,
                                          EditorCamera::AxisView::Right, EditorCamera::AxisView::Top, EditorCamera::AxisView::Bottom};
    for (const EditorCamera::AxisView view : all) {
        const EditorCamera::Angles angles = EditorCamera::AxisAngles(view);
        EditorCamera::AxisView found = EditorCamera::AxisView::Front;
        CHECK(EditorCamera::IsAxisView(angles.yaw, angles.pitch, found));
        CHECK(found == view);
        CHECK(EditorCamera::IsAxisView(angles.yaw, angles.pitch));
    }

    CHECK_MSG(EditorCamera::IsAxisView(270.0f, 0.0f), "270 degrees is -90: a yaw is an angle, not a number on a line");
    CHECK(EditorCamera::IsAxisView(-90.005f, 0.0f));
    CHECK_MSG(!EditorCamera::IsAxisView(-90.02f, 0.0f), "two hundredths of a degree is off");
    CHECK_MSG(!EditorCamera::IsAxisView(-92.0f, -12.0f), "the editor camera's own start is no axis view");
    CHECK(!EditorCamera::IsAxisView(0.0f, 45.0f));
}

static void testTwoDimensionsSquaresTheViewToFront() {
    EditorCamera camera;
    const glm::vec3 position = camera.Get().position;
    CHECK_MSG(!EditorCamera::IsAxisView(camera.Get().yaw, camera.Get().pitch), "the editor camera starts tilted");

    camera.SetOrthographic(true);
    CHECK_NEAR(camera.Get().yaw, -90.0f);
    CHECK_NEAR(camera.Get().pitch, 0.0f);
    CHECK_MSG(near3(camera.Get().front, glm::vec3(0.0f, 0.0f, -1.0f), 1e-4f), "square to Z, so the view is a 2D view");
    CHECK_MSG(Placement::IsPlaneView2D(camera.Get()), "and a plane view is what that is");
    CHECK_MSG(camera.Get().position == position, "squaring turns the eye, it does not move it");
}

static void testTwoDimensionsKeepsAnAxisViewTheAuthorChose() {
    EditorCamera camera;
    camera.SetPivotHint(glm::vec3(0.0f));
    camera.SetAxisView(EditorCamera::AxisView::Top);
    EditorCamera::AxisView which = EditorCamera::AxisView::Front;
    CHECK_MSG(EditorCamera::IsAxisView(camera.Get().yaw, camera.Get().pitch, which) && which == EditorCamera::AxisView::Top,
              "the premise: the camera really is in the Top view");
    const float yaw = camera.Get().yaw;
    const float pitch = camera.Get().pitch;

    camera.SetOrthographic(true);
    CHECK_MSG(camera.Get().yaw == yaw && camera.Get().pitch == pitch, "a Top view made orthographic is the Top view, not Front");
    CHECK(!Placement::IsPlaneView2D(camera.Get()));
}

static void testGoingBackRestoresWhereTheEyeWasLookingAsWellAsWhereItWas() {
    EditorCamera camera;
    const glm::vec3 position = camera.Get().position;
    const float yaw = camera.Get().yaw;
    const float pitch = camera.Get().pitch;

    camera.SetOrthographic(true);
    CHECK_MSG(camera.Get().yaw != yaw, "the premise: the 2D view really did turn the eye");
    camera.FocusOn(glm::vec3(50.0f, 20.0f, 3.0f), 2.0f);
    camera.SetOrthographic(false);
    CHECK(camera.Get().position == position);
    CHECK_NEAR(camera.Get().yaw, yaw);
    CHECK_NEAR(camera.Get().pitch, pitch);
    CHECK_MSG(near3(camera.Get().front, poseCamera(position, yaw, pitch).front, 1e-5f), "the vectors follow the angles");
}

static void testAnAxisViewKeepsTheDistanceAndLooksAtThePivot() {
    EditorCamera camera;
    const glm::vec3 pivot(0.0f);
    camera.SetPivotHint(pivot);
    const float distance = glm::length(camera.Get().position - pivot);

    camera.SetAxisView(EditorCamera::AxisView::Top);
    CHECK_NEAR(glm::length(camera.Get().position - pivot), distance);
    CHECK_MSG(near3(glm::normalize(pivot - camera.Get().position), camera.Get().front, 1e-3f), "the pivot is straight ahead");
    CHECK(camera.Get().position.y > distance * 0.999f);

    camera.ClearPivotHint();
    const glm::vec3 ahead = camera.Pivot();
    CHECK_NEAR(glm::length(ahead - camera.Get().position), camera.OrbitDistance());
    camera.SetAxisView(EditorCamera::AxisView::Right);
    CHECK_MSG(near3(camera.Pivot(), ahead, 2e-3f), "with no selection the point eight ahead of the eye is the pivot, and an axis view turns about it");
}

// ---- Orbit, pan, dolly, speed ------------------------------------------------------------------------------------------

static void testOrbitKeepsTheDistanceAndTheScreenPositionOfThePivot() {
    const glm::vec3 pivot(1.0f, 2.0f, 3.0f);
    const CameraComponent before = poseCamera(glm::vec3(0.6f, 2.6f, 9.5f), -92.0f, -12.0f);
    const EditorCamera::Pose pose = EditorCamera::Orbit(before.position, before.yaw, before.pitch, pivot, 37.0f, 18.0f);

    CHECK_NEAR(pose.yaw, before.yaw + 37.0f);
    CHECK_NEAR(pose.pitch, before.pitch + 18.0f);
    CHECK_MSG(glm::length(pose.position - before.position) > 1.0f, "the premise: the eye really went round");
    CHECK_NEAR(glm::length(pose.position - pivot), glm::length(before.position - pivot));
    const CameraComponent after = poseCamera(pose.position, pose.yaw, pose.pitch);
    CHECK_MSG(near3(inView(after, pivot), inView(before, pivot), 1e-3f), "the pivot keeps its place in view space, so on the screen");
}

static void testOrbitHoldsThePivotEvenWhereThePitchStops() {
    // Past the clamp the camera turns by less than it was asked to; carrying the eye through the asked-for turn would walk the pivot off
    // its spot. The turn it really made is what moves the eye.
    const glm::vec3 pivot(0.0f);
    const CameraComponent before = poseCamera(glm::vec3(0.0f, 8.0f, 3.0f), -90.0f, -70.0f);
    const EditorCamera::Pose pose = EditorCamera::Orbit(before.position, before.yaw, before.pitch, pivot, 0.0f, -50.0f);
    CHECK_MSG(pose.pitch > -90.0f && pose.pitch < -89.9f, "held at the clamp, not past it");
    const CameraComponent after = poseCamera(pose.position, pose.yaw, pose.pitch);
    CHECK_MSG(near3(inView(after, pivot), inView(before, pivot), 2e-3f), "the pivot is where it was on the screen");
    CHECK_NEAR(glm::length(pose.position - pivot), glm::length(before.position - pivot));

    const EditorCamera::Pose up = EditorCamera::Orbit(before.position, before.yaw, 80.0f, pivot, 0.0f, 40.0f);
    CHECK_MSG(up.pitch < 90.0f && up.pitch > 89.9f, "and the same at the top");
}

static void testAZeroOrbitIsTheIdentity() {
    const glm::vec3 position(0.6f, 2.6f, 9.5f);
    const EditorCamera::Pose pose = EditorCamera::Orbit(position, -92.0f, -12.0f, glm::vec3(1.0f, 2.0f, 3.0f), 0.0f, 0.0f);
    CHECK(sameBits3(pose.position, position));
    CHECK(sameBits(pose.yaw, -92.0f) && sameBits(pose.pitch, -12.0f));
}

static void testOrbitTurnsTheViewTheWayTheLookDoes() {
    const glm::vec3 pivot(0.0f, 0.0f, 0.0f);
    const EditorCamera::Pose right = EditorCamera::Orbit(glm::vec3(0.0f, 0.0f, 10.0f), -90.0f, 0.0f, pivot, 10.0f, 0.0f);
    CHECK_NEAR(right.yaw, -80.0f);
    CHECK_MSG(poseCamera(right.position, right.yaw, right.pitch).front.x > 0.0f, "a positive yaw turns the view toward +X, to the right of the Front view");
    CHECK_MSG(right.position.x < 0.0f, "so the eye swung to the LEFT of the pivot");

    const EditorCamera::Pose up = EditorCamera::Orbit(glm::vec3(0.0f, 0.0f, 10.0f), -90.0f, 0.0f, pivot, 0.0f, 10.0f);
    CHECK_NEAR(up.pitch, 10.0f);
    CHECK_MSG(up.position.y < 0.0f, "a positive pitch looks up, so the eye went under the pivot");
}

static void testOrbitByUsesThePixelsTheWayTheLookDoes() {
    EditorCamera camera;
    camera.SetPivotHint(glm::vec3(0.0f));
    const float yaw = camera.Get().yaw;
    const float pitch = camera.Get().pitch;
    const glm::vec3 pivot(0.0f);
    const CameraComponent before = camera.Get();

    camera.OrbitBy(100.0f, 50.0f);
    CHECK_NEAR(camera.Get().yaw, yaw + 10.0f);
    CHECK_NEAR(camera.Get().pitch, pitch - 5.0f);
    CHECK_MSG(near3(inView(camera.Get(), pivot), inView(before, pivot), 2e-3f), "and the pivot stayed put");

    EditorCamera flat;
    flat.SetOrthographic(true);
    const CameraComponent square = flat.Get();
    flat.OrbitBy(100.0f, 100.0f);
    CHECK_MSG(flat.Get().yaw == square.yaw && flat.Get().pitch == square.pitch && flat.Get().position == square.position,
              "a 2D view stays square: there is nothing to orbit");
}

static void testTheDollyDepthIsAlongTheViewAxisAndBounded() {
    const glm::vec3 eye(0.0f);
    const glm::vec3 front(0.0f, 0.0f, -1.0f);
    CHECK_NEAR(EditorCamera::DollyDepth(eye, front, glm::vec3(0.0f, 0.0f, -10.0f)), 10.0f);
    CHECK_MSG(std::fabs(EditorCamera::DollyDepth(eye, front, glm::vec3(3.0f, 0.0f, -10.0f)) - 10.0f) < 1e-4f, "depth along the axis, not the distance");
    // A pivot that is not ahead (behind the eye, abeam of it, or on it) used to be the 0.05 floor, and a dolly at the floor goes nowhere:
    // the selection flown past stalled the wheel and the middle-button pan. Its DISTANCE is the scale there, and 10 when it has none.
    CHECK_NEAR(EditorCamera::DollyDepth(eye, front, glm::vec3(0.0f, 0.0f, 10.0f)), 10.0f);
    CHECK_NEAR(EditorCamera::DollyDepth(eye, front, glm::vec3(5.0f, 0.0f, 0.0f)), 5.0f);
    CHECK(EditorCamera::DollyDepth(eye, front, eye) == 10.0f);
    CHECK_MSG(EditorCamera::DollyDepth(eye, front, glm::vec3(0.0f, 0.0f, -0.01f)) == 10.0f, "a pivot a centimetre ahead is on the eye");
    CHECK(EditorCamera::DollyDepth(eye, front, glm::vec3(0.0f, 0.0f, 1.0e7f)) == 5000.0f);
    CHECK(EditorCamera::DollyDepth(eye, front, glm::vec3(0.0f, 0.0f, -1.0e7f)) == 5000.0f);
    CHECK(EditorCamera::DollyDepth(eye, front, glm::vec3(std::numeric_limits<float>::quiet_NaN())) == 10.0f);
}

static void testTheDollyMovesTheSameProportionOfTheDepthPerNotch() {
    CHECK(EditorCamera::DollyOffset(10.0f, 0.0f) == 0.0f);
    CHECK_NEAR(EditorCamera::DollyOffset(10.0f, 1.0f), 10.0f - 8.8f);
    CHECK_MSG(EditorCamera::DollyOffset(10.0f, -1.0f) < 0.0f, "a negative notch backs away");
    CHECK_NEAR(EditorCamera::DollyOffset(10.0f, -1.0f), 10.0f - 10.0f / 0.88f);
    CHECK_NEAR(EditorCamera::DollyOffset(100.0f, 1.0f) / 100.0f, EditorCamera::DollyOffset(10.0f, 1.0f) / 10.0f);

    CHECK_NEAR(EditorCamera::DollyOffset(10.0f, 1000.0f), 10.0f - 0.05f);
    CHECK_MSG(EditorCamera::DollyOffset(0.05f, 1.0f) == 0.0f, "at the floor there is nowhere to go");
    CHECK_MSG(EditorCamera::DollyOffset(5000.0f, -1.0f) == 0.0f, "and none at the ceiling");
}

static void testAPixelIsWorthMoreTheFartherAwayItIs() {
    CHECK_NEAR(EditorCamera::WorldPerPixel(90.0f, 10.0f, 1000.0f), 0.02f);
    CHECK_NEAR(EditorCamera::WorldPerPixel(90.0f, 20.0f, 1000.0f), 0.04f);
    CHECK_NEAR(EditorCamera::WorldPerPixel(90.0f, 10.0f, 500.0f), 0.04f);
    CHECK_MSG(EditorCamera::WorldPerPixel(50.0f, 10.0f, 0.0f) > 0.0f && std::isfinite(EditorCamera::WorldPerPixel(50.0f, 10.0f, 0.0f)),
              "a viewport with no height is one pixel tall, not a division by zero");
    CHECK(EditorCamera::WorldPerPixel(50.0f, 0.0f, 720.0f) == 0.0f);
}

static void testTheWheelWithTheRightButtonSetsTheFlySpeed() {
    CHECK_NEAR(EditorCamera::FlySpeedAfterScroll(6.0f, 1.0f), 7.2f);
    CHECK_NEAR(EditorCamera::FlySpeedAfterScroll(6.0f, -1.0f), 5.0f);
    CHECK_NEAR(EditorCamera::FlySpeedAfterScroll(6.0f, 0.0f), 6.0f);
    CHECK(EditorCamera::FlySpeedAfterScroll(0.3f, -5.0f) == 0.25f);
    CHECK(EditorCamera::FlySpeedAfterScroll(190.0f, 5.0f) == 200.0f);
    CHECK_NEAR(EditorCamera::FlySpeedAfterScroll(6.0f, std::numeric_limits<float>::quiet_NaN()), 6.0f);

    EditorCamera camera;
    camera.SetFlySpeed(1000.0f);
    CHECK(camera.FlySpeed() == 200.0f);
    camera.SetFlySpeed(0.0f);
    CHECK(camera.FlySpeed() == 0.25f);
    camera.SetFlySpeed(std::numeric_limits<float>::quiet_NaN());
    CHECK_MSG(camera.FlySpeed() == 0.25f, "a speed that is not a number changes nothing");
}

static void testTheTwoDimensionalKeysPanOnlyWhileTheRightButtonIsHeld() {
    // W used to pan the view up with no button held AND set the gizmo to Translate in the same frame.
    CHECK(EditorCamera::OrthoKeyPan(true, true));
    CHECK_MSG(!EditorCamera::OrthoKeyPan(false, true), "a drag latch left over after the button went up is not a pan");
    CHECK_MSG(!EditorCamera::OrthoKeyPan(true, false), "a button held that did not start over the viewport is not either");
    CHECK(!EditorCamera::OrthoKeyPan(false, false));
}

static void testAMiddleDragPansByWhatAPixelIsWorthAtTheirDepth() {
    EditorCamera flat;
    flat.SetOrthographic(true);
    flat.SetViewportHeight(720.0f);
    const float height = flat.Get().orthoHeight;
    const glm::vec3 start = flat.Get().position;
    flat.PanBy(100.0f, 0.0f);
    CHECK_MSG(near3(flat.Get().position - start, glm::vec3(-100.0f * height / 720.0f, 0.0f, 0.0f), 1e-4f),
              "the eye goes left by the drag, so the world follows the pointer");

    EditorCamera camera;
    camera.SetViewportHeight(720.0f);
    camera.SetPivotHint(camera.Get().position + camera.Get().front * 10.0f);
    const glm::vec3 pivot = camera.Pivot();
    const CameraComponent before = camera.Get();
    const float perPixel = 2.0f * std::tan(glm::radians(before.fov) * 0.5f) * 10.0f / 720.0f;
    camera.PanBy(100.0f, 0.0f);
    CHECK_NEAR(inView(camera.Get(), pivot).x - inView(before, pivot).x, 100.0f * perPixel);
    camera.PanBy(0.0f, 100.0f);
    CHECK_MSG(inView(camera.Get(), pivot).y < inView(before, pivot).y - 99.0f * perPixel, "dragging down carries the scene down");
}

static void testTheWheelDolliesTowardThePivotOrZoomsFlat() {
    EditorCamera camera;
    camera.SetPivotHint(camera.Get().position + camera.Get().front * 10.0f);
    const glm::vec3 start = camera.Get().position;
    camera.DollyBy(1.0f);
    CHECK_NEAR(glm::length(camera.Get().position - start), 1.2f);
    CHECK_MSG(glm::dot(camera.Get().position - start, camera.Get().front) > 0.0f, "toward the pivot");

    EditorCamera unhinted;
    CHECK_NEAR(unhinted.OrbitDistance(), 8.0f);
    const glm::vec3 begin = unhinted.Get().position;
    unhinted.DollyBy(1.0f);
    CHECK_NEAR(glm::length(unhinted.Get().position - begin), 8.0f - 7.04f);
    CHECK_NEAR(unhinted.OrbitDistance(), 7.04f);
    CHECK_NEAR(glm::length(unhinted.Pivot() - unhinted.Get().position), 7.04f);

    EditorCamera flat;
    flat.SetOrthographic(true);
    const float height = flat.Get().orthoHeight;
    const glm::vec3 where = flat.Get().position;
    flat.DollyBy(1.0f);
    CHECK_NEAR(flat.Get().orthoHeight, EditorCamera::ZoomedHeight(height, 1.0f));
    CHECK_MSG(flat.Get().position == where, "an orthographic wheel zooms; the eye stays");
}

// ---- Frame all ------------------------------------------------------------------------------------------------------

static void testFramingDistanceFitsTheNarrowerOfTheTwoFields() {
    CHECK_NEAR(EditorCamera::FramingDistance(1.0f, 90.0f, 2.0f), 1.0f / std::sin(glm::radians(45.0f)));
    CHECK_MSG(EditorCamera::FramingDistance(1.0f, 90.0f, 0.5f) > 2.2f, "a tall, narrow view is limited by its width");
    CHECK_NEAR(EditorCamera::FramingDistance(1.0f, 90.0f, 0.5f), 1.0f / std::sin(std::atan(0.5f)));
    CHECK(EditorCamera::FramingDistance(0.0f, 90.0f, 1.0f) == 0.0f);
    CHECK(EditorCamera::FramingDistance(-1.0f, 90.0f, 1.0f) == 0.0f);
    CHECK(EditorCamera::FramingDistance(1.0f, 0.0f, 1.0f) == 0.0f);
}

static void testFrameBoundsFitsThePerspectiveViewAndGrowsTheFarPlane() {
    CameraComponent camera = poseCamera(glm::vec3(0.0f), -90.0f, 0.0f);
    camera.fov = 60.0f;
    camera.aspect = 1.0f;
    const glm::vec3 lo(-1.0f, -1.0f, -11.0f);
    const glm::vec3 hi(1.0f, 1.0f, -9.0f);
    const EditorCamera::Framing framing = EditorCamera::FrameBoundsFor(camera, lo, hi);

    const float radius = glm::length(hi - lo) * 0.5f;
    const glm::vec3 centre = (lo + hi) * 0.5f;
    CHECK_NEAR(glm::length(framing.position - centre), EditorCamera::FramingDistance(radius, 60.0f, 1.0f) * 1.1f);
    CHECK_MSG(near3(glm::normalize(centre - framing.position), camera.front, 1e-4f), "it backs off along the way it already looks");

    CameraComponent framed = camera;
    framed.position = framing.position;
    framed.farPlane = framing.farPlane;
    const glm::mat4 clip = framed.getProjectionMatrix() * framed.getViewMatrix();
    for (int corner = 0; corner < 8; ++corner) {
        const glm::vec3 point((corner & 1) ? hi.x : lo.x, (corner & 2) ? hi.y : lo.y, (corner & 4) ? hi.z : lo.z);
        const glm::vec4 c = clip * glm::vec4(point, 1.0f);
        CHECK_MSG(c.w > 0.0f && std::fabs(c.x) <= c.w && std::fabs(c.y) <= c.w && c.z >= 0.0f && c.z <= c.w, "every corner is inside the frustum");
    }

    const EditorCamera::Framing kept = EditorCamera::FrameBoundsFor(camera, glm::vec3(-1.0f, -1.0f, -11.0f), glm::vec3(1.0f, 1.0f, -9.0f));
    CHECK_MSG(kept.farPlane == camera.farPlane, "a box that fits inside the far plane leaves it at the editor camera's own 100 metres");

    const EditorCamera::Framing far = EditorCamera::FrameBoundsFor(camera, glm::vec3(-100.0f, -100.0f, -1100.0f), glm::vec3(100.0f, 100.0f, -900.0f));
    CHECK_MSG(far.farPlane > camera.farPlane, "a wide scene is not clipped by the 100 metres the editor camera starts with");
    CameraComponent farFramed = camera;
    farFramed.position = far.position;
    farFramed.farPlane = far.farPlane;
    for (int corner = 0; corner < 8; ++corner) {
        const glm::vec3 point((corner & 1) ? 100.0f : -100.0f, (corner & 2) ? 100.0f : -100.0f, (corner & 4) ? -900.0f : -1100.0f);
        CHECK_MSG(-inView(farFramed, point).z < far.farPlane, "every corner is inside the grown far plane");
    }
}

static void testFrameBoundsFitsTheOrthographicViewOnItsOwnAxes() {
    CameraComponent camera = planeCamera(false, 10.0f, 2.0f, glm::vec2(0.0f));
    const glm::vec3 lo(-20.0f, -5.0f, -1.0f);
    const glm::vec3 hi(20.0f, 5.0f, 1.0f);
    const EditorCamera::Framing framing = EditorCamera::FrameBoundsFor(camera, lo, hi);

    // Forty wide at an aspect of 2 needs a height of 20; the box is only 10 tall. Both x 1.1.
    CHECK_NEAR(framing.orthoHeight, 22.0f);
    const float radius = glm::length(hi - lo) * 0.5f;
    CHECK_NEAR(framing.position.x, 0.0f);
    CHECK_NEAR(framing.position.y, 0.0f);
    CHECK_MSG(framing.position.z > radius, "the eye stands clear of the whole box");
    CHECK(framing.farPlane >= 3.0f * radius - 1e-3f);

    camera.position = framing.position;
    camera.orthoHeight = framing.orthoHeight;
    camera.farPlane = framing.farPlane;
    const glm::mat4 clip = camera.getProjectionMatrix() * camera.getViewMatrix();
    for (int corner = 0; corner < 8; ++corner) {
        const glm::vec3 point((corner & 1) ? hi.x : lo.x, (corner & 2) ? hi.y : lo.y, (corner & 4) ? hi.z : lo.z);
        const glm::vec4 c = clip * glm::vec4(point, 1.0f);
        CHECK(std::fabs(c.x) <= 1.0f && std::fabs(c.y) <= 1.0f && c.z >= 0.0f && c.z <= 1.0f);
    }

    CHECK_MSG(EditorCamera::FrameBoundsFor(camera, glm::vec3(-1.0e7f), glm::vec3(1.0e7f)).orthoHeight == 5000.0f, "held to the zoom's own ceiling");
}

static void testFrameBoundsLeavesTheCameraAloneForABoxItCannotUse() {
    const CameraComponent camera = poseCamera(glm::vec3(1.0f, 2.0f, 3.0f), -90.0f, 0.0f);
    const float nan = std::numeric_limits<float>::quiet_NaN();
    for (const auto& box : {std::pair<glm::vec3, glm::vec3>{glm::vec3(1.0f), glm::vec3(-1.0f)},
                            std::pair<glm::vec3, glm::vec3>{glm::vec3(nan), glm::vec3(1.0f)}}) {
        const EditorCamera::Framing framing = EditorCamera::FrameBoundsFor(camera, box.first, box.second);
        CHECK(framing.position == camera.position && framing.orthoHeight == camera.orthoHeight && framing.farPlane == camera.farPlane);
    }

    EditorCamera editor;
    editor.FrameBounds(glm::vec3(-500.0f, -1.0f, -500.0f), glm::vec3(500.0f, 1.0f, 500.0f));
    CHECK_MSG(editor.Get().farPlane > 1000.0f, "and the camera applies a frame it can use");
    CHECK_MSG(std::fabs(editor.OrbitDistance() - glm::length(editor.Pivot() - editor.Get().position)) < 1e-3f, "with its pivot ahead of it");
}

// ---- The XY grid -------------------------------------------------------------------------------------------------------

static void testTheGridIsDrawnOnlyWhileEditingInAPlaneViewWhenAsked() {
    const CameraComponent plane = planeCamera(false);
    const CameraComponent perspective;
    int on = 0;
    for (int bits = 0; bits < 16; ++bits) {
        const bool editing = (bits & 1) != 0;
        const bool game = (bits & 2) != 0;
        const bool toggle = (bits & 4) != 0;
        const bool flat = (bits & 8) != 0;
        const bool visible = Placement::GridVisible(editing, game, toggle, flat ? plane : perspective);
        CHECK_MSG(visible == (editing && !game && toggle && flat), "exactly when all four hold");
        on += visible ? 1 : 0;
    }
    CHECK_EQ(on, 1);
}

static void testAGridOfUnitStepsOverATenMetreViewIsTwentyTwoLines() {
    WorldShapes shapes;
    const int count = Placement::EmitXYGrid(shapes, planeCamera(false, 10.0f, 1.0f), glm::vec2(1.0f));
    CHECK_EQ(count, 22);
    CHECK_EQ(shapes.LineCount(), size_t{22});
    CHECK_MSG(shapes.OverlayVertices().empty(), "the depth-tested list: a tile in front of it hides it, as it should");

    size_t verticals = 0;
    size_t horizontals = 0;
    for (const Line& line : linesOf(shapes)) {
        verticals += vertical(line) ? 1 : 0;
        horizontals += horizontal(line) ? 1 : 0;
    }
    CHECK_EQ(verticals, size_t{11});
    CHECK_EQ(horizontals, size_t{11});
}

static void testTheLinesLieOnTheLatticeOfThePerAxisStep() {
    WorldShapes shapes;
    const int count = Placement::EmitXYGrid(shapes, planeCamera(false, 10.0f, 1.0f), glm::vec2(2.0f, 0.5f));
    size_t verticals = 0;
    size_t horizontals = 0;
    for (const Line& line : linesOf(shapes)) {
        if (vertical(line)) {
            ++verticals;
            CHECK_MSG(std::fabs(line.a.x / 2.0f - std::round(line.a.x / 2.0f)) < 1e-4f, "x on the lattice of 2");
        }
        if (horizontal(line)) {
            ++horizontals;
            CHECK_MSG(std::fabs(line.a.y / 0.5f - std::round(line.a.y / 0.5f)) < 1e-4f, "y on the lattice of 0.5");
        }
    }
    CHECK_EQ(verticals, size_t{5});
    CHECK_EQ(horizontals, size_t{21});
    CHECK_EQ(count, 26);
}

static void testTheLatticeIsTheWorldsNotTheViews() {
    // The lattice is the world's, not the view's: panning must not drag the lines with the camera.
    WorldShapes shapes;
    Placement::EmitXYGrid(shapes, planeCamera(false, 10.0f, 1.0f, glm::vec2(0.5f, 0.0f)), glm::vec2(1.0f));
    bool sawHalf = false;
    size_t verticals = 0;
    bool sawFive = false;
    for (const Line& line : linesOf(shapes)) {
        if (vertical(line)) {
            ++verticals;
            CHECK_MSG(std::fabs(line.a.x - std::round(line.a.x)) < 1e-4f, "whole numbers, though the camera is at 0.5");
            sawHalf = sawHalf || std::fabs(line.a.x - 0.5f) < 1e-4f;
            sawFive = sawFive || line.a.x == 5.0f;
        }
    }
    CHECK(!sawHalf);
    CHECK_MSG(verticals > 5 && sawFive, "the premise: there are lines, and the view (-4.5 to 5.5) reaches x = 5");
}

static void testTheGridIsThinnedUntilItFitsUnderTheCap() {
    WorldShapes shapes;
    // 200 metres across at a step of 1 is 201 lines an axis: doubled to 2 (101), then 4 (51).
    const int count = Placement::EmitXYGrid(shapes, planeCamera(false, 200.0f, 1.0f), glm::vec2(1.0f));
    std::set<float> columns;
    for (const Line& line : linesOf(shapes)) {
        if (vertical(line)) columns.insert(line.a.x);
    }
    CHECK_EQ(columns.size(), size_t{51});
    for (const float x : columns) CHECK_MSG(std::fabs(std::fmod(std::fabs(x), 4.0f)) < 1e-4f, "multiples of the doubled step");
    CHECK_EQ(count, 102);

    // The extreme the cap is for: a view five kilometres across with a step of a millimetre.
    WorldShapes wide;
    const int many = Placement::EmitXYGrid(wide, planeCamera(false, 5000.0f, 16.0f / 9.0f), glm::vec2(0.001f));
    CHECK_MSG(many > 0 && many <= 2 * Placement::kGridMaxLinesPerAxis, "at most the cap on each axis");
    CHECK_EQ(wide.LineCount(), static_cast<size_t>(many));
    CHECK_EQ(wide.DroppedVertices(), size_t{0});
}

static void testTheAxesAreColouredAndEveryTenthLineIsHeavier() {
    WorldShapes shapes;
    Placement::EmitXYGrid(shapes, planeCamera(false, 30.0f, 1.0f), glm::vec2(1.0f));
    float alphaAtNine = -1.0f;
    float alphaAtTen = -1.0f;
    float alphaAtEleven = -1.0f;
    bool sawYAxis = false;
    bool sawXAxis = false;
    for (const Line& line : linesOf(shapes)) {
        if (vertical(line) && line.a.x == 0.0f) {
            sawYAxis = true;
            CHECK_MSG(line.colour.g > line.colour.r && line.colour.g > line.colour.b, "the line x = 0 is the Y axis, green");
        } else if (horizontal(line) && line.a.y == 0.0f) {
            sawXAxis = true;
            CHECK_MSG(line.colour.r > line.colour.g && line.colour.r > line.colour.b, "the line y = 0 is the X axis, red");
        } else {
            CHECK_MSG(line.colour.r == line.colour.g && line.colour.g == line.colour.b, "everything else is grey");
        }
        if (vertical(line) && line.a.x == 9.0f) alphaAtNine = line.colour.a;
        if (vertical(line) && line.a.x == 10.0f) alphaAtTen = line.colour.a;
        if (vertical(line) && line.a.x == 11.0f) alphaAtEleven = line.colour.a;
    }
    CHECK(sawXAxis && sawYAxis);
    CHECK_MSG(alphaAtTen > alphaAtNine && alphaAtTen > alphaAtEleven, "the tenth line stands out");
    CHECK(alphaAtNine == alphaAtEleven);
}

static void testTheGridLiesAHairTowardTheCamera() {
    WorldShapes front;
    Placement::EmitXYGrid(front, planeCamera(false), glm::vec2(1.0f));
    for (const auto& vertex : front.Vertices()) CHECK(vertex.position.z == Placement::kGridZOffset);

    WorldShapes back;
    Placement::EmitXYGrid(back, planeCamera(true), glm::vec2(1.0f));
    CHECK(!back.Vertices().empty());
    for (const auto& vertex : back.Vertices()) CHECK(vertex.position.z == -Placement::kGridZOffset);
}

static void testNothingIsEmittedForAViewThatIsNotAPlane() {
    WorldShapes shapes;
    CHECK_EQ(Placement::EmitXYGrid(shapes, CameraComponent{}, glm::vec2(1.0f)), 0);

    CameraComponent tilted = planeCamera(false);
    tilted.pitch = 5.0f;
    tilted.updateCameraVectors();
    CHECK_EQ(Placement::EmitXYGrid(shapes, tilted, glm::vec2(1.0f)), 0);

    const float nan = std::numeric_limits<float>::quiet_NaN();
    CameraComponent broken = planeCamera(false);
    broken.orthoHeight = nan;
    CHECK_EQ(Placement::EmitXYGrid(shapes, broken, glm::vec2(1.0f)), 0);
    broken = planeCamera(false);
    broken.position.x = nan;
    CHECK_EQ(Placement::EmitXYGrid(shapes, broken, glm::vec2(1.0f)), 0);
    broken = planeCamera(false);
    broken.orthoHeight = 0.0f;
    CHECK_EQ(Placement::EmitXYGrid(shapes, broken, glm::vec2(1.0f)), 0);
    CHECK(shapes.Empty());

    CHECK_MSG(Placement::EmitXYGrid(shapes, planeCamera(false, 10.0f, 1.0f), glm::vec2(nan, -3.0f)) == 22, "a step that is no step is 1");
}

// ---- Where a drop lands ------------------------------------------------------------------------------------------------

static void testARayMeetsAPlaneOnlyAheadOfItsOrigin() {
    float t = -1.0f;
    CHECK(Placement::RayPlane(glm::vec3(0.0f, 5.0f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f), glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f), t));
    CHECK_NEAR(t, 5.0f);
    CHECK_MSG(!Placement::RayPlane(glm::vec3(0.0f, 5.0f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f), t), "parallel");
    CHECK_MSG(!Placement::RayPlane(glm::vec3(0.0f, -5.0f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f), glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f), t),
              "behind a perspective eye");
    CHECK_MSG(!Placement::RayPlane(glm::vec3(0.0f, 0.0f, -5.0f), glm::vec3(0.0f, 0.0f, -1.0f), glm::vec3(0.0f), glm::vec3(0.0f, 0.0f, 1.0f), t),
              "behind an orthographic one, whose rays are all parallel");
    CHECK_MSG(Placement::RayPlane(glm::vec3(0.0f, 0.0f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f), glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f), t) && t == 0.0f,
              "an origin on the plane is at t = 0");
    const float nan = std::numeric_limits<float>::quiet_NaN();
    CHECK(!Placement::RayPlane(glm::vec3(nan), glm::vec3(0.0f, -1.0f, 0.0f), glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f), t));
    CHECK(!Placement::RayPlane(glm::vec3(0.0f, 5.0f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f), glm::vec3(0.0f), glm::vec3(0.0f), t));
}

static Ray rayFrom(const glm::vec3& origin, const glm::vec3& direction) { return Ray{origin, glm::normalize(direction)}; }

static void testTheNearerSurfaceWinsThenTheGroundThenThePointAhead() {
    CameraComponent camera;
    camera.position = glm::vec3(0.0f, 5.0f, 0.0f);
    const Ray down = rayFrom(camera.position, glm::vec3(0.0f, -1.0f, -1.0f));

    Placement::DropSurface collider;
    collider.hit = true;
    collider.point = camera.position + down.direction * 3.0f;
    collider.normal = glm::vec3(0.0f, 0.0f, 1.0f);
    Placement::DropSurface bounds;
    bounds.hit = true;
    bounds.point = camera.position + down.direction * 5.0f;

    Placement::DropPoint chosen = Placement::ChooseDropPoint(camera, down, collider, bounds);
    CHECK(chosen.source == Placement::DropSource::Collider);
    CHECK(near3(chosen.point, collider.point, 1e-5f) && near3(chosen.normal, glm::vec3(0.0f, 0.0f, 1.0f), 1e-6f));

    bounds.point = camera.position + down.direction * 2.0f;
    chosen = Placement::ChooseDropPoint(camera, down, collider, bounds);
    CHECK_MSG(chosen.source == Placement::DropSource::Bounds, "a plain mesh standing on a floor is hit before the floor");

    bounds.point = collider.point;
    chosen = Placement::ChooseDropPoint(camera, down, collider, bounds);
    CHECK_MSG(chosen.source == Placement::DropSource::Collider, "a tie goes to the collider");

    chosen = Placement::ChooseDropPoint(camera, down, Placement::DropSurface{}, Placement::DropSurface{});
    CHECK(chosen.source == Placement::DropSource::Plane);
    CHECK_MSG(near3(chosen.point, glm::vec3(0.0f, 0.0f, -5.0f), 1e-4f), "the ground y = 0 where the ray meets it");
    CHECK(near3(chosen.normal, glm::vec3(0.0f, 1.0f, 0.0f), 1e-6f));

    const Ray up = rayFrom(camera.position, glm::vec3(0.0f, 1.0f, 0.0f));
    chosen = Placement::ChooseDropPoint(camera, up, Placement::DropSurface{}, Placement::DropSurface{});
    CHECK_MSG(chosen.source == Placement::DropSource::Ahead && near3(chosen.point, glm::vec3(0.0f, 11.0f, 0.0f), 1e-4f), "looking at the sky: six ahead");
    chosen = Placement::ChooseDropPoint(camera, up, Placement::DropSurface{}, Placement::DropSurface{}, 2.0f);
    CHECK(near3(chosen.point, glm::vec3(0.0f, 7.0f, 0.0f), 1e-4f));

    const float nan = std::numeric_limits<float>::quiet_NaN();
    chosen = Placement::ChooseDropPoint(camera, Ray{glm::vec3(nan), glm::vec3(0.0f, -1.0f, 0.0f)}, Placement::DropSurface{}, Placement::DropSurface{});
    CHECK_MSG(chosen.source == Placement::DropSource::Ahead && near3(chosen.point, camera.position + camera.front * 6.0f, 1e-4f),
              "a ray that is not a ray lands in front of the camera");
}

static void testAPlaneViewDropsOnTheViewsOwnPlaneWhateverIsInTheWay() {
    const CameraComponent front = planeCamera(false, 10.0f, 1.0f, glm::vec2(2.0f, 3.0f));
    Placement::DropSurface collider;
    collider.hit = true;
    collider.point = glm::vec3(2.0f, 3.0f, 0.5f);
    const Ray ray{glm::vec3(2.5f, 3.5f, 10.0f), glm::vec3(0.0f, 0.0f, -1.0f)};

    const Placement::DropPoint dropped = Placement::ChooseDropPoint(front, ray, collider, collider);
    CHECK_MSG(dropped.source == Placement::DropSource::Plane, "a collider whose face is at z = 0.5 is not where a 2D author means");
    CHECK(near3(dropped.point, glm::vec3(2.5f, 3.5f, 0.0f), 1e-5f));
    CHECK(near3(dropped.normal, glm::vec3(0.0f, 0.0f, 1.0f), 1e-6f));

    const CameraComponent back = planeCamera(true);
    const Placement::DropPoint behind = Placement::ChooseDropPoint(back, Ray{glm::vec3(1.0f, 2.0f, -10.0f), glm::vec3(0.0f, 0.0f, 1.0f)}, {}, {});
    CHECK(near3(behind.normal, glm::vec3(0.0f, 0.0f, -1.0f), 1e-6f));

    // The camera has been flown to the far side of the plane, looking away from it: the plane is behind the eye, and the author still means it.
    CameraComponent past = planeCamera(false);
    past.position.z = -5.0f;
    const Placement::DropPoint missed = Placement::ChooseDropPoint(past, Ray{glm::vec3(1.0f, 2.0f, -5.0f), glm::vec3(0.0f, 0.0f, -1.0f)}, {}, {});
    CHECK_MSG(missed.source == Placement::DropSource::Plane && near3(missed.point, glm::vec3(1.0f, 2.0f, 0.0f), 1e-5f),
              "the ray's own x and y on the plane, whichever side of it the eye is");
}

static void testASnappedDropKeepsTheAxisTheSurfaceLiesOn() {
    const glm::vec3 step(1.0f);
    const glm::vec3 ground = Placement::SnapDrop(glm::vec3(1.4f, 0.02f, -2.6f), glm::vec3(0.0f, 1.0f, 0.0f), step);
    CHECK_NEAR(ground.x, 1.0f);
    CHECK_NEAR(ground.z, -3.0f);
    CHECK_MSG(sameBits(ground.y, 0.02f), "the ground's own height is not rounded off it");

    const glm::vec3 wall = Placement::SnapDrop(glm::vec3(0.98f, 2.4f, 3.6f), glm::vec3(-1.0f, 0.0f, 0.0f), step);
    CHECK_MSG(sameBits(wall.x, 0.98f), "a wall keeps its own depth");
    CHECK_NEAR(wall.y, 2.0f);
    CHECK_NEAR(wall.z, 4.0f);

    const glm::vec3 slope = Placement::SnapDrop(glm::vec3(1.4f, 0.6f, -2.6f), glm::normalize(glm::vec3(0.7f, 0.7f, 0.0f)), step);
    CHECK_MSG(near3(slope, glm::vec3(1.0f, 1.0f, -3.0f), 1e-5f), "a surface along no axis rounds all three");

    const glm::vec3 stepped = Placement::SnapDrop(glm::vec3(1.4f, 0.0f, 3.1f), glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.5f, 1.0f, 2.0f));
    CHECK_NEAR(stepped.x, 1.5f);
    CHECK_NEAR(stepped.z, 4.0f);
    CHECK_MSG(sameBits(Placement::SnapDrop(glm::vec3(1.4f, 0.0f, 3.1f), glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.0f)).x, 1.4f), "no step, no rounding");
}

static void testTheEntryFaceOfABoxIsTheSlabTheRayEntersLast() {
    const glm::vec3 lo(-1.0f);
    const glm::vec3 hi(1.0f);
    CHECK(near3(Placement::AabbEntryNormal(glm::vec3(5.0f, 0.0f, 0.0f), glm::vec3(-1.0f, 0.0f, 0.0f), lo, hi), glm::vec3(1.0f, 0.0f, 0.0f), 1e-6f));
    CHECK(near3(Placement::AabbEntryNormal(glm::vec3(0.0f, 0.0f, -5.0f), glm::vec3(0.0f, 0.0f, 1.0f), lo, hi), glm::vec3(0.0f, 0.0f, -1.0f), 1e-6f));
    CHECK_MSG(near3(Placement::AabbEntryNormal(glm::vec3(1.5f, 5.0f, 0.0f), glm::vec3(-0.2f, -1.0f, 0.0f), lo, hi), glm::vec3(0.0f, 1.0f, 0.0f), 1e-6f),
              "a steep ray lands on the top");
    CHECK_MSG(near3(Placement::AabbEntryNormal(glm::vec3(2.0f, 5.0f, 0.0f), glm::vec3(-0.2f, -1.0f, 0.0f), lo, hi), glm::vec3(1.0f, 0.0f, 0.0f), 1e-6f),
              "a shallower one lands on the side");
    CHECK_MSG(near3(Placement::AabbEntryNormal(glm::vec3(0.0f), glm::vec3(1.0f, 0.0f, 0.0f), lo, hi), glm::vec3(0.0f, 1.0f, 0.0f), 1e-6f), "from inside: up");
    CHECK_MSG(near3(Placement::AabbEntryNormal(glm::vec3(5.0f, 5.0f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f), lo, hi), glm::vec3(0.0f, 1.0f, 0.0f), 1e-6f), "a miss: up");
}

// ---- What a drop does to the registry ------------------------------------------------------------------------------------

static void testOnlyThreeKindsOfPayloadArePlaced() {
    Placement::AssetKind kind = Placement::AssetKind::Mesh;
    CHECK(Placement::AssetKindForPayload("SUPERSONIC_PREFAB", kind) && kind == Placement::AssetKind::Prefab);
    CHECK(Placement::AssetKindForPayload("SUPERSONIC_MESH", kind) && kind == Placement::AssetKind::Mesh);
    CHECK(Placement::AssetKindForPayload("SUPERSONIC_TEXTURE", kind) && kind == Placement::AssetKind::Texture);
    CHECK(!Placement::AssetKindForPayload("SUPERSONIC_AUDIO", kind));
    CHECK(!Placement::AssetKindForPayload("SUPERSONIC_MATERIAL", kind));
    CHECK(!Placement::AssetKindForPayload("SUPERSONIC_SCENE", kind));
    CHECK(!Placement::AssetKindForPayload("", kind));
    CHECK(!Placement::AssetKindForPayload(nullptr, kind));
}

static void testADroppedMeshBecomesAnEntityThatImportsItsMaterial() {
    entt::registry registry;
    EntityIds::Attach(registry);
    const Placement::PlaceResult placed = Placement::PlaceAsset(registry, Placement::AssetKind::Mesh, "assets/models/Crate.glb", glm::vec3(1.0f, 2.0f, 3.0f));
    CHECK(placed.ok && registry.valid(placed.entity));
    if (!placed.ok) return;

    CHECK(registry.get<TagComponent>(placed.entity).tag == "Crate");
    CHECK(registry.get<TransformComponent>(placed.entity).position == glm::vec3(1.0f, 2.0f, 3.0f));
    CHECK(registry.get<TransformComponent>(placed.entity).scale == glm::vec3(1.0f));
    const auto& mesh = registry.get<MeshComponent>(placed.entity);
    CHECK(mesh.filePath == "assets/models/Crate.glb");
    CHECK_MSG(mesh.primitiveType.empty(), "the primitive is cleared, or the cube keeps being drawn");
    CHECK(mesh.importMaterialOnResolve);
    CHECK(registry.all_of<MaterialComponent>(placed.entity) && registry.all_of<RenderableComponent>(placed.entity));
    CHECK_MSG(!registry.all_of<HierarchyComponent>(placed.entity), "placed at the root of the scene");
    CHECK_MSG(registry.all_of<IdComponent>(placed.entity), "a registry that numbers its entities numbers this one");

    bool found = false;
    for (const CollectedAssetRef& ref : AssetRefs::Collect(registry)) found = found || ref.path == "assets/models/Crate.glb";
    CHECK_MSG(found, "AssetRefs enumerates the placed entity's file like any other, so X4's prefetch needs no new row");
}

static void testADroppedTextureBecomesAnUnlitTransparentQuad() {
    entt::registry registry;
    const Placement::PlaceResult placed = Placement::PlaceAsset(registry, Placement::AssetKind::Texture, "assets/textures/hero.png", glm::vec3(4.0f, 5.0f, 0.0f));
    CHECK(placed.ok && registry.valid(placed.entity));
    if (!placed.ok) return;

    CHECK(registry.get<TagComponent>(placed.entity).tag == "hero");
    CHECK(registry.get<TransformComponent>(placed.entity).position == glm::vec3(4.0f, 5.0f, 0.0f));
    CHECK(registry.get<MeshComponent>(placed.entity).primitiveType == "Quad");
    CHECK(registry.get<MeshComponent>(placed.entity).filePath.empty());
    const auto& material = registry.get<MaterialComponent>(placed.entity);
    CHECK(material.albedoTexturePath == "assets/textures/hero.png");
    CHECK(material.unlit && material.transparent && material.clampToEdge);
    CHECK(material.blend == MaterialComponent::BlendMode::Alpha);
    CHECK(registry.all_of<RenderableComponent>(placed.entity));
    CHECK_MSG(!registry.all_of<IdComponent>(placed.entity), "a registry that numbers nothing gets no id (the feature is opt-in)");

    bool found = false;
    for (const CollectedAssetRef& ref : AssetRefs::Collect(registry)) found = found || ref.path == "assets/textures/hero.png";
    CHECK(found);
}

// The sprite takes the picture's shape: the longer side stays one unit and the other shrinks. Only the file's header is read; one that cannot be read gives the square.
static void testADroppedTextureTakesThePicturesShape() {
    const auto writeTga = [](const std::string& path, int width, int height) {
        std::ofstream out(path, std::ios::binary);
        const unsigned char header[18] = {0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                                          static_cast<unsigned char>(width & 0xff), static_cast<unsigned char>(width >> 8),
                                          static_cast<unsigned char>(height & 0xff), static_cast<unsigned char>(height >> 8), 32, 0x28};
        out.write(reinterpret_cast<const char*>(header), sizeof(header));
        const std::vector<char> pixels(static_cast<size_t>(width) * static_cast<size_t>(height) * 4, 0x7f);
        out.write(pixels.data(), static_cast<std::streamsize>(pixels.size()));
    };
    const auto scaleFor = [](const std::string& path) {
        entt::registry registry;
        const Placement::PlaceResult placed = Placement::PlaceAsset(registry, Placement::AssetKind::Texture, path, glm::vec3(0.0f));
        CHECK_MSG(placed.ok, "placed: " + path);
        return placed.ok ? registry.get<TransformComponent>(placed.entity).scale : glm::vec3(0.0f);
    };
    SceneFile wide("test_camera_wide.tga");
    SceneFile tall("test_camera_tall.tga");
    SceneFile square("test_camera_square.tga");
    SceneFile broken("test_camera_broken.png");
    writeTga(wide.path, 4, 2);
    writeTga(tall.path, 2, 8);
    writeTga(square.path, 3, 3);
    std::ofstream(broken.path, std::ios::binary) << "not a picture";
    CHECK_MSG(scaleFor(wide.path) == glm::vec3(1.0f, 0.5f, 1.0f), "a picture twice as wide as high is half as high");
    CHECK_MSG(scaleFor(tall.path) == glm::vec3(0.25f, 1.0f, 1.0f), "a picture four times as high as wide is a quarter as wide");
    CHECK_MSG(scaleFor(square.path) == glm::vec3(1.0f), "a square picture is the unit quad");
    CHECK_MSG(scaleFor(broken.path) == glm::vec3(1.0f), "a file that is no picture is still placed, square");
    CHECK_MSG(scaleFor("no/such/picture.png") == glm::vec3(1.0f), "and so is one that is not there");
}

static void testADroppedPrefabIsPlacedAtThePointAndAMissingOneIsRefused() {
    entt::registry authoring;
    const entt::entity source = authoring.create();
    authoring.emplace<TagComponent>(source, "Crate");
    authoring.emplace<TransformComponent>(source).position = glm::vec3(9.0f, 9.0f, 9.0f);
    SceneFile file("test_camera_placement.prefab");
    CHECK(PrefabSerializer::SavePrefab(authoring, source, file.path).ok);
    PrefabSerializer::ClearCache();

    entt::registry registry;
    const Placement::PlaceResult placed = Placement::PlaceAsset(registry, Placement::AssetKind::Prefab, file.path, glm::vec3(1.0f, 2.0f, 3.0f));
    CHECK(placed.ok && registry.valid(placed.entity));
    if (placed.ok) {
        CHECK(registry.get<TagComponent>(placed.entity).tag == "Crate");
        CHECK_MSG(registry.get<TransformComponent>(placed.entity).position == glm::vec3(1.0f, 2.0f, 3.0f), "at the point, not where it was saved");
    }

    const size_t before = registry.view<TransformComponent>().size();
    const Placement::PlaceResult missing = Placement::PlaceAsset(registry, Placement::AssetKind::Prefab, "no/such/file.prefab", glm::vec3(0.0f));
    CHECK(!missing.ok && missing.entity == entt::null && !missing.message.empty());
    CHECK_EQ(registry.view<TransformComponent>().size(), before);
}

static void testADropIsOneUndoStep() {
    entt::registry registry;
    const entt::entity other = registry.create();
    registry.emplace<TagComponent>(other, "Other");
    registry.emplace<TransformComponent>(other);

    EditHistory history;
    history.Reset(registry);
    const size_t before = registry.view<TagComponent>().size();

    const Placement::PlaceResult placed = Placement::PlaceAsset(registry, Placement::AssetKind::Mesh, "assets/models/Crate.glb", glm::vec3(1.0f));
    CHECK(placed.ok);
    CHECK_MSG(history.CommitIfChanged(registry), "the placement is a change");
    CHECK_EQ(history.UndoDepth(), size_t{1});
    CHECK_EQ(registry.view<TagComponent>().size(), before + 1);

    CHECK(history.Undo(registry));
    CHECK_EQ(registry.view<TagComponent>().size(), before);
    CHECK(history.Redo(registry));
    CHECK_EQ(registry.view<TagComponent>().size(), before + 1);
}

static entt::entity addBoxCollider(entt::registry& registry, const glm::vec3& position, const glm::vec3& size, bool trigger = false) {
    const entt::entity entity = registry.create();
    registry.emplace<TransformComponent>(entity).position = position;
    auto& box = registry.emplace<BoxColliderComponent>(entity);
    box.size = size;
    box.isTrigger = trigger;
    return entity;
}

static entt::entity addDrawn(entt::registry& registry, const glm::vec3& position, const glm::vec3& scale = glm::vec3(1.0f)) {
    const entt::entity entity = registry.create();
    auto& transform = registry.emplace<TransformComponent>(entity);
    transform.position = position;
    transform.scale = scale;
    registry.emplace<RenderableComponent>(entity);
    return entity;
}

static void testWorldBoundsAreTheRenderBoundsElseTheColliders() {
    entt::registry registry;
    const entt::entity mesh = addDrawn(registry, glm::vec3(2.0f, 3.0f, 4.0f), glm::vec3(2.0f));
    glm::vec3 lo, hi;
    CHECK(Placement::WorldBounds(registry, mesh, lo, hi));
    CHECK(near3(lo, glm::vec3(1.0f, 2.0f, 3.0f), 1e-5f) && near3(hi, glm::vec3(3.0f, 4.0f, 5.0f), 1e-5f));

    const entt::entity volume = addBoxCollider(registry, glm::vec3(0.0f), glm::vec3(2.0f), true);
    registry.get<BoxColliderComponent>(volume).center = glm::vec3(0.0f, 1.0f, 0.0f);
    CHECK(Placement::WorldBounds(registry, volume, lo, hi));
    CHECK_MSG(near3(lo, glm::vec3(-1.0f, 0.0f, -1.0f), 1e-5f) && near3(hi, glm::vec3(1.0f, 2.0f, 1.0f), 1e-5f), "a collider-only entity, at its centre offset");

    const entt::entity both = addDrawn(registry, glm::vec3(0.0f));
    registry.emplace<BoxColliderComponent>(both).size = glm::vec3(10.0f);
    CHECK(Placement::WorldBounds(registry, both, lo, hi));
    CHECK_MSG(near3(hi, glm::vec3(0.5f), 1e-5f), "what is drawn wins over the collider around it");

    const entt::entity empty = registry.create();
    registry.emplace<TransformComponent>(empty);
    CHECK(!Placement::WorldBounds(registry, empty, lo, hi));
    CHECK(!Placement::WorldBounds(registry, entt::null, lo, hi));
}

static void testTheSceneBoundsAreTheUnionOfWhatIsDrawnAndSwitchedOn() {
    entt::registry registry;
    glm::vec3 lo(7.0f);
    glm::vec3 hi(7.0f);
    CHECK_MSG(!Placement::SceneBounds(registry, lo, hi), "nothing in the scene has a box");
    CHECK_MSG(lo == glm::vec3(7.0f) && hi == glm::vec3(7.0f), "and the outputs are left alone");

    addDrawn(registry, glm::vec3(-10.0f, 0.0f, 0.0f));
    addDrawn(registry, glm::vec3(0.0f, 20.0f, 0.0f));
    const entt::entity bare = registry.create();
    registry.emplace<TransformComponent>(bare).position = glm::vec3(500.0f);
    const entt::entity off = addDrawn(registry, glm::vec3(1000.0f, 0.0f, 0.0f));
    CHECK(Activation::SetActive(registry, off, false));

    CHECK(Placement::SceneBounds(registry, lo, hi));
    CHECK_MSG(near3(lo, glm::vec3(-10.5f, -0.5f, -0.5f), 1e-5f), "the low corner of the drawn things");
    CHECK_MSG(near3(hi, glm::vec3(0.5f, 20.5f, 0.5f), 1e-5f), "the high corner: neither the bare entity at 500 nor the switched-off one at 1000 counts");
}

static void testTheSelectionCentreIsTheBoundsCentreElseTheOrigin() {
    entt::registry registry;
    glm::vec3 centre(0.0f);
    const entt::entity mesh = addDrawn(registry, glm::vec3(2.0f, 3.0f, 4.0f), glm::vec3(2.0f));
    CHECK(Placement::SelectionCentre(registry, mesh, centre) && near3(centre, glm::vec3(2.0f, 3.0f, 4.0f), 1e-5f));

    const entt::entity empty = registry.create();
    registry.emplace<TransformComponent>(empty).position = glm::vec3(1.0f, 2.0f, 3.0f);
    CHECK(Placement::SelectionCentre(registry, empty, centre) && near3(centre, glm::vec3(1.0f, 2.0f, 3.0f), 1e-6f));

    const entt::entity lost = registry.create();
    registry.emplace<TransformComponent>(lost).position = glm::vec3(std::numeric_limits<float>::quiet_NaN());
    CHECK(!Placement::SelectionCentre(registry, lost, centre));
    CHECK(!Placement::SelectionCentre(registry, registry.create(), centre));
}

static void testADropUnderTheCursorFindsTheColliderThenTheMeshThenTheGround() {
    entt::registry registry;
    const entt::entity floor = addBoxCollider(registry, glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(20.0f, 1.0f, 20.0f));
    const entt::entity trigger = addBoxCollider(registry, glm::vec3(-4.0f, 1.0f, 0.0f), glm::vec3(2.0f), true);
    const entt::entity mesh = addDrawn(registry, glm::vec3(4.0f, 1.0f, 0.0f));
    TransformSystem::UpdateWorldTransforms(registry);
    (void)trigger;

    CameraComponent camera;
    camera.position = glm::vec3(0.0f, 10.0f, 0.0f);

    const Placement::DropPoint onFloor = Placement::DropPointUnderRay(registry, camera, Ray{glm::vec3(0.3f, 10.0f, 0.2f), glm::vec3(0.0f, -1.0f, 0.0f)}, false, glm::vec3(1.0f));
    CHECK(onFloor.source == Placement::DropSource::Collider);
    CHECK(near3(onFloor.point, glm::vec3(0.3f, 0.0f, 0.2f), 1e-4f) && near3(onFloor.normal, glm::vec3(0.0f, 1.0f, 0.0f), 1e-4f));

    const Placement::DropPoint snapped = Placement::DropPointUnderRay(registry, camera, Ray{glm::vec3(0.3f, 10.0f, 0.2f), glm::vec3(0.0f, -1.0f, 0.0f)}, true, glm::vec3(1.0f));
    CHECK_MSG(near3(snapped.point, glm::vec3(0.0f, 0.0f, 0.0f), 1e-4f), "rounded on the floor's own plane");

    const Placement::DropPoint overTrigger = Placement::DropPointUnderRay(registry, camera, Ray{glm::vec3(-4.0f, 10.0f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f)}, false, glm::vec3(1.0f));
    CHECK_MSG(overTrigger.source == Placement::DropSource::Collider && std::fabs(overTrigger.point.y) < 1e-4f, "a trigger volume is not a surface: the floor under it is");

    const Placement::DropPoint onMesh = Placement::DropPointUnderRay(registry, camera, Ray{glm::vec3(4.0f, 10.0f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f)}, false, glm::vec3(1.0f));
    CHECK_MSG(onMesh.source == Placement::DropSource::Bounds, "a plain mesh over the floor is nearer than the floor");
    CHECK(near3(onMesh.point, glm::vec3(4.0f, 1.5f, 0.0f), 1e-4f) && near3(onMesh.normal, glm::vec3(0.0f, 1.0f, 0.0f), 1e-6f));

    const Placement::DropPoint ignored = Placement::DropPointUnderRay(registry, camera, Ray{glm::vec3(4.0f, 10.0f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f)}, false, glm::vec3(1.0f), mesh);
    CHECK_MSG(ignored.source == Placement::DropSource::Collider, "an ignored entity is not hit, and not looked for behind");

    const Placement::DropPoint ground = Placement::DropPointUnderRay(registry, camera, Ray{glm::vec3(0.0f, 10.0f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f)}, false, glm::vec3(1.0f), floor);
    CHECK_MSG(ground.source == Placement::DropSource::Plane && std::fabs(ground.point.y) < 1e-6f, "with the floor ignored, the ground plane");

    const Placement::DropPoint sky = Placement::DropPointUnderRay(registry, camera, Ray{glm::vec3(0.0f, 10.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f)}, false, glm::vec3(1.0f));
    CHECK(sky.source == Placement::DropSource::Ahead);
}

static void testAPlaneViewNeverAsksTheWorldWhatIsUnderTheCursor() {
    entt::registry registry;
    addBoxCollider(registry, glm::vec3(0.0f, 0.0f, 0.0f), glm::vec3(4.0f, 4.0f, 1.0f));
    TransformSystem::UpdateWorldTransforms(registry);
    const CameraComponent camera = planeCamera(false);
    const Placement::DropPoint dropped = Placement::DropPointUnderRay(registry, camera, Ray{glm::vec3(0.5f, 0.5f, 10.0f), glm::vec3(0.0f, 0.0f, -1.0f)}, false, glm::vec3(1.0f));
    CHECK(dropped.source == Placement::DropSource::Plane);
    CHECK_MSG(near3(dropped.point, glm::vec3(0.5f, 0.5f, 0.0f), 1e-5f), "z = 0, not the collider's face at z = 0.5");

    const Placement::DropPoint snapped = Placement::DropPointUnderRay(registry, camera, Ray{glm::vec3(0.6f, -2.4f, 10.0f), glm::vec3(0.0f, 0.0f, -1.0f)}, true, glm::vec3(1.0f));
    CHECK(near3(snapped.point, glm::vec3(1.0f, -2.0f, 0.0f), 1e-5f));
}

static void testDropToGroundRestsTheBottomOnTheFirstColliderBelow() {
    entt::registry registry;
    addBoxCollider(registry, glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(20.0f, 1.0f, 20.0f));
    const entt::entity crate = addDrawn(registry, glm::vec3(0.0f, 5.0f, 0.0f));
    registry.emplace<BoxColliderComponent>(crate);
    TransformSystem::UpdateWorldTransforms(registry);

    CHECK_MSG(Placement::DropToGround(registry, crate), "its own collider does not stop it");
    CHECK_NEAR(registry.get<TransformComponent>(crate).position.y, 0.5f);
    CHECK_MSG(registry.get<TransformComponent>(crate).position.x == 0.0f && registry.get<TransformComponent>(crate).position.z == 0.0f, "straight down");

    CHECK_MSG(!Placement::DropToGround(registry, crate), "already resting: nothing to do");
    CHECK_NEAR(registry.get<TransformComponent>(crate).position.y, 0.5f);

    // A shelf under it.
    addBoxCollider(registry, glm::vec3(0.0f, 1.5f, 0.0f), glm::vec3(4.0f, 1.0f, 4.0f));
    registry.get<TransformComponent>(crate).position.y = 8.0f;
    TransformSystem::UpdateWorldTransforms(registry);
    CHECK(Placement::DropToGround(registry, crate));
    CHECK_NEAR(registry.get<TransformComponent>(crate).position.y, 2.5f);
}

static void testDropToGroundFallsBackToTheGroundPlaneAndNeverLifts() {
    entt::registry registry;
    const entt::entity crate = addDrawn(registry, glm::vec3(0.0f, 5.0f, 0.0f));
    TransformSystem::UpdateWorldTransforms(registry);
    CHECK(Placement::DropToGround(registry, crate));
    CHECK_MSG(std::fabs(registry.get<TransformComponent>(crate).position.y - 0.5f) < 1e-4f, "nothing below: it rests on y = 0");

    registry.get<TransformComponent>(crate).position.y = -3.0f;
    TransformSystem::UpdateWorldTransforms(registry);
    CHECK_MSG(!Placement::DropToGround(registry, crate), "below the ground is not 'down to the ground'");
    CHECK_NEAR(registry.get<TransformComponent>(crate).position.y, -3.0f);

    const entt::entity nothing = registry.create();
    registry.emplace<TransformComponent>(nothing).position.y = 7.0f;
    CHECK_MSG(!Placement::DropToGround(registry, nothing), "no bounds, no bottom");
    CHECK(registry.get<TransformComponent>(nothing).position.y == 7.0f);
}

static void testDropToGroundMovesAChildByTheWorldMoveRunBackThroughItsParent() {
    entt::registry registry;
    addBoxCollider(registry, glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(20.0f, 1.0f, 20.0f));
    const entt::entity parent = registry.create();
    registry.emplace<TransformComponent>(parent).position = glm::vec3(0.0f, 10.0f, 0.0f);
    const entt::entity child = addDrawn(registry, glm::vec3(0.0f, 1.0f, 0.0f));
    TransformSystem::SetParent(registry, child, parent);
    TransformSystem::UpdateWorldTransforms(registry);

    CHECK(Placement::DropToGround(registry, child));
    CHECK_MSG(registry.get<TransformComponent>(parent).position == glm::vec3(0.0f, 10.0f, 0.0f), "the parent is where it was");
    CHECK_MSG(std::fabs(registry.get<TransformComponent>(child).position.y - (0.5f - 10.0f)) < 1e-3f, "the child's local position is what puts its world bottom on the floor");
    TransformSystem::UpdateWorldTransforms(registry);
    CHECK(std::fabs(TransformSystem::GetWorldMatrix(registry, child)[3].y - 0.5f) < 1e-3f);
}

// ====================================================================================================================
// S23, the review pass: each case below was written against the code as the review found it and run red first
// (/home/user/w4-evidence/S23/review/, the commit message of the fix quotes the failing run).
// ====================================================================================================================

static void testSnapValueNeverTurnsAFiniteValueIntoAnInfinity() {
    // value / step overflows a float: the lattice cannot be built, so the value is what it was.
    CHECK(sameBits(Placement::SnapValue(3.0e38f, 0.5f), 3.0e38f));
    CHECK(sameBits(Placement::SnapValue(1.0e20f, 1.0e-30f), 1.0e20f));
    // A denormal step is a lattice of nothing a float can say.
    CHECK(sameBits(Placement::SnapValue(1.0f, 1.0e-40f), 1.0f));
    // The product can overflow where the quotient does not: 3.4e38 / 7e37 is 4.86, which rounds to 5, and 5 * 7e37 is past what a float holds.
    CHECK(sameBits(Placement::SnapValue(3.4e38f, 7.0e37f), 3.4e38f));
    CHECK(sameBits(Placement::SnapValue(-3.4e38f, 7.0e37f), -3.4e38f));
    CHECK(std::isfinite(Placement::SnapValue(std::numeric_limits<float>::max(), 1.0e30f)));
    CHECK(std::isfinite(Placement::SnapValue(-std::numeric_limits<float>::max(), 1.0e30f)));
    // And nothing that was rounded before is rounded differently now.
    CHECK_NEAR(Placement::SnapValue(7.3f, 0.5f), 7.5f);
    CHECK_NEAR(Placement::SnapValue(-0.5f, 1.0f), -1.0f);
}

static void testTheMovedFloorIsHandedToAScaledParentInItsOwnUnits() {
    // The noise floor is a distance in WORLD units; an axis of a scaled parent counts in its own, so the floor is multiplied by the length of that
    // axis's row of the inverse (a world metre is a thousandth of a local unit in a parent scaled 1000, and a thousand local units in one scaled 0.001).
    const glm::vec3 whole(1.0f);

    // A parent scaled 1000: a 1 mm world drag is 1e-6 local, far under a floor of 1e-5 counted in local units, and still a move.
    const glm::mat4 huge = glm::scale(glm::mat4(1.0f), glm::vec3(1000.0f));
    const glm::vec3 big = Placement::SnapMovedAxes(glm::vec3(500.0f, 0.0f, 0.0f), glm::vec3(500.001f, 0.0f, 0.0f), whole, huge);
    CHECK_MSG(sameBits(big.x, 1000.0f), "a millimetre in a parent scaled 1000 is a move, and lands on the local lattice (local 0.500001 -> 1)");
    CHECK(sameBits(big.y, 0.0f) && sameBits(big.z, 0.0f));

    // A parent scaled 0.001: 4 micrometres is 4e-3 local, over a floor counted in local units and under the same floor counted in the parent's own.
    const glm::mat4 tiny = glm::scale(glm::mat4(1.0f), glm::vec3(0.001f));
    const glm::vec3 beforeTiny(0.0004f, 0.0f, 0.0f);
    const glm::vec3 afterTiny(0.0004f + 4.0e-6f, 0.0f, 0.0f);
    CHECK_MSG(sameBits3(Placement::SnapMovedAxes(beforeTiny, afterTiny, whole, tiny), afterTiny), "4 micrometres in a parent scaled 0.001 are noise: the value comes back bit for bit");

    // Both at once, on different axes: the floor of each axis is its own.
    const glm::mat4 mixed = glm::scale(glm::mat4(1.0f), glm::vec3(1000.0f, 0.001f, 1.0f));
    const glm::vec3 mixedAfter(500.001f, 0.0004f + 4.0e-6f, 0.0f);
    const glm::vec3 got = Placement::SnapMovedAxes(glm::vec3(500.0f, 0.0004f, 0.0f), mixedAfter, whole, mixed);
    CHECK_MSG(sameBits(got.x, 1000.0f), "x moved and landed on its lattice");
    CHECK_MSG(std::fabs(got.y - mixedAfter.y) < 1.0e-7f, "y was not moved, and is not rounded to the lattice (local 0.404 would be 0)");
}

static void testAMoveIsJudgedAgainstTheRoundingOfTheCoordinatesItIsMadeAt() {
    // The noise floor of a position is the spacing of the floats around it, so it grows with the coordinate. A fixed fraction of the
    // coordinate (1e-5 of it, a tenth of a metre at x = 10000) made a pointer move of 8 cm "no move", and the object was left off the lattice.
    const glm::vec3 step(0.25f);
    const glm::vec3 far = Placement::SnapMovedAxes(glm::vec3(10000.0f, 3.1f, 0.0f), glm::vec3(10000.08f, 3.1f, 0.0f), step, glm::mat4(1.0f));
    CHECK_MSG(sameBits(far.x, 10000.0f), "a drag of 8 cm at x = 10000 is a move, and lands on the lattice");
    CHECK_MSG(sameBits(far.y, 3.1f), "the axis it did not touch is exactly as it was");

    const glm::vec3 farther = Placement::SnapMovedAxes(glm::vec3(100000.0f, 0.0f, 0.0f), glm::vec3(100000.203125f, 0.0f, 0.0f), glm::vec3(0.5f), glm::mat4(1.0f));
    CHECK_MSG(sameBits(farther.x, 100000.0f), "and at x = 100000, where one float step is 7.8 mm and a fixed fraction of the coordinate is a metre");

    // A difference of two floats' spacing at that size is still the rounding of a matrix round trip, not a drag.
    const float spacing = 0.0009765625f; // 2^-10: the float spacing around 10000
    const glm::vec3 noisy(10000.0f + 2.0f * spacing, 3.1f, 0.0f);
    CHECK_MSG(sameBits3(Placement::SnapMovedAxes(glm::vec3(10000.0f, 3.1f, 0.0f), noisy, step, glm::mat4(1.0f)), noisy), "two ulps are not a move");

    // In a frame that is turned and far from the origin an axis the drag did not touch stays put: its difference is the noise of the
    // inverse, which is measured against the coordinates of the frame and not against the small local number.
    const glm::mat4 frame = glm::translate(glm::mat4(1.0f), glm::vec3(100.0f, 50.0f, -80.0f)) * glm::rotate(glm::mat4(1.0f), glm::radians(35.0f), glm::vec3(0.0f, 1.0f, 0.0f));
    const glm::mat4 toLocal = glm::inverse(frame);
    int snappedByMistake = 0;
    for (int i = 0; i < 200; ++i) {
        const float y = 0.123f + 0.0137f * static_cast<float>(i);
        const float z = -2.2f + 0.011f * static_cast<float>(i);
        const glm::vec3 before = glm::vec3(frame * glm::vec4(0.37f, y, z, 1.0f));
        const glm::vec3 after = glm::vec3(frame * glm::vec4(1.4f, y, z, 1.0f));
        const glm::vec3 local = glm::vec3(toLocal * glm::vec4(Placement::SnapMovedAxes(before, after, glm::vec3(1.0f), frame), 1.0f));
        if (std::fabs(local.x - 1.0f) > 1e-3f) ++snappedByMistake;
        if (std::fabs(local.y - y) > 1e-3f || std::fabs(local.z - z) > 1e-3f) ++snappedByMistake;
    }
    CHECK_MSG(snappedByMistake == 0, "an x drag in a far, turned frame rounds x and leaves y and z where they were, to the rounding of the world coordinates");
}

static void testAGridFarPastWhatAnIntegerCountsIsNotDrawnAndNotCounted() {
    // A lattice index is a 64-bit integer made from a double. A camera at 1e19 (or 1e30) is past 2^63, where the conversion is undefined: an
    // x86 gave a stray line at the converted INT64_MIN and an arm64 saturates, so that `for (index <= last; ++index)` never ends. Nothing a
    // float can say is on the lattice out there, so nothing is drawn.
    const float huge[] = {1.0e19f, -1.0e19f, 1.0e30f, 3.0e38f, std::numeric_limits<float>::max()};
    for (const float where : huge) {
        WorldShapes alongX;
        CHECK_EQ(Placement::EmitXYGrid(alongX, planeCamera(false, 10.0f, 1.0f, glm::vec2(where, 0.0f)), glm::vec2(1.0f)), 0);
        CHECK_EQ(alongX.LineCount(), size_t{0});
        WorldShapes alongY;
        CHECK_EQ(Placement::EmitXYGrid(alongY, planeCamera(true, 10.0f, 1.0f, glm::vec2(0.0f, where)), glm::vec2(1.0f)), 0);
        CHECK_EQ(alongY.LineCount(), size_t{0});
    }
    // And a view that is far but whose lattice is countable still draws: 4 million units out, on a step of 1.
    WorldShapes far;
    CHECK_MSG(Placement::EmitXYGrid(far, planeCamera(false, 10.0f, 1.0f, glm::vec2(4.0e6f, 0.0f)), glm::vec2(1.0f)) > 0, "a countable lattice is a grid");
}

static void testADollyAndAPanStillMoveTheCameraWhenThePivotIsNotAhead() {
    // The selection is the pivot, every frame: select something, fly past it, and the wheel and the middle-button pan must still move the
    // view. (With the pivot 10 m behind the eye, ten notches moved the camera 0 m forward and 0.068 m back, and a 500 px pan 0.03 m.)
    const CameraComponent start = EditorCamera().Get();
    const glm::vec3 pivots[] = {start.position - start.front * 10.0f, start.position + start.right * 10.0f, start.position};
    for (const glm::vec3& pivot : pivots) {
        EditorCamera forward;
        forward.SetViewportHeight(720.0f);
        forward.SetPivotHint(pivot);
        for (int notch = 0; notch < 10; ++notch) forward.DollyBy(1.0f);
        CHECK_MSG(glm::length(forward.Get().position - start.position) > 1.0f, "ten notches forward move the camera");

        EditorCamera backward;
        backward.SetPivotHint(pivot);
        for (int notch = 0; notch < 10; ++notch) backward.DollyBy(-1.0f);
        CHECK_MSG(glm::length(backward.Get().position - start.position) > 1.0f, "and ten backward");

        EditorCamera panned;
        panned.SetViewportHeight(720.0f);
        panned.SetPivotHint(pivot);
        panned.PanBy(500.0f, 0.0f);
        CHECK_MSG(glm::length(panned.Get().position - start.position) > 1.0f, "and a 500 pixel pan");
    }
}

static void testAFrameOfABoxNoFloatCanFrameLeavesTheCameraAlone() {
    // The half diagonal of a box of +-2e19 overflows a float (length of (2e19, 2e19, 2e19)), so the eye and the far plane became infinite and
    // the projection NaN; nothing recovered the far plane. Past 1e7 metres of coordinate there is nothing to frame in a float.
    const CameraComponent perspective = poseCamera(glm::vec3(1.0f, 2.0f, 3.0f), -90.0f, 0.0f);
    CameraComponent ortho = planeCamera(false, 10.0f, 1.0f, glm::vec2(1.0f, 2.0f));
    for (const float extent : {2.0e7f, 2.0e19f, 1.0e30f, 3.0e38f, std::numeric_limits<float>::max()}) {
        for (const CameraComponent& camera : {perspective, ortho}) {
            const EditorCamera::Framing framing = EditorCamera::FrameBoundsFor(camera, glm::vec3(-extent), glm::vec3(extent));
            CHECK_MSG(framing.position == camera.position && framing.orthoHeight == camera.orthoHeight && framing.farPlane == camera.farPlane,
                      "a box that big is not framed");
        }
    }
    // One stray entity far away, then Home, then a view change: nothing may go infinite on the way.
    EditorCamera editor;
    CHECK_MSG(!editor.FrameBounds(glm::vec3(-1.0e20f), glm::vec3(1.0e20f)), "and the camera says it did not");
    CHECK(editor.FrameBounds(glm::vec3(-1.0f), glm::vec3(1.0f)));
    editor.FrameBounds(glm::vec3(-1.0e20f), glm::vec3(1.0e20f));
    editor.SetAxisView(EditorCamera::AxisView::Top);
    editor.SetOrthographic(true);
    const CameraComponent& framed = editor.Get();
    CHECK(std::isfinite(framed.position.x) && std::isfinite(framed.position.y) && std::isfinite(framed.position.z));
    CHECK(std::isfinite(framed.farPlane) && std::isfinite(framed.orthoHeight));
    const glm::mat4 projection = framed.getProjectionMatrix();
    CHECK(std::isfinite(projection[2][2]) && std::isfinite(projection[3][2]));

    // The edge of what is framed still is: a box 1e7 out frames, with finite numbers.
    const EditorCamera::Framing wide = EditorCamera::FrameBoundsFor(perspective, glm::vec3(-1.0e7f), glm::vec3(1.0e7f));
    CHECK(std::isfinite(wide.position.x) && std::isfinite(wide.farPlane) && wide.farPlane > 1.0e7f);

    // A pivot that is not a number does not move the camera to NaN either.
    EditorCamera lost;
    lost.SetPivotHint(glm::vec3(std::numeric_limits<float>::quiet_NaN()));
    const CameraComponent before = lost.Get();
    lost.SetAxisView(EditorCamera::AxisView::Top);
    CHECK_MSG(std::isfinite(lost.Get().position.x) && std::isfinite(lost.Get().position.y) && std::isfinite(lost.Get().position.z), "an axis view about nothing is no NaN");
    CHECK_MSG(lost.Get().position == before.position && lost.Get().yaw == before.yaw, "it is no view at all: the camera stays as it was");
}

static void testTheFarPlaneFollowsTheBoxItFramesAndComesBack() {
    // One stray entity far from the rest left the far plane huge for good (it only ever grew, and nothing else writes the editor camera's):
    // the cluster slices and the shadow far follow it, so the depth precision of a small scene was spent on the stray's distance.
    EditorCamera editor;
    editor.FrameBounds(glm::vec3(-1000.0f, -1.0f, -1000.0f), glm::vec3(1000000.0f, 1.0f, 1000.0f));
    CHECK_MSG(editor.Get().farPlane > 1.0e6f, "a wide scene is not clipped");
    editor.FrameBounds(glm::vec3(-1.0f), glm::vec3(1.0f));
    CHECK_MSG(editor.Get().farPlane == CameraComponent{}.farPlane, "framed on a small scene again, it is the editor camera's own 100 metres");

    CameraComponent camera = poseCamera(glm::vec3(0.0f), -90.0f, 0.0f);
    camera.farPlane = 5.0e6f;
    CHECK(EditorCamera::FrameBoundsFor(camera, glm::vec3(-1.0f), glm::vec3(1.0f)).farPlane == CameraComponent{}.farPlane);
}

static void testAGrazingRayDoesNotThrowADropBeyondTheFarPlane() {
    // A drag released near the horizon met the ground plane hundreds of kilometres away: past the far plane, so the asset was invisible and
    // nobody could tell where it went. (Slope 1e-3 gave 1,700 m, 1e-5 170 km, 1e-7 1.7e7 m.)
    CameraComponent camera;
    camera.position = glm::vec3(0.0f, 5.0f, 0.0f);
    for (const float slope : {1.0e-2f, 1.0e-3f, 1.0e-5f, 1.0e-7f}) {
        const Ray grazing = rayFrom(camera.position, glm::vec3(0.0f, -slope, -1.0f));
        const Placement::DropPoint chosen = Placement::ChooseDropPoint(camera, grazing, Placement::DropSurface{}, Placement::DropSurface{});
        CHECK_MSG(chosen.source == Placement::DropSource::Ahead, "the ground beyond the far plane is not a place to drop");
        CHECK_MSG(glm::length(chosen.point - camera.position) < 6.5f, "six units along the ray, where the author can see it");
    }
    // The ground inside the far plane is still the ground, up to the plane itself.
    const Placement::DropPoint near = Placement::ChooseDropPoint(camera, rayFrom(camera.position, glm::vec3(0.0f, -0.1f, -1.0f)), {}, {});
    CHECK(near.source == Placement::DropSource::Plane);
    camera.farPlane = 1.0e6f;
    const Placement::DropPoint longer = Placement::ChooseDropPoint(camera, rayFrom(camera.position, glm::vec3(0.0f, -1.0e-3f, -1.0f)), {}, {});
    CHECK_MSG(longer.source == Placement::DropSource::Plane, "the limit is THIS camera's far plane (Home grows it)");
}

static void testASideViewDropsOnItsOwnPlaneToo() {
    // The Left and Right views are not plane views (X is the one axis a 3D author turns to look along), and the ground is edge-on there, so a
    // drop with nothing under it fell to "six ahead": a depth that was wherever the orthographic eye happened to stand.
    CameraComponent left = poseCamera(glm::vec3(-10.0f, 2.0f, 3.0f), 0.0f, 0.0f);
    left.projection = CameraComponent::Projection::Orthographic;
    left.orthoHeight = 10.0f;
    const Placement::DropPoint fromLeft = Placement::ChooseDropPoint(left, Ray{glm::vec3(-10.0f, 2.5f, 3.5f), glm::vec3(1.0f, 0.0f, 0.0f)}, {}, {});
    CHECK_MSG(fromLeft.source == Placement::DropSource::Plane && near3(fromLeft.point, glm::vec3(0.0f, 2.5f, 3.5f), 1e-5f), "x = 0, the ray's own y and z");
    CHECK(near3(fromLeft.normal, glm::vec3(-1.0f, 0.0f, 0.0f), 1e-6f));

    CameraComponent right = poseCamera(glm::vec3(10.0f, 2.0f, 3.0f), 180.0f, 0.0f);
    right.projection = CameraComponent::Projection::Orthographic;
    right.orthoHeight = 10.0f;
    const Placement::DropPoint fromRight = Placement::ChooseDropPoint(right, Ray{glm::vec3(10.0f, -1.5f, 0.25f), glm::vec3(-1.0f, 0.0f, 0.0f)}, {}, {});
    CHECK_MSG(fromRight.source == Placement::DropSource::Plane && near3(fromRight.point, glm::vec3(0.0f, -1.5f, 0.25f), 1e-5f), "from the other side");
    CHECK(near3(fromRight.normal, glm::vec3(1.0f, 0.0f, 0.0f), 1e-6f));

    // The plane is behind the eye (flown past it): the ray's own y and z, whichever side of it the eye is.
    const Placement::DropPoint past = Placement::ChooseDropPoint(left, Ray{glm::vec3(5.0f, 2.5f, 3.5f), glm::vec3(1.0f, 0.0f, 0.0f)}, {}, {});
    CHECK(past.source == Placement::DropSource::Plane && near3(past.point, glm::vec3(0.0f, 2.5f, 3.5f), 1e-5f));

    // A collider under the cursor still wins, as in any 3D view; and a snapped drop keeps the plane's own x.
    Placement::DropSurface wall;
    wall.hit = true;
    wall.point = glm::vec3(-3.0f, 2.5f, 3.5f);
    wall.normal = glm::vec3(-1.0f, 0.0f, 0.0f);
    CHECK(Placement::ChooseDropPoint(left, Ray{glm::vec3(-10.0f, 2.5f, 3.5f), glm::vec3(1.0f, 0.0f, 0.0f)}, wall, {}).source == Placement::DropSource::Collider);
    const glm::vec3 snapped = Placement::SnapDrop(fromLeft.point + glm::vec3(0.0f, 0.2f, 0.3f), fromLeft.normal, glm::vec3(1.0f));
    CHECK(snapped.x == 0.0f && std::fabs(snapped.y - 3.0f) < 1e-5f && std::fabs(snapped.z - 4.0f) < 1e-5f);

    // A perspective camera looking along X has no such plane: the horizon is the sky.
    CameraComponent looking = poseCamera(glm::vec3(-10.0f, 2.0f, 3.0f), 0.0f, 0.0f);
    CHECK(Placement::ChooseDropPoint(looking, Ray{glm::vec3(-10.0f, 2.0f, 3.0f), glm::vec3(1.0f, 0.0f, 0.0f)}, {}, {}).source == Placement::DropSource::Ahead);
    // And the Top view still drops on the ground.
    CameraComponent top = poseCamera(glm::vec3(0.0f, 20.0f, 0.0f), -90.0f, -89.99f);
    top.projection = CameraComponent::Projection::Orthographic;
    top.orthoHeight = 10.0f;
    CHECK(Placement::ChooseDropPoint(top, Ray{glm::vec3(1.0f, 20.0f, 2.0f), glm::vec3(0.0f, -1.0f, 0.0f)}, {}, {}).source == Placement::DropSource::Plane);
}

static void testTheSceneBoundsAreWhatIsDrawnNotWhatIsInvisibleOrOnlySolid() {
    entt::registry registry;
    addDrawn(registry, glm::vec3(0.0f));
    // A hidden mesh, and a trigger volume that is only a collider: neither is in the picture, and a view fitted to them shows empty space.
    const entt::entity hidden = addDrawn(registry, glm::vec3(300.0f, 0.0f, 0.0f));
    registry.get<RenderableComponent>(hidden).isVisible = false;
    addBoxCollider(registry, glm::vec3(0.0f, 0.0f, -800.0f), glm::vec3(10.0f), true);
    glm::vec3 lo(0.0f);
    glm::vec3 hi(0.0f);
    CHECK(Placement::SceneBounds(registry, lo, hi));
    CHECK_MSG(near3(lo, glm::vec3(-0.5f), 1e-5f) && near3(hi, glm::vec3(0.5f), 1e-5f), "only the visible mesh");

    // A scene of nothing but colliders has no picture to fit to; its solids are what there is, rather than "nothing to frame".
    entt::registry solids;
    addBoxCollider(solids, glm::vec3(0.0f, 20.0f, 0.0f), glm::vec3(2.0f));
    const entt::entity invisible = addDrawn(solids, glm::vec3(0.0f, 0.0f, 50.0f));
    solids.get<RenderableComponent>(invisible).isVisible = false;
    CHECK(Placement::SceneBounds(solids, lo, hi));
    CHECK_MSG(near3(lo, glm::vec3(-1.0f, -0.5f, -1.0f), 1e-5f) && near3(hi, glm::vec3(1.0f, 21.0f, 50.5f), 1e-5f), "nothing is drawn: every box there is");
}

static void testTheEyeInsideASolidDropsOnTheSurfaceBeyondIt() {
    entt::registry registry;
    addBoxCollider(registry, glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(20.0f, 1.0f, 20.0f));
    addBoxCollider(registry, glm::vec3(0.0f), glm::vec3(40.0f));   // a room's volume, around the eye
    TransformSystem::UpdateWorldTransforms(registry);
    CameraComponent camera;
    camera.position = glm::vec3(0.0f, 10.0f, 0.0f);
    const Placement::DropPoint dropped = Placement::DropPointUnderRay(registry, camera, Ray{glm::vec3(0.0f, 10.0f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f)}, false, glm::vec3(1.0f));
    CHECK(dropped.source == Placement::DropSource::Collider);
    CHECK_MSG(near3(dropped.point, glm::vec3(0.0f, 0.0f, 0.0f), 1e-4f), "the floor, not the eye (the solid the ray began in is skipped)");
}

// A child whose LOCAL transform is what it was given (TransformSystem::SetParent keeps the WORLD one and rewrites the local).
static void adopt(entt::registry& registry, entt::entity child, entt::entity parent) {
    registry.emplace<HierarchyComponent>(child).parent = parent;
}

static void testDropToGroundIgnoresItsOwnSubtreeAndCountsItsBounds() {
    entt::registry registry;
    addBoxCollider(registry, glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(20.0f, 1.0f, 20.0f));
    const entt::entity root = addDrawn(registry, glm::vec3(0.0f, 5.0f, 0.0f));
    // A child that hangs below the root's own box, with a collider: it is part of what falls, not the ground it falls on.
    const entt::entity foot = addBoxCollider(registry, glm::vec3(0.0f, -3.0f, 0.0f), glm::vec3(1.0f));
    adopt(registry, foot, root);
    TransformSystem::UpdateWorldTransforms(registry);

    CHECK(Placement::DropToGround(registry, root));
    CHECK_MSG(std::fabs(registry.get<TransformComponent>(root).position.y - 3.5f) < 1e-4f, "the lowest thing of the subtree (the foot's bottom, 1.5) rests on the floor: 5 - 1.5");
    CHECK_MSG(!Placement::DropToGround(registry, root), "a second press is not a sink");
    CHECK(std::fabs(registry.get<TransformComponent>(root).position.y - 3.5f) < 1e-4f);

    // A group with no box of its own is dropped by what hangs from it.
    const entt::entity group = registry.create();
    registry.emplace<TransformComponent>(group).position = glm::vec3(8.0f, 6.0f, 0.0f);
    const entt::entity member = addDrawn(registry, glm::vec3(0.0f, 1.0f, 0.0f));
    adopt(registry, member, group);
    TransformSystem::UpdateWorldTransforms(registry);
    CHECK_MSG(Placement::DropToGround(registry, group), "an entity with no bounds of its own but drawn children");
    CHECK(std::fabs(TransformSystem::GetWorldMatrix(registry, member)[3].y - 0.5f) < 1e-4f);
    CHECK(registry.get<TransformComponent>(member).position == glm::vec3(0.0f, 1.0f, 0.0f));

    // A switched-off child does not hold the group up.
    const entt::entity ghost = addDrawn(registry, glm::vec3(0.0f, -100.0f, 0.0f));
    adopt(registry, ghost, group);
    CHECK(Activation::SetActive(registry, ghost, false));
    registry.get<TransformComponent>(group).position.y = 9.0f;
    TransformSystem::UpdateWorldTransforms(registry);
    CHECK(Placement::DropToGround(registry, group));
    CHECK(std::fabs(TransformSystem::GetWorldMatrix(registry, member)[3].y - 0.5f) < 1e-4f);

    // And whatever it did to find the floor, the subtree is switched on as it was.
    CHECK(Activation::IsActive(registry, root) && Activation::IsActive(registry, foot) && Activation::IsActive(registry, group));
    CHECK(!Activation::IsActive(registry, ghost));
}

static void testDropToGroundThroughATurnedAndStretchedParent() {
    entt::registry registry;
    addBoxCollider(registry, glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(40.0f, 1.0f, 40.0f));
    const entt::entity parent = registry.create();
    auto& parentTransform = registry.emplace<TransformComponent>(parent);
    parentTransform.position = glm::vec3(1.0f, 12.0f, -2.0f);
    parentTransform.rotation = glm::vec3(0.4f, 0.7f, -0.3f);
    parentTransform.scale = glm::vec3(1.0f, 2.5f, 0.5f);
    const entt::entity child = addDrawn(registry, glm::vec3(0.5f, 1.0f, -0.25f), glm::vec3(1.0f, 2.0f, 3.0f));
    registry.get<TransformComponent>(child).rotation = glm::vec3(0.2f, -0.6f, 0.9f);
    adopt(registry, child, parent);
    TransformSystem::UpdateWorldTransforms(registry);

    const glm::vec3 rotationBefore = registry.get<TransformComponent>(child).rotation;
    const glm::vec3 scaleBefore = registry.get<TransformComponent>(child).scale;
    const TransformComponent parentBefore = registry.get<TransformComponent>(parent);
    CHECK(Placement::DropToGround(registry, child));
    TransformSystem::UpdateWorldTransforms(registry);
    glm::vec3 lo(0.0f);
    glm::vec3 hi(0.0f);
    CHECK(Placement::WorldBounds(registry, child, lo, hi));
    CHECK_MSG(std::fabs(lo.y) < 1e-3f, "the world bottom of the child is on the floor, whatever its parent's axes do to a local move");
    CHECK_MSG(sameBits3(registry.get<TransformComponent>(child).rotation, rotationBefore) && sameBits3(registry.get<TransformComponent>(child).scale, scaleBefore), "its rotation and scale are not touched");
    CHECK(sameBits3(registry.get<TransformComponent>(parent).position, parentBefore.position) && sameBits3(registry.get<TransformComponent>(parent).rotation, parentBefore.rotation));
    CHECK_MSG(!Placement::DropToGround(registry, child), "and it rests there");
}

static void testTheOrbitStartsOnTheClickAndNotOnAnAltPressedMidDrag() {
    // Alt + left starts an orbit when the LEFT BUTTON GOES DOWN with Alt already held. A level test started it whenever both were down over the
    // viewport, so a gizmo drag that was in progress turned the camera as well the moment Alt was touched, and a drag from a panel did it on arrival.
    bool wasHeld = false;
    auto frame = [&](bool alt, bool left, bool hovered) {
        const bool pressed = EditorCamera::PressEdge(wasHeld, left);
        return EditorCamera::OrbitStarts(alt, pressed, hovered, false, false, false, false);
    };
    CHECK_MSG(!frame(false, false, true), "nothing held");
    CHECK_MSG(!frame(true, false, true), "Alt alone");
    CHECK_MSG(frame(true, true, true), "the click with Alt held starts the orbit");
    CHECK_MSG(!frame(true, true, true), "and the held button on the next frame is not a second start (the latch holds it, not this)");

    wasHeld = false;
    CHECK_MSG(!frame(false, true, true), "a drag begun without Alt (the gizmo's)");
    CHECK_MSG(!frame(true, true, true), "Alt pressed mid-drag does not turn the camera under it");
    CHECK_MSG(!frame(true, true, true), "nor on any later frame of the drag");
    CHECK_MSG(!frame(false, false, true), "released");
    CHECK_MSG(frame(true, true, true), "and the next click with Alt held starts one");

    wasHeld = false;
    CHECK_MSG(!frame(true, true, false), "a press that began off the viewport (a panel's drag)");
    CHECK_MSG(!frame(true, true, true), "does not start an orbit by arriving over it");

    // The rest of the rule is unchanged: nothing else owns the pointer, and a flat view does not turn.
    CHECK(EditorCamera::OrbitStarts(true, true, true, false, false, false, false));
    CHECK_MSG(!EditorCamera::OrbitStarts(false, true, true, false, false, false, false), "no Alt");
    CHECK_MSG(!EditorCamera::OrbitStarts(true, true, false, false, false, false, false), "not over the viewport");
    CHECK_MSG(!EditorCamera::OrbitStarts(true, true, true, true, false, false, false), "the right button's look owns the pointer");
    CHECK_MSG(!EditorCamera::OrbitStarts(true, true, true, false, true, false, false), "a pan is under way");
    CHECK_MSG(!EditorCamera::OrbitStarts(true, true, true, false, false, true, false), "the middle button is down");
    CHECK_MSG(!EditorCamera::OrbitStarts(true, true, true, false, false, false, true), "an orthographic view stays square");
}

static void testTheGizmoMasksTheAxisThatPointsIntoTheScreen() {
    const CameraComponent front = planeCamera(false);   // looks along -Z
    const glm::mat4 identity(1.0f);

    // World mode (or no turn at all): the world's Z, as before.
    glm::bvec3 mask = Placement::GizmoAxisMask(front, false, identity);
    CHECK(!mask.x && !mask.y && mask.z);
    mask = Placement::GizmoAxisMask(front, true, identity);
    CHECK_MSG(!mask.x && !mask.y && mask.z, "Local mode of an entity that is not turned");

    // Local mode of an entity turned 90 degrees about Y: ITS X axis is the one along the world's Z, and ImGuizmo's mask is indexed by the
    // gizmo's own axes, so hiding "Z" would hide a handle that lies in the picture and leave the one that points into it.
    const glm::mat4 yawed = glm::rotate(glm::mat4(1.0f), glm::radians(90.0f), glm::vec3(0.0f, 1.0f, 0.0f));
    mask = Placement::GizmoAxisMask(front, true, yawed);
    CHECK_MSG(mask.x && !mask.y && !mask.z, "Local: the entity's X points into the screen");
    mask = Placement::GizmoAxisMask(front, false, yawed);
    CHECK_MSG(!mask.x && !mask.y && mask.z, "World: Z, whatever the entity is turned");

    // Turned about Z (the 2D author's rotation): Z still points into the screen.
    const glm::mat4 spun = glm::rotate(glm::mat4(1.0f), glm::radians(33.0f), glm::vec3(0.0f, 0.0f, 1.0f));
    mask = Placement::GizmoAxisMask(front, true, spun);
    CHECK(!mask.x && !mask.y && mask.z);

    // Scaled and moved (the matrix handed to ImGuizmo has both): only the directions count.
    glm::mat4 scaled = yawed;
    scaled[0] *= 3.0f;
    scaled[3] = glm::vec4(5.0f, -2.0f, 7.0f, 1.0f);
    mask = Placement::GizmoAxisMask(front, true, scaled);
    CHECK(mask.x && !mask.y && !mask.z);

    // 45 degrees about X: nothing points into the screen, so nothing is hidden.
    const glm::mat4 tipped = glm::rotate(glm::mat4(1.0f), glm::radians(45.0f), glm::vec3(1.0f, 0.0f, 0.0f));
    mask = Placement::GizmoAxisMask(front, true, tipped);
    CHECK_MSG(!mask.x && !mask.y && !mask.z, "no axis within half a degree of the view's");
    mask = Placement::GizmoAxisMask(front, false, tipped);
    CHECK_MSG(!mask.x && !mask.y && mask.z, "but the world's Z still is");

    // A view that is not a plane view masks nothing, whatever the entity is.
    CameraComponent perspective;
    mask = Placement::GizmoAxisMask(perspective, true, yawed);
    CHECK(!mask.x && !mask.y && !mask.z);
    // A matrix with no direction (a zero column, or NaN) masks nothing and does not throw.
    glm::mat4 broken = identity;
    broken[2] = glm::vec4(0.0f);
    mask = Placement::GizmoAxisMask(front, true, broken);
    CHECK(!mask.z);
    broken[0] = glm::vec4(std::numeric_limits<float>::quiet_NaN());
    mask = Placement::GizmoAxisMask(front, true, broken);
    CHECK(!mask.x && !mask.z);
}

static void testTheRelativeSnapWaitsForThePointerToMove() {
    Placement::DragSnapGate gate;
    // Hovering the gizmo, nothing held: the pointer wanders and the gate is shut (nothing is being snapped).
    CHECK(!gate.Frame(false, 100.0f, 100.0f));
    CHECK(!gate.Frame(false, 110.0f, 100.0f));
    // The click: ImGuizmo begins the drag inside this frame's Manipulate, so it is still "not using" here. No snap on this frame, so the
    // cumulative value the drag starts from is not rounded to a step that does not divide it.
    CHECK_MSG(!gate.Frame(false, 120.0f, 80.0f), "the press frame");
    // Held, the pointer where it was pressed: still no snap (a bare click changes nothing).
    CHECK_MSG(!gate.Frame(true, 120.0f, 80.0f), "held, not moved");
    CHECK(!gate.Frame(true, 120.0f, 80.0f));
    // It moves: from here the snap applies, and keeps applying when the pointer comes back to where it was pressed.
    CHECK_MSG(gate.Frame(true, 121.0f, 80.0f), "the first frame the pointer has moved");
    CHECK(gate.Frame(true, 120.0f, 80.0f));
    CHECK(gate.Frame(true, 300.0f, 300.0f));
    // The drag ends, and the next one starts shut again.
    CHECK(!gate.Frame(false, 300.0f, 300.0f));
    CHECK_MSG(!gate.Frame(true, 300.0f, 300.0f), "a second drag, not yet moved");
    CHECK(gate.Frame(true, 300.0f, 310.0f));

    // A pointer that is not a number never opens it, and does not close an open one for good.
    Placement::DragSnapGate odd;
    CHECK(!odd.Frame(false, 5.0f, 5.0f));
    CHECK(!odd.Frame(true, std::numeric_limits<float>::quiet_NaN(), 5.0f));
    CHECK(odd.Frame(true, 6.0f, 5.0f));
}

static void testHomeAndEndAreTheScenesOnlyWhereTheViewportIsBeingWorkedIn() {
    // The hierarchy has the focus and the pointer is on it: Home goes to its first row, and the camera stays where it is.
    CHECK_MSG(!Placement::SceneKeysApply(false, false), "neither hovered nor focused");
    CHECK_MSG(Placement::SceneKeysApply(true, false), "the pointer is over the viewport");
    CHECK_MSG(Placement::SceneKeysApply(false, true), "the viewport has the focus (a click in it, the pointer since gone to a menu)");
    CHECK(Placement::SceneKeysApply(true, true));
}

// HK6 step 6: the contract a consumer of the depth prepass reads it by (renderer/SceneDepth.hpp). The depths are the ones the camera's own matrices
// write, so the twin is held to the projection the renderer uses and not to a formula written twice.
static void testTheSceneDepthTwinInvertsBothProjections() {
    for (const bool orthographic : {false, true}) {
        CameraComponent camera;
        camera.projection = orthographic ? CameraComponent::Projection::Orthographic : CameraComponent::Projection::Perspective;
        camera.nearPlane = 0.1f;
        camera.farPlane = 100.0f;
        camera.orthoHeight = 6.0f;
        const glm::mat4 proj = camera.getProjectionMatrix();
        // A shader knows which by the same element: an orthographic matrix leaves w alone.
        CHECK_EQ(SceneDepth::IsOrthographic(proj), orthographic);

        float worst = 0.0f, worstDepth = 0.0f;
        for (const float z : {0.1f, 0.3f, 1.0f, 7.0f, 42.0f, 99.0f, 100.0f}) {
            const glm::vec4 clip = proj * glm::vec4(0.0f, 0.0f, -z, 1.0f);
            const float depth = clip.z / clip.w;
            worst = std::max(worst, std::abs(SceneDepth::ViewDistance(depth, 0.1f, 100.0f, orthographic) - z) / z);
            worstDepth = std::max(worstDepth, std::abs(SceneDepth::DeviceDepth(z, 0.1f, 100.0f, orthographic) - depth));
        }
        CHECK(worst < 1e-3f);
        CHECK(worstDepth < 1e-6f);
        CHECK(std::abs(SceneDepth::ViewDistance(0.0f, 0.1f, 100.0f, orthographic) - 0.1f) < 1e-6f);
        // Where the 1x1 stand-in reads (the clear value, 1): the far plane.
        CHECK(std::abs(SceneDepth::ViewDistance(1.0f, 0.1f, 100.0f, orthographic) - 100.0f) < 1e-2f);
    }
    // The control: the perspective formula on an orthographic depth is far off, so the branch is not decoration.
    const float ortho = SceneDepth::DeviceDepth(42.0f, 0.1f, 100.0f, true);
    CHECK(std::abs(SceneDepth::ViewDistance(ortho, 0.1f, 100.0f, false) - 42.0f) > 30.0f);
}

static void testTheSceneDepthPixelMappingAndItsStandIn() {
    // gl_FragCoord.xy / clusterParams.xy: the pixel's centre over the target's size.
    const glm::vec2 uv = SceneDepth::UvOf(glm::vec2(0.5f, 179.5f), glm::vec2(320.0f, 180.0f));
    CHECK(std::abs(uv.x - 0.5f / 320.0f) < 1e-7f);
    CHECK(std::abs(uv.y - 179.5f / 180.0f) < 1e-7f);
    // texelFetch takes the pixel, and must be clamped to what is bound: the stand-in is 1x1.
    CHECK(SceneDepth::TexelOf(glm::vec2(319.5f, 179.5f), glm::ivec2(320, 180)) == glm::ivec2(319, 179));
    CHECK(SceneDepth::TexelOf(glm::vec2(0.5f, 0.5f), glm::ivec2(320, 180)) == glm::ivec2(0, 0));
    CHECK(SceneDepth::TexelOf(glm::vec2(12.5f, 7.5f), glm::ivec2(1, 1)) == glm::ivec2(0, 0));
}

static void runTests() {
    testWasdFliesTheCameraByDefault();
    testACameraAimedAtNothingStillHasAView();
    testTheSameKeyLeavesADisabledCameraExactlyWhereItWas();
    testACameraWithFlyControlsOffIsNotTurnedByTheMouse();
    testAMouseThatTurnsAnEnabledCameraIsTheSameMouse();
    testAFocusedTextFieldStillStopsTheFlyCamera();
    testOnlyThePrimaryCameraFlies();
    testASceneWrittenBeforeTheFlagExistedStillFlies();
    testTheFlagSurvivesBeingSavedAndLoaded();

    testSwitchingToTwoDimensionsFramesWhatWasAlreadyOnScreen();
    testGoingBackToPerspectiveReturnsToWhereTheEyeWas();
    testAskingForTheProjectionItAlreadyHasChangesNothing();
    testTheFramedHeightIsClampedRatherThanUnbounded();
    testDraggingCarriesTheWorldWithThePointer();
    testAPanIsMeasuredInWhatAPixelIsWorth();
    testScrollingUpZoomsIn();
    testTheZoomIsProportionalRatherThanAdditive();
    testTheZoomCannotReachZeroOrRunAway();

    testTheProjectionSaysWhichKindItIsInItsFourthDiagonal();

    // S23: placement, snapping, pivots, navigation.
    testSnapValueRoundsToTheLatticeHalvesAwayFromZero();
    testSnapValuePassesThroughWhatItCannotRound();
    testSnapMovedAxesRoundsOnlyWhatTheDragMoved();
    testNothingMovedIsReturnedBitForBit();
    testSnapInALocalFrameRoundsTheNumbersTheInspectorShows();
    testASingularFrameReturnsTheMoveUnchanged();
    testCtrlInvertsTheToolbarsSnap();
    testTheStepsHandedToImGuizmo();
    testThePivotIsTheOriginOrTheCentreOfTheBounds();
    testThePivotFallsBackToTheOriginWhenItHasNoCentre();
    testTheOriginPivotWritesBackWhatImGuizmoGaveExactly();
    testARotationAboutThePivotKeepsThePivotWhereItIs();
    testATranslationOfTheGizmoIsATranslationOfTheEntity();
    testAScaleAboutThePivotKeepsThePivot();
    testAGizmoThatDidNotMoveLeavesTheEntityBitForBit();
    testAGizmoWithNoInverseMovesNothing();
    testAPlaneViewIsOrthographicAndSquareToZ();
    testThePlaneViewHidesTheZAxisOfTheGizmo();
    testEachAxisViewLooksAlongItsAxis();
    testAnAxisViewIsRecognisedAndNothingElseIs();
    testTwoDimensionsSquaresTheViewToFront();
    testTwoDimensionsKeepsAnAxisViewTheAuthorChose();
    testGoingBackRestoresWhereTheEyeWasLookingAsWellAsWhereItWas();
    testAnAxisViewKeepsTheDistanceAndLooksAtThePivot();
    testOrbitKeepsTheDistanceAndTheScreenPositionOfThePivot();
    testOrbitHoldsThePivotEvenWhereThePitchStops();
    testAZeroOrbitIsTheIdentity();
    testOrbitTurnsTheViewTheWayTheLookDoes();
    testOrbitByUsesThePixelsTheWayTheLookDoes();
    testTheDollyDepthIsAlongTheViewAxisAndBounded();
    testTheDollyMovesTheSameProportionOfTheDepthPerNotch();
    testAPixelIsWorthMoreTheFartherAwayItIs();
    testTheWheelWithTheRightButtonSetsTheFlySpeed();
    testTheTwoDimensionalKeysPanOnlyWhileTheRightButtonIsHeld();
    testAMiddleDragPansByWhatAPixelIsWorthAtTheirDepth();
    testTheWheelDolliesTowardThePivotOrZoomsFlat();
    testFramingDistanceFitsTheNarrowerOfTheTwoFields();
    testFrameBoundsFitsThePerspectiveViewAndGrowsTheFarPlane();
    testFrameBoundsFitsTheOrthographicViewOnItsOwnAxes();
    testFrameBoundsLeavesTheCameraAloneForABoxItCannotUse();
    testTheGridIsDrawnOnlyWhileEditingInAPlaneViewWhenAsked();
    testAGridOfUnitStepsOverATenMetreViewIsTwentyTwoLines();
    testTheLinesLieOnTheLatticeOfThePerAxisStep();
    testTheLatticeIsTheWorldsNotTheViews();
    testTheGridIsThinnedUntilItFitsUnderTheCap();
    testTheAxesAreColouredAndEveryTenthLineIsHeavier();
    testTheGridLiesAHairTowardTheCamera();
    testNothingIsEmittedForAViewThatIsNotAPlane();
    testARayMeetsAPlaneOnlyAheadOfItsOrigin();
    testTheNearerSurfaceWinsThenTheGroundThenThePointAhead();
    testAPlaneViewDropsOnTheViewsOwnPlaneWhateverIsInTheWay();
    testASnappedDropKeepsTheAxisTheSurfaceLiesOn();
    testTheEntryFaceOfABoxIsTheSlabTheRayEntersLast();
    testOnlyThreeKindsOfPayloadArePlaced();
    testADroppedMeshBecomesAnEntityThatImportsItsMaterial();
    testADroppedTextureBecomesAnUnlitTransparentQuad();
    testADroppedTextureTakesThePicturesShape();
    testADroppedPrefabIsPlacedAtThePointAndAMissingOneIsRefused();
    testADropIsOneUndoStep();
    testWorldBoundsAreTheRenderBoundsElseTheColliders();
    testTheSceneBoundsAreTheUnionOfWhatIsDrawnAndSwitchedOn();
    testTheSelectionCentreIsTheBoundsCentreElseTheOrigin();
    testADropUnderTheCursorFindsTheColliderThenTheMeshThenTheGround();
    testAPlaneViewNeverAsksTheWorldWhatIsUnderTheCursor();
    testDropToGroundRestsTheBottomOnTheFirstColliderBelow();
    testDropToGroundFallsBackToTheGroundPlaneAndNeverLifts();
    testDropToGroundMovesAChildByTheWorldMoveRunBackThroughItsParent();

    // S23, the review pass.
    testSnapValueNeverTurnsAFiniteValueIntoAnInfinity();
    testTheMovedFloorIsHandedToAScaledParentInItsOwnUnits();
    testAMoveIsJudgedAgainstTheRoundingOfTheCoordinatesItIsMadeAt();
    testAGridFarPastWhatAnIntegerCountsIsNotDrawnAndNotCounted();
    testADollyAndAPanStillMoveTheCameraWhenThePivotIsNotAhead();
    testAFrameOfABoxNoFloatCanFrameLeavesTheCameraAlone();
    testTheFarPlaneFollowsTheBoxItFramesAndComesBack();
    testAGrazingRayDoesNotThrowADropBeyondTheFarPlane();
    testASideViewDropsOnItsOwnPlaneToo();
    testTheSceneBoundsAreWhatIsDrawnNotWhatIsInvisibleOrOnlySolid();
    testTheEyeInsideASolidDropsOnTheSurfaceBeyondIt();
    testDropToGroundIgnoresItsOwnSubtreeAndCountsItsBounds();
    testDropToGroundThroughATurnedAndStretchedParent();
    testTheOrbitStartsOnTheClickAndNotOnAnAltPressedMidDrag();
    testTheGizmoMasksTheAxisThatPointsIntoTheScreen();
    testTheRelativeSnapWaitsForThePointerToMove();
    testHomeAndEndAreTheScenesOnlyWhereTheViewportIsBeingWorkedIn();

    // HK6 step 6.
    testTheSceneDepthTwinInvertsBothProjections();
    testTheSceneDepthPixelMappingAndItsStandIn();
}

// The floor is the measured count: 911 checks. 895 (S23 and its review pass) were the same in GCC 13.3 Release, GCC 13.3 Debug and Clang 18.1.3 Release on
// Linux (MSVC has not run it); HK6's 16 were counted in GCC 13.3 Release. None of the cases branches on the configuration, a compiler or a window.
// (The dropped picture's shape: 10 checks, 921.)
TEST_MAIN("test_camera", 921)
