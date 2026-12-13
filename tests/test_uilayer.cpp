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

} // namespace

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

static void runTests() {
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
    testAClipUnderAPlainContainerStillClips();

    testTheWindowOverlayIsPlacedRightAfterThePictureAndThenTheReset();
    testTheWindowOverlayIsRefusedWithoutABackendReset();

    // S13.
    testTheDrawPassFollowsTheScaleSettings();
    testAnImageByPathUsesTheResolverAndItsSize();

    // S14.
    testThePreTickPassLaysOutOnlyWhenSomethingCanOwnThePointerAndHitsWhereTheStackPutIt();
}

// The floor is the count (GCC 13.3 and Clang 18.1.3 agree, Linux x64): a floor far under what a suite makes lets a block of cases fall out of runTests() and stay green. Raised in step with the cases, never lowered.
TEST_MAIN("test_uilayer", 125)
