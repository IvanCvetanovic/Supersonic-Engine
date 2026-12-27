// What order the HUD is drawn in.
//
// Every other UI test in this suite checks where an element lands. This one
// checks WHEN it is drawn, which is a different question with the same
// symptom: a pause menu placed exactly right is still broken if the health bar
// it is covering draws on top of it.
//
// --screenshot cannot see this. The HUD goes into an ImGui draw list which is
// composited into the swapchain, while --screenshot reads back the offscreen
// colour target the 3D scene rendered into. --screenshot-ui reads the
// swapchain and does see it, but only with a device and a window. What a suite
// can read without either, exactly and in order, is the vertex buffer ImGui
// produced. So that is what is measured here: a headless context, one frame,
// and the order the coloured rectangles appear in ImDrawData.

#include "TestHarness.hpp"

#include "core/Components.hpp"
#include "core/UIImageFiles.hpp"
#include "core/SceneSerializer.hpp"
#include "core/UIInput.hpp"
#include "core/UISystem.hpp"
#include "core/ViewportInfo.hpp"
#include "renderer/WindowOverlay.hpp"

#include <entt/entt.hpp>
#include <imgui.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstring>
#include <optional>
#include <string>
#include <vector>

using namespace Supersonic;

namespace {

// Colours chosen to be unmistakable and unlike anything ImGui draws for
// itself, so "the first vertex of this colour" identifies one rectangle.
constexpr ImU32 kHudPanel = IM_COL32(255, 0, 0, 255);
constexpr ImU32 kHudButton = IM_COL32(0, 255, 0, 255);
constexpr ImU32 kOverlay = IM_COL32(0, 0, 255, 255);

glm::vec4 toVec4(ImU32 color) {
    return glm::vec4(static_cast<float>((color >> IM_COL32_R_SHIFT) & 0xFF) / 255.0f,
                     static_cast<float>((color >> IM_COL32_G_SHIFT) & 0xFF) / 255.0f,
                     static_cast<float>((color >> IM_COL32_B_SHIFT) & 0xFF) / 255.0f,
                     static_cast<float>((color >> IM_COL32_A_SHIFT) & 0xFF) / 255.0f);
}

// A context with no graphics backend at all.
//
// ImGui 1.92 builds glyphs on demand instead of requiring an uploaded atlas,
// so declaring RendererHasTextures is the whole of what a backend has to
// provide here. Nothing is ever uploaded, and nothing needs to be: the draw
// data is produced on the CPU, and that is what is being read.
struct HeadlessImGui {
    HeadlessImGui() {
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(1920.0f, 1080.0f);
        io.DeltaTime = 1.0f / 60.0f;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.IniFilename = nullptr;
    }
    ~HeadlessImGui() { ImGui::DestroyContext(); }
    HeadlessImGui(const HeadlessImGui&) = delete;
    HeadlessImGui& operator=(const HeadlessImGui&) = delete;
};

// A health bar, a button beside it, and an overlay meant to cover both.
void buildScene(entt::registry& registry, bool layered) {
    const auto bar = registry.create();
    auto& panel = registry.emplace<UIPanelComponent>(bar);
    panel.anchor = UIAnchor::TopLeft;
    panel.offset = glm::vec2(24.0f, 24.0f);
    panel.size = glm::vec2(320.0f, 32.0f);
    panel.color = toVec4(kHudPanel);
    panel.cornerRadius = 0.0f;

    const auto action = registry.create();
    auto& button = registry.emplace<UIButtonComponent>(action);
    button.label.clear();
    button.anchor = UIAnchor::TopLeft;
    button.offset = glm::vec2(24.0f, 80.0f);
    button.size = glm::vec2(200.0f, 48.0f);
    button.color = toVec4(kHudButton);
    button.cornerRadius = 0.0f;

    const auto pause = registry.create();
    auto& cover = registry.emplace<UIPanelComponent>(pause);
    cover.anchor = UIAnchor::Center;
    cover.offset = glm::vec2(0.0f, 0.0f);
    cover.size = glm::vec2(600.0f, 400.0f);
    cover.color = toVec4(kOverlay);
    cover.cornerRadius = 0.0f;
    if (layered) registry.emplace<UIOrderComponent>(pause).layer = 9;
}

// One frame, and what came out of it.
struct Frame {
    // Where each colour FIRST appears, in draw order. -1 for a colour that was
    // never drawn at all, which is a different failure from "drawn in the
    // wrong place" and worth telling apart.
    int firstHudPanel{-1};
    int firstHudButton{-1};
    int firstOverlay{-1};

    // And how many vertices each one contributed, which is how "drawn twice"
    // is told from "drawn once".
    int countHudPanel{0};
    int countHudButton{0};
    int countOverlay{0};

    bool complete() const {
        return firstHudPanel >= 0 && firstHudButton >= 0 && firstOverlay >= 0;
    }
};

Frame drawOnce(entt::registry& registry) {
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSize(ImVec2(1920.0f, 1080.0f));
    ImGui::Begin("game", nullptr, ImGuiWindowFlags_NoDecoration);

    UICanvas::UIPointer pointer;
    // Off the screen entirely: a hovered button recolours itself, and a test
    // that identifies rectangles by colour would then be looking for one that
    // is not there.
    pointer.position = glm::vec2(-4000.0f, -4000.0f);
    UICanvas::UIKeyboard keyboard;

    UISystem::Render(registry,
                     UIRect{glm::vec2(0.0f, 0.0f), glm::vec2(1920.0f, 1080.0f)},
                     pointer, keyboard, glm::mat4(1.0f));

    ImGui::End();
    ImGui::Render();

    Frame frame;
    int index = 0;
    const ImDrawData* data = ImGui::GetDrawData();
    for (int list = 0; data != nullptr && list < data->CmdListsCount; ++list) {
        const ImDrawList* commands = data->CmdLists[list];
        for (int v = 0; v < commands->VtxBuffer.Size; ++v, ++index) {
            const ImU32 color = commands->VtxBuffer[v].col;
            if (color == kHudPanel) {
                if (frame.firstHudPanel < 0) frame.firstHudPanel = index;
                ++frame.countHudPanel;
            } else if (color == kHudButton) {
                if (frame.firstHudButton < 0) frame.firstHudButton = index;
                ++frame.countHudButton;
            } else if (color == kOverlay) {
                if (frame.firstOverlay < 0) frame.firstOverlay = index;
                ++frame.countOverlay;
            }
        }
    }
    return frame;
}

void testAnUnlayeredHudDrawsPanelsThenButtons() {
    // The order this engine has always used, and the reason a layer is needed
    // at all: EVERY panel is drawn before ANY button, so a panel cannot be put
    // over a button by moving it in the scene or by creating it later.
    HeadlessImGui imgui;
    entt::registry registry;
    buildScene(registry, false);

    const Frame frame = drawOnce(registry);
    CHECK_MSG(frame.complete(), "all three elements must be drawn");
    if (!frame.complete()) return;

    CHECK_MSG(frame.firstOverlay < frame.firstHudButton,
              "unranked, the overlay draws with the other panels and under the button");

    // Nothing is claimed about which of the two PANELS comes first. entt's
    // iteration order is not a contract - this suite was first written
    // expecting creation order and got the reverse - and that is precisely why
    // UIOrderComponent exists rather than being read off the scene.
}

void testALayeredOverlayDrawsOverEverythingBelowIt() {
    // The whole point. Godot spells it CanvasLayer.layer; Wolf Brigade puts its
    // pause menu on 9 and its game-over screen on 10, over a HUD on the
    // default. If the overlay does not come last here, both of those screens
    // open with the HUD punched through them.
    HeadlessImGui imgui;
    entt::registry registry;
    buildScene(registry, true);

    const Frame frame = drawOnce(registry);
    CHECK_MSG(frame.complete(), "all three elements must still be drawn");
    if (!frame.complete()) return;

    CHECK_MSG(frame.firstOverlay > frame.firstHudButton,
              "a layer 9 panel must draw after a layer 0 button");
    CHECK_MSG(frame.firstOverlay > frame.firstHudPanel,
              "and after a layer 0 panel");
    CHECK_MSG(frame.firstHudPanel < frame.firstHudButton,
              "and the type order still holds inside a layer");
}

void testEveryElementIsStillDrawnExactlyOnce() {
    // Running the four loops once per layer is a loop over layers wrapped
    // around a loop over entities, and the guard that keeps an element out of
    // the layers it does not belong to is easy to leave off. Without it every
    // element draws once per layer present: correct-looking for an opaque
    // colour, twice the cost, and visible only as translucent HUD elements
    // getting darker the moment a menu opens.
    HeadlessImGui imgui;
    entt::registry registry;

    entt::registry plain;
    buildScene(plain, false);
    const Frame unlayered = drawOnce(plain);

    buildScene(registry, true);
    const Frame layered = drawOnce(registry);

    CHECK_MSG(unlayered.complete() && layered.complete(), "all three must draw either way");
    if (!unlayered.complete() || !layered.complete()) return;

    // Two layers are present once the overlay is ranked, so a missing guard
    // doubles all three of these. Compared against the same scene without the
    // ranking rather than against a number written down here, so the check
    // survives ImGui changing how many vertices a rectangle costs.
    CHECK_EQ(layered.countHudPanel, unlayered.countHudPanel);
    CHECK_EQ(layered.countHudButton, unlayered.countHudButton);
    CHECK_EQ(layered.countOverlay, unlayered.countOverlay);
}

// --- world space ------------------------------------------------------------
//
// A marker over a unit and a name plate over its head are not anchored to a
// corner of the screen; they are anchored to a place in the world. That the
// projection is right is UICanvas's business and is tested there. What is
// tested here is the other half, which no unit test reaches: that a running
// frame actually PUTS the thing at the projected point rather than at the
// anchor it is no longer using.

constexpr ImU32 kMarker = IM_COL32(255, 0, 255, 255);

// A camera looking down -Z from five units back, so the origin projects to the
// centre of the screen and everything below can be worked out by hand.
Supersonic::CameraComponent lookingAtTheOrigin() {
    Supersonic::CameraComponent cam;
    cam.aspect = 1920.0f / 1080.0f;
    cam.nearPlane = 0.1f;
    cam.farPlane = 100.0f;
    cam.position = glm::vec3(0.0f, 0.0f, 5.0f);
    cam.yaw = -90.0f;
    cam.pitch = 0.0f;
    cam.updateCameraVectors();
    return cam;
}

// The centre of everything drawn in one colour, and how many vertices it took.
struct Blob {
    glm::vec2 centre{0.0f};
    // The extent as well, because "is it centred on the point" is a question
    // about the two edges and cannot be answered by a mean: glyph shapes pull
    // the mean around by several pixels, and a label hung off the point rather
    // than centred on it moves it by half the string. Those are the same size.
    glm::vec2 min{0.0f};
    glm::vec2 max{0.0f};
    int vertices{0};
};

Blob blobOf(entt::registry& registry, const glm::mat4& viewProj, ImU32 wanted) {
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSize(ImVec2(1920.0f, 1080.0f));
    ImGui::Begin("game", nullptr, ImGuiWindowFlags_NoDecoration);

    UICanvas::UIPointer pointer;
    pointer.position = glm::vec2(-4000.0f, -4000.0f);
    UICanvas::UIKeyboard keyboard;
    UISystem::Render(registry, UIRect{glm::vec2(0.0f, 0.0f), glm::vec2(1920.0f, 1080.0f)},
                     pointer, keyboard, viewProj);

    ImGui::End();
    ImGui::Render();

    Blob blob;
    glm::vec2 sum(0.0f);
    const ImDrawData* data = ImGui::GetDrawData();
    for (int list = 0; data != nullptr && list < data->CmdListsCount; ++list) {
        const ImDrawList* commands = data->CmdLists[list];
        for (int v = 0; v < commands->VtxBuffer.Size; ++v) {
            if (commands->VtxBuffer[v].col != wanted) continue;
            const glm::vec2 at(commands->VtxBuffer[v].pos.x, commands->VtxBuffer[v].pos.y);
            if (blob.vertices == 0) {
                blob.min = at;
                blob.max = at;
            } else {
                blob.min = glm::min(blob.min, at);
                blob.max = glm::max(blob.max, at);
            }
            sum += at;
            ++blob.vertices;
        }
    }
    if (blob.vertices > 0) blob.centre = sum / static_cast<float>(blob.vertices);
    return blob;
}

entt::entity addDiscAt(entt::registry& registry, const glm::vec3& world) {
    const auto entity = registry.create();
    registry.emplace<TransformComponent>(entity).position = world;
    auto& shape = registry.emplace<UIShapeComponent>(entity);
    shape.kind = UIShapeComponent::Kind::Disc;
    shape.radius = 30.0f;
    shape.color = toVec4(kMarker);
    return entity;
}

void testAWorldSpaceMarkerIsDrawnWhereTheCameraPutsIt() {
    HeadlessImGui imgui;
    entt::registry registry;
    const Supersonic::CameraComponent cam = lookingAtTheOrigin();
    const glm::mat4 viewProj = cam.getProjectionMatrix() * cam.getViewMatrix();

    // A point up and to the right of the origin, so "the centre of the screen"
    // is not the answer by accident.
    const glm::vec3 world(1.5f, 0.75f, 0.0f);
    addDiscAt(registry, world);

    glm::vec3 expected(0.0f);
    CHECK_MSG(UICanvas::ProjectToScreen(viewProj, world,
                                        UIRect{glm::vec2(0.0f, 0.0f), glm::vec2(1920.0f, 1080.0f)},
                                        expected),
              "the fixture point must be in front of the camera");

    const Blob blob = blobOf(registry, viewProj, kMarker);
    CHECK_MSG(blob.vertices > 0, "the marker must be drawn at all");
    if (blob.vertices == 0) return;

    // A filled circle's vertices average to its centre. Loose by a pixel,
    // because ImGui's fan has a centre vertex that pulls the mean very
    // slightly - the question is whether it is at the projected point or at a
    // screen corner, and those are hundreds of pixels apart.
    CHECK_MSG(std::fabs(blob.centre.x - expected.x) < 2.0f,
              "the marker must sit where the point projects in x");
    CHECK_MSG(std::fabs(blob.centre.y - expected.y) < 2.0f,
              "and in y");
    CHECK_MSG(expected.x > 1000.0f && expected.y < 540.0f,
              "and the fixture must be off-centre, or this proves nothing");
}

void testTheSameMarkerInScreenSpaceIgnoresTheCameraEntirely() {
    // The control. Same component, same colour, same radius - only worldSpace
    // is different, and the answer must move to the anchor.
    HeadlessImGui imgui;
    entt::registry registry;
    const Supersonic::CameraComponent cam = lookingAtTheOrigin();
    const glm::mat4 viewProj = cam.getProjectionMatrix() * cam.getViewMatrix();

    const auto entity = addDiscAt(registry, glm::vec3(1.5f, 0.75f, 0.0f));
    auto& shape = registry.get<UIShapeComponent>(entity);
    shape.worldSpace = false;
    shape.anchor = UIAnchor::TopLeft;
    shape.offset = glm::vec2(100.0f, 60.0f);

    const Blob blob = blobOf(registry, viewProj, kMarker);
    CHECK_MSG(blob.vertices > 0, "a screen-space marker must still be drawn");
    if (blob.vertices == 0) return;

    CHECK_MSG(std::fabs(blob.centre.x - 100.0f) < 2.0f, "it must sit at its anchor in x");
    CHECK_MSG(std::fabs(blob.centre.y - 60.0f) < 2.0f, "and in y");
}

void testAMarkerBehindTheCameraIsNotDrawnAtAll() {
    // Without the cull it projects to a MIRRORED position in front of the
    // viewer, which reads as a selection nobody made, on a unit that is not
    // there. Absent is the right answer, not "somewhere harmless".
    HeadlessImGui imgui;
    entt::registry registry;
    const Supersonic::CameraComponent cam = lookingAtTheOrigin();
    const glm::mat4 viewProj = cam.getProjectionMatrix() * cam.getViewMatrix();

    addDiscAt(registry, glm::vec3(1.5f, 0.75f, 20.0f)); // behind the eye at z=5

    const Blob blob = blobOf(registry, viewProj, kMarker);
    CHECK_EQ(blob.vertices, 0);
}

void testAWorldSpaceLabelIsDrawnWhereTheCameraPutsIt() {
    // 2.4 of the port plan, in a running frame rather than as a projection
    // function with tests. A name plate is centred on the point rather than
    // hung off it, so its glyph vertices straddle the projected x.
    HeadlessImGui imgui;
    entt::registry registry;
    const Supersonic::CameraComponent cam = lookingAtTheOrigin();
    const glm::mat4 viewProj = cam.getProjectionMatrix() * cam.getViewMatrix();

    const glm::vec3 world(-1.5f, 0.5f, 0.0f);
    const auto entity = registry.create();
    registry.emplace<TransformComponent>(entity).position = world;
    auto& text = registry.emplace<UITextComponent>(entity);
    text.text = "Wolf";
    text.worldSpace = true;
    // Zeroed, and it does not default to zero: UITextComponent::offset is
    // {24,24} for a screen-anchored label, and 24 pixels is a third of this
    // string. A name plate would set it deliberately to sit above a head.
    text.offset = glm::vec2(0.0f, 0.0f);
    text.shadow = false;  // one colour, so the blob is only the glyphs
    text.color = toVec4(kMarker);

    glm::vec3 expected(0.0f);
    CHECK(UICanvas::ProjectToScreen(viewProj, world,
                                    UIRect{glm::vec2(0.0f, 0.0f), glm::vec2(1920.0f, 1080.0f)},
                                    expected));

    const Blob blob = blobOf(registry, viewProj, kMarker);
    CHECK_MSG(blob.vertices > 0, "the label must actually reach the draw list");
    if (blob.vertices == 0) return;

    // The two edges, not the mean. A label hung off the point instead of
    // centred on it puts the point ON its left edge, so the left gap collapses
    // to nothing while the right one grows to the whole string - and a mean
    // moves by exactly as much as glyph shapes move it anyway.
    const float leftGap = expected.x - blob.min.x;
    const float rightGap = blob.max.x - expected.x;
    const float width = blob.max.x - blob.min.x;
    CHECK_MSG(width > 20.0f, "the label must have some width to be centred at all");
    CHECK_MSG(std::fabs(leftGap - rightGap) < width * 0.25f,
              "the projected point must fall in the middle of the label, not at its edge");

    const float topGap = expected.y - blob.min.y;
    const float bottomGap = blob.max.y - expected.y;
    const float height = blob.max.y - blob.min.y;
    CHECK_MSG(std::fabs(topGap - bottomGap) < height * 0.6f,
              "and near the middle vertically - glyphs sit high in their line box");

    CHECK_MSG(expected.x < 800.0f, "and the fixture must be left of centre");
}

// The label the alignment tests draw. Any text would do: the checks below
// compare the ink with the box it was measured into, never with a guess at
// the font's side bearings.
constexpr const char* kLabel = "Town Hall";
constexpr float kLabelSize = 32.0f;  // UITextComponent's default, in pixels at 1080

// A world label at `world`, in one colour and with no shadow, aligned `align`
// and offset by `offset` authored units, drawn once; its glyphs' extent.
Blob worldLabelBlob(const glm::vec3& world, UITextComponent::Align align,
                    const glm::vec2& offset, const glm::mat4& viewProj) {
    entt::registry registry;
    const auto entity = registry.create();
    registry.emplace<TransformComponent>(entity).position = world;
    auto& text = registry.emplace<UITextComponent>(entity);
    text.text = kLabel;
    text.worldSpace = true;
    text.offset = offset;
    text.shadow = false;
    text.color = toVec4(kMarker);
    text.align = align;
    return blobOf(registry, viewProj, kMarker);
}

// How far the label's ink starts inside its box: drawn in screen space with
// its box at x = 40 exactly, a whole pixel, so nothing is truncated.
float inkInset() {
    entt::registry registry;
    const auto entity = registry.create();
    auto& text = registry.emplace<UITextComponent>(entity);
    text.text = kLabel;
    text.anchor = UIAnchor::TopLeft;
    text.offset = glm::vec2(40.0f, 40.0f);
    text.shadow = false;
    text.color = toVec4(kMarker);
    return blobOf(registry, glm::mat4(1.0f), kMarker).min.x - 40.0f;
}

// The width the label is measured at, asked of the font UISystem asks.
float labelWidth() {
    ImGui::NewFrame();
    const float width = ImGui::GetFont()->CalcTextSizeA(kLabelSize, FLT_MAX, 0.0f, kLabel).x;
    ImGui::EndFrame();
    return width;
}

void testALeftAlignedWorldLabelStartsAtItsPoint() {
    // What a building's name needs: its first letter on the building's left
    // edge whatever the name's length. Centred, "Farm" and "Town Hall" start
    // in different places and no one offset lines both up.
    HeadlessImGui imgui;
    const Supersonic::CameraComponent cam = lookingAtTheOrigin();
    const glm::mat4 viewProj = cam.getProjectionMatrix() * cam.getViewMatrix();
    const glm::vec3 world(-1.5f, 0.5f, 0.0f);
    glm::vec3 expected(0.0f);
    CHECK(UICanvas::ProjectToScreen(viewProj, world,
                                    UIRect{glm::vec2(0.0f, 0.0f), glm::vec2(1920.0f, 1080.0f)},
                                    expected));

    const Blob left = worldLabelBlob(world, UITextComponent::Align::Left, glm::vec2(0.0f), viewProj);
    CHECK_MSG(left.vertices > 0, "the label must reach the draw list");
    if (left.vertices == 0) return;

    // The box starts at the point, so the ink starts where it starts inside
    // any box - to the pixel ImGui truncates a line's start to. Centred, it
    // would be half the label's width away.
    const float boxLeft = left.min.x - inkInset();
    CHECK_MSG(boxLeft > expected.x - 1.0f && boxLeft <= expected.x + 0.001f,
              "its box starts at the projected x: " + std::to_string(boxLeft) + " against " +
                  std::to_string(expected.x));
    CHECK_MSG(left.max.x > expected.x + 20.0f, "and the label lies to the right of it");

    // The offset is measured from the point as before: ten authored units,
    // which at 1080 is ten pixels.
    const Blob moved = worldLabelBlob(world, UITextComponent::Align::Left, glm::vec2(10.0f, 0.0f),
                                      viewProj);
    CHECK_MSG(std::fabs((moved.min.x - left.min.x) - 10.0f) < 0.01f,
              "and an offset moves it from there by exactly its amount");
}

void testARightAlignedWorldLabelEndsAtItsPoint() {
    HeadlessImGui imgui;
    const Supersonic::CameraComponent cam = lookingAtTheOrigin();
    const glm::mat4 viewProj = cam.getProjectionMatrix() * cam.getViewMatrix();
    const glm::vec3 world(1.5f, 0.75f, 0.0f);
    glm::vec3 expected(0.0f);
    CHECK(UICanvas::ProjectToScreen(viewProj, world,
                                    UIRect{glm::vec2(0.0f, 0.0f), glm::vec2(1920.0f, 1080.0f)},
                                    expected));

    const Blob right = worldLabelBlob(world, UITextComponent::Align::Right, glm::vec2(0.0f), viewProj);
    CHECK_MSG(right.vertices > 0, "the label must reach the draw list");
    if (right.vertices == 0) return;

    // The box ends at the point: it starts one measured width before it.
    const float width = labelWidth();
    CHECK_MSG(width > 40.0f, "the label has a width worth aligning");
    const float boxRight = right.min.x - inkInset() + width;
    CHECK_MSG(boxRight > expected.x - 1.0f && boxRight <= expected.x + 0.001f,
              "its box ends at the projected x: " + std::to_string(boxRight) + " against " +
                  std::to_string(expected.x));
    CHECK_MSG(right.min.x < expected.x - 20.0f, "and the label lies to the left of it");
}

void testAlignmentMovesALabelSidewaysAndNothingElse() {
    // Centre is exactly halfway between the two edges, and all three share
    // one line: alignment is a horizontal choice, and the vertical centring
    // every world label had is untouched.
    HeadlessImGui imgui;
    const Supersonic::CameraComponent cam = lookingAtTheOrigin();
    const glm::mat4 viewProj = cam.getProjectionMatrix() * cam.getViewMatrix();
    const glm::vec3 world(-0.5f, -0.25f, 0.0f);

    const Blob left = worldLabelBlob(world, UITextComponent::Align::Left, glm::vec2(0.0f), viewProj);
    const Blob centre = worldLabelBlob(world, UITextComponent::Align::Center, glm::vec2(0.0f), viewProj);
    const Blob right = worldLabelBlob(world, UITextComponent::Align::Right, glm::vec2(0.0f), viewProj);
    CHECK_MSG(left.vertices > 0 && left.vertices == centre.vertices &&
                  centre.vertices == right.vertices,
              "the same glyphs, three times");

    const float toLeft = left.min.x - centre.min.x;
    const float toRight = centre.min.x - right.min.x;
    CHECK_MSG(toLeft > 20.0f, "left moves the label right, by half its width");
    // To a pixel: ImGui truncates where a line of text starts, so the two
    // half-widths can land either side of a pixel boundary.
    CHECK_MSG(std::fabs(toLeft - toRight) <= 1.0f,
              "and right moves it left by the same amount: " + std::to_string(toLeft) + " and " +
                  std::to_string(toRight));
    CHECK_MSG(left.min.y == centre.min.y && centre.min.y == right.min.y &&
                  left.max.y == centre.max.y && centre.max.y == right.max.y,
              "on exactly the same line");
}

void testScreenTextIgnoresTheAlignment() {
    // A screen label's anchor places its box; the alignment is for a label
    // hung from a point, and must not move one hung from an edge.
    HeadlessImGui imgui;
    const auto drawnAt = [](UITextComponent::Align align) {
        entt::registry registry;
        const auto entity = registry.create();
        auto& text = registry.emplace<UITextComponent>(entity);
        text.text = "Score: 10";
        text.anchor = UIAnchor::TopLeft;
        text.offset = glm::vec2(40.0f, 40.0f);
        text.shadow = false;
        text.color = toVec4(kMarker);
        text.align = align;
        return blobOf(registry, glm::mat4(1.0f), kMarker);
    };
    const Blob centre = drawnAt(UITextComponent::Align::Center);
    const Blob left = drawnAt(UITextComponent::Align::Left);
    const Blob right = drawnAt(UITextComponent::Align::Right);
    CHECK_MSG(centre.vertices > 0, "the label is drawn");
    CHECK_MSG(left.min == centre.min && left.max == centre.max && right.min == centre.min &&
                  right.max == centre.max,
              "and drawn in one place whatever its alignment says");
}

// The box every glyph of one colour lands in, which for a paragraph is the
// paragraph's own extent.
struct Extent {
    float minX{1e9f}, minY{1e9f}, maxX{-1e9f}, maxY{-1e9f};
    int vertices{0};

    float width() const { return maxX - minX; }
    float height() const { return maxY - minY; }
};

// `screen` is the rect the UI is laid out against, and it is a parameter
// rather than a constant because the reference height is 1080: at exactly that
// size every authored unit is one pixel, the scale factor is one, and a
// mutation that dropped the scale entirely changed nothing any test could see.
Extent measureDrawn(entt::registry& registry, ImU32 colour,
                    const glm::vec2& screen = glm::vec2(1920.0f, 1080.0f)) {
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSize(ImVec2(screen.x, screen.y));
    ImGui::Begin("game", nullptr, ImGuiWindowFlags_NoDecoration);

    UICanvas::UIPointer pointer;
    pointer.position = glm::vec2(-4000.0f, -4000.0f);
    UICanvas::UIKeyboard keyboard;
    UISystem::Render(registry, UIRect{glm::vec2(0.0f), screen},
                     pointer, keyboard, glm::mat4(1.0f));

    ImGui::End();
    ImGui::Render();

    // WALKED THROUGH THE COMMANDS, not straight down the vertex buffer, and
    // that is the whole difference between measuring what was submitted and
    // measuring what a reader sees.
    //
    // A clip is not in the vertices. ImGui expresses it as a rectangle on the
    // draw COMMAND and lets the scissor do the work, so a row clipped
    // entirely out of view still has its four corners sitting in the buffer at
    // the position it would have had. The first version of this read those
    // positions and reported a clipped row as drawn - and, worse, reported the
    // clip as working whenever the row happened to be outside the box for its
    // own reasons. Only geometry inside its own command's clip rectangle is
    // counted here.
    Extent out;
    const ImDrawData* data = ImGui::GetDrawData();
    for (int list = 0; data != nullptr && list < data->CmdListsCount; ++list) {
        const ImDrawList* commands = data->CmdLists[list];
        for (const ImDrawCmd& cmd : commands->CmdBuffer) {
            if (cmd.UserCallback != nullptr) continue;
            const ImVec4& clip = cmd.ClipRect;

            for (unsigned int e = 0; e < cmd.ElemCount; ++e) {
                const ImDrawIdx index = commands->IdxBuffer[static_cast<int>(cmd.IdxOffset + e)];
                const ImDrawVert& vertex =
                    commands->VtxBuffer[static_cast<int>(cmd.VtxOffset) + index];
                if (vertex.col != colour) continue;

                const ImVec2 p = vertex.pos;
                if (p.x < clip.x || p.y < clip.y || p.x > clip.z || p.y > clip.w) continue;

                out.minX = std::min(out.minX, p.x);
                out.minY = std::min(out.minY, p.y);
                out.maxX = std::max(out.maxX, p.x);
                out.maxY = std::max(out.maxY, p.y);
                ++out.vertices;
            }
        }
    }
    return out;
}

constexpr ImU32 kParagraph = IM_COL32(11, 222, 33, 255);

entt::entity addParagraph(entt::registry& registry, float wrapWidth) {
    const auto entity = registry.create();
    auto& text = registry.emplace<UITextComponent>(entity);
    text.text = "The convoy will reach the ridge at first light and the escort "
                "is expected to break formation as soon as the shelling starts.";
    text.anchor = UIAnchor::TopLeft;
    text.offset = glm::vec2(40.0f, 40.0f);
    text.fontSize = 24.0f;
    text.color = toVec4(kParagraph);
    text.wrapWidth = wrapWidth;

    // Off, so every vertex of this colour is a glyph rather than a glyph and
    // its shadow at a different alpha.
    text.shadow = false;
    return entity;
}

static void testAParagraphWithNoWrapWidthRunsOffTheScreen() {
    // The behaviour every label had, and must keep: a score, a timer and a
    // unit name are one line by nature. This is also the control for the case
    // below - without it, a test that says a wrapped paragraph is narrow would
    // pass against a font that was simply small.
    HeadlessImGui imgui;
    entt::registry registry;
    addParagraph(registry, 0.0f);

    const Extent drawn = measureDrawn(registry, kParagraph);
    CHECK_MSG(drawn.vertices > 0, "the paragraph is drawn at all");
    CHECK_MSG(drawn.width() > 1200.0f,
              "one line, and a long one: it runs most of the way across a 1920 screen");
    CHECK_MSG(drawn.height() < 40.0f, "and it is one line high");
}

static void testAWrapWidthBreaksTheParagraphIntoLines() {
    HeadlessImGui imgui;
    entt::registry registry;
    addParagraph(registry, 400.0f);

    const Extent drawn = measureDrawn(registry, kParagraph);
    CHECK_MSG(drawn.vertices > 0, "still drawn");
    CHECK_MSG(drawn.width() <= 400.0f,
              "no line is wider than the width it was given");
    CHECK_MSG(drawn.height() > 60.0f,
              "and it is several lines tall, which is the whole point");
}

static void testTheSameWordsAreDrawnWhetherTheyWrapOrNot() {
    // Wrapping must break lines, not drop words. A wrap that silently
    // truncated would look exactly like a paragraph that happened to fit.
    HeadlessImGui imgui;

    entt::registry wide;
    addParagraph(wide, 0.0f);
    const int unwrapped = measureDrawn(wide, kParagraph).vertices;

    entt::registry narrow;
    addParagraph(narrow, 400.0f);
    const int wrapped = measureDrawn(narrow, kParagraph).vertices;

    CHECK_MSG(wrapped == unwrapped,
              "the same glyphs, in a different arrangement - not fewer of them");
}

static void testARightAnchoredParagraphIsPlacedByItsWrappedWidth() {
    // THE MEASUREMENT THAT PLACES, which the cases above cannot see: they all
    // hang off the top-left, where the anchor IS the left edge and the width
    // decides nothing. A right-anchored label subtracts its own width from the
    // right edge, so measuring it unwrapped puts it a full unwrapped line to
    // the left - most of the way off the other side of the screen.
    HeadlessImGui imgui;
    entt::registry registry;

    const auto entity = addParagraph(registry, 400.0f);
    auto& text = registry.get<UITextComponent>(entity);
    text.anchor = UIAnchor::TopRight;
    text.offset = glm::vec2(40.0f, 40.0f);

    const Extent drawn = measureDrawn(registry, kParagraph);
    CHECK_MSG(drawn.vertices > 0, "drawn");
    CHECK_MSG(drawn.maxX <= 1920.0f - 40.0f + 2.0f,
              "its right edge sits where the anchor put it");
    CHECK_MSG(drawn.minX > 1920.0f - 40.0f - 420.0f,
              "and its left edge is one WRAPPED width in, not one unwrapped line:" +
                  std::to_string(drawn.minX));
}

static void testTheWrapWidthIsAuthoredUnitsAndScalesWithTheScreen() {
    // Every size here is authored at the reference height and scaled, so a
    // paragraph breaks at the same WORD on every display. A wrap width passed
    // through in raw pixels would break at a different word on each one, which
    // is the bug the whole authored-units convention exists to prevent - and
    // it is invisible at 1080 exactly, where the scale is one.
    HeadlessImGui imgui;
    entt::registry registry;
    addParagraph(registry, 400.0f);

    const Extent atReference = measureDrawn(registry, kParagraph);
    const Extent atDouble =
        measureDrawn(registry, kParagraph, glm::vec2(3840.0f, 2160.0f));

    CHECK_MSG(atReference.vertices > 0 && atDouble.vertices > 0, "drawn at both sizes");
    CHECK_MSG(atDouble.width() > atReference.width() * 1.8f,
              "at twice the height the paragraph is twice as wide in pixels:" +
                  std::to_string(atReference.width()) + " then " +
                  std::to_string(atDouble.width()));
    CHECK_MSG(atDouble.vertices == atReference.vertices,
              "and it is the same words broken in the same places, not a different wrap");
}

static void testAWrappedLabelIsGivenTheHeightItsWrapNeeds() {
    // THE HALF A DRAW-ONLY CHANGE WOULD SILENTLY GET WRONG. A stack asks each
    // child how big it is and reserves that much room; measuring a paragraph
    // unwrapped there reserves one line, and every line after the first
    // prints over whatever comes next.
    HeadlessImGui imgui;
    entt::registry registry;

    const auto column = registry.create();
    auto& stack = registry.emplace<UIStackComponent>(column);
    stack.horizontal = false;
    stack.spacing = 8.0f;
    stack.anchor = UIAnchor::TopLeft;
    stack.offset = glm::vec2(40.0f, 40.0f);

    const auto paragraph = addParagraph(registry, 400.0f);
    registry.emplace<HierarchyComponent>(paragraph).parent = column;
    registry.emplace<UIOrderComponent>(paragraph).order = 0;

    const auto below = registry.create();
    auto& marker = registry.emplace<UIPanelComponent>(below);
    marker.size = glm::vec2(120.0f, 24.0f);
    marker.color = toVec4(kHudPanel);
    registry.emplace<HierarchyComponent>(below).parent = column;
    registry.emplace<UIOrderComponent>(below).order = 1;

    const Extent text = measureDrawn(registry, kParagraph);
    const Extent panel = measureDrawn(registry, kHudPanel);

    CHECK_MSG(text.vertices > 0 && panel.vertices > 0, "both are drawn");
    CHECK_MSG(panel.minY >= text.maxY,
              "the panel below the paragraph starts below ALL of it, not below its first line");
}

// --- clipping ---------------------------------------------------------------

constexpr ImU32 kInsideRow = IM_COL32(200, 40, 200, 255);
constexpr ImU32 kOutsideRow = IM_COL32(40, 200, 200, 255);

// A viewport panel with two rows parented to it: one inside its rectangle and
// one below it, which is what a list scrolled down by one row looks like.
struct ClipFixture {
    entt::entity viewport{entt::null};
    entt::entity inside{entt::null};
    entt::entity outside{entt::null};
};

ClipFixture buildClippedList(entt::registry& registry, bool clips) {
    ClipFixture fixture;

    fixture.viewport = registry.create();
    auto& panel = registry.emplace<UIPanelComponent>(fixture.viewport);
    panel.anchor = UIAnchor::TopLeft;
    panel.offset = glm::vec2(100.0f, 100.0f);
    panel.size = glm::vec2(400.0f, 200.0f);   // (100,100) to (500,300)
    panel.color = toVec4(kOverlay);
    panel.cornerRadius = 0.0f;
    panel.clipsChildren = clips;

    // Well inside the viewport.
    fixture.inside = registry.create();
    auto& first = registry.emplace<UIPanelComponent>(fixture.inside);
    first.anchor = UIAnchor::TopLeft;
    first.offset = glm::vec2(120.0f, 140.0f);
    first.size = glm::vec2(200.0f, 40.0f);
    first.color = toVec4(kInsideRow);
    first.cornerRadius = 0.0f;
    registry.emplace<HierarchyComponent>(fixture.inside).parent = fixture.viewport;

    // Entirely below it: the row that has scrolled out of the bottom.
    fixture.outside = registry.create();
    auto& second = registry.emplace<UIPanelComponent>(fixture.outside);
    second.anchor = UIAnchor::TopLeft;
    second.offset = glm::vec2(120.0f, 400.0f);
    second.size = glm::vec2(200.0f, 40.0f);
    second.color = toVec4(kOutsideRow);
    second.cornerRadius = 0.0f;
    registry.emplace<HierarchyComponent>(fixture.outside).parent = fixture.viewport;

    return fixture;
}

static void testAnUnclippedListDrawsEveryRowWhereverItFalls() {
    // The control, and the behaviour every scene already has: without the
    // clip a row below its container is simply drawn below it.
    HeadlessImGui imgui;
    entt::registry registry;
    buildClippedList(registry, false);

    CHECK_MSG(measureDrawn(registry, kInsideRow).vertices > 0, "the row inside is drawn");
    CHECK_MSG(measureDrawn(registry, kOutsideRow).vertices > 0,
              "and so is the one below, because nothing confines it");
}

static void testAClipHidesTheRowBelowItsViewport() {
    HeadlessImGui imgui;
    entt::registry registry;
    buildClippedList(registry, true);

    const Extent inside = measureDrawn(registry, kInsideRow);
    CHECK_MSG(inside.vertices > 0, "the row inside the viewport still draws");
    CHECK_MSG(inside.minY >= 100.0f && inside.maxY <= 300.0f,
              "within the viewport it was given");

    // Nothing of the row below survives its own clip rectangle. Measured
    // through the draw commands, so this is what a reader sees rather than
    // what was submitted - ImGui keeps the vertices and lets the scissor do
    // the work, so reading the buffer alone would report the row as drawn.
    CHECK_MSG(measureDrawn(registry, kOutsideRow).vertices == 0,
              "the row below the viewport survives nowhere");
}

static void testAClippedRowTakesNoClick() {
    // THE HALF A DRAW-ONLY CHANGE WOULD LEAVE BROKEN, and the one this engine
    // has already shipped once in another form: b918b84, where hiding a
    // container left its children with no rect and they piled invisible and
    // still clickable on the screen centre. A row scrolled out of sight that
    // still takes the press is that defect wearing different clothes.
    HeadlessImGui imgui;
    entt::registry registry;
    const ClipFixture fixture = buildClippedList(registry, true);

    // A button where the clipped-away row is, so there is something whose
    // state can be read. Parented to the viewport like the rows are.
    const auto button = registry.create();
    auto& hidden = registry.emplace<UIButtonComponent>(button);
    hidden.label.clear();
    hidden.anchor = UIAnchor::TopLeft;
    hidden.offset = glm::vec2(120.0f, 400.0f);
    hidden.size = glm::vec2(200.0f, 40.0f);
    registry.emplace<HierarchyComponent>(button).parent = fixture.viewport;

    // And one inside the viewport, as the control: the same click machinery
    // must still work for a row that is visible.
    const auto reachable = registry.create();
    auto& shown = registry.emplace<UIButtonComponent>(reachable);
    shown.label.clear();
    shown.anchor = UIAnchor::TopLeft;
    shown.offset = glm::vec2(120.0f, 140.0f);
    shown.size = glm::vec2(200.0f, 40.0f);
    registry.emplace<HierarchyComponent>(reachable).parent = fixture.viewport;

    ImGui::NewFrame();
    ImGui::Begin("game", nullptr, ImGuiWindowFlags_NoDecoration);
    const UIRect rect{ glm::vec2(0.0f), glm::vec2(1920.0f, 1080.0f) };
    const UICanvas::StackedLayout layout =
        UISystem::LayoutStacks(registry, rect, ImGui::GetFont(), 1.0f);
    ImGui::End();
    ImGui::EndFrame();

    const auto press = [&](const glm::vec2& at) {
        for (int frame = 0; frame < 3; ++frame) {
            UICanvas::UIPointer pointer;
            pointer.active = true;
            pointer.position = at;
            pointer.down = frame == 1;
            pointer.wasDown = frame == 2;
            UIInput::Update(registry, rect, pointer, UICanvas::UIKeyboard{}, layout);
        }
    };

    press(glm::vec2(220.0f, 420.0f));   // dead centre of the clipped-away button
    CHECK_MSG(!registry.get<UIButtonComponent>(button).clicked,
              "a row clipped out of sight must not take the click");
    CHECK_MSG(!registry.get<UIButtonComponent>(button).hovered, "nor highlight");

    press(glm::vec2(220.0f, 160.0f));   // dead centre of the one inside
    CHECK_MSG(registry.get<UIButtonComponent>(reachable).clicked,
              "while a row inside the viewport is still reachable, so the case above "
              "is about the clip rather than about the click machinery");
}

constexpr ImU32 kClippedToggleBox = IM_COL32(210, 30, 140, 255);
constexpr ImU32 kClippedSliderTrack = IM_COL32(30, 140, 210, 255);

// A toggle and a slider that each cross the bottom edge of a viewport (S14): the box starts inside it and ends 28 below, the track likewise. `clips` is the panel's switch.
static void buildAToggleAndASliderAcrossTheViewportEdge(entt::registry& registry, bool clips) {
    const auto viewport = registry.create();
    auto& panel = registry.emplace<UIPanelComponent>(viewport);
    panel.anchor = UIAnchor::TopLeft;
    panel.offset = glm::vec2(100.0f, 100.0f);
    panel.size = glm::vec2(400.0f, 200.0f);   // (100,100) to (500,300)
    panel.color = toVec4(kOverlay);
    panel.cornerRadius = 0.0f;
    panel.clipsChildren = clips;

    const auto toggle = registry.create();
    auto& box = registry.emplace<UIToggleComponent>(toggle);
    box.label.clear();
    box.anchor = UIAnchor::TopLeft;
    box.offset = glm::vec2(120.0f, 280.0f);
    box.size = glm::vec2(320.0f, 48.0f);   // the box is 48 square: 280 to 328
    box.boxColor = toVec4(kClippedToggleBox);
    registry.emplace<HierarchyComponent>(toggle).parent = viewport;

    const auto slider = registry.create();
    auto& bar = registry.emplace<UISliderComponent>(slider);
    bar.anchor = UIAnchor::TopLeft;
    bar.offset = glm::vec2(200.0f, 200.0f);
    bar.size = glm::vec2(40.0f, 140.0f);   // a vertical bar (200 to 340): the track reaches 40 past the edge
    bar.horizontal = false;
    bar.trackColor = toVec4(kClippedSliderTrack);
    registry.emplace<HierarchyComponent>(slider).parent = viewport;
}

static void testAToggleAndASliderPartlyOutsideAClippingPanelAreCutAtItsEdge() {
    HeadlessImGui imgui;
    {
        entt::registry registry;
        buildAToggleAndASliderAcrossTheViewportEdge(registry, false);
        const Extent box = measureDrawn(registry, kClippedToggleBox);
        const Extent track = measureDrawn(registry, kClippedSliderTrack);
        CHECK_MSG(box.vertices > 0 && box.maxY > 320.0f, "the control, no clip: the toggle's box reaches its own bottom, 328");
        CHECK_MSG(track.vertices > 0 && track.maxY > 320.0f, "and the slider's track reaches past the viewport too");
    }
    {
        entt::registry registry;
        buildAToggleAndASliderAcrossTheViewportEdge(registry, true);
        const Extent box = measureDrawn(registry, kClippedToggleBox);
        const Extent track = measureDrawn(registry, kClippedSliderTrack);
        CHECK_MSG(box.vertices > 0 && box.maxY <= 300.5f, "under the clip nothing of the toggle's box is counted below the viewport's bottom edge, 300");
        CHECK_MSG(track.vertices > 0 && track.maxY <= 300.5f, "nor of the slider's track, which crosses the same edge");
    }
}

static void testNestedClipsIntersectRatherThanReplace() {
    // An inner panel wider than its container must not let its rows escape:
    // the two clips compose, and the smaller wins on every edge.
    HeadlessImGui imgui;
    entt::registry registry;

    const auto outer = registry.create();
    auto& outerPanel = registry.emplace<UIPanelComponent>(outer);
    outerPanel.anchor = UIAnchor::TopLeft;
    outerPanel.offset = glm::vec2(100.0f, 100.0f);
    outerPanel.size = glm::vec2(300.0f, 300.0f);   // to (400, 400)
    outerPanel.color = toVec4(kOverlay);
    outerPanel.cornerRadius = 0.0f;
    outerPanel.clipsChildren = true;

    const auto inner = registry.create();
    auto& innerPanel = registry.emplace<UIPanelComponent>(inner);
    innerPanel.anchor = UIAnchor::TopLeft;
    innerPanel.offset = glm::vec2(100.0f, 100.0f);
    innerPanel.size = glm::vec2(900.0f, 300.0f);   // claims out to x = 1000
    innerPanel.color = toVec4(kHudPanel);
    innerPanel.cornerRadius = 0.0f;
    innerPanel.clipsChildren = true;
    registry.emplace<HierarchyComponent>(inner).parent = outer;

    // A row that would sit at x = 600, inside the inner panel and outside the
    // outer one.
    const auto row = registry.create();
    auto& rowPanel = registry.emplace<UIPanelComponent>(row);
    rowPanel.anchor = UIAnchor::TopLeft;
    rowPanel.offset = glm::vec2(600.0f, 150.0f);
    rowPanel.size = glm::vec2(200.0f, 40.0f);
    rowPanel.color = toVec4(kInsideRow);
    rowPanel.cornerRadius = 0.0f;
    registry.emplace<HierarchyComponent>(row).parent = inner;

    // The row sits entirely at x 600..800: inside the inner panel, outside the
    // outer one. If the inner clip REPLACED its ancestor's it would survive;
    // because they intersect, none of it does.
    CHECK_MSG(measureDrawn(registry, kInsideRow).vertices == 0,
              "a row inside a panel wider than its container is still bounded by the "
              "container, because the two clips intersect rather than the inner one winning");

    // The control, so this is about the intersection rather than about the row
    // being unreachable for some other reason: the same row moved inside both
    // rectangles is drawn.
    auto& moved = registry.get<UIPanelComponent>(row);
    moved.offset = glm::vec2(150.0f, 150.0f);
    CHECK_MSG(measureDrawn(registry, kInsideRow).vertices > 0,
              "and the same row inside both rectangles is drawn");
}

static void testAClipUnderAPlainContainerStillClips() {
    // THE BUG A MUTATION FOUND, by surviving. The root test asked whether a
    // clipping panel had a parent at all, on the assumption that anything with
    // one is reached by the recursion - but the recursion only descends from
    // clipping panels. A scroll view inside an ordinary menu frame, which is
    // the shape a real HUD has, was therefore skipped as a root, reached by
    // nothing, and quietly clipped nothing at all.
    HeadlessImGui imgui;
    entt::registry registry;

    // An ordinary frame that does NOT clip.
    const auto frame = registry.create();
    auto& framePanel = registry.emplace<UIPanelComponent>(frame);
    framePanel.anchor = UIAnchor::TopLeft;
    framePanel.offset = glm::vec2(50.0f, 50.0f);
    framePanel.size = glm::vec2(900.0f, 600.0f);
    framePanel.color = toVec4(kHudButton);
    framePanel.cornerRadius = 0.0f;

    // The scroll view inside it, which does.
    const auto viewport = registry.create();
    auto& viewPanel = registry.emplace<UIPanelComponent>(viewport);
    viewPanel.anchor = UIAnchor::TopLeft;
    viewPanel.offset = glm::vec2(100.0f, 100.0f);
    viewPanel.size = glm::vec2(400.0f, 200.0f);   // (100,100) to (300,300)
    viewPanel.color = toVec4(kOverlay);
    viewPanel.cornerRadius = 0.0f;
    viewPanel.clipsChildren = true;
    registry.emplace<HierarchyComponent>(viewport).parent = frame;

    // A row scrolled out of the bottom of it.
    const auto row = registry.create();
    auto& rowPanel = registry.emplace<UIPanelComponent>(row);
    rowPanel.anchor = UIAnchor::TopLeft;
    rowPanel.offset = glm::vec2(120.0f, 400.0f);
    rowPanel.size = glm::vec2(200.0f, 40.0f);
    rowPanel.color = toVec4(kOutsideRow);
    rowPanel.cornerRadius = 0.0f;
    registry.emplace<HierarchyComponent>(row).parent = viewport;

    CHECK_MSG(measureDrawn(registry, kOutsideRow).vertices == 0,
              "a clipping panel under a plain container still confines its rows");

    // The control: the same row inside the viewport is drawn, so this is about
    // the clip rather than about the row being lost for some other reason.
    rowPanel.offset = glm::vec2(120.0f, 140.0f);
    CHECK_MSG(measureDrawn(registry, kOutsideRow).vertices > 0,
              "and the same row inside it is drawn");
}

// The screen overlay on the window (renderer/WindowOverlay.hpp): the renderer's
// callback goes into the game view's draw list right after the picture's image,
// and the backend's reset right after it, so ImGui's own state is restored
// before anything later in the list - the HUD, a later window - is drawn. Where
// in the list is all a suite can see without a device; what the callback
// records is the renderer's.
//
// The two stand-in callbacks do different things on purpose: two empty
// functions may be folded into one address by the linker, and then "the next
// command is the reset" would hold of the overlay's own callback.
int g_overlayCalls = 0;
int g_resetCalls = 0;
void standInOverlay(const ImDrawList*, const ImDrawCmd*) { ++g_overlayCalls; }
void standInReset(const ImDrawList*, const ImDrawCmd*) { ++g_resetCalls; }

constexpr ImTextureID kPicture = 0x5050;

// The command that draws the picture, in whichever list holds it: -1 for none.
struct Found {
    int list{-1};
    int command{-1};
};
Found findPicture(const ImDrawData* data) {
    for (int list = 0; data != nullptr && list < data->CmdListsCount; ++list) {
        const ImVector<ImDrawCmd>& commands = data->CmdLists[list]->CmdBuffer;
        for (int i = 0; i < commands.Size; ++i) {
            const ImDrawCmd& command = commands[i];
            if (command.UserCallback == nullptr && command.ElemCount > 0 && command.TexRef._TexData == nullptr &&
                command.TexRef._TexID == kPicture) {
                return Found{list, i};
            }
        }
    }
    return Found{};
}

// One frame: the game view's image, the overlay placed after it or not, and a
// later window over it all. Returns what placing answered.
bool drawGameView(bool place, int* commandsBeforePlacing = nullptr, int* commandsAfterPlacing = nullptr) {
    ImGui::NewFrame();
    // As the editor's game view is: no padding, so the picture fills the window from its corner.
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSize(ImVec2(1340.0f, 800.0f));
    ImGui::Begin("game", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground);
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    ImGui::Image(ImTextureRef(kPicture), ImVec2(1340.0f, 800.0f));
    bool placed = false;
    if (place) {
        ImDrawList& list = *ImGui::GetWindowDrawList();
        if (commandsBeforePlacing != nullptr) *commandsBeforePlacing = list.CmdBuffer.Size;
        placed = PlaceWindowOverlay(list, &standInOverlay, &g_overlayCalls, origin,
                                    ImVec2(origin.x + 1340.0f, origin.y + 800.0f));
        if (commandsAfterPlacing != nullptr) *commandsAfterPlacing = list.CmdBuffer.Size;
    }
    ImGui::End();
    ImGui::PopStyleVar(2);

    ImGui::SetNextWindowPos(ImVec2(40.0f, 40.0f));
    ImGui::SetNextWindowSize(ImVec2(300.0f, 120.0f));
    ImGui::Begin("later", nullptr, ImGuiWindowFlags_NoDecoration);
    ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(50.0f, 50.0f), ImVec2(150.0f, 100.0f), kHudButton);
    ImGui::End();
    ImGui::Render();
    return placed;
}

void testTheWindowOverlayIsPlacedRightAfterThePictureAndThenTheReset() {
    HeadlessImGui imgui;
    ImGui::GetPlatformIO().DrawCallback_ResetRenderState = &standInReset;

    CHECK_MSG(drawGameView(true), "placed when the backend offers a reset");
    const ImDrawData* data = ImGui::GetDrawData();
    const Found picture = findPicture(data);
    CHECK_MSG(picture.list >= 0, "the picture is drawn");
    if (picture.list < 0) return;
    const ImVector<ImDrawCmd>& commands = data->CmdLists[picture.list]->CmdBuffer;
    const bool room = picture.command + 2 < commands.Size;
    CHECK_MSG(room && commands[picture.command + 1].UserCallback == &standInOverlay,
              "the overlay's callback is the very next command");
    CHECK_MSG(room && commands[picture.command + 2].UserCallback == &standInReset, "and the reset the one after it");
    if (!room) return;

    // The call is copied into the list, and readable once Render has run.
    const std::optional<WindowOverlayCall> carried = WindowOverlayCallOf(commands[picture.command + 1]);
    CHECK_MSG(carried && carried->renderer == &g_overlayCalls && carried->imageMin[0] == 0.0f &&
                  carried->imageMin[1] == 0.0f && carried->imageMax[0] == 1340.0f && carried->imageMax[1] == 800.0f,
              "it carries the renderer and where the picture is shown");
    const std::optional<WindowOverlayCall> found = FindWindowOverlay(data, &standInOverlay);
    CHECK_MSG(found && carried && std::memcmp(&*found, &*carried, sizeof(WindowOverlayCall)) == 0,
              "FindWindowOverlay finds the same call");
    CHECK_MSG(!FindWindowOverlay(data, &standInReset), "and only the callback it is asked about");

    // A later window draws after the game view, and so over the overlay.
    int later = -1;
    for (int list = 0; list < data->CmdListsCount; ++list) {
        for (const ImDrawCmd& command : data->CmdLists[list]->CmdBuffer) {
            if (command.ElemCount > 0 && list != picture.list) later = list;
        }
    }
    CHECK_MSG(later > picture.list, "a later window's list comes after the game view's");
    CHECK_MSG(g_overlayCalls == 0 && g_resetCalls == 0, "placing calls nothing: the backend does, as it renders");

    // A frame that places nothing has nothing to find.
    drawGameView(false);
    CHECK_MSG(findPicture(ImGui::GetDrawData()).list >= 0 && !FindWindowOverlay(ImGui::GetDrawData(), &standInOverlay),
              "nothing found where nothing was placed");
}

void testTheWindowOverlayIsRefusedWithoutABackendReset() {
    // Without the reset, ImGui's next draw would run with the overlay's
    // pipeline and its set 1: so nothing is placed, and the overlay goes into
    // the picture as before.
    HeadlessImGui imgui;
    ImGui::GetPlatformIO().DrawCallback_ResetRenderState = nullptr;
    int before = -1;
    int after = -2;
    CHECK_MSG(!drawGameView(true, &before, &after), "refused with no reset to restore ImGui's state");
    CHECK_MSG(before == after, "and the draw list is as it was");
    CHECK_MSG(!FindWindowOverlay(ImGui::GetDrawData(), &standInOverlay), "nothing to find");
}

} // namespace

// S13: the draw pass takes the scale from the same place the input pass does. A panel hung 24 in from the bottom-right corner of a 1280 x 800 window, as the
// quad ImGui was given: the height rule draws it 148 x 44 and the width rule 133 x 40, at numbers worked out by hand.
static void testTheDrawPassFollowsTheScaleSettings() {
    const auto drawnRect = [](entt::registry& registry) {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(1920.0f, 1080.0f));
        ImGui::Begin("game", nullptr, ImGuiWindowFlags_NoDecoration);
        UICanvas::UIPointer pointer;
        pointer.position = glm::vec2(-4000.0f);
        UISystem::Render(registry, UIRect{glm::vec2(0.0f), glm::vec2(1280.0f, 800.0f)}, pointer, UICanvas::UIKeyboard{}, glm::mat4(1.0f));
        ImGui::End();
        ImGui::Render();
        glm::vec2 low(1e9f), high(-1e9f);
        const ImDrawData* data = ImGui::GetDrawData();
        for (int list = 0; data != nullptr && list < data->CmdListsCount; ++list) {
            for (const ImDrawVert& vertex : data->CmdLists[list]->VtxBuffer) {
                if (vertex.col != kHudPanel) continue;
                low = glm::min(low, glm::vec2(vertex.pos.x, vertex.pos.y));
                high = glm::max(high, glm::vec2(vertex.pos.x, vertex.pos.y));
            }
        }
        return UIRect{low, high};
    };
    const auto build = [](entt::registry& registry) {
        const auto entity = registry.create();
        auto& panel = registry.emplace<UIPanelComponent>(entity);
        panel.anchor = UIAnchor::BottomRight;
        panel.offset = glm::vec2(24.0f, 24.0f);
        panel.size = glm::vec2(200.0f, 60.0f);
        panel.color = toVec4(kHudPanel);
        panel.cornerRadius = 0.0f;
    };

    {
        HeadlessImGui imgui;
        entt::registry registry;
        build(registry);
        const UIRect rect = drawnRect(registry);
        CHECK_MSG(test::nearly(rect.min.x, 1114.074f, 0.01f) && test::nearly(rect.min.y, 737.778f, 0.01f) && test::nearly(rect.max.x, 1262.222f, 0.01f) &&
                      test::nearly(rect.max.y, 782.222f, 0.01f),
                  "no settings: the height rule, 148 x 44 hung 17.8 in from the corner (got " + std::to_string(rect.min.x) + "," + std::to_string(rect.min.y) + " to " +
                      std::to_string(rect.max.x) + "," + std::to_string(rect.max.y) + ")");
    }
    {
        HeadlessImGui imgui;
        entt::registry registry;
        UICanvas::UIScaleSettings settings;
        settings.mode = UICanvas::UIScaleSettings::Mode::Width;
        registry.ctx().emplace<UICanvas::UIScaleSettings>(settings);
        build(registry);
        const UIRect rect = drawnRect(registry);
        CHECK_MSG(test::nearly(rect.min.x, 1130.667f, 0.01f) && test::nearly(rect.min.y, 744.0f, 0.01f) && test::nearly(rect.max.x, 1264.0f, 0.01f) &&
                      test::nearly(rect.max.y, 784.0f, 0.01f),
                  "the width rule: 133 x 40 hung 16 in from the corner (got " + std::to_string(rect.min.x) + "," + std::to_string(rect.min.y) + " to " +
                      std::to_string(rect.max.x) + "," + std::to_string(rect.max.y) + ")");
    }
}

// S13: an image NAMED BY A PATH is drawn through the resolver in the registry context, and a border is cut against the FILE's size when the component names none.
// The fake resolver stands for the store (no device): it answers a handle and a size, and counts how it was asked.
namespace {

struct ImageDraw {
    int quads{0};                 // six indices a quad
    std::vector<ImDrawVert> vertices;   // every vertex an index named, in order
};

ImageDraw imageDrawnWith(ImTextureID id) {
    ImageDraw out;
    const ImDrawData* data = ImGui::GetDrawData();
    for (int list = 0; data != nullptr && list < data->CmdListsCount; ++list) {
        const ImDrawList* drawList = data->CmdLists[list];
        for (const ImDrawCmd& command : drawList->CmdBuffer) {
            // NOT command.GetTexID(): a command that draws the font atlas names its ImTextureData, which no backend uploaded here, and GetTexID asserts on that in
            // a build with asserts on (a Debug tree). An image an app named carries its id and no ImTextureData, which is all this looks for.
            if (command.TexRef._TexData != nullptr || command.TexRef._TexID != id) continue;
            out.quads += static_cast<int>(command.ElemCount / 6);
            for (unsigned int k = 0; k < command.ElemCount; ++k) {
                out.vertices.push_back(drawList->VtxBuffer[command.VtxOffset + drawList->IdxBuffer[command.IdxOffset + k]]);
            }
        }
    }
    return out;
}

// Every quad of every command that draws a texture an APP named (an image), whatever its id, zero included: the commands that draw the font atlas (the
// window's own background, text) name it by its ImTextureData and are not counted. So this is what was drawn as a picture at all.
int everyImageQuadDrawn() {
    int quads = 0;
    const ImDrawData* data = ImGui::GetDrawData();
    for (int list = 0; data != nullptr && list < data->CmdListsCount; ++list) {
        for (const ImDrawCmd& command : data->CmdLists[list]->CmdBuffer) {
            if (command.TexRef._TexData == nullptr) quads += static_cast<int>(command.ElemCount / 6);
        }
    }
    return quads;
}

ImageDraw drawImages(entt::registry& registry) {
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSize(ImVec2(1920.0f, 1080.0f));
    ImGui::Begin("game", nullptr, ImGuiWindowFlags_NoDecoration);
    UICanvas::UIPointer pointer;
    pointer.position = glm::vec2(-4000.0f);
    UISystem::Render(registry, UIRect{glm::vec2(0.0f), glm::vec2(1920.0f, 1080.0f)}, pointer, UICanvas::UIKeyboard{}, glm::mat4(1.0f));
    ImGui::End();
    ImGui::Render();
    return imageDrawnWith(static_cast<ImTextureID>(0x1234));
}

// Stand-ins for the two draw callbacks a rendering backend publishes (they differ in what they do, so that no linker folds them into one address).
volatile int g_samplerSwitches = 0;
void switchedToNearest(const ImDrawList*, const ImDrawCmd*) { g_samplerSwitches = g_samplerSwitches + 1; }
void switchedToLinear(const ImDrawList*, const ImDrawCmd*) { g_samplerSwitches = g_samplerSwitches - 1; }

bool hasUv(const ImageDraw& draw, float u, float v) {
    for (const ImDrawVert& vertex : draw.vertices) {
        if (std::fabs(vertex.uv.x - u) < 1e-4f && std::fabs(vertex.uv.y - v) < 1e-4f) return true;
    }
    return false;
}

// HK15: a fill image. Draws one image with the handle 0x1234 on a screen of the given size, and the rectangle and UVs its vertices cover.
struct DrawnBox {
    float minX{1e9f}, minY{1e9f}, maxX{-1e9f}, maxY{-1e9f};
    float minU{1e9f}, minV{1e9f}, maxU{-1e9f}, maxV{-1e9f};
    int quads{0};
};

DrawnBox drawImageBox(entt::registry& registry, const glm::vec2& screenSize) {
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSize(ImVec2(screenSize.x, screenSize.y));
    ImGui::Begin("game", nullptr, ImGuiWindowFlags_NoDecoration);
    UICanvas::UIPointer pointer;
    pointer.position = glm::vec2(-4000.0f);
    UISystem::Render(registry, UIRect{glm::vec2(0.0f), screenSize}, pointer, UICanvas::UIKeyboard{}, glm::mat4(1.0f));
    ImGui::End();
    ImGui::Render();
    const ImageDraw draw = imageDrawnWith(static_cast<ImTextureID>(0x1234));
    DrawnBox box;
    box.quads = draw.quads;
    for (const ImDrawVert& v : draw.vertices) {
        box.minX = std::min(box.minX, v.pos.x);
        box.maxX = std::max(box.maxX, v.pos.x);
        box.minY = std::min(box.minY, v.pos.y);
        box.maxY = std::max(box.maxY, v.pos.y);
        box.minU = std::min(box.minU, v.uv.x);
        box.maxU = std::max(box.maxU, v.uv.x);
        box.minV = std::min(box.minV, v.uv.y);
        box.maxV = std::max(box.maxV, v.uv.y);
    }
    return box;
}

} // namespace

// S15, tiled, on the HUD: an image and a button's skin repeat their middle when the border says so, and the scene keeps the switch.
static void testATiledPictureIsRepeatedOnTheHud() {
    HeadlessImGui imgui;
    const auto quadsOf = [](bool tiled, float border) {
        entt::registry registry;
        const auto frame = registry.create();
        auto& image = registry.emplace<UIImageComponent>(frame);
        image.path = "assets/ui/frame.png";
        image.anchor = UIAnchor::TopLeft;
        image.offset = glm::vec2(100.0f, 100.0f);
        image.size = glm::vec2(400.0f, 200.0f);
        image.border = UIImageComponent::Border{border, border, border, border, tiled};
        registry.ctx().emplace<UIImageResolver>([](const std::string&) { return UIImageInfo{0x1234, glm::vec2(64.0f, 64.0f)}; });
        return drawImages(registry).quads;
    };
    CHECK_EQ(quadsOf(false, 16.0f), 9);
    CHECK(quadsOf(true, 16.0f) > 40);
    CHECK_EQ(quadsOf(false, 0.0f), 1);
    CHECK(quadsOf(true, 0.0f) >= 12);

    entt::registry registry;
    registry.emplace<UIImageComponent>(registry.create()).border = UIImageComponent::Border{4.0f, 4.0f, 4.0f, 4.0f};
    registry.emplace<UIButtonComponent>(registry.create()).skin.normal = "assets/ui/frame.png";
    CHECK(SceneSerializer::SerializeToString(registry).find("\"Tiled\"") == std::string::npos);
    for (auto [entity, image] : registry.view<UIImageComponent>().each()) image.border.tiled = true;
    for (auto [entity, button] : registry.view<UIButtonComponent>().each()) button.skin.border.tiled = true;
    entt::registry loaded;
    CHECK(SceneSerializer::DeserializeFromString(loaded, SceneSerializer::SerializeToString(registry)).ok);
    int kept = 0;
    for (auto [entity, image] : loaded.view<UIImageComponent>().each()) kept += image.border.tiled ? 1 : 0;
    for (auto [entity, button] : loaded.view<UIButtonComponent>().each()) kept += button.skin.border.tiled ? 1 : 0;
    CHECK_EQ(kept, 2);
}

static void testAnImageByPathUsesTheResolverAndItsSize() {
    HeadlessImGui imgui;
    int asked = 0;
    std::string lastPath;
    const auto makeScene = [](entt::registry& registry) {
        const auto frame = registry.create();
        auto& image = registry.emplace<UIImageComponent>(frame);
        image.path = "assets/ui/frame.png";
        image.anchor = UIAnchor::TopLeft;
        image.offset = glm::vec2(100.0f, 100.0f);
        image.size = glm::vec2(200.0f, 100.0f);
        image.border = UIImageComponent::Border{16.0f, 16.0f, 16.0f, 16.0f};
        image.texture = 0x9999;   // a handle that must be ignored while a path is set
        return frame;
    };

    // The file's size cuts the border: 16 pixels of a 64-pixel picture is a quarter, and nine patches are nine quads.
    {
        entt::registry registry;
        const auto frame = makeScene(registry);
        registry.ctx().emplace<UIImageResolver>([&](const std::string& path) {
            ++asked;
            lastPath = path;
            return UIImageInfo{0x1234, glm::vec2(64.0f, 64.0f)};
        });
        const ImageDraw draw = drawImages(registry);
        CHECK_MSG(asked >= 1 && lastPath == "assets/ui/frame.png", "the resolver was asked for the component's path");
        CHECK_MSG(draw.quads == 9, "a bordered image whose size comes from the file is nine-sliced (got " + std::to_string(draw.quads) + " quads)");
        CHECK_MSG(hasUv(draw, 0.25f, 0.25f) && hasUv(draw, 0.75f, 0.75f), "the cuts are at a quarter and three quarters of a 64-pixel file: 16 / 64");
        CHECK_MSG(registry.get<UIImageComponent>(frame).textureSize == glm::vec2(0.0f), "and the size is NOT written back into the component");
        CHECK_MSG(registry.get<UIImageComponent>(frame).texture == 0x9999, "nor does the generated handle change");
        CHECK_MSG(imageDrawnWith(static_cast<ImTextureID>(0x9999)).quads == 0, "the handle in `texture` is ignored while a path is set");
    }

    // An authored textureSize is an override, and wins over the file's.
    {
        entt::registry registry;
        const auto frame = makeScene(registry);
        registry.get<UIImageComponent>(frame).textureSize = glm::vec2(40.0f, 40.0f);
        registry.ctx().emplace<UIImageResolver>([](const std::string&) { return UIImageInfo{0x1234, glm::vec2(64.0f, 64.0f)}; });
        const ImageDraw draw = drawImages(registry);
        CHECK_MSG(draw.quads == 9 && hasUv(draw, 0.4f, 0.4f) && hasUv(draw, 0.6f, 0.6f) && !hasUv(draw, 0.25f, 0.25f), "an authored texture size cuts the border (16 / 40 is 0.4), not the file's");
    }

    // Half an authored size is not a size: one axis zero falls back to the file's, so the cut never divides by zero.
    {
        entt::registry registry;
        const auto frame = makeScene(registry);
        registry.get<UIImageComponent>(frame).textureSize = glm::vec2(0.0f, 40.0f);
        registry.ctx().emplace<UIImageResolver>([](const std::string&) { return UIImageInfo{0x1234, glm::vec2(64.0f, 64.0f)}; });
        const ImageDraw draw = drawImages(registry);
        CHECK_MSG(draw.quads == 9 && hasUv(draw, 0.25f, 0.25f), "a texture size authored on one axis only is not used: the file's cuts the border");
    }

    // The ordinary path image has no handle at all (`texture` is zero): it is drawn all the same.
    {
        entt::registry registry;
        const auto frame = makeScene(registry);
        registry.get<UIImageComponent>(frame).texture = 0;
        registry.ctx().emplace<UIImageResolver>([](const std::string&) { return UIImageInfo{0x1234, glm::vec2(64.0f, 64.0f)}; });
        const ImageDraw draw = drawImages(registry);
        CHECK_MSG(draw.quads == 9, "a path image whose own handle is zero is drawn from what the resolver answers (got " + std::to_string(draw.quads) + " quads)");
    }

    // Rounded corners and no border: the rounded draw takes the resolved picture too.
    {
        entt::registry registry;
        const auto frame = makeScene(registry);
        registry.get<UIImageComponent>(frame).border = UIImageComponent::Border{};
        registry.get<UIImageComponent>(frame).cornerRadius = 12.0f;
        registry.ctx().emplace<UIImageResolver>([](const std::string&) { return UIImageInfo{0x1234, glm::vec2(64.0f, 64.0f)}; });
        const ImageDraw draw = drawImages(registry);
        CHECK_MSG(draw.quads > 0 && imageDrawnWith(static_cast<ImTextureID>(0x9999)).quads == 0, "a rounded path image is drawn with the resolver's picture, not the component's handle");
    }

    // No border: one quad of the whole picture, the UV rectangle the component asked for.
    {
        entt::registry registry;
        const auto frame = makeScene(registry);
        registry.get<UIImageComponent>(frame).border = UIImageComponent::Border{};
        registry.get<UIImageComponent>(frame).uvMin = glm::vec2(0.25f, 0.5f);
        registry.get<UIImageComponent>(frame).uvMax = glm::vec2(0.75f, 1.0f);
        registry.ctx().emplace<UIImageResolver>([](const std::string&) { return UIImageInfo{0x1234, glm::vec2(64.0f, 64.0f)}; });
        const ImageDraw draw = drawImages(registry);
        CHECK_MSG(draw.quads == 1 && hasUv(draw, 0.25f, 0.5f) && hasUv(draw, 0.75f, 1.0f), "without a border it is one quad of the UV rectangle");
    }

    // A path that does not resolve draws nothing and does not crash, and so does a path with no resolver published at all.
    {
        entt::registry registry;
        makeScene(registry);
        registry.ctx().emplace<UIImageResolver>([](const std::string&) { return UIImageInfo{}; });
        drawImages(registry);
        CHECK_MSG(everyImageQuadDrawn() == 0, "an unresolvable path draws nothing");
    }
    {
        // An answer of handle zero with a size (a file that could not be read, as the store remembers it) is no picture either.
        entt::registry registry;
        makeScene(registry);
        registry.ctx().emplace<UIImageResolver>([](const std::string&) { return UIImageInfo{0, glm::vec2(64.0f, 64.0f)}; });
        drawImages(registry);
        CHECK_MSG(everyImageQuadDrawn() == 0, "a handle of zero is not drawn, whatever size comes with it (nothing is sampled from texture zero)");
    }
    {
        // A resolver that is in the context and is EMPTY (a std::function nobody filled) is no resolver.
        entt::registry registry;
        makeScene(registry);
        registry.ctx().emplace<UIImageResolver>();
        drawImages(registry);
        CHECK_MSG(everyImageQuadDrawn() == 0, "an empty resolver in the context is not called, and nothing is drawn");
        UISystem::PrefetchImages(registry);   // nor is it called by the prefetch
    }
    {
        entt::registry registry;
        makeScene(registry);
        const ImageDraw draw = drawImages(registry);
        CHECK_MSG(draw.quads == 0 && imageDrawnWith(static_cast<ImTextureID>(0x9999)).quads == 0, "with no resolver published a path draws nothing, and the handle stays ignored");
    }

    // An image with no path is what it always was: its own handle, no resolver asked.
    {
        entt::registry registry;
        const auto plain = registry.create();
        auto& image = registry.emplace<UIImageComponent>(plain);
        image.texture = 0x1234;
        image.size = glm::vec2(50.0f, 50.0f);
        int calls = 0;
        registry.ctx().emplace<UIImageResolver>([&](const std::string&) { ++calls; return UIImageInfo{0x4321, glm::vec2(8.0f)}; });
        const ImageDraw draw = drawImages(registry);
        CHECK_MSG(draw.quads == 1 && calls == 0, "an image with no path draws its handle and asks nobody");
    }

    // WHICH IMAGES ARE ASKED FOR. The resolver is asked after the cheap tests, so an image that is not drawn costs no read: an invisible one, one inside a hidden
    // container, one scrolled out of its clipping parent's sight and one on another layer than the pass being drawn. And what is drawn is drawn once, in its own
    // layer's pass, inside its own clip.
    {
        constexpr ImU32 kPathTint = IM_COL32(10, 230, 10, 255);
        const auto place = [&](entt::registry& registry, glm::vec2 offset, glm::vec2 size) {
            const auto entity = registry.create();
            auto& image = registry.emplace<UIImageComponent>(entity);
            image.path = "assets/ui/icon.png";
            image.anchor = UIAnchor::TopLeft;
            image.offset = offset;
            image.size = size;
            image.tint = toVec4(kPathTint);
            return entity;
        };
        int calls = 0;
        const auto resolverFor = [&calls](entt::registry& registry) {
            registry.ctx().insert_or_assign<UIImageResolver>(UIImageResolver([&calls](const std::string&) {
                ++calls;
                return UIImageInfo{0x1234, glm::vec2(64.0f, 64.0f)};
            }));
        };

        {   // an invisible image
            entt::registry registry;
            registry.get<UIImageComponent>(place(registry, glm::vec2(10.0f), glm::vec2(80.0f))).visible = false;
            resolverFor(registry);
            calls = 0;
            const ImageDraw draw = drawImages(registry);
            CHECK_MSG(draw.quads == 0 && calls == 0, "an invisible image draws nothing and is not asked for (asked " + std::to_string(calls) + " times)");
        }
        {   // under an entity that is switched off (core/Activation.hpp), which hides everything below it
            entt::registry registry;
            const auto container = registry.create();
            auto& box = registry.emplace<UIPanelComponent>(container);
            box.anchor = UIAnchor::TopLeft;
            box.size = glm::vec2(400.0f, 400.0f);
            registry.emplace<InactiveComponent>(container);
            registry.emplace<HierarchyComponent>(place(registry, glm::vec2(10.0f), glm::vec2(80.0f))).parent = container;
            resolverFor(registry);
            calls = 0;
            const ImageDraw draw = drawImages(registry);
            CHECK_MSG(draw.quads == 0 && calls == 0, "an image under a switched-off entity draws nothing and is not asked for (asked " + std::to_string(calls) + " times)");
        }
        {   // two layers: each image is drawn once, by its own layer's pass, and asked for once
            entt::registry registry;
            place(registry, glm::vec2(10.0f), glm::vec2(80.0f));
            const auto raised = place(registry, glm::vec2(200.0f, 10.0f), glm::vec2(80.0f));
            registry.emplace<UIOrderComponent>(raised).layer = 3;
            resolverFor(registry);
            calls = 0;
            const ImageDraw draw = drawImages(registry);
            CHECK_MSG(draw.quads == 2 && calls == 2, "an image on each of two layers is drawn once each and asked for once each (drew " + std::to_string(draw.quads) +
                                                         ", asked " + std::to_string(calls) + ")");
        }
        {   // a clipping parent: the picture inside it is drawn within the clip, the one scrolled out of it is not seen
            entt::registry registry;
            const auto viewport = registry.create();
            auto& panel = registry.emplace<UIPanelComponent>(viewport);
            panel.anchor = UIAnchor::TopLeft;
            panel.offset = glm::vec2(100.0f, 100.0f);
            panel.size = glm::vec2(400.0f, 200.0f);
            panel.color = glm::vec4(0.0f);
            panel.drawTrack = false;
            panel.clipsChildren = true;
            const auto inside = place(registry, glm::vec2(120.0f, 140.0f), glm::vec2(80.0f));
            const auto outside = place(registry, glm::vec2(120.0f, 400.0f), glm::vec2(80.0f));
            registry.emplace<HierarchyComponent>(inside).parent = viewport;
            registry.emplace<HierarchyComponent>(outside).parent = viewport;
            registry.get<UIImageComponent>(outside).tint = toVec4(IM_COL32(230, 10, 230, 255));
            resolverFor(registry);
            const Extent seen = measureDrawn(registry, kPathTint);
            CHECK_MSG(seen.vertices > 0 && seen.minY >= 100.0f && seen.maxY <= 300.0f, "an image inside a clipping parent is drawn, within the parent's rectangle");
            CHECK_MSG(measureDrawn(registry, IM_COL32(230, 10, 230, 255)).vertices == 0, "and one below the parent's rectangle survives nowhere: it is drawn inside the parent's clip");
        }
    }

    // A picture whose file asks for Nearest is drawn between the backend's two sampler-switch callbacks, and one that does not is drawn with neither. The
    // vendored ImGui Vulkan backend ignores the sampler a texture was registered with, so these callbacks are the only way a HUD picture is sampled crisp.
    // No backend runs here: the platform interface's two entries are made-up functions, which is all the draw list needs to record them.
    {
        ImDrawCallback toNearest = &switchedToNearest;
        ImDrawCallback toLinear = &switchedToLinear;
        ImGuiPlatformIO& platform = ImGui::GetPlatformIO();
        platform.DrawCallback_SetSamplerNearest = toNearest;
        platform.DrawCallback_SetSamplerLinear = toLinear;
        const auto order = [&](bool nearest, bool sliced) {
            entt::registry registry;
            const auto frame = makeScene(registry);
            if (!sliced) registry.get<UIImageComponent>(frame).border = UIImageComponent::Border{};
            registry.ctx().emplace<UIImageResolver>([nearest](const std::string&) { return UIImageInfo{0x1234, glm::vec2(64.0f, 64.0f), nearest}; });
            drawImages(registry);
            // The sequence of commands that matter: N for the switch to nearest, L for the switch back, I for a command that draws the picture, X for an empty one.
            std::string sequence;
            const ImDrawData* data = ImGui::GetDrawData();
            for (int list = 0; data != nullptr && list < data->CmdListsCount; ++list) {
                for (const ImDrawCmd& command : data->CmdLists[list]->CmdBuffer) {
                    if (command.UserCallback == toNearest) sequence += 'N';
                    else if (command.UserCallback == toLinear) sequence += 'L';
                    else if (command.UserCallback == nullptr && command.TexRef._TexData == nullptr && command.ElemCount > 0) sequence += 'I';
                    // X: an empty command that is no callback, which is what AddCallback(nullptr) leaves behind when a missing backend callback is added anyway.
                    else if (command.UserCallback == nullptr && command.ElemCount == 0) sequence += 'X';
                }
            }
            return sequence;
        };
        CHECK_MSG(order(true, true) == "NIL", "a Nearest picture, sliced into nine, is drawn between one switch to nearest and one back (got " + order(true, true) + ")");
        CHECK_MSG(order(true, false) == "NIL", "and so is a plain one (got " + order(true, false) + ")");
        CHECK_MSG(order(false, true) == "I" && order(false, false) == "I", "a picture that does not ask for Nearest is drawn with no switch at all");
        platform.DrawCallback_SetSamplerNearest = nullptr;   // a backend that published none (a headless run): nothing to switch, nothing to crash
        platform.DrawCallback_SetSamplerLinear = nullptr;
        CHECK_MSG(order(true, true) == "I", "with no backend callbacks a Nearest picture is just drawn");
    }

    // PrefetchImages asks once for every image that names a path, so the first draw after a load does not read the file.
    {
        entt::registry registry;
        makeScene(registry);
        const auto second = registry.create();
        registry.emplace<UIImageComponent>(second).path = "assets/ui/crest.png";
        registry.emplace<UIImageComponent>(registry.create());   // no path: not asked about
        std::vector<std::string> asks;
        registry.ctx().emplace<UIImageResolver>([&](const std::string& path) { asks.push_back(path); return UIImageInfo{0x1234, glm::vec2(8.0f)}; });
        UISystem::PrefetchImages(registry);
        CHECK_MSG(asks.size() == 2, "one ask for each image that names a path (got " + std::to_string(asks.size()) + ")");
        entt::registry bare;
        makeScene(bare);
        UISystem::PrefetchImages(bare);   // no resolver published: nothing to do and nothing to crash
    }
}

// HU14: the pass before the ticks is where another finger is given its button and hidden from the game. The first finger is the mouse, and stays the game's and the HUD's.
static void testThePreTickPassClaimsASecondFingerOnTheHud() {
    HeadlessImGui imgui;
    ImGui::NewFrame();
    ImGui::Begin("game", nullptr, ImGuiWindowFlags_NoDecoration);
    for (const bool asked : {false, true}) {
        Input::ClearBindings();
        entt::registry registry;
        for (int i = 0; i < 2; ++i) {
            auto& button = registry.emplace<UIButtonComponent>(registry.create());
            button.anchor = UIAnchor::TopLeft;
            button.offset = glm::vec2(40.0f, 40.0f + 200.0f * static_cast<float>(i));
            button.size = glm::vec2(200.0f, 60.0f);
        }
        registry.ctx().emplace<ViewportInfo>(ViewportInfo{UIRect{glm::vec2(0.0f), glm::vec2(1920.0f, 1080.0f)}, true});
        if (asked) registry.ctx().insert_or_assign(UICanvas::UIMultiTouchSettings{true});

        RawInputState two;
        two.mouseButtons[MouseButton::Left] = true;
        two.mousePosition = glm::vec2(100.0f, 70.0f);
        two.contacts[0] = RawContact{0, two.mousePosition};
        two.contacts[1] = RawContact{5, glm::vec2(100.0f, 270.0f)};
        two.contactCount = 2;
        Input::Update(RawInputState{});   // the first frame after a clear has no edges
        Input::Update(two);
        UISystem::ResolvePointerOwner(registry, ImGui::GetFont(), Input::MousePosition(), Input::IsMouseButtonDown(MouseButton::Left), true);
        const auto* fingers = registry.ctx().find<UIInput::UIFingers>();
        if (asked) {
            CHECK_MSG(Input::ContactClaimed(5) && !Input::ContactClaimed(0) && Input::ContactCount() == 1, "the second finger is the HUD's, the first is not claimed");
            CHECK(fingers != nullptr && fingers->held.size() == 1 && fingers->held.front().contact == 5);
        } else {
            CHECK_MSG(!Input::ContactClaimed(5) && Input::ContactCount() == 2 && fingers == nullptr, "CONTROL: a game that did not ask");
        }
    }
    Input::ClearBindings();
    ImGui::End();
    ImGui::Render();
}

static void testThePreTickPassLaysOutOnlyWhenSomethingCanOwnThePointerAndHitsWhereTheStackPutIt() {
    HeadlessImGui imgui;
    ImGui::NewFrame();
    ImGui::Begin("game", nullptr, ImGuiWindowFlags_NoDecoration);

    // A scene of labels: nothing can own the pointer, so no layout is computed, the struct is clear and the ViewportInfo is as published.
    {
        entt::registry registry;
        registry.emplace<UITextComponent>(registry.create());
        registry.ctx().emplace<ViewportInfo>(ViewportInfo{UIRect{glm::vec2(0.0f), glm::vec2(1920.0f, 1080.0f)}, true});
        CHECK_MSG(!UISystem::ResolvePointerOwner(registry, ImGui::GetFont(), glm::vec2(100.0f, 100.0f), true, true),
                  "a scene with nothing interactive computes no layout");
        CHECK(!UIInput::PointerOwner(registry).owned);
        CHECK(registry.ctx().get<ViewportInfo>().pointerOverGame);
    }

    // With a ViewportInfo and a button inside a clipping list: a press on the reachable row is the UI's, and one where the clipped-away row is, is the game's.
    {
        entt::registry registry;
        const ClipFixture fixture = buildClippedList(registry, true);
        const auto reachable = registry.create();
        auto& shown = registry.emplace<UIButtonComponent>(reachable);
        shown.label.clear();
        shown.anchor = UIAnchor::TopLeft;
        shown.offset = glm::vec2(120.0f, 140.0f);
        shown.size = glm::vec2(200.0f, 40.0f);
        registry.emplace<HierarchyComponent>(reachable).parent = fixture.viewport;
        const auto clippedAway = registry.create();
        auto& hidden = registry.emplace<UIButtonComponent>(clippedAway);
        hidden.label.clear();
        hidden.anchor = UIAnchor::TopLeft;
        hidden.offset = glm::vec2(120.0f, 400.0f);
        hidden.size = glm::vec2(200.0f, 40.0f);
        registry.emplace<HierarchyComponent>(clippedAway).parent = fixture.viewport;

        registry.ctx().emplace<ViewportInfo>(ViewportInfo{UIRect{glm::vec2(0.0f), glm::vec2(1920.0f, 1080.0f)}, true});
        CHECK(UISystem::ResolvePointerOwner(registry, ImGui::GetFont(), glm::vec2(220.0f, 160.0f), true, true));
        CHECK_MSG(UIInput::PointerOwner(registry).owned, "a press on a row inside the viewport is the UI's");
        CHECK(!registry.ctx().get<ViewportInfo>().pointerOverGame);

        registry.ctx().insert_or_assign<ViewportInfo>(ViewportInfo{UIRect{glm::vec2(0.0f), glm::vec2(1920.0f, 1080.0f)}, true});
        UISystem::ResolvePointerOwner(registry, ImGui::GetFont(), glm::vec2(220.0f, 160.0f), false, true);   // up: the release frame is still the UI's
        registry.ctx().insert_or_assign<ViewportInfo>(ViewportInfo{UIRect{glm::vec2(0.0f), glm::vec2(1920.0f, 1080.0f)}, true});   // BuildUI
        CHECK(UISystem::ResolvePointerOwner(registry, ImGui::GetFont(), glm::vec2(220.0f, 420.0f), true, true));
        CHECK_MSG(!UIInput::PointerOwner(registry).owned, "a press where a row was clipped out of sight is the game's");
        CHECK(registry.ctx().get<ViewportInfo>().pointerOverGame);

        // A pointer that is not free (locked), or a viewport that says the pointer is not over the game, is under nothing.
        registry.ctx().insert_or_assign<ViewportInfo>(ViewportInfo{UIRect{glm::vec2(0.0f), glm::vec2(1920.0f, 1080.0f)}, true});
        UISystem::ResolvePointerOwner(registry, ImGui::GetFont(), glm::vec2(220.0f, 160.0f), false, true);
        UISystem::ResolvePointerOwner(registry, ImGui::GetFont(), glm::vec2(220.0f, 160.0f), true, false);
        CHECK_MSG(!UIInput::PointerOwner(registry).owned, "a locked cursor is not on the UI");
        registry.ctx().insert_or_assign<ViewportInfo>(ViewportInfo{UIRect{glm::vec2(0.0f), glm::vec2(1920.0f, 1080.0f)}, false});
        UISystem::ResolvePointerOwner(registry, ImGui::GetFont(), glm::vec2(220.0f, 160.0f), false, true);
        UISystem::ResolvePointerOwner(registry, ImGui::GetFont(), glm::vec2(220.0f, 160.0f), true, true);
        CHECK_MSG(!UIInput::PointerOwner(registry).owned, "nor is a pointer the window says is over something else");
    }

    // The layout is made at the registry's scale and not at 1: the same list in a window half the size lands every authored unit at half the pixels.
    {
        entt::registry registry;
        const ClipFixture fixture = buildClippedList(registry, true);
        const auto reachable = registry.create();
        auto& shown = registry.emplace<UIButtonComponent>(reachable);
        shown.label.clear();
        shown.anchor = UIAnchor::TopLeft;
        shown.offset = glm::vec2(120.0f, 140.0f);
        shown.size = glm::vec2(200.0f, 40.0f);
        registry.emplace<HierarchyComponent>(reachable).parent = fixture.viewport;
        registry.ctx().emplace<ViewportInfo>(ViewportInfo{UIRect{glm::vec2(0.0f), glm::vec2(960.0f, 540.0f)}, true});
        // Authored (220,160) is the middle of the button at 1080 high; at 540 high it is (110,80), and (220,160) is no longer on it.
        UISystem::ResolvePointerOwner(registry, ImGui::GetFont(), glm::vec2(220.0f, 160.0f), true, true);
        CHECK_MSG(!UIInput::PointerOwner(registry).owned, "at half the window height the button has moved: where it was at full size is the game's");
        UISystem::ResolvePointerOwner(registry, ImGui::GetFont(), glm::vec2(220.0f, 160.0f), false, true);
        registry.ctx().insert_or_assign<ViewportInfo>(ViewportInfo{UIRect{glm::vec2(0.0f), glm::vec2(960.0f, 540.0f)}, true});
        UISystem::ResolvePointerOwner(registry, ImGui::GetFont(), glm::vec2(110.0f, 80.0f), true, true);
        CHECK_MSG(UIInput::PointerOwner(registry).owned, "and where the half-size layout puts it, the UI owns the pointer");
    }

    // No ViewportInfo at all: nothing is under the pointer, and none is made.
    {
        entt::registry registry;
        registry.emplace<UIButtonComponent>(registry.create());
        CHECK(!UISystem::ResolvePointerOwner(registry, ImGui::GetFont(), glm::vec2(960.0f, 540.0f), true, true));
        CHECK(!UIInput::PointerOwner(registry).owned);
        CHECK(registry.ctx().find<ViewportInfo>() == nullptr);
    }

    ImGui::End();
    ImGui::EndFrame();
}

// ---- S14, stage 2: toggles, sliders and skinned buttons are drawn -------------------------------------------------------------------------------------------

namespace {

// Colours no other test and nothing ImGui draws for itself uses: a vertex of one of them is a vertex of that part.
constexpr ImU32 kBoxFill = IM_COL32(201, 11, 31, 255);
constexpr ImU32 kBoxHover = IM_COL32(202, 12, 32, 255);
constexpr ImU32 kBoxPress = IM_COL32(203, 13, 33, 255);
constexpr ImU32 kMarkColour = IM_COL32(204, 14, 34, 255);
constexpr ImU32 kLabelColour = IM_COL32(205, 15, 35, 255);
constexpr ImU32 kTrackColour = IM_COL32(206, 16, 36, 255);
constexpr ImU32 kFillColour = IM_COL32(207, 17, 37, 255);
constexpr ImU32 kHandleColour = IM_COL32(208, 18, 38, 255);
constexpr ImU32 kHandleHoverColour = IM_COL32(209, 19, 39, 255);
constexpr ImU32 kFaceColour = IM_COL32(210, 20, 40, 255);

// The colour a vertex gets when its alpha is scaled by 0.45, which is how a disabled part of a widget is dimmed.
constexpr ImU32 dimmed(int r, int g, int b) { return IM_COL32(r, g, b, 115); }

// One frame of the registry with the pointer where the test says; then the extent of every vertex of one colour.
void renderWithPointer(entt::registry& registry, const UICanvas::UIPointer& pointer) {
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSize(ImVec2(1920.0f, 1080.0f));
    ImGui::Begin("game", nullptr, ImGuiWindowFlags_NoDecoration);
    UISystem::Render(registry, UIRect{glm::vec2(0.0f), glm::vec2(1920.0f, 1080.0f)}, pointer, UICanvas::UIKeyboard{}, glm::mat4(1.0f));
    ImGui::End();
    ImGui::Render();
}

Extent extentOfColour(ImU32 colour) {
    Extent out;
    const ImDrawData* data = ImGui::GetDrawData();
    for (int list = 0; data != nullptr && list < data->CmdListsCount; ++list) {
        const ImDrawList* commands = data->CmdLists[list];
        for (const ImDrawCmd& cmd : commands->CmdBuffer) {
            if (cmd.UserCallback != nullptr) continue;
            for (unsigned int e = 0; e < cmd.ElemCount; ++e) {
                const ImDrawIdx index = commands->IdxBuffer[static_cast<int>(cmd.IdxOffset + e)];
                const ImDrawVert& vertex = commands->VtxBuffer[static_cast<int>(cmd.VtxOffset) + index];
                if (vertex.col != colour) continue;
                out.minX = std::min(out.minX, vertex.pos.x);
                out.minY = std::min(out.minY, vertex.pos.y);
                out.maxX = std::max(out.maxX, vertex.pos.x);
                out.maxY = std::max(out.maxY, vertex.pos.y);
                ++out.vertices;
            }
        }
    }
    return out;
}

// The area of the triangles whose three corners are all this colour: what a shape of one colour covers, which an extent cannot tell (a disc and a box share a square).
float areaOfColour(ImU32 colour) {
    float total = 0.0f;
    const ImDrawData* data = ImGui::GetDrawData();
    for (int list = 0; data != nullptr && list < data->CmdListsCount; ++list) {
        const ImDrawList* commands = data->CmdLists[list];
        for (const ImDrawCmd& cmd : commands->CmdBuffer) {
            if (cmd.UserCallback != nullptr) continue;
            for (unsigned int e = 0; e + 2 < cmd.ElemCount; e += 3) {
                ImVec2 corner[3];
                bool all = true;
                for (unsigned int k = 0; k < 3; ++k) {
                    const ImDrawIdx index = commands->IdxBuffer[static_cast<int>(cmd.IdxOffset + e + k)];
                    const ImDrawVert& vertex = commands->VtxBuffer[static_cast<int>(cmd.VtxOffset) + index];
                    all = all && vertex.col == colour;
                    corner[k] = vertex.pos;
                }
                if (!all) continue;
                total += 0.5f * std::fabs((corner[1].x - corner[0].x) * (corner[2].y - corner[0].y) - (corner[2].x - corner[0].x) * (corner[1].y - corner[0].y));
            }
        }
    }
    return total;
}

UICanvas::UIPointer pointerAtPoint(float x, float y, bool down = false) {
    UICanvas::UIPointer pointer;
    pointer.position = glm::vec2(x, y);
    pointer.down = down;
    return pointer;
}

const UICanvas::UIPointer kAway = pointerAtPoint(-4000.0f, -4000.0f);

bool within(const Extent& extent, float minX, float minY, float maxX, float maxY, float tolerance = 1.5f) {
    return extent.vertices > 0 && extent.minX >= minX - tolerance && extent.minY >= minY - tolerance && extent.maxX <= maxX + tolerance &&
           extent.maxY <= maxY + tolerance;
}

bool is(const Extent& extent, float minX, float minY, float maxX, float maxY, float tolerance = 1.5f) {
    return extent.vertices > 0 && std::fabs(extent.minX - minX) <= tolerance && std::fabs(extent.minY - minY) <= tolerance &&
           std::fabs(extent.maxX - maxX) <= tolerance && std::fabs(extent.maxY - maxY) <= tolerance;
}

std::string show(const Extent& extent) {
    return "(" + std::to_string(extent.minX) + "," + std::to_string(extent.minY) + ")-(" + std::to_string(extent.maxX) + "," + std::to_string(extent.maxY) +
           ") of " + std::to_string(extent.vertices) + " vertices";
}

entt::entity makeToggle(entt::registry& registry, int group, bool checked) {
    const auto entity = registry.create();
    auto& toggle = registry.emplace<UIToggleComponent>(entity);
    toggle.label = "Sound";
    toggle.anchor = UIAnchor::TopLeft;
    toggle.offset = glm::vec2(40.0f, 40.0f);
    toggle.size = glm::vec2(300.0f, 48.0f);
    toggle.fontSize = 24.0f;
    toggle.group = group;
    toggle.checked = checked;
    toggle.boxColor = toVec4(kBoxFill);
    toggle.hoverColor = toVec4(kBoxHover);
    toggle.pressColor = toVec4(kBoxPress);
    toggle.checkColor = toVec4(kMarkColour);
    toggle.textColor = toVec4(kLabelColour);
    return entity;
}

entt::entity makeSlider(entt::registry& registry, bool horizontal, float value) {
    const auto entity = registry.create();
    auto& slider = registry.emplace<UISliderComponent>(entity);
    slider.anchor = UIAnchor::TopLeft;
    slider.offset = glm::vec2(40.0f, 40.0f);
    slider.size = horizontal ? glm::vec2(360.0f, 36.0f) : glm::vec2(36.0f, 360.0f);
    slider.horizontal = horizontal;
    slider.value = value;
    slider.trackColor = toVec4(kTrackColour);
    slider.fillColor = toVec4(kFillColour);
    slider.handleColor = toVec4(kHandleColour);
    slider.handleHoverColor = toVec4(kHandleHoverColour);
    return entity;
}

entt::entity makeSkinnedButton(entt::registry& registry) {
    const auto entity = registry.create();
    auto& button = registry.emplace<UIButtonComponent>(entity);
    button.label = "Go";
    button.anchor = UIAnchor::TopLeft;
    button.offset = glm::vec2(100.0f, 100.0f);
    button.size = glm::vec2(200.0f, 60.0f);
    button.cornerRadius = 0.0f;
    button.color = toVec4(kFaceColour);
    button.hoverColor = toVec4(kFaceColour);
    button.pressColor = toVec4(kFaceColour);
    button.disabledColor = toVec4(kFaceColour);
    button.textColor = toVec4(kLabelColour);
    button.skin.normal = "assets/ui/normal.png";
    button.skin.hover = "assets/ui/hover.png";
    button.skin.pressed = "assets/ui/pressed.png";
    button.skin.disabled = "assets/ui/disabled.png";
    return entity;
}

// A fake store: a handle per file name, and a size of 64 square.
UIImageResolver skinResolver(std::vector<std::string>* asked = nullptr) {
    return [asked](const std::string& path) {
        if (asked != nullptr) asked->push_back(path);
        if (path == "assets/ui/normal.png") return UIImageInfo{0xA1, glm::vec2(64.0f)};
        if (path == "assets/ui/hover.png") return UIImageInfo{0xA2, glm::vec2(64.0f)};
        if (path == "assets/ui/pressed.png") return UIImageInfo{0xA3, glm::vec2(64.0f)};
        if (path == "assets/ui/disabled.png") return UIImageInfo{0xA4, glm::vec2(64.0f)};
        if (path == "assets/ui/focused.png") return UIImageInfo{0xA5, glm::vec2(64.0f)};
        if (path == "assets/ui/on.png") return UIImageInfo{0xB1, glm::vec2(32.0f)};
        if (path == "assets/ui/off.png") return UIImageInfo{0xB2, glm::vec2(32.0f)};
        if (path == "assets/ui/track.png") return UIImageInfo{0xC1, glm::vec2(64.0f, 16.0f)};
        if (path == "assets/ui/fill.png") return UIImageInfo{0xC2, glm::vec2(64.0f, 16.0f)};
        if (path == "assets/ui/handle.png") return UIImageInfo{0xC3, glm::vec2(32.0f)};
        return UIImageInfo{};   // unreadable
    };
}

int quadsOf(ImTextureID id) { return imageDrawnWith(id).quads; }

} // namespace

// Found by the stage-1 mutation pass: the wrapper hands the pass the button's state, and a wrapper that said "up" for every frame passed every case that was decided by the
// hover alone. A press that began on empty space and is held over a button is the GAME's, and only the pressed state can say so.
static void testAPressThatBeganOnEmptySpaceStaysTheGamesWhenItIsDraggedOverAButton() {
    HeadlessImGui imgui;
    ImGui::NewFrame();
    ImGui::Begin("game", nullptr, ImGuiWindowFlags_NoDecoration);
    entt::registry registry;
    const auto button = registry.create();
    auto& face = registry.emplace<UIButtonComponent>(button);
    face.label.clear();
    face.anchor = UIAnchor::TopLeft;
    face.offset = glm::vec2(100.0f, 100.0f);
    face.size = glm::vec2(200.0f, 60.0f);
    const auto published = [&] { registry.ctx().insert_or_assign<ViewportInfo>(ViewportInfo{UIRect{glm::vec2(0.0f), glm::vec2(1920.0f, 1080.0f)}, true}); };

    published();
    UISystem::ResolvePointerOwner(registry, ImGui::GetFont(), glm::vec2(900.0f, 900.0f), false, true);
    published();
    UISystem::ResolvePointerOwner(registry, ImGui::GetFont(), glm::vec2(900.0f, 900.0f), true, true);
    CHECK_MSG(!UIInput::PointerOwner(registry).owned && !UIInput::PointerOwner(registry).pressedOnUI, "a press on empty space is the game's");
    published();
    UISystem::ResolvePointerOwner(registry, ImGui::GetFont(), glm::vec2(200.0f, 130.0f), true, true);
    CHECK_MSG(!UIInput::PointerOwner(registry).owned, "and stays the game's when it is dragged over a button while it is held");
    CHECK(registry.ctx().get<ViewportInfo>().pointerOverGame);

    // Released over the button, and a new press on it, is the UI's.
    published();
    UISystem::ResolvePointerOwner(registry, ImGui::GetFont(), glm::vec2(200.0f, 130.0f), false, true);
    published();
    UISystem::ResolvePointerOwner(registry, ImGui::GetFont(), glm::vec2(200.0f, 130.0f), true, true);
    CHECK_MSG(UIInput::PointerOwner(registry).owned && UIInput::PointerOwner(registry).pressedOnUI, "a press that begins on the button is the UI's");
    ImGui::End();
    ImGui::EndFrame();
}

static void testAToggleDrawsItsBoxItsMarkAndItsLabel() {
    HeadlessImGui imgui;
    entt::registry registry;
    makeToggle(registry, 0, false);

    // Unchecked: the box is the square the rectangle's height makes at its left edge, and there is a label to its right, and no mark.
    renderWithPointer(registry, kAway);
    const Extent box = extentOfColour(kBoxFill);
    CHECK_MSG(is(box, 40.0f, 40.0f, 88.0f, 88.0f), "the box is a 48 square at the rectangle's left edge: " + show(box));
    CHECK_MSG(extentOfColour(kMarkColour).vertices == 0, "an unchecked toggle has no mark");
    const Extent label = extentOfColour(kLabelColour);
    CHECK_MSG(label.vertices > 0 && label.minX > 88.0f && label.maxX < 340.0f, "the label sits to the right of the box: " + show(label));
    CHECK_MSG(label.minY >= 40.0f - 1.0f && label.maxY <= 88.0f + 1.0f, "and on the rectangle's height: " + show(label));

    // Checked: the mark is inside the box.
    registry.get<UIToggleComponent>(registry.view<UIToggleComponent>().front()).checked = true;
    renderWithPointer(registry, kAway);
    const Extent mark = extentOfColour(kMarkColour);
    CHECK_MSG(within(mark, 40.0f, 40.0f, 88.0f, 88.0f), "the check mark is drawn inside the box: " + show(mark));
}

static void testAToggleTakesItsBoxColourFromItsState() {
    HeadlessImGui imgui;
    entt::registry registry;
    const auto entity = makeToggle(registry, 0, false);
    const glm::vec2 over(200.0f, 60.0f);

    renderWithPointer(registry, pointerAtPoint(over.x, over.y));
    CHECK_MSG(extentOfColour(kBoxHover).vertices > 0 && extentOfColour(kBoxFill).vertices == 0, "under the pointer the box is its hover colour");
    renderWithPointer(registry, pointerAtPoint(over.x, over.y, true));
    CHECK_MSG(extentOfColour(kBoxPress).vertices > 0 && extentOfColour(kBoxHover).vertices == 0, "held, its press colour, which beats the hover");

    // Disabled: dimmed, and still drawn.
    registry.get<UIToggleComponent>(entity).enabled = false;
    registry.get<UIToggleComponent>(entity).checked = true;
    renderWithPointer(registry, kAway);
    CHECK_MSG(extentOfColour(kBoxFill).vertices == 0 && extentOfColour(dimmed(201, 11, 31)).vertices > 0, "a disabled toggle still draws its box, dimmed");
    CHECK_MSG(extentOfColour(kMarkColour).vertices == 0 && extentOfColour(dimmed(204, 14, 34)).vertices > 0, "and its mark");
    CHECK_MSG(extentOfColour(kLabelColour).vertices == 0 && extentOfColour(dimmed(205, 15, 35)).vertices > 0, "and its label");

    // Hidden: nothing.
    registry.get<UIToggleComponent>(entity).enabled = true;
    registry.get<UIToggleComponent>(entity).visible = false;
    renderWithPointer(registry, kAway);
    CHECK(extentOfColour(kBoxFill).vertices == 0 && extentOfColour(kLabelColour).vertices == 0);
}

static void testARadioIsADiscWithADiscInsideIt() {
    HeadlessImGui imgui;
    entt::registry registry;
    const auto entity = makeToggle(registry, 1, false);

    renderWithPointer(registry, kAway);
    const Extent disc = extentOfColour(kBoxFill);
    CHECK_MSG(is(disc, 40.0f, 40.0f, 88.0f, 88.0f, 2.0f), "a radio's box is a circle that fills the same 48 square: " + show(disc));
    CHECK(extentOfColour(kMarkColour).vertices == 0);

    registry.get<UIToggleComponent>(entity).checked = true;
    renderWithPointer(registry, kAway);
    const Extent dot = extentOfColour(kMarkColour);
    CHECK_MSG(dot.vertices > 0 && std::fabs((dot.minX + dot.maxX) * 0.5f - 64.0f) <= 1.5f && std::fabs((dot.minY + dot.maxY) * 0.5f - 64.0f) <= 1.5f,
              "the chosen radio has a dot at the middle of its disc: " + show(dot));
    CHECK_MSG(dot.width() < 36.0f && dot.width() > 12.0f, "smaller than the disc: " + show(dot));
}

// Written for the mutation pass of stage 2 (docs/planning/2026-12-13-s14-mutants): what the first draw tests could not tell apart.
static void testARadioCoversAboutAnEighthLessThanTheCheckboxBoxOfTheSameSquare() {
    HeadlessImGui imgui;
    entt::registry registry;
    const auto radio = makeToggle(registry, 1, false);
    renderWithPointer(registry, kAway);
    const float disc = areaOfColour(kBoxFill);
    registry.clear();
    makeToggle(registry, 0, false);
    renderWithPointer(registry, kAway);
    const float box = areaOfColour(kBoxFill);
    (void)radio;
    // The 48 square: a rounded box covers about 2200 square pixels, a disc about 1800 (3.14 x 24 x 24).
    CHECK_MSG(disc > 1500.0f && disc < 1950.0f, "a radio's box is a disc: " + std::to_string(disc));
    CHECK_MSG(box > 2050.0f && box <= 2304.0f, "a checkbox's box is a rounded square: " + std::to_string(box));
}

static void testANarrowToggleDrawsABoxNoWiderThanItself() {
    HeadlessImGui imgui;
    entt::registry registry;
    const auto entity = makeToggle(registry, 0, true);
    registry.get<UIToggleComponent>(entity).size = glm::vec2(30.0f, 48.0f);
    renderWithPointer(registry, kAway);
    const Extent box = extentOfColour(kBoxFill);
    CHECK_MSG(is(box, 40.0f, 40.0f, 70.0f, 70.0f), "the box is the 30 square the narrow rectangle's width allows, at its top-left: " + show(box));
    CHECK_MSG(within(extentOfColour(kMarkColour), 40.0f, 40.0f, 70.0f, 70.0f), "and the mark is in it");
    // A rectangle too narrow for a pixel draws no box, and no mark.
    registry.get<UIToggleComponent>(entity).size = glm::vec2(0.5f, 48.0f);
    renderWithPointer(registry, kAway);
    CHECK(extentOfColour(kBoxFill).vertices == 0 && extentOfColour(kMarkColour).vertices == 0);
}

static void testTheGapBetweenABoxAndItsLabelScalesWithTheWindow() {
    HeadlessImGui imgui;
    entt::registry registry;
    makeToggle(registry, 0, false);
    const auto gapAt = [&](const glm::vec2& screen) {
        const Extent box = measureDrawn(registry, kBoxFill, screen);
        const Extent label = measureDrawn(registry, kLabelColour, screen);
        CHECK(box.vertices > 0 && label.vertices > 0);
        return label.minX - box.maxX;
    };
    const float full = gapAt(glm::vec2(1920.0f, 1080.0f));
    const float half = gapAt(glm::vec2(960.0f, 540.0f));
    // The box is a 48 square at 1080 and a 24 one at 540; the label's own first pixel is its glyph's bearing, which halves too. The gap is 10 and 5 plus that.
    CHECK_MSG(full > 9.0f && full < 14.0f, "ten pixels and a glyph's bearing at the reference height: " + std::to_string(full));
    CHECK_MSG(full - half > 4.0f, "and about half of it at half the height (" + std::to_string(full) + " against " + std::to_string(half) + ")");
}

static void testAToggleAndASliderAreDrawnOnTheirOwnLayerOnly() {
    HeadlessImGui imgui;
    entt::registry alone;
    makeToggle(alone, 0, false);
    makeSlider(alone, true, 0.5f);
    renderWithPointer(alone, kAway);
    const int boxVertices = extentOfColour(kBoxFill).vertices;
    const int trackVertices = extentOfColour(kTrackColour).vertices;
    const int handleVertices = extentOfColour(kHandleColour).vertices;
    CHECK(boxVertices > 0 && trackVertices > 0 && handleVertices > 0);

    // On layer 2, with other layers present, each is still drawn once.
    entt::registry raised;
    const auto toggle = makeToggle(raised, 0, false);
    const auto slider = makeSlider(raised, true, 0.5f);
    raised.emplace<UIOrderComponent>(toggle).layer = 2;
    raised.emplace<UIOrderComponent>(slider).layer = 2;
    const auto backdrop = raised.create();
    raised.emplace<UIPanelComponent>(backdrop);
    raised.emplace<UIOrderComponent>(backdrop).layer = 1;
    renderWithPointer(raised, kAway);
    CHECK_MSG(extentOfColour(kBoxFill).vertices == boxVertices, "a toggle on layer 2 is drawn once, not once per layer");
    CHECK_MSG(extentOfColour(kTrackColour).vertices == trackVertices && extentOfColour(kHandleColour).vertices == handleVertices, "and so is a slider");
}

static void testAFillShorterThanAPixelIsNotDrawn() {
    HeadlessImGui imgui;
    entt::registry registry;
    const auto entity = makeSlider(registry, true, 0.0f);
    registry.get<UISliderComponent>(entity).size = glm::vec2(100.0f, 1.5f);   // the handle is 1.5 long: at the minimum the fill reaches its middle, 0.75
    renderWithPointer(registry, kAway);
    CHECK_MSG(extentOfColour(kFillColour).vertices == 0, "a fill under a pixel is left out, not drawn as a sliver");
    CHECK(extentOfColour(kTrackColour).vertices > 0);
    registry.get<UISliderComponent>(entity).value = 0.5f;
    renderWithPointer(registry, kAway);
    CHECK_MSG(extentOfColour(kFillColour).vertices > 0, "half way there is a fill");
}

static void testAnIdleButtonIsNotDrawnFocusedBecauseItHasAFocusedPicture() {
    HeadlessImGui imgui;
    entt::registry registry;
    const auto entity = makeSkinnedButton(registry);
    registry.get<UIButtonComponent>(entity).skin.focused = "assets/ui/focused.png";
    registry.ctx().emplace<UIImageResolver>(skinResolver());
    renderWithPointer(registry, kAway);
    CHECK_MSG(quadsOf(static_cast<ImTextureID>(0xA5)) == 0, "nothing has the focus, so the focused picture is not drawn");
    CHECK_MSG(quadsOf(static_cast<ImTextureID>(0xA1)) == 1, "the normal one is");
}

static void testAToggleDrawsItsPictureForTheValueInPlaceOfTheBox() {
    HeadlessImGui imgui;
    entt::registry registry;
    const auto entity = makeToggle(registry, 0, true);
    auto& toggle = registry.get<UIToggleComponent>(entity);
    toggle.onImage = "assets/ui/on.png";
    toggle.offImage = "assets/ui/off.png";
    registry.ctx().emplace<UIImageResolver>(skinResolver());

    renderWithPointer(registry, kAway);
    CHECK_MSG(quadsOf(static_cast<ImTextureID>(0xB1)) == 1 && quadsOf(static_cast<ImTextureID>(0xB2)) == 0, "a checked toggle draws its on picture");
    CHECK_MSG(extentOfColour(kBoxFill).vertices == 0 && extentOfColour(kMarkColour).vertices == 0, "in place of the vector box and mark");
    const ImageDraw on = imageDrawnWith(static_cast<ImTextureID>(0xB1));
    float minX = 1e9f, maxX = -1e9f, minY = 1e9f, maxY = -1e9f;
    for (const ImDrawVert& vertex : on.vertices) {
        minX = std::min(minX, vertex.pos.x); maxX = std::max(maxX, vertex.pos.x);
        minY = std::min(minY, vertex.pos.y); maxY = std::max(maxY, vertex.pos.y);
    }
    CHECK_MSG(std::fabs(minX - 40.0f) < 0.01f && std::fabs(maxX - 88.0f) < 0.01f && std::fabs(minY - 40.0f) < 0.01f && std::fabs(maxY - 88.0f) < 0.01f,
              "over the 48 square box");
    CHECK_MSG(extentOfColour(kLabelColour).vertices > 0, "the label is still drawn");

    toggle.checked = false;
    renderWithPointer(registry, kAway);
    CHECK_MSG(quadsOf(static_cast<ImTextureID>(0xB2)) == 1 && quadsOf(static_cast<ImTextureID>(0xB1)) == 0, "unchecked, the off picture");

    // A picture that cannot be read draws the vector box (and mark), and an empty path never asks.
    toggle.checked = true;
    toggle.onImage = "assets/ui/missing.png";
    renderWithPointer(registry, kAway);
    CHECK_MSG(extentOfColour(kBoxFill).vertices > 0 && extentOfColour(kMarkColour).vertices > 0, "a picture that cannot be read leaves the vector box");
    toggle.onImage.clear();
    std::vector<std::string> asked;
    registry.ctx().insert_or_assign<UIImageResolver>(skinResolver(&asked));
    renderWithPointer(registry, kAway);
    CHECK_MSG(asked.empty(), "no path, no ask");
}

static void testASliderDrawsItsTrackItsFillAndItsHandleWhereTheValueSays() {
    HeadlessImGui imgui;
    entt::registry registry;
    const auto entity = makeSlider(registry, true, 0.5f);

    renderWithPointer(registry, kAway);
    CHECK_MSG(is(extentOfColour(kTrackColour), 40.0f, 50.8f, 400.0f, 65.2f), "the track runs the whole length at 40 percent of the thickness: " + show(extentOfColour(kTrackColour)));
    CHECK_MSG(is(extentOfColour(kFillColour), 40.0f, 50.8f, 220.0f, 65.2f), "the fill runs to the handle's centre: " + show(extentOfColour(kFillColour)));
    CHECK_MSG(is(extentOfColour(kHandleColour), 202.0f, 40.0f, 238.0f, 76.0f), "the handle is a 36 square at half the 324 of travel: " + show(extentOfColour(kHandleColour)));

    // Hovered: the handle's hover colour; held and off the bar: still.
    renderWithPointer(registry, pointerAtPoint(300.0f, 58.0f));
    CHECK_MSG(extentOfColour(kHandleHoverColour).vertices > 0 && extentOfColour(kHandleColour).vertices == 0, "under the pointer the handle takes its hover colour");
    renderWithPointer(registry, pointerAtPoint(300.0f, 58.0f, true));
    renderWithPointer(registry, pointerAtPoint(300.0f, 900.0f, true));
    CHECK_MSG(extentOfColour(kHandleHoverColour).vertices > 0, "and keeps it while it is dragged, wherever the pointer is");
    CHECK_MSG(registry.get<UISliderComponent>(entity).dragging, "(it is being dragged)");

    // At the ends of the range, and a value past them.
    registry.get<UISliderComponent>(entity).dragging = false;
    registry.get<UISliderComponent>(entity).value = 0.0f;
    renderWithPointer(registry, kAway);
    CHECK_MSG(is(extentOfColour(kHandleColour), 40.0f, 40.0f, 76.0f, 76.0f), "at the minimum the handle is at the start: " + show(extentOfColour(kHandleColour)));
    registry.get<UISliderComponent>(entity).value = 1.0f;
    renderWithPointer(registry, kAway);
    CHECK_MSG(is(extentOfColour(kHandleColour), 364.0f, 40.0f, 400.0f, 76.0f), "at the maximum its far edge is the rectangle's: " + show(extentOfColour(kHandleColour)));
    registry.get<UISliderComponent>(entity).value = 40.0f;
    renderWithPointer(registry, kAway);
    CHECK_MSG(is(extentOfColour(kHandleColour), 364.0f, 40.0f, 400.0f, 76.0f), "a value past the maximum draws at the maximum");

    // Disabled: dimmed; hidden: gone.
    registry.get<UISliderComponent>(entity).value = 0.5f;
    registry.get<UISliderComponent>(entity).enabled = false;
    renderWithPointer(registry, kAway);
    CHECK_MSG(extentOfColour(kHandleColour).vertices == 0 && extentOfColour(dimmed(208, 18, 38)).vertices > 0, "a disabled slider is drawn dimmed");
    registry.get<UISliderComponent>(entity).enabled = true;
    registry.get<UISliderComponent>(entity).visible = false;
    renderWithPointer(registry, kAway);
    CHECK(extentOfColour(kTrackColour).vertices == 0 && extentOfColour(kHandleColour).vertices == 0);
}

static void testAVerticalSliderFillsFromTheBottom() {
    HeadlessImGui imgui;
    entt::registry registry;
    makeSlider(registry, false, 0.25f);

    renderWithPointer(registry, kAway);
    CHECK_MSG(is(extentOfColour(kTrackColour), 50.8f, 40.0f, 65.2f, 400.0f), "the track stands in the middle of the width: " + show(extentOfColour(kTrackColour)));
    CHECK_MSG(is(extentOfColour(kHandleColour), 40.0f, 283.0f, 76.0f, 319.0f), "a quarter up from the bottom: " + show(extentOfColour(kHandleColour)));
    CHECK_MSG(is(extentOfColour(kFillColour), 50.8f, 301.0f, 65.2f, 400.0f), "and the fill is below the handle's centre: " + show(extentOfColour(kFillColour)));
}

static void testASliderDrawsItsPicturesAndCropsTheFill() {
    HeadlessImGui imgui;
    entt::registry registry;
    const auto entity = makeSlider(registry, true, 0.5f);
    auto& slider = registry.get<UISliderComponent>(entity);
    slider.trackImage = "assets/ui/track.png";
    slider.fillImage = "assets/ui/fill.png";
    slider.handleImage = "assets/ui/handle.png";
    registry.ctx().emplace<UIImageResolver>(skinResolver());

    renderWithPointer(registry, kAway);
    CHECK_MSG(quadsOf(static_cast<ImTextureID>(0xC1)) == 1 && quadsOf(static_cast<ImTextureID>(0xC2)) == 1 && quadsOf(static_cast<ImTextureID>(0xC3)) == 1,
              "one picture for each of the three parts");
    CHECK_MSG(extentOfColour(kTrackColour).vertices == 0 && extentOfColour(kFillColour).vertices == 0 && extentOfColour(kHandleColour).vertices == 0,
              "in place of the vector ones");

    // The fill is CROPPED to the filled part, not squashed: half the picture's width for a half-full slider (the fill is 180 of the track's 360).
    const ImageDraw fill = imageDrawnWith(static_cast<ImTextureID>(0xC2));
    float maxU = 0.0f, minU = 1.0f, maxX = -1e9f;
    for (const ImDrawVert& vertex : fill.vertices) {
        maxU = std::max(maxU, vertex.uv.x);
        minU = std::min(minU, vertex.uv.x);
        maxX = std::max(maxX, vertex.pos.x);
    }
    CHECK_MSG(std::fabs(maxU - 0.5f) < 1e-4f && minU == 0.0f, "the fill shows the first half of its picture (got " + std::to_string(minU) + ".." + std::to_string(maxU) + ")");
    CHECK_MSG(std::fabs(maxX - 220.0f) < 0.01f, "over the filled part of the track");

    // The handle's picture is over the handle's square.
    const ImageDraw handle = imageDrawnWith(static_cast<ImTextureID>(0xC3));
    float handleMin = 1e9f, handleMax = -1e9f;
    for (const ImDrawVert& vertex : handle.vertices) {
        handleMin = std::min(handleMin, vertex.pos.x);
        handleMax = std::max(handleMax, vertex.pos.x);
    }
    CHECK_MSG(std::fabs(handleMin - 202.0f) < 0.01f && std::fabs(handleMax - 238.0f) < 0.01f, "the handle's picture is over the handle's square");

    // A vertical slider crops from the bottom.
    registry.clear();
    const auto upright = makeSlider(registry, false, 0.25f);
    registry.get<UISliderComponent>(upright).fillImage = "assets/ui/fill.png";
    renderWithPointer(registry, kAway);
    const ImageDraw tall = imageDrawnWith(static_cast<ImTextureID>(0xC2));
    float minV = 1.0f, maxV = 0.0f;
    for (const ImDrawVert& vertex : tall.vertices) {
        minV = std::min(minV, vertex.uv.y);
        maxV = std::max(maxV, vertex.uv.y);
    }
    CHECK_MSG(maxV == 1.0f && minV > 0.0f && minV < 1.0f, "a vertical fill shows the BOTTOM of its picture, as much of it as is filled (got " + std::to_string(minV) + ".." + std::to_string(maxV) + ")");
    CHECK_MSG(extentOfColour(kTrackColour).vertices > 0, "(the track, with no picture, stays the vector one)");

    // A picture that cannot be read leaves the vector part.
    registry.get<UISliderComponent>(upright).fillImage = "assets/ui/missing.png";
    renderWithPointer(registry, kAway);
    CHECK_MSG(extentOfColour(kFillColour).vertices > 0, "an unreadable fill picture draws the vector fill");
}

static void testAButtonWithASkinDrawsThePictureForItsStateAndTheLabelOverIt() {
    HeadlessImGui imgui;
    entt::registry registry;
    const auto entity = makeSkinnedButton(registry);
    registry.ctx().emplace<UIImageResolver>(skinResolver());
    const auto drawnTexture = [&](const UICanvas::UIPointer& pointer) {
        renderWithPointer(registry, pointer);
        for (const ImTextureID id : {ImTextureID(0xA1), ImTextureID(0xA2), ImTextureID(0xA3), ImTextureID(0xA4), ImTextureID(0xA5)}) {
            if (quadsOf(id) > 0) return static_cast<int>(id);
        }
        return 0;
    };
    const glm::vec2 over(200.0f, 130.0f);

    CHECK_MSG(drawnTexture(kAway) == 0xA1, "idle, the normal picture");
    CHECK_MSG(extentOfColour(kFaceColour).vertices == 0, "in place of the colour fill");
    CHECK_MSG(extentOfColour(kLabelColour).vertices > 0, "and the label is drawn over it");
    CHECK_MSG(drawnTexture(pointerAtPoint(over.x, over.y)) == 0xA2, "hovered, the hover picture");
    CHECK_MSG(drawnTexture(pointerAtPoint(over.x, over.y, true)) == 0xA3, "held, the pressed picture, which beats the hover");
    registry.get<UIButtonComponent>(entity).enabled = false;
    CHECK_MSG(drawnTexture(kAway) == 0xA4, "disabled, the disabled picture");
    CHECK_MSG(drawnTexture(pointerAtPoint(over.x, over.y, true)) == 0xA4, "which beats the pressed one");
    registry.get<UIButtonComponent>(entity).enabled = true;

    // A state with no picture of its own draws the normal one.
    registry.get<UIButtonComponent>(entity).skin.hover.clear();
    CHECK_MSG(drawnTexture(pointerAtPoint(over.x, over.y)) == 0xA1, "hovered with no hover picture: the normal one");
    registry.get<UIButtonComponent>(entity).skin.disabled.clear();
    registry.get<UIButtonComponent>(entity).enabled = false;
    CHECK_MSG(drawnTexture(kAway) == 0xA1, "disabled with no disabled picture: the normal one");
    const ImageDraw dimmedPicture = imageDrawnWith(static_cast<ImTextureID>(0xA1));
    bool allDim = !dimmedPicture.vertices.empty();
    for (const ImDrawVert& vertex : dimmedPicture.vertices) allDim = allDim && ((vertex.col >> IM_COL32_A_SHIFT) & 0xFF) < 255;
    CHECK_MSG(allDim, "and it is dimmed, so a disabled button still reads as one");
    registry.get<UIButtonComponent>(entity).enabled = true;

    // The picture is over the button's rectangle (100,100)-(300,160).
    registry.get<UIButtonComponent>(entity).skin.hover = "assets/ui/hover.png";
    renderWithPointer(registry, kAway);
    const ImageDraw idle = imageDrawnWith(static_cast<ImTextureID>(0xA1));
    float minX = 1e9f, maxX = -1e9f, minY = 1e9f, maxY = -1e9f;
    for (const ImDrawVert& vertex : idle.vertices) {
        minX = std::min(minX, vertex.pos.x); maxX = std::max(maxX, vertex.pos.x);
        minY = std::min(minY, vertex.pos.y); maxY = std::max(maxY, vertex.pos.y);
    }
    CHECK_MSG(std::fabs(minX - 100.0f) < 0.01f && std::fabs(maxX - 300.0f) < 0.01f && std::fabs(minY - 100.0f) < 0.01f && std::fabs(maxY - 160.0f) < 0.01f, "over the button's rectangle");
}

static void testASkinIsNineSlicedWhenItHasABorderAndFallsBackToTheColourFill() {
    HeadlessImGui imgui;
    entt::registry registry;
    const auto entity = makeSkinnedButton(registry);
    auto& skin = registry.get<UIButtonComponent>(entity).skin;
    skin.border = UIImageComponent::Border{16.0f, 16.0f, 16.0f, 16.0f};
    registry.ctx().emplace<UIImageResolver>(skinResolver());

    renderWithPointer(registry, kAway);
    CHECK_MSG(quadsOf(static_cast<ImTextureID>(0xA1)) == 9, "a skin with a border is cut into nine from the FILE's size (got " + std::to_string(quadsOf(static_cast<ImTextureID>(0xA1))) + ")");
    CHECK_MSG(hasUv(imageDrawnWith(static_cast<ImTextureID>(0xA1)), 0.25f, 0.25f), "at a quarter of a 64-pixel picture");

    // An authored textureSize wins over the file's.
    // (40, not 32: a border that took the whole texture, 16 + 16 of 32, is a typo SliceNine refuses and the skin would fall to one quad.)
    skin.textureSize = glm::vec2(40.0f, 40.0f);
    renderWithPointer(registry, kAway);
    CHECK_MSG(hasUv(imageDrawnWith(static_cast<ImTextureID>(0xA1)), 0.4f, 0.4f), "an authored size is the override: 16 of 40 is two fifths, not the file's quarter");
    CHECK_MSG(!hasUv(imageDrawnWith(static_cast<ImTextureID>(0xA1)), 0.25f, 0.25f), "and the file's own size is no longer used");

    // A picture that cannot be read (or has not been read yet) leaves the colour fill, so a button is never invisible while its art loads.
    skin.textureSize = glm::vec2(0.0f);
    registry.ctx().insert_or_assign<UIImageResolver>(UIImageResolver([](const std::string&) { return UIImageInfo{}; }));
    renderWithPointer(registry, kAway);
    CHECK_MSG(everyImageQuadDrawn() == 0, "nothing is drawn as a picture");
    CHECK_MSG(extentOfColour(kFaceColour).vertices > 0, "and the colour fill is drawn instead");
    CHECK_MSG(extentOfColour(kLabelColour).vertices > 0, "with the label");

    // No resolver published at all: the colour fill.
    registry.ctx().erase<UIImageResolver>();
    renderWithPointer(registry, kAway);
    CHECK(extentOfColour(kFaceColour).vertices > 0);

    // No skin at all: the colour fill, as it always was, and the resolver is never asked.
    std::vector<std::string> asked;
    registry.ctx().emplace<UIImageResolver>(skinResolver(&asked));
    registry.get<UIButtonComponent>(entity).skin = UIStateSkin{};
    renderWithPointer(registry, kAway);
    CHECK(extentOfColour(kFaceColour).vertices > 0);
    CHECK_MSG(asked.empty(), "a button with no skin asks the store for nothing");
}

static void testASkinIsDrawnBetweenTheSamplerSwitchesWhenItsFileAsksForNearest() {
    HeadlessImGui imgui;
    ImGuiPlatformIO& platform = ImGui::GetPlatformIO();
    platform.DrawCallback_SetSamplerNearest = switchedToNearest;
    platform.DrawCallback_SetSamplerLinear = switchedToLinear;
    entt::registry registry;
    makeSkinnedButton(registry);
    registry.ctx().emplace<UIImageResolver>([](const std::string&) { return UIImageInfo{0xA1, glm::vec2(64.0f), true}; });
    renderWithPointer(registry, kAway);
    std::string sequence;
    const ImDrawData* data = ImGui::GetDrawData();
    for (int list = 0; data != nullptr && list < data->CmdListsCount; ++list) {
        for (const ImDrawCmd& command : data->CmdLists[list]->CmdBuffer) {
            if (command.UserCallback == switchedToNearest) sequence += 'N';
            else if (command.UserCallback == switchedToLinear) sequence += 'L';
            else if (command.UserCallback == nullptr && command.TexRef._TexData == nullptr && command.TexRef._TexID == static_cast<ImTextureID>(0xA1) && command.ElemCount > 0) sequence += 'I';
        }
    }
    CHECK_MSG(sequence == "NIL", "a Nearest skin is drawn between one switch to nearest and one back (got " + sequence + ")");
    platform.DrawCallback_SetSamplerNearest = nullptr;
    platform.DrawCallback_SetSamplerLinear = nullptr;
}

static void testWithinALayerTheWidgetsDrawInTheOrderTheInputRanksThem() {
    // Panels, buttons, toggles, sliders, fields, text: the rank order of UIInput's hit test, so the one on top of the picture is the one the pointer reaches. Overlapped
    // on purpose, one of each, and the first vertex of each colour read in draw order.
    HeadlessImGui imgui;
    entt::registry registry;
    constexpr ImU32 kPanelC = IM_COL32(211, 21, 41, 255);
    constexpr ImU32 kButtonC = IM_COL32(212, 22, 42, 255);
    constexpr ImU32 kToggleC = IM_COL32(213, 23, 43, 255);
    constexpr ImU32 kSliderC = IM_COL32(214, 24, 44, 255);
    constexpr ImU32 kFieldC = IM_COL32(215, 25, 45, 255);

    // Created in the REVERSE of the draw order, so that creation order cannot be what the test sees.
    const auto field = registry.create();
    auto& box = registry.emplace<UITextFieldComponent>(field);
    box.anchor = UIAnchor::TopLeft; box.offset = glm::vec2(40.0f, 40.0f); box.size = glm::vec2(300.0f, 48.0f); box.color = toVec4(kFieldC); box.cornerRadius = 0.0f;
    const auto slider = registry.create();
    auto& bar = registry.emplace<UISliderComponent>(slider);
    bar.anchor = UIAnchor::TopLeft; bar.offset = glm::vec2(40.0f, 40.0f); bar.size = glm::vec2(300.0f, 48.0f); bar.trackColor = toVec4(kSliderC); bar.fillColor = toVec4(kSliderC); bar.handleColor = toVec4(kSliderC);
    const auto toggle = registry.create();
    auto& flip = registry.emplace<UIToggleComponent>(toggle);
    flip.anchor = UIAnchor::TopLeft; flip.offset = glm::vec2(40.0f, 40.0f); flip.size = glm::vec2(300.0f, 48.0f); flip.boxColor = toVec4(kToggleC);
    const auto button = registry.create();
    auto& press = registry.emplace<UIButtonComponent>(button);
    press.label.clear(); press.anchor = UIAnchor::TopLeft; press.offset = glm::vec2(40.0f, 40.0f); press.size = glm::vec2(300.0f, 48.0f); press.color = toVec4(kButtonC); press.cornerRadius = 0.0f;
    const auto panel = registry.create();
    auto& plate = registry.emplace<UIPanelComponent>(panel);
    plate.anchor = UIAnchor::TopLeft; plate.offset = glm::vec2(40.0f, 40.0f); plate.size = glm::vec2(300.0f, 48.0f); plate.color = toVec4(kPanelC); plate.cornerRadius = 0.0f;

    renderWithPointer(registry, kAway);
    std::vector<ImU32> order;
    const ImDrawData* data = ImGui::GetDrawData();
    for (int list = 0; data != nullptr && list < data->CmdListsCount; ++list) {
        const ImDrawList* commands = data->CmdLists[list];
        for (int v = 0; v < commands->VtxBuffer.Size; ++v) {
            const ImU32 colour = commands->VtxBuffer[v].col;
            if ((colour == kPanelC || colour == kButtonC || colour == kToggleC || colour == kSliderC || colour == kFieldC) &&
                std::find(order.begin(), order.end(), colour) == order.end()) {
                order.push_back(colour);
            }
        }
    }
    const std::vector<ImU32> want{kPanelC, kButtonC, kToggleC, kSliderC, kFieldC};
    CHECK_MSG(order == want, "the first vertex of each, in draw order, is panel, button, toggle, slider, field (got " + std::to_string(order.size()) + " kinds)");
}

static void testPrefetchAsksForEverySkinAndWidgetPicture() {
    entt::registry registry;
    const auto button = makeSkinnedButton(registry);
    registry.get<UIButtonComponent>(button).skin.focused = "assets/ui/focused.png";
    const auto toggle = registry.create();
    registry.emplace<UIToggleComponent>(toggle).onImage = "assets/ui/on.png";
    registry.get<UIToggleComponent>(toggle).offImage = "assets/ui/off.png";
    const auto slider = registry.create();
    auto& bar = registry.emplace<UISliderComponent>(slider);
    bar.trackImage = "assets/ui/track.png";
    bar.fillImage = "assets/ui/fill.png";
    bar.handleImage = "assets/ui/handle.png";
    registry.emplace<UIButtonComponent>(registry.create());   // no skin: not asked about
    registry.emplace<UIToggleComponent>(registry.create());
    registry.emplace<UISliderComponent>(registry.create());

    std::vector<std::string> asked;
    registry.ctx().emplace<UIImageResolver>(skinResolver(&asked));
    UISystem::PrefetchImages(registry);
    std::sort(asked.begin(), asked.end());
    const std::vector<std::string> want{"assets/ui/disabled.png", "assets/ui/fill.png",     "assets/ui/focused.png", "assets/ui/handle.png", "assets/ui/hover.png",
                                        "assets/ui/normal.png",   "assets/ui/off.png",      "assets/ui/on.png",      "assets/ui/pressed.png", "assets/ui/track.png"};
    CHECK_MSG(asked == want, "one ask for each picture a button, a toggle or a slider names (got " + std::to_string(asked.size()) + ")");
}

// ---- Focus navigation drawn (S14, stage 4) ------------------------------------------------------------------------------------------------

namespace {

constexpr ImU32 kRingColour = IM_COL32(211, 21, 41, 255);
constexpr ImU32 kHigherPanel = IM_COL32(212, 22, 42, 255);

// Navigation on, the ring in a colour nothing else draws, and `entity` focused with the ring showing (or not).
void focusWithRing(entt::registry& registry, entt::entity entity, bool ringVisible = true, float thickness = 4.0f, float padding = 6.0f) {
    UICanvas::UINavigationSettings settings;
    settings.enabled = true;
    settings.ringColor = toVec4(kRingColour);
    settings.ringThickness = thickness;
    settings.ringPadding = padding;
    registry.ctx().insert_or_assign(settings);
    UICanvas::UINavigationState state;
    state.focused = entity;
    state.ringVisible = ringVisible;
    registry.ctx().insert_or_assign(state);
}

entt::entity makePlainButton(entt::registry& registry, const glm::vec2& offset, int32_t layer = 0) {
    const auto entity = registry.create();
    auto& button = registry.emplace<UIButtonComponent>(entity);
    button.anchor = UIAnchor::TopLeft;
    button.offset = offset;
    button.size = glm::vec2(200.0f, 60.0f);
    button.cornerRadius = 0.0f;
    button.color = toVec4(kFaceColour);
    button.hoverColor = toVec4(kFaceColour);
    button.pressColor = toVec4(kFaceColour);
    if (layer != 0) registry.emplace<UIOrderComponent>(entity).layer = layer;
    return entity;
}

// Where in the order the lists were filled the first triangle corner of a colour was added: a smaller number was drawn earlier, so it is UNDER a larger one.
long firstDrawnIndexOf(ImU32 colour) {
    long counter = 0;
    const ImDrawData* data = ImGui::GetDrawData();
    for (int list = 0; data != nullptr && list < data->CmdListsCount; ++list) {
        const ImDrawList* commands = data->CmdLists[list];
        for (const ImDrawCmd& cmd : commands->CmdBuffer) {
            if (cmd.UserCallback != nullptr) continue;
            for (unsigned int e = 0; e < cmd.ElemCount; ++e, ++counter) {
                const ImDrawIdx index = commands->IdxBuffer[static_cast<int>(cmd.IdxOffset + e)];
                if (commands->VtxBuffer[static_cast<int>(cmd.VtxOffset) + index].col == colour) return counter;
            }
        }
    }
    return -1;
}

} // namespace

static void testAFocusedButtonShowsItsFocusedPictureOnlyWhileTheRingShows() {
    HeadlessImGui imgui;
    entt::registry registry;
    const auto entity = makeSkinnedButton(registry);
    registry.get<UIButtonComponent>(entity).skin.focused = "assets/ui/focused.png";
    registry.ctx().emplace<UIImageResolver>(skinResolver());

    focusWithRing(registry, entity);
    renderWithPointer(registry, kAway);
    CHECK_MSG(quadsOf(static_cast<ImTextureID>(0xA5)) == 1 && quadsOf(static_cast<ImTextureID>(0xA1)) == 0, "focused with the ring showing: the focused picture, in place of the normal one");

    focusWithRing(registry, entity, false);
    renderWithPointer(registry, kAway);
    CHECK_MSG(quadsOf(static_cast<ImTextureID>(0xA5)) == 0 && quadsOf(static_cast<ImTextureID>(0xA1)) == 1, "focused with the ring hidden (the pointer has the screen): the normal one");

    focusWithRing(registry, entity);
    renderWithPointer(registry, pointerAtPoint(200.0f, 130.0f));
    CHECK_MSG(quadsOf(static_cast<ImTextureID>(0xA2)) == 1 && quadsOf(static_cast<ImTextureID>(0xA5)) == 0, "hovered and focused: the hover picture, as the skin's order says");

    const auto other = makePlainButton(registry, glm::vec2(500.0f, 500.0f));
    focusWithRing(registry, other);
    renderWithPointer(registry, kAway);
    CHECK_MSG(quadsOf(static_cast<ImTextureID>(0xA5)) == 0 && quadsOf(static_cast<ImTextureID>(0xA1)) == 1, "another element focused: this one is idle");

    // A focused button with no focused picture draws its normal one: the ring is what shows it has the focus.
    registry.get<UIButtonComponent>(entity).skin.focused.clear();
    focusWithRing(registry, entity);
    renderWithPointer(registry, kAway);
    CHECK_MSG(quadsOf(static_cast<ImTextureID>(0xA1)) == 1, "no focused picture: the normal one");
}

static void testTheFocusRingIsAnOutlineAroundTheFocusedElementAtItsPadding() {
    HeadlessImGui imgui;
    entt::registry registry;
    const auto entity = makePlainButton(registry, glm::vec2(100.0f, 100.0f));   // (100,100) to (300,160)
    makePlainButton(registry, glm::vec2(100.0f, 300.0f));
    focusWithRing(registry, entity, true, 4.0f, 6.0f);
    renderWithPointer(registry, kAway);
    const Extent ring = extentOfColour(kRingColour);
    // The path is the rectangle stood off by 6 (94,94)-(306,166) and the stroke is 4 wide, 2 each side of the path: (92,92)-(308,168).
    CHECK_MSG(is(ring, 92.0f, 92.0f, 308.0f, 168.0f, 2.0f), "the ring stands 6 off the button and is 4 thick: " + show(ring));
    const float area = areaOfColour(kRingColour);
    CHECK_MSG(area > 1500.0f && area < 3500.0f, "and it is an outline: its area is a band (" + std::to_string(area) + "), not the 216 x 76 filled");

    // Ring hidden, navigation off, nothing focused, a focus that names nothing: no ring.
    focusWithRing(registry, entity, false);
    renderWithPointer(registry, kAway);
    CHECK_MSG(extentOfColour(kRingColour).vertices == 0, "no ring while the pointer has the screen");
    focusWithRing(registry, entt::null, true);
    renderWithPointer(registry, kAway);
    CHECK_MSG(extentOfColour(kRingColour).vertices == 0, "no ring with nothing focused");
    focusWithRing(registry, entity, true);
    registry.ctx().get<UICanvas::UINavigationSettings>().enabled = false;   // the ring's colour and thickness are still the test's: only `enabled` is off
    renderWithPointer(registry, kAway);
    CHECK_MSG(extentOfColour(kRingColour).vertices == 0, "no ring when navigation is off, whatever the state says");
    focusWithRing(registry, entity, true, 0.0f, 6.0f);
    renderWithPointer(registry, kAway);
    CHECK_MSG(extentOfColour(kRingColour).vertices == 0, "and none with a thickness of nothing");
    registry.get<UIButtonComponent>(entity).visible = false;
    focusWithRing(registry, entity, true);
    renderWithPointer(registry, kAway);
    CHECK_MSG(extentOfColour(kRingColour).vertices == 0, "and none around an element that is not drawn");
}

namespace {

// A frame of the whole canvas at twice the reference height, where an authored unit is two pixels.
void renderAtTwiceTheHeight(entt::registry& registry) {
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSize(ImVec2(3840.0f, 2160.0f));
    ImGui::Begin("game", nullptr, ImGuiWindowFlags_NoDecoration);
    UISystem::Render(registry, UIRect{glm::vec2(0.0f), glm::vec2(3840.0f, 2160.0f)}, kAway, UICanvas::UIKeyboard{}, glm::mat4(1.0f));
    ImGui::End();
    ImGui::Render();
}

// How far the bottom-right corner of a colour's bounding box is from the nearest vertex of that colour: 0 for a square outline, and for corners rounded with a radius R about
// R * (sqrt(2) - 1) (the arc's midpoint is that far in from the corner of the box that holds it).
float cornerGapOf(ImU32 colour) {
    const Extent box = extentOfColour(colour);
    float best = 1e9f;
    const ImDrawData* data = ImGui::GetDrawData();
    for (int list = 0; data != nullptr && list < data->CmdListsCount; ++list) {
        const ImDrawList* commands = data->CmdLists[list];
        for (int v = 0; v < commands->VtxBuffer.Size; ++v) {
            const ImDrawVert& vertex = commands->VtxBuffer[v];
            if (vertex.col != colour) continue;
            best = std::min(best, std::hypot(box.maxX - vertex.pos.x, box.maxY - vertex.pos.y));
        }
    }
    return best;
}

}  // namespace

// A ring follows the corners of the thing it rings: a button's own radius (scaled with the UI) stood off by the padding; a toggle's box and a slider's bar are square and so is their ring,
// and so is the ring of a button with no radius. Measured as how far the corner of the ring's box is from the nearest vertex it was drawn with (0 for a square outline, R * (sqrt(2) - 1) for
// a corner of radius R: the opaque stroke runs half its thickness and half a pixel beyond the path, so R is the radius, the padding, and 2.5 at a thickness of 4 (4.5 at twice the height)).
static void testTheRingFollowsTheCornersOfARoundedButtonAndIsSquareAroundTheRest() {
    HeadlessImGui imgui;
    constexpr float kRoot2MinusOne = 0.41421356f;
    const auto roundedButton = [](entt::registry& registry, float radius) {
        const auto entity = makePlainButton(registry, glm::vec2(100.0f, 100.0f));
        auto& button = registry.get<UIButtonComponent>(entity);
        button.size = glm::vec2(300.0f, 200.0f);
        button.cornerRadius = radius;
        return entity;
    };
    {
        entt::registry registry;
        focusWithRing(registry, roundedButton(registry, 40.0f), true, 4.0f, 20.0f);
        renderWithPointer(registry, kAway);
        const float gap = cornerGapOf(kRingColour);
        CHECK_MSG(std::fabs(gap - (40.0f + 20.0f + 2.5f) * kRoot2MinusOne) <= 1.0f, "a button of radius 40 with a padding of 20 is ringed at a radius of 60: gap " + std::to_string(gap));
    }
    {
        entt::registry registry;
        focusWithRing(registry, roundedButton(registry, 40.0f), true, 4.0f, 20.0f);
        renderAtTwiceTheHeight(registry);
        const float gap = cornerGapOf(kRingColour);
        CHECK_MSG(std::fabs(gap - (80.0f + 40.0f + 4.5f) * kRoot2MinusOne) <= 1.0f, "at twice the height the radius and the padding are both twice as many pixels: gap " + std::to_string(gap));
    }
    {
        entt::registry registry;
        focusWithRing(registry, roundedButton(registry, 0.0f), true, 4.0f, 20.0f);
        renderWithPointer(registry, kAway);
        CHECK_MSG(cornerGapOf(kRingColour) < 0.5f, "a button with no radius has a square ring, whatever the padding");
    }
    {
        entt::registry registry;
        focusWithRing(registry, makeToggle(registry, 0, false), true, 4.0f, 20.0f);
        renderWithPointer(registry, kAway);
        CHECK_MSG(cornerGapOf(kRingColour) < 0.5f, "a toggle's ring is square");
    }
    {
        entt::registry registry;
        focusWithRing(registry, makeSlider(registry, true, 0.5f), true, 4.0f, 20.0f);
        renderWithPointer(registry, kAway);
        CHECK_MSG(cornerGapOf(kRingColour) < 0.5f, "and so is a slider's");
    }
}

// The ring's thickness is authored units like its padding: at twice the height a 12-unit stroke is 24 pixels, 12 each side of its path (and half a pixel for the soft edge).
static void testTheRingsThicknessScalesWithTheUI() {
    HeadlessImGui imgui;
    entt::registry registry;
    const auto entity = makePlainButton(registry, glm::vec2(100.0f, 100.0f));   // (200,200) to (600,320) at twice the height
    focusWithRing(registry, entity, true, 12.0f, 6.0f);
    renderAtTwiceTheHeight(registry);
    const Extent ring = extentOfColour(kRingColour);
    // The path stands 12 off: (188,188)-(612,332); the stroke is 24 wide.
    CHECK_MSG(is(ring, 188.0f - 12.5f, 188.0f - 12.5f, 612.0f + 12.5f, 332.0f + 12.5f, 1.0f), "a thickness of 12 is 24 pixels at twice the height: " + show(ring));
}

// A toggle and a slider are ringed where the layout put them at the UI's scale, as a button is.
static void testAToggleAndASliderAreRingedWhereTheyAreAtTwiceTheHeight() {
    HeadlessImGui imgui;
    {
        entt::registry registry;
        const auto toggle = makeToggle(registry, 0, false);   // (40,40) 300 x 48: (80,80)-(680,176) at twice the height
        focusWithRing(registry, toggle, true, 4.0f, 20.0f);
        renderAtTwiceTheHeight(registry);
        const Extent ring = extentOfColour(kRingColour);
        CHECK_MSG(is(ring, 35.5f, 35.5f, 724.5f, 220.5f, 1.0f), "a toggle's ring at twice the height: " + show(ring));
    }
    {
        entt::registry registry;
        const auto slider = makeSlider(registry, true, 0.5f);   // (40,40) 360 x 36: (80,80)-(800,152) at twice the height
        focusWithRing(registry, slider, true, 4.0f, 20.0f);
        renderAtTwiceTheHeight(registry);
        const Extent ring = extentOfColour(kRingColour);
        CHECK_MSG(is(ring, 35.5f, 35.5f, 844.5f, 196.5f, 1.0f), "a slider's ring at twice the height: " + show(ring));
    }
}

// The ring is drawn ONCE, on the layer of its element, however many layers there are: the same number of vertices with a menu raised above it and a panel between as with nothing else.
static void testTheRingIsDrawnOnceHoweverManyLayersThereAre() {
    HeadlessImGui imgui;
    int alone = 0;
    {
        entt::registry registry;
        const auto entity = makePlainButton(registry, glm::vec2(100.0f, 100.0f));
        focusWithRing(registry, entity);
        renderWithPointer(registry, kAway);
        alone = extentOfColour(kRingColour).vertices;
    }
    CHECK_MSG(alone > 0, "the ring is drawn");
    entt::registry registry;
    const auto entity = makePlainButton(registry, glm::vec2(100.0f, 100.0f));
    for (const int32_t layer : {3, 5, 7}) {
        const auto cover = registry.create();
        auto& panel = registry.emplace<UIPanelComponent>(cover);
        panel.anchor = UIAnchor::TopLeft;
        panel.offset = glm::vec2(900.0f, 100.0f * static_cast<float>(layer));
        panel.size = glm::vec2(100.0f, 50.0f);
        panel.color = toVec4(kHigherPanel);
        registry.emplace<UIOrderComponent>(cover).layer = layer;
    }
    focusWithRing(registry, entity);
    renderWithPointer(registry, kAway);
    CHECK_MSG(extentOfColour(kRingColour).vertices == alone, "with three more layers above it the ring is still drawn once (" + std::to_string(extentOfColour(kRingColour).vertices) + " vertices against " + std::to_string(alone) + ")");
}

static void testTheRingAndItsPaddingScaleWithTheScreenAndTakeTheSettingsColour() {
    HeadlessImGui imgui;
    entt::registry registry;
    const auto entity = makePlainButton(registry, glm::vec2(100.0f, 100.0f));   // at twice the reference height: (200,200) to (600,320)
    focusWithRing(registry, entity, true, 4.0f, 6.0f);
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSize(ImVec2(3840.0f, 2160.0f));
    ImGui::Begin("game", nullptr, ImGuiWindowFlags_NoDecoration);
    UISystem::Render(registry, UIRect{glm::vec2(0.0f), glm::vec2(3840.0f, 2160.0f)}, kAway, UICanvas::UIKeyboard{}, glm::mat4(1.0f));
    ImGui::End();
    ImGui::Render();
    const Extent ring = extentOfColour(kRingColour);
    // Padding 12 and thickness 8: the path (188,188)-(612,332), the outer edge 4 beyond it.
    CHECK_MSG(is(ring, 184.0f, 184.0f, 616.0f, 336.0f, 2.5f), "at twice the height the padding and the thickness are twice as many pixels: " + show(ring));
}

static void testAToggleAndASliderAreRingedToo() {
    HeadlessImGui imgui;
    {
        entt::registry registry;
        const auto toggle = makeToggle(registry, 0, false);   // (40,40) 300 x 48
        focusWithRing(registry, toggle, true, 4.0f, 6.0f);
        renderWithPointer(registry, kAway);
        CHECK_MSG(is(extentOfColour(kRingColour), 32.0f, 32.0f, 348.0f, 96.0f, 2.0f), "a toggle's ring: " + show(extentOfColour(kRingColour)));
    }
    {
        entt::registry registry;
        const auto slider = makeSlider(registry, true, 0.5f);   // (40,40) 360 x 36
        focusWithRing(registry, slider, true, 4.0f, 6.0f);
        renderWithPointer(registry, kAway);
        CHECK_MSG(is(extentOfColour(kRingColour), 32.0f, 32.0f, 408.0f, 84.0f, 2.0f), "a slider's ring: " + show(extentOfColour(kRingColour)));
    }
}

static void testTheRingIsDrawnOnTheLayerOfItsElementOverWhatIsBelowAndUnderWhatIsAbove() {
    HeadlessImGui imgui;
    entt::registry registry;
    const auto hud = makePlainButton(registry, glm::vec2(100.0f, 100.0f));
    const auto cover = registry.create();
    auto& panel = registry.emplace<UIPanelComponent>(cover);
    panel.anchor = UIAnchor::TopLeft;
    panel.offset = glm::vec2(0.0f, 0.0f);
    panel.size = glm::vec2(1920.0f, 1080.0f);
    panel.color = toVec4(kHigherPanel);
    panel.cornerRadius = 0.0f;
    registry.emplace<UIOrderComponent>(cover).layer = 5;
    focusWithRing(registry, hud);
    // A focused element UNDER a cover is not on the highest layer with anything focusable... the cover is a panel and not focusable, so the HUD button keeps it.
    renderWithPointer(registry, kAway);
    const long face = firstDrawnIndexOf(kFaceColour);
    const long ring = firstDrawnIndexOf(kRingColour);
    const long over = firstDrawnIndexOf(kHigherPanel);
    CHECK_MSG(face >= 0 && ring >= 0 && over >= 0, "the button, its ring and the cover are all drawn");
    CHECK_MSG(face < ring, "the ring is drawn over the face of its own element");
    CHECK_MSG(ring < over, "and under a higher layer: it is on its element's layer, not above the screen");
}

static void testTheRingIsConfinedToTheClipOfItsElement() {
    HeadlessImGui imgui;
    entt::registry registry;
    const auto viewport = registry.create();
    auto& panel = registry.emplace<UIPanelComponent>(viewport);
    panel.anchor = UIAnchor::TopLeft;
    panel.offset = glm::vec2(100.0f, 100.0f);
    panel.size = glm::vec2(400.0f, 200.0f);   // (100,100) to (500,300)
    panel.color = toVec4(kOverlay);
    panel.cornerRadius = 0.0f;
    panel.clipsChildren = true;
    const auto inside = makePlainButton(registry, glm::vec2(350.0f, 240.0f));   // (350,240) to (550,300): the right edge is outside the clip
    registry.emplace<HierarchyComponent>(inside).parent = viewport;
    focusWithRing(registry, inside, true, 4.0f, 6.0f);
    renderWithPointer(registry, kAway);
    const Extent ring = extentOfColour(kRingColour);
    CHECK_MSG(ring.vertices > 0 && ring.maxX > 500.0f, "a partly visible element is ringed, and the ring itself reaches past the viewport's edge: " + show(ring));
    // ImGui clips by the rectangle of the command and not by moving a vertex, so the clip is read off the commands that drew the colour.
    bool every = true;
    int commands = 0;
    const ImDrawData* data = ImGui::GetDrawData();
    for (int list = 0; data != nullptr && list < data->CmdListsCount; ++list) {
        const ImDrawList* drawn = data->CmdLists[list];
        for (const ImDrawCmd& cmd : drawn->CmdBuffer) {
            if (cmd.UserCallback != nullptr) continue;
            bool holdsTheRing = false;
            for (unsigned int e = 0; e < cmd.ElemCount; ++e) {
                const ImDrawIdx index = drawn->IdxBuffer[static_cast<int>(cmd.IdxOffset + e)];
                holdsTheRing = holdsTheRing || drawn->VtxBuffer[static_cast<int>(cmd.VtxOffset) + index].col == kRingColour;
            }
            if (!holdsTheRing) continue;
            ++commands;
            every = every && cmd.ClipRect.z <= 500.5f && cmd.ClipRect.w <= 300.5f;
        }
    }
    CHECK_MSG(commands > 0 && every, "but it is drawn under the clip its container gives it: the viewport's right and bottom edges, 500 and 300");
}

// --- HK15: a hidden HUD -------------------------------------------------------------------------------------------------------------------------------------
//
// The draw half (test_uiinput has the input half): with UICanvas::UIHudSettings{false} the HUD adds NOTHING to the frame, and with the flag true or absent it adds
// exactly what it did before the flag existed. "The same picture" is the draw data byte for byte: vertices, indices and each command's clip, count and texture.

// Everything one frame's draw data holds, as bytes. `withUi` false is the same window with UISystem::Render not called at all, which is what "nothing" means here.
static std::string frameBytes(entt::registry& registry, bool withUi) {
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSize(ImVec2(1920.0f, 1080.0f));
    ImGui::Begin("game", nullptr, ImGuiWindowFlags_NoDecoration);
    if (withUi) {
        UISystem::Render(registry, UIRect{glm::vec2(0.0f), glm::vec2(1920.0f, 1080.0f)}, kAway, UICanvas::UIKeyboard{}, glm::mat4(1.0f));
    }
    ImGui::End();
    ImGui::Render();

    std::string bytes;
    const auto append = [&bytes](const void* data, size_t size) { bytes.append(static_cast<const char*>(data), size); };
    const ImDrawData* data = ImGui::GetDrawData();
    for (int list = 0; data != nullptr && list < data->CmdListsCount; ++list) {
        const ImDrawList* commands = data->CmdLists[list];
        append(commands->VtxBuffer.Data, static_cast<size_t>(commands->VtxBuffer.size_in_bytes()));
        append(commands->IdxBuffer.Data, static_cast<size_t>(commands->IdxBuffer.size_in_bytes()));
        for (const ImDrawCmd& cmd : commands->CmdBuffer) {
            append(&cmd.ClipRect, sizeof(cmd.ClipRect));
            append(&cmd.ElemCount, sizeof(cmd.ElemCount));
            append(&cmd.VtxOffset, sizeof(cmd.VtxOffset));
            append(&cmd.IdxOffset, sizeof(cmd.IdxOffset));
            append(&cmd.TexRef._TexData, sizeof(cmd.TexRef._TexData));
            append(&cmd.TexRef._TexID, sizeof(cmd.TexRef._TexID));
        }
    }
    return bytes;
}

// One of every element the HUD draws, a stack among them.
static void buildOneOfEverything(entt::registry& registry) {
    buildScene(registry, true);   // two panels and a button, one panel on layer 9
    const auto words = registry.create();
    registry.emplace<UITextComponent>(words).text = "Score 1234";
    const auto picture = registry.create();
    auto& image = registry.emplace<UIImageComponent>(picture);
    image.texture = 0x77;
    image.offset = glm::vec2(500.0f, 300.0f);
    const auto ring = registry.create();
    auto& shape = registry.emplace<UIShapeComponent>(ring);
    shape.worldSpace = false;
    shape.anchor = UIAnchor::Center;
    const auto box = registry.create();
    registry.emplace<UIToggleComponent>(box).offset = glm::vec2(900.0f, 40.0f);
    const auto bar = registry.create();
    registry.emplace<UISliderComponent>(bar).offset = glm::vec2(900.0f, 140.0f);
    const auto entry = registry.create();
    registry.emplace<UITextFieldComponent>(entry).offset = glm::vec2(900.0f, 240.0f);
    const auto stack = registry.create();
    registry.emplace<UIStackComponent>(stack).anchor = UIAnchor::BottomRight;
    const auto child = registry.create();
    registry.emplace<UITextComponent>(child).text = "in a stack";
    registry.emplace<HierarchyComponent>(child).parent = stack;
}

static void testAHiddenHudAddsNothingToTheFrameAndShownItIsWhatItWas() {
    HeadlessImGui imgui;
    entt::registry registry;
    buildOneOfEverything(registry);

    frameBytes(registry, true);   // once, so every glyph the frames need is in the atlas before the frames being compared
    const std::string bare = frameBytes(registry, false);
    const std::string shown = frameBytes(registry, true);
    CHECK_MSG(shown.size() > bare.size() && shown != bare, "the control: a shown HUD adds to the frame");
    CHECK_MSG(frameBytes(registry, true) == shown, "and adds the same thing twice running (the comparison can be trusted)");

    registry.ctx().insert_or_assign(UICanvas::UIHudSettings{false});
    CHECK_MSG(frameBytes(registry, true) == bare, "hidden, the frame is the window's alone: no command, vertex or index of the HUD's");

    registry.ctx().insert_or_assign(UICanvas::UIHudSettings{true});
    CHECK_MSG(frameBytes(registry, true) == shown, "shown again, it is byte for byte what it was with no setting at all: nothing was lost");
}

static void testAHiddenHudLaysNothingOutBeforeTheTick() {
    HeadlessImGui imgui;
    entt::registry registry;
    registry.ctx().emplace<ViewportInfo>(ViewportInfo{UIRect{glm::vec2(0.0f), glm::vec2(1920.0f, 1080.0f)}, true});
    const auto cover = registry.create();
    auto& panel = registry.emplace<UIPanelComponent>(cover);
    panel.offset = glm::vec2(0.0f);
    panel.size = glm::vec2(1920.0f, 1080.0f);
    panel.blocksGame = true;

    ImGui::NewFrame();
    const bool shownLaidOut = UISystem::ResolvePointerOwner(registry, ImGui::GetFont(), glm::vec2(900.0f, 500.0f), false, true);
    CHECK_MSG(shownLaidOut, "the control: a shown blocking panel is laid out");
    CHECK_MSG(!registry.ctx().get<ViewportInfo>().pointerOverGame, "and takes the pointer from the game");

    registry.ctx().insert_or_assign<ViewportInfo>(ViewportInfo{UIRect{glm::vec2(0.0f), glm::vec2(1920.0f, 1080.0f)}, true});
    registry.ctx().insert_or_assign(UICanvas::UIHudSettings{false});
    CHECK_MSG(!UISystem::ResolvePointerOwner(registry, ImGui::GetFont(), glm::vec2(900.0f, 500.0f), false, true), "hidden, nothing is laid out");
    CHECK_MSG(registry.ctx().get<ViewportInfo>().pointerOverGame, "and the game keeps the pointer");
    ImGui::EndFrame();
}

// HK15: an image may fill the width or the height of the game's rectangle, as a panel does, at any aspect, and the picture is stretched by the rectangle, never by
// its coordinates: the UVs stay the authored ones.
static void testAFillImageCoversTheGameRectangle() {
    HeadlessImGui imgui;
    entt::registry registry;
    const auto entity = registry.create();
    auto& image = registry.emplace<UIImageComponent>(entity);
    image.texture = 0x1234;
    image.anchor = UIAnchor::TopLeft;
    image.offset = glm::vec2(100.0f, 200.0f);
    image.size = glm::vec2(64.0f, 32.0f);
    image.uvMin = glm::vec2(0.25f, 0.125f);
    image.uvMax = glm::vec2(0.75f, 0.875f);

    const glm::vec2 wide(2560.0f, 1080.0f);
    const DrawnBox plain = drawImageBox(registry, wide);
    CHECK_NEAR(plain.minX, 100.0f);
    CHECK_NEAR(plain.maxX, 164.0f);
    CHECK_NEAR(plain.minY, 200.0f);
    CHECK_NEAR(plain.maxY, 232.0f);

    image.fillWidth = true;
    for (const glm::vec2 screen : {glm::vec2(2560.0f, 1080.0f), glm::vec2(1440.0f, 1080.0f)}) {
        const DrawnBox filled = drawImageBox(registry, screen);
        CHECK_NEAR(filled.minX, 0.0f);
        CHECK_NEAR(filled.maxX, screen.x);
        CHECK_NEAR(filled.minY, 200.0f);   // only the width was filled
        CHECK_NEAR(filled.maxY, 232.0f);
        CHECK_MSG(filled.quads == 1, "one quad");
        CHECK_NEAR(filled.minU, 0.25f);
        CHECK_NEAR(filled.maxU, 0.75f);
        CHECK_NEAR(filled.minV, 0.125f);
        CHECK_NEAR(filled.maxV, 0.875f);
    }

    image.fillWidth = false;
    image.fillHeight = true;
    const DrawnBox tall = drawImageBox(registry, wide);
    CHECK_NEAR(tall.minY, 0.0f);
    CHECK_NEAR(tall.maxY, 1080.0f);
    CHECK_NEAR(tall.minX, 100.0f);
    CHECK_NEAR(tall.maxX, 164.0f);

    // A nine-slice fills the same way, its corners the same size and the same coordinates whatever the width.
    image.fillHeight = false;
    image.fillWidth = true;
    image.uvMin = glm::vec2(0.0f);
    image.uvMax = glm::vec2(1.0f);
    image.border = UIImageComponent::Border{8.0f, 8.0f, 8.0f, 8.0f};
    image.textureSize = glm::vec2(64.0f, 64.0f);
    const DrawnBox sliced = drawImageBox(registry, wide);
    CHECK_MSG(sliced.quads == 9, "nine patches");
    CHECK_NEAR(sliced.minX, 0.0f);
    CHECK_NEAR(sliced.maxX, 2560.0f);
}

// HK15: what [Counts] prints as "UI element visits": how many elements the draw loops of the last Render examined. The elements are gathered by layer first, so each
// is examined once however many layers there are (a pass over every view per layer was 3 x 3 here), and zero when the HUD is hidden or there is none.
static void testTheDrawLoopsCountWhatTheyVisit() {
    HeadlessImGui imgui;
    entt::registry registry;
    const auto visits = [&registry]() {
        frameBytes(registry, true);
        const auto* counts = registry.ctx().find<UIDrawCounts>();
        CHECK_MSG(counts != nullptr, "Render publishes its counts");
        return counts != nullptr ? counts->elementVisits : 999999u;
    };
    CHECK_EQ(visits(), 0u);

    for (int layer = 0; layer < 3; ++layer) {
        const auto entity = registry.create();
        registry.emplace<UIPanelComponent>(entity).offset = glm::vec2(20.0f, 100.0f * static_cast<float>(layer));
        registry.emplace<UIOrderComponent>(entity).layer = layer;
    }
    const uint32_t three = visits();
    CHECK_EQ(three, 3u);   // three elements on three layers: each once

    for (auto [entity, ordering] : registry.view<UIOrderComponent>().each()) ordering.layer = 0;
    CHECK_EQ(visits(), 3u);   // one layer: the same

    registry.ctx().insert_or_assign(UICanvas::UIHudSettings{false});
    CHECK_EQ(visits(), 0u);
}

// --- HK15: order within a layer (UIOrderComponent::z) ------------------------------------------------------------------------------------------------------

// The index, in the frame's vertices, of the first one of `colour` (-1 when there is none). Later in the list is drawn over earlier.
static int firstVertexOf(ImU32 colour) {
    const ImDrawData* data = ImGui::GetDrawData();
    int base = 0;
    for (int list = 0; data != nullptr && list < data->CmdListsCount; ++list) {
        const ImDrawList* commands = data->CmdLists[list];
        for (int i = 0; i < commands->VtxBuffer.Size; ++i) {
            if (commands->VtxBuffer[i].col == colour) return base + i;
        }
        base += commands->VtxBuffer.Size;
    }
    return -1;
}

// A red panel, a blue button and a green image over one another on one layer, z as given (a z of 0 puts no UIOrderComponent at all).
static void buildStacked(entt::registry& registry, int panelZ, int buttonZ, int imageZ) {
    const auto put = [&registry](entt::entity entity, int z) {
        if (z != 0) registry.emplace<UIOrderComponent>(entity).z = z;
    };
    const auto panel = registry.create();
    auto& plate = registry.emplace<UIPanelComponent>(panel);
    plate.offset = glm::vec2(100.0f, 100.0f);
    plate.size = glm::vec2(200.0f, 100.0f);
    plate.color = glm::vec4(1.0f, 0.0f, 0.0f, 1.0f);
    plate.cornerRadius = 0.0f;
    plate.drawTrack = false;
    put(panel, panelZ);
    const auto button = registry.create();
    auto& knob = registry.emplace<UIButtonComponent>(button);
    knob.offset = glm::vec2(100.0f, 100.0f);
    knob.size = glm::vec2(200.0f, 100.0f);
    knob.color = glm::vec4(0.0f, 0.0f, 1.0f, 1.0f);
    knob.cornerRadius = 0.0f;
    knob.label.clear();
    put(button, buttonZ);
    const auto picture = registry.create();
    auto& image = registry.emplace<UIImageComponent>(picture);
    image.texture = 0x1234;
    image.offset = glm::vec2(100.0f, 100.0f);
    image.size = glm::vec2(200.0f, 100.0f);
    image.tint = glm::vec4(0.0f, 1.0f, 0.0f, 1.0f);
    put(picture, imageZ);
}

static void testZOrdersTheDrawingWithinALayer() {
    HeadlessImGui imgui;
    const ImU32 red = IM_COL32(255, 0, 0, 255), blue = IM_COL32(0, 0, 255, 255), green = IM_COL32(0, 255, 0, 255);

    entt::registry plain;
    buildStacked(plain, 0, 0, 0);
    frameBytes(plain, true);
    frameBytes(plain, true);
    CHECK_MSG(firstVertexOf(green) >= 0 && firstVertexOf(green) < firstVertexOf(red) && firstVertexOf(red) < firstVertexOf(blue),
              "the control: unranked, the type order: the image, then the panel, then the button on top");

    // The image on top, then the panel, then the button underneath: the reverse of the types.
    entt::registry ranked;
    buildStacked(ranked, 2, 1, 3);
    frameBytes(ranked, true);
    CHECK_MSG(firstVertexOf(blue) >= 0 && firstVertexOf(blue) < firstVertexOf(red) && firstVertexOf(red) < firstVertexOf(green),
              "button (z 1), then panel (z 2), then image (z 3) on top");

    // A negative z goes under the elements nobody ranked.
    entt::registry under;
    buildStacked(under, 0, -1, 0);
    frameBytes(under, true);
    CHECK_MSG(firstVertexOf(blue) < firstVertexOf(green) && firstVertexOf(blue) < firstVertexOf(red), "z -1 is under z 0");

    // All z zero, with or without a UIOrderComponent saying so, is the picture it was: byte for byte.
    entt::registry zeroed;
    buildStacked(zeroed, 0, 0, 0);
    for (const auto entity : zeroed.view<UIPanelComponent>()) zeroed.emplace<UIOrderComponent>(entity).z = 0;
    CHECK_MSG(frameBytes(zeroed, true) == frameBytes(plain, true), "z 0 everywhere draws what no z draws");
}

// The layer still wins over z, and z stays inside its layer.
static void testALayerIsOverEveryZOfTheLayerUnderIt() {
    HeadlessImGui imgui;
    const ImU32 red = IM_COL32(255, 0, 0, 255), blue = IM_COL32(0, 0, 255, 255);
    entt::registry registry;
    buildStacked(registry, 0, 0, 0);
    for (const auto entity : registry.view<UIPanelComponent>()) registry.emplace<UIOrderComponent>(entity).layer = 1;
    for (const auto entity : registry.view<UIButtonComponent>()) registry.emplace<UIOrderComponent>(entity).z = 1000;
    frameBytes(registry, true);
    frameBytes(registry, true);
    CHECK_MSG(firstVertexOf(blue) < firstVertexOf(red), "a z of 1000 on layer 0 is under the panel of layer 1");
}

// The focus ring is drawn after every z of its element's layer, as it was after everything on the layer.
static void testTheRingIsOverEveryZOfItsLayer() {
    HeadlessImGui imgui;
    entt::registry registry;
    buildStacked(registry, 5, 0, 0);
    UICanvas::UINavigationSettings settings;
    settings.enabled = true;
    settings.ringColor = glm::vec4(1.0f, 0.0f, 1.0f, 1.0f);
    registry.ctx().insert_or_assign(settings);
    UICanvas::UINavInput down;
    down.down = true;
    registry.ctx().insert_or_assign(down);
    frameBytes(registry, true);
    registry.ctx().insert_or_assign(UICanvas::UINavInput{});
    frameBytes(registry, true);
    const int ring = firstVertexOf(IM_COL32(255, 0, 255, 255));
    CHECK_MSG(ring >= 0, "the premise: the button is ringed");
    CHECK_MSG(ring > firstVertexOf(IM_COL32(255, 0, 0, 255)), "the ring is over the panel raised above the button");
}

static void runTests() {
    testThePreTickPassClaimsASecondFingerOnTheHud();
    testAnUnlayeredHudDrawsPanelsThenButtons();
    testALayeredOverlayDrawsOverEverythingBelowIt();
    testEveryElementIsStillDrawnExactlyOnce();

    testAWorldSpaceMarkerIsDrawnWhereTheCameraPutsIt();
    testTheSameMarkerInScreenSpaceIgnoresTheCameraEntirely();
    testAMarkerBehindTheCameraIsNotDrawnAtAll();
    testAWorldSpaceLabelIsDrawnWhereTheCameraPutsIt();
    testALeftAlignedWorldLabelStartsAtItsPoint();
    testARightAlignedWorldLabelEndsAtItsPoint();
    testAlignmentMovesALabelSidewaysAndNothingElse();
    testScreenTextIgnoresTheAlignment();

    testAParagraphWithNoWrapWidthRunsOffTheScreen();
    testAWrapWidthBreaksTheParagraphIntoLines();
    testTheSameWordsAreDrawnWhetherTheyWrapOrNot();
    testARightAnchoredParagraphIsPlacedByItsWrappedWidth();
    testTheWrapWidthIsAuthoredUnitsAndScalesWithTheScreen();
    testAWrappedLabelIsGivenTheHeightItsWrapNeeds();

    testAnUnclippedListDrawsEveryRowWhereverItFalls();
    testAClipHidesTheRowBelowItsViewport();
    testAClippedRowTakesNoClick();
    testNestedClipsIntersectRatherThanReplace();
    testAToggleAndASliderPartlyOutsideAClippingPanelAreCutAtItsEdge();
    testAClipUnderAPlainContainerStillClips();

    testTheWindowOverlayIsPlacedRightAfterThePictureAndThenTheReset();
    testTheWindowOverlayIsRefusedWithoutABackendReset();

    // S13.
    testTheDrawPassFollowsTheScaleSettings();
    testAnImageByPathUsesTheResolverAndItsSize();
    testATiledPictureIsRepeatedOnTheHud();

    // S14.
    testThePreTickPassLaysOutOnlyWhenSomethingCanOwnThePointerAndHitsWhereTheStackPutIt();
    testAPressThatBeganOnEmptySpaceStaysTheGamesWhenItIsDraggedOverAButton();
    testAToggleDrawsItsBoxItsMarkAndItsLabel();
    testAToggleTakesItsBoxColourFromItsState();
    testARadioIsADiscWithADiscInsideIt();
    testARadioCoversAboutAnEighthLessThanTheCheckboxBoxOfTheSameSquare();
    testANarrowToggleDrawsABoxNoWiderThanItself();
    testTheGapBetweenABoxAndItsLabelScalesWithTheWindow();
    testAToggleAndASliderAreDrawnOnTheirOwnLayerOnly();
    testAFillShorterThanAPixelIsNotDrawn();
    testAnIdleButtonIsNotDrawnFocusedBecauseItHasAFocusedPicture();
    testAToggleDrawsItsPictureForTheValueInPlaceOfTheBox();
    testASliderDrawsItsTrackItsFillAndItsHandleWhereTheValueSays();
    testAVerticalSliderFillsFromTheBottom();
    testASliderDrawsItsPicturesAndCropsTheFill();
    testAButtonWithASkinDrawsThePictureForItsStateAndTheLabelOverIt();
    testASkinIsNineSlicedWhenItHasABorderAndFallsBackToTheColourFill();
    testASkinIsDrawnBetweenTheSamplerSwitchesWhenItsFileAsksForNearest();
    testWithinALayerTheWidgetsDrawInTheOrderTheInputRanksThem();
    testPrefetchAsksForEverySkinAndWidgetPicture();

    // S14, stage 4: the focus ring and the focused picture.
    testAFocusedButtonShowsItsFocusedPictureOnlyWhileTheRingShows();
    testTheFocusRingIsAnOutlineAroundTheFocusedElementAtItsPadding();
    testTheRingFollowsTheCornersOfARoundedButtonAndIsSquareAroundTheRest();
    testTheRingsThicknessScalesWithTheUI();
    testAToggleAndASliderAreRingedWhereTheyAreAtTwiceTheHeight();
    testTheRingIsDrawnOnceHoweverManyLayersThereAre();
    testTheRingAndItsPaddingScaleWithTheScreenAndTakeTheSettingsColour();
    testAToggleAndASliderAreRingedToo();
    testTheRingIsDrawnOnTheLayerOfItsElementOverWhatIsBelowAndUnderWhatIsAbove();
    testTheRingIsConfinedToTheClipOfItsElement();

    // HK15: a hidden HUD.
    testAHiddenHudAddsNothingToTheFrameAndShownItIsWhatItWas();
    testAHiddenHudLaysNothingOutBeforeTheTick();
    testAFillImageCoversTheGameRectangle();
    testTheDrawLoopsCountWhatTheyVisit();
    testZOrdersTheDrawingWithinALayer();
    testALayerIsOverEveryZOfTheLayerUnderIt();
    testTheRingIsOverEveryZOfItsLayer();
}

// The floor is the count (GCC 13.3 and Clang 18.1.3 agree, Linux x64): a floor far under what a suite makes lets a block of cases fall out of runTests() and stay green. Raised in step with the cases, never lowered.
TEST_MAIN("test_uilayer", 300)
