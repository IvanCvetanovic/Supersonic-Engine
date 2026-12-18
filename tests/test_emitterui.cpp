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
    ParticleSystem::Play(registry.get<ParticleEmitterComponent>(entity));
    for (int i = 0; i < 20; ++i) preview.Drive(registry, entity, false, 1.0f / 60.0f);
    CHECK_MSG(registry.get<ParticleEmitterComponent>(entity).spawnCount == 0u, "and while Play is on it steps nothing");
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

struct HeadlessImGui {
    explicit HeadlessImGui(float windowHeight = 4100.0f, float findDepth = 1500.0f) {
        g_windowHeight = windowHeight;
        g_findDepth = findDepth;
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

// One frame with the section in a window that is big enough to hold all of it. `labels` are widget labels whose IDs are reported back.
DrawResult drawFrame(ParticleEmitterComponent& emitter, const std::vector<std::string>& labels = {}) {
    DrawResult result;
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f));
    ImGui::SetNextWindowSize(ImVec2(760.0f, g_windowHeight));
    ImGui::Begin("Emitter", nullptr, ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse);
    result.idStackBefore = ImGui::GetCurrentWindow()->IDStack.Size;
    result.changed = EmitterInspector::Draw(emitter);
    result.idStackAfter = ImGui::GetCurrentWindow()->IDStack.Size;
    result.hovered = ImGui::GetCurrentContext()->HoveredId;
    for (const std::string& label : labels) {
        // "<row>|<label>": a widget inside the scope the burst list pushes for that row.
        const bool inRow = label.size() > 2 && label[0] >= '0' && label[0] <= '9' && label[1] == '|';
        if (inRow) ImGui::PushID(label[0] - '0');
        result.wanted.push_back(ImGui::GetID(label.c_str() + (inRow ? 2 : 0)));
        if (inRow) ImGui::PopID();
    }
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
    add(e.emitRate); add(e.particleLifetime); add(e.particleSize); add(e.coneAngle); add(e.speedMin); add(e.speedMax); add(e.duration);
    add3(e.velocityRange); add3(e.shapeSize); add3(e.directionAxis);
    for (int i = 0; i < 4; ++i) { add(e.startColor[i]); add(e.endColor[i]); }
    for (const EmitterBurst& b : e.bursts) { add(b.time); text += std::to_string(b.count) + "," + std::to_string(b.cycles) + ","; add(b.interval); }
    return text;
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

    CHECK_MSG(click(emitter, ICON_FA_PLUS "  Add Burst"), "the Add Burst button is on the window");
    CHECK_MSG(emitter.bursts.size() == 1u && emitter.bursts[0] == EmitterBurst{}, "one press adds one default burst");
    CHECK_MSG(click(emitter, ICON_FA_PLUS "  Add Burst") && emitter.bursts.size() == 2u, "and another");
    CHECK_MSG(click(emitter, ICON_FA_PLUS "  Add Burst") && emitter.bursts.size() == 3u, "and a third");

    // Mark them, and press a trash can: its ID is the icon in the scope of its row. The middle row first (a trash can that always removed the first
    // would pass a test that only ever pressed the first row's), then the first.
    if (emitter.bursts.size() >= 3u) {
        emitter.bursts[0].count = 11u;
        emitter.bursts[1].count = 22u;
        emitter.bursts[2].count = 33u;
    }
    CHECK_MSG(click(emitter, "1|" ICON_FA_TRASH) && emitter.bursts.size() == 2u, "a trash can removes the burst on its row");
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
    testATypedValueObeysTheFloorToo();
    testTheAddButtonStopsWhereTheSceneReaderStops();
}

TEST_MAIN("test_emitterui", 57)
