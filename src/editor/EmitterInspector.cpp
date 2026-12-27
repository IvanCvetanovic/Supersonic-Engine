#include "editor/EmitterInspector.hpp"

#include "core/ParticleSystem.hpp"
#include "editor/EditorIcons.hpp"

#include <glm/gtc/type_ptr.hpp>
#include <imgui.h>

#include <algorithm>
#include <cfloat>
#include <cstdint>
#include <cstdio>
#include <string>

namespace Supersonic::EmitterInspector {

namespace {

constexpr const char* kShapeNames[] = {"Point", "Sphere", "Hemisphere", "Cone", "Box", "Circle", "Rectangle", "Edge"};
constexpr const char* kDirectionNames[] = {"Legacy (velocity range)", "Outward from the shape", "Along an axis", "Spread about an axis"};
constexpr const char* kBlendNames[] = {"Alpha", "Additive", "Premultiplied"};   // MaterialComponent::BlendMode, in order

// A drag whose floor is a real floor and whose ceiling is none: ImGui reads a minimum equal to the maximum as "no limit", and
// ImGuiSliderFlags_AlwaysClamp makes a typed value obey the floor too (a typed -5 is a negative rate, which the system survives and a
// person did not mean).
bool dragFloor(const char* label, float* value, float speed, float floor, const char* format = "%.2f") {
    return ImGui::DragFloat(label, value, speed, floor, FLT_MAX, format, ImGuiSliderFlags_AlwaysClamp);
}

bool dragCount(const char* label, uint32_t* value, uint32_t floor, uint32_t ceiling, float speed = 1.0f) {
    int shown = static_cast<int>(std::min<uint32_t>(*value, static_cast<uint32_t>(INT32_MAX)));
    if (!ImGui::DragInt(label, &shown, speed, static_cast<int>(floor), static_cast<int>(std::min<uint32_t>(ceiling, INT32_MAX)),
                        "%d", ImGuiSliderFlags_AlwaysClamp)) {
        return false;
    }
    *value = static_cast<uint32_t>(std::max(shown, static_cast<int>(floor)));
    return true;
}

// A text box on a std::string that grows with the text (ImGui's own CallbackResize pattern): a fixed buffer would cut a long path and the first keystroke would
// write the cut version back.
int resizeText(ImGuiInputTextCallbackData* data) {
    if (data->EventFlag == ImGuiInputTextFlags_CallbackResize) {
        auto* text = static_cast<std::string*>(data->UserData);
        text->resize(static_cast<size_t>(data->BufTextLen));
        data->Buf = text->data();
    }
    return 0;
}

// What a particle looks like (HK14): the picture, and the sheet it is cut into. The sheet is asked about only when there is a picture to cut.
bool drawLook(ParticleEmitterComponent& emitter) {
    bool changed = false;
    ImGui::SeparatorText("Look");
    // Written on Enter or on leaving the box, as the inspector's other path boxes are: a path written per keystroke would be loaded as a picture per keystroke,
    // and each partial name that is no file logs an error and stays in the registry. Escape gives the edit up.
    std::string typed = emitter.texturePath;
    const bool entered = ImGui::InputText("Texture", typed.data(), typed.capacity() + 1,
                                          ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CallbackResize, &resizeText, &typed);
    if ((entered || ImGui::IsItemDeactivatedAfterEdit()) && typed != emitter.texturePath) {
        emitter.texturePath = typed;
        changed = true;
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("A picture: each particle is then a quad facing the camera, tinted by its colour. Empty: the small cube.\n"
                          "Drop a texture here from the content browser.");
    }
    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("SUPERSONIC_TEXTURE")) {
            emitter.texturePath.assign(static_cast<const char*>(payload->Data));
            changed = true;
        }
        ImGui::EndDragDropTarget();
    }
    if (!emitter.texturePath.empty()) {
        changed |= dragCount("Atlas Columns", &emitter.atlasColumns, 1, 64);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Cells across the picture, for a flipbook. 1 by 1 is the whole picture.");
        changed |= dragCount("Atlas Rows", &emitter.atlasRows, 1, 64);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Cells down. The cells are slots of the UV table (4,095 in a frame, shared with materials): 16 x 16 takes 256.");
        changed |= ImGui::Checkbox("Frame Over Life", &emitter.frameOverLife);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("A particle steps through the cells once in its life, first to last. Off: every particle shows the first cell.");
    }
    int blend = static_cast<int>(emitter.blend);
    if (ImGui::Combo("Blend", &blend, kBlendNames, static_cast<int>(sizeof(kBlendNames) / sizeof(kBlendNames[0])))) {
        emitter.blend = static_cast<MaterialComponent::BlendMode>(blend);
        changed = true;
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Alpha: mixed over what is behind. Additive: added to it (glows, sparks), usually Unlit. Premultiplied: for art whose colour\n"
                          "already carries its alpha.");
    }
    changed |= ImGui::Checkbox("Unlit", &emitter.unlit);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("No light touches the particle: it is its picture and colour as they are.");
    return changed;
}

bool drawBursts(ParticleEmitterComponent& emitter) {
    bool changed = false;
    ImGui::SeparatorText("Bursts");
    int removeAt = -1;
    for (size_t i = 0; i < emitter.bursts.size(); ++i) {
        EmitterBurst& burst = emitter.bursts[i];
        ImGui::PushID(static_cast<int>(i));
        ImGui::AlignTextToFramePadding();
        ImGui::Text("%zu", i + 1);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(70.0f);
        changed |= dragFloor("##time", &burst.time, 0.01f, 0.0f, "%.2f s");
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Seconds into the run the burst fires at.");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(70.0f);
        changed |= dragCount("##count", &burst.count, 0, 100000, 0.5f);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Particles in each burst.");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(60.0f);
        changed |= dragCount("##cycles", &burst.cycles, 1, ParticleSystem::kMaxBurstCycles, 0.2f);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Times it fires: once at Time, then again every Interval. At least 1.");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(70.0f);
        changed |= dragFloor("##interval", &burst.interval, 0.01f, 0.0f, "%.2f s");
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Seconds between a burst's cycles.");
        ImGui::SameLine();
        if (ImGui::SmallButton(ICON_FA_TRASH)) removeAt = static_cast<int>(i);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Remove this burst.");
        ImGui::PopID();
    }
    if (!emitter.bursts.empty()) ImGui::TextDisabled("Time, Count, Cycles, Interval");
    if (removeAt >= 0) {
        emitter.bursts.erase(emitter.bursts.begin() + removeAt);
        changed = true;
    }
    ImGui::BeginDisabled(emitter.bursts.size() >= kMaxBurstsPerEmitter);
    if (ImGui::SmallButton(ICON_FA_PLUS "  Add Burst")) {
        emitter.bursts.push_back(EmitterBurst{});
        changed = true;
    }
    ImGui::EndDisabled();
    return changed;
}

const char* stateWord(EmitterPlayState state) {
    switch (state) {
        case EmitterPlayState::Idle:    return "Idle";
        case EmitterPlayState::Playing: return "Playing";
        case EmitterPlayState::Paused:  return "Paused";
        case EmitterPlayState::Stopped: return "Stopped";
    }
    return "Idle";
}

size_t liveCount(const ParticleEmitterComponent& emitter) {
    size_t live = 0;
    for (const Particle& particle : emitter.particles) {
        if (particle.active) ++live;
    }
    return live;
}

// Not an edit: runtime state, in no snapshot, hash or recording.
void drawPreviewRow(ParticleEmitterComponent& emitter) {
    ImGui::SeparatorText("Preview");
    if (ImGui::Button(ICON_FA_PLAY "  Play")) ParticleSystem::Play(emitter);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Starts the emitter (a paused one resumes). The editor advances the selected emitter's preview.");
    ImGui::SameLine();
    if (ImGui::Button(ICON_FA_PAUSE "  Pause")) ParticleSystem::Pause(emitter);
    ImGui::SameLine();
    if (ImGui::Button(ICON_FA_STOP "  Stop")) ParticleSystem::Stop(emitter);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Ends emission; the particles alive finish their lives.");
    ImGui::SameLine();
    if (ImGui::Button("Clear")) ParticleSystem::Clear(emitter);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Removes every live particle at once.");

    static int burstCount = 10;
    ImGui::SetNextItemWidth(80.0f);
    ImGui::DragInt("##burst", &burstCount, 0.5f, 0, 100000, "%d", ImGuiSliderFlags_AlwaysClamp);
    ImGui::SameLine();
    if (ImGui::Button(ICON_FA_FIRE "  Burst")) ParticleSystem::Burst(emitter, static_cast<uint32_t>(std::max(burstCount, 0)));
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Spawns this many particles on the next update (a paused emitter keeps them waiting).");

    ImGui::TextDisabled("%s", StatusLine(emitter).c_str());
}

} // namespace

std::string StatusLine(const ParticleEmitterComponent& emitter) {
    char text[192];
    std::snprintf(text, sizeof(text), "%s  -  %zu live  -  %.2f s into the run", stateWord(emitter.playState), liveCount(emitter),
                  static_cast<double>(emitter.systemTime));
    return text;
}

bool Draw(ParticleEmitterComponent& emitter) {
    bool changed = false;

    // The pool and its feel.
    changed |= dragFloor("Emit Rate", &emitter.emitRate, 0.5f, kEmitRateFloor, "%.2f / s");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Particles per second. 0 emits none (bursts still fire).");
    changed |= dragFloor("Lifetime", &emitter.particleLifetime, 0.05f, kLifetimeFloor, "%.2f s");
    changed |= dragCount("Max Particles", &emitter.maxParticles, 1, static_cast<uint32_t>(ParticleSystem::kMaxParticlesPerEmitter));
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("The pool's size: a spawn that finds no free slot is not made (nothing is recycled), until a particle dies.");
    changed |= dragFloor("Particle Size", &emitter.particleSize, 0.005f, 0.0f, "%.3f");
    changed |= ImGui::ColorEdit4("Start Color", glm::value_ptr(emitter.startColor));
    changed |= ImGui::ColorEdit4("End Color", glm::value_ptr(emitter.endColor));

    changed |= drawLook(emitter);

    // Where a particle is born.
    ImGui::SeparatorText("Shape");
    int shape = static_cast<int>(emitter.shape);
    if (ImGui::Combo("Shape", &shape, kShapeNames, static_cast<int>(sizeof(kShapeNames) / sizeof(kShapeNames[0])))) {
        emitter.shape = static_cast<EmitterShape>(shape);
        changed = true;
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Where a particle is born, in the emitter's own space: it turns with the entity (a Legacy direction does not).\n"
                          "Sphere and Hemisphere: radius X. Cone: base radius X, about +Y. Box: half extents. Circle: radius X in the XY plane.\n"
                          "Rectangle: half extents X and Y. Edge: half length X along X.");
    }
    if (emitter.shape != EmitterShape::Point) {
        changed |= ImGui::DragFloat3("Shape Size", glm::value_ptr(emitter.shapeSize), 0.01f, 0.0f, FLT_MAX, "%.3f", ImGuiSliderFlags_AlwaysClamp);
        if (emitter.shape != EmitterShape::Edge) changed |= ImGui::Checkbox("Shell Only", &emitter.shapeShell);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Only the boundary: a sphere's surface, a cone's rim, a box's faces, a circle's circumference.");
    }

    // How it is thrown.
    ImGui::SeparatorText("Direction");
    const bool usesAngle = emitter.shape == EmitterShape::Cone || emitter.direction == EmitterDirection::Spread;
    const auto drawAngle = [&]() {
        if (!usesAngle) return;
        changed |= ImGui::DragFloat("Angle", &emitter.coneAngle, 0.5f, 0.0f, 180.0f, "%.1f deg", ImGuiSliderFlags_AlwaysClamp);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("One number: the Cone shape's wall angle from +Y and the Spread direction's half angle about its axis.");
    };
    int direction = static_cast<int>(emitter.direction);
    if (ImGui::Combo("Direction", &direction, kDirectionNames, static_cast<int>(sizeof(kDirectionNames) / sizeof(kDirectionNames[0])))) {
        emitter.direction = static_cast<EmitterDirection>(direction);
        changed = true;
    }
    if (emitter.direction == EmitterDirection::Legacy) {
        changed |= ImGui::DragFloat3("Velocity Range", glm::value_ptr(emitter.velocityRange), 0.05f);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("The engine's original throw: each axis a random value in +/- this, in WORLD axes.");
        drawAngle();
    } else {
        if (emitter.direction == EmitterDirection::Axis || emitter.direction == EmitterDirection::Spread) {
            changed |= ImGui::DragFloat3("Axis", glm::value_ptr(emitter.directionAxis), 0.01f);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("In the emitter's own space (it turns with the entity). Zero or not a number reads as +Y.");
        }
        drawAngle();
        changed |= dragFloor("Speed Min", &emitter.speedMin, 0.05f, 0.0f);
        changed |= dragFloor("Speed Max", &emitter.speedMax, 0.05f, 0.0f);
    }

    // When.
    ImGui::SeparatorText("Run");
    changed |= dragFloor("Duration", &emitter.duration, 0.05f, 0.0f, "%.2f s");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Seconds a run lasts. 0 runs for ever.");
    changed |= ImGui::Checkbox("Loop", &emitter.loop);
    ImGui::SameLine();
    changed |= ImGui::Checkbox("Prewarm", &emitter.prewarm);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("A run starts with the pool as full as it would be one lifetime in.");
    ImGui::SameLine();
    changed |= ImGui::Checkbox("Play On Awake", &emitter.playOnAwake);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Off: the emitter waits for a Play (or a Burst) from a script or the preview.");

    {
        // The seed is a 32-bit unsigned number; a DragInt would stop at 2^31.
        uint32_t seed = emitter.seed;
        if (ImGui::InputScalar("Seed", ImGuiDataType_U32, &seed)) {
            emitter.seed = seed;
            changed = true;
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("0: this entity's own fountain. Another number: that fountain, on any entity and in any run, so two emitters\n"
                              "with one seed throw the same particles.");
        }
    }

    changed |= drawBursts(emitter);
    drawPreviewRow(emitter);
    return changed;
}

void EmitterPreview::End(entt::registry& registry) {
    if (m_previewed != entt::null && registry.valid(m_previewed)) {
        if (auto* emitter = registry.try_get<ParticleEmitterComponent>(m_previewed)) ParticleSystem::EndPreview(*emitter);
    }
    m_previewed = entt::null;
}

void EmitterPreview::Drive(entt::registry& registry, entt::entity selected, bool editing, float deltaTime, const AnimationLibrary* library) {
    if (!editing) {
        End(registry);
        return;
    }
    if (selected != m_previewed) End(registry);

    // A selection that is gone, or that lost its emitter, is no longer the previewed one: forgetting it here is what keeps a handle the registry
    // has since recycled from being found "still previewed" by the next frame.
    auto* emitter = (selected != entt::null && registry.valid(selected)) ? registry.try_get<ParticleEmitterComponent>(selected) : nullptr;
    if (emitter == nullptr) {
        End(registry);
        return;
    }

    // Only an emitter somebody started, asked for a burst of, or left particles in the air is stepped; the rest is one branch.
    const bool busy = emitter->playState != EmitterPlayState::Idle || emitter->pendingBurst > 0 || !emitter->particles.empty();
    if (!busy) return;
    m_previewed = selected;
    ParticleSystem::Preview(registry, selected, deltaTime, library);
}

} // namespace Supersonic::EmitterInspector
