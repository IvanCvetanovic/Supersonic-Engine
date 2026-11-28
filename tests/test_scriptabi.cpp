// The script plugin ABI (core/ScriptPluginApi.h) as a contract rather than as a header.
//
// Version 13 was reached by three revisions that each changed what a call answers and no
// struct, and the pins that were written to stop the other kind of change - a struct that
// moved while the version integer did not - were wrapped in `#if SUPERSONIC_SCRIPT_API_VERSION
// == 10`, so they compiled to nothing from version 11 on and said they held. Nothing here
// loads a plugin (test_hotreload does that, with real libraries): it holds the parts of the
// contract an engine build can get wrong by itself.
//
//  - the BLOCKS the engine hands a script have every slot wired. They are built with
//    positional initialisers, so a member added to the header and forgotten in the engine is
//    a missing initialiser: a warning under GCC and Clang -Wextra, nothing at all under MSVC
//    /W4, where it is a null pointer a plugin calls.
//  - the PINS are unconditional and hold for every minor.
//  - the GATE: which plugins load, which are refused, and what the refusal says.
//  - the ENTITY TOKEN a script holds: 64 bits, a stable id plus the scene's generation, zero
//    for nothing, and no way to name an entity of a scene that has been replaced.
//  - the order-independence of what a script can read and write of another entity's position.

#include "TestHarness.hpp"

#include "core/Components.hpp"
#include "core/ContactTracker.hpp"
#include "core/EntityIds.hpp"
#include "core/HotReloadEngine.hpp"
#include "core/Log.hpp"
#include "core/PhysicsSystem.hpp"
#include "core/SceneSerializer.hpp"
#include "core/ScriptEngine.hpp"
#include "core/ScriptPluginApi.h"
#include "core/ScriptRegistry.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <cstdint>
#include <cstring>
#include <fstream>
#include <optional>
#include <regex>
#include <sstream>
#include <string>
#include <vector>

using namespace Supersonic;

// What a plugin writes at file scope instead of two hand-written exports: the version and
// the minor, both from the header the plugin was compiled against. Compiled here so the
// macro itself is under test (the sample plugin and the real test libraries use it too).
SUPERSONIC_SCRIPT_PLUGIN_EXPORTS

namespace {

uint32_t bitsOf(float value) {
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}

bool sameBits(const float (&a)[3], const glm::vec3& b) {
    return bitsOf(a[0]) == bitsOf(b.x) && bitsOf(a[1]) == bitsOf(b.y) && bitsOf(a[2]) == bitsOf(b.z);
}

entt::entity addScripted(entt::registry& registry, const char* script, const glm::vec3& position) {
    const entt::entity entity = registry.create();
    registry.emplace<TransformComponent>(entity).position = position;
    registry.emplace<ScriptComponent>(entity).scriptName = script;
    return entity;
}

// One simulation tick as the app runs it: the script pass, then what the scripts queued.
void tick(entt::registry& registry) {
    ScriptEngine::Update(registry, 1.0f / 60.0f);
    ScriptEngine::ApplyPendingCommands(registry);
}

// The values a probe script saw, reset by each case.
struct Seen {
    SupersonicEntity entityId{0};
    unsigned int reserved0{0xFFFFFFFFu};
    bool everyBlockPresent{false};
    float local[3]{9, 9, 9};
    float world[3]{9, 9, 9};
    float self[3]{9, 9, 9};
    float working[3]{9, 9, 9};
    int targetValid{-1};
};
Seen g_seen;
SupersonicEntity g_target = 0;
float g_move[3] = {0, 0, 0};

void probeScript(SupersonicScriptContext* ctx) {
    g_seen.entityId = ctx->entityId;
    g_seen.reserved0 = ctx->reserved0;
    g_seen.everyBlockPresent = ctx->input && ctx->physics && ctx->animation && ctx->ui && ctx->data &&
                               ctx->world && ctx->log;
}

void moverScript(SupersonicScriptContext* ctx) { ctx->position[0] += 10.0f; }

void readerScript(SupersonicScriptContext* ctx) {
    const SupersonicScriptWorld* world = ctx->world;
    g_seen.targetValid = world->entityValid(world->opaque, g_target);
    world->getPosition(world->opaque, g_target, g_seen.local);
    world->getWorldPosition(world->opaque, g_target, g_seen.world);
    world->getPosition(world->opaque, ctx->entityId, g_seen.self);
    for (int i = 0; i < 3; ++i) g_seen.working[i] = ctx->position[i];
}

void setterScript(SupersonicScriptContext* ctx) {
    ctx->world->setPosition(ctx->world->opaque, g_target, g_move);
}

float g_moveTwo[3] = {0, 0, 0};
void secondSetterScript(SupersonicScriptContext* ctx) {
    ctx->world->setPosition(ctx->world->opaque, g_target, g_moveTwo);
}

void selfOverrideScript(SupersonicScriptContext* ctx) {
    ctx->position[0] = 5.0f;
    ctx->world->setPosition(ctx->world->opaque, ctx->entityId, g_move);
}

void destroyerScript(SupersonicScriptContext* ctx) {
    ctx->world->destroyEntity(ctx->world->opaque, g_target);
}

void loggerScript(SupersonicScriptContext* ctx) {
    ctx->log->message(ctx->log->opaque, SUPERSONIC_SCRIPT_LOG_WARNING, "a plugin said this");
}

void registerProbes() {
    auto& scripts = ScriptRegistry::Get();
    scripts.Register("AbiProbe", &probeScript, ScriptRegistry::Origin::Plugin);
    scripts.Register("AbiMover", &moverScript, ScriptRegistry::Origin::Plugin);
    scripts.Register("AbiReader", &readerScript, ScriptRegistry::Origin::Plugin);
    scripts.Register("AbiSetter", &setterScript, ScriptRegistry::Origin::Plugin);
    scripts.Register("AbiSecondSetter", &secondSetterScript, ScriptRegistry::Origin::Plugin);
    scripts.Register("AbiSelfOverride", &selfOverrideScript, ScriptRegistry::Origin::Plugin);
    scripts.Register("AbiDestroyer", &destroyerScript, ScriptRegistry::Origin::Plugin);
    scripts.Register("AbiLogger", &loggerScript, ScriptRegistry::Origin::Plugin);
}

void forgetProbes() { ScriptRegistry::Get().UnregisterPluginScripts(); }

// Every pointer-sized slot of a block, as the pointer it holds. A block is only pointers - the
// header's pins already assume it - so a slot is a pointer, and the first is `opaque`.
template <typename Block>
void checkEverySlotIsWired(const char* name, const Block& block, const void* expectedOpaque) {
    static_assert(sizeof(Block) % sizeof(void*) == 0, "a block is only pointers");
    constexpr size_t kSlots = sizeof(Block) / sizeof(void*);
    unsigned char raw[sizeof(Block)];
    std::memcpy(raw, &block, sizeof(Block));
    for (size_t slot = 0; slot < kSlots; ++slot) {
        const void* value = nullptr;
        std::memcpy(&value, raw + slot * sizeof(void*), sizeof(void*));
        if (slot == 0) {
            CHECK_MSG(value == expectedOpaque, std::string(name) + ": opaque is not what it should be");
        } else {
            CHECK_MSG(value != nullptr, std::string(name) + ": slot " + std::to_string(slot) +
                                            " is null - a member the header declares and the engine did not fill");
        }
    }
}

} // namespace

// --- the blocks --------------------------------------------------------------

static void testEverySlotOfEveryBlockTheEngineBuildsIsWired() {
    entt::registry registry;
    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry);

    // `opaque` is the registry for the blocks that read it, and nothing for input and the log,
    // which have no state to reach.
    checkEverySlotIsWired("input", blocks.input, nullptr);
    checkEverySlotIsWired("physics", blocks.physics, &registry);
    checkEverySlotIsWired("animation", blocks.animation, &registry);
    checkEverySlotIsWired("ui", blocks.ui, &registry);
    checkEverySlotIsWired("data", blocks.data, &registry);
    checkEverySlotIsWired("world", blocks.world, &registry);
    checkEverySlotIsWired("log", blocks.log, nullptr);

    // And the same blocks are what a script is handed.
    registerProbes();
    entt::registry world;
    addScripted(world, "AbiProbe", glm::vec3(0.0f));
    g_seen = Seen{};
    ScriptEngine::Update(world, 1.0f / 60.0f);
    CHECK_MSG(g_seen.everyBlockPresent, "a script is handed all seven blocks, none of them null");
    forgetProbes();
}

// --- the pins ----------------------------------------------------------------

namespace {

// How many pointer-sized slots each block has as of one minor. A minor that lands adds its row,
// and a row may only ever be wider than the one before: blocks are append-only inside a major.
struct SlotCounts { size_t input, physics, animation, ui, data, world, log; };
constexpr SlotCounts kSlotsByMinor[] = {
    /* 14.0 */ {8, 3, 3, 8, 4, 13, 2},
};

std::string readFile(const char* path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

} // namespace

static void testThePinsAreUnconditionalAndHoldForEveryMinor() {
    CHECK_EQ(SUPERSONIC_SCRIPT_API_VERSION, 14);
    CHECK_EQ(SUPERSONIC_SCRIPT_API_MINOR, 0);

    constexpr size_t kPointer = sizeof(void*);
    constexpr size_t kRows = sizeof(kSlotsByMinor) / sizeof(kSlotsByMinor[0]);
    CHECK_MSG(static_cast<size_t>(SUPERSONIC_SCRIPT_API_MINOR) < kRows,
              "every minor needs its row in this table, and its pins in the header");
    if (static_cast<size_t>(SUPERSONIC_SCRIPT_API_MINOR) >= kRows) return;

    // Append-only: no block is narrower at a later minor than at an earlier one.
    for (size_t minor = 1; minor < kRows; ++minor) {
        const SlotCounts& before = kSlotsByMinor[minor - 1];
        const SlotCounts& after = kSlotsByMinor[minor];
        CHECK_MSG(before.input <= after.input && before.physics <= after.physics &&
                      before.animation <= after.animation && before.ui <= after.ui &&
                      before.data <= after.data && before.world <= after.world && before.log <= after.log,
                  "a block shrank between minor " + std::to_string(minor - 1) + " and " + std::to_string(minor));
    }

    // The sizes as of the minor the header says it is.
    const SlotCounts& now = kSlotsByMinor[SUPERSONIC_SCRIPT_API_MINOR];
    CHECK_EQ(sizeof(SupersonicScriptInput), now.input * kPointer);
    CHECK_EQ(sizeof(SupersonicScriptPhysics), now.physics * kPointer);
    CHECK_EQ(sizeof(SupersonicScriptAnimation), now.animation * kPointer);
    CHECK_EQ(sizeof(SupersonicScriptUI), now.ui * kPointer);
    CHECK_EQ(sizeof(SupersonicScriptData), now.data * kPointer);
    CHECK_EQ(sizeof(SupersonicScriptWorld), now.world * kPointer);
    CHECK_EQ(sizeof(SupersonicScriptLog), now.log * kPointer);

    // 14.0's last member of each block, frozen: these offsets never move, whatever is appended.
    CHECK_EQ(offsetof(SupersonicScriptInput, cursorMode), size_t{7} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptPhysics, isGrounded), size_t{2} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptAnimation, isPlaying), size_t{2} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptUI, wasSubmitted), size_t{7} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptData, setState), size_t{3} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptWorld, loadScene), size_t{8} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptWorld, entityValid), size_t{9} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptWorld, getPosition), size_t{10} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptWorld, getWorldPosition), size_t{11} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptWorld, setPosition), size_t{12} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptLog, message), size_t{1} * kPointer);

    // The host: the minor is appended after the 13 layout's last member, which is the pointer.
    CHECK_EQ(offsetof(SupersonicScriptHost, apiMinor), size_t{3} * kPointer);
    CHECK_EQ(sizeof(SupersonicScriptHost), size_t{4} * kPointer);

    // The context. entityId is 64 bits and sits at 48 on every ABI: reserved0 is the explicit
    // 4 bytes of what was padding on 64-bit builds and nothing on 32-bit ones, so a 32-bit ARM
    // plugin and a 64-bit engine agree.
    CHECK_EQ(offsetof(SupersonicScriptContext, deltaTime), size_t{0});
    CHECK_EQ(offsetof(SupersonicScriptContext, elapsed), size_t{4});
    CHECK_EQ(offsetof(SupersonicScriptContext, position), size_t{8});
    CHECK_EQ(offsetof(SupersonicScriptContext, rotation), size_t{20});
    CHECK_EQ(offsetof(SupersonicScriptContext, scale), size_t{32});
    CHECK_EQ(offsetof(SupersonicScriptContext, reserved0), size_t{44});
    CHECK_EQ(offsetof(SupersonicScriptContext, entityId), size_t{48});
    CHECK_EQ(offsetof(SupersonicScriptContext, input), size_t{56});
    CHECK_EQ(offsetof(SupersonicScriptContext, physics), size_t{56} + 1 * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptContext, animation), size_t{56} + 2 * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptContext, ui), size_t{56} + 3 * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptContext, data), size_t{56} + 4 * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptContext, world), size_t{56} + 5 * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptContext, log), size_t{56} + 6 * kPointer);
    CHECK_EQ(sizeof(SupersonicEntity), size_t{8});

    // The pins in the header are real. At version 13 they sat inside `#if SUPERSONIC_SCRIPT_API_VERSION
    // == 10` and compiled to nothing, so a struct could change with the integer unchanged and the
    // plugin would still build. Read from the repository root (this suite's working directory).
    const std::string header = readFile("src/core/ScriptPluginApi.h");
    CHECK_MSG(!header.empty(), "src/core/ScriptPluginApi.h was not found from the working directory");
    CHECK_MSG(!std::regex_search(header, std::regex(R"(#\s*if\s+SUPERSONIC_SCRIPT_API_VERSION\s*==)")),
              "the pins must not be conditional on the version: that is what disabled every one of them at 13");
    size_t asserts = 0;
    for (size_t at = header.find("SUPERSONIC_ABI_ASSERT("); at != std::string::npos;
         at = header.find("SUPERSONIC_ABI_ASSERT(", at + 1)) {
        ++asserts;
    }
    CHECK_MSG(asserts >= 30, "the header carries its pins: found " + std::to_string(asserts));
}

// --- the gate ----------------------------------------------------------------

static void testThePluginGate() {
    using V = HotReloadEngine::PluginVerdict;
    const auto gate = [](std::optional<int> major, std::optional<int> minor, bool hasRegister,
                         int engineMajor = 14, int engineMinor = 3) {
        return HotReloadEngine::CheckPlugin(major, minor, hasRegister, engineMajor, engineMinor);
    };

    // Equal, and older minors, are accepted: every block is a PREFIX of the engine's.
    CHECK(gate(14, 3, true).accepted);
    CHECK(gate(14, 0, true).accepted);
    CHECK(gate(14, 2, true).accepted);

    // A newer minor may call a slot this engine does not have.
    const V newer = gate(14, 4, true);
    CHECK(!newer.accepted);
    CHECK_MSG(newer.message.find("14.4") != std::string::npos && newer.message.find("14.3") != std::string::npos,
              "the refusal names both: " + newer.message);

    // Another major, either way: refused, and says both numbers (the case this exists for: the
    // sample plugin of an older checkout).
    const V older = gate(13, std::nullopt, true);
    CHECK(!older.accepted);
    CHECK_MSG(older.message.find("13") != std::string::npos && older.message.find("14") != std::string::npos,
              "a version 13 plugin is refused by an engine of version 14, naming both: " + older.message);
    CHECK_MSG(older.message.find("SupersonicScriptPluginMinor") == std::string::npos,
              "and not for the symbol it could never have had: " + older.message);
    const V future = gate(15, 0, true);
    CHECK(!future.accepted);
    CHECK_MSG(future.message.find("15") != std::string::npos && future.message.find("14") != std::string::npos,
              "a plugin from a later major is refused too, naming both: " + future.message);

    // A major-14 plugin with no minor export is refused, not read as minor 0: that is the
    // silent failure the mechanism exists to prevent.
    const V noMinor = gate(14, std::nullopt, true);
    CHECK(!noMinor.accepted);
    CHECK_MSG(noMinor.message.find("SupersonicScriptPluginMinor") != std::string::npos,
              "the refusal names the missing symbol: " + noMinor.message);

    // A missing version or register symbol, whatever else is there.
    const V noVersion = gate(std::nullopt, 0, true);
    CHECK(!noVersion.accepted);
    CHECK_MSG(noVersion.message.find("SupersonicScriptPluginVersion") != std::string::npos, noVersion.message);
    const V noRegister = gate(14, 0, false);
    CHECK(!noRegister.accepted);
    CHECK_MSG(noRegister.message.find("SupersonicScriptPluginRegister") != std::string::npos, noRegister.message);
    CHECK(!gate(std::nullopt, std::nullopt, false).accepted);

    // A minor that cannot be one.
    CHECK(!gate(14, -1, true).accepted);

    // Defaults: the engine's own numbers.
    CHECK(HotReloadEngine::CheckPlugin(SUPERSONIC_SCRIPT_API_VERSION, SUPERSONIC_SCRIPT_API_MINOR, true).accepted);
    CHECK(!HotReloadEngine::CheckPlugin(SUPERSONIC_SCRIPT_API_VERSION - 1, std::nullopt, true).accepted);
    CHECK(!HotReloadEngine::CheckPlugin(SUPERSONIC_SCRIPT_API_VERSION, SUPERSONIC_SCRIPT_API_MINOR + 1, true).accepted);

    // The macro a plugin uses to export both numbers reports the header it was compiled with.
    CHECK_EQ(SupersonicScriptPluginVersion(), SUPERSONIC_SCRIPT_API_VERSION);
    CHECK_EQ(SupersonicScriptPluginMinor(), SUPERSONIC_SCRIPT_API_MINOR);
}

// --- the entity token --------------------------------------------------------

namespace {

entt::entity addBox(entt::registry& registry, const glm::vec3& position) {
    const entt::entity entity = registry.create();
    registry.emplace<TransformComponent>(entity).position = position;
    registry.emplace<BoxColliderComponent>(entity);
    return entity;
}

} // namespace

static void testATokenNamesAnEntityAndAStaleOneIsRefused() {
    // Two boxes on the z axis, made with a bare create(): neither has an id, and the registry
    // is not in use.
    entt::registry registry;
    const entt::entity near = addBox(registry, glm::vec3(0.0f, 0.0f, 0.0f));
    const entt::entity far = addBox(registry, glm::vec3(0.0f, 0.0f, -5.0f));
    CHECK(!EntityIds::InUse(registry));

    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry);
    const SupersonicScriptPhysics& physics = blocks.physics;

    // A ray from in front hits the near box first and hands the script its token: an id minted
    // at the handoff, in the order of the hits.
    const float fromFront[3] = {0.0f, 0.0f, 10.0f};
    const float fromBetween[3] = {0.0f, 0.0f, -2.0f};
    const float down[3] = {0.0f, 0.0f, -1.0f};
    SupersonicEntity hitNear = 0;
    SupersonicEntity hitFar = 0;
    CHECK(physics.raycast(physics.opaque, fromFront, down, 100.0f, 0, nullptr, nullptr, nullptr, &hitNear));
    CHECK(physics.raycast(physics.opaque, fromBetween, down, 100.0f, 0, nullptr, nullptr, nullptr, &hitFar));
    CHECK_MSG(EntityIds::InUse(registry), "handing an entity to a script put the registry in use");
    CHECK_EQ(EntityIds::Of(registry, near), EntityIds::Id{1});
    CHECK_EQ(EntityIds::Of(registry, far), EntityIds::Id{2});

    // Layout: bits 0-52 the id, 53-62 the scene generation (never 0), bit 63 zero.
    CHECK_EQ(hitNear & EntityIds::kMax, EntityIds::Id{1});
    CHECK_EQ(hitFar & EntityIds::kMax, EntityIds::Id{2});
    const uint64_t generationField = hitNear >> 53;
    CHECK_MSG(generationField >= 1 && generationField <= 1023, "the generation field is never 0 and fits 10 bits");
    CHECK_MSG((hitNear >> 63) == 0, "bit 63 is zero");
    CHECK_MSG(hitNear >> 53 == hitFar >> 53, "one scene, one generation");
    CHECK(ScriptEngine::EntityOf(registry, hitNear) == near);
    CHECK(ScriptEngine::EntityOf(registry, hitFar) == far);
    CHECK_MSG(ScriptEngine::TokenOf(registry, near) == hitNear, "asking again gives the same token");

    // 0 as the ignore means none; a token that names the near box makes the ray go through it.
    SupersonicEntity through = 0;
    CHECK(physics.raycast(physics.opaque, fromFront, down, 100.0f, hitNear, nullptr, nullptr, nullptr, &through));
    CHECK_MSG(through == hitFar, "ignoring the near box's token reaches the far one");
    // The old "none" of version 13 is not a token and does not make the call fail: it ignores nothing.
    SupersonicEntity withOldNone = 0;
    CHECK(physics.raycast(physics.opaque, fromFront, down, 100.0f, 0xFFFFFFFFull, nullptr, nullptr, nullptr, &withOldNone));
    CHECK_MSG(withOldNone == hitNear, "0xFFFFFFFF is no entity: nothing is ignored");

    // A destroyed entity's token does not name whatever takes its slot.
    registry.destroy(near);
    const entt::entity recycled = addBox(registry, glm::vec3(0.0f, 0.0f, 3.0f));
    CHECK_MSG(entt::to_entity(recycled) == entt::to_entity(near), "the slot was reused (the premise of this check)");
    const SupersonicEntity recycledToken = ScriptEngine::TokenOf(registry, recycled);
    CHECK_MSG(recycledToken != hitNear, "the new tenant has its own token");
    CHECK_MSG(ScriptEngine::EntityOf(registry, hitNear) == entt::null, "and the old token names nothing");
    CHECK(ScriptEngine::EntityOf(registry, recycledToken) == recycled);

    // Nothing, and what is not a token.
    CHECK(ScriptEngine::EntityOf(registry, 0) == entt::null);
    CHECK(ScriptEngine::EntityOf(registry, uint64_t{1} << 63) == entt::null);
    CHECK_EQ(ScriptEngine::TokenOf(registry, entt::null), SupersonicEntity{0});
    CHECK_EQ(ScriptEngine::TokenOf(registry, near), SupersonicEntity{0});   // the destroyed handle
}

static void testATokenFromBeforeASceneReplacementResolvesToNothing() {
    entt::registry registry;
    const char* scene = R"({"Version": 3, "Entities": [{"Tag": "P", "Id": 5}]})";
    CHECK(SceneSerializer::DeserializeFromString(registry, scene).ok);
    const entt::entity before = EntityIds::Find(registry, 5);
    CHECK(before != entt::null);
    const SupersonicEntity held = ScriptEngine::TokenOf(registry, before);
    CHECK(ScriptEngine::EntityOf(registry, held) == before);

    // Undo, Stop and a scene change all replace the registry's contents: the entities are new
    // and the id is the same.
    CHECK(SceneSerializer::DeserializeFromString(registry, scene).ok);
    const entt::entity after = EntityIds::Find(registry, 5);
    CHECK_MSG(after != entt::null, "an entity with the same id exists in the new scene");
    CHECK_MSG(ScriptEngine::EntityOf(registry, held) == entt::null,
              "and the token from the scene that was replaced does not name it");
    const SupersonicEntity fresh = ScriptEngine::TokenOf(registry, after);
    CHECK_MSG(fresh != held && (fresh & EntityIds::kMax) == (held & EntityIds::kMax),
              "the same id under another generation is another token");
    CHECK(ScriptEngine::EntityOf(registry, fresh) == after);
}

static void testAContactExitNamingADestroyedPartnerGivesNoneAndMintsNothing() {
    // Two touching bodies; a script queues the destroy of one; the tick after, the tracker
    // reports an Exit whose other entity is the handle that no longer exists (it rebuilds
    // them from a packed pair key). tokenOf has to refuse the dead handle BEFORE it reaches
    // the id allocator: Assign on an invalid entity emplaces into a pool, which is undefined
    // behaviour in a release build where ENTT_ASSERT is off.
    registerProbes();
    entt::registry registry;
    ContactTracker tracker;
    registry.ctx().insert_or_assign<ContactTracker*>(&tracker);

    const entt::entity a = addScripted(registry, "AbiDestroyer", glm::vec3(0.0f));
    const entt::entity b = registry.create();
    registry.emplace<TransformComponent>(b);
    const SupersonicEntity tokenA = ScriptEngine::TokenOf(registry, a);
    g_target = ScriptEngine::TokenOf(registry, b);

    PhysicsSystem::Contact touching;
    touching.a = a;
    touching.b = b;
    tracker.Update({touching});

    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry);
    SupersonicEntity other = 0;
    int phase = -1;
    CHECK(blocks.world.contactAt(blocks.world.opaque, tokenA, 0, &other, nullptr, &phase, nullptr));
    CHECK_MSG(other == g_target && phase == 0, "while both are alive the partner has its token (Enter)");

    tick(registry);   // the destroyer queues b's destruction and it is applied
    CHECK_MSG(!registry.valid(b), "the partner is gone");
    tracker.Update({});   // the next tick: an Exit naming the dead handle

    const size_t idsBefore = registry.view<IdComponent>().size();
    const EntityIds::Id nextBefore = EntityIds::NextToAllocate(registry);
    other = 12345;
    CHECK(blocks.world.contactAt(blocks.world.opaque, tokenA, 0, &other, nullptr, &phase, nullptr));
    CHECK_MSG(phase == 2, "it is the Exit");
    CHECK_MSG(other == 0, "a script cannot name a destroyed partner: it reads 0");
    CHECK_MSG(registry.view<IdComponent>().size() == idsBefore, "no id was minted for the dead handle");
    CHECK_MSG(EntityIds::NextToAllocate(registry) == nextBefore, "and the counter did not move");
    forgetProbes();
}

// --- positions ---------------------------------------------------------------

static void testWorldPositionComposesFromLocalsAndNotFromTheFrameCache() {
    registerProbes();
    entt::registry registry;
    const entt::entity parent = registry.create();
    auto& parentTransform = registry.emplace<TransformComponent>(parent);
    parentTransform.position = glm::vec3(1.0f, 2.0f, 3.0f);
    parentTransform.rotation = glm::vec3(0.3f, 0.5f, 0.7f);
    parentTransform.scale = glm::vec3(2.0f, 1.0f, 1.5f);

    const entt::entity child = registry.create();
    auto& childTransform = registry.emplace<TransformComponent>(child);
    childTransform.position = glm::vec3(0.5f, -1.0f, 2.0f);
    childTransform.rotation = glm::vec3(0.1f, 0.2f, 0.3f);
    childTransform.scale = glm::vec3(1.0f, 2.0f, 1.0f);
    registry.emplace<HierarchyComponent>(child).parent = parent;

    const entt::entity grandchild = registry.create();
    auto& grandTransform = registry.emplace<TransformComponent>(grandchild);
    grandTransform.position = glm::vec3(-2.0f, 0.25f, 1.0f);
    grandTransform.rotation = glm::vec3(-0.4f, 0.9f, 0.0f);
    registry.emplace<HierarchyComponent>(grandchild).parent = child;

    // The once-per-frame cache, deliberately stale: a read that used it would answer 100.
    for (const entt::entity entity : {parent, child, grandchild}) {
        auto& cache = registry.emplace<WorldTransformComponent>(entity);
        cache.matrix = glm::translate(glm::mat4(1.0f), glm::vec3(100.0f));
    }

    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry);
    const SupersonicEntity childToken = ScriptEngine::TokenOf(registry, child);
    const SupersonicEntity grandToken = ScriptEngine::TokenOf(registry, grandchild);

    // The expected value, written out: the local matrices multiplied from the topmost ancestor down.
    const glm::mat4 expectedChild = parentTransform.getModelMatrix() * childTransform.getModelMatrix();
    const glm::mat4 expectedGrand = expectedChild * grandTransform.getModelMatrix();

    float out[3] = {9, 9, 9};
    CHECK(blocks.world.getWorldPosition(blocks.world.opaque, childToken, out));
    CHECK_MSG(sameBits(out, glm::vec3(expectedChild[3])), "the child's world position, bit for bit, from the locals");
    CHECK(blocks.world.getWorldPosition(blocks.world.opaque, grandToken, out));
    CHECK_MSG(sameBits(out, glm::vec3(expectedGrand[3])), "and the grandchild's");
    CHECK_MSG(out[0] < 50.0f, "not the cache's 100");

    CHECK(blocks.world.getPosition(blocks.world.opaque, childToken, out));
    CHECK_MSG(sameBits(out, childTransform.position), "getPosition is the LOCAL position");

    // A parent cycle terminates, with the answer the transform pass gives it (it stops when it
    // comes back to a node already in the chain).
    registry.emplace<HierarchyComponent>(parent).parent = child;   // parent -> child -> parent
    CHECK(blocks.world.getWorldPosition(blocks.world.opaque, childToken, out));
    const glm::mat4 expectedCycle = parentTransform.getModelMatrix() * childTransform.getModelMatrix();
    CHECK_MSG(sameBits(out, glm::vec3(expectedCycle[3])),
              "a cycle in the hierarchy is answered, as the transform pass answers it, and not looped on");

    // A dead or absent entity is answered with zeros and a 0, never garbage.
    CHECK(!blocks.world.getWorldPosition(blocks.world.opaque, 0, out));
    CHECK_MSG(out[0] == 0.0f && out[1] == 0.0f && out[2] == 0.0f, "and zeros");
    CHECK(!blocks.world.getPosition(blocks.world.opaque, SupersonicEntity{0x7FFFFFFFull}, out));
    CHECK(!blocks.world.entityValid(blocks.world.opaque, 0));
    CHECK(blocks.world.entityValid(blocks.world.opaque, childToken));
    forgetProbes();
}

static void testScriptsSeeThePassStartWorldWhateverTheirOrder() {
    registerProbes();

    for (int order = 0; order < 2; ++order) {
        // Pool order is the order components were added, and it is what the pass iterates, so
        // adding A then B and B then A runs the two scripts in opposite orders.
        entt::registry registry;
        entt::entity mover = entt::null;
        if (order == 0) {
            mover = addScripted(registry, "AbiMover", glm::vec3(1.0f, 2.0f, 3.0f));
            addScripted(registry, "AbiReader", glm::vec3(0.0f));
        } else {
            addScripted(registry, "AbiReader", glm::vec3(0.0f));
            mover = addScripted(registry, "AbiMover", glm::vec3(1.0f, 2.0f, 3.0f));
        }
        g_target = ScriptEngine::TokenOf(registry, mover);
        g_seen = Seen{};

        ScriptEngine::Update(registry, 1.0f / 60.0f);

        const std::string which = order == 0 ? " (mover first in the pool)" : " (reader first in the pool)";
        CHECK_MSG(g_seen.targetValid == 1, "the reader finds the mover" + which);
        CHECK_MSG(g_seen.local[0] == 1.0f && g_seen.local[1] == 2.0f && g_seen.local[2] == 3.0f,
                  "the mover's LOCAL position is what it was when the pass began, whichever ran first" + which);
        CHECK_MSG(g_seen.world[0] == 1.0f && g_seen.world[1] == 2.0f && g_seen.world[2] == 3.0f,
                  "and so is its world position" + which);
        CHECK_MSG(g_seen.self[0] == 0.0f, "a script's own getPosition is the pass start too" + which);
        CHECK_MSG(registry.get<TransformComponent>(mover).position.x == 11.0f,
                  "and after the pass the registry holds the mover's write" + which);

        // The next tick sees what this one produced.
        g_seen = Seen{};
        ScriptEngine::Update(registry, 1.0f / 60.0f);
        CHECK_MSG(g_seen.local[0] == 11.0f, "the following pass starts from it" + which);
    }
    forgetProbes();
}

static void testSetPositionIsQueuedAndConflictsResolveTheSameInEveryOrder() {
    registerProbes();

    for (int order = 0; order < 2; ++order) {
        entt::registry registry;
        const entt::entity target = registry.create();
        registry.emplace<TransformComponent>(target).position = glm::vec3(7.0f);
        entt::entity low = entt::null;
        entt::entity high = entt::null;
        if (order == 0) {
            low = addScripted(registry, "AbiSetter", glm::vec3(0.0f));
            high = addScripted(registry, "AbiSecondSetter", glm::vec3(0.0f));
        } else {
            high = addScripted(registry, "AbiSecondSetter", glm::vec3(0.0f));
            low = addScripted(registry, "AbiSetter", glm::vec3(0.0f));
        }
        (void)low;
        (void)high;
        g_target = ScriptEngine::TokenOf(registry, target);

        // Two scripts disagree about one entity. The bit pattern of -1.0f is greater than that
        // of 2.0f (the sign bit), which is the rule and is stated, not numeric: the greatest
        // pattern is applied last and wins.
        g_move[0] = 2.0f;  g_move[1] = 20.0f; g_move[2] = 200.0f;
        g_moveTwo[0] = -1.0f; g_moveTwo[1] = -10.0f; g_moveTwo[2] = -100.0f;

        ScriptEngine::Update(registry, 1.0f / 60.0f);

        // Queued, not immediate: nothing has moved yet, and the queue says so.
        CHECK_MSG(registry.get<TransformComponent>(target).position.x == 7.0f,
                  "setPosition is applied at the tick boundary, not during the pass");
        const auto* queue = registry.ctx().find<ScriptEngine::PendingCommands>();
        CHECK_MSG(queue != nullptr && !queue->Empty() && queue->positionOps.size() == 2,
                  "a tick whose only change is setPosition has work to apply: Empty() must say so");

        ScriptEngine::ApplyPendingCommands(registry);
        const glm::vec3 position = registry.get<TransformComponent>(target).position;
        CHECK_MSG(position.x == -1.0f && position.y == -10.0f && position.z == -100.0f,
                  "the greatest bit pattern is applied last and wins, in either pool order: " +
                      std::to_string(position.x));
        CHECK_MSG(registry.ctx().find<ScriptEngine::PendingCommands>()->Empty(), "and the queue is emptied");
    }

    // setPosition aimed at an entity that no longer exists is skipped, whether it was dead when
    // asked (the token names nothing) or died between the ask and the boundary.
    {
        entt::registry registry;
        const entt::entity target = registry.create();
        registry.emplace<TransformComponent>(target);
        const entt::entity setter = addScripted(registry, "AbiSetter", glm::vec3(0.0f));
        g_target = ScriptEngine::TokenOf(registry, target);
        g_move[0] = 4.0f; g_move[1] = 4.0f; g_move[2] = 4.0f;

        ScriptEngine::Update(registry, 1.0f / 60.0f);   // queued
        registry.destroy(target);                        // dies before the boundary
        ScriptEngine::ApplyPendingCommands(registry);    // must not touch the dead handle
        CHECK_MSG(registry.valid(setter), "the other entity is untouched");

        ScriptEngine::Update(registry, 1.0f / 60.0f);   // the token is stale now: nothing is queued
        const auto* queue = registry.ctx().find<ScriptEngine::PendingCommands>();
        CHECK_MSG(queue == nullptr || queue->positionOps.empty(), "a token that names nothing queues nothing");
    }

    // A script's own setPosition overrides what it wrote to ctx->position in the same tick.
    {
        entt::registry registry;
        const entt::entity self = addScripted(registry, "AbiSelfOverride", glm::vec3(0.0f));
        g_move[0] = 9.0f; g_move[1] = 0.0f; g_move[2] = 0.0f;
        ScriptEngine::Update(registry, 1.0f / 60.0f);
        CHECK_MSG(registry.get<TransformComponent>(self).position.x == 5.0f, "the pass wrote its own result");
        ScriptEngine::ApplyPendingCommands(registry);
        CHECK_MSG(registry.get<TransformComponent>(self).position.x == 9.0f,
                  "and the queued setPosition of the same tick is applied after it");
    }
    forgetProbes();
}

// --- the rest of the 14.0 surface ----------------------------------------------

static void testTheContextCarriesTheTokenAndTheLogReachesTheEnginesLog() {
    registerProbes();
    entt::registry registry;
    const entt::entity scripted = addScripted(registry, "AbiProbe", glm::vec3(0.0f));
    const entt::entity other = addScripted(registry, "AbiProbe", glm::vec3(0.0f));
    CHECK(!EntityIds::InUse(registry));

    g_seen = Seen{};
    ScriptEngine::Update(registry, 1.0f / 60.0f);
    CHECK_MSG(EntityIds::InUse(registry), "handing a script its own entity gave it an id");
    CHECK_MSG(EntityIds::Of(registry, scripted) != EntityIds::kNone && EntityIds::Of(registry, other) != EntityIds::kNone &&
                  EntityIds::Of(registry, scripted) != EntityIds::Of(registry, other),
              "every scripted entity has its own id");
    CHECK_MSG(g_seen.entityId == ScriptEngine::TokenOf(registry, scripted) ||
                  g_seen.entityId == ScriptEngine::TokenOf(registry, other),
              "ctx->entityId is the entity's token");
    CHECK_MSG(g_seen.entityId > 0xFFFFFFFFull, "a token is wider than the 32 bits it used to be");
    CHECK_EQ(g_seen.reserved0, 0u);
    forgetProbes();

    // The log block: routed to the engine's log, with its level, under one category.
    registerProbes();
    entt::registry logged;
    addScripted(logged, "AbiLogger", glm::vec3(0.0f));
    Log::Clear();
    ScriptEngine::Update(logged, 1.0f / 60.0f);
    bool found = false;
    for (const Log::Entry& entry : Log::Snapshot()) {
        if (entry.message == "a plugin said this") {
            found = true;
            CHECK_MSG(entry.level == Log::Level::Warning, "at the level the plugin asked for");
            CHECK_MSG(entry.category == "Script", "under the Script category: " + entry.category);
        }
    }
    CHECK_MSG(found, "a plugin's message reaches the engine's log");

    // And an out-of-range level is still logged rather than lost.
    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(logged);
    blocks.log.message(blocks.log.opaque, 99, "a level from a newer header");
    blocks.log.message(blocks.log.opaque, 1, nullptr);   // null text is ignored, not a crash
    bool foundHigh = false;
    for (const Log::Entry& entry : Log::Snapshot()) {
        if (entry.message == "a level from a newer header") foundHigh = true;
    }
    CHECK_MSG(foundHigh, "an unknown level is logged, not dropped");
    forgetProbes();
}

static void runTests() {
    testEverySlotOfEveryBlockTheEngineBuildsIsWired();
    testThePinsAreUnconditionalAndHoldForEveryMinor();
    testThePluginGate();
    testATokenNamesAnEntityAndAStaleOneIsRefused();
    testATokenFromBeforeASceneReplacementResolvesToNothing();
    testAContactExitNamingADestroyedPartnerGivesNoneAndMintsNothing();
    testWorldPositionComposesFromLocalsAndNotFromTheFrameCache();
    testScriptsSeeThePassStartWorldWhateverTheirOrder();
    testSetPositionIsQueuedAndConflictsResolveTheSameInEveryOrder();
    testTheContextCarriesTheTokenAndTheLogReachesTheEnginesLog();
}

TEST_MAIN("test_scriptabi", 150)
