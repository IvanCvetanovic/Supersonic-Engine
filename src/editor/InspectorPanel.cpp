#include "editor/InspectorPanel.hpp"
#include "editor/ContentBrowserPanel.hpp"
#include "core/Localisation.hpp"
#include "core/TouchControls.hpp"
#include "editor/AnimationGraphInspector.hpp"
#include "core/Beam.hpp"
#include "core/Decals.hpp"
#include "core/EffectsWorld.hpp"
#include "core/WeaponEffects.hpp"
#include "core/CameraFollow.hpp"
#include "core/CameraRig3D.hpp"
#include "core/CameraViews.hpp"
#include "core/UINavigationNeighbours.hpp"
#include "core/NineSliceSystem.hpp"
#include "editor/CameraRigInspector.hpp"
#include "editor/EmitterInspector.hpp"
#include "editor/SurfaceInspector.hpp"
#include "core/Activation.hpp"
#include "core/AnimationGraphSystem.hpp"
#include "core/HeightmapImage.hpp"
#include "core/HeightmapTerrainSystem.hpp"
#include "core/CameraFeel.hpp"
#include "core/HitboxSystem.hpp"
#include "core/PersistOnLoad.hpp"
#include "core/PlayerAim.hpp"
#include "core/ViewSway.hpp"
#include "core/PhysicsSettings.hpp"
#include "core/ProjectileSystem.hpp"
#include "core/NavAgentSystem.hpp"
#include "core/OrderSystem.hpp"
#include "core/VisionSystem.hpp"
#include "core/RenderSettings.hpp"
#include "core/RenderTextures.hpp"
#include "core/UIImageFiles.hpp"
#include "core/ShadowQualityControl.hpp"
#include "core/SimulationClock.hpp"
#include "core/SolverSettingsFields.hpp"
#include <string>
#include <type_traits>


#include <cstdio>
#include "editor/EditorIcons.hpp"
#include "core/AnimationLibrary.hpp"
#include "core/Easing.hpp"
#include "core/SocketSystem.hpp"
#include "core/InverseKinematics.hpp"
#include "core/RootMotion.hpp"
#include "core/RagdollSystem.hpp"
#include "core/SoundCue.hpp"
#include "core/SpriteEvents.hpp"
#include "core/TweenComponent.hpp"
#include "core/MaterialSystem.hpp"
#include "editor/Theme.hpp"
#include "core/ScriptRegistry.hpp"
#include "core/TransformSystem.hpp"
#include "editor/PlacementCommands.hpp"
#include "editor/CameraRig3DInspector.hpp"
#include "editor/SplineEdit.hpp"
#include "renderer/VulkanPipeline.hpp"   // LightType

// GLM_ENABLE_EXPERIMENTAL is set on the target in CMakeLists.txt.
#include <glm/gtc/type_ptr.hpp>
#include <glm/gtx/matrix_decompose.hpp>

#include "core/ComponentFields.hpp"
#include "core/EntityIds.hpp"
#include "core/EntityLookup.hpp"
#include "core/ConvexHullCache.hpp"
#include "core/CompoundCollider.hpp"
#include "core/MeshColliderCache.hpp"
#include "core/Joints.hpp"
#include "core/Log.hpp"
#include "core/UIFonts.hpp"
#include "core/MovingPlatformSystem.hpp"
#include "core/PathFollowerSystem.hpp"
#include "core/SplineComponents.hpp"
#include "core/TerrainGenerator.hpp"

#include <algorithm>
#include <limits>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <iostream>

namespace Supersonic {

namespace {

// Eight named checkboxes rather than a hex field.
//
// A mask edited as a number is a mask nobody edits: working out that a bullet
// which ignores its shooter needs 0xFFFFFFFD is the kind of arithmetic that
// gets done once, wrongly, and then copied. Eight layers is enough for the
// distinctions games actually make - player, enemy, terrain, trigger - and the
// rest of the 32 stay reachable from code for anyone who needs them.
// The hinge angle an author needs to see, worked out the way the SOLVER works
// it out.
//
// Building the same two reference directions and asking Joints::HingeAngle,
// rather than deriving the angle here, because two answers to one question is
// how the number in the inspector ends up disagreeing with the stop the door
// actually hits.
float hingeAngleOf(entt::registry& registry, entt::entity entity, const JointComponent& joint) {
    const auto worldOf = [&](entt::entity target) {
        if (const auto* world = registry.try_get<WorldTransformComponent>(target)) {
            return glm::mat3(world->matrix);
        }
        if (const auto* local = registry.try_get<TransformComponent>(target)) {
            return glm::mat3(local->getModelMatrix());
        }
        return glm::mat3(1.0f);
    };

    Joints::Constraint probe;

    const glm::mat3 basisA = worldOf(entity);
    const glm::vec3 axis = basisA * joint.axis;
    const float length = glm::length(axis);
    probe.axisA = length > 1e-6f ? axis / length : glm::vec3(0.0f, 1.0f, 0.0f);
    probe.referenceA = glm::normalize(basisA * Joints::PerpendicularTo(joint.axis));

    const glm::vec3 localReferenceB = Joints::PerpendicularTo(joint.connectedAxis);
    const bool toWorld = joint.connectedBody == entt::null ||
                         !registry.valid(joint.connectedBody);
    probe.referenceB = toWorld ? localReferenceB
                               : glm::normalize(worldOf(joint.connectedBody) * localReferenceB);

    return Joints::HingeAngle(probe);
}

// The layers a collider's checkboxes show: bits 0 to 7, as they always were, and any layer above them that the scene has given a name (a name for layer 20 is no use if
// its box is hidden). Returns the highest bit to draw, plus one.
int shownLayerCount(const PhysicsSettings* physics) {
    int shown = 8;
    if (physics == nullptr) return shown;
    for (int bit = 8; bit < 32; ++bit) {
        if (!physics->LayerName(bit).empty()) shown = bit + 1;
    }
    return shown;
}

// One row of layer checkboxes. With no names in the scene it is the row it always was (a checkbox and the bit's number, eight to a line); with any, each layer is a
// checkbox labelled with its number and its name (S1), one to a line, because a name does not fit eight to a line, and the layers above 7 that have a name are listed too.
void drawLayerBits(const char* idPrefix, uint32_t& bits, const PhysicsSettings* physics) {
    const int shown = shownLayerCount(physics);
    bool named = false;
    for (int bit = 0; bit < shown && !named; ++bit) named = physics != nullptr && !physics->LayerName(bit).empty();
    for (int bit = 0; bit < shown; ++bit) {
        const uint32_t flag = 1u << bit;
        bool on = (bits & flag) != 0;
        ImGui::PushID(idPrefix);
        ImGui::PushID(bit);
        if (named) {
            const std::string_view name = physics->LayerName(bit);
            const std::string label = std::to_string(bit) + (name.empty() ? std::string() : "  " + std::string(name));
            if (ImGui::Checkbox(label.c_str(), &on)) bits = on ? (bits | flag) : (bits & ~flag);
        } else {
            if (ImGui::Checkbox("##bit", &on)) bits = on ? (bits | flag) : (bits & ~flag);
            ImGui::SameLine();
            ImGui::Text("%d", bit);
            if (bit < shown - 1) ImGui::SameLine();
        }
        ImGui::PopID();
        ImGui::PopID();
    }
}

// How many lamps of each kind may cast, as the running renderer published it (HK8's budget); its capacity where there is none.
ShadowCasterBudget publishedLampBudget(const entt::registry& registry) {
    const auto* control = registry.ctx().find<ShadowQualityControl*>();
    return control != nullptr ? (*control)->CurrentBudget() : ShadowCasterBudget{};
}

void drawCollisionLayers(const entt::registry& registry, uint32_t& layer, uint32_t& collidesWith) {
    if (!ImGui::TreeNode("Collision Layers")) return;

    const PhysicsSettings* physics = registry.ctx().find<const PhysicsSettings>();

    ImGui::TextDisabled("This collider is:");
    drawLayerBits("layer", layer, physics);

    ImGui::TextDisabled("and collides with:");
    drawLayerBits("mask", collidesWith, physics);

    // Both sides have to agree for a pair to be tested, so a collider that
    // talks to nothing is almost always a mistake rather than an intention.
    if (collidesWith == 0) {
        ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.40f, 1.0f),
                           "Collides with nothing - this collider is inert.");
    }
    ImGui::TreePop();
}

} // namespace


namespace {

// Accepts a dragged asset path on the widget just submitted.
//
// Returns true and fills `out` on a drop. The payload is a NUL-terminated path
// that ImGui copied at drag time, so it stays valid here even though the string
// it came from was rebuilt several frames ago.
bool acceptAssetDrop(const char* payloadType, std::string& out) {
    if (!ImGui::BeginDragDropTarget()) return false;

    bool dropped = false;
    if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(payloadType)) {
        out.assign(static_cast<const char*>(payload->Data));
        dropped = true;
    }
    ImGui::EndDragDropTarget();
    return dropped;
}

} // namespace

namespace {

// Disabled-looking text that WRAPS at the panel's edge. ImGui::TextDisabled does not wrap: a sentence longer than the panel is clipped at its edge (the solver group's
// footnote ended at "A changed numbe" in a 1900-pixel window, the first time it was looked at), and an inspector is a docked panel that is dragged narrower than that.
void textDisabledWrapped(const std::string& text) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("%s", text.c_str());
    ImGui::PopStyleColor();
}

// One row of the solver group: the drag (held to the row's range, typed values too), a mark in front of it when it is not the default, a Reset
// beside it that is off at the default, and a tooltip that says what it is, in what unit and what it was. It edits the value IN PLACE, in the
// registry's context, like the rows above it: undo and Play/Stop work through the scene text (core/SceneSerializer.cpp writes every solver key that
// is not a default), and the solver reads the block sanitised. Returns whether the row changed.
bool drawSolverRow(const SolverField& field, SolverSettings& solver) {
    const SolverSettings defaults;
    const bool atDefault = SolverFieldIsDefault(field, solver);
    bool changed = false;
    ImGui::PushID(field.key);

    // The mark takes the same width on every row (invisible when there is nothing to mark) so that turning one on does not shift the others.
    ImGui::TextColored(atDefault ? ImVec4(0.0f, 0.0f, 0.0f, 0.0f) : ImVec4(1.0f, 0.6f, 0.2f, 1.0f), "*");
    ImGui::SameLine(0.0f, 4.0f);
    if (field.integer != nullptr) {
        changed = ImGui::DragInt(field.label, &(solver.*field.integer), field.dragSpeed, static_cast<int>(field.minValue),
                                 static_cast<int>(field.maxValue), field.format, ImGuiSliderFlags_AlwaysClamp);
    } else {
        changed = ImGui::DragFloat(field.label, &(solver.*field.real), field.dragSpeed, field.minValue, field.maxValue, field.format,
                                   ImGuiSliderFlags_AlwaysClamp);
    }
    if (field.integer != nullptr) {
        ImGui::SetItemTooltip("%s\nUnit: %s. Default: %d.%s", field.tip, field.unit, defaults.*field.integer, atDefault ? "" : "  (changed)");
    } else {
        ImGui::SetItemTooltip("%s\nUnit: %s. Default: %g.%s", field.tip, field.unit, static_cast<double>(defaults.*field.real),
                              atDefault ? "" : "  (changed)");
    }

    ImGui::SameLine();
    ImGui::BeginDisabled(atDefault);
    if (ImGui::SmallButton("Reset")) {
        ResetSolverField(field, solver);
        changed = true;
    }
    ImGui::EndDisabled();
    ImGui::PopID();
    return changed;
}

// The solver's tuning numbers (PhysicsSettings::solver), as a group under World Physics. Closed until asked for, and its title says how many rows
// are not their defaults, so a setting edited and forgotten is visible from outside the group: a changed number is a different simulation (it is
// in the state hash, and a replay recorded under another fails at its first checkpoint).
void drawSolverGroup(entt::registry& registry, SolverSettings& solver) {
    if (!ImGui::TreeNode((SolverGroupTitle(solver) + "###SolverGroup").c_str())) return;

    // The game's tick is the scene's Simulation.TickRate and is NOT editable here (SimulationClock is constant for the run and is re-created whole
    // on every load); what is shown is the solver's rate inside it, which is not always the rate that was asked for.
    const SimulationClock* clock = registry.ctx().find<SimulationClock>();
    const float tick = (clock != nullptr && clock->fixedDelta > 0.0f) ? clock->fixedDelta : kDefaultGameTick;
    textDisabledWrapped(FormatSolverRate(solver, tick));

    for (const SolverField& field : kSolverFields) {
        if (!field.advanced) drawSolverRow(field, solver);
    }

    const size_t advancedChanged = SolverFieldsChanged(solver, /*advancedOnly=*/true);
    const std::string advancedTitle = advancedChanged == 0 ? std::string("Advanced") : "Advanced (" + std::to_string(advancedChanged) + " changed)";
    if (ImGui::TreeNode((advancedTitle + "###SolverAdvanced").c_str())) {
        for (const SolverField& field : kSolverFields) {
            if (field.advanced) drawSolverRow(field, solver);
        }
        ImGui::TreePop();
    }

    ImGui::BeginDisabled(solver.IsDefault());
    if (ImGui::SmallButton("Reset all solver settings")) solver = SolverSettings{};
    ImGui::EndDisabled();
    textDisabledWrapped("Metres, seconds and hertz, for a world about the size of a person and a crate. Edited while playing is live tuning: it is "
                        "discarded at Stop, and never recorded. A changed number is a different simulation.");
    ImGui::TreePop();
}

} // namespace

namespace {

// The field grows with the text (ImGui's CallbackResize, as the field visitor's String does): a fixed buffer cut a name at 63 bytes the moment its field was edited, and
// the cut version was written back for good (a scene file may carry a name of any length, which the reader accepts), and could split a UTF-8 character.
int resizeLayerName(ImGuiInputTextCallbackData* data) {
    if (data->EventFlag == ImGuiInputTextFlags_CallbackResize) {
        auto* text = static_cast<std::string*>(data->UserData);
        text->resize(static_cast<size_t>(data->BufTextLen));
        data->Buf = text->data();
    }
    return 0;
}

// The names of the collision layers (PhysicsSettings::layerNames), as a group under World Physics. Closed until asked for. One text field per layer for the first eight
// (the ones a collider's checkboxes always show), then as many more as the scene has named plus one empty one, so a ninth name can be typed and the 32 are not a wall of
// fields. An empty field is a layer with no name. Edited in place in the scene's own PhysicsSettings, which is what puts a rename inside undo, redo and the snapshot Play
// restores on Stop (all of which serialise the registry): the writer drops the empty names after the last one.
void drawLayerNamesGroup(PhysicsSettings& physics) {
    int named = 0;
    for (int bit = 0; bit < 32; ++bit) named += physics.LayerName(bit).empty() ? 0 : 1;
    const std::string title = named == 0 ? std::string("Collision Layer Names")
                                         : "Collision Layer Names (" + std::to_string(named) + ")";
    if (!ImGui::TreeNode((title + "###LayerNames").c_str())) return;

    int highest = 7;
    for (int bit = 8; bit < 32; ++bit) {
        if (!physics.LayerName(bit).empty()) highest = bit;
    }
    const int rows = std::min(32, highest + (highest < 31 ? 2 : 1));
    if (physics.layerNames.size() < static_cast<size_t>(rows)) physics.layerNames.resize(static_cast<size_t>(rows));

    for (int bit = 0; bit < rows; ++bit) {
        std::string& name = physics.layerNames[static_cast<size_t>(bit)];
        ImGui::PushID(bit);
        ImGui::SetNextItemWidth(-60.0f);
        ImGui::InputText(std::to_string(bit).c_str(), name.data(), name.capacity() + 1, ImGuiInputTextFlags_CallbackResize, &resizeLayerName, &name);
        ImGui::PopID();
    }
    ImGui::TextDisabled("Labels for the 32 collision layers: the Collision Layers boxes of a collider show them, and a script finds a layer by name "
                        "(layerMask). Nothing here changes how bodies collide.");
    ImGui::TreePop();
}

} // namespace

// Scene-level physics, shown where the inspector would otherwise be empty.
//
// It belongs to the scene rather than to any entity, so there is nothing to
// select in order to reach it - which is exactly how the world ground plane
// managed to be an unconditional invisible floor that nobody could find or turn
// off. Anything without an entity to hold it needs somewhere to be seen.
void InspectorPanel::drawWorldSettings(entt::registry& registry) {
    // Materialised on first sight rather than on first edit, so what is shown
    // is what will be saved.
    auto& physics = registry.ctx().contains<PhysicsSettings>()
                        ? registry.ctx().get<PhysicsSettings>()
                        : registry.ctx().emplace<PhysicsSettings>();

    if (!ImGui::CollapsingHeader("World Physics", ImGuiTreeNodeFlags_DefaultOpen)) return;

    Theme::DrawVec3Control("Gravity", physics.gravity, -9.81f);
    ImGui::TextDisabled("Metres per second squared. Per scene, not per body - a "
                        "body opts out with Use Gravity.");

    ImGui::Spacing();
    ImGui::Checkbox("Ground Plane", &physics.hasGroundPlane);
    if (physics.hasGroundPlane) {
        ImGui::DragFloat("Height", &physics.groundPlaneY, 0.05f);
    }
    ImGui::TextDisabled("An invisible solid floor across the whole world. Off by "
                        "default: it has no friction, nothing can fall below it, "
                        "and there is nothing to select when it catches something "
                        "unexpectedly.");

    ImGui::Spacing();
    ImGui::Checkbox("Interpolate Dynamic Bodies", &physics.interpolateDynamicBodies);
    ImGui::TextDisabled("Draws each dynamic body between its last two ticks instead of on them. Bodies with a parent or children, and kinematic "
                        "ones, are left alone; add Interpolated by hand to those. What the simulation reads and every periodic checkpoint are the same "
                        "on or off, but a recording's FINAL checkpoint hashes the drawn pose, so turning this on changes it even at one frame rate, "
                        "and a replay at another frame rate can read as diverged at its last tick. Off by default.");

    ImGui::Spacing();
    drawSolverGroup(registry, physics.solver);

    ImGui::Spacing();
    drawLayerNamesGroup(physics);

    ImGui::Spacing();
    if (!ImGui::CollapsingHeader("Bloom", ImGuiTreeNodeFlags_DefaultOpen)) return;

    // Edited in the SCENE, not on the renderer. That is what makes a tuned look
    // survive a save, and what puts it inside undo, redo and the snapshot Play
    // restores on Stop - all of which work by serialising the registry.
    auto& rendering = registry.ctx().contains<RenderSettings>()
                          ? registry.ctx().get<RenderSettings>()
                          : registry.ctx().emplace<RenderSettings>();

    ImGui::DragFloat("Threshold", &rendering.bloomThreshold, 0.01f, 0.0f, 10.0f);
    ImGui::DragFloat("Soft Knee", &rendering.bloomSoftKnee, 0.01f, 0.0f, 1.0f);
    ImGui::DragFloat("Intensity", &rendering.bloomIntensity, 0.01f, 0.0f, 4.0f);
    ImGui::DragFloat("Exposure", &rendering.exposure, 0.01f, 0.01f, 8.0f);
    ImGui::TextDisabled("The scene is HDR here, so a threshold of 1 means "
                        "brighter than white. These were compile-time constants; "
                        "a night level and a bright exterior do not share them.");

    ImGui::Spacing();
    ImGui::SeparatorText("Fog");
    ImGui::DragFloat("Density", &rendering.fogDensity, 0.001f, 0.0f, 0.5f, "%.4f");
    ImGui::ColorEdit3("Fog Colour", rendering.fogColor);
    ImGui::TextDisabled("Zero density is no fog. Around 0.02 puts the horizon "
                        "at roughly fifty units.");
    // HK7. The base is a step of its own only with a falloff above zero, which is when the scene saves it.
    ImGui::DragFloat("Height Falloff", &rendering.fogHeightFalloff, 0.005f, 0.0f, 10.0f, "%.3f");
    ImGui::BeginDisabled(!(rendering.fogHeightFalloff > 0.0f));
    ImGui::DragFloat("Base Height", &rendering.fogBaseHeight, 0.05f, -10000.0f, 10000.0f, "%.2f");
    ImGui::EndDisabled();
    ImGui::TextDisabled("Above zero the fog lies in hollows: full up to the base height, "
                        "thinning above it.");

    ImGui::Spacing();
    ImGui::SeparatorText("Sun Shadows");
    ImGui::DragFloat("Shadow Distance", &rendering.shadowDistance, 0.5f, 1.0f, 2000.0f, "%.1f");
    ImGui::DragFloat("Split Lambda", &rendering.shadowSplitLambda, 0.005f, 0.0f, 1.0f, "%.2f");
    ImGui::TextDisabled("How far the sun casts, capped by the camera's far plane, and how the "
                        "four cascades share it: 0 evenly, 1 bunched up close.");

    ImGui::Spacing();
    ImGui::SeparatorText("Encoding");

    // In the enum's order, which is the order the composite numbers them.
    static const char* kEncodings[] = { "Linear HDR", "Linear, no tone map", "Display encoded" };
    int encoding = static_cast<int>(rendering.encoding);
    if (ImGui::Combo("Scene Values", &encoding, kEncodings, IM_ARRAYSIZE(kEncodings))) {
        rendering.encoding = static_cast<RenderSettings::SceneEncoding>(encoding);
    }
    bool quantize = rendering.quantize == RenderSettings::OutputQuantize::Rgb565;
    if (ImGui::Checkbox("16-bit Output (RGB565)", &quantize)) {
        rendering.quantize = quantize ? RenderSettings::OutputQuantize::Rgb565
                                      : RenderSettings::OutputQuantize::None;
    }
    ImGui::TextDisabled("Display encoded: textures are not decoded, blending happens on "
                        "display values, there is no bloom and the composite only clamps. "
                        "For 2D art authored for an 8-bit framebuffer.");

    ImGui::Spacing();
    ImGui::SeparatorText("Finishing");
    // In the enums' order, which is the order the finishing composite numbers them.
    static const char* kToneMaps[] = { "Reinhard", "ACES (Narkowicz)", "Khronos PBR Neutral", "AgX" };
    int toneMap = static_cast<int>(rendering.toneMap);
    if (ImGui::Combo("Tone Map", &toneMap, kToneMaps, IM_ARRAYSIZE(kToneMaps))) {
        rendering.toneMap = static_cast<RenderSettings::ToneMap>(toneMap);
    }
    static const char* kTransfers[] = { "Gamma 2.2", "sRGB" };
    int transfer = static_cast<int>(rendering.transfer);
    if (ImGui::Combo("Output Transfer", &transfer, kTransfers, IM_ARRAYSIZE(kTransfers))) {
        rendering.transfer = static_cast<RenderSettings::OutputTransfer>(transfer);
    }
    ImGui::DragFloat("Vignette", &rendering.vignette, 0.005f, 0.0f, 1.0f, "%.2f");
    ImGui::DragFloat("Vignette Softness", &rendering.vignetteSoftness, 0.005f, 0.0f, 1.0f, "%.2f");
    ImGui::DragFloat("Grain", &rendering.grain, 0.001f, 0.0f, 0.2f, "%.3f");
    ImGui::DragFloat("Aberration (px)", &rendering.chromaticAberration, 0.05f, 0.0f, 16.0f, "%.2f");
    ImGui::Checkbox("Dither", &rendering.dither);
    ImGui::TextDisabled("The tone map is for Linear HDR only and the transfer for both linear encodings. "
                        "Grain moves with the frame clock; dithering is never done with RGB565.");
    ImGui::Checkbox("FXAA", &rendering.fxaa);
    ImGui::TextDisabled("Only on a single-sampled scene target (the editor's is four samples, where it does nothing). It softens grain.");

    ImGui::Spacing();
    ImGui::SeparatorText("Grade");
    ImGui::DragFloat3("Lift", rendering.grade.lift.data(), 0.002f, -0.5f, 0.5f, "%.3f");
    ImGui::DragFloat3("Gamma", rendering.grade.gamma.data(), 0.005f, 0.2f, 4.0f, "%.2f");
    ImGui::DragFloat3("Gain", rendering.grade.gain.data(), 0.005f, 0.0f, 4.0f, "%.2f");
    ImGui::DragFloat("Saturation", &rendering.grade.saturation, 0.005f, 0.0f, 3.0f, "%.2f");
    if (ImGui::Button("Reset Grade")) rendering.grade = RenderSettings::Grade{};
    ImGui::TextDisabled("Red, green, blue, after the encoding, in every encoding: lift raises black, gain scales white.");

    ImGui::Spacing();
    ImGui::SeparatorText("Background");

    static const char* kBackgrounds[] = { "Sky", "Colour" };
    int background = rendering.background == RenderSettings::Background::Color ? 1 : 0;
    if (ImGui::Combo("Behind Everything", &background, kBackgrounds, IM_ARRAYSIZE(kBackgrounds))) {
        rendering.background = background == 1 ? RenderSettings::Background::Color
                                               : RenderSettings::Background::Sky;
    }

    const bool displayEncoded = rendering.encoding == RenderSettings::SceneEncoding::DisplayEncoded;

    if (rendering.background == RenderSettings::Background::Color) {
        // THE PICKER IS sRGB AND THE BUFFER IS LINEAR, so the two are
        // converted here rather than the number being handed straight over. A
        // colour picked as #161a22 and written into a floating-point target
        // comes out visibly lighter, because the composite at the end of the
        // chain encodes once and would encode this twice.
        //
        // Unless the scene's numbers are display values, where the buffer is
        // not linear and the picker's number is the one to store.
        float shown[3];
        for (int i = 0; i < 3; ++i) {
            shown[i] = displayEncoded ? rendering.backgroundColor[i]
                                      : std::pow(std::max(rendering.backgroundColor[i], 0.0f), 1.0f / 2.2f);
        }
        if (ImGui::ColorEdit3("Colour", shown)) {
            for (int i = 0; i < 3; ++i) {
                rendering.backgroundColor[i] = displayEncoded ? shown[i]
                                                              : std::pow(std::max(shown[i], 0.0f), 2.2f);
            }
        }
        ImGui::TextDisabled("The sky pass is not recorded at all, so this is one "
                            "draw call cheaper than a sky rather than one painted over.");
    } else {
        ImGui::TextDisabled("The procedural gradient, or the environment map when a "
                            "scene has loaded one. What every scene had before this "
                            "control existed.");
    }
}

namespace {

// A 32-bit render layer mask (HP2) as a node that says which bits are set and holds a box for each, eight to a row.
void drawLayerMask(const char* id, const char* label, uint32_t& mask) {
    if (!ImGui::TreeNode(id, "%s: %s", label, CameraViews::LayerList(mask).c_str())) return;
    for (uint32_t bit = 0; bit < 32; ++bit) {
        bool set = (mask & (uint32_t{1} << bit)) != 0;
        if (bit % 8 != 0) ImGui::SameLine();
        if (ImGui::Checkbox(std::to_string(bit).c_str(), &set)) mask ^= uint32_t{1} << bit;
    }
    ImGui::TreePop();
}

} // namespace

void InspectorPanel::OnImGuiRender(entt::registry& registry, entt::entity selectedEntity) {
    ImGui::Begin("Inspector");

    if (selectedEntity != entt::null && registry.valid(selectedEntity)) {
        // Scope every widget ID to the entity. Without this, the tag field has
        // the same ImGui ID for all entities, and switching selection while an
        // edit is uncommitted makes ImGui reapply the old text to the newly
        // selected entity - silently renaming it.
        ImGui::PushID(static_cast<int>(entt::to_integral(selectedEntity)));
        drawComponents(registry, selectedEntity);
        ImGui::PopID();

        // After the draw, never during it: see removableHeader.
        if (m_pendingRemoval) {
            std::function<void()> removal = std::move(m_pendingRemoval);
            m_pendingRemoval = nullptr;
            removal();
        }
    } else {
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 20.0f);
        ImGui::TextDisabled("  Select an entity from the Scene Hierarchy to inspect.");
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();
        drawWorldSettings(registry);
    }

    ImGui::End();
}

namespace {

// The nine anchors, in the enum's order. A HUD element's anchor is the single
// setting that decides whether it survives a change of resolution, so it is
// worth a named dropdown rather than a raw integer.
bool drawAnchorCombo(const char* label, UIAnchor& anchor) {
    static const char* kAnchors[] = {
        "Top Left", "Top Center", "Top Right",
        "Middle Left", "Center", "Middle Right",
        "Bottom Left", "Bottom Center", "Bottom Right",
    };
    int current = static_cast<int>(anchor);
    if (ImGui::Combo(label, &current, kAnchors, IM_ARRAYSIZE(kAnchors))) {
        anchor = static_cast<UIAnchor>(current);
        return true;
    }
    return false;
}

// A text box on a path (S14, and S27's Cue): applied when Enter is pressed or the box is left, never at every key, for the reason the HUD Image's path is (every
// prefix of a path would be asked of the store or the cue library as a file, logged as missing, kept for the session and stat'ed by the asset watcher every frame, and
// each key would be an undo step). Escape gives the edit up. Returns true when the path changed. The box edits a copy that grows with the text (resizeLayerName), so a
// path of any length is shown whole and is not cut when it is edited.
bool drawPathBox(const char* label, std::string& path) {
    std::string text = path;
    bool changed = false;
    const bool entered = ImGui::InputText(label, text.data(), text.capacity() + 1, ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CallbackResize,
                                          &resizeLayerName, &text);
    if (entered || ImGui::IsItemDeactivatedAfterEdit()) {
        if (path != text) {
            path = text;
            changed = true;
        }
    }
    return changed;
}

// One image path of a skin, a toggle or a slider (S14): a path box and a drop target for a texture from the content browser. Returns true when the path changed.
bool drawImagePathField(const char* label, std::string& path) {
    bool changed = drawPathBox(label, path);
    std::string dropped;
    if (acceptAssetDrop("SUPERSONIC_TEXTURE", dropped)) {
        path = dropped;
        changed = true;
    }
    return changed;
}

// HU5: which way a string reads (core/UIText.hpp Direction), for a label, a caption or a placeholder.
void drawDirectionCombo(const char* label, UIText::Direction& direction) {
    static const char* const names[] = {"Auto", "Left To Right", "Right To Left", "As Stored"};
    int picked = static_cast<int>(direction);
    if (ImGui::Combo(label, &picked, names, IM_ARRAYSIZE(names))) direction = static_cast<UIText::Direction>(picked);
}

// The face a UI label, button or field is drawn in (core/UIFonts.hpp): "(default)" is the empty name, and a name the table does not define is kept and shown
// as such rather than silently rewritten, because the scene may be authored against a table this run was not given (--fonts, or a game's manifest).
bool drawFontCombo(const char* label, std::string& font) {
    const bool unknown = !font.empty() && !UIFonts::Has(font);
    const std::string preview = font.empty() ? std::string("(default)") : (unknown ? font + " (not defined)" : font);
    bool changed = false;
    if (ImGui::BeginCombo(label, preview.c_str())) {
        if (ImGui::Selectable("(default)", font.empty())) {
            font.clear();
            changed = true;
        }
        for (const std::string& name : UIFonts::Names()) {
            if (ImGui::Selectable(name.c_str(), font == name)) {
                font = name;
                changed = true;
            }
        }
        ImGui::EndCombo();
    }
    return changed;
}

} // namespace

// A component's header, with "Remove Component" on its context menu.
//
// Components could be added and never removed: a RigidBody put on the wrong
// entity, a camera on a prop, a light on a wall could only be undone by deleting
// the entity and building it again. The removal is queued (m_pendingRemoval)
// and applied after the draw, because the draw holds references into the pool
// a removal compacts. Transform and Tag have no such menu: everything else on
// the entity is placed by the one and named by the other. Nor has the Animator:
// AnimationSystem::SyncSkeletons attaches one to every mesh whose file has clips,
// every frame, by a standing rule its own comment says would make a remove
// button "appear not to work" - it came back the next frame with the file's
// first clip in place of the one the author had chosen.
template <typename Component>
bool InspectorPanel::removableHeader(const char* label, entt::registry& registry, entt::entity entity) {
    const bool open = ImGui::CollapsingHeader(label, ImGuiTreeNodeFlags_DefaultOpen);
    if (ImGui::BeginPopupContextItem()) {
        if (ImGui::MenuItem("Remove Component")) {
            m_pendingRemoval = [&registry, entity]() {
                if (!registry.valid(entity)) return;
                // A platform whose component is taken away is no longer driven, and a kinematic body that nobody moves stands still: its last move's velocity is zeroed first, or what
                // stands on it is carried at that speed from a platform that does not move.
                if constexpr (std::is_same_v<Component, MovingPlatformComponent>) MovingPlatformSystem::Halt(registry, entity);
                // The same for a path follower, unless a platform still drives the body (it is moved by the platform from then on).
                if constexpr (std::is_same_v<Component, PathFollowerComponent>) {
                    if (!registry.all_of<MovingPlatformComponent>(entity)) MovingPlatformSystem::Halt(registry, entity);
                }
                // An interpolated entity's transform holds the DRAWN pose between ticks; take the component away and nothing would put the
                // simulated one back, so the world would carry the picture's value from here on (card S17).
                if constexpr (std::is_same_v<Component, InterpolatedTransformComponent>) {
                    const auto& interpolated = registry.get<InterpolatedTransformComponent>(entity);
                    if (interpolated.captured) {
                        if (auto* transform = registry.try_get<TransformComponent>(entity)) {
                            transform->position = interpolated.currentPosition;
                            transform->rotation = interpolated.currentRotation;
                            transform->scale = interpolated.currentScale;
                        }
                    }
                }
                registry.remove<Component>(entity);
            };
        }
        ImGui::EndPopup();
    }
    return open;
}

namespace {

// A text box on a std::string that grows with the text (ImGui's own CallbackResize pattern, as its imgui_stdlib does): a fixed
// buffer showed a long string cut at its size and the first keystroke then wrote the cut version back, for good. A NUL inside a
// value still ends the text for the box, which is a C string; the first edit of such a value cuts it there.
int ResizeStdString(ImGuiInputTextCallbackData* data) {
    if (data->EventFlag == ImGuiInputTextFlags_CallbackResize) {
        auto* text = static_cast<std::string*>(data->UserData);
        text->resize(static_cast<size_t>(data->BufTextLen));
        data->Buf = text->data();
    }
    return 0;
}

// Whether the text was edited this frame.
bool InputStdString(const char* label, std::string& value) {
    return ImGui::InputText(label, value.data(), value.capacity() + 1, ImGuiInputTextFlags_CallbackResize,
                            &ResizeStdString, &value);
}

// HU4: the key of a label, button or field in the game's string tables, the values of its placeholders, and what that shows now. `id` differs between the three
// components: an entity may hold more than one of them, and their headers push no id of their own.
void drawTextKey(const entt::registry& registry, const char* id, std::string& key, std::vector<TextArg>& args) {
    ImGui::PushID(id);
    InputStdString("Text Key", key);
    if (!key.empty()) {
        int remove = -1;
        for (std::size_t i = 0; i < args.size(); ++i) {
            ImGui::PushID(static_cast<int>(i));
            ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.3f);
            InputStdString("##name", args[i].name);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.6f);
            InputStdString("##value", args[i].value);
            ImGui::SameLine();
            if (ImGui::SmallButton("x")) remove = static_cast<int>(i);
            ImGui::PopID();
        }
        if (remove >= 0) args.erase(args.begin() + remove);
        if (ImGui::SmallButton("Add argument")) args.push_back({});

        const Localisation* strings = registry.ctx().find<Localisation>();
        // Find first: Text would log every prefix typed as a missing key.
        const std::string shown = strings == nullptr ? std::string("No string tables are loaded: the literal is shown.")
                                  : strings->Table().Find(strings->Language(), key) == nullptr ? std::string("No table has this key: the key is shown.")
                                  : "Shows: " + strings->Text(key, args);
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("%s", shown.c_str());
        ImGui::PopStyleColor();
    }
    ImGui::PopID();
}

// A joint of a skeleton by name: a list of the rig's joints when there is one, a text box when there is not. `none` is what an empty name is
// called, and picking it empties the name (null: an empty name is not offered).
void JointField(const char* label, std::string& name, const Skeleton* skeleton, const char* none = nullptr) {
    if (skeleton == nullptr || skeleton->joints.empty()) {
        InputStdString(label, name);
        return;
    }
    if (ImGui::BeginCombo(label, name.empty() ? (none != nullptr ? none : "(none)") : name.c_str())) {
        if (none != nullptr && ImGui::Selectable(none, name.empty())) name.clear();
        for (std::size_t j = 0; j < skeleton->joints.size(); ++j) {
            const SocketSystem::JointChoice choice = SocketSystem::DescribeJoint(*skeleton, j);
            const std::string item = choice.label + "##joint" + std::to_string(j);
            const bool selected = choice.targetable && name == skeleton->joints[j].name;
            if (ImGui::Selectable(item.c_str(), selected, choice.targetable ? 0 : ImGuiSelectableFlags_Disabled) && choice.targetable) {
                name = skeleton->joints[j].name;
            }
        }
        ImGui::EndCombo();
    }
    if (!name.empty() && SocketSystem::FindJoint(*skeleton, name) < 0) {
        ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.40f, 1.0f), "'%s' is not a joint of this skeleton.", name.c_str());
    }
}

// The inspector's side of ComponentFields: one ImGui widget per field type. A
// field that is changed is the component edited - the visitor is handed a reference
// to the live value - so nothing is copied back.
class ImGuiFieldVisitor final : public FieldVisitor {
public:
    // The registry a reference resolves in, for the marker beside an EntityRef field.
    explicit ImGuiFieldVisitor(const entt::registry& registry) : m_registry(registry) {}

    void Bool(const char* name, bool& value) override { ImGui::Checkbox(name, &value); }
    void Int(const char* name, int& value) override { ImGui::DragInt(name, &value); }
    // Bounded, so a typed 1e40 or "inf" cannot become a value the next snapshot writes
    // as something else (FLT_MAX for an infinity, 0 for a NaN) and Stop or Undo then
    // restores different from the one on screen. ImGui clamps TYPED input (a double-
    // click or Ctrl+Click) only when asked to with AlwaysClamp; the limits alone bound
    // the drag.
    static constexpr float kLimit = 1.0e9f;
    static constexpr ImGuiSliderFlags kClamp = ImGuiSliderFlags_AlwaysClamp;

    void Float(const char* name, float& value) override {
        ImGui::DragFloat(name, &value, 0.05f, -kLimit, kLimit, "%.3f", kClamp);
    }
    // The box grows with the text: see InputStdString.
    void String(const char* name, std::string& value) override { InputStdString(name, value); }
    void Vec2(const char* name, glm::vec2& value) override {
        ImGui::DragFloat2(name, &value.x, 0.05f, -kLimit, kLimit, "%.3f", kClamp);
    }
    void Vec3(const char* name, glm::vec3& value) override { Theme::DrawVec3Control(name, value, 0.0f); }
    void Vec4(const char* name, glm::vec4& value) override {
        ImGui::DragFloat4(name, &value.x, 0.05f, -kLimit, kLimit, "%.3f", kClamp);
    }
    // The id as an integer, and whether it names a live entity in this scene. Typed, not
    // dragged: an id is a name and not a quantity. Held to what an id can be, so a typed
    // number past 2^53 - 1 cannot become a value the next snapshot writes as something else.
    void Entity(const char* name, EntityRef& value) override {
        ImGui::InputScalar(name, ImGuiDataType_U64, &value.id);
        if (value.id > EntityIds::kMax) value.id = EntityIds::kMax;
        ImGui::SameLine();
        if (value.id == EntityIds::kNone) {
            ImGui::TextDisabled("none");
        } else if (value.Resolve(m_registry) != entt::null) {
            ImGui::TextColored(ImVec4(0.35f, 0.85f, 0.45f, 1.0f), "resolves");
        } else {
            ImGui::TextColored(ImVec4(0.90f, 0.30f, 0.30f, 1.0f), "no entity");
        }
    }
    // HU16: a reference to a project file. The path is typed (committed on Enter or on leaving the box) or dropped from the content
    // browser, and the identity follows it, so that a new path never keeps the old file's GUID, which would win over it on load.
    void Asset(const char* name, AssetLink& value) override {
        std::string path = value.path;
        bool changed = drawPathBox(name, path);
        if (ImGui::BeginDragDropTarget()) {
            for (const char* payloadType : FileFieldPayloads()) {
                if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(payloadType)) {
                    path.assign(static_cast<const char*>(payload->Data));
                    changed = path != value.path;
                    break;
                }
            }
            ImGui::EndDragDropTarget();
        }
        if (changed) value = AssetLink{AssetDatabase::Instance().GuidForPath(path), path};
        ImGui::SameLine();
        std::error_code missing;
        if (value.IsEmpty()) {
            ImGui::TextDisabled("none");
        } else if (std::filesystem::exists(AssetDatabase::Instance().Resolve(value.guid, value.path), missing)) {
            ImGui::TextColored(ImVec4(0.35f, 0.85f, 0.45f, 1.0f), "found");
        } else {
            ImGui::TextColored(ImVec4(0.90f, 0.30f, 0.30f, 1.0f), "no file");
        }
    }

private:
    const entt::registry& m_registry;
};

}  // namespace

void InspectorPanel::drawComponents(entt::registry& registry, entt::entity entity) {
    // 1. TagComponent
    if (registry.all_of<TagComponent>(entity)) {
        auto& tag = registry.get<TagComponent>(entity);
        char buffer[256] = {};
        const size_t copyLength = std::min(tag.tag.size(), sizeof(buffer) - 1);
        std::memcpy(buffer, tag.tag.data(), copyLength);

        ImGui::TextDisabled("ENTITY TAG");
        if (ImGui::InputText("##Tag", buffer, sizeof(buffer))) {
            tag.tag = std::string(buffer);
        }
    }

    // Active (core/Activation.hpp): the entity's own flag, and with it everything under it. An unticked box takes the entity out
    // of the world - no collider, no script, no drawing, no sound - without deleting it; the note says so when it is a PARENT's
    // flag that does it. SetActive, not the tag directly: switching on forgets that the subtree was ever drawn.
    {
        bool active = Activation::IsActiveSelf(registry, entity);
        if (ImGui::Checkbox("Active", &active)) {
            Activation::SetActive(registry, entity, active);
        }
        if (active && !Activation::IsActive(registry, entity)) {
            ImGui::SameLine();
            ImGui::TextDisabled("(off: a parent is switched off)");
        }
    }

    // Kept across scene switches (core/PersistOnLoad.hpp, card S19): the entity, and everything under it, stays when the game loads the next scene as a
    // Switch. A load that is not one (Open, a New scene, Undo, Stop) clears everything whatever this says. An edit like any other: it goes on the undo stack.
    {
        bool persist = registry.all_of<PersistOnLoadComponent>(entity);
        if (ImGui::Checkbox("Persist on load", &persist)) {
            if (persist) {
                registry.emplace_or_replace<PersistOnLoadComponent>(entity);
            } else {
                registry.remove<PersistOnLoadComponent>(entity);
            }
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Kept, with everything under it, when the game switches scene (loadSceneMode with mode 1).\nOpening a scene, Undo and Stop clear it as everything else.");
        }
    }

    // The stable id (core/EntityIds.hpp), read-only: it is an identity, and editing one
    // would turn every reference to it into a reference to something else. Absent in a
    // registry that is not in use, and for an entity a game made by hand.
    if (const EntityIds::Id id = EntityIds::Of(registry, entity); id != EntityIds::kNone) {
        ImGui::TextDisabled("ID %llu", static_cast<unsigned long long>(id));
    }

    // The groups (GroupsComponent), as chips: a click on one takes the entity out of that group, and
    // the box beside them puts it in another (Enter or Add). Edited through EntityLookup, which keeps
    // the names sorted and unique, so the undo history and the scene file see the one spelling. A
    // group is how a script or a layer says "every enemy" (EntityLookup::FindInGroup, the ABI's
    // lookup block); the name above is how it says "the entity called Door".
    {
        ImGui::TextDisabled("GROUPS");
        std::string toRemove;
        if (const auto* groups = registry.try_get<GroupsComponent>(entity)) {
            for (size_t i = 0; i < groups->names.size(); ++i) {
                ImGui::PushID(static_cast<int>(i));
                if (ImGui::SmallButton((groups->names[i] + "  x").c_str())) toRemove = groups->names[i];
                ImGui::PopID();
                ImGui::SameLine();
            }
        }
        // The text being typed belongs to the entity it was typed for: selecting another starts empty.
        static char groupBuffer[64] = {};
        static entt::entity groupBufferFor = entt::null;
        if (groupBufferFor != entity) {
            groupBuffer[0] = '\0';
            groupBufferFor = entity;
        }
        ImGui::SetNextItemWidth(110.0f);
        const bool entered = ImGui::InputTextWithHint("##GroupName", "add group", groupBuffer, sizeof(groupBuffer),
                                                      ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::SameLine();
        const bool clicked = ImGui::SmallButton("Add##Group");
        if (entered || clicked) {
            // Spaces at either end are not part of a name anyone means to type.
            std::string typed(groupBuffer);
            const size_t first = typed.find_first_not_of(' ');
            typed = first == std::string::npos ? std::string() : typed.substr(first, typed.find_last_not_of(' ') - first + 1);
            if (!typed.empty()) EntityLookup::AddToGroup(registry, entity, typed);
            groupBuffer[0] = '\0';
        }
        if (!toRemove.empty()) EntityLookup::RemoveFromGroup(registry, entity, toRemove);
    }

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    // 2. TransformComponent
    if (registry.all_of<TransformComponent>(entity)) {
        if (ImGui::CollapsingHeader("Transform", ImGuiTreeNodeFlags_DefaultOpen)) {
            auto& transform = registry.get<TransformComponent>(entity);

            Theme::DrawVec3Control("Position", transform.position, 0.0f);

            // Written back only when edited. Converting radians to degrees and back
            // EVERY frame turns a rotation into itself plus a rounding error, and
            // with the history at full precision that error is an edit: selecting
            // a rotated entity recorded an undo step and marked the scene dirty.
            glm::vec3 rotDegrees = glm::degrees(transform.rotation);
            if (Theme::DrawVec3Control("Rotation", rotDegrees, 0.0f)) {
                transform.rotation = glm::radians(rotDegrees);
            }

            Theme::DrawVec3Control("Scale", transform.scale, 1.0f);

            // Make it obvious these numbers are parent-relative once an entity
            // is attached to something.
            if (const auto* hierarchy = registry.try_get<HierarchyComponent>(entity);
                hierarchy && hierarchy->parent != entt::null && registry.valid(hierarchy->parent)) {
                const char* parentName = "unnamed";
                if (const auto* tag = registry.try_get<TagComponent>(hierarchy->parent)) {
                    parentName = tag->tag.c_str();
                }
                ImGui::TextDisabled("Local to parent: %s", parentName);

                const glm::vec3 worldPos = glm::vec3(TransformSystem::GetWorldMatrix(registry, entity)[3]);
                ImGui::TextDisabled("World position: %.2f, %.2f, %.2f",
                                    static_cast<double>(worldPos.x),
                                    static_cast<double>(worldPos.y),
                                    static_cast<double>(worldPos.z));

                if (ImGui::Button("Detach from Parent")) {
                    TransformSystem::SetParent(registry, entity, entt::null);
                }
            }
        }
    }

    ImGui::Spacing();

    // 2b. MeshComponent - now actually drives which geometry is drawn.
    if (registry.all_of<MeshComponent>(entity)) {
        if (removableHeader<MeshComponent>("Mesh", registry, entity)) {
            auto& mesh = registry.get<MeshComponent>(entity);

            // "Heightmap" (S25) draws the heightfield collider on the same entity: a file's heights, or the procedural field when the collider has no Source.
            static const char* kPrimitives[] = { "Cube", "Box", "Sphere", "Plane", "Terrain", "Heightmap" };
            int current = 0;
            for (int i = 0; i < IM_ARRAYSIZE(kPrimitives); ++i) {
                if (mesh.primitiveType == kPrimitives[i]) { current = i; break; }
            }
            if (ImGui::Combo("Primitive", &current, kPrimitives, IM_ARRAYSIZE(kPrimitives))) {
                mesh.primitiveType = kPrimitives[current];
                mesh.filePath.clear();
            }

            // The drop target is the whole row, not a button, so the gesture is
            // "drag the model onto the mesh" rather than "find the small widget".
            if (mesh.filePath.empty()) {
                ImGui::TextDisabled("Source: <primitive>   (drop a model here)");
            } else {
                ImGui::TextDisabled("Source: %s", mesh.filePath.c_str());
            }

            std::string droppedMesh;
            if (acceptAssetDrop("SUPERSONIC_MESH", droppedMesh)) {
                // Clearing the primitive is what makes the file win: MeshRegistry
                // keys on "file:" + path when there is one and "primitive:" + name
                // otherwise, so leaving both set would keep drawing the cube.
                mesh.filePath = droppedMesh;
                mesh.primitiveType.clear();

                // Take the file's own material, once. The file is not parsed
                // until the next resolve, so this is a request rather than a
                // copy - see the comment on the flag. Without it, dropping in a
                // model that describes rough gold with a texture on it produced
                // untextured white plastic and left the user to retype, by
                // hand, values the file had already stated.
                //
                // Only asked for when something will answer. SyncResources
                // walks RenderableComponent, so an entity without one is never
                // resolved - "Add Component -> Mesh" adds a MeshComponent on
                // its own, and on that entity the request would sit set for the
                // life of the scene and quietly never happen.
                if (registry.all_of<RenderableComponent>(entity)) {
                    mesh.importMaterialOnResolve = true;
                }
            }

            if (!mesh.filePath.empty() && ImGui::SmallButton("Revert to primitive")) {
                mesh.filePath.clear();
                mesh.primitiveType = "Cube";
            }
        }
    }

    // 2c. LodComponent (HK3): meshes the entity is drawn with further away. Level 0 is the Mesh above. A level takes a model DROPPED on it, like
    // the Mesh does, so that a half-typed path is never loaded.
    if (registry.all_of<LodComponent>(entity)) {
        if (removableHeader<LodComponent>("Level of Detail", registry, entity)) {
            auto& lod = registry.get<LodComponent>(entity);
            const auto* state = registry.try_get<LodStateComponent>(entity);

            size_t named = 0;
            int remove = -1;
            for (size_t i = 0; i < lod.levels.size(); ++i) {
                LodLevel& level = lod.levels[i];
                ImGui::PushID(static_cast<int>(i));
                if (level.filePath.empty()) {
                    ImGui::TextDisabled("Level %zu: <none>   (drop a model here)", i + 1);
                } else {
                    ImGui::TextDisabled("Level %zu: %s", i + 1, level.filePath.c_str());
                    ++named;
                }
                std::string dropped;
                if (acceptAssetDrop("SUPERSONIC_MESH", dropped)) level.filePath = dropped;

                ImGui::DragFloat("From distance", &level.distance, 0.25f, 0.0f, 100000.0f, "%.2f");
                level.distance = std::max(level.distance, 0.0f);
                ImGui::Checkbox("Unskinned", &level.unskinned);
                if (ImGui::IsItemHovered()) {
                    ImGui::SetTooltip("Draw this level as a rigid mesh, with no joints, and give it no room in the joint palette.\n"
                                      "For a unit too far away to see move. Use a static mesh: a skinned file is drawn without its rest pose.");
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("Remove level")) remove = static_cast<int>(i);
                ImGui::PopID();
            }
            if (remove >= 0) lod.levels.erase(lod.levels.begin() + remove);

            if (ImGui::SmallButton("Add level")) {
                const float next = lod.levels.empty() ? 20.0f : std::max(lod.levels.back().distance * 2.0f, 1.0f);
                lod.levels.push_back({"", next, false});
            }

            ImGui::SliderFloat("Hysteresis", &lod.hysteresis, 0.0f, 0.5f, "%.2f");
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("How much nearer than a level's distance the camera must come before the unit goes back\n"
                                  "to the nearer mesh, as a fraction of it. 0 flickers on a boundary.");
            }

            if (state != nullptr) {
                ImGui::TextDisabled("Drawn now: level %u of %zu", state->level, state->levels.size());
                if (state->levels.size() < named) {
                    textDisabledWrapped("A level with a mesh is not being used: it did not load, or its rig is not this mesh's rig. The log says which.");
                }
            }
            textDisabledWrapped("Culling, picking, physics and the material stay the Mesh's, so a level should fill about the same box.");
        }
    }

    // RenderableComponent
    //
    // Both flags have been serialized and read since the day they existed, and
    // neither had a control anywhere: every "Casts Shadow" checkbox in this
    // panel belongs to a LIGHT, so an author could only reach these by editing
    // the scene file by hand. That mattered more once a material could decide
    // what it casts - a blended surface opts back in with a cutoff, but a solid
    // one had no way to opt out at all.
    if (registry.all_of<RenderableComponent>(entity)) {
        if (removableHeader<RenderableComponent>("Renderable", registry, entity)) {
            auto& renderable = registry.get<RenderableComponent>(entity);

            ImGui::Checkbox("Visible##renderable", &renderable.isVisible);
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Hidden here means not drawn AND not casting.");
            }

            ImGui::SameLine();
            ImGui::Checkbox("Casts Shadow##renderable", &renderable.castsShadow);
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("A receiver-only surface - a floor, a backdrop - costs\n"
                                  "nothing to leave out of the %u depth passes.",
                                  ShadowSettings::PassCount(publishedLampBudget(registry)));
            }

            // The one control a flat scene cannot do without, and the last
            // field of this kind that could only be set by hand-editing the
            // scene file. It was serialised, read by both sorts and decisive
            // for every pair of coplanar quads - which is what a 2D scene is
            // made of - and the editor had no way to write it, exactly as it
            // had no way to make a camera orthographic until the 2D lane
            // needed one.
            int sortKey = static_cast<int>(renderable.sortKey);
            if (ImGui::DragInt("Draw Order", &sortKey, 0.2f, -4096, 4096)) {
                renderable.sortKey = static_cast<int32_t>(sortKey);
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip(
                    "Which of two surfaces the depth buffer CANNOT separate is drawn on top.\n"
                    "Higher is later, and later wins at equal depth.\n\n"
                    "It decides ties only: it cannot pull a surface in front of geometry\n"
                    "that is genuinely nearer, because the depth test still runs. For flat\n"
                    "quads sharing a plane that is the whole problem; for anything else it\n"
                    "is not a layering system.\n\n"
                    "Zero is no opinion, and a scene where every key is zero skips the sort\n"
                    "entirely rather than performing one and finding it changed nothing.");
            }

            // S15: the sorting layer and the y-sort. A layer is the first key of both
            // passes and, among blended draws, overrules depth: that is what makes it
            // the control a 2D scene's background, characters and foreground are told
            // apart with. The tooltip says what it cannot do, because an opaque quad's
            // overlap is still the depth buffer's.
            int sortLayer = static_cast<int>(renderable.sortLayer);
            drawLayerMask("Render Layers##renderable", "Render Layers", renderable.renderLayers);
            if (ImGui::DragInt("Sorting Layer", &sortLayer, 0.2f, -1000, 1000)) {
                renderable.sortLayer = static_cast<int32_t>(sortLayer);
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip(
                    "A higher layer is drawn after every draw in a lower one, and it is\n"
                    "checked BEFORE depth: among blended draws (sprites with Transparent on)\n"
                    "the layer overrules how far from the camera they are.\n\n"
                    "OPAQUE draws write depth, so a layer there only reorders the draw calls:\n"
                    "it cannot put an opaque quad in front of nearer opaque geometry, and an\n"
                    "opaque surface in front still hides a blended sprite whatever its layer.\n"
                    "Draw 2D scenes blended when the order is the picture.\n\n"
                    "Zero is every scene's value today; with every layer zero nothing moves.");
            }

            ImGui::Checkbox("Y Sort##renderable", &renderable.ySort);
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip(
                    "Within its layer, depth and Draw Order, a draw whose origin is LOWER in\n"
                    "the world (a smaller y) is drawn later, on top: a character walking down\n"
                    "the screen passes in front of the tree it was behind.\n\n"
                    "World y, not screen y, so a tilted camera is ordered by depth as before.\n"
                    "A draw with Y Sort off ranks as the farthest of the draws it ties with.");
            }
            if (renderable.ySort) {
                ImGui::DragFloat("Y Sort Offset", &renderable.ySortOffset, 0.01f);
                if (ImGui::IsItemHovered()) {
                    ImGui::SetTooltip(
                        "Added to the origin's y before the comparison, in world units. A\n"
                        "sprite's origin is the middle of its quad; the line it stands on is\n"
                        "below it, so a negative offset is usually the feet.");
                }
            }
        }
    }

    ImGui::Spacing();

    // 2c. MaterialComponent - reaches the GPU via push constants.
    if (registry.all_of<MaterialComponent>(entity)) {
        if (removableHeader<MaterialComponent>("Material", registry, entity)) {
            auto& material = registry.get<MaterialComponent>(entity);

            // A linked entity edits the SHARED asset, so the change lands on
            // every entity using it. An unlinked one edits only itself. Saying
            // which is which up front is the whole point - an inspector that
            // looked identical either way would make shared edits a surprise.
            const bool linked = !material.materialPath.empty() && m_materialLibrary != nullptr;
            MaterialAsset* asset = nullptr;
            if (linked) {
                asset = m_materialLibrary->Get(m_materialLibrary->Acquire(material.materialPath));
            }

            if (asset) {
                ImGui::PushStyleColor(ImGuiCol_Text, Brand::Cyan);
                ImGui::Text(ICON_FA_LAYER_GROUP "  %s", material.materialPath.c_str());
                ImGui::PopStyleColor();
                ImGui::TextDisabled("Shared asset - edits apply to every entity using it.");

                ImGui::ColorEdit4("Albedo Tint", glm::value_ptr(asset->albedoColor));
                ImGui::SliderFloat("Roughness", &asset->roughness, 0.02f, 1.0f);
                ImGui::SliderFloat("Metallic", &asset->metallic, 0.0f, 1.0f);
                ImGui::SliderFloat("Ambient Occlusion", &asset->ao, 0.0f, 1.0f);

                char assetAlbedo[512] = {};
                const size_t albedoLen = std::min(asset->albedoTexturePath.size(), sizeof(assetAlbedo) - 1);
                std::memcpy(assetAlbedo, asset->albedoTexturePath.data(), albedoLen);
                if (ImGui::InputText("Albedo Texture", assetAlbedo, sizeof(assetAlbedo))) {
                    asset->albedoTexturePath = assetAlbedo;
                }
                std::string droppedAlbedo;
                if (acceptAssetDrop("SUPERSONIC_TEXTURE", droppedAlbedo)) {
                    asset->albedoTexturePath = droppedAlbedo;
                }

                char assetNormal[512] = {};
                const size_t normalLen = std::min(asset->normalTexturePath.size(), sizeof(assetNormal) - 1);
                std::memcpy(assetNormal, asset->normalTexturePath.data(), normalLen);
                if (ImGui::InputText("Normal Map", assetNormal, sizeof(assetNormal))) {
                    asset->normalTexturePath = assetNormal;
                }
                std::string droppedNormal;
                if (acceptAssetDrop("SUPERSONIC_TEXTURE", droppedNormal)) {
                    asset->normalTexturePath = droppedNormal;
                }

                char assetOrm[512] = {};
                const size_t ormLen = std::min(asset->ormTexturePath.size(), sizeof(assetOrm) - 1);
                std::memcpy(assetOrm, asset->ormTexturePath.data(), ormLen);
                if (ImGui::InputText("ORM Map", assetOrm, sizeof(assetOrm))) {
                    asset->ormTexturePath = assetOrm;
                }
                std::string droppedOrm;
                if (acceptAssetDrop("SUPERSONIC_TEXTURE", droppedOrm)) {
                    asset->ormTexturePath = droppedOrm;
                }

                if (ImGui::Button(ICON_FA_FLOPPY "  Save Asset")) {
                    m_materialLibrary->Save(m_materialLibrary->Acquire(material.materialPath));
                }
                ImGui::SameLine();
                if (ImGui::Button("Make Unique")) {
                    // Keeps the look, drops the link - so an entity can diverge
                    // from the shared asset without first losing its appearance.
                    MaterialSystem::MakeUnique(registry, entity, *m_materialLibrary);
                }
            } else {

            ImGui::ColorEdit4("Albedo Tint", glm::value_ptr(material.albedoColor));
            ImGui::SliderFloat("Roughness", &material.roughness, 0.02f, 1.0f);
            ImGui::SliderFloat("Metallic", &material.metallic, 0.0f, 1.0f);
            ImGui::SliderFloat("Ambient Occlusion", &material.ao, 0.0f, 1.0f);

            // The blend state is per-material and the draw order depends on
            // it, so this is a rendering decision rather than a colour one.
            ImGui::ColorEdit3("Emissive", glm::value_ptr(material.emissiveColor));
            // Above 1 is the useful range: the scene target is floating point
            // and bloom thresholds at 1.0, so a strength under one makes a
            // surface pale rather than glowing.
            ImGui::DragFloat("Emissive Strength", &material.emissiveStrength,
                             0.05f, 0.0f, 50.0f, "%.2f");

            // Where it glows (HK12): a picture the emission above is multiplied by. Lit surfaces only, since an unlit one adds no emission.
            if (!material.unlit) {
                std::string mapPath = material.emissiveTexturePath;
                if (drawImagePathField("Emissive Map", mapPath)) material.AssignEmissiveMap(mapPath);
                if (ImGui::IsItemHovered()) {
                    ImGui::SetTooltip("The glow is this picture's colour x Emissive x Emissive Strength, texel by texel.\n"
                                      "It takes the Overlay Map's slot, and is ignored on a surface with a shader of its\n"
                                      "own and on a mesh with several surfaces (each draws the file's maps).");
                }
            }

            ImGui::Checkbox("Transparent", &material.transparent);
            if (material.transparent) {
                ImGui::SameLine();
                ImGui::TextDisabled("(alpha from Albedo, drawn back to front)");

                // Mixed over what is behind it, added to it - a glow wants the
                // second - or composited premultiplied. In the enum's order,
                // so the index is the value; a two-entry table showed a
                // premultiplied material as Alpha, and one click rewrote it.
                // See MaterialComponent::blend.
                const char* kBlends[] = {"Alpha", "Additive", "Premultiplied"};
                int blend = static_cast<int>(material.blend);
                if (ImGui::Combo("Blend", &blend, kBlends, 3)) {
                    material.blend = static_cast<MaterialComponent::BlendMode>(blend);
                }

                // Only for a blended surface, which is the only one it does anything to.
                ImGui::Checkbox("Ground Bias", &material.groundBias);
                if (ImGui::IsItemHovered()) {
                    ImGui::SetTooltip(
                        "Draws this surface with a depth bias toward the camera, so a mesh that lies ON\n"
                        "another one does not flicker against it. For a decal that follows the ground:\n"
                        "Transparent on, Sort Layer below zero (so it is drawn before everything else\n"
                        "blended), and this on. It is a bias only: the draw order stays Sort Layer's.");
                }
            }

            // The other half of transparency, and the one foliage wants. Zero
            // is off, so the slider bottoms out at "no cutout" rather than
            // needing a checkbox beside it.
            ImGui::SliderFloat("Alpha Cutoff", &material.alphaCutoff, 0.0f, 1.0f, "%.2f");
            if (material.alphaCutoff > 0.0f) {
                ImGui::SameLine();
                ImGui::TextDisabled("(hard edge, stays opaque)");
            } else {
                ImGui::SameLine();
                ImGui::TextDisabled("(off)");
            }

            // albedoTexturePath used to be a field nothing read.
            char texBuffer[512] = {};
            const size_t texLen = std::min(material.albedoTexturePath.size(), sizeof(texBuffer) - 1);
            std::memcpy(texBuffer, material.albedoTexturePath.data(), texLen);
            if (ImGui::InputText("Albedo Texture", texBuffer, sizeof(texBuffer))) {
                material.albedoTexturePath = texBuffer;
            }
            if (material.albedoTexturePath.empty()) {
                ImGui::TextDisabled("Empty = flat white; the tint and vertex colour still apply.");
            }

            char normalBuffer[512] = {};
            const size_t normalLen = std::min(material.normalTexturePath.size(), sizeof(normalBuffer) - 1);
            std::memcpy(normalBuffer, material.normalTexturePath.data(), normalLen);
            if (ImGui::InputText("Normal Map", normalBuffer, sizeof(normalBuffer))) {
                material.normalTexturePath = normalBuffer;
            }
            if (material.normalTexturePath.empty()) {
                ImGui::TextDisabled("Empty = flat normal; lighting uses the mesh normals.");
            }

            char ormBuffer[512] = {};
            const size_t ormLen = std::min(material.ormTexturePath.size(), sizeof(ormBuffer) - 1);
            std::memcpy(ormBuffer, material.ormTexturePath.data(), ormLen);
            if (ImGui::InputText("ORM Map", ormBuffer, sizeof(ormBuffer))) {
                material.ormTexturePath = ormBuffer;
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Occlusion in red, roughness in green, metallic in blue -\n"
                                  "the way glTF packs them. Each channel MULTIPLIES the\n"
                                  "slider above it, so the sliders stay master controls.");
            }
            if (material.ormTexturePath.empty()) {
                ImGui::TextDisabled("Empty = the three sliders above, uniformly.");
            } else {
                // Only worth showing when there IS a map, because it decides
                // how much of that map's red channel to believe.
                ImGui::SliderFloat("Occlusion Strength", &material.occlusionStrength,
                                   0.0f, 1.0f, "%.2f");
                if (ImGui::IsItemHovered()) {
                    ImGui::SetTooltip(
                        "How much of the RED channel is really occlusion.\n"
                        "glTF leaves red undefined in a metallic-roughness image, so\n"
                        "the importer sets this to 0 unless an occlusion texture\n"
                        "vouched for it. Zero means the channel is ignored entirely.");
                }
                if (material.occlusionStrength <= 0.0f) {
                    ImGui::SameLine();
                    ImGui::TextDisabled("(red ignored)");
                }
            }

            // The fourth map. A path field and nothing else: what reads it is
            // MaterialComponent::sprite2D, which a game sets, and a field here
            // is what keeps a saved overlay from being invisible in the editor.
            char overlayBuffer[512] = {};
            const size_t overlayLen = std::min(material.overlayTexturePath.size(), sizeof(overlayBuffer) - 1);
            std::memcpy(overlayBuffer, material.overlayTexturePath.data(), overlayLen);
            if (ImGui::InputText("Overlay Map", overlayBuffer, sizeof(overlayBuffer))) {
                material.overlayTexturePath = overlayBuffer;
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Added after everything that multiplies the albedo, and not\n"
                                  "dimmed by the tint: a baked light. Read only by an unlit\n"
                                  "material drawn as a 2D sprite (sprite2D.enabled). A lit\n"
                                  "surface with an Emissive Map puts that in this slot.");
            }

            // The fifth, for the same reason: saved, so it must be seen.
            char glossBuffer[512] = {};
            const size_t glossLen = std::min(material.glossTexturePath.size(), sizeof(glossBuffer) - 1);
            std::memcpy(glossBuffer, material.glossTexturePath.data(), glossLen);
            if (ImGui::InputText("Gloss Map", glossBuffer, sizeof(glossBuffer))) {
                material.glossTexturePath = glossBuffer;
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("How much of a 2D light's specular highlight each texel\n"
                                  "takes. Read only by a 2D sprite whose specular strength\n"
                                  "is above zero (sprite2D.specularStrength).");
            }

            // Blended soils on a ground mesh (HK11): lit surfaces only. The five slots are then the block's, named as such here and not as the maps above.
            if (!material.unlit) {
                MaterialComponent::SoilBlend& soil = material.soilBlend;
                ImGui::Checkbox("Soil Blend", &soil.enabled);
                if (ImGui::IsItemHovered()) {
                    ImGui::SetTooltip("Four soils mixed by a weight map, for a ground with a UV across it. Needs a weight map.\n"
                                      "While on, the albedo, normal, ORM, overlay, gloss and emissive maps are not used, the\n"
                                      "UV transform is ignored and a cut-out does not apply. Not on a skinned mesh, a surface\n"
                                      "with a shader of its own, or a section of a mesh with several surfaces.");
                }
                if (soil.enabled) {
                    drawImagePathField("Weight Map", soil.weightMapPath);
                    if (ImGui::IsItemHovered()) {
                        ImGui::SetTooltip("Data, not colour: red is soil A's share, green B's, blue C's, alpha D's.\n"
                                          "A picture saved without alpha has soil D at full share everywhere.");
                    }
                    drawImagePathField("Soil A", soil.soilAPath);
                    drawImagePathField("Soil B", soil.soilBPath);
                    drawImagePathField("Soil C", soil.soilCPath);
                    drawImagePathField("Soil D", soil.soilDPath);
                    ImGui::DragFloat("Soil Scale", &soil.scale, 0.25f, 0.01f, 1000.0f, "%.2f");
                    if (ImGui::IsItemHovered()) {
                        ImGui::SetTooltip("How many times each soil repeats across the mesh's UV square.");
                    }
                }
            }

            // A game's own surface shader (HK9): a compiled fragment shader, typed or dropped from the content browser, and the
            // twelve numbers it is given. Applied on Enter or leaving the box, so no half-typed path is asked of the renderer.
            drawPathBox("Surface Shader", material.surfaceShaderPath);
            std::string droppedShader;
            if (acceptAssetDrop("SUPERSONIC_SHADER", droppedShader)) {
                material.surfaceShaderPath = droppedShader;
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("A fragment shader compiled with supersonic_add_surface_shader (.spv). It owns the\n"
                                  "whole pixel: the colours and factors above do not reach it, the Params below do.\n"
                                  "Empty, or a file that cannot be used, draws the surface as it is without one.");
            }
            if (!material.surfaceShaderPath.empty()) {
                ImGui::DragFloat4("Param 0", glm::value_ptr(material.surfaceParams[0]), 0.01f);
                ImGui::DragFloat4("Param 1", glm::value_ptr(material.surfaceParams[1]), 0.01f);
                ImGui::DragFloat4("Param 2", glm::value_ptr(material.surfaceParams[2]), 0.01f);
            }

            // The texture coordinate transform, applied to all three maps
            // above. Collapsed by default because the identity is what almost
            // every material wants and an always-open block of three more
            // controls buries the ones that matter.
            if (ImGui::TreeNode("UV Transform")) {
                ImGui::DragFloat2("UV Scale", &material.uvScale.x, 0.01f);
                if (ImGui::IsItemHovered()) {
                    ImGui::SetTooltip(
                        "How many times the texture repeats across the surface.\n"
                        "A sixteen-frame flipbook strip is (1/16, 1) here and an\n"
                        "offset of frame/16 below.");
                }

                float degrees = glm::degrees(material.uvRotation);
                if (ImGui::DragFloat("UV Rotation", &degrees, 0.5f, -360.0f, 360.0f, "%.1f deg")) {
                    material.uvRotation = glm::radians(degrees);
                }
                if (ImGui::IsItemHovered()) {
                    ImGui::SetTooltip("About the texture's TOP-LEFT corner, not its middle.\n"
                                      "Rotating about the centre is offset 0.5, rotate,\n"
                                      "offset -0.5 - written out rather than guessed at.");
                }

                ImGui::DragFloat2("UV Offset", &material.uvOffset.x, 0.005f);
                if (ImGui::IsItemHovered()) {
                    ImGui::SetTooltip("Slides the texture. Animate this from game code and\n"
                                      "the surface scrolls: rain, a conveyor, a waterfall.");
                }

                if (!material.HasUvTransform()) {
                    ImGui::TextDisabled("Identity - this material costs no transform slot.");
                }
                ImGui::TreePop();
            }
            }
        }
    }

    ImGui::Spacing();

    // 3. RigidBodyComponent
    if (registry.all_of<RigidBodyComponent>(entity)) {
        if (removableHeader<RigidBodyComponent>("RigidBody Physics", registry, entity)) {
            auto& rb = registry.get<RigidBodyComponent>(entity);

            ImGui::Checkbox("Use Gravity", &rb.useGravity);

            ImGui::SliderFloat("Restitution", &rb.restitution, 0.0f, 0.99f);
            ImGui::SliderFloat("Friction", &rb.friction, 0.0f, 2.0f);
            ImGui::TextDisabled("Bounce takes the livelier surface; grip is the "
                                "geometric mean, so ice stays slippery.");

            ImGui::DragFloat("Linear Damping", &rb.linearDamping, 0.01f, 0.0f, 1.0f);
            Theme::DrawVec3Control("Angular Velocity", rb.angularVelocity, 0.0f);
            ImGui::DragFloat("Angular Damping", &rb.angularDamping, 0.01f, 0.0f, 1.0f);
            ImGui::Checkbox("Freeze Rotation", &rb.freezeRotation);
            ImGui::TextDisabled("Frozen bodies are pushed around but never tip over.");
            ImGui::TextUnformatted("Lock Position");
            ImGui::SameLine();
            ImGui::Checkbox("X##LockPositionX", &rb.lockPosition.x);
            ImGui::SameLine();
            ImGui::Checkbox("Y##LockPositionY", &rb.lockPosition.y);
            ImGui::SameLine();
            ImGui::Checkbox("Z##LockPositionZ", &rb.lockPosition.z);
            ImGui::TextUnformatted("Lock Rotation");
            ImGui::SameLine();
            ImGui::Checkbox("X##LockRotationX", &rb.lockRotation.x);
            ImGui::SameLine();
            ImGui::Checkbox("Y##LockRotationY", &rb.lockRotation.y);
            ImGui::SameLine();
            ImGui::Checkbox("Z##LockRotationZ", &rb.lockRotation.z);
            ImGui::TextDisabled("World axes. A 2D game locks position Z and rotation X and Y.");
            ImGui::Checkbox("Is Kinematic", &rb.isKinematic);

            ImGui::Checkbox("Allow Sleep", &rb.allowSleep);
            if (rb.isSleeping) {
                ImGui::SameLine();
                ImGui::TextDisabled("(asleep)");
            }
            ImGui::TextDisabled("A settled body stops being simulated until "
                                "something touches or moves it.");
            ImGui::Checkbox("Integrate After Solve", &rb.integrateAfterSolve);
            ImGui::TextDisabled("Box2D's order for this body: it is moved by what its "
                                "contacts leave it, not before them. Ignored under the "
                                "world ground plane.");
            ImGui::DragFloat("Mass", &rb.mass, 0.1f, 0.01f, 1000.0f);
            Theme::DrawVec3Control("Velocity", rb.velocity, 0.0f);

            // S2: this body's own gravity and its speed limits. Left at 1, 0 and 0 they are not in the scene file and not in the hash.
            ImGui::DragFloat("Gravity Scale", &rb.gravityScale, 0.05f, -10.0f, 10.0f);
            ImGui::TextDisabled("Times the scene's gravity for this body: 0 hovers, negative rises, 3 falls fast.");
            ImGui::DragFloat("Max Linear Speed", &rb.maxLinearSpeed, 0.1f, 0.0f, 1000.0f);
            ImGui::DragFloat("Max Fall Speed", &rb.maxFallSpeed, 0.1f, 0.0f, 1000.0f);
            rb.maxLinearSpeed = std::max(rb.maxLinearSpeed, 0.0f);
            rb.maxFallSpeed = std::max(rb.maxFallSpeed, 0.0f);
            ImGui::TextDisabled("Metres per second, 0 = no limit. The fall limit is along the scene's gravity.");
            // The preset a side-on 2D game wants: no motion along z, turning about z only (Magic Portals' plane lock).
            if (ImGui::Button("Planar 2D")) RigidBodyComponent::LockToPlane(rb);
            ImGui::SameLine();
            ImGui::TextDisabled("lock position Z, rotation X and Y");
        }
    }

    // 3c. CharacterControllerComponent (S2): the kinematic controller, moved by code once a tick.
    if (registry.all_of<CharacterControllerComponent>(entity)) {
        if (removableHeader<CharacterControllerComponent>("Character Controller", registry, entity)) {
            auto& cc = registry.get<CharacterControllerComponent>(entity);
            Theme::DrawVec3Control("Up", cc.up, 0.0f);
            ImGui::SliderFloat("Max Slope (degrees)", &cc.maxSlopeDegrees, 0.0f, 89.0f);
            ImGui::TextDisabled("A surface flatter than this is a floor. 46, not 45: a 45 degree tile must be walkable.");
            ImGui::DragFloat("Step Height", &cc.stepHeight, 0.01f, 0.0f, 2.0f);
            ImGui::DragFloat("Skin Width", &cc.skinWidth, 0.001f, 0.001f, 0.5f);
            ImGui::DragFloat("Snap Distance", &cc.snapDistance, 0.01f, 0.0f, 2.0f);
            ImGui::SliderInt("Max Slides", &cc.maxSlides, 1, 16);
            ImGui::Checkbox("Stop On Slope", &cc.stopOnSlope);
            ImGui::Checkbox("Constant Speed On Slope", &cc.constantSpeedOnSlope);
            ImGui::Checkbox("Inherit Platform Velocity", &cc.inheritPlatformVelocity);
            ImGui::DragFloat("Push Impulse", &cc.pushImpulse, 0.1f, 0.0f, 1000.0f);
            ImGui::TextDisabled("Kilograms of shove on a dynamic body it walks into; 0 = crates are walls.");
            if (!registry.all_of<RigidBodyComponent>(entity) || !registry.get<RigidBodyComponent>(entity).isKinematic) {
                ImGui::TextColored(ImVec4(1.0f, 0.7f, 0.2f, 1.0f), "Needs a kinematic RigidBody and a capsule, box or sphere collider.");
            }
            const auto& state = cc.state;
            ImGui::TextDisabled("%s%s%s  ticks since grounded: %u", state.grounded ? "grounded " : "airborne ", state.onWall ? "wall " : "", state.onCeiling ? "ceiling" : "",
                                static_cast<unsigned>(state.ticksSinceGrounded));
        }
    }

    // 3b. PhysicsMaterialComponent - the surface of a collider with no rigid body, and which surface any collider is (HP14).
    if (registry.all_of<PhysicsMaterialComponent>(entity)) {
        if (removableHeader<PhysicsMaterialComponent>("Physics Material", registry, entity)) {
            auto& surface = registry.get<PhysicsMaterialComponent>(entity);
            ImGui::SliderFloat("Restitution##Surface", &surface.restitution, 0.0f, 0.99f);
            ImGui::SliderFloat("Friction##Surface", &surface.friction, 0.0f, 2.0f);
            if (registry.all_of<RigidBodyComponent>(entity)) {
                ImGui::TextDisabled("Restitution and friction are ignored: this entity's RigidBody carries its own. The surface still applies.");
            } else {
                ImGui::TextDisabled("The surface this collider presents to whatever lands on it.");
            }
            SurfaceInspector::DrawChoice(registry, surface);
            SurfaceInspector::DrawTable(registry);
        }
    }

    ImGui::Spacing();

    // 4. BoxColliderComponent
    if (registry.all_of<BoxColliderComponent>(entity)) {
        if (removableHeader<BoxColliderComponent>("Box Collider", registry, entity)) {
            auto& box = registry.get<BoxColliderComponent>(entity);

            drawColliderNote(registry, entity, ColliderEdit::Kind::Box);
            Theme::DrawVec3Control("Size", box.size, 1.0f);
            Theme::DrawVec3Control("Center", box.center, 0.0f);
            ImGui::Checkbox("Is Trigger", &box.isTrigger);
            drawColliderButtons(registry, entity, ColliderEdit::Kind::Box, "##box");
            drawCollisionLayers(registry, box.layer, box.collidesWith);
        }
    }

    ImGui::Spacing();

    // 4b. SphereColliderComponent
    //
    // The component, its narrowphase and its serialization all existed; there
    // was simply no way to see or add one from the editor.
    if (registry.all_of<SphereColliderComponent>(entity)) {
        if (removableHeader<SphereColliderComponent>("Sphere Collider", registry, entity)) {
            auto& sphere = registry.get<SphereColliderComponent>(entity);
            drawColliderNote(registry, entity, ColliderEdit::Kind::Sphere);
            ImGui::DragFloat("Radius", &sphere.radius, 0.01f, 0.01f, 100.0f);
            Theme::DrawVec3Control("Center##sphere", sphere.center, 0.0f);
            ImGui::Checkbox("Is Trigger##sphere", &sphere.isTrigger);
            drawColliderButtons(registry, entity, ColliderEdit::Kind::Sphere, "##sphere");
            drawCollisionLayers(registry, sphere.layer, sphere.collidesWith);
        }
    }

    ImGui::Spacing();

    // 4c. CapsuleColliderComponent
    if (registry.all_of<CapsuleColliderComponent>(entity)) {
        if (removableHeader<CapsuleColliderComponent>("Capsule Collider", registry, entity)) {
            auto& capsule = registry.get<CapsuleColliderComponent>(entity);
            drawColliderNote(registry, entity, ColliderEdit::Kind::Capsule);
            ImGui::DragFloat("Radius##capsule", &capsule.radius, 0.01f, 0.01f, 100.0f);
            ImGui::DragFloat("Height##capsule", &capsule.height, 0.01f, 0.01f, 100.0f);
            // Total, caps included, because that is the number an author
            // measures against a doorway. Said here because the alternative
            // convention - the straight section only - is just as common and
            // there is no way to tell them apart from the value.
            ImGui::TextDisabled("Height is the TOTAL, caps included. Below twice "
                                "the radius it is simply a sphere.");
            Theme::DrawVec3Control("Center##capsule", capsule.center, 0.0f);
            ImGui::Checkbox("Is Trigger##capsule", &capsule.isTrigger);
            drawColliderButtons(registry, entity, ColliderEdit::Kind::Capsule, "##capsule");
            drawCollisionLayers(registry, capsule.layer, capsule.collidesWith);
        }
    }

    ImGui::Spacing();

    // 4c-ii. ConvexHullColliderComponent
    if (registry.all_of<ConvexHullColliderComponent>(entity)) {
        if (removableHeader<ConvexHullColliderComponent>("Convex Hull Collider", registry, entity)) {
            auto& hull = registry.get<ConvexHullColliderComponent>(entity);
            drawColliderNote(registry, entity, ColliderEdit::Kind::Hull);

            const bool followsMesh = hull.sourcePath.empty() && hull.sourcePrimitive.empty();
            if (followsMesh) {
                const auto* mesh = registry.try_get<MeshComponent>(entity);
                ImGui::TextDisabled("Source: this entity's mesh (%s)",
                                    mesh ? (mesh->filePath.empty() ? mesh->primitiveType.c_str()
                                                                   : mesh->filePath.c_str())
                                         : "none");
                ImGui::TextDisabled("The collider is the shape you can see, and follows it.");
                if (!mesh) {
                    ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.2f, 1.0f),
                                       "No mesh on this entity, so there is nothing to be "
                                       "the hull of.");
                }
            } else {
                ImGui::TextDisabled("Source: %s", hull.sourcePath.empty()
                                                      ? hull.sourcePrimitive.c_str()
                                                      : hull.sourcePath.c_str());
                if (ImGui::Button("Follow the mesh##hull")) {
                    hull.sourcePath.clear();
                    hull.sourcePrimitive.clear();
                }
            }

            std::string dropped;
            if (acceptAssetDrop("SUPERSONIC_MODEL", dropped)) {
                hull.sourcePath = dropped;
                hull.sourcePrimitive.clear();
            }
            ImGui::TextDisabled("Drop a model here to use a simpler shape than the mesh.");

            if (const ConvexDecomposition* built =
                    ConvexHullCache::For(registry).Get(registry, entity, hull)) {
                size_t vertices = 0;
                size_t faces = 0;
                float residual = 0.0f;
                for (const ConvexHull& piece : built->pieces()) {
                    vertices += piece.vertices().size();
                    faces += piece.faces().size();
                    residual += piece.residual();
                }
                ImGui::Text("%zu piece(s), %zu vertices, %zu faces", built->pieces().size(),
                            vertices, faces);

                // The number worth reading: how much SOLID the collider has
                // that the mesh does not. It is what an object will catch on
                // that the model would have let through, and it is zero for a
                // shape that was already convex.
                if (built->meshVolume() > 0.0f) {
                    const float fraction = built->invented() / built->meshVolume();
                    ImGui::TextDisabled("Invents %.3f units of solid (%.1f%% of the mesh).",
                                        static_cast<double>(built->invented()),
                                        static_cast<double>(fraction * 100.0f));
                }
                if (residual > 0.0f) {
                    ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.2f, 1.0f),
                                       "%.3f units of the mesh sit outside the hull "
                                       "(the vertex cap bit).",
                                       static_cast<double>(residual));
                }
            } else {
                ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.3f, 1.0f),
                                   "This source is not a solid, so the collider does nothing. "
                                   "A hull needs four points that are not all in one plane.");
            }

            ImGui::TextDisabled("A hull is CONVEX: a doughnut collides as a disc.");
            ImGui::Checkbox("Is Trigger##hull", &hull.isTrigger);
            drawCollisionLayers(registry, hull.layer, hull.collidesWith);
        }
    }

    ImGui::Spacing();

    // 4c-iv. CompoundColliderComponent (HP12): several shapes on one body.
    if (registry.all_of<CompoundColliderComponent>(entity)) {
        if (removableHeader<CompoundColliderComponent>("Compound Collider", registry, entity)) {
            auto& compound = registry.get<CompoundColliderComponent>(entity);
            drawColliderNote(registry, entity, ColliderEdit::Kind::Compound);
            if (registry.all_of<TilemapColliderComponent>(entity)) {
                ImGui::TextColored(Brand::Warn, "Not used: a Tilemap Collider on this entity wins.");
            }
            int remove = -1;
            for (std::size_t i = 0; i < CompoundCollider::Count(compound); ++i) {
                ImGui::PushID(static_cast<int>(i));
                ColliderPart& part = compound.parts[i];
                const char* shapes[] = {"Box", "Sphere", "Capsule"};
                if (ImGui::TreeNode("Part##compound", "Part %zu: %s", i, shapes[static_cast<uint32_t>(part.shape) % 3u])) {
                    int shape = static_cast<int>(part.shape);
                    if (ImGui::Combo("Shape", &shape, shapes, 3)) part.shape = static_cast<ColliderPart::Shape>(shape);
                    Theme::DrawVec3Control("Center##part", part.center, 0.0f);
                    // Written back only when edited, for the reason the Transform's rotation is.
                    glm::vec3 degrees = glm::degrees(part.rotation);
                    if (ImGui::DragFloat3("Rotation", &degrees.x, 1.0f)) part.rotation = glm::radians(degrees);
                    if (part.shape == ColliderPart::Shape::Box) {
                        Theme::DrawVec3Control("Size##part", part.size, 1.0f);
                    } else {
                        ImGui::DragFloat("Radius", &part.radius, 0.01f, 0.01f, 100.0f);
                        if (part.shape == ColliderPart::Shape::Capsule) ImGui::DragFloat("Height", &part.height, 0.01f, 0.01f, 100.0f);
                    }
                    ImGui::Checkbox("Is Trigger", &part.isTrigger);
                    drawCollisionLayers(registry, part.layer, part.collidesWith);
                    PhysicsMaterialComponent chosen;
                    chosen.surface = part.surface;
                    if (SurfaceInspector::DrawChoice(registry, chosen)) part.surface = chosen.surface;
                    if (ImGui::SmallButton("Remove part")) remove = static_cast<int>(i);
                    ImGui::TreePop();
                }
                ImGui::PopID();
            }
            if (remove >= 0) compound.parts.erase(compound.parts.begin() + remove);
            ImGui::BeginDisabled(compound.parts.size() >= CompoundCollider::kMaxParts);
            if (ImGui::Button("Add Part##compound")) {
                // A copy of the last part, one unit along X so that it is seen.
                ColliderPart added = compound.parts.empty() ? ColliderPart{} : compound.parts.back();
                if (!compound.parts.empty()) added.center.x += 1.0f;
                compound.parts.push_back(added);
            }
            ImGui::EndDisabled();
            if (compound.parts.size() > CompoundCollider::kMaxParts) ImGui::TextDisabled("%zu parts; only the first %zu are used.", compound.parts.size(), CompoundCollider::kMaxParts);
            ImGui::TextDisabled("One body: its mass is split by the parts' volumes, and the parts never collide with each other.");
        }
    }

    ImGui::Spacing();

    // 4c-iii. MeshColliderComponent (HP11): the triangles of a mesh, as level geometry.
    if (registry.all_of<MeshColliderComponent>(entity)) {
        if (removableHeader<MeshColliderComponent>("Mesh Collider", registry, entity)) {
            auto& collider = registry.get<MeshColliderComponent>(entity);
            drawColliderNote(registry, entity, ColliderEdit::Kind::Mesh);

            if (collider.sourcePath.empty() && collider.sourcePrimitive.empty()) {
                const auto* mesh = registry.try_get<MeshComponent>(entity);
                ImGui::TextDisabled("Source: this entity's mesh (%s)",
                                    mesh ? (mesh->filePath.empty() ? mesh->primitiveType.c_str() : mesh->filePath.c_str()) : "none");
                if (!mesh) {
                    ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.2f, 1.0f), "No mesh on this entity, so there are no triangles to collide with.");
                }
            } else {
                ImGui::TextDisabled("Source: %s", collider.sourcePath.empty() ? collider.sourcePrimitive.c_str() : collider.sourcePath.c_str());
                if (ImGui::Button("Follow the mesh##meshcollider")) {
                    collider.sourcePath.clear();
                    collider.sourcePrimitive.clear();
                }
            }

            std::string dropped;
            if (acceptAssetDrop("SUPERSONIC_MODEL", dropped)) {
                collider.sourcePath = dropped;
                collider.sourcePrimitive.clear();
            }
            ImGui::TextDisabled("Drop a model here to collide with another mesh than the one seen.");

            if (const TriangleMesh* built = MeshColliderCache::For(registry).Get(registry, entity, collider)) {
                uint32_t leaves = 0;
                for (const TriangleMesh::Node& node : built->nodes()) leaves += node.count > 0 ? 1u : 0u;
                ImGui::Text("%zu triangles, %zu vertices, %u tree leaves", built->triangles().size(), built->vertices().size(), leaves);
            } else {
                ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.3f, 1.0f), "This source has no triangles the collider can use, so it does nothing.");
            }

            if (registry.all_of<RigidBodyComponent>(entity)) {
                ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.2f, 1.0f), "A mesh is static level geometry: a Rigid Body moves the entity but the mesh gives nothing a velocity.");
            }
            // HP14: a surface for each material the asset names, which the queries report for its triangles.
            const TriangleMesh* named = MeshColliderCache::For(registry).Get(registry, entity, collider);
            const bool hasNames = named != nullptr && !named->materials().empty();
            if (hasNames || !collider.surfaces.empty()) {
                ImGui::TextUnformatted("Surfaces by material");
                std::size_t removed = collider.surfaces.size();
                for (std::size_t i = 0; i < collider.surfaces.size(); ++i) {
                    ImGui::PushID(static_cast<int>(i));
                    ImGui::BulletText("%s", collider.surfaces[i].name.c_str());
                    ImGui::SameLine();
                    if (ImGui::SmallButton("x")) removed = i;
                    PhysicsMaterialComponent chosen;
                    chosen.surface = collider.surfaces[i].surface;
                    if (SurfaceInspector::DrawChoice(registry, chosen)) collider.surfaces[i].surface = chosen.surface;
                    ImGui::PopID();
                }
                if (removed < collider.surfaces.size()) collider.surfaces.erase(collider.surfaces.begin() + static_cast<std::ptrdiff_t>(removed));
                if (hasNames && ImGui::Button("Add the asset's materials##meshcollider")) {
                    for (const std::string& name : named->materials()) {
                        if (name.empty() || std::any_of(collider.surfaces.begin(), collider.surfaces.end(), [&](const MeshSurface& entry) { return entry.name == name; })) continue;
                        collider.surfaces.push_back({name, PhysicsSystem::SurfaceOf(registry, entity)});
                    }
                }
            }
            ImGui::Checkbox("Double Sided##meshcollider", &collider.doubleSided);
            ImGui::Checkbox("Is Trigger##meshcollider", &collider.isTrigger);
            drawCollisionLayers(registry, collider.layer, collider.collidesWith);
        }
    }

    ImGui::Spacing();

    // 4d. HeightfieldColliderComponent
    if (registry.all_of<HeightfieldColliderComponent>(entity)) {
        if (removableHeader<HeightfieldColliderComponent>("Heightfield Collider", registry, entity)) {
            auto& terrain = registry.get<HeightfieldColliderComponent>(entity);
            drawColliderNote(registry, entity, ColliderEdit::Kind::Heightfield);

            // S25: where the heights come from. Empty is the procedural terrain, as it always was; a .png (16-bit or 8-bit grayscale) or a raw .r16 / .raw file
            // is read once by the heightfield cache, which the solver and the "Heightmap" mesh both ask, so what is drawn and what is stood on are one grid.
            // Dragging a file on the row takes it (the content browser tiles of a PNG carry SUPERSONIC_TEXTURE, of a raw file SUPERSONIC_HEIGHTMAP); a raw file's
            // size is inferred HERE, from its length, and written into Width and Depth, because the runtime never guesses.
            drawPathBox("Source##heightfield", terrain.sourcePath);
            {
                std::string dropped;
                std::string note;
                if (ImGui::BeginDragDropTarget()) {
                    for (const char* payloadType : { "SUPERSONIC_HEIGHTMAP", "SUPERSONIC_TEXTURE" }) {
                        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(payloadType)) {
                            dropped.assign(static_cast<const char*>(payload->Data));
                            break;
                        }
                    }
                    ImGui::EndDragDropTarget();
                }
                if (!dropped.empty()) {
                    std::error_code sizeError;
                    const uintmax_t bytes = std::filesystem::file_size(dropped, sizeError);
                    const auto adoption = HeightmapTerrainSystem::AdoptSource(terrain, dropped, sizeError ? 0 : static_cast<uint64_t>(bytes));
                    m_heightmapNote = adoption.note;
                }
            }
            if (terrain.sourcePath.empty()) {
                ImGui::TextDisabled("Source: <procedural>   (drop a .png, .r16 or .raw heightmap here)");
            } else {
                if (ImGui::SmallButton("Clear Source##heightfield")) {
                    terrain.sourcePath.clear();
                    m_heightmapNote.clear();
                }
            }
            if (!m_heightmapNote.empty()) textDisabledWrapped(m_heightmapNote);

            const bool fromFile = !terrain.sourcePath.empty();
            const bool isPng = fromFile && Heightmap::FormatOfPath(terrain.sourcePath) == Heightmap::Format::Png;
            if (fromFile) {
                const auto summary = HeightmapTerrainSystem::Summarize(registry, terrain);
                if (summary.state == HeightmapTerrainSystem::SourceSummary::State::Failed) {
                    ImGui::PushTextWrapPos(0.0f);
                    ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.3f, 1.0f), "%s", summary.text().c_str());
                    ImGui::PopTextWrapPos();
                } else {
                    textDisabledWrapped("Decoded: " + summary.text());
                }

                // A raw file whose length is the square of something is offered at that size, when the numbers say another one. Read at most twice a second:
                // the length is a stat of the file and an inspector redraws every frame.
                if (!isPng && Heightmap::FormatOfPath(terrain.sourcePath) == Heightmap::Format::Raw16) {
                    if (m_heightmapSizedPath != terrain.sourcePath || ImGui::GetFrameCount() - m_heightmapSizedFrame > 30) {
                        std::error_code sizeError;
                        const uintmax_t bytes = std::filesystem::file_size(terrain.sourcePath, sizeError);
                        m_heightmapSizedBytes = sizeError ? 0 : static_cast<uint64_t>(bytes);
                        m_heightmapSizedPath = terrain.sourcePath;
                        m_heightmapSizedFrame = ImGui::GetFrameCount();
                    }
                    const uint32_t side = Heightmap::InferSquareSide(m_heightmapSizedBytes);
                    if (side != 0 && (terrain.width != side || terrain.depth != side)) {
                        const std::string label = "Use " + std::to_string(side) + " x " + std::to_string(side) + " (the file's length)##heightfield";
                        if (ImGui::Button(label.c_str())) {
                            terrain.width = side;
                            terrain.depth = side;
                        }
                    }
                }
            }

            // A PNG says its own size; a raw file is read at these, and the procedural field is built from them.
            ImGui::BeginDisabled(isPng);
            int width = static_cast<int>(terrain.width);
            int depth = static_cast<int>(terrain.depth);
            const int sideMax = fromFile ? static_cast<int>(TerrainGenerator::kMaxHeightfieldSide) : 1024;
            if (ImGui::DragInt("Width##heightfield", &width, 1.0f, 2, sideMax)) {
                terrain.width = static_cast<uint32_t>(std::max(width, 2));
            }
            if (ImGui::DragInt("Depth##heightfield", &depth, 1.0f, 2, sideMax)) {
                terrain.depth = static_cast<uint32_t>(std::max(depth, 2));
            }
            ImGui::EndDisabled();
            if (isPng) textDisabledWrapped("Width and Depth are the file's own for a PNG.");
            ImGui::DragFloat("Height Scale##heightfield", &terrain.heightScale, 0.01f, 0.0f, fromFile ? 1000.0f : 50.0f);
            if (fromFile) textDisabledWrapped("Height Scale is what white is: the file's highest sample is exactly this tall, before the entity's scale.");
            ImGui::DragFloat("Thickness##heightfield", &terrain.thickness, 0.05f, 0.0f, 200.0f);

            if (!fromFile) {
                // Said here because nothing at runtime can say it: a collider built
                // from different numbers than the mesh is a surface somewhere the
                // terrain is not, and it looks exactly like a solver bug.
                ImGui::TextDisabled("Must match the Terrain mesh: %u x %u at %.2f.",
                                    TerrainGenerator::kPrimitiveWidth,
                                    TerrainGenerator::kPrimitiveDepth,
                                    static_cast<double>(TerrainGenerator::kPrimitiveHeightScale));
                const bool matches = terrain.width == TerrainGenerator::kPrimitiveWidth &&
                                     terrain.depth == TerrainGenerator::kPrimitiveDepth &&
                                     terrain.heightScale == TerrainGenerator::kPrimitiveHeightScale;
                if (!matches) {
                    ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.2f, 1.0f),
                                       "This does not match the Terrain primitive.");
                    if (ImGui::Button("Match the mesh##heightfield")) {
                        terrain.width = TerrainGenerator::kPrimitiveWidth;
                        terrain.depth = TerrainGenerator::kPrimitiveDepth;
                        terrain.heightScale = TerrainGenerator::kPrimitiveHeightScale;
                    }
                }
            }

            // What draws the surface: the Heightmap primitive reads this collider, whichever way it is made. Any other mesh on the entity is another surface than the
            // one bodies rest on, which is the Terrain mesh's note above and is said here for a file as well.
            const auto* meshOnEntity = registry.try_get<MeshComponent>(entity);
            if (meshOnEntity != nullptr && !HeightmapTerrainSystem::Owns(meshOnEntity) && fromFile) {
                ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.2f, 1.0f), "The mesh on this entity does not draw this file.");
                if (ImGui::Button("Draw the file (Primitive: Heightmap)##heightfield")) {
                    auto& meshToChange = registry.get<MeshComponent>(entity);
                    meshToChange.primitiveType = HeightmapTerrainSystem::kPrimitive;
                    meshToChange.filePath.clear();
                }
            }

            // The solver reads the LARGEST axis of the entity's scale and the mesh draws all three: the same sentence the log says once.
            if (const auto* transform = registry.try_get<TransformComponent>(entity)) {
                const std::string warning = HeightmapTerrainSystem::NonUniformScaleWarning(transform->scale);
                if (!warning.empty()) {
                    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.6f, 0.2f, 1.0f));
                    ImGui::TextWrapped("%s", warning.c_str());
                    ImGui::PopStyleColor();
                }
            }

            ImGui::TextDisabled("Thickness is how far the solid reaches BELOW the "
                                "surface, which is how a buried body gets out.");
            ImGui::Checkbox("Is Trigger##heightfield", &terrain.isTrigger);
            drawCollisionLayers(registry, terrain.layer, terrain.collidesWith);
        }
    }

    ImGui::Spacing();

    // 4e. JointComponent
    if (registry.all_of<JointComponent>(entity)) {
        if (removableHeader<JointComponent>("Joint", registry, entity)) {
            auto& joint = registry.get<JointComponent>(entity);

            static const char* kTypes[] = { "Point", "Distance", "Hinge", "Weld", "Cone Twist" };
            int type = static_cast<int>(joint.type);
            if (ImGui::Combo("Type##joint", &type, kTypes, IM_ARRAYSIZE(kTypes))) {
                joint.type = static_cast<JointComponent::Type>(
                    std::clamp(type, 0, IM_ARRAYSIZE(kTypes) - 1));
            }

            ImGui::Checkbox("Enabled##joint", &joint.enabled);

            // The other end, chosen from what is in the scene. Typed in, an
            // entity handle is a number with a version in it and nothing an
            // author could reasonably guess.
            const bool toWorld = joint.connectedBody == entt::null ||
                                 !registry.valid(joint.connectedBody);
            std::string current = toWorld ? "<world>" : "<unnamed>";
            if (!toWorld) {
                if (const auto* tag = registry.try_get<TagComponent>(joint.connectedBody)) {
                    current = tag->tag;
                }
            }
            if (ImGui::BeginCombo("Connected##joint", current.c_str())) {
                if (ImGui::Selectable("<world>", toWorld)) joint.connectedBody = entt::null;
                for (auto other : registry.view<TransformComponent>()) {
                    // Itself is not an option: a joint to itself has no two
                    // bodies to hold apart and the solver skips it.
                    if (other == entity) continue;
                    const auto* tag = registry.try_get<TagComponent>(other);
                    const std::string label =
                        (tag ? tag->tag : std::string("Entity")) + "##joint" +
                        std::to_string(static_cast<uint32_t>(other));
                    if (ImGui::Selectable(label.c_str(), other == joint.connectedBody)) {
                        joint.connectedBody = other;
                    }
                }
                ImGui::EndCombo();
            }

            Theme::DrawVec3Control("Anchor##joint", joint.anchor, 0.0f);
            Theme::DrawVec3Control(toWorld ? "World Point##joint" : "Other Anchor##joint",
                                   joint.connectedAnchor, 0.0f);
            ImGui::TextDisabled(toWorld
                ? "With no connected body the second anchor is a point in the WORLD."
                : "Both anchors are local to their own entity.");

            if (joint.type == JointComponent::Type::Distance) {
                ImGui::DragFloat("Distance##joint", &joint.distance, 0.01f, 0.0f, 1000.0f);
                if (ImGui::Button("Set from current##joint")) {
                    const auto* here = registry.try_get<TransformComponent>(entity);
                    glm::vec3 target = joint.connectedAnchor;
                    if (!toWorld) {
                        if (const auto* there =
                                registry.try_get<TransformComponent>(joint.connectedBody)) {
                            target = there->position + joint.connectedAnchor;
                        }
                    }
                    if (here) joint.distance = glm::length(target - (here->position + joint.anchor));
                }
                ImGui::Checkbox("Rope##joint", &joint.rope);
                ImGui::TextDisabled("A rope resists stretching only, so a chain can fold.");
            }

            if (joint.type == JointComponent::Type::Hinge) {
                Theme::DrawVec3Control("Axis##joint", joint.axis, 0.0f);
                Theme::DrawVec3Control("Other Axis##joint", joint.connectedAxis, 0.0f);
                ImGui::TextDisabled("The same axis seen from each end. Two bodies that "
                                    "start aligned want the same numbers in both.");

                // The LIVE angle, which is the only way limits can sensibly be
                // authored: zero is where the two ends' reference directions
                // coincide, and that is an arbitrary configuration rather than
                // one anybody could predict. Read the number, then set the
                // stops around it.
                const float live = hingeAngleOf(registry, entity, joint);
                ImGui::Text("Current angle: %.1f deg", static_cast<double>(glm::degrees(live)));

                ImGui::Checkbox("Limit##joint", &joint.useLimit);
                if (joint.useLimit) {
                    float minDegrees = glm::degrees(joint.minAngle);
                    float maxDegrees = glm::degrees(joint.maxAngle);
                    if (ImGui::DragFloat("Min##jointlimit", &minDegrees, 1.0f, -180.0f, 180.0f)) {
                        joint.minAngle = glm::radians(minDegrees);
                    }
                    if (ImGui::DragFloat("Max##jointlimit", &maxDegrees, 1.0f, -180.0f, 180.0f)) {
                        joint.maxAngle = glm::radians(maxDegrees);
                    }
                    if (ImGui::Button("Stops around current##joint")) {
                        joint.minAngle = live - glm::radians(45.0f);
                        joint.maxAngle = live + glm::radians(45.0f);
                    }
                }

                ImGui::Checkbox("Spring##joint", &joint.useSpring);
                if (joint.useSpring) {
                    ImGui::DragFloat("Frequency (Hz)##joint", &joint.springFrequency, 0.05f,
                                     0.0f, 30.0f);
                    ImGui::DragFloat("Damping Ratio##joint", &joint.springDamping, 0.01f,
                                     0.0f, 4.0f);
                    ImGui::DragFloat("Rest Angle##joint", &joint.springRestAngle, 0.01f,
                                     -3.14159f, 3.14159f);
                    ImGui::TextDisabled("1.0 damping returns to rest as fast as it can "
                                        "without going past. Below 1 it oscillates.");
                    ImGui::TextDisabled("A frequency and a ratio rather than a stiffness, "
                                        "so the same pair suits a light door and a heavy one.");
                }

                ImGui::Checkbox("Motor##joint", &joint.useMotor);
                if (joint.useMotor) {
                    ImGui::DragFloat("Speed (rad/s)##joint", &joint.motorSpeed, 0.05f,
                                     -50.0f, 50.0f);
                    ImGui::DragFloat("Max Torque##joint", &joint.maxMotorTorque, 0.1f,
                                     0.0f, 10000.0f);
                    ImGui::TextDisabled("Without a torque cap a motor is infinitely strong "
                                        "and drives whatever is in the way through a wall.");
                }
            }

            if (joint.type == JointComponent::Type::ConeTwist) {
                Theme::DrawVec3Control("Bone Axis##joint", joint.axis, 0.0f);
                Theme::DrawVec3Control("Cone Axis##joint", joint.connectedAxis, 0.0f);
                ImGui::TextDisabled("The bone's direction, and the middle of the cone it must stay in, seen from each end.");
                ImGui::Checkbox("Limit##cone", &joint.useLimit);
                if (joint.useLimit) {
                    float swing = glm::degrees(joint.swingLimit);
                    if (ImGui::DragFloat("Swing Limit##cone", &swing, 1.0f, 0.0f, 180.0f)) joint.swingLimit = glm::radians(swing);
                    float minDegrees = glm::degrees(joint.minAngle);
                    float maxDegrees = glm::degrees(joint.maxAngle);
                    if (ImGui::DragFloat("Twist Min##cone", &minDegrees, 1.0f, -360.0f, 360.0f)) joint.minAngle = glm::radians(minDegrees);
                    if (ImGui::DragFloat("Twist Max##cone", &maxDegrees, 1.0f, -360.0f, 360.0f)) joint.maxAngle = glm::radians(maxDegrees);
                    ImGui::Checkbox("Soft##cone", &joint.useSpring);
                    if (joint.useSpring) {
                        ImGui::DragFloat("Frequency (Hz)##cone", &joint.springFrequency, 0.05f, 0.0f, 30.0f);
                        ImGui::DragFloat("Damping Ratio##cone", &joint.springDamping, 0.01f, 0.0f, 4.0f);
                    }
                }
            }

            ImGui::DragInt("Solve Order##joint", &joint.solveOrder, 0.1f, -100, 100);
            ImGui::TextDisabled("Lower solves first. A chain converges far faster "
                                "root to tip than tip to root.");

            ImGui::DragFloat("Break Force##joint", &joint.breakForce, 1.0f, 0.0f, 100000.0f);
            ImGui::DragFloat("Break Torque##joint", &joint.breakTorque, 1.0f, 0.0f, 100000.0f);
            ImGui::TextDisabled("Zero on either means it cannot be broken that way.");
            if (joint.broken) {
                ImGui::TextColored(ImVec4(1.0f, 0.4f, 0.3f, 1.0f), "This joint has let go.");
                ImGui::SameLine();
                if (ImGui::Button("Mend##joint")) joint.broken = false;
            }

            ImGui::SliderFloat("Stiffness##joint", &joint.stiffness, 0.0f, 1.0f);
            ImGui::TextDisabled("How much of the joint's error to take out per step. "
                                "Below about 0.3 it visibly sags.");
        }
    }

    ImGui::Spacing();

    // 5. AudioSourceComponent
    if (registry.all_of<AudioSourceComponent>(entity)) {
        if (removableHeader<AudioSourceComponent>("Audio Source", registry, entity)) {
            auto& audio = registry.get<AudioSourceComponent>(entity);

            ImGui::Checkbox("Playing", &audio.isPlaying);
            ImGui::Checkbox("Looping", &audio.loop);
            ImGui::SliderFloat("Volume", &audio.volume, 0.0f, 1.0f);
            ImGui::SliderFloat("Pitch", &audio.pitch, 0.5f, 2.0f);
            ImGui::DragFloat("Reference Distance", &audio.referenceDistance, 0.1f, 0.1f, 100.0f);
            ImGui::DragFloat("Max Distance", &audio.maxDistance, 0.5f, 1.0f, 500.0f);

            // S10. How the sound is heard from the listener: 1 is fully positional (the default), 0 is the same volume and
            // centred wherever the source is (music, a UI click).
            ImGui::SliderFloat("Spatial Blend", &audio.spatialBlend, 0.0f, 1.0f);
            static const char* const kRolloffNames[] = {"Inverse", "Linear", "Logarithmic", "None"};
            int rolloff = static_cast<int>(audio.rolloff);
            if (ImGui::Combo("Rolloff", &rolloff, kRolloffNames, 4)) audio.rolloff = static_cast<AudioRolloff>(rolloff);
            ImGui::DragFloat("Rolloff Factor", &audio.rolloffFactor, 0.05f, 0.0f, 10.0f);
            // HK18. The low-pass the sound has at Max Distance: it closes from open at Reference Distance to this, along the same range as
            // the volume, so a far fight sounds far and not only quiet. 0 is no filter.
            ImGui::DragFloat("Low Pass at Max (Hz)", &audio.lowPassAtMaxHz, 10.0f, 0.0f, 20000.0f, "%.0f");
            ImGui::TextDisabled("0 is off. 400 to 2000 Hz muffles; 20000 or more never filters.");
            // The group the sound is heard through (Master, Music, Sfx, Ui, Voice, Ambient, or one a game defined); a name that
            // is no group is Sfx.
            ImGui::InputText("Group", audio.group.data(), audio.group.capacity() + 1, ImGuiInputTextFlags_CallbackResize, &resizeLayerName,
                             &audio.group);
            int priority = audio.priority;
            if (ImGui::SliderInt("Priority", &priority, 0, 255)) audio.priority = static_cast<uint8_t>(priority);
            ImGui::TextDisabled("Decided when a sound starts: with 64 already playing, a new one replaces a lower priority one or is left out.");
            // S27. A sound cue: a .cue file naming several clips and how they vary. With one set the source starts the clip the
            // cue chooses each time, at the cue's volume and pitch, and the Clip below is not played.
            // Applied on Enter or when the box is left, not at every key (the box's own comment: drawPathBox): in Play every prefix of the path typed would be a cue the audio
            // system asks the library for, a "No cue file" line, a slot kept for the session and a path the asset watcher stats every frame.
            if (drawPathBox("Cue", audio.cue)) {
                audio.failedToLoad = false;
            }
            ImGui::TextDisabled("A .cue file (assets/audio/step.cue): a different clip, volume and pitch each time a sound starts. Empty plays the Clip.");
            if (audio.soundFile.empty()) {
                ImGui::TextDisabled("Clip: <none>   (drop a .wav here)");
            } else {
                ImGui::TextDisabled("Clip: %s", audio.soundFile.c_str());
            }
            std::string droppedClip;
            if (acceptAssetDrop("SUPERSONIC_AUDIO", droppedClip)) {
                audio.soundFile = droppedClip;
            }
            if (audio.failedToLoad) {
                ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.40f, 1.0f), audio.cue.empty() ? "Clip failed to load." : "Cue failed to load, or has nothing it can play.");
                if (ImGui::Button("Retry Load")) {
                    audio.failedToLoad = false;
                    // A cue that could not be read is remembered as such; this is the one that makes it be read again.
                    if (!audio.cue.empty()) {
                        if (SoundCueLibrary* library = SoundCueLibrary::Find(registry)) library->Forget(audio.cue);
                    }
                }
            }
        }
    }

    ImGui::Spacing();

    // 5b. AudioListenerComponent (S10): what the scene is heard from. The first primary one is the listener; with none, the
    // primary camera is.
    if (registry.all_of<AudioListenerComponent>(entity)) {
        if (removableHeader<AudioListenerComponent>("Audio Listener", registry, entity)) {
            auto& listener = registry.get<AudioListenerComponent>(entity);

            ImGui::Checkbox("Primary##listener", &listener.isPrimary);
            static const char* const kSpaceNames[] = {"3D", "Plane XY (2D, side view)", "Plane XZ (2D, top-down)"};
            int space = static_cast<int>(listener.space);
            if (ImGui::Combo("Space##listener", &space, kSpaceNames, 3)) listener.space = static_cast<ListenerSpace>(space);
            ImGui::TextDisabled("A plane space ignores depth: a camera in front of a sprite plane hears a sprite at its own x and y at full volume.");
        }
    }

    ImGui::Spacing();

    // 6. ScriptComponent
    if (registry.all_of<ScriptComponent>(entity)) {
        if (removableHeader<ScriptComponent>("Script Component", registry, entity)) {
            auto& script = registry.get<ScriptComponent>(entity);

            ImGui::Checkbox("Enabled", &script.isEnabled);

            // Populated from ScriptRegistry, so hot-reloaded plugin scripts show
            // up here without any editor change.
            const std::vector<std::string> names = ScriptRegistry::Get().Names();
            int current = -1;
            for (size_t i = 0; i < names.size(); ++i) {
                if (names[i] == script.scriptName) { current = static_cast<int>(i); break; }
            }

            if (ImGui::BeginCombo("Script", script.scriptName.c_str())) {
                for (size_t i = 0; i < names.size(); ++i) {
                    const bool selected = (current == static_cast<int>(i));
                    if (ImGui::Selectable(names[i].c_str(), selected)) {
                        script.scriptName = names[i];
                        script.elapsed = 0.0f;
                        script.baselineCaptured = false;
                        script.warnedMissing = false;
                    }
                    if (selected) ImGui::SetItemDefaultFocus();
                }
                // LightFlicker is native because it needs LightComponent, which
                // the flat script ABI does not carry.
                if (ImGui::Selectable("LightFlickerScript", script.scriptName == "LightFlickerScript")) {
                    script.scriptName = "LightFlickerScript";
                    script.elapsed = 0.0f;
                    script.baselineCaptured = false;
                }
                ImGui::EndCombo();
            }

            if (current < 0 && script.scriptName != "LightFlickerScript") {
                ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.40f, 1.0f), "Not registered.");
            }

            ImGui::Separator();
            ImGui::TextDisabled("Parameters");

            // Authored per entity, so the same script can be two different
            // things - a fast crate and a slow one - without being two scripts.
            int removeAt = -1;
            for (size_t i = 0; i < script.parameters.size(); ++i) {
                ImGui::PushID(static_cast<int>(i));

                char nameBuffer[64] = {};
                const size_t n = std::min(script.parameters[i].first.size(),
                                          sizeof(nameBuffer) - 1);
                std::memcpy(nameBuffer, script.parameters[i].first.data(), n);

                ImGui::SetNextItemWidth(130.0f);
                if (ImGui::InputText("##name", nameBuffer, sizeof(nameBuffer))) {
                    script.parameters[i].first = nameBuffer;
                }
                ImGui::SameLine();
                ImGui::SetNextItemWidth(110.0f);
                ImGui::DragFloat("##value", &script.parameters[i].second, 0.05f,
                                 -1.0e9f, 1.0e9f, "%.3f");
                ImGui::SameLine();
                if (ImGui::SmallButton(ICON_FA_TRASH)) removeAt = static_cast<int>(i);

                ImGui::PopID();
            }
            // Deferred, because erasing inside the loop invalidates the index
            // the rest of the iteration is using.
            if (removeAt >= 0) {
                script.parameters.erase(script.parameters.begin() + removeAt);
            }

            if (ImGui::SmallButton(ICON_FA_PLUS "  Add Parameter")) {
                script.parameters.emplace_back("speed", 1.0f);
            }

            if (!script.state.empty()) {
                ImGui::Separator();
                ImGui::TextDisabled("Runtime state (not saved)");
                for (const auto& [name, value] : script.state) {
                    ImGui::Text("  %-16s %.3f", name.c_str(), static_cast<double>(value));
                }
            }
            ImGui::TextDisabled("Elapsed: %.1fs", static_cast<double>(script.elapsed));
        }
    }

    ImGui::Spacing();

    // 7. ParticleEmitterComponent
    if (registry.all_of<ParticleEmitterComponent>(entity)) {
        if (removableHeader<ParticleEmitterComponent>("Particle Emitter", registry, entity)) {
            // Every field, the burst list and the preview row (editor/EmitterInspector.cpp). Emit Rate and Lifetime are no longer clamped to
            // 1..100 and 0.1..10 here; the undo history takes the edit from the scene text as it does for any field.
            EmitterInspector::Draw(registry.get<ParticleEmitterComponent>(entity));
        }
    }

    ImGui::Spacing();

    // 7b. SpriteAnimationComponent
    if (registry.all_of<SpriteAnimationComponent>(entity)) {
        if (removableHeader<SpriteAnimationComponent>("Sprite Animation", registry, entity)) {
            auto& sprite = registry.get<SpriteAnimationComponent>(entity);

            int columns = static_cast<int>(sprite.columns);
            int rows = static_cast<int>(sprite.rows);
            // Floored at one rather than zero: a zero grid is a division, and
            // an inspector that lets you type the number that breaks the
            // renderer is not a control, it is a trap.
            if (ImGui::DragInt("Columns", &columns, 0.2f, 1, 256)) {
                sprite.columns = static_cast<uint32_t>(columns < 1 ? 1 : columns);
            }
            if (ImGui::DragInt("Rows", &rows, 0.2f, 1, 256)) {
                sprite.rows = static_cast<uint32_t>(rows < 1 ? 1 : rows);
            }

            int firstFrame = static_cast<int>(sprite.firstFrame);
            int frameCount = static_cast<int>(sprite.frameCount);
            if (ImGui::DragInt("First Frame", &firstFrame, 0.2f, 0, 65535)) {
                sprite.firstFrame = static_cast<uint32_t>(firstFrame < 0 ? 0 : firstFrame);
            }
            if (ImGui::DragInt("Frame Count", &frameCount, 0.2f, 0, 65535)) {
                sprite.frameCount = static_cast<uint32_t>(frameCount < 0 ? 0 : frameCount);
            }
            ImGui::TextDisabled("Frame Count 0 means every cell from First Frame on.");

            ImGui::DragFloat("Frames Per Second", &sprite.framesPerSecond, 0.5f, 0.0f, 240.0f);
            ImGui::Checkbox("Loop", &sprite.loop);
            ImGui::SameLine();
            ImGui::Checkbox("Playing", &sprite.playing);

            // Read-only, because it is the tick's output and typing into it
            // would be overwritten on the next one. Shown because "which frame
            // is it on" is the first question anybody asks a flipbook that
            // looks wrong.
            ImGui::Text("Frame %u of %u", sprite.frame, sprite.resolvedFrameCount());
            ImGui::TextDisabled("Advances on the simulation tick, so it is in the replay.");

            // S18: the cells that name an event. `frame` is counted from the run's first frame, as the line above is. The list is
            // its own component (SpriteEventsComponent), made by the first key and removed with the last, so a flipbook that names
            // nothing carries nothing and its scene text is as it was. A script reads what fires through the animation block's
            // spriteEventAt, one entry on the tick the run enters the cell.
            ImGui::Separator();
            ImGui::TextDisabled("EVENTS");
            if (auto* track = registry.try_get<SpriteEventsComponent>(entity)) {
                int removeKey = -1;
                for (size_t i = 0; i < track->events.size(); ++i) {
                    ImGui::PushID(static_cast<int>(i));
                    int keyFrame = static_cast<int>(track->events[i].frame);
                    ImGui::SetNextItemWidth(80.0f);
                    if (ImGui::DragInt("##eventFrame", &keyFrame, 0.2f, 0, 65535)) {
                        track->events[i].frame = static_cast<uint32_t>(keyFrame < 0 ? 0 : keyFrame);
                    }
                    ImGui::SameLine();
                    ImGui::SetNextItemWidth(-60.0f);
                    InputStdString("##eventName", track->events[i].name);
                    ImGui::SameLine();
                    if (ImGui::SmallButton("Remove")) removeKey = static_cast<int>(i);
                    // A key past the run is kept, not clamped (the run's length can change under it), and said so: it never fires.
                    if (track->events[i].frame >= sprite.resolvedFrameCount()) {
                        ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.2f, 1.0f),
                                           "Frame %u is past the run's %u cells: it never fires.",
                                           track->events[i].frame, sprite.resolvedFrameCount());
                    }
                    ImGui::PopID();
                }
                if (removeKey >= 0) {
                    track->events.erase(track->events.begin() + removeKey);
                    if (track->events.empty()) {
                        m_pendingRemoval = [&registry, entity]() {
                            if (!registry.valid(entity)) return;
                            const auto* left = registry.try_get<SpriteEventsComponent>(entity);
                            if (left != nullptr && left->events.empty()) registry.remove<SpriteEventsComponent>(entity);
                        };
                    }
                }
            }
            if (ImGui::Button("Add Event##sprite")) {
                auto& track = registry.get_or_emplace<SpriteEventsComponent>(entity);
                if (track.events.size() < kMaxSpriteEventKeys) {
                    track.events.push_back(SpriteEventKey{sprite.frame, "event"});
                }
            }
            ImGui::TextDisabled("Fires on the tick the run enters that cell; a looping run fires it each lap.");
        }
    }

    // 7c. InterpolatedTransformComponent (card S17, step 4): the opt-in to being drawn between two ticks.
    if (registry.all_of<InterpolatedTransformComponent>(entity)) {
        if (removableHeader<InterpolatedTransformComponent>("Interpolated", registry, entity)) {
            auto& interpolated = registry.get<InterpolatedTransformComponent>(entity);
            if (interpolated.automatic) {
                // Not saved, not tunable, and not convertible: it exists only while the game runs (the switch makes it at the first tick), and a run is discarded at Stop. To
                // author the opt-in on one entity, in edit mode, Add Component > Interpolated is the way; that one is saved with the entity and has a Teleport Distance.
                ImGui::TextWrapped("Made by World Physics > Interpolate Dynamic Bodies. It is not saved with the entity; the switch is.");
                ImGui::TextDisabled("To interpolate this entity whatever the switch says, add Interpolated to it in edit mode (Add Component).");
            } else {
                // Floored at zero (off): a negative distance is no limit, and the reader says so too.
                ImGui::DragFloat("Teleport Distance", &interpolated.teleportDistance, 0.1f, 0.0f, 1000000.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
                ImGui::TextDisabled("A move longer than this in one tick is drawn as a jump, not a slide. 0 is off.");
            }
            ImGui::TextDisabled("Drawn between its last two ticks; the simulation reads the ticked value, so the hash does not change.");
            ImGui::TextDisabled("Replays: a recording's FINAL checkpoint reads the drawn pose of an interpolated entity (H3), so replay at the cadence you recorded.");
        }
    }

    ImGui::Spacing();

    // 7c. TilemapComponent
    if (registry.all_of<TilemapComponent>(entity)) {
        if (removableHeader<TilemapComponent>("Tilemap", registry, entity)) {
            auto& tilemap = registry.get<TilemapComponent>(entity);

            ImGui::TextDisabled("Atlas");
            int atlasColumns = static_cast<int>(tilemap.atlasColumns);
            int atlasRows = static_cast<int>(tilemap.atlasRows);
            // Floored at one for the reason the sprite's grid is: a zero grid
            // is a division, and the inspector must not offer the number that
            // breaks the bake.
            if (ImGui::DragInt("Atlas Columns", &atlasColumns, 0.2f, 1, 256)) {
                tilemap.atlasColumns = static_cast<uint32_t>(atlasColumns < 1 ? 1 : atlasColumns);
            }
            if (ImGui::DragInt("Atlas Rows", &atlasRows, 0.2f, 1, 256)) {
                tilemap.atlasRows = static_cast<uint32_t>(atlasRows < 1 ? 1 : atlasRows);
            }
            ImGui::TextDisabled("Cut from the material's albedo texture, the way a sprite sheet is.");

            ImGui::Separator();
            ImGui::TextDisabled("Map");
            int width = static_cast<int>(tilemap.width);
            int height = static_cast<int>(tilemap.height);

            // Each side is bounded by the OTHER, so the product stays under
            // the cap: the first version offered 65,536 on both, which is
            // sixteen gigabytes of cells from one drag. AlwaysClamp, because
            // a value typed with Ctrl+click is not clamped by the range
            // alone. Resize refuses the cap on its own as well; this is so
            // the control cannot offer a number the map will not take.
            const auto cap = static_cast<int>(TilemapComponent::kMaxCells);
            const int maxWidth = cap / (height < 1 ? 1 : height);
            const int maxHeight = cap / (width < 1 ? 1 : width);
            bool resized = false;
            if (ImGui::DragInt("Width", &width, 0.2f, 1, maxWidth, "%d",
                               ImGuiSliderFlags_AlwaysClamp)) resized = true;
            if (ImGui::DragInt("Height", &height, 0.2f, 1, maxHeight, "%d",
                               ImGuiSliderFlags_AlwaysClamp)) resized = true;
            if (resized) {
                // Through Resize, which keeps every cell that still fits.
                // Writing the fields would leave the cells laid out for the
                // old width and shift every row but the first.
                tilemap.Resize(static_cast<uint32_t>(width < 1 ? 1 : width),
                               static_cast<uint32_t>(height < 1 ? 1 : height));
            }

            uint32_t occupied = 0;
            for (uint32_t row = 0; row < tilemap.height; ++row) {
                for (uint32_t column = 0; column < tilemap.width; ++column) {
                    if (!TilemapComponent::IsEmpty(tilemap.At(column, row))) ++occupied;
                }
            }
            ImGui::Text("%u of %llu cells set", occupied,
                        static_cast<unsigned long long>(tilemap.cellCount()));
            ImGui::TextDisabled("Up to %zu cells; a bigger world is several tilemap entities.",
                                TilemapComponent::kMaxCells);
            ImGui::TextDisabled("Cell (0, 0) hangs from the entity's origin: the map runs "
                                "right along +X and down along -Y, one unit per cell.");

            ImGui::Separator();
            ImGui::TextDisabled("Brush");
            ImGui::Checkbox("Paint in Viewport", &m_tileBrush.painting);
            ImGui::TextDisabled("While on, a left click or drag in the viewport paints this "
                                "map instead of selecting.");

            // 64-bit, because these are typed fields: the product of two large ints
            // is signed overflow, which is undefined behaviour.
            const int lastIndex = static_cast<int>(std::min<int64_t>(
                static_cast<int64_t>(atlasColumns) * atlasRows - 1, std::numeric_limits<int>::max()));
            if (m_tileBrush.atlasIndex > lastIndex) m_tileBrush.atlasIndex = lastIndex;
            if (m_tileBrush.atlasIndex < 0) m_tileBrush.atlasIndex = 0;
            ImGui::DragInt("Atlas Index", &m_tileBrush.atlasIndex, 0.2f, 0, lastIndex);
            ImGui::Checkbox("Flip H", &m_tileBrush.flipH);
            ImGui::SameLine();
            ImGui::Checkbox("Flip V", &m_tileBrush.flipV);
            ImGui::SameLine();
            ImGui::Checkbox("Erase", &m_tileBrush.erase);

            if (ImGui::Button("Fill With Brush")) tilemap.Fill(m_tileBrush.Cell());
            ImGui::SameLine();
            if (ImGui::Button("Clear Map")) tilemap.Fill(TilemapComponent::kEmpty);
        }
    }

    ImGui::Spacing();

    // 7c2. NineSliceComponent (S15): a world-space panel whose corners keep their size.
    if (registry.all_of<NineSliceComponent>(entity)) {
        if (removableHeader<NineSliceComponent>("Nine Slice", registry, entity)) {
            auto& slice = registry.get<NineSliceComponent>(entity);

            if (!registry.all_of<RenderableComponent>(entity)) {
                ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.2f, 1.0f), "No Renderable on this entity, so nothing is drawn.");
            }
            ImGui::DragFloat2("Size##nineslice", &slice.size.x, 0.01f, 0.001f, 100000.0f);
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("The box, in world units, before the entity's scale. Resize the panel here (or with\n"
                                  "the Scale tool, which writes THIS and leaves the scale alone): scaling it any\n"
                                  "other way stretches its corners, and then it is a plain sprite.");
            }
            ImGui::DragFloat4("Border (L T R B)##nineslice", &slice.border.left, 0.1f, 0.0f, 8192.0f, "%.1f");
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("How much of each edge of the TEXTURE is border, in texture pixels. The corners\n"
                                  "keep that size; the edges and the middle stretch. All zero is a plain quad.");
            }
            ImGui::Checkbox("Tiled##nineslice", &slice.tiled);
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Repeat the edges and the middle at the size they have in the picture instead of stretching them.\n"
                                  "With no border the whole picture is repeated.");
            }
            ImGui::DragFloat("Pixels Per Unit##nineslice", &slice.pixelsPerUnit, 0.1f, 0.01f, 8192.0f, "%.2f");
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Texture pixels per world unit: a corner of 16 pixels at 16 is one unit wide.");
            }
            ImGui::DragFloat2("Pivot##nineslice", &slice.pivot.x, 0.01f, 0.0f, 1.0f);
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Where the entity's origin is in the box: (0,0) bottom-left, (0.5,0.5) the middle, (1,1) top-right.");
            }

            ImGui::TextDisabled("The picture is the material's albedo texture, cut by the border.");
            const float cornersAcross = (slice.border.left + slice.border.right) / slice.pixelsPerUnit;
            const float cornersDown = (slice.border.top + slice.border.bottom) / slice.pixelsPerUnit;
            if (slice.border.any() && (cornersAcross >= slice.size.x || cornersDown >= slice.size.y)) {
                ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.2f, 1.0f),
                                   "The box is not larger than its own corners (%.2f x %.2f units): drawn as ONE stretched quad.",
                                   cornersAcross, cornersDown);
            }
        }
    }

    ImGui::Spacing();

    // 7c3. CameraFollowComponent and ParallaxComponent (S16): the 2D camera rig and a layer that moves less than the camera. The bodies are in
    // editor/CameraRigInspector.cpp, which a headless frame can run.
    if (registry.all_of<CameraFollowComponent>(entity)) {
        if (removableHeader<CameraFollowComponent>("Camera Follow", registry, entity)) CameraRigInspector::DrawFollow(registry, entity);
    }
    if (registry.all_of<ParallaxComponent>(entity)) {
        if (removableHeader<ParallaxComponent>("Parallax", registry, entity)) CameraRigInspector::DrawParallax(registry, entity);
    }
    // The 3D camera rig (HU18); its body is in editor/CameraRig3DInspector.cpp, which a headless frame can run.
    if (registry.all_of<CameraRig3DComponent>(entity)) {
        if (removableHeader<CameraRig3DComponent>("Camera Rig (3D)", registry, entity)) CameraRig3DInspector::Draw(registry, entity);
    }

    ImGui::Spacing();

    // 7d. TilemapColliderComponent (S35): makes the map beside it solid.
    if (registry.all_of<TilemapColliderComponent>(entity)) {
        if (removableHeader<TilemapColliderComponent>("Tilemap Collider", registry, entity)) {
            auto& grid = registry.get<TilemapColliderComponent>(entity);
            const auto* map = registry.try_get<TilemapComponent>(entity);
            if (map == nullptr) {
                ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.2f, 1.0f), "No Tilemap on this entity, so there are no cells to be solid.");
            }
            if (registry.any_of<BoxColliderComponent, CapsuleColliderComponent, SphereColliderComponent, ConvexHullColliderComponent, HeightfieldColliderComponent>(entity)) {
                ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.2f, 1.0f), "Another collider on this entity wins: one collider per entity, and the map comes last.");
            }
            ImGui::Checkbox("Is Trigger##tilegrid", &grid.isTrigger);
            ImGui::DragFloat("Thickness##tilegrid", &grid.thickness, 0.05f, 0.01f, 100.0f);
            ImGui::TextDisabled("How deep the cells are along z, centred on the map's plane, in the map's own units.");
            if (const auto* transform = registry.try_get<TransformComponent>(entity)) {
                const glm::vec3 scale = glm::abs(transform->scale);
                const float largest = std::max(scale.x, std::max(scale.y, scale.z));
                const float smallest = std::min(scale.x, std::min(scale.y, scale.z));
                if (largest > 0.0f && (largest - smallest) > 1.0e-3f * largest) {
                    ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.2f, 1.0f), "A non-uniform scale is collided as its largest axis, so the cells are squares: use one number.");
                }
            }
            drawCollisionLayers(registry, grid.layer, grid.collidesWith);

            // The table: what each ATLAS INDEX is. An empty table is every painted cell solid; a click cycles Solid, One-way top, 45 degree slope, Empty.
            ImGui::Separator();
            ImGui::TextDisabled("Shape of each tile (by atlas index)");
            const uint32_t columns = map != nullptr ? std::max<uint32_t>(map->atlasColumns, 1u) : 8u;
            const uint32_t rows = map != nullptr ? std::max<uint32_t>(map->atlasRows, 1u) : 1u;
            // A table is capped at 64 x 64 visible tiles: past that it is a text file's job.
            const uint32_t shownColumns = std::min<uint32_t>(columns, 64u);
            const uint32_t shownRows = std::min<uint32_t>(rows, 64u);
            if (columns > 64u || rows > 64u) ImGui::TextDisabled("The first 64 x 64 tiles of the atlas.");
            if (grid.shapes.empty()) {
                ImGui::TextDisabled("No table: every painted cell is Solid.");
                if (ImGui::Button("Write a Table##tilegrid")) grid.shapes.assign(static_cast<size_t>(shownColumns) * shownRows, static_cast<uint8_t>(TileShape::Solid));
            } else {
                static const char* const kLabels[] = {"-", "#", "=", "/"};
                static const char* const kNames[] = {"Empty", "Solid", "One-way top", "45 degree slope (rises to the right; Flip H and Flip V turn it)"};
                for (uint32_t row = 0; row < shownRows; ++row) {
                    for (uint32_t column = 0; column < shownColumns; ++column) {
                        const size_t index = static_cast<size_t>(row) * columns + column;
                        // An index past the table is Solid, and is shown so; a click writes the table out to it.
                        const uint8_t value = index < grid.shapes.size() ? grid.shapes[index] : static_cast<uint8_t>(TileShape::Solid);
                        const int shape = value <= static_cast<uint8_t>(TileShape::Slope45) ? value : static_cast<int>(TileShape::Solid);
                        ImGui::PushID(static_cast<int>(index));
                        if (column > 0) ImGui::SameLine();
                        const ImVec4 tint = shape == 0 ? ImVec4(0.25f, 0.25f, 0.25f, 1.0f) : shape == 1 ? ImVec4(0.2f, 0.45f, 0.75f, 1.0f)
                                          : shape == 2 ? ImVec4(0.2f, 0.65f, 0.35f, 1.0f) : ImVec4(0.75f, 0.5f, 0.2f, 1.0f);
                        ImGui::PushStyleColor(ImGuiCol_Button, tint);
                        if (ImGui::Button(kLabels[shape], ImVec2(24.0f, 24.0f))) {
                            if (grid.shapes.size() <= index) grid.shapes.resize(index + 1, static_cast<uint8_t>(TileShape::Solid));
                            // Solid, one-way, slope, empty, solid: the order an author reaches for them.
                            static const uint8_t kNext[] = {static_cast<uint8_t>(TileShape::Solid), static_cast<uint8_t>(TileShape::OneWayTop),
                                                            static_cast<uint8_t>(TileShape::Slope45), static_cast<uint8_t>(TileShape::Empty)};
                            grid.shapes[index] = kNext[shape];
                        }
                        ImGui::PopStyleColor();
                        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Atlas index %zu: %s", index, kNames[shape]);
                        ImGui::PopID();
                    }
                }
                if (ImGui::Button("All Solid##tilegrid")) std::fill(grid.shapes.begin(), grid.shapes.end(), static_cast<uint8_t>(TileShape::Solid));
                ImGui::SameLine();
                if (ImGui::Button("Remove the Table##tilegrid")) grid.shapes.clear();
            }
        }
    }

    ImGui::Spacing();

    // 7e. OneWayPlatformComponent (S35)
    if (registry.all_of<OneWayPlatformComponent>(entity)) {
        if (removableHeader<OneWayPlatformComponent>("One-Way Platform", registry, entity)) {
            auto& oneWay = registry.get<OneWayPlatformComponent>(entity);
            Theme::DrawVec3Control("Normal##oneway", oneWay.normal, 0.0f);
            ImGui::TextDisabled("The side a mover may stand on, in this entity's own frame (up is +Y). From below, and from the sides, it passes through.");
            if (!registry.any_of<BoxColliderComponent, CapsuleColliderComponent, SphereColliderComponent, ConvexHullColliderComponent, HeightfieldColliderComponent, MeshColliderComponent, CompoundColliderComponent>(entity)) {
                ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.2f, 1.0f), "No collider on this entity: a one-way platform is a rule for a collider that is there.");
            }
        }
    }

    ImGui::Spacing();

    // 7f. MovingPlatformComponent (S35). Its own list widget: ComponentFields describes numbers and short vectors, not a list.
    if (registry.all_of<MovingPlatformComponent>(entity)) {
        if (removableHeader<MovingPlatformComponent>("Moving Platform", registry, entity)) {
            auto& platform = registry.get<MovingPlatformComponent>(entity);
            const auto* body = registry.try_get<RigidBodyComponent>(entity);
            if (body == nullptr || !body->isKinematic) {
                ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.2f, 1.0f), "Needs a Rigid Body that is Kinematic: nothing else can be moved along a path.");
                if (ImGui::Button("Make it Kinematic##platform")) registry.get_or_emplace<RigidBodyComponent>(entity).isKinematic = true;
            }
            if (!registry.any_of<BoxColliderComponent, CapsuleColliderComponent, SphereColliderComponent, ConvexHullColliderComponent, HeightfieldColliderComponent, MeshColliderComponent, CompoundColliderComponent>(entity)) {
                ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.2f, 1.0f), "No collider on this entity: a platform nothing can stand on.");
            }
            ImGui::TextDisabled("Waypoints, in the parent's frame. The entity starts at the first. The parent must not move.");
            int remove = -1;
            for (size_t i = 0; i < platform.waypoints.size(); ++i) {
                ImGui::PushID(static_cast<int>(i));
                ImGui::SetNextItemWidth(-60.0f);
                ImGui::DragFloat3("##waypoint", &platform.waypoints[i].x, 0.05f);
                ImGui::SameLine();
                if (ImGui::SmallButton("Remove")) remove = static_cast<int>(i);
                ImGui::PopID();
            }
            if (remove >= 0) platform.waypoints.erase(platform.waypoints.begin() + remove);
            if (ImGui::Button("Add Waypoint##platform")) {
                platform.waypoints.push_back(platform.waypoints.empty() ? glm::vec3(0.0f) : platform.waypoints.back() + glm::vec3(2.0f, 0.0f, 0.0f));
            }
            ImGui::SameLine();
            if (const auto* transform = registry.try_get<TransformComponent>(entity); transform != nullptr && ImGui::Button("Use Current Position##platform")) {
                platform.waypoints.push_back(transform->position);
            }
            ImGui::DragFloat("Speed##platform", &platform.speed, 0.05f, 0.0f, 1000.0f);
            ImGui::Checkbox("Ping-Pong##platform", &platform.pingPong);
            ImGui::TextDisabled(platform.pingPong ? "Turns round at each end." : "Goes round: the last waypoint to the first.");
            ImGui::DragInt("Pause Ticks##platform", &platform.pauseTicks, 0.5f, 0, 100000);
            ImGui::TextDisabled("Moved once per game tick, before physics: what stands on it is carried. It is a minimal stand-in for a general path follower.");
            if (platform.waypoints.size() < 2) ImGui::TextDisabled("Fewer than two waypoints: it does not move.");
        }
    }

    // 7g. SplineComponent and PathFollowerComponent (HU8). The points are a list here and handles in the viewport with the Path tool (P).
    if (registry.all_of<SplineComponent>(entity)) {
        if (removableHeader<SplineComponent>("Spline", registry, entity)) {
            auto& spline = registry.get<SplineComponent>(entity);
            const char* types[] = {"Polyline", "Catmull-Rom", "Bezier", "Hermite"};
            int type = static_cast<int>(spline.type);
            if (ImGui::Combo("Type##spline", &type, types, 4)) spline.type = static_cast<SplineType>(type);
            ImGui::Checkbox("Closed##spline", &spline.closed);
            if (spline.type == SplineType::Bezier) ImGui::TextDisabled("Anchor, control, control, anchor, ...");
            if (spline.type == SplineType::Hermite) ImGui::TextDisabled("Point, tangent, point, tangent, ...");
            int remove = -1;
            for (size_t i = 0; i < spline.points.size() && i < 256; ++i) {
                ImGui::PushID(static_cast<int>(i));
                ImGui::SetNextItemWidth(-60.0f);
                ImGui::DragFloat3("##point", &spline.points[i].x, 0.05f);
                ImGui::SameLine();
                if (ImGui::SmallButton("Remove")) remove = static_cast<int>(i);
                ImGui::PopID();
            }
            if (spline.points.size() > 256) ImGui::TextDisabled("%zu points; the first 256 are listed.", spline.points.size());
            if (remove >= 0) SplineEdit::RemovePoint(spline, static_cast<size_t>(remove));
            if (ImGui::Button("Add Point##spline")) SplineEdit::AddPoint(spline);
            ImGui::Text("Length %.3f in the world", static_cast<double>(PathFollowerSystem::SplineInWorld(registry, entity).Length()));
            ImGui::TextDisabled("Points are in this entity's frame. With the Path tool (P), drag them in the viewport.");
        }
    }

    if (registry.all_of<PathFollowerComponent>(entity)) {
        if (removableHeader<PathFollowerComponent>("Path Follower", registry, entity)) {
            auto& follower = registry.get<PathFollowerComponent>(entity);
            if (const auto* body = registry.try_get<RigidBodyComponent>(entity); body != nullptr && !body->isKinematic) {
                ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.2f, 1.0f), "A dynamic Rigid Body is moved by the solver: this follower does not move it.");
            }
            ImGuiFieldVisitor fields(registry);
            fields.Entity("Spline##follower", follower.spline);
            ImGui::TextDisabled("None: its route, else the parent's spline.");
            ImGui::DragFloat("Speed##follower", &follower.speed, 0.05f, -1000.0f, 1000.0f);
            const char* modes[] = {"Once", "Loop", "Ping-Pong"};
            int mode = static_cast<int>(follower.mode);
            if (ImGui::Combo("Mode##follower", &mode, modes, 3)) follower.mode = static_cast<PathMode>(mode);
            const char* facings[] = {"None", "Yaw (+Z)", "Angle 2D (+X)"};
            int facing = static_cast<int>(follower.facing);
            if (ImGui::Combo("Facing##follower", &facing, facings, 3)) follower.facing = static_cast<PathFacing>(facing);
            ImGui::DragFloat("Distance##follower", &follower.distance, 0.05f, 0.0f, 1000000.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
            ImGui::Checkbox("Backwards##follower", &follower.backwards);
            ImGui::SameLine();
            ImGui::Checkbox("Finished##follower", &follower.finished);
            if (!follower.route.empty()) {
                ImGui::Text("A route of %zu world points.", follower.route.size());
                ImGui::SameLine();
                if (ImGui::SmallButton("Clear Route##follower")) follower.route.clear();
            }
            const float length = PathFollowerSystem::PathOf(registry, entity).Length();
            if (length > 0.0f) ImGui::Text("The path is %.3f long.", static_cast<double>(length));
            else ImGui::TextDisabled("No path: name a spline, hang it from an entity that has one, or give it a route.");
            ImGui::TextDisabled("Moved once per game tick, before physics: a kinematic body carries what stands on it.");
        }
    }

    // 7h. ProjectileComponent (HP1)
    if (registry.all_of<ProjectileComponent>(entity)) {
        if (removableHeader<ProjectileComponent>("Projectile", registry, entity)) {
            auto& projectile = registry.get<ProjectileComponent>(entity);
            if (const auto* body = registry.try_get<RigidBodyComponent>(entity); body != nullptr && !body->isKinematic) {
                ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.2f, 1.0f), "A dynamic Rigid Body is moved by the solver: this projectile is not.");
            }
            if (const auto* hierarchy = registry.try_get<HierarchyComponent>(entity); hierarchy != nullptr && hierarchy->parent != entt::null) {
                ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.2f, 1.0f), "A projectile with a parent is not moved.");
            }
            ImGuiFieldVisitor fields(registry);
            Theme::DrawVec3Control("Velocity##projectile", projectile.velocity, 0.0f);
            ImGui::DragFloat("Gravity Scale##projectile", &projectile.gravityScale, 0.05f, -100.0f, 100.0f);
            ImGui::DragFloat("Drag##projectile", &projectile.drag, 0.01f, 0.0f, 1.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
            ImGui::DragFloat("Radius##projectile", &projectile.radius, 0.005f, kProjectileMinRadius, 100.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
            const uint32_t noLimit = 0, mostTicks = 1000000, mostCount = 1000;
            ImGui::DragScalar("Lifetime Ticks##projectile", ImGuiDataType_U32, &projectile.lifetimeTicks, 1.0f, &noLimit, &mostTicks, "%u");
            ImGui::TextDisabled("In game ticks. 0 is no limit.");
            ImGui::InputScalar("Layer Mask##projectile", ImGuiDataType_U32, &projectile.layerMask, nullptr, nullptr, "%08X", ImGuiInputTextFlags_CharsHexadecimal);
            fields.Entity("Owner##projectile", projectile.owner);
            ImGui::TextDisabled("The owner, and what hangs from it, is never hit.");
            ImGui::DragScalar("Pierce##projectile", ImGuiDataType_U32, &projectile.pierceCount, 0.1f, &noLimit, &mostCount, "%u");
            ImGui::DragScalar("Bounces##projectile", ImGuiDataType_U32, &projectile.bounceCount, 0.1f, &noLimit, &mostCount, "%u");
            ImGui::DragFloat("Restitution##projectile", &projectile.restitution, 0.01f, 0.0f, 1.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
            ImGui::Checkbox("Hit Triggers##projectile", &projectile.hitTriggers);
            ImGui::Checkbox("Hit Hitboxes##projectile", &projectile.hitHitboxes);
            ImGui::TextDisabled("Meets the hit zones of the characters that have them (Hitbox Set), not their collider.");
            ImGui::DragFloat("Push Mass##projectile", &projectile.pushMass, 0.01f, 0.0f, 1.0e6f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
            ImGui::TextDisabled("Flown %u ticks, pierced %u, bounced %u%s.", projectile.ticksAlive, projectile.pierced, projectile.bounced, projectile.stopped ? ", stopped" : "");
        }
    }

    // 7g'. A movement agent (HS5)
    if (registry.all_of<NavAgentComponent>(entity)) {
        if (removableHeader<NavAgentComponent>("Nav Agent", registry, entity)) {
            auto& agent = registry.get<NavAgentComponent>(entity);
            if (const auto* body = registry.try_get<RigidBodyComponent>(entity); body != nullptr && !body->isKinematic) {
                ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.2f, 1.0f), "A dynamic Rigid Body is moved by the solver: this unit is not.");
            }
            if (const auto* hierarchy = registry.try_get<HierarchyComponent>(entity); hierarchy != nullptr && hierarchy->parent != entt::null) {
                ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.2f, 1.0f), "A unit with a parent is not moved.");
            }
            ImGui::DragFloat("Radius##navagent", &agent.radius, 0.01f, 0.0f, 100.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
            ImGui::DragFloat("Max Speed##navagent", &agent.maxSpeed, 0.05f, 0.0f, 1000.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
            ImGui::DragFloat("Max Acceleration##navagent", &agent.maxAcceleration, 0.1f, 0.0f, 10000.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
            float turn = glm::degrees(agent.maxTurnRate);
            if (ImGui::DragFloat("Turn Rate##navagent", &turn, 1.0f, 0.0f, 36000.0f, "%.0f deg/s", ImGuiSliderFlags_AlwaysClamp)) agent.maxTurnRate = glm::radians(turn);
            ImGui::DragFloat("Arrive Radius##navagent", &agent.arriveRadius, 0.01f, 0.0f, 100.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
            ImGui::DragFloat("Stuck Seconds##navagent", &agent.stuckSeconds, 0.05f, 0.0f, 600.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
            ImGui::TextDisabled("0 is no limit for the acceleration and the turn rate, and never stuck.");
            const uint32_t pointClass = 0, mostClass = kNavAgentMaxSizeClass;
            ImGui::DragScalar("Size Class##navagent", ImGuiDataType_U32, &agent.sizeClass, 0.05f, &pointClass, &mostClass, "%u", ImGuiSliderFlags_AlwaysClamp);
            ImGui::Checkbox("Face Heading##navagent", &agent.faceHeading);
            ImGui::Checkbox("Follow Ground##navagent", &agent.followGround);
            ImGui::Checkbox("Group Arrival##navagent", &agent.groupArrival);
            static const char* const kGoals[] = {"no goal", "a point", "a path", "a flow field"};
            static const char* const kStatuses[] = {"idle", "moving", "arrived", "stuck"};
            ImGui::TextDisabled("Sent to %s, %s, %.2f m/s.", kGoals[static_cast<int>(agent.state.goal)], kStatuses[static_cast<int>(agent.state.status)],
                                glm::length(agent.state.velocity));
        }
    }

    // 7g''. A watcher and a blocker (HS12, core/VisionSystem.hpp)
    if (registry.all_of<VisionComponent>(entity)) {
        if (removableHeader<VisionComponent>("Vision", registry, entity)) {
            auto& vision = registry.get<VisionComponent>(entity);
            const uint32_t firstTeam = 0, lastTeam = VisionGrid::kMaxTeams;
            ImGui::DragScalar("Team##vision", ImGuiDataType_U32, &vision.team, 0.05f, &firstTeam, &lastTeam, "%u", ImGuiSliderFlags_AlwaysClamp);
            ImGui::DragFloat("Range##vision", &vision.sightRange, 0.1f, 0.0f, 10000.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
            ImGui::DragFloat("Eye Height##vision", &vision.eyeHeight, 0.02f, 0.0f, 10000.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
            ImGui::TextDisabled("A team past those a game configured is seen and sees nothing.");
        }
    }
    if (registry.all_of<VisionBlockerComponent>(entity)) {
        if (removableHeader<VisionBlockerComponent>("Vision Blocker", registry, entity)) {
            auto& blocker = registry.get<VisionBlockerComponent>(entity);
            ImGui::DragFloat2("Half Extent##visionblocker", &blocker.halfExtent.x, 0.05f, 0.0f, 10000.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
            ImGui::DragFloat("Height##visionblocker", &blocker.height, 0.05f, 0.0f, 10000.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
            ImGui::TextDisabled("The footprint is aligned to the grid's axes; turning the entity does not turn it.");
        }
    }

    // 7g2. The weapon effects kit (HP9). A path box applies on Enter or when it is left (every prefix of a path is a path that would be asked for), and takes a drop.
    const auto effectPath = [](const char* label, const char* payload, std::string& value) {
        char buffer[512] = {};
        std::memcpy(buffer, value.data(), std::min(value.size(), sizeof(buffer) - 1));
        const bool entered = ImGui::InputText(label, buffer, sizeof(buffer), ImGuiInputTextFlags_EnterReturnsTrue);
        if (entered || ImGui::IsItemDeactivatedAfterEdit()) value = buffer;
        std::string dropped;
        if (acceptAssetDrop(payload, dropped)) value = dropped;
    };
    if (registry.all_of<BeamComponent>(entity)) {
        if (removableHeader<BeamComponent>("Beam", registry, entity)) {
            auto& beam = registry.get<BeamComponent>(entity);
            ImGui::DragFloat3("Start##beam", &beam.start.x, 0.05f);
            ImGui::DragFloat3("End##beam", &beam.end.x, 0.05f);
            ImGui::DragFloat("Width##beam", &beam.width, 0.005f, 0.0f, 100.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
            ImGui::ColorEdit4("Color##beam", glm::value_ptr(beam.color), ImGuiColorEditFlags_HDR | ImGuiColorEditFlags_Float);
            effectPath("Texture##beam", "SUPERSONIC_TEXTURE", beam.texturePath);
            static const char* kBlends[] = {"Alpha", "Premultiplied", "Additive"};
            static const MaterialComponent::BlendMode kModes[] = {MaterialComponent::BlendMode::Alpha, MaterialComponent::BlendMode::Premultiplied, MaterialComponent::BlendMode::Additive};
            int blend = beam.blend == MaterialComponent::BlendMode::Alpha ? 0 : beam.blend == MaterialComponent::BlendMode::Premultiplied ? 1 : 2;
            if (ImGui::Combo("Blend##beam", &blend, kBlends, 3)) beam.blend = kModes[blend];
            ImGui::Checkbox("Unlit##beam", &beam.unlit);
            ImGui::DragFloat("Trail##beam", &beam.trail, 0.05f, 0.0f, 1000.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
            ImGui::TextDisabled("Above 0 on a projectile: a tracer this long, back along its flight. Start and End are not used.");
        }
    }
    if (registry.all_of<DecalComponent>(entity)) {
        if (removableHeader<DecalComponent>("Decal", registry, entity)) {
            auto& decal = registry.get<DecalComponent>(entity);
            effectPath("Material##decal", "SUPERSONIC_MATERIAL", decal.materialPath);
            ImGui::ColorEdit4("Color##decal", glm::value_ptr(decal.color), ImGuiColorEditFlags_Float);
            ImGui::DragFloat2("Size##decal", &decal.size.x, 0.01f, 0.0f, 1000.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
            ImGui::DragFloat("Offset##decal", &decal.offset, 0.0005f, -1.0f, 1.0f, "%.4f", ImGuiSliderFlags_AlwaysClamp);
            const uint32_t least = 0, most = 1000000;
            ImGui::DragScalar("Lifetime (ticks)##decal", ImGuiDataType_U32, &decal.lifetimeTicks, 1.0f, &least, &most, "%u", ImGuiSliderFlags_AlwaysClamp);
            ImGui::DragScalar("Fade (ticks)##decal", ImGuiDataType_U32, &decal.fadeTicks, 1.0f, &least, &most, "%u", ImGuiSliderFlags_AlwaysClamp);
            static const char* kDecalBlends[] = {"Alpha", "Premultiplied", "Additive"};
            static const MaterialComponent::BlendMode kDecalModes[] = {MaterialComponent::BlendMode::Alpha, MaterialComponent::BlendMode::Premultiplied, MaterialComponent::BlendMode::Additive};
            int blend = decal.blend == MaterialComponent::BlendMode::Alpha ? 0 : decal.blend == MaterialComponent::BlendMode::Premultiplied ? 1 : 2;
            if (ImGui::Combo("Blend##decal", &blend, kDecalBlends, 3)) decal.blend = kDecalModes[blend];
            ImGui::Checkbox("Unlit##decal", &decal.unlit);
            ImGui::TextDisabled("A flat square in the entity's XY plane, +Z out of the surface; the entity's scale multiplies Size. A lifetime of 0 stays.");
        }
    }
    if (registry.all_of<WeaponFeedbackComponent>(entity)) {
        if (removableHeader<WeaponFeedbackComponent>("Weapon Feedback", registry, entity)) {
            auto& feedback = registry.get<WeaponFeedbackComponent>(entity);
            if (!registry.all_of<ProjectileComponent>(entity)) ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.2f, 1.0f), "No Projectile on this entity: nothing calls it.");
            effectPath("Muzzle Prefab##feedback", "SUPERSONIC_PREFAB", feedback.muzzlePrefab);
            effectPath("Surface Table##feedback", "SUPERSONIC_SURFACES", feedback.surfaceTable);
            ImGui::TextDisabled("Empty: the game's own surface table.");
            ImGui::Checkbox("Impacts##feedback", &feedback.impacts);
            effectPath("Casing Prefab##feedback", "SUPERSONIC_PREFAB", feedback.casingPrefab);
            ImGui::DragFloat3("Casing Port##feedback", &feedback.casingOffset.x, 0.01f);
            ImGui::DragFloat3("Casing Velocity##feedback", &feedback.casingVelocity.x, 0.05f);
            ImGui::TextDisabled("Port and velocity are right, up and forward of the shot.");
        }
    }
    if (registry.all_of<LightPulseComponent>(entity)) {
        if (removableHeader<LightPulseComponent>("Light Pulse", registry, entity)) {
            auto& pulse = registry.get<LightPulseComponent>(entity);
            ImGui::DragFloat("Duration##pulse", &pulse.duration, 0.005f, 0.0f, 60.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
            ImGui::TextDisabled("Fades an effect's Light to nothing. It does nothing on a light of the scene.");
        }
    }

    // 7g''. Who a unit obeys, and what it has been told (HS10)
    if (registry.all_of<OwnerComponent>(entity)) {
        if (removableHeader<OwnerComponent>("Owner", registry, entity)) {
            auto& owner = registry.get<OwnerComponent>(entity);
            const uint8_t first = 0, last = 255;
            ImGui::DragScalar("Player##owner", ImGuiDataType_U8, &owner.player, 0.05f, &first, &last, "%u", ImGuiSliderFlags_AlwaysClamp);
            ImGui::DragScalar("Team##owner", ImGuiDataType_U8, &owner.team, 0.05f, &first, &last, "%u", ImGuiSliderFlags_AlwaysClamp);
            ImGui::TextDisabled("Commands of another player are not obeyed. A unit without an Owner is player 0's.");
        }
    }
    if (registry.all_of<OrderQueueComponent>(entity)) {
        if (removableHeader<OrderQueueComponent>("Order Queue", registry, entity)) {
            const auto& queue = registry.get<OrderQueueComponent>(entity);
            if (queue.Empty()) ImGui::TextDisabled("No orders.");
            for (uint32_t i = 0; i < queue.count && i < OrderQueueComponent::kCapacity; ++i) {
                const glm::vec3 at = Commands::Position(queue.orders[i].point);
                ImGui::TextDisabled("%u. %s to (%.2f, %.2f, %.2f)", i + 1, OrderKindName(queue.orders[i].kind), at.x, at.y, at.z);
            }
            if (ImGui::Button("Clear##orderqueue")) OrderSystem::Clear(registry, entity);
        }
    }

    // 7h. First-person aim, recoil and camera feel (HP10)
    if (registry.all_of<PlayerAimComponent>(entity)) {
        if (removableHeader<PlayerAimComponent>("Player Aim", registry, entity)) {
            auto& aim = registry.get<PlayerAimComponent>(entity);
            const auto* camera = registry.try_get<CameraComponent>(entity);
            if (camera == nullptr) {
                ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.2f, 1.0f), "No Camera on this entity: the aim turns nothing on screen.");
            } else if (aim.driveCamera && camera->flyControlsEnabled) {
                ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.2f, 1.0f), "Fly Controls turn this camera too: switch them off in the Camera section.");
            }
            float yaw = glm::degrees(aim.yaw);
            float pitch = glm::degrees(aim.pitch);
            if (ImGui::DragFloat("Yaw##aim", &yaw, 0.5f)) PlayerAimSystem::Look(aim, glm::radians(yaw) - aim.yaw, 0.0f);
            if (ImGui::DragFloat("Pitch##aim", &pitch, 0.5f, -89.9f, 89.9f)) PlayerAimSystem::Look(aim, 0.0f, glm::radians(pitch) - aim.pitch);
            float sensitivity = glm::degrees(aim.mouseSensitivity);
            if (ImGui::DragFloat("Degrees per Pixel##aim", &sensitivity, 0.002f, 0.0f, 5.0f, "%.3f")) aim.mouseSensitivity = glm::radians(sensitivity);
            float rate = glm::degrees(aim.stickRate);
            if (ImGui::DragFloat("Stick Degrees per Second##aim", &rate, 1.0f, 0.0f, 1440.0f)) aim.stickRate = glm::radians(rate);
            float limit = glm::degrees(aim.pitchLimit);
            if (ImGui::DragFloat("Pitch Limit##aim", &limit, 0.5f, 0.0f, 89.9f)) aim.pitchLimit = glm::radians(limit);
            ImGui::Checkbox("Invert Pitch##aim", &aim.invertPitch);
            ImGui::Checkbox("Reads Input##aim", &aim.readsInput);
            ImGui::Checkbox("Drive Camera##aim", &aim.driveCamera);
            ImGui::TextDisabled("Turned once per game tick, when the game calls PlayerAimSystem::Update.");
        }
    }
    if (registry.all_of<RecoilComponent>(entity)) {
        if (removableHeader<RecoilComponent>("Recoil", registry, entity)) {
            auto& recoil = registry.get<RecoilComponent>(entity);
            ImGui::DragFloat("Recovery##recoil", &recoil.recovery, 0.25f, 0.0f, 100.0f);
            ImGui::TextDisabled("The spring back, per second. 0 keeps the kick.");
            const uint32_t fewest = 0, most = 100000;
            ImGui::DragScalar("Reset Ticks##recoil", ImGuiDataType_U32, &recoil.resetTicks, 1.0f, &fewest, &most, "%u");
            ImGui::TextDisabled("Offset %.2f up, %.2f right (degrees), %u shot(s).", glm::degrees(recoil.pitch), glm::degrees(recoil.yaw), recoil.shots);
            // The authored pattern a game fires with (PlayerAimSystem::Fire): one row a shot, degrees to the right and up.
            std::size_t removed = recoil.pattern.size();
            for (std::size_t i = 0; i < recoil.pattern.size(); ++i) {
                ImGui::PushID(static_cast<int>(i));
                glm::vec2 degrees = glm::degrees(recoil.pattern[i]);
                if (ImGui::DragFloat2("##kick", &degrees.x, 0.05f, -45.0f, 45.0f, "%.2f")) recoil.pattern[i] = glm::radians(degrees);
                ImGui::SameLine();
                if (ImGui::SmallButton("x")) removed = i;
                ImGui::SameLine();
                ImGui::TextDisabled("shot %d", static_cast<int>(i) + 1);
                ImGui::PopID();
            }
            if (removed < recoil.pattern.size()) recoil.pattern.erase(recoil.pattern.begin() + static_cast<std::ptrdiff_t>(removed));
            if (ImGui::SmallButton("Add Shot##recoil")) recoil.pattern.push_back(recoil.pattern.empty() ? glm::vec2(0.0f, glm::radians(1.0f)) : recoil.pattern.back());
            ImGui::SameLine();
            ImGui::TextDisabled("Pattern (right, up): past the last, the last again.");
        }
    }
    if (registry.all_of<CameraFeelComponent>(entity)) {
        if (removableHeader<CameraFeelComponent>("Camera Feel", registry, entity)) {
            auto& feel = registry.get<CameraFeelComponent>(entity);
            if (!registry.all_of<CameraComponent>(entity)) ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.2f, 1.0f), "No Camera on this entity: nothing is drawn with it.");
            float angle = glm::degrees(feel.shakeMaxAngle);
            if (ImGui::DragFloat("Shake Degrees##feel", &angle, 0.05f, 0.0f, 30.0f)) feel.shakeMaxAngle = glm::radians(angle);
            ImGui::DragFloat("Shake Frequency##feel", &feel.shakeFrequency, 0.25f, 0.0f, 100.0f);
            const uint32_t lowest = 0, highest = 0xFFFFFFFFu;
            ImGui::DragScalar("Shake Seed##feel", ImGuiDataType_U32, &feel.shakeSeed, 1.0f, &lowest, &highest, "%u");
            ImGui::DragFloat("Trauma Decay##feel", &feel.traumaDecay, 0.05f, 0.0f, 100.0f);
            ImGui::DragFloat("FOV Recovery##feel", &feel.fovRecovery, 0.25f, 0.0f, 100.0f);
            ImGui::DragFloat("Bob Height##feel", &feel.bobHeight, 0.005f, 0.0f, 10.0f, "%.3f");
            ImGui::DragFloat("Bob Width##feel", &feel.bobWidth, 0.005f, 0.0f, 10.0f, "%.3f");
            ImGui::DragFloat("Bob Stride##feel", &feel.bobStride, 0.05f, 0.01f, 100.0f);
            ImGui::DragFloat("Bob Fade##feel", &feel.bobFade, 0.25f, 0.0f, 100.0f);
            ImGui::TextDisabled("Drawn only: the game aims and simulates without it.");
        }
    }
    if (registry.all_of<ViewSwayComponent>(entity)) {
        if (removableHeader<ViewSwayComponent>("View Sway", registry, entity)) {
            auto& sway = registry.get<ViewSwayComponent>(entity);
            const auto* camera = registry.try_get<CameraComponent>(entity);
            if (camera == nullptr || camera->clearMode == CameraClearMode::Colour) {
                ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.2f, 1.0f), "Not on an overlay camera: nothing sways.");
            }
            ImGui::DragFloat("Look Lag##sway", &sway.lookLag, 0.01f, 0.0f, 2.0f);
            ImGui::DragFloat("Move Lag##sway", &sway.moveLag, 0.01f, 0.0f, 2.0f);
            float angle = glm::degrees(sway.maxAngle);
            if (ImGui::DragFloat("Max Degrees##sway", &angle, 0.1f, 0.0f, 45.0f)) sway.maxAngle = glm::radians(angle);
            ImGui::DragFloat("Max Offset##sway", &sway.maxOffset, 0.002f, 0.0f, 1.0f, "%.3f");
            ImGui::DragFloat("Recovery##sway", &sway.recovery, 0.25f, 0.0f, 100.0f);
            ImGui::TextDisabled("The view model trails the view's turns and steps. Drawn only.");
        }
    }

    // 7i. HitboxSetComponent (HP7): shapes that follow the joints of this entity's skeleton. A list, like the moving platform's.
    if (registry.all_of<HitboxSetComponent>(entity)) {
        if (removableHeader<HitboxSetComponent>("Hitbox Set", registry, entity)) {
            auto& set = registry.get<HitboxSetComponent>(entity);
            const Skeleton* skeleton = nullptr;
            if (const auto* skin = registry.try_get<SkinnedMeshComponent>(entity); skin != nullptr && m_animationLibrary) {
                skeleton = m_animationLibrary->GetSkeleton(skin->skeletonID);
            }
            if (const auto* animator = registry.try_get<AnimatorComponent>(entity); animator == nullptr || !animator->simulated) {
                ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.2f, 1.0f), "These need an Animator that is Simulated: without one the tick has no pose, and there are no zones.");
            }
            ImGui::TextDisabled("Shapes on joints: what a ray or a projectile meets. They are not colliders and nothing bumps into them.");

            static const char* kShapes[] = {"Sphere", "Capsule", "Box"};
            int remove = -1;
            for (size_t i = 0; i < set.hitboxes.size(); ++i) {
                Hitbox& zone = set.hitboxes[i];
                // The node pushes its own id, so the widgets of two zones never share one.
                const std::string header = "Zone " + std::to_string(i) + "##hitbox";
                const bool shown = ImGui::TreeNode(header.c_str());
                ImGui::SameLine();
                ImGui::TextDisabled("%s, %s", zone.joint.empty() ? "(no joint)" : zone.joint.c_str(), kShapes[static_cast<int>(zone.shape)]);
                if (!shown) continue;

                if (skeleton != nullptr && !skeleton->joints.empty()) {
                    if (ImGui::BeginCombo("Joint", zone.joint.empty() ? "(none)" : zone.joint.c_str())) {
                        for (size_t j = 0; j < skeleton->joints.size(); ++j) {
                            const SocketSystem::JointChoice choice = SocketSystem::DescribeJoint(*skeleton, j);
                            const std::string label = choice.label + "##joint" + std::to_string(j);
                            const bool selected = choice.targetable && zone.joint == skeleton->joints[j].name;
                            if (ImGui::Selectable(label.c_str(), selected, choice.targetable ? 0 : ImGuiSelectableFlags_Disabled) && choice.targetable) {
                                zone.joint = skeleton->joints[j].name;
                            }
                        }
                        ImGui::EndCombo();
                    }
                    if (SocketSystem::FindJoint(*skeleton, zone.joint) < 0) {
                        ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.40f, 1.0f), "'%s' is not a joint of this skeleton: this zone is not there.", zone.joint.c_str());
                    }
                } else {
                    InputStdString("Joint", zone.joint);
                }
                int shape = static_cast<int>(zone.shape);
                if (ImGui::Combo("Shape", &shape, kShapes, IM_ARRAYSIZE(kShapes))) zone.shape = static_cast<HitboxShape>(shape);
                ImGui::DragFloat3("Offset", &zone.offset.x, 0.01f);
                // Written back only when edited, for the reason the Transform's rotation is.
                glm::vec3 degrees = glm::degrees(zone.rotation);
                if (ImGui::DragFloat3("Rotation", &degrees.x, 1.0f)) zone.rotation = glm::radians(degrees);
                if (zone.shape == HitboxShape::Box) {
                    ImGui::DragFloat3("Half Extent", &zone.halfExtent.x, 0.005f, 0.001f, 100.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
                } else {
                    ImGui::DragFloat("Radius", &zone.radius, 0.005f, 0.001f, 100.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
                    if (zone.shape == HitboxShape::Capsule) {
                        ImGui::DragFloat("Height", &zone.height, 0.005f, 0.001f, 100.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
                    }
                }
                ImGui::InputScalar("Group", ImGuiDataType_U32, &zone.group);
                ImGui::DragFloat("Damage Multiplier", &zone.damage, 0.05f, 0.0f, 1000.0f);
                ImGui::InputScalar("Layer", ImGuiDataType_U32, &zone.layer, nullptr, nullptr, "%08X", ImGuiInputTextFlags_CharsHexadecimal);
                if (ImGui::SmallButton("Remove Zone")) remove = static_cast<int>(i);
                ImGui::TreePop();
            }
            if (remove >= 0) set.hitboxes.erase(set.hitboxes.begin() + remove);

            ImGui::BeginDisabled(set.hitboxes.size() >= kMaxHitboxes);
            if (ImGui::Button("Add Zone##hitbox")) {
                Hitbox zone;
                if (skeleton != nullptr && !skeleton->joints.empty()) zone.joint = skeleton->joints.front().name;
                set.hitboxes.push_back(zone);
            }
            ImGui::EndDisabled();
            ImGui::BeginDisabled(skeleton == nullptr);
            if (ImGui::Button("Generate from Skeleton##hitbox")) {
                // A skeleton with no bone to make a zone of leaves the list as it is.
                std::vector<Hitbox> made = HitboxSystem::GenerateFromSkeleton(*skeleton);
                if (!made.empty()) set.hitboxes = std::move(made);
                else SUPERSONIC_LOG_WARN("Inspector") << "No hit zone could be made of this skeleton's bones; the list is left as it is." << std::endl;
            }
            ImGui::EndDisabled();
            ImGui::TextDisabled("Generate replaces the list: a capsule on each bone, to be tuned.");
        }
    }

    ImGui::Spacing();

    // 8. LightComponent
    if (registry.all_of<LightComponent>(entity)) {
        if (removableHeader<LightComponent>("Light", registry, entity)) {
            auto& light = registry.get<LightComponent>(entity);

            static const char* kTypes[] = { "Directional", "Point", "Spot" };
            ImGui::Combo("Type", &light.type, kTypes, IM_ARRAYSIZE(kTypes));

            if (light.type == static_cast<int>(LightType::Directional)) {
                Theme::DrawVec3Control("Direction", light.direction, 0.0f);
                ImGui::TextDisabled("Points toward the light.");
                ImGui::Checkbox("Casts Shadow", &light.castsShadow);
                ImGui::TextDisabled("Only the first shadow-casting directional light casts.");
            } else if (light.type == static_cast<int>(LightType::Spot)) {
                ImGui::TextDisabled("Position comes from the Transform; the cone "
                                    "points along Direction.");
                Theme::DrawVec3Control("Direction", light.direction, 0.0f);
                ImGui::DragFloat("Range", &light.range, 0.5f, 0.5f, 200.0f);

                float innerDegrees = glm::degrees(light.innerAngle);
                float outerDegrees = glm::degrees(light.outerAngle);
                if (ImGui::SliderFloat("Inner Angle", &innerDegrees, 0.5f, 89.0f, "%.1f deg")) {
                    light.innerAngle = glm::radians(innerDegrees);
                }
                if (ImGui::SliderFloat("Outer Angle", &outerDegrees, 0.5f, 89.0f, "%.1f deg")) {
                    light.outerAngle = glm::radians(outerDegrees);
                }
                ImGui::TextDisabled("Full brightness inside the inner angle, fading "
                                    "to nothing at the outer one.");

                ImGui::Checkbox("Casts Shadow", &light.castsShadow);
                ImGui::TextDisabled("The first %d spot lights that ask for a shadow get one.",
                                    static_cast<int>(publishedLampBudget(registry).spot));
            } else {
                ImGui::TextDisabled("Position comes from the Transform.");
                ImGui::DragFloat("Range", &light.range, 0.5f, 0.5f, 200.0f);
                ImGui::Checkbox("Casts Shadow", &light.castsShadow);
                ImGui::TextDisabled("Cube shadow map. The first %d point lights that ask "
                                    "for one get it; the rest shine through walls.",
                                    static_cast<int>(publishedLampBudget(registry).point));
            }

            ImGui::ColorEdit3("Light Color", glm::value_ptr(light.color));
            ImGui::DragFloat("Intensity", &light.intensity, 0.05f, 0.0f, 50.0f);
            ImGui::ColorEdit3("Ambient Sky", glm::value_ptr(light.ambient));
            ImGui::ColorEdit3("Ambient Ground", glm::value_ptr(light.ambientGround));
            ImGui::TextDisabled("Ambient is hemispheric: sky above, bounce below.");
            ImGui::TextDisabled("Ambient is scene-wide; taken from the first light.");
        }
    }

    ImGui::Spacing();

    // 8a. ReflectionProbeComponent
    if (registry.all_of<ReflectionProbeComponent>(entity)) {
        if (removableHeader<ReflectionProbeComponent>("Reflection Probe", registry, entity)) {
            auto& probe = registry.get<ReflectionProbeComponent>(entity);

            ImGui::DragFloat3("Half Extent##probe", glm::value_ptr(probe.halfExtent), 0.1f,
                              0.0f, 500.0f);
            ImGui::TextDisabled("A box about this entity. Objects whose centre is inside "
                                "light from this probe instead of the scene.");

            char hdri[512] = {};
            const size_t length = std::min(probe.hdriPath.size(), sizeof(hdri) - 1);
            std::memcpy(hdri, probe.hdriPath.data(), length);
            if (ImGui::InputText("HDRI##probe", hdri, sizeof(hdri))) probe.hdriPath = hdri;

            ImGui::DragFloat("Intensity##probe", &probe.intensity, 0.05f, 0.0f, 20.0f);

            // What the renderer actually did with it, which is the only way to
            // see that a probe is over the slot cap rather than merely subtle.
            if (probe.resolvedSlot < 0) {
                ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.2f, 1.0f),
                                   "Not bound: no HDRI, or more probes than slots.");
            } else {
                ImGui::TextDisabled("Bound to slot %d.", probe.resolvedSlot);
            }
        }
    }

    ImGui::Spacing();

    // 8b. AnimatorComponent
    if (registry.all_of<AnimatorComponent>(entity)) {
        if (ImGui::CollapsingHeader("Animator", ImGuiTreeNodeFlags_DefaultOpen)) {
            auto& animator = registry.get<AnimatorComponent>(entity);

            // The clip used to be typed. An exporter decides what a clip is
            // called, so getting it right meant opening the .gltf in a text
            // editor - and a name that is one character out is indistinguishable
            // from a name that is right, because both leave the mesh in bind
            // pose.
            const auto* skin = registry.try_get<SkinnedMeshComponent>(entity);
            const std::vector<AnimationClip>* clips =
                (m_animationLibrary && skin) ? m_animationLibrary->GetClips(skin->skeletonID)
                                             : nullptr;

            if (clips && !clips->empty()) {
                // The preview names what is SET, not what resolves, so a name
                // that matches nothing stays on screen rather than being quietly
                // shown as the clip that would actually play.
                const char* preview =
                    animator.clipName.empty() ? "(first clip)" : animator.clipName.c_str();

                if (ImGui::BeginCombo("Clip", preview)) {
                    if (ImGui::Selectable("(first clip)", animator.clipName.empty())) {
                        animator.clipName.clear();
                        animator.warnedMissing = false;
                    }
                    for (const auto& clip : *clips) {
                        const bool selected = animator.clipName == clip.name;
                        if (ImGui::Selectable(clip.name.c_str(), selected)) {
                            animator.clipName = clip.name;
                            animator.warnedMissing = false;
                        }
                        if (selected) ImGui::SetItemDefaultFocus();
                    }
                    ImGui::EndCombo();
                }

                // A combo writes only when something is chosen, which is what
                // keeps a name the rig does not have. Snapping an unmatched name
                // to the first clip would be scene data loss on load - the rig
                // is resolved a frame or two after the scene is read, and the
                // panel does not know the difference between "wrong" and "not
                // resolved yet".
                if (!animator.clipName.empty() &&
                    !m_animationLibrary->FindClip(skin->skeletonID, animator.clipName)) {
                    ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.40f, 1.0f),
                                       "'%s' is not a clip in this rig - it is kept, not played.",
                                       animator.clipName.c_str());
                }
            } else {
                // No rig resolved yet, so there is nothing to pick from. The
                // text box stays, because naming a clip BEFORE the rig arrives
                // is the only way to set one on an entity whose mesh has not
                // loaded - and removing it would make that impossible rather
                // than merely awkward.
                char clipBuffer[64];
                std::snprintf(clipBuffer, sizeof(clipBuffer), "%s", animator.clipName.c_str());
                if (ImGui::InputText("Clip", clipBuffer, sizeof(clipBuffer))) {
                    animator.clipName = clipBuffer;
                    animator.warnedMissing = false;
                }
                ImGui::TextDisabled("No rig loaded, so there is nothing to pick from yet.");
            }
            ImGui::TextDisabled("Empty plays the file's first clip.");

            if (const auto* graph = registry.try_get<AnimationGraphComponent>(entity); graph != nullptr && !graph->graphPath.empty()) {
                ImGui::TextDisabled("Its animation graph poses it: Clip, Loop, Blend and Time are not used.");
            }
            ImGui::Checkbox("Playing", &animator.playing);
            ImGui::SameLine();
            ImGui::Checkbox("Loop", &animator.loop);
            ImGui::DragFloat("Speed", &animator.speed, 0.05f, -4.0f, 4.0f);
            ImGui::Checkbox("Simulated (on the tick)", &animator.simulated);
            ImGui::TextDisabled("Its pose is part of the simulation: hashed, saved and replayed.");
            ImGui::DragFloat("Blend", &animator.blendDuration, 0.01f, 0.0f, 2.0f, "%.2f s");
            ImGui::TextDisabled("Cross-fade when the clip changes. 0 snaps.");
            ImGui::DragFloat("Start phase", &animator.startPhase, 0.005f, 0.0f, 1.0f, "%.2f");
            ImGui::Checkbox("Keep phase", &animator.keepPhase);
            ImGui::TextDisabled("Where a new clip starts: this fraction of it, or the outgoing clip's.");
            if (animator.blendRemaining > 0.0f) {
                ImGui::TextDisabled("Blending from '%s' (%.2fs left)",
                                    animator.blendFromClip.c_str(),
                                    static_cast<double>(animator.blendRemaining));
            }

            // Scrubbable in edit mode. Poses are evaluated every frame whatever
            // the play state, so dragging this shows the pose immediately rather
            // than only once the scene is running.
            ImGui::DragFloat("Time", &animator.time, 0.01f, 0.0f, 120.0f);

            if (skin) {
                ImGui::TextDisabled("Rig: %zu joints", skin->jointMatrices.size());
            } else {
                ImGui::TextDisabled("No rig: this mesh has no glTF skin.");
            }
        }
    }

    ImGui::Spacing();

    // 8b'. AnimationGraphComponent (HP13): its lists are in editor/AnimationGraphInspector.cpp.
    if (registry.all_of<AnimationGraphComponent>(entity)) {
        if (removableHeader<AnimationGraphComponent>("Animation Graph", registry, entity)) {
            AnimationGraphInspector::Draw(registry, entity, m_animationLibrary);
        }
        ImGui::Spacing();
    }

    // 8b". Root motion (HP6, core/RootMotion.hpp) and inverse kinematics (core/InverseKinematics.hpp), on the rig this entity poses.
    const Skeleton* rig = nullptr;
    if (const auto* skin = registry.try_get<SkinnedMeshComponent>(entity); skin != nullptr && m_animationLibrary) {
        rig = m_animationLibrary->GetSkeleton(skin->skeletonID);
    }
    if (registry.all_of<RootMotionComponent>(entity)) {
        if (removableHeader<RootMotionComponent>("Root Motion", registry, entity)) {
            auto& motion = registry.get<RootMotionComponent>(entity);
            if (const auto* animator = registry.try_get<AnimatorComponent>(entity); animator == nullptr || !animator->simulated) {
                ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.2f, 1.0f), "This needs an Animator that is Simulated: without one nothing moves.");
            }
            JointField("Root Joint", motion.joint, rig, "(the skeleton's root)");
            ImGuiFieldVisitor visitor(registry);
            visitor.Entity("Body", motion.body);
            ImGui::TextDisabled("Empty moves this entity's parent in the hierarchy, or this entity without one.");
            ImGui::Checkbox("Move the Body", &motion.apply);
            ImGui::Checkbox("Turn", &motion.turn);
            ImGui::Checkbox("Vertical", &motion.vertical);
            ImGui::Checkbox("Use Gravity", &motion.useGravity);
            ImGui::Checkbox("From Graph", &motion.fromGraph);
            ImGui::TextDisabled("Without From Graph, an animator that an Animation Graph drives gives no root motion.");
            ImGui::TextDisabled("Vertical motion adds to gravity: a climb or a scripted jump wants Use Gravity off.");
            ImGui::TextDisabled("Last tick: %.3f, %.3f, %.3f m; turned %.1f degrees", motion.motion.x, motion.motion.y, motion.motion.z,
                                glm::degrees(motion.turned));
        }
        ImGui::Spacing();
    }
    if (registry.all_of<IKComponent>(entity)) {
        if (removableHeader<IKComponent>("Inverse Kinematics", registry, entity)) {
            auto& ik = registry.get<IKComponent>(entity);
            ImGui::TextDisabled("The picture only: the tick's joints, hit zones and the state hash do not see it.");
            static const char* kTypes[] = {"Two Bone", "Look At", "Aim"};
            int remove = -1;
            for (std::size_t i = 0; i < ik.chains.size(); ++i) {
                IKChain& chain = ik.chains[i];
                const std::string header = "Chain " + std::to_string(i) + "##ik";
                const bool shown = ImGui::TreeNode(header.c_str());
                ImGui::SameLine();
                ImGui::TextDisabled("%s, %s", chain.joint.empty() ? "(no joint)" : chain.joint.c_str(), kTypes[static_cast<int>(chain.type)]);
                if (!shown) continue;
                int type = static_cast<int>(chain.type);
                if (ImGui::Combo("Type", &type, kTypes, IM_ARRAYSIZE(kTypes))) chain.type = static_cast<IKType>(type);
                JointField(chain.type == IKType::TwoBone ? "End Joint" : "Joint", chain.joint, rig);
                if (chain.type == IKType::Aim) JointField("Tip", chain.tip, rig);
                ImGuiFieldVisitor visitor(registry);
                visitor.Entity("Target", chain.target);
                if (chain.target.id == EntityIds::kNone) ImGui::DragFloat3("Point", &chain.point.x, 0.01f);
                if (chain.type == IKType::TwoBone) ImGui::DragFloat3("Pole", &chain.pole.x, 0.01f);
                if (chain.type == IKType::LookAt) ImGui::DragFloat3("Axis", &chain.axis.x, 0.01f);
                ImGui::SliderFloat("Weight", &chain.weight, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
                if (chain.type != IKType::TwoBone) {
                    ImGui::DragFloat("Max Angle", &chain.maxAngleDegrees, 1.0f, 0.0f, 180.0f, "%.0f", ImGuiSliderFlags_AlwaysClamp);
                }
                if (ImGui::SmallButton("Remove Chain")) remove = static_cast<int>(i);
                ImGui::TreePop();
            }
            if (remove >= 0) ik.chains.erase(ik.chains.begin() + remove);
            ImGui::BeginDisabled(ik.chains.size() >= kMaxIKChains);
            if (ImGui::Button("Add Chain##ik")) ik.chains.emplace_back();
            ImGui::EndDisabled();
        }
        ImGui::Spacing();
    }
    if (registry.all_of<FootIKComponent>(entity)) {
        if (removableHeader<FootIKComponent>("Foot IK", registry, entity)) {
            auto& feet = registry.get<FootIKComponent>(entity);
            ImGui::TextDisabled("Feet on the ground a ray finds, in the picture only.");
            JointField("Hips", feet.hips, rig, "(leave them)");
            int remove = -1;
            for (std::size_t i = 0; i < feet.feet.size(); ++i) {
                ImGui::PushID(static_cast<int>(i));
                JointField("Foot", feet.feet[i], rig);
                ImGui::SameLine();
                if (ImGui::SmallButton("Remove")) remove = static_cast<int>(i);
                ImGui::PopID();
            }
            if (remove >= 0) feet.feet.erase(feet.feet.begin() + remove);
            ImGui::BeginDisabled(feet.feet.size() >= kMaxIKFeet);
            if (ImGui::Button("Add Foot##footik")) feet.feet.emplace_back();
            ImGui::EndDisabled();
            ImGui::DragFloat("Ground Height", &feet.ground, 0.01f);
            ImGui::DragFloat("Max Step", &feet.maxStep, 0.01f, 0.0f, 10.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
            ImGui::DragFloat("Max Drop", &feet.maxDrop, 0.01f, 0.0f, 10.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
            ImGui::DragFloat3("Knee Pole##footik", &feet.pole.x, 0.01f);
            ImGui::InputScalar("Layers", ImGuiDataType_U32, &feet.layerMask, nullptr, nullptr, "%08X", ImGuiInputTextFlags_CharsHexadecimal);
            ImGui::SliderFloat("Weight##footik", &feet.weight, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        }
        ImGui::Spacing();
    }

    // 8b2. A ragdoll (HP8, core/RagdollSystem.hpp): how this character ragdolls when the game asks. A character without the component ragdolls
    // with the defaults and a definition made from its rig.
    if (registry.all_of<RagdollComponent>(entity)) {
        if (removableHeader<RagdollComponent>("Ragdoll", registry, entity)) {
            auto& ragdoll = registry.get<RagdollComponent>(entity);
            InputStdString("Definition##ragdoll", ragdoll.definitionPath);
            if (ragdoll.definitionPath.empty()) {
                ImGui::TextDisabled("Empty: a definition is made from the rig.");
            } else if (const std::string error = RagdollLibrary::For(registry).ErrorOf(ragdoll.definitionPath); !error.empty()) {
                ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.2f, 1.0f), "%s", error.c_str());
            }
            const auto* mesh = registry.try_get<MeshComponent>(entity);
            ImGui::BeginDisabled(rig == nullptr || mesh == nullptr || !ragdoll.definitionPath.empty());
            if (ImGui::Button("Write Generated Definition##ragdoll")) {
                const std::string path = std::filesystem::path(mesh->filePath).replace_extension(".ragdoll").generic_string();
                std::string error;
                if (Ragdoll::SaveGenerated(*rig, path, error)) {
                    ragdoll.definitionPath = path;
                } else {
                    SUPERSONIC_LOG_WARN("Inspector") << "No ragdoll definition written: " << error << std::endl;
                }
            }
            ImGui::EndDisabled();
            ImGui::InputScalar("Layer##ragdoll", ImGuiDataType_U32, &ragdoll.layer, nullptr, nullptr, "%08X", ImGuiInputTextFlags_CharsHexadecimal);
            ImGui::InputScalar("Collides With##ragdoll", ImGuiDataType_U32, &ragdoll.collidesWith, nullptr, nullptr, "%08X",
                               ImGuiInputTextFlags_CharsHexadecimal);
            ImGui::Checkbox("Self Collide##ragdoll", &ragdoll.selfCollide);
            ImGui::DragFloat("Freeze After (s)##ragdoll", &ragdoll.freezeAfter, 0.1f, 0.0f, 120.0f, "%.1f", ImGuiSliderFlags_AlwaysClamp);
            ImGui::DragFloat("Rest Distance##ragdoll", &ragdoll.restDistance, 0.005f, 0.0f, 1.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
            ImGui::DragFloat("Limit Frequency##ragdoll", &ragdoll.limitFrequency, 0.5f, 0.0f, 60.0f, "%.1f", ImGuiSliderFlags_AlwaysClamp);
        }
        if (const auto* state = registry.try_get<RagdollStateComponent>(entity)) {
            if (state->frozen) ImGui::TextDisabled("A ragdoll, frozen in its pose.");
            else ImGui::TextDisabled("A ragdoll of %d bodies.", static_cast<int>(state->links.size()));
        }
        ImGui::Spacing();
    }

    // 8b. UINavigationNeighboursComponent (S14): where each direction goes from this element, when the geometry's answer is not the wanted one.
    if (registry.all_of<UINavigationNeighboursComponent>(entity)) {
        if (removableHeader<UINavigationNeighboursComponent>("HUD Focus Neighbours", registry, entity)) {
            auto& named = registry.get<UINavigationNeighboursComponent>(entity);
            ImGuiFieldVisitor visitor(registry);
            visitor.Entity("Up", named.up);
            visitor.Entity("Down", named.down);
            visitor.Entity("Left", named.left);
            visitor.Entity("Right", named.right);
            ImGui::TextDisabled("An empty direction, or one that cannot be focused, goes by the layout. Itself holds the focus.");
        }
    }

    // 8c. BoneAttachComponent (S18): a socket. The prop rides a named joint of a skinned entity's skeleton, on the PRESENTATION
    // side only (core/SocketSystem.hpp): where the model's hand is drawn, never where the simulation puts it.
    if (registry.all_of<BoneAttachComponent>(entity)) {
        if (removableHeader<BoneAttachComponent>("Bone Attach", registry, entity)) {
            auto& attach = registry.get<BoneAttachComponent>(entity);

            ImGuiFieldVisitor visitor(registry);
            visitor.Entity("Skinned Entity", attach.skinned);
            ImGui::TextDisabled("Empty follows this entity's parent in the hierarchy (the form for a prefab).");

            // The same target SocketSystem::Apply resolves, so the list below is the skeleton the joint will be looked up in.
            entt::entity target = entt::null;
            if (attach.skinned.id != EntityIds::kNone) {
                target = attach.skinned.Resolve(registry);
            } else if (const auto* hierarchy = registry.try_get<HierarchyComponent>(entity)) {
                target = hierarchy->parent;
            }
            const Skeleton* skeleton = nullptr;
            if (target != entt::null && registry.valid(target) && m_animationLibrary) {
                if (const auto* skin = registry.try_get<SkinnedMeshComponent>(target)) {
                    skeleton = m_animationLibrary->GetSkeleton(skin->skeletonID);
                }
            }

            if (skeleton != nullptr && !skeleton->joints.empty()) {
                // The preview names what is SET, not what resolves, so a joint the rig does not have stays on screen and is flagged,
                // rather than being quietly shown as another (the rig can arrive a frame or two after the scene is read).
                const char* preview = attach.joint.empty() ? "(none)" : attach.joint.c_str();
                if (ImGui::BeginCombo("Joint", preview)) {
                    for (size_t i = 0; i < skeleton->joints.size(); ++i) {
                        // A socket names its joint and the first of a name wins, so a joint with no name or a repeated one is listed (the rig
                        // as it is) but cannot be chosen, and every row has an id of its own (`##<index>`): two rows of one name would
                        // otherwise share one, and an empty one has nothing to click.
                        const SocketSystem::JointChoice choice = SocketSystem::DescribeJoint(*skeleton, i);
                        const std::string& name = skeleton->joints[i].name;
                        const bool selected = choice.targetable && attach.joint == name;
                        const std::string label = choice.label + "##joint" + std::to_string(i);
                        if (ImGui::Selectable(label.c_str(), selected, choice.targetable ? 0 : ImGuiSelectableFlags_Disabled) && choice.targetable) attach.joint = name;
                        if (selected) ImGui::SetItemDefaultFocus();
                    }
                    ImGui::EndCombo();
                }
                if (SocketSystem::FindJoint(*skeleton, attach.joint) < 0) {
                    ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.40f, 1.0f), "'%s' is not a joint of this skeleton: the prop stays where its transform puts it.",
                                       attach.joint.c_str());
                }
            } else {
                // Nothing to pick from (no target, no rig yet): the text box stays, because naming a joint BEFORE the rig arrives is the
                // only way to set one on an entity whose mesh has not loaded.
                InputStdString("Joint", attach.joint);
                ImGui::TextDisabled(target == entt::null || !registry.valid(target) ? "No skinned entity to follow yet."
                                                                                      : "No rig loaded on the entity it follows, so there is nothing to pick from yet.");
            }

            Theme::DrawVec3Control("Offset Position", attach.offsetPosition, 0.0f);
            // Written back only when edited, for the reason the Transform's rotation is (degrees and back every frame is a rounding error that records as an edit).
            glm::vec3 offsetDegrees = glm::degrees(attach.offsetRotation);
            if (Theme::DrawVec3Control("Offset Rotation", offsetDegrees, 0.0f)) attach.offsetRotation = glm::radians(offsetDegrees);
            Theme::DrawVec3Control("Offset Scale", attach.offsetScale, 1.0f);
            ImGui::TextDisabled("In the joint's space. This entity's Transform is not read while it is attached.");
            ImGui::TextDisabled("Presentation only: it is where the model's joint is DRAWN this frame, so nothing simulated may read it.");
        }
    }

    ImGui::Spacing();

    // 8d. TweenComponent (S18), read only. A tween is something a script or a layer STARTED (ctx->animationEx, TweenSystem::Start),
    // not something a scene authors: it is not saved, not in a prefab and not in undo, and a Stop or a scene load discards it. So this
    // is a window onto what is running, and a tween you want gone is stopped by the code that started it. Drawn only while one runs.
    if (const auto* tweens = registry.try_get<TweenComponent>(entity); tweens != nullptr && !tweens->tweens.empty()) {
        if (ImGui::CollapsingHeader("Tweens (running)", ImGuiTreeNodeFlags_DefaultOpen)) {
            static const char* const kTargets[kTweenTargetCount] = {"Position", "Rotation", "Scale", "Material tint", "Ortho height", "State value"};
            static const char* const kLoops[kTweenLoopCount] = {"once", "loop", "ping-pong"};
            for (const Tween& tween : tweens->tweens) {
                const uint32_t target = static_cast<uint32_t>(tween.target);
                const uint32_t loop = static_cast<uint32_t>(tween.loop);
                ImGui::Text("#%u  %s%s%s", tween.id, target < kTweenTargetCount ? kTargets[target] : "?",
                            tween.target == TweenTarget::StateValue ? " '" : "", tween.target == TweenTarget::StateValue ? tween.name.c_str() : "");
                ImGui::TextDisabled("%s, %s, %.2f of %.2f s%s", Easing::Name(tween.easing), loop < kTweenLoopCount ? kLoops[loop] : "?",
                                    static_cast<double>(tween.elapsed), static_cast<double>(tween.duration), tween.finished ? ", finished" : "");
            }
            ImGui::TextDisabled("Started by a script or a layer, on the simulation tick. Not saved with the scene.");
        }
    }

    ImGui::Spacing();

    // 9. CameraComponent
    if (registry.all_of<CameraComponent>(entity)) {
        if (removableHeader<CameraComponent>("Camera Component", registry, entity)) {
            auto& camera = registry.get<CameraComponent>(entity);

            // THE PROJECTION, which nothing in the editor could set.
            //
            // CameraComponent has carried `projection` and `orthoHeight` since
            // 2D was contemplated - the matrix, the picking branch, the shadow
            // cascades and the serialisation are all there and all tested - and
            // this panel offered a field of view and nothing else. So the only
            // way to author a 2D camera was to close the editor and write
            // "Orthographic": true into the scene file by hand.
            //
            // The two controls are exclusive because the two numbers are: `fov`
            // means nothing to a box and `orthoHeight` means nothing to a
            // pyramid, and showing a live slider for whichever one is currently
            // inert is how somebody spends ten minutes dragging a control that
            // cannot move anything.
            int projection = camera.isOrthographic() ? 1 : 0;
            if (ImGui::Combo("Projection", &projection, "Perspective\0Orthographic\0")) {
                camera.projection = projection == 1
                                        ? CameraComponent::Projection::Orthographic
                                        : CameraComponent::Projection::Perspective;
            }

            if (camera.isOrthographic()) {
                ImGui::DragFloat("Ortho Height", &camera.orthoHeight, 0.1f, 0.05f, 5000.0f);
                if (ImGui::IsItemHovered()) {
                    ImGui::SetTooltip("World units the viewport spans vertically. "
                                      "Width follows from the aspect ratio, so a wider "
                                      "window shows more world rather than stretching it.");
                }
            } else {
                ImGui::DragFloat("Field of View", &camera.fov, 0.5f, 10.0f, 120.0f);
            }

            ImGui::DragFloat("Near Plane", &camera.nearPlane, 0.01f, 0.001f, 10.0f);
            ImGui::DragFloat("Far Plane", &camera.farPlane, 1.0f, 10.0f, 1000.0f);
            Theme::DrawVec3Control("Cam Position", camera.position, 0.0f);
            ImGui::DragFloat("Move Speed", &camera.movementSpeed, 0.1f, 0.1f, 100.0f);

            // Nothing wrote isPrimary before this, so which camera play mode
            // rendered through was decided by EnTT pool order - and therefore
            // changed on Play, Stop and undo. Exclusive by construction: there is
            // no useful meaning to two primaries.
            bool primary = camera.isPrimary;
            if (ImGui::Checkbox("Primary Camera", &primary)) {
                if (primary) {
                    for (auto other : registry.view<CameraComponent>()) {
                        registry.get<CameraComponent>(other).isPrimary = (other == entity);
                    }
                } else {
                    camera.isPrimary = false;
                }
            }
            if (!camera.isPrimary) {
                ImGui::TextDisabled("Play mode renders through the primary camera.");
            }

            // The off switch, and the only place a game gets to throw it: a
            // scene is authored here and packaged as it stands, so this
            // checkbox IS the shipped answer.
            ImGui::Checkbox("Fly Controls", &camera.flyControlsEnabled);
            if (camera.flyControlsEnabled) {
                ImGui::TextDisabled("W/A/S/D, Space, Shift and right-drag fly this camera in Play.");
                ImGui::TextDisabled("Turn off for a game that binds those keys - the defaults do.");
            }

            // HP2: whether the camera counts, and what it draws over the main one (core/CameraViews.hpp; the Cameras window lists the roles).
            ImGui::Checkbox("Enabled##camera", &camera.enabled);
            int priority = static_cast<int>(camera.priority);
            if (ImGui::DragInt("Priority##camera", &priority, 0.1f, -1000, 1000)) camera.priority = static_cast<int32_t>(priority);
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("The primary of highest priority is the main camera; the others drawn over it are drawn lowest first.");
            }
            int clearMode = static_cast<int>(camera.clearMode);
            if (ImGui::Combo("Clear Mode##camera", &clearMode, "Colour\0Depth Only\0None\0")) {
                camera.clearMode = static_cast<CameraClearMode>(clearMode);
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Depth Only and None draw over the main camera's picture, from its pose, through this lens (a view-model).\n"
                                  "Depth Only clears the depth first, so nothing in the world cuts it off. Colour is not drawn unless it is the main one.");
            }
            drawLayerMask("Layer Mask##camera", "Layer Mask", camera.renderLayerMask);

            // HP3: the camera draws a picture of its own (core/RenderTextures.hpp) and not the screen. The name is committed on Enter or on leaving the box, as a path is:
            // every prefix of it would otherwise be a picture made and thrown away.
            std::string target(camera.targetTexture.view());
            if (drawPathBox("Target Texture##camera", target)) camera.targetTexture = target;
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Names a render texture; empty draws to the screen. A material or a HUD image shows it as rt:<name>.");
            }
            if (!camera.targetTexture.empty()) {
                if (!RenderTextures::ValidName(camera.targetTexture)) {
                    ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.2f, 1.0f), "Letters, digits, '_', '-' and '.', at most %d: nothing is drawn.",
                                       static_cast<int>(RenderTextures::kMaxNameLength));
                }
                const auto pixels = [](const char* label, uint32_t& value, int lowest, int highest) {
                    int edited = static_cast<int>(value);
                    if (ImGui::DragInt(label, &edited, 1.0f, lowest, highest, "%d", ImGuiSliderFlags_AlwaysClamp)) value = static_cast<uint32_t>(edited);
                };
                pixels("Target Width##camera", camera.targetWidth, static_cast<int>(RenderTextures::kMinSide), static_cast<int>(RenderTextures::kMaxSide));
                pixels("Target Height##camera", camera.targetHeight, static_cast<int>(RenderTextures::kMinSide), static_cast<int>(RenderTextures::kMaxSide));
                pixels("Target Interval##camera", camera.targetInterval, 1, 3600);
                ImGui::Checkbox("Target Follows Main##camera", &camera.targetFollowsMain);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Drawn from the main view's pose through this camera's lens: a scope.");
                // The preview is a UI command drawing the picture, which is what keeps it drawn while the camera is inspected.
                const auto* resolve = registry.ctx().find<UIImageResolver>();
                const UIImageInfo shown = resolve != nullptr && *resolve && RenderTextures::ValidName(camera.targetTexture)
                                              ? (*resolve)(std::string(RenderTextures::kPrefix).append(camera.targetTexture.view()))
                                              : UIImageInfo{};
                if (shown.texture != 0 && shown.size.x > 0.0f && shown.size.y > 0.0f) {
                    const float width = std::min(256.0f, std::max(ImGui::GetContentRegionAvail().x, 16.0f));
                    ImGui::Image(static_cast<ImTextureID>(shown.texture), ImVec2(width, width * shown.size.y / shown.size.x));
                } else {
                    ImGui::TextDisabled("No picture: none yet, or over the budget (the log says).");
                }
            }
        }
    }

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    // UITextComponent
    if (registry.all_of<UITextComponent>(entity)) {
        if (removableHeader<UITextComponent>("HUD Text", registry, entity)) {
            auto& text = registry.get<UITextComponent>(entity);

            // Fixed buffer with an explicit copy back, matching how the tag
            // field works: ImGui writes into the buffer, not the std::string.
            char buffer[256];
            std::snprintf(buffer, sizeof(buffer), "%s", text.text.c_str());
            if (ImGui::InputText("Text", buffer, sizeof(buffer))) {
                text.text = buffer;
            }
            drawTextKey(registry, "textKey##text", text.textKey, text.args);

            drawAnchorCombo("Anchor", text.anchor);
            ImGui::DragFloat2("Offset", glm::value_ptr(text.offset), 1.0f, -4000.0f, 4000.0f);
            ImGui::DragFloat("Font Size", &text.fontSize, 0.5f, 4.0f, 300.0f);
            drawFontCombo("Font", text.font);
            ImGui::ColorEdit4("Text Color", glm::value_ptr(text.color));
            ImGui::DragFloat("Wrap Width", &text.wrapWidth, 1.0f, 0.0f, 4000.0f);
            ImGui::TextDisabled(text.wrapWidth > 0.0f
                                    ? "Breaks between words at this width. A stack gives the "
                                      "label the height the wrap decides."
                                    : "Zero is one line, however long. Set a width for a "
                                      "briefing, a tooltip or anything with sentences in it.");
            // HU5 (core/UIText.hpp): what does not fit, and which way it reads.
            const char* overflowNames[] = {"Visible", "Clip", "Ellipsis", "Shrink To Fit"};
            int overflow = static_cast<int>(text.overflow);
            if (ImGui::Combo("Overflow", &overflow, overflowNames, IM_ARRAYSIZE(overflowNames))) text.overflow = static_cast<UIText::Overflow>(overflow);
            ImGui::DragFloat("Max Width", &text.maxWidth, 1.0f, 0.0f, 4000.0f);
            ImGui::DragInt("Max Lines", &text.maxLines, 0.1f, 0, 100);
            if (text.overflow == UIText::Overflow::ShrinkToFit) ImGui::DragFloat("Smallest Scale", &text.minFontScale, 0.01f, 0.1f, 1.0f);
            const char* paragraphNames[] = {"Start", "Left", "Center", "Right", "End"};
            int paragraph = static_cast<int>(text.paragraphAlign);
            if (ImGui::Combo("Paragraph Align", &paragraph, paragraphNames, IM_ARRAYSIZE(paragraphNames))) text.paragraphAlign = static_cast<UIText::Align>(paragraph);
            drawDirectionCombo("Direction", text.direction);
            ImGui::Checkbox("World Space", &text.worldSpace);
            ImGui::TextDisabled("Follows the entity's point in the world (a name plate, a damage "
                                "number) instead of hanging from a screen edge.");
            const char* alignNames[] = {"Left", "Center", "Right"};
            int align = static_cast<int>(text.align);
            if (ImGui::Combo("Align", &align, alignNames, IM_ARRAYSIZE(alignNames))) {
                text.align = static_cast<UITextComponent::Align>(align);
            }
            ImGui::TextDisabled("For a world-space label: which edge meets its point. "
                                "Screen text is placed by its anchor.");
            ImGui::Checkbox("Drop Shadow", &text.shadow);
            ImGui::SameLine();
            ImGui::Checkbox("Visible##text", &text.visible);
            ImGui::TextDisabled("Sizes are authored at 1080p and scale with the window.");
        }
    }

    ImGui::Spacing();

    // UIPanelComponent
    if (registry.all_of<UIPanelComponent>(entity)) {
        if (removableHeader<UIPanelComponent>("HUD Panel", registry, entity)) {
            auto& panel = registry.get<UIPanelComponent>(entity);

            drawAnchorCombo("Anchor##panel", panel.anchor);
            ImGui::DragFloat2("Offset##panel", glm::value_ptr(panel.offset), 1.0f, -4000.0f, 4000.0f);
            ImGui::DragFloat2("Size", glm::value_ptr(panel.size), 1.0f, 1.0f, 4000.0f);
            ImGui::ColorEdit4("Fill Color", glm::value_ptr(panel.color));
            ImGui::DragFloat("Corner Radius", &panel.cornerRadius, 0.5f, 0.0f, 64.0f);
            ImGui::SliderFloat("Fill", &panel.fill, 0.0f, 1.0f);
            ImGui::TextDisabled("Fill turns the panel into a bar; 1 is a plain rectangle.");
            ImGui::Checkbox("Draw Track", &panel.drawTrack);
            if (panel.drawTrack) {
                ImGui::ColorEdit4("Track Color", glm::value_ptr(panel.trackColor));
            }
            ImGui::Checkbox("Fill Width", &panel.fillWidth);
            ImGui::SameLine();
            ImGui::Checkbox("Fill Height", &panel.fillHeight);
            ImGui::TextDisabled("Spread across the screen on that axis, whatever the");
            ImGui::TextDisabled("screen is - a menu background, the dim behind a modal,");
            ImGui::TextDisabled("the strip a bottom bar sits on. The other axis keeps");
            ImGui::TextDisabled("its anchor and size.");

            ImGui::Checkbox("Clips Children", &panel.clipsChildren);
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip(
                    "Confine every descendant to this rectangle, at draw AND at hit test.\n\n"
                    "Without it an element whose contents outgrow their box paints over\n"
                    "the neighbouring panel - a long name, a six-figure count, a list with\n"
                    "one row too many.\n\n"
                    "This is also the half of a scroll view the engine cannot express\n"
                    "otherwise: moving the rows up is arithmetic a game can already do,\n"
                    "but without a clip they are simply drawn above the panel instead.\n\n"
                    "Nested clips intersect, and a row clipped out of sight takes no\n"
                    "click - which is the half that would otherwise be invisible until\n"
                    "somebody presses empty space and a button fires.");
            }

            ImGui::Checkbox("Blocks Game##panel", &panel.blocksGame);
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip(
                    "Whether a tap on this panel is the UI's alone and never the game's\n"
                    "(ViewportInfo::pointerOverGame is false while it is).\n\n"
                    "Off by default: a panel is decoration, and a health bar must not eat\n"
                    "the taps meant for the world under it. Turn it on for the dim behind a\n"
                    "modal. Either way the panel still covers a button on a lower layer.");
            }
            ImGui::Checkbox("Visible##panel", &panel.visible);
        }
    }

    ImGui::Spacing();

    // UIShapeComponent
    if (registry.all_of<UIShapeComponent>(entity)) {
        if (removableHeader<UIShapeComponent>("HUD Shape", registry, entity)) {
            auto& shape = registry.get<UIShapeComponent>(entity);

            const char* kinds[] = { "Ring", "Disc", "Line" };
            int kind = static_cast<int>(shape.kind);
            if (ImGui::Combo("Kind", &kind, kinds, IM_ARRAYSIZE(kinds))) {
                shape.kind = static_cast<UIShapeComponent::Kind>(kind);
            }

            ImGui::Checkbox("World Space##shape", &shape.worldSpace);
            if (shape.worldSpace) {
                ImGui::TextDisabled("Drawn where this entity is, projected through the");
                ImGui::TextDisabled("camera. Needs a transform; parent it to what it marks.");
            } else {
                drawAnchorCombo("Anchor##shape", shape.anchor);
            }
            ImGui::DragFloat2("Offset##shape", glm::value_ptr(shape.offset), 1.0f, -4000.0f, 4000.0f);

            if (shape.kind == UIShapeComponent::Kind::Line) {
                ImGui::DragFloat3("Endpoint", glm::value_ptr(shape.endpoint), 0.05f);
                ImGui::TextDisabled("A world position when world space, otherwise an offset");
                ImGui::TextDisabled("in authored units from the start.");
            } else {
                ImGui::DragFloat("Radius", &shape.radius, 0.5f, 0.5f, 2000.0f);
                ImGui::DragInt("Segments", &shape.segments, 0.5f, 3, 256);
            }

            if (shape.kind != UIShapeComponent::Kind::Disc) {
                ImGui::DragFloat("Thickness", &shape.thickness, 0.1f, 0.1f, 64.0f);
            }

            ImGui::ColorEdit4("Color##shape", glm::value_ptr(shape.color));
            ImGui::TextDisabled("Sizes are authored units at 1080, like font size - so a");
            ImGui::TextDisabled("marker keeps its share of the screen at any resolution.");
            ImGui::Checkbox("Visible##shape", &shape.visible);
        }
    }

    ImGui::Spacing();

    // UIImageComponent (S13): a picture named by path.
    if (registry.all_of<UIImageComponent>(entity)) {
        if (removableHeader<UIImageComponent>("HUD Image", registry, entity)) {
            auto& image = registry.get<UIImageComponent>(entity);

            char pathBuffer[512] = {};
            const size_t pathLength = std::min(image.path.size(), sizeof(pathBuffer) - 1);
            std::memcpy(pathBuffer, image.path.data(), pathLength);
            // Applied when Enter is pressed or the box is left, and NOT at every key (the other path boxes here are, and cost nothing at that price): every prefix of a
            // path is a path the HUD would be drawn with, so typing "tests/ui/pixel8.png" asked the store for nineteen files that are not there, logged an error for each,
            // kept each failure for the rest of the session and had the asset watcher stat each of them every frame (the watcher never forgets a path). It is also one
            // undo step and not one per letter. (A probe of this exact pattern, with the buffer rebuilt from the component every frame, is in the review pass's evidence.)
            const bool pathEntered = ImGui::InputText("Path##image", pathBuffer, sizeof(pathBuffer), ImGuiInputTextFlags_EnterReturnsTrue);
            if (pathEntered || ImGui::IsItemDeactivatedAfterEdit()) {
                image.path = pathBuffer;
            }
            std::string droppedImage;
            if (acceptAssetDrop("SUPERSONIC_TEXTURE", droppedImage)) {
                image.path = droppedImage;
            }
            textDisabledWrapped(image.path.empty()
                                    ? "Drop a texture from the content browser here. With no path the image draws its generated handle (a minimap a game builds), "
                                      "which a saved scene cannot carry."
                                    : "How it is sampled is the FILE's: put \"Filter\": \"Nearest\" in the PNG's .meta for pixel art. There is no filter box here, so "
                                      "two users of one file cannot disagree.");

            drawAnchorCombo("Anchor##image", image.anchor);
            ImGui::DragFloat2("Offset##image", glm::value_ptr(image.offset), 1.0f, -4000.0f, 4000.0f);
            ImGui::DragFloat2("Size##image", glm::value_ptr(image.size), 1.0f, 0.0f, 8000.0f);
            ImGui::Checkbox("Fill Width##image", &image.fillWidth);
            ImGui::SameLine();
            ImGui::Checkbox("Fill Height##image", &image.fillHeight);
            ImGui::DragFloat2("UV Min##image", glm::value_ptr(image.uvMin), 0.005f, 0.0f, 1.0f);
            ImGui::DragFloat2("UV Max##image", glm::value_ptr(image.uvMax), 0.005f, 0.0f, 1.0f);
            ImGui::ColorEdit4("Tint##image", glm::value_ptr(image.tint));
            ImGui::DragFloat("Corner Radius##image", &image.cornerRadius, 0.5f, 0.0f, 200.0f);
            float border[4] = {image.border.left, image.border.top, image.border.right, image.border.bottom};
            if (ImGui::DragFloat4("Border (L T R B)##image", border, 0.5f, 0.0f, 2000.0f)) {
                image.border = UIImageComponent::Border{border[0], border[1], border[2], border[3], image.border.tiled};
            }
            ImGui::Checkbox("Tiled##image", &image.border.tiled);
            ImGui::DragFloat2("Texture Size##image", glm::value_ptr(image.textureSize), 1.0f, 0.0f, 16000.0f);
            textDisabledWrapped("The border is in TEXTURE pixels and is cut against the file's own size. Texture Size is an override for a generated image or a "
                                "file re-exported at another size; leave it at zero for a picture by path.");
            ImGui::Checkbox("Visible##image", &image.visible);
        }
    }

    ImGui::Spacing();

    // UIStackComponent
    if (registry.all_of<UIStackComponent>(entity)) {
        if (removableHeader<UIStackComponent>("HUD Stack", registry, entity)) {
            auto& stack = registry.get<UIStackComponent>(entity);

            ImGui::Checkbox("Horizontal", &stack.horizontal);
            ImGui::TextDisabled("Off is a column, on is a row. Children are whatever is");
            ImGui::TextDisabled("parented to this entity in the hierarchy.");
            drawAnchorCombo("Anchor##stack", stack.anchor);
            ImGui::DragFloat2("Offset##stack", glm::value_ptr(stack.offset), 1.0f, -4000.0f, 4000.0f);
            ImGui::DragFloat("Spacing##stack", &stack.spacing, 0.5f, 0.0f, 400.0f);
            ImGui::TextDisabled("The anchor places the whole block. A child in a stack");
            ImGui::TextDisabled("ignores its own anchor and offset.");
            ImGui::Checkbox("Visible##stack", &stack.visible);
        }
    }

    ImGui::Spacing();

    // UIOrderComponent
    if (registry.all_of<UIOrderComponent>(entity)) {
        if (removableHeader<UIOrderComponent>("HUD Order", registry, entity)) {
            auto& ordering = registry.get<UIOrderComponent>(entity);

            ImGui::DragInt("Order", &ordering.order, 0.2f, -1000, 1000);
            ImGui::TextDisabled("Position among siblings inside a stack, low first.");
            ImGui::DragInt("Layer", &ordering.layer, 0.2f, -1000, 1000);
            ImGui::TextDisabled("Which overlay it belongs to, low drawn first. A pause");
            ImGui::TextDisabled("menu over a HUD wants a higher number here.");
            ImGui::TextDisabled("Two fields because a menu's buttons need both: a rank");
            ImGui::TextDisabled("in the column AND the layer the whole menu is on.");
            ImGui::DragInt("Z", &ordering.z, 0.2f, -1000, 1000);
            ImGui::TextDisabled("Order within the layer, over the type order: low drawn first.");
        }
    }

    ImGui::Spacing();

    // UIButtonComponent
    if (registry.all_of<UIButtonComponent>(entity)) {
        if (removableHeader<UIButtonComponent>("HUD Button", registry, entity)) {
            auto& button = registry.get<UIButtonComponent>(entity);

            char buffer[128];
            std::snprintf(buffer, sizeof(buffer), "%s", button.label.c_str());
            if (ImGui::InputText("Label", buffer, sizeof(buffer))) {
                button.label = buffer;
            }
            drawTextKey(registry, "textKey##button", button.textKey, button.args);

            drawAnchorCombo("Anchor##button", button.anchor);
            ImGui::DragFloat2("Offset##button", glm::value_ptr(button.offset), 1.0f, -4000.0f, 4000.0f);
            ImGui::DragFloat2("Size##button", glm::value_ptr(button.size), 1.0f, 8.0f, 4000.0f);
            ImGui::DragFloat("Font Size##button", &button.fontSize, 0.5f, 4.0f, 300.0f);
            drawFontCombo("Font##button", button.font);
            ImGui::DragFloat("Corner Radius##button", &button.cornerRadius, 0.5f, 0.0f, 64.0f);
            // HU5: a caption wider than the button less ten units a side.
            const char* captionOverflow[] = {"Visible", "Clip", "Ellipsis", "Shrink To Fit"};
            int buttonOverflow = static_cast<int>(button.overflow);
            if (ImGui::Combo("Caption Overflow##button", &buttonOverflow, captionOverflow, IM_ARRAYSIZE(captionOverflow))) button.overflow = static_cast<UIText::Overflow>(buttonOverflow);
            drawDirectionCombo("Caption Direction##button", button.direction);

            ImGui::ColorEdit4("Normal", glm::value_ptr(button.color));
            ImGui::ColorEdit4("Hovered", glm::value_ptr(button.hoverColor));
            ImGui::ColorEdit4("Pressed", glm::value_ptr(button.pressColor));
            ImGui::ColorEdit4("Label Color", glm::value_ptr(button.textColor));

            // The pictures of its states (S14). All empty is the colour fill above; a state with no picture of its own draws the normal one.
            if (ImGui::TreeNode("Skin##button")) {
                drawImagePathField("Normal##skin", button.skin.normal);
                drawImagePathField("Hovered##skin", button.skin.hover);
                drawImagePathField("Pressed##skin", button.skin.pressed);
                drawImagePathField("Disabled##skin", button.skin.disabled);
                drawImagePathField("Focused##skin", button.skin.focused);
                float border[4] = {button.skin.border.left, button.skin.border.top, button.skin.border.right, button.skin.border.bottom};
                if (ImGui::DragFloat4("Border (L T R B)##skin", border, 0.5f, 0.0f, 2000.0f)) {
                    button.skin.border = UIImageComponent::Border{border[0], border[1], border[2], border[3], button.skin.border.tiled};
                }
                ImGui::Checkbox("Tiled##skin", &button.skin.border.tiled);
                ImGui::DragFloat2("Texture Size##skin", glm::value_ptr(button.skin.textureSize), 1.0f, 0.0f, 16000.0f);
                textDisabledWrapped("Drop a texture from the content browser on a box. How a file is sampled is its .meta's. The border is in TEXTURE pixels; Texture Size is "
                                    "an override and stays zero for the file's own size. The label is drawn over the picture, and a picture that cannot be read draws "
                                    "the colour fill.");
                ImGui::TreePop();
            }

            ImGui::Checkbox("Enabled", &button.enabled);
            ImGui::SameLine();
            ImGui::Checkbox("Visible##button", &button.visible);
            ImGui::Checkbox("Blocks Game##button", &button.blocksGame);
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip(
                    "On: a tap on this button is the UI's alone and the game under it\n"
                    "does not see it (ViewportInfo::pointerOverGame is false for it), and in\n"
                    "the editor a click on it does not pick the object behind it.\n"
                    "Off: the game sees the tap as well. A disabled button still blocks.");
            }

            // Live state, so it is obvious the button is actually reacting
            // rather than merely drawn.
            ImGui::TextDisabled("%s%s%s", button.hovered ? "hovered " : "",
                                button.pressed ? "pressed " : "",
                                (!button.hovered && !button.pressed) ? "idle" : "");
            ImGui::TextDisabled("Scripts read clicks through ctx->ui->wasClicked.");
        }
    }

    // UITextFieldComponent
    if (registry.all_of<UITextFieldComponent>(entity)) {
        if (removableHeader<UITextFieldComponent>("HUD Text Field", registry, entity)) {
            auto& field = registry.get<UITextFieldComponent>(entity);

            char buffer[256];
            std::snprintf(buffer, sizeof(buffer), "%s", field.text.c_str());
            if (ImGui::InputText("Text##field", buffer, sizeof(buffer))) {
                field.text = buffer;
                // The caret is a byte offset into the string that just changed
                // underneath it. Left alone it could point into the middle of a
                // character, or past the end.
                field.caret = static_cast<int>(field.text.size());
                field.caretAfter = true;
                field.selectionAnchor = -1;
            }

            std::snprintf(buffer, sizeof(buffer), "%s", field.placeholder.c_str());
            if (ImGui::InputText("Placeholder", buffer, sizeof(buffer))) {
                field.placeholder = buffer;
            }
            drawTextKey(registry, "textKey##field", field.textKey, field.args);
            drawDirectionCombo(field.bidiEditing ? "Direction##field" : "Placeholder Direction##field", field.direction);
            ImGui::Checkbox("Bidirectional Editing##field", &field.bidiEditing);
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Draws what is typed joined and in reading order, right to left where it is, with the caret and a selection on the screen.");
            }

            drawAnchorCombo("Anchor##field", field.anchor);
            ImGui::DragFloat2("Offset##field", glm::value_ptr(field.offset), 1.0f, -4000.0f, 4000.0f);
            ImGui::DragFloat2("Size##field", glm::value_ptr(field.size), 1.0f, 8.0f, 4000.0f);
            ImGui::DragFloat("Font Size##field", &field.fontSize, 0.5f, 4.0f, 300.0f);
            drawFontCombo("Font##field", field.font);
            ImGui::DragFloat("Corner Radius##field", &field.cornerRadius, 0.5f, 0.0f, 64.0f);
            ImGui::DragInt("Max Length", &field.maxLength, 1.0f, 0, 512);
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Characters, not bytes. 0 means no limit.");
            }

            ImGui::ColorEdit4("Background##field", glm::value_ptr(field.color));
            ImGui::ColorEdit4("Focused", glm::value_ptr(field.focusColor));
            ImGui::ColorEdit4("Border", glm::value_ptr(field.borderColor));
            ImGui::ColorEdit4("Focus Border", glm::value_ptr(field.focusBorderColor));
            ImGui::ColorEdit4("Text Color##field", glm::value_ptr(field.textColor));
            ImGui::ColorEdit4("Placeholder Color", glm::value_ptr(field.placeholderColor));

            ImGui::Checkbox("Enabled##field", &field.enabled);
            ImGui::SameLine();
            ImGui::Checkbox("Visible##field", &field.visible);
            ImGui::Checkbox("Blocks Game##field", &field.blocksGame);
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("On: a tap on this field is the UI's alone and the game under it does not see it.");
            }

            ImGui::TextDisabled("%s", field.focused ? "focused - typing goes here"
                                                    : "not focused");
            ImGui::TextDisabled("Scripts read it through ctx->ui->getText.");
        }
    }

    // UIToggleComponent (S14)
    if (registry.all_of<UIToggleComponent>(entity)) {
        if (removableHeader<UIToggleComponent>("HUD Toggle", registry, entity)) {
            auto& toggle = registry.get<UIToggleComponent>(entity);

            char buffer[128];
            std::snprintf(buffer, sizeof(buffer), "%s", toggle.label.c_str());
            if (ImGui::InputText("Label##toggle", buffer, sizeof(buffer))) {
                toggle.label = buffer;
            }
            drawTextKey(registry, "textKey##toggle", toggle.textKey, toggle.args);
            ImGui::Checkbox("Checked##toggle", &toggle.checked);
            ImGui::DragInt("Group##toggle", &toggle.group, 0.25f, 0, 1000);
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("0 is a checkbox. Toggles that share a number above 0 are a radio group: choosing one clears the rest.");
            }

            drawAnchorCombo("Anchor##toggle", toggle.anchor);
            ImGui::DragFloat2("Offset##toggle", glm::value_ptr(toggle.offset), 1.0f, -4000.0f, 4000.0f);
            ImGui::DragFloat2("Size##toggle", glm::value_ptr(toggle.size), 1.0f, 8.0f, 4000.0f);
            ImGui::DragFloat("Font Size##toggle", &toggle.fontSize, 0.5f, 4.0f, 300.0f);
            drawFontCombo("Font##toggle", toggle.font);
            drawDirectionCombo("Label Direction##toggle", toggle.direction);

            ImGui::ColorEdit4("Box##toggle", glm::value_ptr(toggle.boxColor));
            ImGui::ColorEdit4("Hovered##toggle", glm::value_ptr(toggle.hoverColor));
            ImGui::ColorEdit4("Pressed##toggle", glm::value_ptr(toggle.pressColor));
            ImGui::ColorEdit4("Mark##toggle", glm::value_ptr(toggle.checkColor));
            ImGui::ColorEdit4("Label Color##toggle", glm::value_ptr(toggle.textColor));

            drawImagePathField("On Picture##toggle", toggle.onImage);
            drawImagePathField("Off Picture##toggle", toggle.offImage);
            textDisabledWrapped("A picture is drawn over the box in place of the vector box and mark; with none, or one that cannot be read, the vector one is drawn.");

            ImGui::Checkbox("Enabled##toggle", &toggle.enabled);
            ImGui::SameLine();
            ImGui::Checkbox("Visible##toggle", &toggle.visible);
            ImGui::Checkbox("Blocks Game##toggle", &toggle.blocksGame);
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("On: a tap on this toggle is the UI's alone and the game under it does not see it.");
            }

            ImGui::TextDisabled("%s%s", toggle.hovered ? "hovered " : "", toggle.pressed ? "pressed" : (!toggle.hovered ? "idle" : ""));
            ImGui::TextDisabled("Scripts read it through ctx->widgets (S14).");
        }
    }

    // UISliderComponent (S14)
    if (registry.all_of<UISliderComponent>(entity)) {
        if (removableHeader<UISliderComponent>("HUD Slider", registry, entity)) {
            auto& slider = registry.get<UISliderComponent>(entity);

            ImGui::DragFloat("Value##slider", &slider.value, 0.01f);
            ImGui::DragFloat("Min##slider", &slider.minValue, 0.01f);
            ImGui::DragFloat("Max##slider", &slider.maxValue, 0.01f);
            ImGui::DragFloat("Step##slider", &slider.step, 0.005f, 0.0f, 1000000.0f);
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("The increment the value snaps to, from Min. 0 is continuous. A keyboard or pad step moves by it (0: a tenth of the range).");
            }
            ImGui::Checkbox("Horizontal##slider", &slider.horizontal);
            ImGui::SameLine();
            ImGui::TextDisabled("(vertical: the minimum is at the bottom)");

            drawAnchorCombo("Anchor##slider", slider.anchor);
            ImGui::DragFloat2("Offset##slider", glm::value_ptr(slider.offset), 1.0f, -4000.0f, 4000.0f);
            ImGui::DragFloat2("Size##slider", glm::value_ptr(slider.size), 1.0f, 8.0f, 4000.0f);

            ImGui::ColorEdit4("Track##slider", glm::value_ptr(slider.trackColor));
            ImGui::ColorEdit4("Fill##slider", glm::value_ptr(slider.fillColor));
            ImGui::ColorEdit4("Handle##slider", glm::value_ptr(slider.handleColor));
            ImGui::ColorEdit4("Handle Hovered##slider", glm::value_ptr(slider.handleHoverColor));

            drawImagePathField("Track Picture##slider", slider.trackImage);
            drawImagePathField("Fill Picture##slider", slider.fillImage);
            drawImagePathField("Handle Picture##slider", slider.handleImage);
            textDisabledWrapped("The fill picture is cropped to the filled part, not squashed. A picture that cannot be read draws the vector part.");

            ImGui::Checkbox("Enabled##slider", &slider.enabled);
            ImGui::SameLine();
            ImGui::Checkbox("Visible##slider", &slider.visible);
            ImGui::Checkbox("Blocks Game##slider", &slider.blocksGame);
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("On: a tap on this slider is the UI's alone and the game under it does not see it.");
            }

            ImGui::TextDisabled("%s", slider.dragging ? "dragging" : (slider.hovered ? "hovered" : "idle"));
            ImGui::TextDisabled("Scripts read it through ctx->widgets (S14).");
        }
    }

    // The on-screen controls (HU14)
    if (registry.all_of<UIVirtualStickComponent>(entity)) {
        if (removableHeader<UIVirtualStickComponent>("Touch Stick", registry, entity)) {
            auto& stick = registry.get<UIVirtualStickComponent>(entity);
            const auto text = [](const char* label, std::string& value) {
                char buffer[96];
                std::snprintf(buffer, sizeof(buffer), "%s", value.c_str());
                if (ImGui::InputText(label, buffer, sizeof(buffer))) value = buffer;
            };
            text("Name##stick", stick.name);
            text("Axis X##stick", stick.axisX);
            text("Axis Y##stick", stick.axisY);
            textDisabledWrapped("The named axes a finger writes: right and up are positive. Bind them like a key or a pad's stick.");
            drawAnchorCombo("Anchor##stick", stick.anchor);
            ImGui::DragFloat2("Offset##stick", glm::value_ptr(stick.offset), 1.0f, -4000.0f, 4000.0f);
            ImGui::DragFloat("Radius##stick", &stick.radius, 1.0f, 8.0f, 2000.0f);
            ImGui::DragFloat("Knob Radius##stick", &stick.knobRadius, 1.0f, 0.0f, 2000.0f);
            ImGui::DragFloat("Dead Zone##stick", &stick.deadZone, 0.005f, 0.0f, 0.95f);
            ImGui::ColorEdit4("Ring##stick", glm::value_ptr(stick.color));
            ImGui::ColorEdit4("Knob##stick", glm::value_ptr(stick.knobColor));
            ImGui::Checkbox("Visible##stick", &stick.visible);
            ImGui::TextDisabled(stick.contact >= 0 ? "held: %.2f %.2f" : "idle: %.2f %.2f", stick.value.x, stick.value.y);
        }
    }
    if (registry.all_of<UITouchButtonComponent>(entity)) {
        if (removableHeader<UITouchButtonComponent>("Touch Button", registry, entity)) {
            auto& button = registry.get<UITouchButtonComponent>(entity);
            const auto text = [](const char* label, std::string& value) {
                char buffer[96];
                std::snprintf(buffer, sizeof(buffer), "%s", value.c_str());
                if (ImGui::InputText(label, buffer, sizeof(buffer))) value = buffer;
            };
            text("Name##touchbutton", button.name);
            text("Action##touchbutton", button.action);
            textDisabledWrapped("The named action a finger holds. Bind it like a key or a pad's button.");
            text("Label##touchbutton", button.label);
            drawTextKey(registry, "textKey##touchbutton", button.textKey, button.args);
            drawAnchorCombo("Anchor##touchbutton", button.anchor);
            ImGui::DragFloat2("Offset##touchbutton", glm::value_ptr(button.offset), 1.0f, -4000.0f, 4000.0f);
            ImGui::DragFloat("Radius##touchbutton", &button.radius, 1.0f, 8.0f, 2000.0f);
            ImGui::DragFloat("Font Size##touchbutton", &button.fontSize, 0.5f, 4.0f, 300.0f);
            drawFontCombo("Font##touchbutton", button.font);
            ImGui::ColorEdit4("Color##touchbutton", glm::value_ptr(button.color));
            ImGui::ColorEdit4("Pressed##touchbutton", glm::value_ptr(button.pressedColor));
            ImGui::ColorEdit4("Label Color##touchbutton", glm::value_ptr(button.textColor));
            ImGui::DragFloat("Haptic##touchbutton", &button.haptic, 0.005f, 0.0f, 1.0f, "%.3f s");
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Seconds the device vibrates when a finger takes the button (Input::Vibrate): 0 is none.");
            ImGui::Checkbox("Enabled##touchbutton", &button.enabled);
            ImGui::SameLine();
            ImGui::Checkbox("Visible##touchbutton", &button.visible);
            ImGui::TextDisabled("%s", button.contact >= 0 ? "held" : "idle");
        }
    }

    ImGui::Spacing();

    // A game's own components, described with RegisterDescribedComponent: a header
    // each, with the same Remove Component menu, drawn by field. The removal is
    // queued like every other (see removableHeader).
    {
        ImGuiFieldVisitor visitor(registry);
        for (const auto& described : ComponentFields::All()) {
            if (!described.has(registry, entity)) continue;
            ImGui::PushID(described.key.c_str());
            const bool open = ImGui::CollapsingHeader(described.key.c_str(), ImGuiTreeNodeFlags_DefaultOpen);
            if (ImGui::BeginPopupContextItem()) {
                if (ImGui::MenuItem("Remove Component")) {
                    m_pendingRemoval = [&registry, entity, &described]() {
                        if (registry.valid(entity)) described.remove(registry, entity);
                    };
                }
                ImGui::EndPopup();
            }
            if (open) described.visit(registry, entity, visitor);
            ImGui::PopID();
        }
    }

    // Dynamic "Add Component" Dropdown Button
    ImGui::SetCursorPosX((ImGui::GetWindowWidth() - 160.0f) * 0.5f);
    if (ImGui::Button("+ Add Component", ImVec2(160.0f, 28.0f))) {
        ImGui::OpenPopup("AddComponentPopup");
    }

    if (ImGui::BeginPopup("AddComponentPopup")) {
        // Mesh, Material and Renderable were absent from this menu, so an
        // entity made with Create Empty could never be made to draw - the three
        // components that decide whether anything appears were the three the
        // menu did not offer. "Renderable" is the one that actually gates the
        // draw, so it says so rather than being named after its type.
        if (!registry.all_of<MeshComponent>(entity) && ImGui::MenuItem("Mesh")) {
            registry.emplace<MeshComponent>(entity).primitiveType = "Cube";
        }

        if (!registry.all_of<MaterialComponent>(entity) && ImGui::MenuItem("Material")) {
            registry.emplace<MaterialComponent>(entity);
        }

        if (!registry.all_of<RenderableComponent>(entity) &&
            ImGui::MenuItem("Renderable (draw this entity)")) {
            registry.emplace<RenderableComponent>(entity);
        }

        ImGui::Separator();

        if (!registry.all_of<RigidBodyComponent>(entity) && ImGui::MenuItem("RigidBody Physics")) {
            registry.emplace<RigidBodyComponent>(entity);
            ImGui::CloseCurrentPopup();
        }
        if (!registry.all_of<CharacterControllerComponent>(entity) && ImGui::MenuItem("Character Controller")) {
            registry.emplace<CharacterControllerComponent>(entity);
            ImGui::CloseCurrentPopup();
        }
        if (!registry.all_of<PhysicsMaterialComponent>(entity) && ImGui::MenuItem("Physics Material")) {
            registry.emplace<PhysicsMaterialComponent>(entity);
            ImGui::CloseCurrentPopup();
        }
        if (!registry.all_of<BoxColliderComponent>(entity) && ImGui::MenuItem("Box Collider")) {
            registry.emplace<BoxColliderComponent>(entity);
            ImGui::CloseCurrentPopup();
        }
        if (!registry.all_of<SphereColliderComponent>(entity) && ImGui::MenuItem("Sphere Collider")) {
            registry.emplace<SphereColliderComponent>(entity);
            ImGui::CloseCurrentPopup();
        }
        if (!registry.all_of<CapsuleColliderComponent>(entity) &&
            ImGui::MenuItem("Capsule Collider")) {
            registry.emplace<CapsuleColliderComponent>(entity);
            ImGui::CloseCurrentPopup();
        }
        if (!registry.all_of<ConvexHullColliderComponent>(entity) &&
            ImGui::MenuItem("Convex Hull Collider")) {
            registry.emplace<ConvexHullColliderComponent>(entity);
            ImGui::CloseCurrentPopup();
        }
        if (!registry.all_of<MeshColliderComponent>(entity) && ImGui::MenuItem("Mesh Collider")) {
            registry.emplace<MeshColliderComponent>(entity);
            ImGui::CloseCurrentPopup();
        }
        // One box part to start with, so that there is a shape to see and to copy.
        if (!registry.all_of<CompoundColliderComponent>(entity) && ImGui::MenuItem("Compound Collider")) {
            registry.emplace<CompoundColliderComponent>(entity).parts.emplace_back();
            ImGui::CloseCurrentPopup();
        }
        if (!registry.all_of<JointComponent>(entity) && ImGui::MenuItem("Joint")) {
            registry.emplace<JointComponent>(entity);
            ImGui::CloseCurrentPopup();
        }
        if (!registry.all_of<HeightfieldColliderComponent>(entity) &&
            ImGui::MenuItem("Heightfield Collider")) {
            registry.emplace<HeightfieldColliderComponent>(entity);
            ImGui::CloseCurrentPopup();
        }
        if (!registry.all_of<AudioSourceComponent>(entity) && ImGui::MenuItem("Audio Source")) {
            registry.emplace<AudioSourceComponent>(entity);
            ImGui::CloseCurrentPopup();
        }
        if (!registry.all_of<AudioListenerComponent>(entity) && ImGui::MenuItem("Audio Listener")) {
            registry.emplace<AudioListenerComponent>(entity);
            ImGui::CloseCurrentPopup();
        }
        if (!registry.all_of<ScriptComponent>(entity) && ImGui::MenuItem("Script Component")) {
            registry.emplace<ScriptComponent>(entity, "RotatorScript");
            ImGui::CloseCurrentPopup();
        }
        if (!registry.all_of<AnimatorComponent>(entity) && ImGui::MenuItem("Animator")) {
            registry.emplace<AnimatorComponent>(entity);
            ImGui::CloseCurrentPopup();
        }
        if (!registry.all_of<AnimationGraphComponent>(entity) && ImGui::MenuItem("Animation Graph")) {
            registry.emplace<AnimationGraphComponent>(entity);
            ImGui::CloseCurrentPopup();
        }
        if (!registry.all_of<RootMotionComponent>(entity) && ImGui::MenuItem("Root Motion")) {
            registry.emplace<RootMotionComponent>(entity);
            ImGui::CloseCurrentPopup();
        }
        if (!registry.all_of<IKComponent>(entity) && ImGui::MenuItem("Inverse Kinematics")) {
            registry.emplace<IKComponent>(entity).chains.emplace_back();
            ImGui::CloseCurrentPopup();
        }
        if (!registry.all_of<RagdollComponent>(entity) && ImGui::MenuItem("Ragdoll")) {
            registry.emplace<RagdollComponent>(entity);
            ImGui::CloseCurrentPopup();
        }
        if (!registry.all_of<FootIKComponent>(entity) && ImGui::MenuItem("Foot IK")) {
            registry.emplace<FootIKComponent>(entity);
            ImGui::CloseCurrentPopup();
        }
        // One empty level, so that the component is in the scene (and is an undo step) as soon as it is added.
        if (!registry.all_of<LodComponent>(entity) && ImGui::MenuItem("Level of Detail")) {
            registry.emplace<LodComponent>(entity).levels.push_back({"", 20.0f, false});
            ImGui::CloseCurrentPopup();
        }
        if (!registry.all_of<BoneAttachComponent>(entity) && ImGui::MenuItem("Bone Attach")) {
            registry.emplace<BoneAttachComponent>(entity);
            ImGui::CloseCurrentPopup();
        }
        if (!registry.all_of<ParticleEmitterComponent>(entity) && ImGui::MenuItem("Particle Emitter")) {
            registry.emplace<ParticleEmitterComponent>(entity);
            ImGui::CloseCurrentPopup();
        }
        if (!registry.all_of<SpriteAnimationComponent>(entity) &&
            ImGui::MenuItem("Sprite Animation")) {
            registry.emplace<SpriteAnimationComponent>(entity);

            // A flipbook with no material to write is a component that does
            // nothing and says nothing about why. The system pairs the two, so
            // adding one without the other is the mistake worth not letting
            // somebody make.
            if (!registry.all_of<MaterialComponent>(entity)) {
                registry.emplace<MaterialComponent>(entity);
            }
            ImGui::CloseCurrentPopup();
        }
        if (registry.all_of<TransformComponent>(entity) && !registry.all_of<InterpolatedTransformComponent>(entity) &&
            ImGui::MenuItem("Interpolated")) {
            registry.emplace<InterpolatedTransformComponent>(entity);
            ImGui::CloseCurrentPopup();
        }
        if (!registry.all_of<TilemapComponent>(entity) && ImGui::MenuItem("Tilemap")) {
            registry.emplace<TilemapComponent>(entity);

            // A map draws through a renderable and finds its atlas through a
            // material. Without both it is a grid of numbers that says
            // nothing about why nothing appeared. A MeshComponent is NOT
            // added: the map is its own mesh, and the resource sync leaves a
            // tilemap's mesh alone whether or not one is there.
            if (!registry.all_of<MaterialComponent>(entity)) {
                registry.emplace<MaterialComponent>(entity);
            }
            if (!registry.all_of<RenderableComponent>(entity)) {
                registry.emplace<RenderableComponent>(entity);
            }
            ImGui::CloseCurrentPopup();
        }
        if (!registry.all_of<NineSliceComponent>(entity) && ImGui::MenuItem("Nine Slice")) {
            registry.emplace<NineSliceComponent>(entity);

            // Draws through a renderable and takes its picture from a material, as a tilemap does. A MeshComponent is NOT added: the box is
            // its own mesh, and the resource sync leaves it alone whether or not one is there.
            if (!registry.all_of<MaterialComponent>(entity)) {
                registry.emplace<MaterialComponent>(entity);
            }
            if (!registry.all_of<RenderableComponent>(entity)) {
                registry.emplace<RenderableComponent>(entity);
            }
            ImGui::CloseCurrentPopup();
        }
        if (!registry.all_of<TilemapColliderComponent>(entity) && ImGui::MenuItem("Tilemap Collider")) {
            // Makes the map beside it solid. Without a map it does nothing, and the section says so.
            registry.emplace<TilemapColliderComponent>(entity);
            ImGui::CloseCurrentPopup();
        }
        if (!registry.all_of<OneWayPlatformComponent>(entity) && ImGui::MenuItem("One-Way Platform")) {
            registry.emplace<OneWayPlatformComponent>(entity);
            ImGui::CloseCurrentPopup();
        }
        if (!registry.all_of<MovingPlatformComponent>(entity) && ImGui::MenuItem("Moving Platform")) {
            // A platform that is moved is a kinematic body: MoveKinematic refuses anything else, so the body is made here when there is none, and the collider it needs is said
            // (not made: what shape the platform is, is the author's). A body that is DYNAMIC is the author's, and is left so, with a word and the section's button.
            if (!MovingPlatformSystem::Attach(registry, entity)) {
                SUPERSONIC_LOG_WARN("Inspector") << "A Moving Platform was added to an entity whose Rigid Body is not Kinematic: the body is left as it is, and the platform does not move until it is made Kinematic (the Moving Platform section has the button)." << std::endl;
            }
            if (!registry.any_of<BoxColliderComponent, CapsuleColliderComponent, SphereColliderComponent, ConvexHullColliderComponent, HeightfieldColliderComponent, MeshColliderComponent, CompoundColliderComponent>(entity)) {
                SUPERSONIC_LOG_WARN("Inspector") << "A Moving Platform was added to an entity with no collider: nothing can stand on it until it has one." << std::endl;
            }
            ImGui::CloseCurrentPopup();
        }
        // Two points to start with: a spline with fewer has no line and nothing to drag.
        if (!registry.all_of<SplineComponent>(entity) && ImGui::MenuItem("Spline")) {
            auto& spline = registry.emplace<SplineComponent>(entity);
            spline.points = {glm::vec3(0.0f), glm::vec3(2.0f, 0.0f, 0.0f)};
            ImGui::CloseCurrentPopup();
        }
        if (!registry.all_of<PathFollowerComponent>(entity) && ImGui::MenuItem("Path Follower")) {
            registry.emplace<PathFollowerComponent>(entity);
            ImGui::CloseCurrentPopup();
        }
        if (!registry.all_of<ProjectileComponent>(entity) && ImGui::MenuItem("Projectile")) {
            registry.emplace<ProjectileComponent>(entity);
            ImGui::CloseCurrentPopup();
        }
        if (!registry.all_of<NavAgentComponent>(entity) && ImGui::MenuItem("Nav Agent")) {
            registry.emplace<NavAgentComponent>(entity);
            ImGui::CloseCurrentPopup();
        }
        if (!registry.all_of<VisionComponent>(entity) && ImGui::MenuItem("Vision")) {
            registry.emplace<VisionComponent>(entity);
            ImGui::CloseCurrentPopup();
        }
        if (!registry.all_of<VisionBlockerComponent>(entity) && ImGui::MenuItem("Vision Blocker")) {
            registry.emplace<VisionBlockerComponent>(entity);
            ImGui::CloseCurrentPopup();
        }
        if (!registry.all_of<BeamComponent>(entity) && ImGui::MenuItem("Beam")) {
            registry.emplace<BeamComponent>(entity);
            ImGui::CloseCurrentPopup();
        }
        if (!registry.all_of<DecalComponent>(entity) && ImGui::MenuItem("Decal")) {
            registry.emplace<DecalComponent>(entity);
            ImGui::CloseCurrentPopup();
        }
        if (registry.all_of<ProjectileComponent>(entity) && !registry.all_of<WeaponFeedbackComponent>(entity) && ImGui::MenuItem("Weapon Feedback")) {
            registry.emplace<WeaponFeedbackComponent>(entity);
            ImGui::CloseCurrentPopup();
        }
        if (registry.all_of<LightComponent>(entity) && !registry.all_of<LightPulseComponent>(entity) && ImGui::MenuItem("Light Pulse")) {
            registry.emplace<LightPulseComponent>(entity);
            ImGui::CloseCurrentPopup();
        }
        if (!registry.all_of<OwnerComponent>(entity) && ImGui::MenuItem("Owner")) {
            registry.emplace<OwnerComponent>(entity);
            ImGui::CloseCurrentPopup();
        }
        if (!registry.all_of<PlayerAimComponent>(entity) && ImGui::MenuItem("Player Aim")) {
            // Looking where the camera looks, so adding it does not turn the view (HP10).
            PlayerAimSystem::Attach(registry, entity);
            ImGui::CloseCurrentPopup();
        }
        if (registry.all_of<PlayerAimComponent>(entity) && !registry.all_of<RecoilComponent>(entity) && ImGui::MenuItem("Recoil")) {
            registry.emplace<RecoilComponent>(entity);
            ImGui::CloseCurrentPopup();
        }
        if (registry.all_of<CameraComponent>(entity) && !registry.all_of<ViewSwayComponent>(entity) && ImGui::MenuItem("View Sway")) {
            registry.emplace<ViewSwayComponent>(entity);
        }
        if (registry.all_of<CameraComponent>(entity) && !registry.all_of<CameraFeelComponent>(entity) && ImGui::MenuItem("Camera Feel")) {
            registry.emplace<CameraFeelComponent>(entity);
            ImGui::CloseCurrentPopup();
        }
        if (!registry.all_of<HitboxSetComponent>(entity) && ImGui::MenuItem("Hitbox Set")) {
            registry.emplace<HitboxSetComponent>(entity);
            ImGui::CloseCurrentPopup();
        }
        if (!registry.all_of<LightComponent>(entity) && ImGui::MenuItem("Directional Light")) {
            registry.emplace<LightComponent>(entity);
            ImGui::CloseCurrentPopup();
        }
        if (!registry.all_of<CameraComponent>(entity) && ImGui::MenuItem("Camera")) {
            // A second camera must not silently steal the primary flag from the
            // one the scene is already using, so it only claims it if nothing
            // else holds it.
            bool anotherIsPrimary = false;
            for (auto other : registry.view<CameraComponent>()) {
                if (registry.get<CameraComponent>(other).isPrimary) {
                    anotherIsPrimary = true;
                    break;
                }
            }
            auto& camera = registry.emplace<CameraComponent>(entity);
            camera.isPrimary = !anotherIsPrimary;
            ImGui::CloseCurrentPopup();
        }
        if (!registry.all_of<CameraFollowComponent>(entity) && ImGui::MenuItem("Camera Follow")) {
            // The 2D camera rig (S16). An entity with no camera is given an orthographic one, which the rig needs to have anything to move.
            CameraRigInspector::AddFollow(registry, entity);
            ImGui::CloseCurrentPopup();
        }
        if (!registry.all_of<CameraRig3DComponent>(entity) && ImGui::MenuItem("Camera Rig (3D)")) {
            registry.emplace<CameraRig3DComponent>(entity);
            ImGui::CloseCurrentPopup();
        }
        if (!registry.all_of<ParallaxComponent>(entity) && ImGui::MenuItem("Parallax")) {
            registry.emplace<ParallaxComponent>(entity);
            ImGui::CloseCurrentPopup();
        }
        if (!registry.all_of<UITextComponent>(entity) && ImGui::MenuItem("HUD Text")) {
            registry.emplace<UITextComponent>(entity);
            ImGui::CloseCurrentPopup();
        }
        if (!registry.all_of<UIPanelComponent>(entity) && ImGui::MenuItem("HUD Panel")) {
            registry.emplace<UIPanelComponent>(entity);
            ImGui::CloseCurrentPopup();
        }
        if (!registry.all_of<UIButtonComponent>(entity) && ImGui::MenuItem("HUD Button")) {
            registry.emplace<UIButtonComponent>(entity);
            ImGui::CloseCurrentPopup();
        }
        if (!registry.all_of<UITextFieldComponent>(entity) && ImGui::MenuItem("HUD Text Field")) {
            registry.emplace<UITextFieldComponent>(entity);
            ImGui::CloseCurrentPopup();
        }
        if (!registry.all_of<UIToggleComponent>(entity) && ImGui::MenuItem("HUD Toggle")) {
            registry.emplace<UIToggleComponent>(entity);
            ImGui::CloseCurrentPopup();
        }
        if (!registry.all_of<UISliderComponent>(entity) && ImGui::MenuItem("HUD Slider")) {
            registry.emplace<UISliderComponent>(entity);
            ImGui::CloseCurrentPopup();
        }
        if (!registry.all_of<UIVirtualStickComponent>(entity) && ImGui::MenuItem("Touch Stick")) {
            registry.emplace<UIVirtualStickComponent>(entity);
            ImGui::CloseCurrentPopup();
        }
        if (!registry.all_of<UITouchButtonComponent>(entity) && ImGui::MenuItem("Touch Button")) {
            registry.emplace<UITouchButtonComponent>(entity);
            ImGui::CloseCurrentPopup();
        }
        if (!registry.all_of<UIShapeComponent>(entity) && ImGui::MenuItem("HUD Shape")) {
            registry.emplace<UIShapeComponent>(entity);
            ImGui::CloseCurrentPopup();
        }
        if (!registry.all_of<UIImageComponent>(entity) && ImGui::MenuItem("HUD Image")) {
            registry.emplace<UIImageComponent>(entity);
            ImGui::CloseCurrentPopup();
        }
        if (!registry.all_of<UIStackComponent>(entity) && ImGui::MenuItem("HUD Stack")) {
            registry.emplace<UIStackComponent>(entity);
            ImGui::CloseCurrentPopup();
        }
        if (!registry.all_of<UINavigationNeighboursComponent>(entity) && ImGui::MenuItem("HUD Focus Neighbours")) {
            registry.emplace<UINavigationNeighboursComponent>(entity);
            ImGui::CloseCurrentPopup();
        }
        if (!registry.all_of<UIOrderComponent>(entity) && ImGui::MenuItem("HUD Order")) {
            registry.emplace<UIOrderComponent>(entity);
            ImGui::CloseCurrentPopup();
        }

        // The game's own, after the engine's.
        bool anyDescribed = false;
        for (const auto& described : ComponentFields::All()) {
            if (described.has(registry, entity)) continue;
            if (!anyDescribed) {
                ImGui::Separator();
                anyDescribed = true;
            }
            if (ImGui::MenuItem(described.key.c_str())) {
                described.add(registry, entity);
                ImGui::CloseCurrentPopup();
            }
        }
        ImGui::EndPopup();
    }
}

void InspectorPanel::drawColliderNote(entt::registry& registry, entt::entity entity, ColliderEdit::Kind kind) {
    const ColliderEdit::Kind effective = ColliderEdit::Effective(registry, entity);
    if (effective == kind || effective == ColliderEdit::Kind::None) return;
    // The solver collides an entity as ONE collider, in the order Box, Capsule, Sphere, Hull, Heightfield, Mesh (the stronger hides the others
    // from it), and says so here because the component is otherwise indistinguishable from one that works.
    const char* name = "Box";
    switch (effective) {
    case ColliderEdit::Kind::Capsule: name = "Capsule"; break;
    case ColliderEdit::Kind::Sphere: name = "Sphere"; break;
    case ColliderEdit::Kind::Hull: name = "Convex Hull"; break;
    case ColliderEdit::Kind::Heightfield: name = "Heightfield"; break;
    case ColliderEdit::Kind::Mesh: name = "Mesh"; break;
    case ColliderEdit::Kind::Compound: name = "Compound"; break;
    default: break;
    }
    ImGui::TextColored(Brand::Warn, "Not used: the solver collides this entity as its %s collider.", name);
}

void InspectorPanel::drawColliderButtons(entt::registry& registry, entt::entity entity, ColliderEdit::Kind kind, const char* idSuffix) {
    // From the mesh's own bounds (RenderSystem keeps them current), so an entity with no drawable has nothing to fit to. In the 2D view the
    // depth is left alone. Each is an edit like any other: the history takes the one step when the button is released.
    const auto* renderable = registry.try_get<RenderableComponent>(entity);
    ImGui::BeginDisabled(renderable == nullptr);
    if (ImGui::Button((std::string("Fit to mesh bounds") + idSuffix).c_str()) && renderable != nullptr) {
        ColliderEdit::FitToBounds(registry, entity, kind, renderable->localBoundsMin, renderable->localBoundsMax, m_viewIs2D);
    }
    ImGui::EndDisabled();
    if (renderable == nullptr && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip("This entity has no mesh to take bounds from.");
    }
    ImGui::SameLine();
    if (ImGui::Button((std::string("Reset center") + idSuffix).c_str())) ColliderEdit::ResetCenter(registry, entity, kind);
}

void InspectorPanel::RenderGizmo(
    entt::registry& registry,
    entt::entity selectedEntity,
    const CameraComponent& camera,
    const ImVec2& viewportPos,
    const ImVec2& viewportSize) {

    if (selectedEntity == entt::null || !registry.valid(selectedEntity) || !registry.all_of<TransformComponent>(selectedEntity)) {
        m_nineSliceDrag.End();   // nothing to drag: a later drag of the same entity must not begin from this one's start
        return;
    }

    // Was hardcoded false, which was unreachable until the viewport could be
    // orthographic at all and is worth being accurate about now that it can.
    //
    // Narrowly: this does NOT fix handle picking, and it would be easy to claim
    // it does. ImGuizmo reads the flag in three places - twice to decide which
    // direction it draws the rotation rings from, and once to cull a gizmo
    // behind the eye, which an orthographic view has no such thing as. Picking
    // goes through ComputeCameraRay, which unprojects the matrix it is handed at
    // both clip depths and is therefore already right for a box. What this
    // corrects is a rotation ring drawn from the wrong side, and a gizmo that
    // could vanish near the near plane.
    ImGuizmo::SetOrthographic(camera.isOrthographic());
    ImGuizmo::SetDrawlist(ImGui::GetWindowDrawList());
    ImGuizmo::SetRect(viewportPos.x, viewportPos.y, viewportSize.x, viewportSize.y);

    glm::mat4 view = camera.getViewMatrix();
    glm::mat4 proj = camera.getProjectionMatrix();
    proj[1][1] *= -1.0f; // Unflip Y projection matrix for ImGuizmo screen-space picking

    // The gizmo manipulates in WORLD space, so a child of a moved parent shows
    // its handles where it actually appears rather than at its local offset.
    const glm::mat4 entityWorld = TransformSystem::GetWorldMatrix(registry, selectedEntity);
    const glm::mat4 before = entityWorld;

    NineSliceComponent* slice = registry.try_get<NineSliceComponent>(selectedEntity);

    // The card S23 additions, each of which is today's gizmo when its setting is at its default:
    //  - the pivot: where the handles sit (Origin is the entity's own matrix, exactly as before). A nine-slice keeps the Origin: its scale
    //    tool grows the box from the origin and puts the matrix's lengths back, and a pivot at the box's middle would move the origin.
    //  - the axis mask: in the plane view of a 2D scene only the axes that mean something are drawn and pickable.
    //  - Alt held: Alt+left drag orbits the camera (EditorCamera), so the gizmo is switched off under it rather than started by the
    //    click that begins an orbit. Never in the middle of a drag, which Alt would cancel.
    //  - snapping: rotate and scale go to ImGuizmo's own snap array; a move is rounded below, to the lattice and not to a step from where
    //    the drag began.
    const GizmoSettings& settings = m_gizmoSettings;
    const ImGuiIO& io = ImGui::GetIO();
    const bool snapping = Placement::SnapActive(settings.snap, io.KeyCtrl);

    glm::mat4 gizmo = entityWorld;
    if (settings.pivot == Placement::PivotMode::Center && slice == nullptr) {
        glm::vec3 localMin(0.0f);
        glm::vec3 localMax(0.0f);
        const bool hasBounds = Placement::LocalBounds(registry, selectedEntity, localMin, localMax);
        const glm::vec3 pivot = Placement::PivotPoint(settings.pivot, entityWorld, hasBounds, localMin, localMax);
        gizmo[3] = glm::vec4(pivot, entityWorld[3].w);
    }
    const glm::mat4 gizmoBefore = gizmo;

    Placement::GizmoKind kind = Placement::GizmoKind::Translate;
    if ((static_cast<int>(m_gizmoOperation) & static_cast<int>(ImGuizmo::ROTATE)) != 0) kind = Placement::GizmoKind::Rotate;
    else if ((static_cast<int>(m_gizmoOperation) & static_cast<int>(ImGuizmo::SCALE)) != 0) kind = Placement::GizmoKind::Scale;

    // ImGuizmo indexes the mask by the GIZMO's axes: the world's in World mode, the entity's in Local mode and in scale (always Local).
    const bool gizmoAxesAreLocal = !settings.worldSpace || kind == Placement::GizmoKind::Scale;
    const glm::bvec3 mask = Placement::GizmoAxisMask(camera, gizmoAxesAreLocal, gizmo);
    ImGuizmo::SetAxisMask(mask.x, mask.y, mask.z);
    ImGuizmo::Enable(!(io.KeyAlt && !camera.isOrthographic() && !ImGuizmo::IsUsing()));
    // The gate runs every frame, snapping or not, so that it has seen the press: ImGuizmo snaps the drag's cumulative value, and on the
    // click frame that is the value the drag starts from (a scale of 1.0 under a step of 0.3 is 0.9), so a bare click would resize.
    const bool snapGateOpen = m_dragSnapGate.Frame(ImGuizmo::IsUsing(), io.MousePos.x, io.MousePos.y);
    const float relativeSnap = snapGateOpen ? Placement::RelativeSnap(settings.snap, snapping, kind) : 0.0f;
    const float snapValues[3] = {relativeSnap, relativeSnap, relativeSnap};

    ImGuizmo::Manipulate(
        glm::value_ptr(view),
        glm::value_ptr(proj),
        m_gizmoOperation,
        // Scale is always the entity's own axes (ImGuizmo forces it), whatever this says.
        settings.worldSpace ? ImGuizmo::WORLD : ImGuizmo::LOCAL,
        glm::value_ptr(gizmo),
        nullptr,
        relativeSnap > 0.0f ? snapValues : nullptr
    );

    // What the gizmo did to the entity: the gizmo's own move, turn or scale applied about the pivot. With the Origin pivot the gizmo WAS
    // the entity's matrix and this is what ImGuizmo wrote, bit for bit.
    glm::mat4 model = Placement::ApplyGizmoDelta(entityWorld, gizmoBefore, gizmo);

    // A nine-slice (S15) is resized through its SIZE, never its scale: the scale multiplies the whole mesh, corners included, and a
    // nine-slice resized by scaling is a plain sprite. So the scale tool grows the box and gives the matrix its old axis lengths back.
    //
    // ImGuizmo's scale is CUMULATIVE since the drag began, and the scale put back each frame keeps `before` at the lengths the drag began
    // with, so after / before is the factor the mouse has made so far and the box is the size it had when the mouse went down times it
    // (NineSliceSystem::ScaleDrag). It is taken on every frame of the drag, including one where the matrix did not change (a factor brought
    // back to exactly one is the box the drag began with, and nothing below would write it).
    const bool scaling = (static_cast<int>(m_gizmoOperation) & static_cast<int>(ImGuizmo::SCALE)) != 0;
    if (!ImGuizmo::IsUsing() || slice == nullptr || !scaling) m_nineSliceDrag.End();
    glm::vec3 localScaleBefore(1.0f);
    if (ImGuizmo::IsUsing() && slice != nullptr && scaling) {
        glm::vec3 lengthsBefore, lengthsAfter;
        for (int axis = 0; axis < 3; ++axis) {
            lengthsBefore[axis] = glm::length(glm::vec3(before[axis]));
            lengthsAfter[axis] = glm::length(glm::vec3(model[axis]));
        }
        slice->size = m_nineSliceDrag.Frame(selectedEntity, slice->size, lengthsBefore, lengthsAfter);
        for (int axis = 0; axis < 3; ++axis) {
            if (lengthsBefore[axis] > 0.0f && lengthsAfter[axis] > 0.0f) {
                model[axis] *= lengthsBefore[axis] / lengthsAfter[axis];
            }
        }
        localScaleBefore = registry.get<TransformComponent>(selectedEntity).scale;
    }

    // The absolute snap of a move (the toolbar's, or Ctrl's): the entity's origin is rounded to the lattice of the step along the axes the
    // drag moved, in the frame of its parent (what the inspector's position fields are) or in the world's when the toggle says World.
    // Only a move: a turn or a scale leaves the origin where it is, and rounding it would move an object that was only turned.
    if (ImGuizmo::IsUsing() && snapping && kind == Placement::GizmoKind::Translate && model != before) {
        glm::mat4 frame(1.0f);
        if (!settings.worldSpace) {
            if (const auto* hierarchy = registry.try_get<HierarchyComponent>(selectedEntity);
                hierarchy != nullptr && hierarchy->parent != entt::null && registry.valid(hierarchy->parent)) {
                frame = TransformSystem::GetWorldMatrix(registry, hierarchy->parent);
            }
        }
        const glm::vec3 snapped = Placement::SnapMovedAxes(glm::vec3(before[3]), glm::vec3(model[3]), settings.snap.step, frame);
        model[3] = glm::vec4(snapped, model[3].w);
    }

    // Only write back when the gizmo actually changed the matrix. IsUsing() is
    // already true on the click frame with a zero drag delta.
    if (ImGuizmo::IsUsing() && model != before) {
        // Converts the new world matrix back into a local transform under the
        // entity's parent, using the engine's own Euler convention.
        TransformSystem::SetWorldMatrix(registry, selectedEntity, model);

        // The matrix above has the old lengths to within rounding; the local scale is put back EXACTLY so a drag that only resized the box
        // never moves the scale by an ulp, however many times it is repeated.
        if (slice != nullptr && scaling) {
            registry.get<TransformComponent>(selectedEntity).scale = localScaleBefore;
        }
    }
}

void InspectorPanel::decomposeToTransform(const glm::mat4& model, TransformComponent& transform) {
    // Decomposed with the SAME convention getModelMatrix() composes with
    // (T * Rx * Ry * Rz * S). ImGuizmo::DecomposeMatrixToComponents returns
    // angles in its own Rz*Ry*Rx order, so feeding those straight back
    // reinterpreted them and made objects snap the instant a handle was pressed.
    transform.position = glm::vec3(model[3]);

    glm::vec3 scale(glm::length(glm::vec3(model[0])),
                    glm::length(glm::vec3(model[1])),
                    glm::length(glm::vec3(model[2])));

    // A mirrored matrix has a negative determinant; fold that into X.
    if (glm::determinant(glm::mat3(model)) < 0.0f) {
        scale.x = -scale.x;
    }

    if (scale.x != 0.0f && scale.y != 0.0f && scale.z != 0.0f) {
        transform.scale = scale;

        // Copy-initialised for the reason TransformSystem's decomposition gives.
        glm::mat3 rot = glm::mat3(glm::vec3(model[0]) / scale.x,
                                  glm::vec3(model[1]) / scale.y,
                                  glm::vec3(model[2]) / scale.z);

        // For R = Rx(a)Ry(b)Rz(c), in glm's column-major storage rot[col][row]:
        //   b = asin(rot[2][0])
        //   a = atan2(-rot[2][1], rot[2][2])
        //   c = atan2(-rot[1][0], rot[0][0])
        const float sy = glm::clamp(rot[2][0], -1.0f, 1.0f);
        const float b = std::asin(sy);

        float a = 0.0f;
        float c = 0.0f;
        if (std::fabs(sy) < 0.99999f) {
            a = std::atan2(-rot[2][1], rot[2][2]);
            c = std::atan2(-rot[1][0], rot[0][0]);
        } else {
            // Gimbal lock: X and Z are degenerate, so fold everything into X.
            a = std::atan2(rot[1][2], rot[1][1]);
            c = 0.0f;
        }

        transform.rotation = glm::vec3(a, b, c);
    }
}

} // namespace Supersonic
