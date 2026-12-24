// The editor's half of the emitter (X6, step 5): the Edit-mode preview the editor layer drives, and the inspector section, through a headless
// ImGui context. What an emitter DOES (shapes, bursts, play control) is test_emitters; this is that a person can reach it, and that reaching
// it changes nothing a scene, a hash or a recording holds.
//
// The inspector is held with the pointer the way test_collideredit holds the gizmo: the ID of the widget a person would press is known (an
// ImGui ID is its label hashed with the window's), and where it is on screen is found by moving the pointer down the window until ImGui says it
// is over that ID, so the test needs no number of pixels from the layout.

#include "TestHarness.hpp"
#include "core/Components.hpp"
#include "core/ParticleSystem.hpp"
#include "core/StateHash.hpp"
#include "editor/EditorIcons.hpp"
#include "editor/EmitterInspector.hpp"

#include <entt/entt.hpp>
#include <imgui.h>
#include <imgui_internal.h>

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <string>
#include <vector>

using namespace Supersonic;

namespace {

uint32_t bitsOf(float value) {
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}

// What a pool holds, as bits, in slot order.
std::vector<uint32_t> poolBits(const ParticleEmitterComponent& emitter) {
    std::vector<uint32_t> bits;
    for (const Particle& particle : emitter.particles) {
        bits.push_back(particle.active ? 1u : 0u);
        for (int i = 0; i < 3; ++i) bits.push_back(bitsOf(particle.position[i]));
        for (int i = 0; i < 3; ++i) bits.push_back(bitsOf(particle.velocity[i]));
        bits.push_back(bitsOf(particle.lifetime));
    }
    return bits;
}

size_t liveOf(const ParticleEmitterComponent& emitter) {
    size_t live = 0;
    for (const Particle& particle : emitter.particles) live += particle.active ? 1u : 0u;
    return live;
}

entt::entity addEmitter(entt::registry& registry, float rate = 60.0f, float lifetime = 2.0f) {
    const entt::entity entity = registry.create();
    registry.emplace<TransformComponent>(entity);
    auto& emitter = registry.emplace<ParticleEmitterComponent>(entity);
    emitter.maxParticles = 512;
    emitter.emitRate = rate;
    emitter.particleLifetime = lifetime;
    return entity;
}

bool isFresh(const ParticleEmitterComponent& emitter) {
    return emitter.particles.empty() && emitter.spawnCount == 0u && bitsOf(emitter.emitAccumulator) == 0u &&
           emitter.playState == EmitterPlayState::Idle && bitsOf(emitter.systemTime) == 0u && emitter.pendingBurst == 0u &&
           !emitter.prewarmPending;
}

} // namespace

// --- the preview -----------------------------------------------------------------------------------------------------------------------

static void testAnEmitterNobodyStartedIsNeverPreviewed() {
    // `playOnAwake` starts an emitter in Play. In the editor an emitter is a thing being edited, and one that began throwing the moment it was
    // selected would be a fountain in the viewport that nobody asked for.
    entt::registry registry;
    const entt::entity entity = addEmitter(registry);
    EmitterInspector::EmitterPreview preview;
    for (int i = 0; i < 120; ++i) preview.Drive(registry, entity, true, 1.0f / 60.0f);
    CHECK_MSG(isFresh(registry.get<ParticleEmitterComponent>(entity)), "a selected emitter that was never started stays as a scene load made it");
    CHECK_MSG(preview.Previewed() == entt::null, "and is not the previewed one");
}

static void testAStartedEmitterIsSteppedExactlyAsPreviewIs() {
    entt::registry driven;
    entt::registry reference;
    const entt::entity a = addEmitter(driven);
    const entt::entity b = addEmitter(reference);
    EmitterInspector::EmitterPreview preview;
    ParticleSystem::Play(driven.get<ParticleEmitterComponent>(a));
    ParticleSystem::Play(reference.get<ParticleEmitterComponent>(b));
    for (int i = 0; i < 90; ++i) {
        preview.Drive(driven, a, true, 1.0f / 60.0f);
        ParticleSystem::Preview(reference, b, 1.0f / 60.0f);
    }
    const auto& got = driven.get<ParticleEmitterComponent>(a);
    const auto& want = reference.get<ParticleEmitterComponent>(b);
    CHECK_MSG(got.spawnCount > 60u && got.spawnCount == want.spawnCount, "a run in the viewport threw the particles a second and a half of Preview throws");
    CHECK_MSG(poolBits(got) == poolBits(want), "to the bit");
    CHECK_MSG(preview.Previewed() == a, "and the emitter is the previewed one");
}

static void testAnEmitterTheUserBurstsIsSteppedWithoutStartingIt() {
    entt::registry registry;
    const entt::entity entity = addEmitter(registry, 0.0f);
    auto& emitter = registry.get<ParticleEmitterComponent>(entity);
    EmitterInspector::EmitterPreview preview;
    ParticleSystem::Burst(emitter, 7u);
    preview.Drive(registry, entity, true, 1.0f / 60.0f);
    CHECK_MSG(emitter.spawnCount == 7u && liveOf(emitter) == 7u, "a burst asked of an idle emitter is thrown by the next frame");
    CHECK_MSG(emitter.playState == EmitterPlayState::Idle, "and it did not start the emitter");
}

static void testChangingTheSelectionEndsThePreview() {
    entt::registry registry;
    const entt::entity first = addEmitter(registry);
    const entt::entity second = addEmitter(registry);
    registry.get<ParticleEmitterComponent>(first).shape = EmitterShape::Sphere;   // authored, and kept
    EmitterInspector::EmitterPreview preview;
    ParticleSystem::Play(registry.get<ParticleEmitterComponent>(first));
    for (int i = 0; i < 30; ++i) preview.Drive(registry, first, true, 1.0f / 60.0f);
    CHECK_MSG(liveOf(registry.get<ParticleEmitterComponent>(first)) > 0u, "the control: the first emitter has particles in the air");

    preview.Drive(registry, second, true, 1.0f / 60.0f);
    const auto& left = registry.get<ParticleEmitterComponent>(first);
    CHECK_MSG(isFresh(left), "selecting another entity ends the preview: nothing live, nothing counted, not started");
    CHECK_MSG(left.shape == EmitterShape::Sphere && left.emitRate == 60.0f && left.maxParticles == 512u, "and what was authored is kept");
    CHECK_MSG(isFresh(registry.get<ParticleEmitterComponent>(second)) && preview.Previewed() == entt::null, "the newly selected emitter is not started by it");

    // Selecting nothing ends one too.
    ParticleSystem::Play(registry.get<ParticleEmitterComponent>(second));
    preview.Drive(registry, second, true, 1.0f / 60.0f);
    preview.Drive(registry, entt::null, true, 1.0f / 60.0f);
    CHECK_MSG(isFresh(registry.get<ParticleEmitterComponent>(second)), "deselecting ends it");
}

static void testLeavingEditModeEndsThePreview() {
    entt::registry registry;
    const entt::entity entity = addEmitter(registry);
    EmitterInspector::EmitterPreview preview;
    ParticleSystem::Play(registry.get<ParticleEmitterComponent>(entity));
    for (int i = 0; i < 20; ++i) preview.Drive(registry, entity, true, 1.0f / 60.0f);
    CHECK_MSG(registry.get<ParticleEmitterComponent>(entity).spawnCount > 0u, "the control: it was previewing");
    preview.Drive(registry, entity, false, 1.0f / 60.0f);
    CHECK_MSG(isFresh(registry.get<ParticleEmitterComponent>(entity)), "a frame that is not editing ends it");
    // And it does not step an emitter that Play (the simulation) owns.
    // (After EVERY frame, and an odd number of them: a preview that stepped an emitter on one frame and ended it on the next would show nothing
    // after an even count.)
    ParticleSystem::Play(registry.get<ParticleEmitterComponent>(entity));
    bool steppedOnce = false;
    for (int i = 0; i < 21; ++i) {
        preview.Drive(registry, entity, false, 1.0f / 60.0f);
        const ParticleEmitterComponent& owned = registry.get<ParticleEmitterComponent>(entity);
        if (owned.spawnCount != 0u || owned.systemTime != 0.0f || preview.Previewed() != entt::null) steppedOnce = true;
    }
    CHECK_MSG(!steppedOnce, "and while Play is on it steps nothing, on any frame");
    CHECK_MSG(registry.get<ParticleEmitterComponent>(entity).playState == EmitterPlayState::Playing, "and leaves the emitter Play started where it is");
}

static void testAStaleSelectionIsNotAnError() {
    entt::registry registry;
    const entt::entity entity = addEmitter(registry);
    EmitterInspector::EmitterPreview preview;
    ParticleSystem::Play(registry.get<ParticleEmitterComponent>(entity));
    for (int i = 0; i < 10; ++i) preview.Drive(registry, entity, true, 1.0f / 60.0f);

    registry.destroy(entity);
    preview.Drive(registry, entity, true, 1.0f / 60.0f);   // the editor's selection can lag a deletion by a frame
    CHECK_MSG(preview.Previewed() == entt::null, "a destroyed entity is forgotten");

    // The component removed from the selected entity, and a registry replaced under the preview.
    const entt::entity other = addEmitter(registry);
    ParticleSystem::Play(registry.get<ParticleEmitterComponent>(other));
    preview.Drive(registry, other, true, 1.0f / 60.0f);
    registry.remove<ParticleEmitterComponent>(other);
    preview.Drive(registry, other, true, 1.0f / 60.0f);
    preview.Drive(registry, entt::null, true, 1.0f / 60.0f);
    CHECK_MSG(preview.Previewed() == entt::null, "an entity that lost its emitter is forgotten");

    entt::registry replacement;
    ParticleSystem::Play(registry.get<ParticleEmitterComponent>(addEmitter(registry)));
    preview.Drive(registry, *registry.view<ParticleEmitterComponent>().begin(), true, 1.0f / 60.0f);
    preview.End(replacement);   // the handle is in no way valid there
    CHECK_MSG(preview.Previewed() == entt::null, "ending a preview against another registry is a no-op that forgets");
}

static void testAStoppedEmittersParticlesFinishAndAPausedOnesWait() {
    entt::registry registry;
    const entt::entity entity = addEmitter(registry, 60.0f, 0.5f);
    auto& emitter = registry.get<ParticleEmitterComponent>(entity);
    EmitterInspector::EmitterPreview preview;
    ParticleSystem::Play(emitter);
    for (int i = 0; i < 20; ++i) preview.Drive(registry, entity, true, 1.0f / 60.0f);
    ParticleSystem::Pause(emitter);
    const std::vector<uint32_t> held = poolBits(emitter);
    for (int i = 0; i < 20; ++i) preview.Drive(registry, entity, true, 1.0f / 60.0f);
    CHECK_MSG(poolBits(emitter) == held, "a paused emitter's pool does not move");

    ParticleSystem::Play(emitter);
    for (int i = 0; i < 10; ++i) preview.Drive(registry, entity, true, 1.0f / 60.0f);
    ParticleSystem::Stop(emitter);
    CHECK_MSG(liveOf(emitter) > 0u, "the control: a stopped emitter has particles left");
    const uint64_t counted = emitter.spawnCount;
    for (int i = 0; i < 60; ++i) preview.Drive(registry, entity, true, 1.0f / 60.0f);
    CHECK_MSG(liveOf(emitter) == 0u && emitter.spawnCount == counted, "they finish their lives (half a second) and nothing new is thrown");
}

static void testThePreviewNeverReachesTheHash() {
    entt::registry registry;
    const entt::entity entity = addEmitter(registry);
    registry.emplace<TagComponent>(entity, "E");
    const uint64_t before = StateHash::Compute(registry);
    EmitterInspector::EmitterPreview preview;
    auto& emitter = registry.get<ParticleEmitterComponent>(entity);
    ParticleSystem::Play(emitter);
    for (int i = 0; i < 60; ++i) {
        if (i == 20) ParticleSystem::Burst(emitter, 5u);
        preview.Drive(registry, entity, true, 1.0f / 60.0f);
    }
    CHECK_MSG(emitter.spawnCount > 0u, "particles were thrown");
    CHECK_MSG(StateHash::Compute(registry) == before, "and the hash did not move");
}

// --- the inspector, through a headless ImGui context ---------------------------------------------------------------------------------

namespace {

// How tall the window the section is drawn in is, and how far down `find` looks for a widget (a list of 256 bursts is 6,000 pixels long).
float g_windowHeight = 4100.0f;
float g_findDepth = 1500.0f;

// How many frames drawn since the last reset said the section changed something (what the editor turns into one undo step).
int g_changedFrames = 0;

struct HeadlessImGui {
    explicit HeadlessImGui(float windowHeight = 4100.0f, float findDepth = 1500.0f) {
        g_windowHeight = windowHeight;
        g_findDepth = findDepth;
        g_changedFrames = 0;
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(900.0f, windowHeight + 100.0f);
        io.DeltaTime = 1.0f / 60.0f;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.IniFilename = nullptr;
        io.ConfigInputTrickleEventQueue = false;
        io.AddFocusEvent(true);
    }
    ~HeadlessImGui() {
        ImGui::DestroyContext();
        g_windowHeight = 4100.0f;
        g_findDepth = 1500.0f;
    }
    HeadlessImGui(const HeadlessImGui&) = delete;
    HeadlessImGui& operator=(const HeadlessImGui&) = delete;
};

struct DrawResult {
    bool changed{false};
    int idStackBefore{0};
    int idStackAfter{0};
    ImGuiID hovered{0};
    std::vector<ImGuiID> wanted;   // the IDs the caller asked about, hashed in the window the section is drawn in
};

// The ID of the widget `label` names, in the window the section is drawn in. Two spellings beyond a plain label:
//  "<row>|<label>"        a widget inside the scope the burst list pushes for that row;
//  "Group>part>...>last"  a widget inside the scopes a compound widget pushes: a DragFloat3 "Shape Size" has its three fields at "Shape Size>0>",
//                         "Shape Size>1>" and "Shape Size>2>" (a number is an integer scope, the last part may be empty), and a ColorEdit4 its
//                         red field at "Start Color>##X" and its alpha at "Start Color>##W".
ImGuiID widgetId(const std::string& label) {
    if (label.find('>') != std::string::npos) {
        std::vector<std::string> parts;
        size_t from = 0;
        for (;;) {
            const size_t at = label.find('>', from);
            parts.push_back(label.substr(from, at == std::string::npos ? std::string::npos : at - from));
            if (at == std::string::npos) break;
            from = at + 1;
        }
        for (size_t i = 0; i + 1 < parts.size(); ++i) {
            if (!parts[i].empty() && parts[i][0] >= '0' && parts[i][0] <= '9') ImGui::PushID(std::atoi(parts[i].c_str()));
            else ImGui::PushID(parts[i].c_str());
        }
        const ImGuiID id = ImGui::GetID(parts.back().c_str());
        for (size_t i = 0; i + 1 < parts.size(); ++i) ImGui::PopID();
        return id;
    }
    const bool inRow = label.size() > 2 && label[0] >= '0' && label[0] <= '9' && label[1] == '|';
    if (inRow) ImGui::PushID(label[0] - '0');
    const ImGuiID id = ImGui::GetID(label.c_str() + (inRow ? 2 : 0));
    if (inRow) ImGui::PopID();
    return id;
}

// One frame with the section in a window that is big enough to hold all of it. `labels` are widget labels whose IDs are reported back.
DrawResult drawFrame(ParticleEmitterComponent& emitter, const std::vector<std::string>& labels = {}) {
    DrawResult result;
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f));
    ImGui::SetNextWindowSize(ImVec2(760.0f, g_windowHeight));
    ImGui::Begin("Emitter", nullptr, ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse);
    result.idStackBefore = ImGui::GetCurrentWindow()->IDStack.Size;
    result.changed = EmitterInspector::Draw(emitter);
    if (result.changed) ++g_changedFrames;
    result.idStackAfter = ImGui::GetCurrentWindow()->IDStack.Size;
    result.hovered = ImGui::GetCurrentContext()->HoveredId;
    for (const std::string& label : labels) result.wanted.push_back(widgetId(label));
    ImGui::End();
    ImGui::Render();
    return result;
}

// Moves the pointer down the window, at a run of distances from its left edge (a SmallButton on a row is 23 pixels wide), until ImGui is over the widget `label` names.
std::optional<ImVec2> find(ParticleEmitterComponent& emitter, const std::string& label) {
    for (float x = 40.0f; x < 480.0f; x += 12.0f) {
        for (float y = 30.0f; y < g_findDepth; y += 5.0f) {
            ImGui::GetIO().AddMousePosEvent(x, y);
            const DrawResult probe = drawFrame(emitter, {label});
            if (probe.hovered != 0 && probe.hovered == probe.wanted.front()) return ImVec2(x, y);
        }
    }
    return std::nullopt;
}

// Press and release on the widget `label`, as a person does.
bool click(ParticleEmitterComponent& emitter, const std::string& label) {
    const std::optional<ImVec2> at = find(emitter, label);
    if (!at) return false;
    ImGui::GetIO().AddMousePosEvent(at->x, at->y);
    drawFrame(emitter);
    ImGui::GetIO().AddMouseButtonEvent(0, true);
    drawFrame(emitter);
    ImGui::GetIO().AddMouseButtonEvent(0, false);
    drawFrame(emitter);
    ImGui::GetIO().AddMousePosEvent(-1.0f, -1.0f);
    drawFrame(emitter);
    return true;
}

// Press on the widget `label`, move the pointer `dx` pixels along it over a few frames and let go, as a person drags a number. The widget is found at
// the left, where it is certainly under the pointer, and pressed at `pressX`.
bool drag(ParticleEmitterComponent& emitter, const std::string& label, float pressX, float dx) {
    const std::optional<ImVec2> at = find(emitter, label);
    if (!at) return false;
    ImGui::GetIO().AddMousePosEvent(pressX, at->y);
    drawFrame(emitter);
    ImGui::GetIO().AddMouseButtonEvent(0, true);
    drawFrame(emitter);
    for (int step = 1; step <= 8; ++step) {
        ImGui::GetIO().AddMousePosEvent(pressX + dx * static_cast<float>(step) / 8.0f, at->y);
        drawFrame(emitter);
    }
    ImGui::GetIO().AddMouseButtonEvent(0, false);
    drawFrame(emitter);
    ImGui::GetIO().AddMousePosEvent(-1.0f, -1.0f);
    drawFrame(emitter);
    return true;
}

// The same, pressed where the widget was found (a widget that is not at the left of the window, such as a burst row's third field).
bool dragOn(ParticleEmitterComponent& emitter, const std::string& label, float dx) {
    const std::optional<ImVec2> at = find(emitter, label);
    return at && drag(emitter, label, at->x, dx);
}

// Ctrl+click on the widget `label`, which turns a drag into a text field, type `text` into it and press Enter: how a person types a number.
bool typeInto(ParticleEmitterComponent& emitter, const std::string& label, const char* text) {
    const std::optional<ImVec2> at = find(emitter, label);
    if (!at) return false;
    ImGuiIO& io = ImGui::GetIO();
    io.AddMousePosEvent(at->x, at->y);
    drawFrame(emitter);
    io.AddKeyEvent(ImGuiMod_Ctrl, true);
    drawFrame(emitter);
    io.AddMouseButtonEvent(0, true);
    drawFrame(emitter);
    io.AddMouseButtonEvent(0, false);
    drawFrame(emitter);
    io.AddKeyEvent(ImGuiMod_Ctrl, false);
    drawFrame(emitter);
    io.AddInputCharactersUTF8(text);
    drawFrame(emitter);
    io.AddKeyEvent(ImGuiKey_Enter, true);
    drawFrame(emitter);
    io.AddKeyEvent(ImGuiKey_Enter, false);
    drawFrame(emitter);
    drawFrame(emitter);
    io.AddMousePosEvent(-1.0f, -1.0f);
    drawFrame(emitter);
    return true;
}

// The authored fields as one comparable value.
std::string authored(const ParticleEmitterComponent& e) {
    std::string text;
    const auto add = [&text](float v) { text += std::to_string(bitsOf(v)) + ","; };
    const auto add3 = [&add](const glm::vec3& v) { add(v.x); add(v.y); add(v.z); };
    text += std::to_string(e.maxParticles) + "," + std::to_string(e.seed) + "," + std::to_string(static_cast<int>(e.shape)) + "," +
            std::to_string(static_cast<int>(e.direction)) + "," + std::to_string(e.shapeShell) + std::to_string(e.loop) +
            std::to_string(e.prewarm) + std::to_string(e.playOnAwake) + ",";
    text += e.texturePath + "," + std::to_string(e.atlasColumns) + "," + std::to_string(e.atlasRows) + "," + std::to_string(e.frameOverLife) + "," + std::to_string(static_cast<int>(e.blend)) + "," + std::to_string(e.unlit) + ",";
    add(e.emitRate); add(e.particleLifetime); add(e.particleSize); add(e.coneAngle); add(e.speedMin); add(e.speedMax); add(e.duration);
    add3(e.velocityRange); add3(e.shapeSize); add3(e.directionAxis);
    for (int i = 0; i < 4; ++i) { add(e.startColor[i]); add(e.endColor[i]); }
    for (const EmitterBurst& b : e.bursts) { add(b.time); text += std::to_string(b.count) + "," + std::to_string(b.cycles) + ","; add(b.interval); }
    return text;
}

// Every authored scalar of the emitter by name, so that what a widget wrote is the names whose values moved.
std::vector<std::pair<std::string, double>> fieldsOf(const ParticleEmitterComponent& e) {
    std::vector<std::pair<std::string, double>> fields;
    const auto add = [&fields](const char* name, double value) { fields.emplace_back(name, value); };
    const auto add3 = [&fields](const char* name, const glm::vec3& v) {
        fields.emplace_back(std::string(name) + ".x", static_cast<double>(v.x));
        fields.emplace_back(std::string(name) + ".y", static_cast<double>(v.y));
        fields.emplace_back(std::string(name) + ".z", static_cast<double>(v.z));
    };
    add("seed", e.seed); add("maxParticles", e.maxParticles); add("shape", static_cast<double>(e.shape));
    add("direction", static_cast<double>(e.direction)); add("shapeShell", e.shapeShell); add("loop", e.loop); add("prewarm", e.prewarm);
    add("playOnAwake", e.playOnAwake); add("emitRate", e.emitRate); add("particleLifetime", e.particleLifetime);
    add("particleSize", e.particleSize); add("coneAngle", e.coneAngle); add("speedMin", e.speedMin); add("speedMax", e.speedMax);
    add("duration", e.duration); add("bursts", static_cast<double>(e.bursts.size()));
    add("texturePath", static_cast<double>(std::hash<std::string>{}(e.texturePath))); add("atlasColumns", e.atlasColumns); add("atlasRows", e.atlasRows);
    add("frameOverLife", e.frameOverLife); add("blend", static_cast<double>(e.blend)); add("unlit", e.unlit);
    add3("velocityRange", e.velocityRange); add3("shapeSize", e.shapeSize); add3("directionAxis", e.directionAxis);
    const char* channel[4] = {"x", "y", "z", "w"};
    for (int i = 0; i < 4; ++i) add((std::string("startColor.") + channel[i]).c_str(), static_cast<double>(e.startColor[i]));
    for (int i = 0; i < 4; ++i) add((std::string("endColor.") + channel[i]).c_str(), static_cast<double>(e.endColor[i]));
    return fields;
}

// The names, comma separated, of the fields whose value differs between two emitters.
std::string changedFields(const ParticleEmitterComponent& before, const ParticleEmitterComponent& after) {
    const auto a = fieldsOf(before);
    const auto b = fieldsOf(after);
    std::string names;
    for (size_t i = 0; i < a.size(); ++i) {
        if (a[i].second != b[i].second) names += (names.empty() ? "" : ",") + a[i].first;
    }
    return names;
}

// Whether the pointer can find the widget `label` anywhere on the window (a widget the section does not draw is not found).
bool appears(ParticleEmitterComponent& emitter, const std::string& label) {
    drawFrame(emitter);
    drawFrame(emitter);
    return find(emitter, label).has_value();
}

// Opens the combo `label` and presses the row of its popup that is named `item`, the `index`th: the popup is a window of its own, so its rows are
// found by moving the pointer down it until ImGui says it is over `item` in THAT window's ID space (Combo scopes each row by its index).
bool pickCombo(ParticleEmitterComponent& emitter, const std::string& label, int index, const char* item) {
    if (!click(emitter, label)) return false;
    ImGuiIO& io = ImGui::GetIO();
    for (float y = 20.0f; y < 1500.0f; y += 3.0f) {
        io.AddMousePosEvent(60.0f, y);
        const DrawResult probe = drawFrame(emitter);
        ImGuiWindow* hoveredWindow = ImGui::GetCurrentContext()->HoveredWindow;
        if (hoveredWindow == nullptr || (hoveredWindow->Flags & ImGuiWindowFlags_Popup) == 0) continue;
        if (probe.hovered != ImHashStr(item, 0, hoveredWindow->GetID(index))) continue;
        io.AddMouseButtonEvent(0, true);
        drawFrame(emitter);
        io.AddMouseButtonEvent(0, false);
        drawFrame(emitter);
        io.AddMousePosEvent(-1.0f, -1.0f);
        drawFrame(emitter);
        drawFrame(emitter);
        return true;
    }
    return false;
}

} // namespace

static void testTheSectionDrawsEveryShapeAndDirectionAndChangesNothingItWasNotTold() {
    HeadlessImGui imgui;
    int frames = 0;
    int unclean = 0;
    for (int shape = 0; shape <= static_cast<int>(EmitterShape::Edge); ++shape) {
        for (int direction = 0; direction <= static_cast<int>(EmitterDirection::Spread); ++direction) {
            for (const size_t bursts : {size_t{0}, size_t{3}, kMaxBurstsPerEmitter}) {
                ParticleEmitterComponent emitter;
                emitter.shape = static_cast<EmitterShape>(shape);
                emitter.direction = static_cast<EmitterDirection>(direction);
                emitter.bursts.assign(bursts, EmitterBurst{0.5f, 4u, 2u, 0.25f});
                const std::string before = authored(emitter);
                const DrawResult result = drawFrame(emitter);
                ++frames;
                if (result.changed || authored(emitter) != before || result.idStackBefore != result.idStackAfter || !isFresh(emitter)) ++unclean;
            }
        }
    }
    CHECK_MSG(frames == 8 * 4 * 3, "every shape against every direction against three burst lists was drawn");
    CHECK_MSG(unclean == 0, "and none of them changed a field, returned a change, started the emitter, or unbalanced the ID stack");
}

static void testEmitRateAndLifetimeAreHeldToTheirFloorAndNothingElse() {
    // The old inspector made 1..100 and 0.1..10 of these. A DRAG is what shows a range (a value the section is merely handed is not touched),
    // so the pointer drags each of them past the old ceiling and then down past the floor: 0 is where the floor is, and 1 is where it was.
    HeadlessImGui imgui;
    ParticleEmitterComponent emitter;
    drawFrame(emitter);
    drawFrame(emitter);

    CHECK_MSG(drag(emitter, "Emit Rate", 40.0f, 400.0f), "the Emit Rate field is on the window");
    CHECK_MSG(emitter.emitRate > 100.5f, "dragged right it goes past the old ceiling of 100");
    emitter.emitRate = 50.0f;
    CHECK_MSG(drag(emitter, "Emit Rate", 440.0f, -400.0f), "and drags back");
    CHECK_MSG(emitter.emitRate == 0.0f, "down to 0, which is allowed (the old floor was 1)");

    CHECK_MSG(drag(emitter, "Lifetime", 40.0f, 400.0f), "the Lifetime field is on the window");
    CHECK_MSG(emitter.particleLifetime > 10.5f, "dragged right it goes past the old ceiling of 10");
    emitter.particleLifetime = 5.0f;
    CHECK_MSG(drag(emitter, "Lifetime", 440.0f, -400.0f), "and drags back");
    CHECK_MSG(emitter.particleLifetime == 0.0f, "down to 0 and not below it (the old floor was 0.1)");
}

static void testAddingAndRemovingABurstAndThePreviewRow() {
    HeadlessImGui imgui;
    entt::registry registry;
    const entt::entity entity = addEmitter(registry, 0.0f);   // no rate: the only particles are the ones the Burst button asks for
    auto& emitter = registry.get<ParticleEmitterComponent>(entity);

    // Settle the window: a click needs the frame before to know what is under the pointer.
    drawFrame(emitter);
    drawFrame(emitter);

    g_changedFrames = 0;
    CHECK_MSG(click(emitter, ICON_FA_PLUS "  Add Burst"), "the Add Burst button is on the window");
    CHECK_MSG(emitter.bursts.size() == 1u && emitter.bursts[0] == EmitterBurst{}, "one press adds one default burst");
    CHECK_MSG(g_changedFrames == 1, "and the frame of the press says the section changed something (the editor's one undo step)");
    CHECK_MSG(click(emitter, ICON_FA_PLUS "  Add Burst") && emitter.bursts.size() == 2u, "and another");
    CHECK_MSG(click(emitter, ICON_FA_PLUS "  Add Burst") && emitter.bursts.size() == 3u, "and a third");

    // Mark them, and press a trash can: its ID is the icon in the scope of its row. The middle row first (a trash can that always removed the first
    // would pass a test that only ever pressed the first row's), then the first.
    if (emitter.bursts.size() >= 3u) {
        emitter.bursts[0].count = 11u;
        emitter.bursts[1].count = 22u;
        emitter.bursts[2].count = 33u;
    }
    g_changedFrames = 0;
    CHECK_MSG(click(emitter, "1|" ICON_FA_TRASH) && emitter.bursts.size() == 2u, "a trash can removes the burst on its row");
    CHECK_MSG(g_changedFrames == 1, "and the frame of the press says the section changed something");
    CHECK_MSG(emitter.bursts.size() == 2u && emitter.bursts[0].count == 11u && emitter.bursts[1].count == 33u, "the one that went was the middle one");
    CHECK_MSG(click(emitter, "0|" ICON_FA_TRASH) && emitter.bursts.size() == 1u, "and the first row's removes the first");
    CHECK_MSG(!emitter.bursts.empty() && emitter.bursts[0].count == 33u, "the one that stayed was the last");

    CHECK_MSG(click(emitter, ICON_FA_PLAY "  Play") && emitter.playState == EmitterPlayState::Playing, "Play starts the emitter");
    CHECK_MSG(click(emitter, ICON_FA_PAUSE "  Pause") && emitter.playState == EmitterPlayState::Paused, "Pause pauses it");
    CHECK_MSG(click(emitter, ICON_FA_PLAY "  Play") && emitter.playState == EmitterPlayState::Playing, "Play resumes it");
    CHECK_MSG(click(emitter, ICON_FA_STOP "  Stop") && emitter.playState == EmitterPlayState::Stopped, "Stop stops it");

    CHECK_MSG(click(emitter, ICON_FA_FIRE "  Burst") && emitter.pendingBurst == 10u, "Burst asks for the ten of its field");
    ParticleSystem::Preview(registry, entity, 1.0f / 60.0f);
    CHECK_MSG(liveOf(emitter) == 10u && emitter.pendingBurst == 0u, "and the next frame throws them");
    CHECK_MSG(click(emitter, "Clear") && liveOf(emitter) == 0u, "Clear removes what is alive");

    // None of those was an edit: the authored fields are the two bursts' worth of changes and nothing else.
    ParticleEmitterComponent expected;
    expected.maxParticles = 512;
    expected.emitRate = 0.0f;
    expected.particleLifetime = 2.0f;
    expected.bursts = {EmitterBurst{}};
    expected.bursts[0].count = 33u;
    CHECK_MSG(authored(emitter) == authored(expected), "and the authored fields are the one burst and nothing else");
}

static void testEachFieldOfABurstRowEditsItsOwnFieldAndSaysSo() {
    // Four widgets in a row, one per field of EmitterBurst, each with a floor of its own (time and interval 0, count 0, cycles 1) and the counts a
    // ceiling (100,000 and the system's 1,024). A drag shows the direction the field goes, a typed number the floor and the ceiling; the second row
    // is the one pressed, so a widget that wrote the first row's field (or the wrong field of its own) is seen.
    HeadlessImGui imgui;
    ParticleEmitterComponent emitter;
    emitter.bursts = {EmitterBurst{1.0f, 20u, 3u, 0.5f}, EmitterBurst{2.0f, 30u, 4u, 0.75f}};
    const EmitterBurst first = emitter.bursts[0];
    drawFrame(emitter);
    drawFrame(emitter);

    g_changedFrames = 0;
    CHECK_MSG(dragOn(emitter, "1|##time", 80.0f), "the second row's Time field is on the window");
    CHECK_MSG(emitter.bursts[1].time > 2.5f, "dragged right it grows");
    CHECK_MSG(emitter.bursts[1].count == 30u && emitter.bursts[1].cycles == 4u && emitter.bursts[1].interval == 0.75f, "and no other field of its row moved");
    CHECK_MSG(g_changedFrames > 0, "and the section says it changed something");

    g_changedFrames = 0;
    CHECK_MSG(dragOn(emitter, "1|##count", 80.0f), "the Count field is on the window");
    CHECK_MSG(emitter.bursts[1].count > 40u, "dragged right it grows");
    CHECK_MSG(emitter.bursts[1].cycles == 4u && emitter.bursts[1].interval == 0.75f, "and no other field of its row moved");
    CHECK_MSG(g_changedFrames > 0, "and the section says it changed something");

    g_changedFrames = 0;
    CHECK_MSG(dragOn(emitter, "1|##cycles", 80.0f), "the Cycles field is on the window");
    CHECK_MSG(emitter.bursts[1].cycles > 4u, "dragged right it grows");
    CHECK_MSG(emitter.bursts[1].interval == 0.75f, "and the Interval beside it did not move");
    CHECK_MSG(g_changedFrames > 0, "and the section says it changed something");

    g_changedFrames = 0;
    CHECK_MSG(dragOn(emitter, "1|##interval", 80.0f), "the Interval field is on the window");
    CHECK_MSG(emitter.bursts[1].interval > 1.0f, "dragged right it grows");
    CHECK_MSG(g_changedFrames > 0, "and the section says it changed something");
    CHECK_MSG(emitter.bursts[0] == first, "and the first row never changed");

    // The floors and the ceilings, typed (a drag stops at a range whatever the flags say; a typed number only if the widget says so).
    CHECK_MSG(typeInto(emitter, "1|##time", "-1") && emitter.bursts[1].time == 0.0f, "a typed -1 s is held to the floor, 0");
    CHECK_MSG(typeInto(emitter, "1|##interval", "-1") && emitter.bursts[1].interval == 0.0f, "a typed -1 s of interval is held to the floor, 0");
    CHECK_MSG(typeInto(emitter, "1|##count", "-3") && emitter.bursts[1].count == 0u, "a typed -3 particles is held to the floor, 0");
    CHECK_MSG(typeInto(emitter, "1|##count", "999999") && emitter.bursts[1].count == 100000u, "and a typed 999999 to the ceiling, 100,000");
    CHECK_MSG(typeInto(emitter, "1|##cycles", "0") && emitter.bursts[1].cycles == 1u, "a typed 0 cycles is held to the floor, 1 (a burst fires at least once)");
    CHECK_MSG(typeInto(emitter, "1|##cycles", "99999") && emitter.bursts[1].cycles == ParticleSystem::kMaxBurstCycles, "and a typed 99999 to the system's own ceiling");
    CHECK_MSG(emitter.bursts[0] == first, "none of which touched the first row");
}

static void testATypedValueObeysTheFloorToo() {
    // A drag is clamped by its range whatever flags it has; a number TYPED into it (Ctrl+click) is clamped only if the widget says so, and a typed
    // -5 is a negative rate or a negative lifetime that a person did not mean. The control: a typed value past the old ceilings does stay.
    HeadlessImGui imgui;
    ParticleEmitterComponent emitter;
    drawFrame(emitter);
    drawFrame(emitter);

    CHECK_MSG(typeInto(emitter, "Emit Rate", "500"), "the Emit Rate field takes a typed number");
    CHECK_MSG(emitter.emitRate == 500.0f, "a typed 500 stays (the old ceiling was 100)");
    CHECK_MSG(typeInto(emitter, "Emit Rate", "-5"), "and takes another");
    CHECK_MSG(emitter.emitRate == 0.0f, "a typed -5 is held to the floor, 0");

    CHECK_MSG(typeInto(emitter, "Lifetime", "30") && emitter.particleLifetime == 30.0f, "a typed 30 stays as a lifetime (the old ceiling was 10)");
    CHECK_MSG(typeInto(emitter, "Lifetime", "-2") && emitter.particleLifetime == 0.0f, "a typed -2 is held to the floor, 0");
}

static void testTheAddButtonStopsWhereTheSceneReaderStops() {
    // A scene keeps kMaxBurstsPerEmitter bursts and says so about the rest, so the button that makes more is disabled at that number: one below it
    // still adds, and at it does not. (The list is 6,000 pixels long, so this window is tall.)
    HeadlessImGui imgui(9000.0f, 8200.0f);
    ParticleEmitterComponent emitter;
    emitter.bursts.assign(kMaxBurstsPerEmitter - 1u, EmitterBurst{});
    drawFrame(emitter);
    drawFrame(emitter);

    CHECK_MSG(click(emitter, ICON_FA_PLUS "  Add Burst") && emitter.bursts.size() == kMaxBurstsPerEmitter, "one below the cap the button adds the last burst");
    click(emitter, ICON_FA_PLUS "  Add Burst");   // may not be found at all: a disabled button is not a thing the pointer can press
    CHECK_MSG(emitter.bursts.size() == kMaxBurstsPerEmitter, "and at the cap it adds none");
}

static void testEveryAuthoredFieldHasAWidgetThatWritesItAndNothingElse() {
    // The widgets are found by the pointer and pressed: a field the section forgot, or bound to its neighbour, is a change of the wrong name (or none).
    struct Drag { const char* label; const char* wrote; EmitterShape shape; EmitterDirection direction; };
    const Drag drags[] = {
        {"Emit Rate", "emitRate", EmitterShape::Point, EmitterDirection::Legacy},
        {"Lifetime", "particleLifetime", EmitterShape::Point, EmitterDirection::Legacy},
        {"Max Particles", "maxParticles", EmitterShape::Point, EmitterDirection::Legacy},
        {"Particle Size", "particleSize", EmitterShape::Point, EmitterDirection::Legacy},
        {"Start Color>##X", "startColor.x", EmitterShape::Point, EmitterDirection::Legacy},
        {"End Color>##W", "endColor.w", EmitterShape::Point, EmitterDirection::Legacy},
        {"Shape Size>0>", "shapeSize.x", EmitterShape::Box, EmitterDirection::Legacy},
        {"Shape Size>1>", "shapeSize.y", EmitterShape::Box, EmitterDirection::Legacy},
        {"Shape Size>2>", "shapeSize.z", EmitterShape::Box, EmitterDirection::Legacy},
        {"Velocity Range>0>", "velocityRange.x", EmitterShape::Point, EmitterDirection::Legacy},
        {"Velocity Range>2>", "velocityRange.z", EmitterShape::Point, EmitterDirection::Legacy},
        {"Angle", "coneAngle", EmitterShape::Cone, EmitterDirection::Legacy},
        {"Angle", "coneAngle", EmitterShape::Point, EmitterDirection::Spread},
        {"Axis>0>", "directionAxis.x", EmitterShape::Point, EmitterDirection::Axis},
        {"Axis>2>", "directionAxis.z", EmitterShape::Point, EmitterDirection::Spread},
        {"Speed Min", "speedMin", EmitterShape::Point, EmitterDirection::Outward},
        {"Speed Max", "speedMax", EmitterShape::Point, EmitterDirection::Outward},
        {"Duration", "duration", EmitterShape::Point, EmitterDirection::Legacy},
    };
    for (const Drag& d : drags) {
        HeadlessImGui imgui;
        ParticleEmitterComponent emitter;
        emitter.shape = d.shape;
        emitter.direction = d.direction;
        // Exact bytes over 255: the colour widget writes every channel back as a byte over 255, and a channel that was not one would move too.
        emitter.startColor = glm::vec4(26.0f / 255.0f, 51.0f / 255.0f, 77.0f / 255.0f, 102.0f / 255.0f);
        emitter.endColor = glm::vec4(128.0f / 255.0f, 153.0f / 255.0f, 179.0f / 255.0f, 102.0f / 255.0f);
        drawFrame(emitter);
        drawFrame(emitter);
        const ParticleEmitterComponent before = emitter;
        g_changedFrames = 0;
        const bool found = dragOn(emitter, d.label, 60.0f);
        CHECK_MSG(found, d.label);
        CHECK_MSG(changedFields(before, emitter) == d.wrote, (std::string(d.label) + " writes " + d.wrote + " and only that, wrote [" + changedFields(before, emitter) + "]").c_str());
        CHECK_MSG(g_changedFrames > 0, (std::string(d.label) + " says the section changed something").c_str());
    }

    struct Toggle { const char* label; const char* wrote; EmitterShape shape; };
    const Toggle toggles[] = {
        {"Shell Only", "shapeShell", EmitterShape::Sphere},
        {"Loop", "loop", EmitterShape::Point},
        {"Prewarm", "prewarm", EmitterShape::Point},
        {"Play On Awake", "playOnAwake", EmitterShape::Point},
    };
    for (const Toggle& t : toggles) {
        HeadlessImGui imgui;
        ParticleEmitterComponent emitter;
        emitter.shape = t.shape;
        drawFrame(emitter);
        drawFrame(emitter);
        const ParticleEmitterComponent before = emitter;
        g_changedFrames = 0;
        CHECK_MSG(click(emitter, t.label), t.label);
        CHECK_MSG(changedFields(before, emitter) == t.wrote, (std::string(t.label) + " toggles " + t.wrote + " and only that, wrote [" + changedFields(before, emitter) + "]").c_str());
        CHECK_MSG(g_changedFrames == 1, (std::string(t.label) + " says the section changed something, once").c_str());
    }

    {
        // The seed is a 32-bit unsigned number: a number past 2^31 stays what was typed (a signed drag would stop there).
        HeadlessImGui imgui;
        ParticleEmitterComponent emitter;
        drawFrame(emitter);
        drawFrame(emitter);
        const ParticleEmitterComponent before = emitter;
        g_changedFrames = 0;
        CHECK_MSG(typeInto(emitter, "Seed", "4000000000"), "the Seed field takes a typed number");
        CHECK_MSG(emitter.seed == 4000000000u, "a typed 4,000,000,000 is the seed");
        CHECK_MSG(changedFields(before, emitter) == "seed", "and nothing else changed");
        CHECK_MSG(g_changedFrames > 0, "and the section says it changed something");
    }

    {
        // The two combos: each item is a popup row, pressed by the pointer.
        HeadlessImGui imgui;
        ParticleEmitterComponent emitter;
        drawFrame(emitter);
        drawFrame(emitter);
        ParticleEmitterComponent before = emitter;
        g_changedFrames = 0;
        CHECK_MSG(pickCombo(emitter, "Shape", static_cast<int>(EmitterShape::Cone), "Cone"), "the Shape combo opens and has a Cone row");
        CHECK_MSG(emitter.shape == EmitterShape::Cone, "pressing Cone makes the shape a cone");
        CHECK_MSG(changedFields(before, emitter) == "shape", "and nothing else changed");
        CHECK_MSG(g_changedFrames > 0, "and the section says it changed something");

        before = emitter;
        g_changedFrames = 0;
        CHECK_MSG(pickCombo(emitter, "Direction", static_cast<int>(EmitterDirection::Axis), "Along an axis"), "the Direction combo opens and has an axis row");
        CHECK_MSG(emitter.direction == EmitterDirection::Axis, "pressing it makes the direction an axis");
        CHECK_MSG(changedFields(before, emitter) == "direction", "and nothing else changed");
        CHECK_MSG(g_changedFrames > 0, "and the section says it changed something");
    }
}

// What a particle looks like (HK14): the picture's path is a text box, the sheet two numbers and a box, shown only with a picture.
static void testTheLookFieldsWriteTheirOwnFieldAndShowWithAPicture() {
    {
        HeadlessImGui imgui;
        ParticleEmitterComponent emitter;
        drawFrame(emitter);
        drawFrame(emitter);
        CHECK_MSG(!appears(emitter, "Atlas Columns") && !appears(emitter, "Atlas Rows") && !appears(emitter, "Frame Over Life"),
                  "without a picture there is no sheet to cut");
        const ParticleEmitterComponent before = emitter;
        g_changedFrames = 0;
        CHECK_MSG(typeInto(emitter, "Texture", "spark.png"), "the Texture box takes a typed path");
        CHECK_MSG(emitter.texturePath == "spark.png", "which is the path: " + emitter.texturePath);
        CHECK_MSG(changedFields(before, emitter) == "texturePath", "and nothing else changed: " + changedFields(before, emitter));
        CHECK_MSG(g_changedFrames > 0, "and the section says it changed something");
        CHECK_MSG(appears(emitter, "Atlas Columns") && appears(emitter, "Atlas Rows") && appears(emitter, "Frame Over Life"),
                  "with a picture the sheet can be cut");
    }
    for (const char* which : {"Atlas Columns", "Atlas Rows"}) {
        HeadlessImGui imgui;
        ParticleEmitterComponent emitter;
        emitter.texturePath = "spark.png";
        drawFrame(emitter);
        drawFrame(emitter);
        const ParticleEmitterComponent before = emitter;
        g_changedFrames = 0;
        CHECK_MSG(typeInto(emitter, which, "8"), which);
        const std::string wrote = std::string(which) == "Atlas Columns" ? "atlasColumns" : "atlasRows";
        CHECK_MSG(changedFields(before, emitter) == wrote, std::string(which) + " writes " + wrote + ", wrote [" + changedFields(before, emitter) + "]");
        CHECK_MSG((std::string(which) == "Atlas Columns" ? emitter.atlasColumns : emitter.atlasRows) == 8u, "a typed 8 is 8");
        CHECK_MSG(typeInto(emitter, which, "0"), "takes another");
        CHECK_MSG((std::string(which) == "Atlas Columns" ? emitter.atlasColumns : emitter.atlasRows) == 1u, "and a typed 0 is held to 1");
    }
    {
        HeadlessImGui imgui;
        ParticleEmitterComponent emitter;
        emitter.texturePath = "spark.png";
        drawFrame(emitter);
        drawFrame(emitter);
        const ParticleEmitterComponent before = emitter;
        g_changedFrames = 0;
        CHECK_MSG(click(emitter, "Frame Over Life"), "Frame Over Life");
        CHECK_MSG(changedFields(before, emitter) == "frameOverLife", "toggles it and only that: " + changedFields(before, emitter));
        CHECK_MSG(g_changedFrames == 1, "once");
    }
    // How it is blended and lit is offered with and without a picture: a cube can be added up too.
    {
        HeadlessImGui imgui;
        ParticleEmitterComponent emitter;
        drawFrame(emitter);
        drawFrame(emitter);
        ParticleEmitterComponent before = emitter;
        g_changedFrames = 0;
        CHECK_MSG(pickCombo(emitter, "Blend", static_cast<int>(MaterialComponent::BlendMode::Additive), "Additive"), "the Blend combo opens and has an Additive row");
        CHECK_MSG(emitter.blend == MaterialComponent::BlendMode::Additive, "pressing it adds the particles");
        CHECK_MSG(changedFields(before, emitter) == "blend", "and nothing else changed: " + changedFields(before, emitter));
        CHECK_MSG(g_changedFrames > 0, "and the section says it changed something");
        before = emitter;
        g_changedFrames = 0;
        CHECK_MSG(pickCombo(emitter, "Blend", static_cast<int>(MaterialComponent::BlendMode::Premultiplied), "Premultiplied"), "and a Premultiplied one");
        CHECK_MSG(emitter.blend == MaterialComponent::BlendMode::Premultiplied, "which it becomes");
        before = emitter;
        g_changedFrames = 0;
        CHECK_MSG(click(emitter, "Unlit"), "Unlit");
        CHECK_MSG(changedFields(before, emitter) == "unlit" && emitter.unlit, "toggles it and only that: " + changedFields(before, emitter));
        CHECK_MSG(g_changedFrames == 1, "once");
    }
}

// Each keystroke that reached the component would be acquired as a texture (RenderSystem::SyncResources), and each partial name that fails logs an error and
// is kept in the registry under that name. So the box writes on Enter or on leaving it, as the other path boxes of the inspector do, and Escape gives it up.
static void testTheTextureBoxWritesAPathWhenItIsFinishedAndNotWhileItIsTyped() {
    HeadlessImGui imgui;
    ImGuiIO& io = ImGui::GetIO();
    // Clicks the empty box and types, leaving it active.
    const auto start = [&](ParticleEmitterComponent& emitter, const char* text) {
        drawFrame(emitter);
        drawFrame(emitter);
        CHECK_MSG(click(emitter, "Texture"), "the Texture box is there to click");
        const std::optional<ImVec2> at = find(emitter, "Texture");
        io.AddMousePosEvent(at->x, at->y);
        drawFrame(emitter);
        io.AddMouseButtonEvent(0, true);
        drawFrame(emitter);
        io.AddMouseButtonEvent(0, false);
        drawFrame(emitter);
        g_changedFrames = 0;
        io.AddInputCharactersUTF8(text);
        drawFrame(emitter);
        drawFrame(emitter);
    };
    const auto key = [&](ParticleEmitterComponent& emitter, ImGuiKey k) {
        io.AddKeyEvent(k, true);
        drawFrame(emitter);
        io.AddKeyEvent(k, false);
        drawFrame(emitter);
        drawFrame(emitter);
    };
    {
        ParticleEmitterComponent emitter;
        start(emitter, "spa");
        CHECK_MSG(emitter.texturePath.empty() && g_changedFrames == 0, "a half-typed path is not the emitter's: [" + emitter.texturePath + "]");
        io.AddInputCharactersUTF8("rk.png");
        drawFrame(emitter);
        key(emitter, ImGuiKey_Enter);
        CHECK_MSG(emitter.texturePath == "spark.png", "Enter writes it: [" + emitter.texturePath + "]");
        CHECK_MSG(g_changedFrames == 1, "once: " + std::to_string(g_changedFrames));
    }
    {
        ParticleEmitterComponent emitter;
        start(emitter, "flame.png");
        CHECK(emitter.texturePath.empty());
        io.AddMousePosEvent(700.0f, 880.0f);   // away from every widget
        drawFrame(emitter);
        io.AddMouseButtonEvent(0, true);
        drawFrame(emitter);
        io.AddMouseButtonEvent(0, false);
        drawFrame(emitter);
        drawFrame(emitter);
        CHECK_MSG(emitter.texturePath == "flame.png", "leaving the box writes it: [" + emitter.texturePath + "]");
        CHECK_MSG(g_changedFrames == 1, "once: " + std::to_string(g_changedFrames));
    }
    {
        ParticleEmitterComponent emitter;
        start(emitter, "gone.png");
        key(emitter, ImGuiKey_Escape);
        CHECK_MSG(emitter.texturePath.empty() && g_changedFrames == 0, "Escape gives it up: [" + emitter.texturePath + "]");
    }
}

static void testTheSectionShowsTheFieldsTheChosenShapeAndDirectionUse() {
    // What is not used is not drawn: a field that did nothing would be a promise the system does not keep.
    struct Case { EmitterShape shape; EmitterDirection direction; bool size, shell, velocity, axis, angle, speed; };
    const Case cases[] = {
        //  shape                direction                    size   shell  vel    axis   angle  speed
        {EmitterShape::Point,    EmitterDirection::Legacy,    false, false, true,  false, false, false},
        {EmitterShape::Sphere,   EmitterDirection::Legacy,    true,  true,  true,  false, false, false},
        {EmitterShape::Edge,     EmitterDirection::Legacy,    true,  false, true,  false, false, false},
        {EmitterShape::Cone,     EmitterDirection::Legacy,    true,  true,  true,  false, true,  false},
        {EmitterShape::Point,    EmitterDirection::Outward,   false, false, false, false, false, true},
        {EmitterShape::Point,    EmitterDirection::Axis,      false, false, false, true,  false, true},
        {EmitterShape::Point,    EmitterDirection::Spread,    false, false, false, true,  true,  true},
    };
    int checked = 0;
    for (const Case& c : cases) {
        HeadlessImGui imgui;
        ParticleEmitterComponent emitter;
        emitter.shape = c.shape;
        emitter.direction = c.direction;
        const std::string name = "shape " + std::to_string(static_cast<int>(c.shape)) + " direction " + std::to_string(static_cast<int>(c.direction));
        CHECK_MSG(appears(emitter, "Shape Size>0>") == c.size, (name + ": Shape Size").c_str());
        CHECK_MSG(appears(emitter, "Shell Only") == c.shell, (name + ": Shell Only").c_str());
        CHECK_MSG(appears(emitter, "Velocity Range>0>") == c.velocity, (name + ": Velocity Range").c_str());
        CHECK_MSG(appears(emitter, "Axis>0>") == c.axis, (name + ": Axis").c_str());
        CHECK_MSG(appears(emitter, "Angle") == c.angle, (name + ": Angle").c_str());
        CHECK_MSG(appears(emitter, "Speed Min") == c.speed, (name + ": Speed Min").c_str());
        CHECK_MSG(appears(emitter, "Speed Max") == c.speed, (name + ": Speed Max").c_str());
        ++checked;
    }
    CHECK_MSG(checked == 7, "every case was run");
}

static void testTheStatusLineSaysWhatTheEmitterIsDoing() {
    ParticleEmitterComponent emitter;
    CHECK_MSG(EmitterInspector::StatusLine(emitter) == "Idle  -  0 live  -  0.00 s into the run", "a fresh emitter is idle with nothing alive");

    emitter.particles.resize(5);
    emitter.particles[1].active = true;
    emitter.particles[3].active = true;
    emitter.particles[4].active = true;
    emitter.systemTime = 1.5f;
    emitter.playState = EmitterPlayState::Playing;
    CHECK_MSG(EmitterInspector::StatusLine(emitter) == "Playing  -  3 live  -  1.50 s into the run", "a playing one counts the live slots (not the slots) and says the time");
    emitter.playState = EmitterPlayState::Paused;
    CHECK_MSG(EmitterInspector::StatusLine(emitter) == "Paused  -  3 live  -  1.50 s into the run", "paused");
    emitter.playState = EmitterPlayState::Stopped;
    CHECK_MSG(EmitterInspector::StatusLine(emitter) == "Stopped  -  3 live  -  1.50 s into the run", "stopped");
}

static void testTheBurstCountFieldIsWhatTheBurstButtonAsksFor() {
    HeadlessImGui imgui;
    ParticleEmitterComponent emitter;
    drawFrame(emitter);
    drawFrame(emitter);
    CHECK_MSG(typeInto(emitter, "##burst", "7"), "the field beside the Burst button takes a typed number");
    CHECK_MSG(click(emitter, ICON_FA_FIRE "  Burst") && emitter.pendingBurst == 7u, "and the button asks for that many");
    CHECK_MSG(typeInto(emitter, "##burst", "-4"), "a typed negative number is taken");
    emitter.pendingBurst = 0u;
    CHECK_MSG(click(emitter, ICON_FA_FIRE "  Burst") && emitter.pendingBurst == 0u, "and held to 0 (a burst of nothing, not four billion)");
    CHECK_MSG(typeInto(emitter, "##burst", "10"), "put back to ten for the next suite");
}

static void runTests() {
    testAnEmitterNobodyStartedIsNeverPreviewed();
    testAStartedEmitterIsSteppedExactlyAsPreviewIs();
    testAnEmitterTheUserBurstsIsSteppedWithoutStartingIt();
    testChangingTheSelectionEndsThePreview();
    testLeavingEditModeEndsThePreview();
    testAStaleSelectionIsNotAnError();
    testAStoppedEmittersParticlesFinishAndAPausedOnesWait();
    testThePreviewNeverReachesTheHash();
    testTheSectionDrawsEveryShapeAndDirectionAndChangesNothingItWasNotTold();
    testEmitRateAndLifetimeAreHeldToTheirFloorAndNothingElse();
    testAddingAndRemovingABurstAndThePreviewRow();
    testEachFieldOfABurstRowEditsItsOwnFieldAndSaysSo();
    testATypedValueObeysTheFloorToo();
    testTheAddButtonStopsWhereTheSceneReaderStops();
    testEveryAuthoredFieldHasAWidgetThatWritesItAndNothingElse();
    testTheLookFieldsWriteTheirOwnFieldAndShowWithAPicture();
    testTheTextureBoxWritesAPathWhenItIsFinishedAndNotWhileItIsTyped();
    testTheSectionShowsTheFieldsTheChosenShapeAndDirectionUse();
    testTheStatusLineSaysWhatTheEmitterIsDoing();
    testTheBurstCountFieldIsWhatTheBurstButtonAsksFor();
}

TEST_MAIN("test_emitterui", 220)
