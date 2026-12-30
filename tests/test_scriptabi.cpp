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

#include "core/TouchControls.hpp"
#include "core/TransformSystem.hpp"
#include "core/PrefabSerializer.hpp"
#include "core/Activation.hpp"
#include "core/AudioTypes.hpp"
#include "core/CameraFollow.hpp"
#include "core/EventQueue.hpp"
#include "core/InterpolationSystem.hpp"
#include "core/Components.hpp"
#include "core/AnimationEvents.hpp"
#include "core/AnimationLibrary.hpp"
#include "core/AnimationGraphSystem.hpp"
#include "core/ContactTracker.hpp"
#include "core/Easing.hpp"
#include "core/HitboxSystem.hpp"
#include "core/PlayerAim.hpp"
#include "core/ProjectileSystem.hpp"
#include "core/Skeleton.hpp"
#include "core/SpriteAnimationSystem.hpp"
#include "core/SpriteEvents.hpp"
#include "core/TweenSystem.hpp"
#include "core/EntityIds.hpp"
#include "core/GlobalState.hpp"
#include "core/PersistOnLoad.hpp"
#include "core/SceneLoadInfo.hpp"
#include "core/SceneManager.hpp"
#include "core/HotReloadEngine.hpp"
#include "core/Input.hpp"
#include "core/Log.hpp"
#include "core/ParticleSystem.hpp"
#include "core/PhysicsSystem.hpp"
#include "core/PlayMode.hpp"
#include "core/RandomService.hpp"
#include "core/SceneSerializer.hpp"
#include "core/StateHash.hpp"
#include "core/ScriptEngine.hpp"
#include "core/ScriptPluginApi.h"
#include "core/ScriptRegistry.hpp"
#include "core/UICanvas.hpp"
#include "core/UIInput.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <chrono>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <cstring>
#include <fstream>
#include <limits>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

using namespace Supersonic;

// The harness has no CHECK_NE; the animation block's cases want one.
#define CHECK_NE(a, b) CHECK_MSG((a) != (b), #a " != " #b)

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
    int rayHit{-1};
    float rayDistance{-1.0f};
    int grounded{-1};
};
Seen g_seen;
SupersonicEntity g_target = 0;
float g_move[3] = {0, 0, 0};

void probeScript(SupersonicScriptContext* ctx) {
    g_seen.entityId = ctx->entityId;
    g_seen.reserved0 = ctx->reserved0;
    g_seen.everyBlockPresent = ctx->input && ctx->physics && ctx->animation && ctx->ui && ctx->data &&
                               ctx->world && ctx->log && ctx->lookup && ctx->events && ctx->timeControl && ctx->rng && ctx->character && ctx->audio && ctx->widgets && ctx->animationEx && ctx->emitter && ctx->camera && ctx->effects && ctx->globals && ctx->animGraph && ctx->projectiles && ctx->aim && ctx->ragdoll && ctx->decals && ctx->debug;
}

void moverScript(SupersonicScriptContext* ctx) { ctx->position[0] += 10.0f; }

// Moves ITSELF first, then reads itself back through the ABI: ctx->position is the working copy
// (it has moved) and getPosition(self) is where the entity stood when the pass began (it has not).
// A reader that never moved could not tell the two apart.
void readerScript(SupersonicScriptContext* ctx) {
    const SupersonicScriptWorld* world = ctx->world;
    ctx->position[0] += 5.0f;
    g_seen.targetValid = world->entityValid(world->opaque, g_target);
    world->getPosition(world->opaque, g_target, g_seen.local);
    world->getWorldPosition(world->opaque, g_target, g_seen.world);
    world->getPosition(world->opaque, ctx->entityId, g_seen.self);
    for (int i = 0; i < 3; ++i) g_seen.working[i] = ctx->position[i];
}

// A collider that walks away: what a later script's ray and grounding query see of it depends on
// whether this script's result is in the registry yet.
void colliderMoverScript(SupersonicScriptContext* ctx) { ctx->position[0] += 10.0f; }

// Asks the world about the collider as it stood at the start of the pass: a ray down the z axis at
// x = 0, and whether a point 1 above the origin is grounded.
void rayReaderScript(SupersonicScriptContext* ctx) {
    const SupersonicScriptPhysics* physics = ctx->physics;
    const float origin[3] = {0.0f, 0.0f, 5.0f};
    const float direction[3] = {0.0f, 0.0f, -1.0f};
    float distance = -1.0f;
    g_seen.rayHit = physics->raycast(physics->opaque, origin, direction, 100.0f, 0, nullptr, nullptr, &distance, nullptr);
    g_seen.rayDistance = distance;
    const float above[3] = {0.0f, 1.0f, 0.0f};
    g_seen.grounded = physics->isGrounded(physics->opaque, above, 1.0f, 0);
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
    scripts.Register("AbiColliderMover", &colliderMoverScript, ScriptRegistry::Origin::Plugin);
    scripts.Register("AbiRayReader", &rayReaderScript, ScriptRegistry::Origin::Plugin);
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
    // The random block draws through a binding (this world and the entity being updated), which is its opaque.
    ScriptEngine::RandomBinding binding{&registry, entt::null};
    // The character block acts through a binding of its own (this world, the script's context and the entity it runs as): its opaque.
    ScriptEngine::CharacterBinding characterBinding{&registry, nullptr, entt::null};
    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry, &binding, &characterBinding);

    // `opaque` is the registry for the blocks that read it, and nothing for input and the log,
    // which have no state to reach.
    checkEverySlotIsWired("input", blocks.input, nullptr);
    checkEverySlotIsWired("physics", blocks.physics, &registry);
    checkEverySlotIsWired("animation", blocks.animation, &registry);
    checkEverySlotIsWired("ui", blocks.ui, &registry);
    checkEverySlotIsWired("data", blocks.data, &registry);
    checkEverySlotIsWired("world", blocks.world, &registry);
    checkEverySlotIsWired("log", blocks.log, nullptr);
    // 14.1: the blocks S6 appended.
    checkEverySlotIsWired("lookup", blocks.lookup, &registry);
    checkEverySlotIsWired("events", blocks.events, &registry);
    // 14.2: the time block S7 appended.
    checkEverySlotIsWired("timeControl", blocks.timeControl, &registry);
    // 14.3: the random block S8 appended. Its opaque is the binding, not the registry: the entity whose own stream
    // a perEntity draw reads is part of what a block is built for.
    checkEverySlotIsWired("rng", blocks.rng, &binding);
    // 14.8: the character block S2 appended. Its opaque is the binding too.
    checkEverySlotIsWired("character", blocks.character, &characterBinding);
    // 14.9: the audio block S11 appended. Its opaque is the registry, like the blocks that carry no binding.
    checkEverySlotIsWired("audio", blocks.audio, &registry);
    // 14.11: the widgets block S14 appended. Its opaque is the registry.
    checkEverySlotIsWired("widgets", blocks.widgets, &registry);
    // 14.12: the animation gameplay block S18 appended. Its opaque is the registry.
    checkEverySlotIsWired("animationEx", blocks.animationEx, &registry);
    // 14.13: the emitter block X6 appended. Its opaque is the registry.
    checkEverySlotIsWired("emitter", blocks.emitter, &registry);
    // 14.14: the camera block S16 appended. Its opaque is the registry.
    checkEverySlotIsWired("camera", blocks.camera, &registry);
    // 14.15: the effects block S27 appended. Its opaque is the registry.
    checkEverySlotIsWired("effects", blocks.effects, &registry);
    // 14.16: the globals block S19 appended. Its opaque is the registry.
    checkEverySlotIsWired("globals", blocks.globals, &registry);
    // 14.18: the animation graph block HP13 appended. Its opaque is the registry.
    checkEverySlotIsWired("animGraph", blocks.animGraph, &registry);
    // 14.19: the projectiles and aim blocks. Their opaque is the registry.
    checkEverySlotIsWired("projectiles", blocks.projectiles, &registry);
    checkEverySlotIsWired("aim", blocks.aim, &registry);
    checkEverySlotIsWired("ragdoll", blocks.ragdoll, &registry);
    checkEverySlotIsWired("decals", blocks.decals, &registry);
    checkEverySlotIsWired("debug", blocks.debug, &registry);

    // And the same blocks are what a script is handed.
    registerProbes();
    entt::registry world;
    addScripted(world, "AbiProbe", glm::vec3(0.0f));
    g_seen = Seen{};
    ScriptEngine::Update(world, 1.0f / 60.0f);
    CHECK_MSG(g_seen.everyBlockPresent, "a script is handed every block of the context, none of them null");
    forgetProbes();
}

// --- the pins ----------------------------------------------------------------

namespace {

// How many pointer-sized slots each block has as of one minor. A minor that lands adds its row,
// and a row may only ever be wider than the one before: blocks are append-only inside a major.
struct SlotCounts { size_t input, physics, animation, ui, data, world, log, lookup, events, time, random, character, audio, widgets, animationEx, emitter, camera, effects, globals, animGraph, projectiles, aim, ragdoll, decals, debug; };
constexpr SlotCounts kSlotsByMinor[] = {
    /* 14.0 */ {8, 3, 3, 8, 4, 13, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
    /* 14.1 */ {8, 3, 3, 8, 4, 13, 2, 8, 5, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},   // S6: the lookup and events blocks, after the log block
    /* 14.2 */ {8, 3, 3, 8, 4, 13, 2, 8, 5, 4, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},   // S7: the time block, after the events block
    /* 14.3 */ {8, 3, 3, 8, 4, 13, 2, 8, 5, 4, 5, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},   // S8: the random block, after the time block
    /* 14.4 */ {8, 3, 3, 8, 4, 13, 2, 8, 5, 4, 5, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},   // S9: no block grew: the cursor mode answer 3 (SUPERSONIC_CURSOR_CONFINED)
    /* 14.5 */ {8, 7, 3, 8, 4, 14, 2, 8, 5, 4, 5, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},   // S1: physics gained raycastEx, isGroundedEx, layerMask and ignoreCollision; world gained contactAtEx
    /* 14.6 */ {8, 7, 3, 8, 4, 17, 2, 8, 5, 4, 5, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},   // S5: the world block grew by three after S1's contactAtEx: spawnPrefabEx, setActive and isActive
    /* 14.7 */ {8, 10, 3, 8, 4, 17, 2, 8, 5, 4, 5, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},  // S3: raycastAll and overlap, X1: shapeCast, appended to the physics block after S1's four
    /* 14.8 */ {8, 10, 3, 8, 4, 17, 2, 8, 5, 4, 5, 6, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},  // S2: the character block, a new block after the random block: opaque and five calls
    /* 14.9 */ {8, 10, 3, 8, 4, 17, 2, 8, 5, 4, 5, 6, 11, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},   // S11: the audio block, a new block after the character block: opaque and ten calls
    /* 14.10 */ {11, 10, 3, 8, 4, 17, 2, 8, 5, 4, 5, 6, 11, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, // S12: padConnected, rumble and vibrate appended to the input block after cursorMode
    /* 14.11 */ {11, 10, 3, 8, 4, 17, 2, 8, 5, 4, 5, 6, 11, 12, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, // S14: the widgets block, a new block after the audio block: opaque and eleven calls
    /* 14.12 */ {11, 10, 3, 8, 4, 17, 2, 8, 5, 4, 5, 6, 11, 12, 12, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}, // S18: the animation gameplay block, a new block after the widgets block: opaque and eleven calls (no skeletal read: review pass)
    /* 14.13 */ {11, 10, 3, 8, 4, 17, 2, 8, 5, 4, 5, 6, 11, 12, 12, 6, 0, 0, 0, 0, 0, 0, 0, 0, 0}, // X6: the emitter block, a new block after the animation block: opaque and five calls
    /* 14.14 */ {11, 10, 3, 8, 4, 17, 2, 8, 5, 4, 5, 6, 11, 12, 12, 6, 5, 0, 0, 0, 0, 0, 0, 0, 0}, // S16: the camera block, a new block after the emitter block: opaque and four calls
    /* 14.15 */ {11, 10, 3, 8, 4, 17, 2, 8, 5, 4, 5, 6, 11, 12, 12, 6, 5, 3, 0, 0, 0, 0, 0, 0, 0}, // S27: the effects block, a new block after the camera block: opaque, playEffect and stopEffect
    /* 14.16 */ {11, 10, 3, 8, 4, 17, 2, 8, 5, 4, 5, 6, 11, 12, 12, 6, 5, 3, 8, 0, 0, 0, 0, 0, 0}, // S19: the globals block, a new block after the effects block: opaque, hasGlobal, getGlobal, setGlobal, getGlobalString, setGlobalString, loadSceneMode and lastLoadFailed
    /* 14.17 */ {11, 10, 3, 10, 4, 17, 2, 8, 5, 4, 5, 6, 11, 12, 12, 6, 5, 3, 8, 0, 0, 0, 0, 0, 0}, // HU4: setTextKey and setTextArg appended to the ui block after wasSubmitted
    /* 14.18 */ {11, 10, 3, 10, 4, 17, 2, 8, 5, 4, 5, 6, 11, 12, 12, 6, 5, 3, 8, 5, 0, 0, 0, 0, 0}, // HP13: the animation graph block, a new block after the globals block: opaque, setParameter, setTrigger, getParameter and isInState
    /* 14.19 */ {11, 17, 3, 10, 4, 17, 2, 8, 5, 4, 5, 6, 11, 13, 12, 6, 5, 4, 8, 5, 4, 7, 5, 3, 7}, // the physics block's seven (surfaces, hit zones), setNavigationOptions, setOwner and the five new blocks
};

std::string readFile(const char* path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

// What is wrong with the way the header's pins are guarded, one line of prose per problem; empty
// when nothing is. At version 13 they sat inside `#if SUPERSONIC_SCRIPT_API_VERSION == 10` and
// compiled to nothing, and a guard that matched only that spelling would let the next one in as
// `#if (SUPERSONIC_SCRIPT_API_VERSION == 10)`, `>= 11`, `!= 14`, an `#elif`, a `defined(...) && ...`,
// an `#if 0` or a switch of somebody's own. So the rule is about where a pin may stand, not about
// how a bad condition is written:
//  - no preprocessor conditional anywhere in the header names the version or the minor (the
//    include guard and the platform and language switches do not); and
//  - every SUPERSONIC_ABI_ASSERT is outside every conditional but the include guard, the one that
//    wraps the whole file.
// Comments are removed first, so prose that mentions a conditional is not one.
std::vector<std::string> pinGuardProblems(std::string text) {
    std::vector<std::string> problems;
    for (size_t open = text.find("/*"); open != std::string::npos; open = text.find("/*", open)) {
        const size_t close = text.find("*/", open + 2);
        const size_t end = close == std::string::npos ? text.size() : close + 2;
        // Newlines kept, so a problem is reported on the line it is on.
        for (size_t at = open; at < end; ++at) if (text[at] != '\n') text[at] = ' ';
        open = end;
    }

    std::vector<std::string> open;   // the conditions of the conditionals enclosing this line
    std::istringstream lines(text);
    std::string line;
    int number = 0;
    while (std::getline(lines, line)) {
        ++number;
        const size_t first = line.find_first_not_of(" \t");
        if (first == std::string::npos) continue;
        const std::string at = "line " + std::to_string(number) + ": ";
        if (line[first] == '#') {
            size_t word = line.find_first_not_of(" \t", first + 1);
            const std::string directive = word == std::string::npos ? "" : line.substr(word, line.find_first_of(" \t(", word) - word);
            const std::string rest = word == std::string::npos ? "" : line.substr(word + directive.size());
            const bool conditional = directive == "if" || directive == "ifdef" || directive == "ifndef" || directive == "elif";
            if (conditional && rest.find("SUPERSONIC_SCRIPT_API_VERSION") != std::string::npos) {
                problems.push_back(at + "a conditional on the version: " + line);
            }
            if (conditional && rest.find("SUPERSONIC_SCRIPT_API_MINOR") != std::string::npos) {
                problems.push_back(at + "a conditional on the minor: " + line);
            }
            if (directive == "if" || directive == "ifdef" || directive == "ifndef") open.push_back(rest);
            if (directive == "endif" && !open.empty()) open.pop_back();
        } else if (line.find("SUPERSONIC_ABI_ASSERT(", first) == first) {
            if (open.size() != 1) problems.push_back(at + "a pin inside " + std::to_string(open.size()) + " conditionals (only the include guard may enclose one)");
        }
    }
    return problems;
}

} // namespace

static void testThePinsAreUnconditionalAndHoldForEveryMinor() {
    CHECK_EQ(SUPERSONIC_SCRIPT_API_VERSION, 14);
    CHECK_EQ(SUPERSONIC_SCRIPT_API_MINOR, 19);

    constexpr size_t kPointer = sizeof(void*);
    constexpr size_t kRows = sizeof(kSlotsByMinor) / sizeof(kSlotsByMinor[0]);
    CHECK_MSG(static_cast<size_t>(SUPERSONIC_SCRIPT_API_MINOR) < kRows,
              "every minor needs its row in this table, and its pins in the header");
    if constexpr (static_cast<size_t>(SUPERSONIC_SCRIPT_API_MINOR) >= kRows) return;

    // Append-only: no block is narrower at a later minor than at an earlier one.
    for (size_t minor = 1; minor < kRows; ++minor) {
        const SlotCounts& before = kSlotsByMinor[minor - 1];
        const SlotCounts& after = kSlotsByMinor[minor];
        CHECK_MSG(before.input <= after.input && before.physics <= after.physics &&
                      before.animation <= after.animation && before.ui <= after.ui &&
                      before.data <= after.data && before.world <= after.world && before.log <= after.log &&
                      before.lookup <= after.lookup && before.events <= after.events && before.time <= after.time &&
                      before.random <= after.random && before.character <= after.character && before.audio <= after.audio && before.widgets <= after.widgets && before.animationEx <= after.animationEx && before.emitter <= after.emitter && before.camera <= after.camera && before.effects <= after.effects && before.globals <= after.globals && before.animGraph <= after.animGraph && before.projectiles <= after.projectiles && before.aim <= after.aim && before.ragdoll <= after.ragdoll && before.decals <= after.decals && before.debug <= after.debug,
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
    CHECK_EQ(sizeof(SupersonicScriptLookup), now.lookup * kPointer);
    CHECK_EQ(sizeof(SupersonicScriptEvents), now.events * kPointer);
    CHECK_EQ(sizeof(SupersonicScriptTime), now.time * kPointer);
    CHECK_EQ(sizeof(SupersonicScriptRandom), now.random * kPointer);
    CHECK_EQ(sizeof(SupersonicScriptCharacter), now.character * kPointer);
    CHECK_EQ(sizeof(SupersonicScriptAudio), now.audio * kPointer);
    CHECK_EQ(sizeof(SupersonicScriptWidgets), now.widgets * kPointer);
    CHECK_EQ(sizeof(SupersonicScriptAnimationEx), now.animationEx * kPointer);
    CHECK_EQ(sizeof(SupersonicScriptEmitter), now.emitter * kPointer);
    CHECK_EQ(sizeof(SupersonicScriptCamera), now.camera * kPointer);
    CHECK_EQ(sizeof(SupersonicScriptEffects), now.effects * kPointer);
    CHECK_EQ(sizeof(SupersonicScriptGlobals), now.globals * kPointer);
    CHECK_EQ(sizeof(SupersonicScriptAnimationGraph), now.animGraph * kPointer);
    CHECK_EQ(sizeof(SupersonicScriptProjectiles), now.projectiles * kPointer);
    CHECK_EQ(sizeof(SupersonicScriptAim), now.aim * kPointer);
    CHECK_EQ(sizeof(SupersonicScriptRagdoll), now.ragdoll * kPointer);
    CHECK_EQ(sizeof(SupersonicScriptDecals), now.decals * kPointer);
    CHECK_EQ(sizeof(SupersonicScriptDebug), now.debug * kPointer);

    // 14.0's last member of each block, frozen: these offsets never move, whatever is appended.
    CHECK_EQ(offsetof(SupersonicScriptInput, cursorMode), size_t{7} * kPointer);
    // 14.10's (S12): the three the input block gained, after cursorMode, in this order.
    CHECK_EQ(offsetof(SupersonicScriptInput, padConnected), size_t{8} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptInput, rumble), size_t{9} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptInput, vibrate), size_t{10} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptPhysics, isGrounded), size_t{2} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptAnimation, isPlaying), size_t{2} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptUI, wasSubmitted), size_t{7} * kPointer);
    // 14.17's (HU4): the two the ui block gained, after wasSubmitted.
    CHECK_EQ(offsetof(SupersonicScriptUI, setTextKey), size_t{8} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptUI, setTextArg), size_t{9} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptData, setState), size_t{3} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptWorld, loadScene), size_t{8} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptWorld, entityValid), size_t{9} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptWorld, getPosition), size_t{10} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptWorld, getWorldPosition), size_t{11} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptWorld, setPosition), size_t{12} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptLog, message), size_t{1} * kPointer);

    // 14.1's, frozen the same way: the last member of each block the minor added, and every member of
    // the event record (a plugin reads it by offset, and it is the same 40 bytes on every ABI).
    CHECK_EQ(offsetof(SupersonicScriptLookup, findByName), size_t{1} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptLookup, findAllByName), size_t{2} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptLookup, getName), size_t{3} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptLookup, isInGroup), size_t{4} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptLookup, findInGroup), size_t{5} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptLookup, addToGroup), size_t{6} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptLookup, removeFromGroup), size_t{7} * kPointer);
    // 14.6's (S5): the three slots appended to the world block, after S1's contactAtEx (14.5, slot 13), which did not move.
    CHECK_EQ(offsetof(SupersonicScriptWorld, spawnPrefabEx), size_t{14} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptWorld, setActive), size_t{15} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptWorld, isActive), size_t{16} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptWorld, setPosition), size_t{12} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptEvents, nameId), size_t{1} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptEvents, emit), size_t{2} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptEvents, count), size_t{3} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptEvents, at), size_t{4} * kPointer);
    CHECK_EQ(sizeof(SupersonicEvent), size_t{40});
    CHECK_EQ(offsetof(SupersonicEvent, kind), size_t{0});
    CHECK_EQ(offsetof(SupersonicEvent, name), size_t{4});
    CHECK_EQ(offsetof(SupersonicEvent, source), size_t{8});
    CHECK_EQ(offsetof(SupersonicEvent, target), size_t{16});
    CHECK_EQ(offsetof(SupersonicEvent, value), size_t{24});

    // 14.2's: the time block S7 added, three requests and nothing else - no setPaused, no setWorldHeld, no
    // getter, no unscaled time, by the card's rule that a script can only make requests that expire by
    // themselves and cannot read pacing state. The size pin above is what keeps a fourth from arriving
    // without this table moving.
    CHECK_EQ(offsetof(SupersonicScriptTime, setTimeScale), size_t{1} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptTime, requestHitStop), size_t{2} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptTime, requestWorldHold), size_t{3} * kPointer);

    // 14.3's: the random block S8 added. Four draws, each taking the stream's name and a perEntity flag, and no
    // salt: a script that could pass one could pass a handle, which is the bug the engine derives the salt to avoid.
    CHECK_EQ(offsetof(SupersonicScriptRandom, unit), size_t{1} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptRandom, range), size_t{2} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptRandom, intRange), size_t{3} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptRandom, chance), size_t{4} * kPointer);

    // 14.5's: S1's four physics slots, after isGrounded, and the one world slot, after setPosition. The old slots above did not move.
    CHECK_EQ(offsetof(SupersonicScriptPhysics, raycastEx), size_t{3} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptPhysics, isGroundedEx), size_t{4} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptPhysics, layerMask), size_t{5} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptPhysics, ignoreCollision), size_t{6} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptWorld, contactAtEx), size_t{13} * kPointer);

    // 14.7's: the two calls S3 appended to the physics block after S1's four, and X1's shapeCast after them - the other cards
    // of later minors append after these and add their own lines here.
    CHECK_EQ(offsetof(SupersonicScriptPhysics, raycastAll), size_t{7} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptPhysics, overlap), size_t{8} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptPhysics, shapeCast), size_t{9} * kPointer);

    // 14.8's (S2): the character block, a block of its own after the random block: its calls, and the record move fills, which a plugin reads by offset and which is 72 bytes on every ABI (the
    // 64-bit token last, at 64, so there is no padding to disagree about).
    CHECK_EQ(offsetof(SupersonicScriptCharacter, move), size_t{1} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptCharacter, moveKinematic), size_t{2} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptCharacter, addImpulse), size_t{3} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptCharacter, addImpulseAtPoint), size_t{4} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptCharacter, trySetHeight), size_t{5} * kPointer);
    CHECK_EQ(sizeof(SupersonicCharacterState), size_t{72});
    CHECK_EQ(offsetof(SupersonicCharacterState, grounded), size_t{0});
    CHECK_EQ(offsetof(SupersonicCharacterState, onWall), size_t{4});
    CHECK_EQ(offsetof(SupersonicCharacterState, onCeiling), size_t{8});
    CHECK_EQ(offsetof(SupersonicCharacterState, ticksSinceGrounded), size_t{12});
    CHECK_EQ(offsetof(SupersonicCharacterState, floorNormal), size_t{16});
    CHECK_EQ(offsetof(SupersonicCharacterState, wallNormal), size_t{28});
    CHECK_EQ(offsetof(SupersonicCharacterState, floorVelocity), size_t{40});
    CHECK_EQ(offsetof(SupersonicCharacterState, velocity), size_t{52});
    CHECK_EQ(offsetof(SupersonicCharacterState, floorEntity), size_t{64});

    // 14.9's (S11): the audio block, a block of its own after the character block. Every slot is pinned: the engine fills them by position.
    CHECK_EQ(offsetof(SupersonicScriptAudio, opaque), size_t{0});
    CHECK_EQ(offsetof(SupersonicScriptAudio, play), size_t{1} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptAudio, playAt), size_t{2} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptAudio, stop), size_t{3} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptAudio, setVolume), size_t{4} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptAudio, setPitch), size_t{5} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptAudio, pause), size_t{6} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptAudio, seek), size_t{7} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptAudio, isPlaying), size_t{8} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptAudio, wasFinished), size_t{9} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptAudio, setGroupVolume), size_t{10} * kPointer);
    // The group numbers a script passes are the engine's own (AudioGroups), which the header cannot include.
    CHECK_EQ(SUPERSONIC_AUDIO_GROUP_MASTER, static_cast<int>(AudioGroups::Master));
    CHECK_EQ(SUPERSONIC_AUDIO_GROUP_MUSIC, static_cast<int>(AudioGroups::Music));
    CHECK_EQ(SUPERSONIC_AUDIO_GROUP_SFX, static_cast<int>(AudioGroups::Sfx));
    CHECK_EQ(SUPERSONIC_AUDIO_GROUP_UI, static_cast<int>(AudioGroups::Ui));
    CHECK_EQ(SUPERSONIC_AUDIO_GROUP_VOICE, static_cast<int>(AudioGroups::Voice));
    CHECK_EQ(SUPERSONIC_AUDIO_GROUP_AMBIENT, static_cast<int>(AudioGroups::Ambient));
    // 14.11's (S14): the widgets block, a block of its own after the character block. Every slot, in the header's order, and the event kind it added.
    CHECK_EQ(offsetof(SupersonicScriptWidgets, isChecked), size_t{1} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptWidgets, setChecked), size_t{2} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptWidgets, getValue), size_t{3} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptWidgets, setValue), size_t{4} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptWidgets, wasChanged), size_t{5} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptWidgets, setEnabled), size_t{6} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptWidgets, setFocus), size_t{7} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptWidgets, setNavigation), size_t{8} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptWidgets, uiScale), size_t{9} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptWidgets, setUiScale), size_t{10} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptWidgets, setImage), size_t{11} * kPointer);
    // 14.12's (S18): the animation gameplay block, a block of its own after the widgets block. Every slot, in the header's order, and the 32-byte event it reads into.
    CHECK_EQ(offsetof(SupersonicScriptAnimationEx, tweenStart), size_t{1} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptAnimationEx, tweenStop), size_t{2} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptAnimationEx, tweenIsActive), size_t{3} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptAnimationEx, tweenIsFinished), size_t{4} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptAnimationEx, spritePlay), size_t{5} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptAnimationEx, spriteStop), size_t{6} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptAnimationEx, spriteRestart), size_t{7} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptAnimationEx, spriteSetFrame), size_t{8} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptAnimationEx, spriteIsFinished), size_t{9} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptAnimationEx, spriteEventCount), size_t{10} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptAnimationEx, spriteEventAt), size_t{11} * kPointer);
    // And that is all of it: the block has NO slot after spriteEventAt. The skeletal reads it was first written with (skeletalEventCount, skeletalEventAt, animatorIsFinished)
    // were the frame clock's, which a tick script must not read (testNoReadOfTheAnimationBlockDependsOnTheFrameClock); a slot added back is a change of this count.
    CHECK_EQ(sizeof(SupersonicScriptAnimationEx), size_t{12} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptAnimationEx, spriteEventAt) + kPointer, sizeof(SupersonicScriptAnimationEx));
    CHECK_EQ(sizeof(SupersonicAnimationEvent), size_t{32});
    CHECK_EQ(offsetof(SupersonicAnimationEvent, entity), size_t{0});
    CHECK_EQ(offsetof(SupersonicAnimationEvent, kind), size_t{8});
    CHECK_EQ(offsetof(SupersonicAnimationEvent, name), size_t{12});
    CHECK_EQ(offsetof(SupersonicAnimationEvent, clip), size_t{16});
    CHECK_EQ(offsetof(SupersonicAnimationEvent, frame), size_t{20});
    CHECK_EQ(offsetof(SupersonicAnimationEvent, time), size_t{24});
    CHECK_EQ(offsetof(SupersonicAnimationEvent, reserved), size_t{28});
    CHECK_EQ(SUPERSONIC_ANIM_EVENT_SPRITE_FRAME, 0);
    CHECK_EQ(SUPERSONIC_ANIM_EVENT_SPRITE_FINISHED, 1);
    CHECK_EQ(SUPERSONIC_TWEEN_POSITION, 0);
    CHECK_EQ(SUPERSONIC_TWEEN_ROTATION, 1);
    CHECK_EQ(SUPERSONIC_TWEEN_SCALE, 2);
    CHECK_EQ(SUPERSONIC_TWEEN_MATERIAL_TINT, 3);
    CHECK_EQ(SUPERSONIC_TWEEN_ORTHO_HEIGHT, 4);
    CHECK_EQ(SUPERSONIC_TWEEN_STATE_VALUE, 5);
    CHECK_EQ(SUPERSONIC_TWEEN_ONCE, 0);
    CHECK_EQ(SUPERSONIC_TWEEN_LOOP, 1);
    CHECK_EQ(SUPERSONIC_TWEEN_PING_PONG, 2);
    CHECK_EQ(SUPERSONIC_EVENT_UI_VALUE_CHANGED, 3);
    CHECK_EQ(static_cast<unsigned int>(EventQueue::kUiValueChanged), 3u);
    // 14.13's (X6): the emitter block, a block of its own after the animation block. Every slot, in the header's order.
    CHECK_EQ(offsetof(SupersonicScriptEmitter, play), size_t{1} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptEmitter, pause), size_t{2} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptEmitter, stop), size_t{3} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptEmitter, clear), size_t{4} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptEmitter, burst), size_t{5} * kPointer);
    // 14.14's (S16): the camera block, a block of its own after the emitter block. Every slot, in the header's order.
    CHECK_EQ(offsetof(SupersonicScriptCamera, shake), size_t{1} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptCamera, setTarget), size_t{2} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptCamera, setZoom), size_t{3} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptCamera, cut), size_t{4} * kPointer);
    // 14.15's (S27): the effects block, a block of its own after the camera block, and the parameter record a plugin fills by offset (32 bytes on every ABI).
    CHECK_EQ(offsetof(SupersonicScriptEffects, playEffect), size_t{1} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptEffects, stopEffect), size_t{2} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptEffects, setOwner), size_t{3} * kPointer);
    CHECK_EQ(sizeof(SupersonicEffectParams), size_t{32});
    CHECK_EQ(offsetof(SupersonicEffectParams, flags), size_t{0});
    CHECK_EQ(offsetof(SupersonicEffectParams, colour), size_t{4});
    CHECK_EQ(offsetof(SupersonicEffectParams, countScale), size_t{20});
    CHECK_EQ(offsetof(SupersonicEffectParams, lifetime), size_t{24});
    CHECK_EQ(offsetof(SupersonicEffectParams, reserved), size_t{28});
    CHECK_EQ(SUPERSONIC_EFFECT_COLOUR, 1);
    CHECK_EQ(SUPERSONIC_EFFECT_COUNT_SCALE, 2);
    CHECK_EQ(SUPERSONIC_EFFECT_LIFETIME, 4);
    // 14.16's (S19): the globals block, a block of its own after the effects block, and the two load modes a script passes by number.
    CHECK_EQ(offsetof(SupersonicScriptGlobals, hasGlobal), size_t{1} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptGlobals, getGlobal), size_t{2} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptGlobals, setGlobal), size_t{3} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptGlobals, getGlobalString), size_t{4} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptGlobals, setGlobalString), size_t{5} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptGlobals, loadSceneMode), size_t{6} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptGlobals, lastLoadFailed), size_t{7} * kPointer);
    CHECK_EQ(SUPERSONIC_LOAD_REPLACE, 0);
    CHECK_EQ(SUPERSONIC_LOAD_SWITCH, 1);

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
    CHECK_EQ(offsetof(SupersonicScriptContext, lookup), size_t{56} + 7 * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptContext, events), size_t{56} + 8 * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptContext, timeControl), size_t{56} + 9 * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptContext, rng), size_t{56} + 10 * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptContext, character), size_t{56} + 11 * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptContext, audio), size_t{56} + 12 * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptContext, widgets), size_t{56} + 13 * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptContext, animationEx), size_t{56} + 14 * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptContext, emitter), size_t{56} + 15 * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptContext, camera), size_t{56} + 16 * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptContext, effects), size_t{56} + 17 * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptContext, globals), size_t{56} + 18 * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptContext, animGraph), size_t{56} + 19 * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptAnimationGraph, setParameter), size_t{1} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptAnimationGraph, setTrigger), size_t{2} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptAnimationGraph, getParameter), size_t{3} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptAnimationGraph, isInState), size_t{4} * kPointer);
    // 14.19's: seven physics slots after shapeCast, the two new blocks and their records, which a plugin reads by offset, and the two context pointers after animGraph.
    CHECK_EQ(offsetof(SupersonicScriptPhysics, surfaceOf), size_t{10} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptPhysics, surfaceId), size_t{11} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptPhysics, contactSurface), size_t{12} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptPhysics, raycastSurface), size_t{13} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptPhysics, shapeCastSurface), size_t{14} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptPhysics, raycastHitboxes), size_t{15} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptPhysics, overlapHitboxes), size_t{16} * kPointer);
    CHECK_EQ(sizeof(SupersonicScriptHitboxHit), size_t{56});
    CHECK_EQ(offsetof(SupersonicScriptHitboxHit, entity), size_t{0});
    CHECK_EQ(offsetof(SupersonicScriptHitboxHit, hitbox), size_t{8});
    CHECK_EQ(offsetof(SupersonicScriptHitboxHit, damage), size_t{16});
    CHECK_EQ(offsetof(SupersonicScriptHitboxHit, point), size_t{24});
    CHECK_EQ(offsetof(SupersonicScriptHitboxHit, flags), size_t{48});
    CHECK_EQ(offsetof(SupersonicScriptHitboxHit, surface), size_t{52});
    CHECK_EQ(SUPERSONIC_NO_HITBOX, kNoHitbox);
    CHECK_EQ(offsetof(SupersonicScriptProjectiles, spawn), size_t{1} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptProjectiles, hitCount), size_t{2} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptProjectiles, hitAt), size_t{3} * kPointer);
    CHECK_EQ(sizeof(SupersonicScriptProjectileHit), size_t{88});
    CHECK_EQ(offsetof(SupersonicScriptProjectileHit, owner), size_t{16});
    CHECK_EQ(offsetof(SupersonicScriptProjectileHit, point), size_t{24});
    CHECK_EQ(offsetof(SupersonicScriptProjectileHit, normal), size_t{36});
    CHECK_EQ(offsetof(SupersonicScriptProjectileHit, fraction), size_t{48});
    CHECK_EQ(offsetof(SupersonicScriptProjectileHit, outcome), size_t{64});
    CHECK_EQ(offsetof(SupersonicScriptProjectileHit, hitbox), size_t{72});
    CHECK_EQ(offsetof(SupersonicScriptProjectileHit, damage), size_t{80});
    CHECK_EQ(offsetof(SupersonicScriptAim, angles), size_t{1} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptAim, look), size_t{2} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptAim, kick), size_t{3} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptAim, fire), size_t{4} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptAim, direction), size_t{5} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptAim, spread), size_t{6} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptContext, projectiles), size_t{56} + 20 * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptContext, aim), size_t{56} + 21 * kPointer);
    // 14.19's ragdoll block and the record activate reads by offset.
    CHECK_EQ(offsetof(SupersonicScriptRagdoll, activate), size_t{1} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptRagdoll, deactivate), size_t{2} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptRagdoll, isRagdoll), size_t{3} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptRagdoll, isPartial), size_t{4} * kPointer);
    CHECK_EQ(sizeof(SupersonicRagdollActivation), size_t{44});
    CHECK_EQ(offsetof(SupersonicRagdollActivation, velocity), size_t{4});
    CHECK_EQ(offsetof(SupersonicRagdollActivation, impulse), size_t{16});
    CHECK_EQ(offsetof(SupersonicRagdollActivation, impulsePoint), size_t{28});
    CHECK_EQ(offsetof(SupersonicRagdollActivation, blendSeconds), size_t{40});
    CHECK_EQ(offsetof(SupersonicScriptContext, ragdoll), size_t{56} + 22 * kPointer);
    // 14.19's decals block and the record place reads by offset.
    CHECK_EQ(offsetof(SupersonicScriptDecals, place), size_t{1} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptDecals, setMaxDistance), size_t{2} * kPointer);
    CHECK_EQ(sizeof(SupersonicDecal), size_t{64});
    CHECK_EQ(offsetof(SupersonicDecal, point), size_t{4});
    CHECK_EQ(offsetof(SupersonicDecal, normal), size_t{16});
    CHECK_EQ(offsetof(SupersonicDecal, size), size_t{28});
    CHECK_EQ(offsetof(SupersonicDecal, roll), size_t{32});
    CHECK_EQ(offsetof(SupersonicDecal, lifetimeTicks), size_t{36});
    CHECK_EQ(offsetof(SupersonicDecal, fadeTicks), size_t{40});
    CHECK_EQ(offsetof(SupersonicDecal, color), size_t{44});
    CHECK_EQ(offsetof(SupersonicDecal, blend), size_t{60});
    CHECK_EQ(offsetof(SupersonicScriptContext, decals), size_t{56} + 23 * kPointer);
    // 14.19's debug block.
    CHECK_EQ(offsetof(SupersonicScriptDebug, line), size_t{1} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptDebug, circle), size_t{2} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptDebug, box), size_t{3} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptDebug, sphere), size_t{4} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptDebug, capsule), size_t{5} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptDebug, setDepthTested), size_t{6} * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptContext, debug), size_t{56} + 24 * kPointer);
    CHECK_EQ(offsetof(SupersonicScriptWidgets, setNavigationOptions), size_t{12} * kPointer);
    CHECK_EQ(sizeof(SupersonicNavigationOptions), size_t{12});
    CHECK_EQ(offsetof(SupersonicNavigationOptions, repeatDelay), size_t{4});
    CHECK_EQ(offsetof(SupersonicNavigationOptions, repeatInterval), size_t{8});
    // 14.19 puts it at 56 plus twenty-five pointers (the projectiles, aim, ragdoll, decals and debug blocks): 256 bytes on a 64-bit build.
    // 14.18 put it at 56 plus twenty pointers (HP13's animation graph block): 216 bytes on a 64-bit build (14.17's two slots grew the ui block, not the context).
    // 14.16 puts it at 56 plus nineteen pointers (the animation block's 14.12, the emitter block's 14.13, the camera block's 14.14, the effects block's 14.15 and the globals block's 14.16), rounded to its own alignment: 208 bytes on a 64-bit
    // build (200 at 14.15, 192 at 14.14, 184 at 14.13, 176 at 14.12, 168 at 14.11, 160 at 14.9 and 14.10, 152 at 14.8, 144 at 14.3), 132 rounded up to 136 on a 32-bit one that aligns a 64-bit integer to 8 (56 + 19 * 4 = 132).
    CHECK_EQ(sizeof(SupersonicScriptContext), (size_t{56} + 25 * kPointer + alignof(SupersonicScriptContext) - 1) /
                                                  alignof(SupersonicScriptContext) * alignof(SupersonicScriptContext));
    CHECK_EQ(sizeof(SupersonicEntity), size_t{8});

    // The pins in the header are real. At version 13 they sat inside `#if SUPERSONIC_SCRIPT_API_VERSION
    // == 10` and compiled to nothing, so a struct could change with the integer unchanged and the
    // plugin would still build. Read from the repository root (this suite's working directory).
    const std::string header = readFile("src/core/ScriptPluginApi.h");
    CHECK_MSG(!header.empty(), "src/core/ScriptPluginApi.h was not found from the working directory");
    for (const std::string& problem : pinGuardProblems(header)) {
        CHECK_MSG(false, "the pins must be unconditional, which is what disabled every one of them at 13: " + problem);
    }
    size_t asserts = 0;
    for (size_t at = header.find("\nSUPERSONIC_ABI_ASSERT("); at != std::string::npos;
         at = header.find("\nSUPERSONIC_ABI_ASSERT(", at + 1)) {
        ++asserts;
    }
    CHECK_MSG(asserts >= 30, "the header carries its pins: found " + std::to_string(asserts));
}

static void testTheGuardAgainstConditionalPinsCatchesEverySpellingOfOne() {
    // The guard is only worth having if it can fail, and the one it replaced matched a single
    // spelling. Each of these is the real header with its pins wrapped the way a careless edit
    // would; every one must be refused, and the header as it stands must not be.
    const std::string header = readFile("src/core/ScriptPluginApi.h");
    CHECK(!header.empty());
    CHECK_MSG(pinGuardProblems(header).empty(), "the real header is clean");

    const std::string first = "/* The token is 64 bits on every ABI";
    const std::string last = "#ifdef __cplusplus\n}\n#endif\n\n#endif /* SUPERSONIC_SCRIPT_PLUGIN_API_H */";
    const size_t firstAt = header.find(first);
    const size_t lastAt = header.rfind(last);
    CHECK_MSG(firstAt != std::string::npos && lastAt != std::string::npos && firstAt < lastAt,
              "the markers this case wraps the pins between are still in the header");
    if (firstAt == std::string::npos || lastAt == std::string::npos || firstAt >= lastAt) return;
    const auto wrapped = [&](const std::string& directive) {
        return header.substr(0, firstAt) + directive + "\n" + header.substr(firstAt, lastAt - firstAt) +
               "#endif\n" + header.substr(lastAt);
    };

    for (const char* directive : {
             "#if SUPERSONIC_SCRIPT_API_VERSION == 10",          // the one that bit
             "#if (SUPERSONIC_SCRIPT_API_VERSION == 10)",
             "#  if   SUPERSONIC_SCRIPT_API_VERSION==10",
             "#if SUPERSONIC_SCRIPT_API_VERSION >= 11",
             "#if SUPERSONIC_SCRIPT_API_VERSION != 14",
             "#if defined(SUPERSONIC_SCRIPT_API_VERSION) && SUPERSONIC_SCRIPT_API_VERSION == 10",
             "#if SUPERSONIC_SCRIPT_API_MINOR >= 1",
             "#if 0",
             "#ifdef SUPERSONIC_NO_ABI_PINS",
             "#ifndef SUPERSONIC_ABI_PINS",
             "#ifdef __cplusplus"}) {
        CHECK_MSG(!pinGuardProblems(wrapped(directive)).empty(),
                  std::string("the pins wrapped in `") + directive + "` are refused");
    }

    // A conditional on the version that does not wrap a pin is still refused: it may wrap whatever
    // the pins depend on.
    std::string elsewhere = header;
    const size_t marker = elsewhere.find("#define SUPERSONIC_SCRIPT_API_MINOR ");   // the number moves with every minor
    CHECK(marker != std::string::npos);
    elsewhere.insert(marker, "#elif SUPERSONIC_SCRIPT_API_VERSION == 10\n#endif\n");
    CHECK(!pinGuardProblems(elsewhere).empty());

    // And prose is not a conditional: the same text inside a comment, or after a comment opener, is fine.
    std::string commented = header;
    commented.insert(commented.find(first), "/* #if SUPERSONIC_SCRIPT_API_VERSION == 10 */\n");
    CHECK_MSG(pinGuardProblems(commented).empty(), "a conditional named in a comment is not one");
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
    // The case S6 creates: a plugin built against 14.0, before the lookup and events blocks, keeps
    // loading in an engine of 14.1 (it reads a prefix of the context and never looks past it), and a
    // plugin built against 14.1 is refused by an engine that is still 14.0.
    CHECK_MSG(gate(14, 0, true, 14, 1).accepted, "a 14.0 plugin loads in a 14.1 engine");
    const V needsLookup = gate(14, 1, true, 14, 0);
    // And S7's: a plugin of 14.1 loads in an engine of 14.2, which only adds a pointer at the end of the context.
    CHECK_MSG(gate(14, 1, true, 14, 2).accepted, "a 14.1 plugin loads in a 14.2 engine");
    const V needsTime = gate(14, 2, true, 14, 1);
    CHECK_MSG(!needsTime.accepted && needsTime.message.find("14.2") != std::string::npos &&
                  needsTime.message.find("14.1") != std::string::npos,
              "a 14.2 plugin is refused by a 14.1 engine, naming both: " + needsTime.message);
    CHECK_MSG(!needsLookup.accepted && needsLookup.message.find("14.1") != std::string::npos &&
                  needsLookup.message.find("14.0") != std::string::npos,
              "a 14.1 plugin is refused by a 14.0 engine, naming both: " + needsLookup.message);

    // And S8's: a plugin of 14.2 loads in an engine of 14.3, which only adds a pointer at the end of the context
    // (it never looks past the time block), and a plugin of 14.3 is refused by an engine that is still 14.2 and has no
    // rng to hand it.
    CHECK_MSG(gate(14, 2, true, 14, 3).accepted, "a 14.2 plugin loads in a 14.3 engine");
    const V needsRandom = gate(14, 3, true, 14, 2);
    CHECK_MSG(!needsRandom.accepted && needsRandom.message.find("14.3") != std::string::npos &&
                  needsRandom.message.find("14.2") != std::string::npos,
              "a 14.3 plugin is refused by a 14.2 engine, naming both: " + needsRandom.message);

    // And S9's: 14.4 added no slot, only the value 3 that a cursor-mode call may now carry and answer, so a plugin of 14.3 loads in
    // an engine of 14.4 and one of 14.4 is refused by an engine that is still 14.3 (it could ask for a mode that engine ignores).
    CHECK_MSG(gate(14, 3, true, 14, 4).accepted, "a 14.3 plugin loads in a 14.4 engine");
    const V needsConfined = gate(14, 4, true, 14, 3);
    CHECK_MSG(!needsConfined.accepted && needsConfined.message.find("14.4") != std::string::npos &&
                  needsConfined.message.find("14.3") != std::string::npos,
              "a 14.4 plugin is refused by a 14.3 engine, naming both: " + needsConfined.message);

    // And S1's: a plugin of 14.4 loads in an engine of 14.5, whose blocks are longer by five slots it never calls, and a plugin of 14.5 is refused by an engine that is
    // still 14.4 and has no raycastEx, layerMask or ignoreCollision to hand it.
    CHECK_MSG(gate(14, 4, true, 14, 5).accepted, "a 14.4 plugin loads in a 14.5 engine");
    const V needsPhysics = gate(14, 5, true, 14, 4);
    CHECK_MSG(!needsPhysics.accepted && needsPhysics.message.find("14.5") != std::string::npos &&
                  needsPhysics.message.find("14.4") != std::string::npos,
              "a 14.5 plugin is refused by a 14.4 engine, naming both: " + needsPhysics.message);

    // And S5's: 14.6 appended three slots to the world block, so a plugin of 14.5 loads in an engine of 14.6 (it reads a prefix of the
    // block) and one of 14.6 is refused by an engine that is still 14.5, which has no setActive to hand it.
    CHECK_MSG(gate(14, 5, true, 14, 6).accepted, "a 14.5 plugin loads in a 14.6 engine");
    const V needsActivation = gate(14, 6, true, 14, 5);
    CHECK_MSG(!needsActivation.accepted && needsActivation.message.find("14.6") != std::string::npos &&
                  needsActivation.message.find("14.5") != std::string::npos,
              "a 14.6 plugin is refused by a 14.5 engine, naming both: " + needsActivation.message);

    // And S3's and X1's: 14.7 appended three slots to the physics block (raycastAll, overlap, shapeCast), so a plugin of 14.6 loads in an engine of 14.7 (it reads a prefix of
    // the block) and one of 14.7 is refused by an engine that is still 14.6, whose physics block ends before the first of them. The two cards were written on one branch as one shared minor (14.5), and the window that left (an engine with five slots and one with six, both "14.5") does not exist at the line they landed on.
    CHECK_MSG(gate(14, 6, true, 14, 7).accepted, "a 14.6 plugin loads in a 14.7 engine");
    const V needsQueries = gate(14, 7, true, 14, 6);
    CHECK_MSG(!needsQueries.accepted && needsQueries.message.find("14.7") != std::string::npos &&
                  needsQueries.message.find("14.6") != std::string::npos,
              "a 14.7 plugin is refused by a 14.6 engine, naming both: " + needsQueries.message);

    // And S11's: 14.9 appended the audio block after the character block, so a plugin of 14.8 loads in an engine of 14.9 (it never looks at the pointer past its
    // context) and one of 14.9 is refused by an engine that is still 14.8, which has no audio block to hand it.
    CHECK_MSG(gate(14, 8, true, 14, 9).accepted, "a 14.8 plugin loads in a 14.9 engine");
    const V needsAudio = gate(14, 9, true, 14, 8);
    CHECK_MSG(!needsAudio.accepted && needsAudio.message.find("14.9") != std::string::npos &&
                  needsAudio.message.find("14.8") != std::string::npos,
              "a 14.9 plugin is refused by a 14.8 engine, naming both: " + needsAudio.message);

    // And 14.19's, which added slots to the physics block and two blocks after the animation graph block: an older plugin loads in the newer engine, the newer plugin is refused by the older one.
    CHECK_MSG(gate(14, 18, true, 14, 19).accepted, "a 14.18 plugin loads in a 14.19 engine");
    const V needsAim = gate(14, 19, true, 14, 18);
    CHECK_MSG(!needsAim.accepted && needsAim.message.find("14.19") != std::string::npos &&
                  needsAim.message.find("14.18") != std::string::npos,
              "a 14.19 plugin is refused by a 14.18 engine, naming both: " + needsAim.message);

    // A newer minor may call a slot this engine does not have. (The default engine of `gate` is the made-up 14.3 above, not the
    // header's, so this case does not move with the header.)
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

    // Every symbol that is missing is named, in one message: a plugin that lacks several was most
    // likely not built from the header at all, and telling it one at a time is a rebuild per symbol.
    // The minor counts as missing wherever the plugin is, or may be, of the major that requires it.
    const auto names = [](const V& verdict, const char* symbol) {
        return verdict.message.find(symbol) != std::string::npos;
    };
    const V none = gate(std::nullopt, std::nullopt, false);
    CHECK_MSG(names(none, "SupersonicScriptPluginVersion") && names(none, "SupersonicScriptPluginMinor") &&
                  names(none, "SupersonicScriptPluginRegister"),
              "with nothing exported all three are named: " + none.message);
    const V minorAndRegister = gate(14, std::nullopt, false);
    CHECK(!minorAndRegister.accepted);
    CHECK_MSG(names(minorAndRegister, "SupersonicScriptPluginMinor") &&
                  names(minorAndRegister, "SupersonicScriptPluginRegister"),
              "a plugin of this major with neither the minor nor the register is told about both, not the "
              "second after it has rebuilt for the first: " + minorAndRegister.message);
    CHECK_MSG(!names(minorAndRegister, "SupersonicScriptPluginVersion"), "and not about the one it has");
    const V oldNoRegister = gate(13, std::nullopt, false);
    CHECK(!oldNoRegister.accepted);
    CHECK_MSG(names(oldNoRegister, "SupersonicScriptPluginRegister") &&
                  !names(oldNoRegister, "SupersonicScriptPluginMinor"),
              "a plugin of another major never had a minor to be missing: " + oldNoRegister.message);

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

// A hierarchy of `count` entities, each at local (1, 0, 0) and each the child of the one made before
// it, so the last is `count` deep and its world x is `count` (translations only, so the sum is exact
// in a float and does not depend on the order the matrices are multiplied in). `ring` closes the
// chain into a cycle by making the FIRST entity the child of the last.
std::vector<entt::entity> aChainOfUnitSteps(entt::registry& registry, size_t count, bool ring) {
    std::vector<entt::entity> chain;
    chain.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        const entt::entity entity = registry.create();
        registry.emplace<TransformComponent>(entity).position = glm::vec3(1.0f, 0.0f, 0.0f);
        if (i > 0) registry.emplace<HierarchyComponent>(entity).parent = chain.back();
        chain.push_back(entity);
    }
    if (ring && count > 0) registry.emplace<HierarchyComponent>(chain.front()).parent = chain.back();
    return chain;
}

float worldXOf(entt::registry& registry, entt::entity entity) {
    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry);
    float out[3] = {-1.0f, -1.0f, -1.0f};
    CHECK(blocks.world.getWorldPosition(blocks.world.opaque, ScriptEngine::TokenOf(registry, entity), out));
    return out[0];
}

// Seconds for one getWorldPosition at the bottom of a chain of `count`, the best of three.
double secondsForTheDeepestOf(size_t count, bool ring) {
    entt::registry registry;
    const std::vector<entt::entity> chain = aChainOfUnitSteps(registry, count, ring);
    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry);
    const SupersonicEntity token = ScriptEngine::TokenOf(registry, chain.back());
    double best = 1e9;
    // Best of a dozen: a call is a few milliseconds, and on a loaded machine the scheduler takes the CPU away for about that long, so the best of
    // three at the large size was often one that had been preempted (a growth of 18 to 45 in thirty runs under eight busy loops).
    for (int attempt = 0; attempt < 12; ++attempt) {
        float out[3];
        const auto start = std::chrono::steady_clock::now();
        blocks.world.getWorldPosition(blocks.world.opaque, token, out);
        best = std::min(best, std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
    }
    return best;
}

static void testWorldPositionCostsTheDepthOfTheHierarchyAndNotItsSquare() {
    // The header says the cost is the depth of the hierarchy. The guard against a cycle rescanned the
    // whole chain for every ancestor, which made it the SQUARE of the depth, and getWorldPosition
    // memoises nothing: a scene with one deep parent chain and a script that asks about its bottom
    // each tick stalled the tick (64000 deep: about 0.9 s a call). Wall-clock times are noise on a
    // loaded machine, so this does not ask how long a call takes but how the time GROWS: four times
    // the depth is about four times the cost when linear and about sixteen when quadratic, and the
    // line is drawn between them. Best of a dozen calls, at sizes large enough to measure.
    //
    // A measurement is repeated (up to four times) and the test passes if ANY of them draws the line: a quadratic walk is about sixteen times
    // as dear EVERY time, a linear one is about four times as dear unless the scheduler took the CPU in the large run, which a repeat does
    // not repeat. (Counting the calls instead of timing them would not test the walk's own cost, which is what went wrong.)
    for (const bool ring : {false, true}) {
        double growth = 1e9, small = 0.0, large = 0.0;
        for (int trial = 0; trial < 4 && growth >= 9.0; ++trial) {
            const double s = secondsForTheDeepestOf(8000, ring);
            const double l = secondsForTheDeepestOf(32000, ring);
            const double g = l / std::max(s, 1e-7);
            if (g < growth) { growth = g; small = s; large = l; }
        }
        CHECK_MSG(growth < 9.0,
                  std::string("four times the depth (") + (ring ? "a ring" : "a chain") + ") costs " +
                      std::to_string(growth) + " times as much, in the best of four measurements: that is the square of the depth, not the depth (" +
                      std::to_string(small * 1e3) + " ms -> " + std::to_string(large * 1e3) + " ms)");
    }
}

static void testWorldPositionOfADeepOrCyclicHierarchyIsExactAtTheEdgesOfTheGuard() {
    // The depths on either side of where a guard that changes strategy would change it, and rings
    // and tails-into-rings of the same sizes: the answer is the number of nodes the walk climbs, and
    // for a cycle that is the number of DISTINCT nodes (it stops when the next parent is one it has
    // already passed), whichever way the guard finds out.
    for (const size_t depth : {size_t{1}, size_t{2}, size_t{3}, size_t{31}, size_t{32}, size_t{33}, size_t{34},
                               size_t{63}, size_t{64}, size_t{65}, size_t{66}, size_t{129}, size_t{1000}}) {
        entt::registry registry;
        const std::vector<entt::entity> chain = aChainOfUnitSteps(registry, depth, false);
        CHECK_MSG(worldXOf(registry, chain.back()) == static_cast<float>(depth),
                  "a chain " + std::to_string(depth) + " deep climbs every one of them");
        CHECK_MSG(worldXOf(registry, chain.front()) == 1.0f, "and its top is its own local position");

        entt::registry looped;
        const std::vector<entt::entity> ring = aChainOfUnitSteps(looped, depth, true);
        CHECK_MSG(worldXOf(looped, ring.back()) == static_cast<float>(depth),
                  "a ring of " + std::to_string(depth) + " stops after each of its nodes once, and terminates");
    }

    // A tail that runs into a ring: the walk takes the tail and then the ring once round.
    for (const size_t tail : {size_t{0}, size_t{1}, size_t{70}}) {
        for (const size_t ringSize : {size_t{2}, size_t{3}, size_t{70}}) {
            entt::registry registry;
            const std::vector<entt::entity> ring = aChainOfUnitSteps(registry, ringSize, true);
            entt::entity below = ring.front();
            for (size_t i = 0; i < tail; ++i) {
                const entt::entity entity = registry.create();
                registry.emplace<TransformComponent>(entity).position = glm::vec3(1.0f, 0.0f, 0.0f);
                registry.emplace<HierarchyComponent>(entity).parent = below;
                below = entity;
            }
            // `below` is the bottom of the tail (or the ring's first node, with no tail): it climbs
            // `tail` nodes, then the ring from its first node up round to the last, whose parent is
            // already passed.
            CHECK_MSG(worldXOf(registry, below) == static_cast<float>(tail + ringSize),
                      "a tail of " + std::to_string(tail) + " into a ring of " + std::to_string(ringSize));
        }
    }
}

static void testScriptsSeeThePassStartWorldWhateverTheirOrder() {
    registerProbes();

    for (int order = 0; order < 2; ++order) {
        // Pool order is the order components were added, and it is what the pass iterates, so
        // adding A then B and B then A runs the two scripts in opposite orders.
        entt::registry registry;
        entt::entity mover = entt::null;
        entt::entity reader = entt::null;
        if (order == 0) {
            mover = addScripted(registry, "AbiMover", glm::vec3(1.0f, 2.0f, 3.0f));
            reader = addScripted(registry, "AbiReader", glm::vec3(0.0f));
        } else {
            reader = addScripted(registry, "AbiReader", glm::vec3(0.0f));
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

        // The reader moved ITSELF (ctx->position is the working copy, 5) and then read itself back
        // through the ABI, which answers with where it stood when the pass began (0): the same
        // meaning for the caller as for everyone else.
        CHECK_MSG(g_seen.working[0] == 5.0f, "the reader's own ctx->position is the working copy, already moved" + which);
        CHECK_MSG(g_seen.self[0] == 0.0f, "while its own getPosition is the pass start" + which);

        // After the pass the registry holds BOTH scripts' writes.
        CHECK_MSG(registry.get<TransformComponent>(mover).position.x == 11.0f,
                  "and after the pass the registry holds the mover's write" + which);
        CHECK_MSG(registry.get<TransformComponent>(reader).position.x == 5.0f,
                  "and the reader's own" + which);

        // The next tick sees what this one produced.
        g_seen = Seen{};
        ScriptEngine::Update(registry, 1.0f / 60.0f);
        CHECK_MSG(g_seen.local[0] == 11.0f, "the following pass starts from it" + which);
        CHECK_MSG(g_seen.self[0] == 5.0f, "including the reader's own" + which);
    }
    forgetProbes();
}

static void testARayAndAGroundingQueryInThePassSeeAColliderWhereThePassFoundIt() {
    // The half of "a script sees the pass-start world" that is about the engine's own queries and
    // not the ABI's position reads: PhysicsSystem::Raycast and IsGrounded read the registry's
    // transforms, so they answer from the world as it stood when the pass began only because
    // nobody has written a result back yet. A box at the origin walks to x = 10 in one script; a
    // ray down the z axis at x = 0 and a grounding query over the origin, in another, must still
    // find it there in either pool order - and must find it gone in the next pass.
    registerProbes();

    for (int order = 0; order < 2; ++order) {
        entt::registry registry;
        const auto addMover = [&]() {
            const entt::entity box = addScripted(registry, "AbiColliderMover", glm::vec3(0.0f));
            registry.emplace<BoxColliderComponent>(box);
            return box;
        };
        entt::entity box = entt::null;
        if (order == 0) {
            box = addMover();
            addScripted(registry, "AbiRayReader", glm::vec3(0.0f, 0.0f, 5.0f));
        } else {
            addScripted(registry, "AbiRayReader", glm::vec3(0.0f, 0.0f, 5.0f));
            box = addMover();
        }
        const std::string which = order == 0 ? " (mover first in the pool)" : " (reader first in the pool)";

        g_seen = Seen{};
        ScriptEngine::Update(registry, 1.0f / 60.0f);
        CHECK_MSG(g_seen.rayHit == 1 && g_seen.rayDistance == 4.5f,
                  "the ray finds the box where the pass found it, 4.5 away" + which);
        CHECK_MSG(g_seen.grounded == 1, "and so does the grounding query" + which);
        CHECK_MSG(registry.get<TransformComponent>(box).position.x == 10.0f, "while the box has moved after it" + which);

        g_seen = Seen{};
        ScriptEngine::Update(registry, 1.0f / 60.0f);
        CHECK_MSG(g_seen.rayHit == 0 && g_seen.grounded == 0,
                  "the next pass starts from the moved box and the ray misses it" + which);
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

// --- the slots whose MEANING the bump changed, through the ABI ------------------------
//
// input->mouseDelta and ui->wasSubmitted were rescoped from the frame to the tick by the 13 -> 14
// bump, and the suites that pin the latches (test_input, test_uiinput, test_replay) test the
// accessors the slots call, not the slots: a slot that read the frame's value again, which is
// exactly what the bump removed, passed all three. These call the slots MakeBlocks hands a script,
// at a moment when the frame's value and the tick's differ.

static RawInputState pointerAtPosition(float x, float y) {
    RawInputState state{};
    state.mousePosition = glm::vec2(x, y);
    return state;
}

static void testMouseDeltaThroughTheAbiIsTheTicksAndNotTheFrames() {
    Input::ClearBindings();
    Input::SetCursorMode(CursorMode::Normal);
    Input::SuppressCursorCapture(false);
    Input::SetWindowFocused(true);
    Input::SetTextCaptureActive(false);
    Input::Update(RawInputState{});
    Input::Update(RawInputState{});

    entt::registry registry;
    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry);
    const auto delta = [&]() {
        float out[2] = {-99.0f, -99.0f};
        blocks.input.mouseDelta(blocks.input.opaque, out);
        return glm::vec2(out[0], out[1]);
    };

    Input::Update(pointerAtPosition(100.0f, 100.0f));
    Input::BeginTickInput();
    Input::BeginTickInput();   // whatever the baseline frame left behind is gone

    // Two frames move the pointer and no tick runs between them: the first tick after them is
    // handed all of it, which the frame's delta (the last frame's alone) could not do.
    Input::Update(pointerAtPosition(110.0f, 100.0f));
    Input::Update(pointerAtPosition(130.0f, 90.0f));
    Input::BeginTickInput();
    CHECK_MSG(delta() == glm::vec2(30.0f, -10.0f), "the tick is handed every pixel since the last tick");
    CHECK_MSG(Input::MouseDelta() == glm::vec2(20.0f, -10.0f),
              "while the frame's own delta is only the last frame's (the premise of this case)");

    // A frame that runs three ticks: the movement belongs to one of them. The frame's delta is
    // still 10 on the second and the third, which is what a slot reading it would hand them.
    Input::Update(pointerAtPosition(140.0f, 90.0f));
    Input::BeginTickInput();
    CHECK_MSG(delta() == glm::vec2(10.0f, 0.0f), "the first tick of a frame gets the frame's movement");
    Input::BeginTickInput();
    CHECK_MSG(Input::MouseDelta() == glm::vec2(10.0f, 0.0f), "(the frame's delta has not moved)");
    CHECK_MSG(delta() == glm::vec2(0.0f), "and the second tick of the same frame gets none of it");
    Input::BeginTickInput();
    CHECK_MSG(delta() == glm::vec2(0.0f), "nor the third");

    // A replayed tick reads what the recording holds, not the devices.
    Input::TickInput recorded;
    recorded.mouseDelta = glm::vec2(-4.0f, 9.0f);
    Input::Update(pointerAtPosition(900.0f, 900.0f));
    Input::BeginReplayedTick(recorded);
    CHECK_MSG(delta() == glm::vec2(-4.0f, 9.0f), "a replayed tick reads the recorded movement");
    Input::EndReplayedTick();
    Input::DiscardPendingTickInput();

    // Null is not a crash.
    blocks.input.mouseDelta(blocks.input.opaque, nullptr);
}

static void testWasSubmittedThroughTheAbiIsTheTicksAndNotTheFrames() {
    entt::registry registry;
    const entt::entity field = registry.create();
    registry.emplace<UITextFieldComponent>(field);
    const SupersonicEntity token = ScriptEngine::TokenOf(registry, field);
    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry);
    const auto submitted = [&]() { return blocks.ui.wasSubmitted(blocks.ui.opaque, token); };
    auto& state = registry.get<UITextFieldComponent>(field);

    // The frame saw an Enter that no tick has taken yet: the frame's flag is up and the tick's is not.
    state.submitted = true;
    state.submitPending = true;
    CHECK_MSG(submitted() == 0, "an Enter the frame saw and no tick has taken is not this tick's");

    // The first tick after it hears it; the frame's flag is still up for the second, which must not.
    UIInput::BeginTickClicks(registry);
    CHECK_MSG(submitted() == 1, "the tick that takes the Enter is told");
    UIInput::BeginTickClicks(registry);
    CHECK_MSG(state.submitted, "(the frame's flag is still up: the premise of this case)");
    CHECK_MSG(submitted() == 0, "the next tick of the same frame is not, whatever the frame's flag says");

    // A replayed tick hears none, and leaves none queued, whatever was typed live.
    state.submitPending = true;
    UIInput::BeginReplayedTickClicks(registry, {});
    CHECK_MSG(submitted() == 0, "a replayed tick reports no submit");
    UIInput::BeginTickClicks(registry);
    CHECK_MSG(submitted() == 0, "and the live Enter was not left for the tick after it");

    // An entity that is not a field, and a token that names nothing, answer 0.
    CHECK_EQ(blocks.ui.wasSubmitted(blocks.ui.opaque, 0), 0);
    const entt::entity plain = registry.create();
    CHECK_EQ(blocks.ui.wasSubmitted(blocks.ui.opaque, ScriptEngine::TokenOf(registry, plain)), 0);
}

// --- every slot that takes an entity converts its token ------------------------------
//
// Seven of the slots were pinned by a case of their own (raycast's ignore, contactAt's partner,
// destroyEntity, entityValid, getPosition, getWorldPosition, setPosition) and the other eleven
// were pinned by the compiler for the TYPE alone: a slot that dropped EntityOf for a null, or cast
// the token to a handle, built and passed every suite. So each one is called here with the token
// of an entity that has what it needs, and must do its work; and with 0 and with the token of an
// entity that has since been destroyed, and must do nothing - and not for want of anything else:
// the same call with the live token is what the first half runs.

static void testEveryEntityTakingSlotResolvesItsTokenAndRefusesOneThatNamesNothing() {
    entt::registry registry;
    // Two entities that are not the target, so the target's handle is index 2 and its id is 1: a
    // slot that took the token (or its low half) for a handle would reach one of these or nothing.
    (void)registry.create();
    (void)registry.create();

    const entt::entity thing = registry.create();
    registry.emplace<TransformComponent>(thing).position = glm::vec3(0.0f);
    registry.emplace<BoxColliderComponent>(thing);
    registry.emplace<AnimatorComponent>(thing).clipName = "idle";
    auto& body = registry.emplace<RigidBodyComponent>(thing);
    body.mass = 2.0f;
    body.velocity = glm::vec3(1.0f, 2.0f, 3.0f);
    auto& script = registry.emplace<ScriptComponent>(thing);
    script.parameters.emplace_back("tuning", 3.0f);
    script.state.emplace_back("count", 7.0f);
    registry.emplace<UIButtonComponent>(thing).label = "Play";
    auto& button = registry.get<UIButtonComponent>(thing);
    button.clickedThisTick = true;
    button.hovered = true;
    auto& field = registry.emplace<UITextFieldComponent>(thing);
    field.text = "abc";
    field.submittedThisTick = true;
    registry.emplace<UIPanelComponent>(thing).fill = 1.0f;
    registry.emplace<UITextComponent>(thing).text = "Score";

    const entt::entity partner = registry.create();
    registry.emplace<TransformComponent>(partner);
    ContactTracker tracker;
    registry.ctx().insert_or_assign<ContactTracker*>(&tracker);
    PhysicsSystem::Contact touching;
    touching.a = thing;
    touching.b = partner;
    tracker.Update({touching});

    const entt::entity doomed = registry.create();
    registry.emplace<TransformComponent>(doomed);
    registry.emplace<AnimatorComponent>(doomed).clipName = "idle";
    registry.emplace<RigidBodyComponent>(doomed).velocity = glm::vec3(1.0f, 2.0f, 3.0f);
    registry.emplace<UIButtonComponent>(doomed).clickedThisTick = true;
    registry.get<UIButtonComponent>(doomed).hovered = true;
    registry.emplace<ScriptComponent>(doomed).parameters.emplace_back("tuning", 3.0f);

    const SupersonicEntity live = ScriptEngine::TokenOf(registry, thing);
    const SupersonicEntity stale = ScriptEngine::TokenOf(registry, doomed);
    CHECK_MSG(live != 0 && stale != 0 && (live & EntityIds::kMax) == 1, "the premise: the target's id is 1 and its index 2");
    CHECK(entt::to_entity(thing) == 2);
    registry.destroy(doomed);
    CHECK_MSG(ScriptEngine::EntityOf(registry, stale) == entt::null, "and the stale token names nothing");

    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry);
    float out[3] = {0, 0, 0};

    // ---- physics.isGrounded: the ignore -------------------------------------------------
    // (raycast's ignore has its own case above.) The only collider is `thing`, directly below.
    const float above[3] = {0.0f, 1.0f, 0.0f};
    CHECK_MSG(blocks.physics.isGrounded(blocks.physics.opaque, above, 1.0f, 0) == 1, "the premise: standing on the box");
    CHECK_MSG(blocks.physics.isGrounded(blocks.physics.opaque, above, 1.0f, live) == 0, "ignoring its token, there is nothing underfoot");
    CHECK_MSG(blocks.physics.isGrounded(blocks.physics.opaque, above, 1.0f, stale) == 1, "a stale token ignores nothing");

    // ---- animation ----------------------------------------------------------------------
    CHECK_EQ(blocks.animation.isPlaying(blocks.animation.opaque, live, "idle"), 1);
    CHECK_EQ(blocks.animation.isPlaying(blocks.animation.opaque, stale, "idle"), 0);
    CHECK_EQ(blocks.animation.isPlaying(blocks.animation.opaque, 0, "idle"), 0);
    blocks.animation.play(blocks.animation.opaque, stale, "run");
    blocks.animation.play(blocks.animation.opaque, 0, "run");
    CHECK_MSG(registry.get<AnimatorComponent>(thing).clipName == "idle", "play on nothing changes nothing");
    blocks.animation.play(blocks.animation.opaque, live, "run");
    CHECK_MSG(registry.get<AnimatorComponent>(thing).clipName == "run", "play on the live token plays");
    CHECK_EQ(blocks.animation.isPlaying(blocks.animation.opaque, live, "run"), 1);

    // ---- ui: all seven ------------------------------------------------------------------
    CHECK_EQ(blocks.ui.wasClicked(blocks.ui.opaque, live), 1);
    CHECK_EQ(blocks.ui.wasClicked(blocks.ui.opaque, stale), 0);
    CHECK_EQ(blocks.ui.wasClicked(blocks.ui.opaque, 0), 0);
    CHECK_EQ(blocks.ui.isHovered(blocks.ui.opaque, live), 1);
    CHECK_EQ(blocks.ui.isHovered(blocks.ui.opaque, stale), 0);
    CHECK_EQ(blocks.ui.wasSubmitted(blocks.ui.opaque, live), 1);
    CHECK_EQ(blocks.ui.wasSubmitted(blocks.ui.opaque, 0), 0);

    char text[16] = "xx";
    CHECK_EQ(blocks.ui.getText(blocks.ui.opaque, live, text, sizeof(text)), 3);
    CHECK_MSG(std::string(text) == "abc", "getText reads the field of the live token");
    CHECK_EQ(blocks.ui.getText(blocks.ui.opaque, stale, text, sizeof(text)), 0);
    CHECK_EQ(blocks.ui.getText(blocks.ui.opaque, 0, text, sizeof(text)), 0);

    blocks.ui.setText(blocks.ui.opaque, stale, "gone");
    blocks.ui.setText(blocks.ui.opaque, 0, "gone");
    blocks.ui.setVisible(blocks.ui.opaque, stale, 0);
    blocks.ui.setFill(blocks.ui.opaque, stale, 0.25f);
    CHECK_MSG(registry.get<UIButtonComponent>(thing).label == "Play" && registry.get<UITextComponent>(thing).text == "Score" &&
                  registry.get<UITextFieldComponent>(thing).text == "abc",
              "setText on nothing changes nothing");
    CHECK_MSG(registry.get<UIButtonComponent>(thing).visible && registry.get<UIPanelComponent>(thing).visible &&
                  registry.get<UIPanelComponent>(thing).fill == 1.0f,
              "nor does setVisible or setFill");
    blocks.ui.setText(blocks.ui.opaque, live, "Go");
    blocks.ui.setVisible(blocks.ui.opaque, live, 0);
    blocks.ui.setFill(blocks.ui.opaque, live, 0.25f);
    CHECK_MSG(registry.get<UIButtonComponent>(thing).label == "Go" && registry.get<UITextComponent>(thing).text == "Go" &&
                  registry.get<UITextFieldComponent>(thing).text == "Go",
              "setText on the live token reaches every element that carries text");
    CHECK_MSG(!registry.get<UIButtonComponent>(thing).visible && !registry.get<UIPanelComponent>(thing).visible,
              "setVisible reaches it");
    CHECK_MSG(registry.get<UIPanelComponent>(thing).fill == 0.25f, "and setFill");

    // ---- data ---------------------------------------------------------------------------
    CHECK_EQ(blocks.data.param(blocks.data.opaque, live, "tuning", -1.0f), 3.0f);
    CHECK_EQ(blocks.data.param(blocks.data.opaque, stale, "tuning", -1.0f), -1.0f);
    CHECK_EQ(blocks.data.param(blocks.data.opaque, 0, "tuning", -1.0f), -1.0f);
    CHECK_EQ(blocks.data.getState(blocks.data.opaque, live, "count", -1.0f), 7.0f);
    CHECK_EQ(blocks.data.getState(blocks.data.opaque, stale, "count", -1.0f), -1.0f);
    blocks.data.setState(blocks.data.opaque, stale, "count", 99.0f);
    blocks.data.setState(blocks.data.opaque, 0, "count", 99.0f);
    CHECK_EQ(blocks.data.getState(blocks.data.opaque, live, "count", -1.0f), 7.0f);
    blocks.data.setState(blocks.data.opaque, live, "count", 8.0f);
    CHECK_EQ(blocks.data.getState(blocks.data.opaque, live, "count", -1.0f), 8.0f);

    // ---- world: contactCount, and velocity ------------------------------------------------
    CHECK_EQ(blocks.world.contactCount(blocks.world.opaque, live), 1);
    CHECK_EQ(blocks.world.contactCount(blocks.world.opaque, stale), 0);
    CHECK_EQ(blocks.world.contactCount(blocks.world.opaque, 0), 0);

    blocks.world.getVelocity(blocks.world.opaque, live, out);
    CHECK_MSG(out[0] == 1.0f && out[1] == 2.0f && out[2] == 3.0f, "getVelocity reads the body of the live token");
    blocks.world.getVelocity(blocks.world.opaque, stale, out);
    CHECK_MSG(out[0] == 0.0f && out[1] == 0.0f && out[2] == 0.0f, "and answers zeros for one that names nothing");

    const float push[3] = {4.0f, 0.0f, 0.0f};
    blocks.world.setVelocity(blocks.world.opaque, stale, push);
    blocks.world.setVelocity(blocks.world.opaque, 0, push);
    blocks.world.addForce(blocks.world.opaque, stale, push);
    blocks.world.addForce(blocks.world.opaque, 0, push);
    CHECK_MSG(registry.get<RigidBodyComponent>(thing).velocity == glm::vec3(1.0f, 2.0f, 3.0f),
              "setVelocity and addForce on nothing change nothing");
    blocks.world.addForce(blocks.world.opaque, live, push);
    CHECK_MSG(registry.get<RigidBodyComponent>(thing).velocity == glm::vec3(3.0f, 2.0f, 3.0f),
              "addForce on the live token is an impulse over the mass (4 / 2)");
    blocks.world.setVelocity(blocks.world.opaque, live, push);
    CHECK_MSG(registry.get<RigidBodyComponent>(thing).velocity == glm::vec3(4.0f, 0.0f, 0.0f), "and setVelocity sets it");

    // ---- 14.19: surfaces -----------------------------------------------------------------
    registry.emplace<PhysicsMaterialComponent>(thing).surface = 5;
    CHECK_EQ(blocks.physics.surfaceOf(blocks.physics.opaque, live), 5u);
    CHECK_EQ(blocks.physics.surfaceOf(blocks.physics.opaque, stale), 0u);
    CHECK_EQ(blocks.physics.surfaceOf(blocks.physics.opaque, 0), 0u);

    // The contact with `partner`, met again, with the surface of what was touched.
    touching.surfaceB = 7;
    tracker.Update({touching});
    CHECK_EQ(blocks.physics.contactSurface(blocks.physics.opaque, live, 0), 7u);
    CHECK_EQ(blocks.physics.contactSurface(blocks.physics.opaque, stale, 0), 0u);
    CHECK_EQ(blocks.physics.contactSurface(blocks.physics.opaque, 0, 0), 0u);
    CHECK_EQ(blocks.physics.contactSurface(blocks.physics.opaque, live, 1), 0u);
    CHECK_EQ(blocks.physics.contactSurface(blocks.physics.opaque, live, -1), 0u);

    // raycastSurface and shapeCastSurface: the ignore. The only collider is `thing`.
    const float high[3] = {0.0f, 3.0f, 0.0f};
    const float down[3] = {0.0f, -1.0f, 0.0f};
    unsigned int surface = 99;
    CHECK_EQ(blocks.physics.raycastSurface(blocks.physics.opaque, high, down, 10.0f, 0, SUPERSONIC_LAYERS_ALL, 0u, nullptr, &surface), 1);
    CHECK_EQ(surface, 5u);
    CHECK_EQ(blocks.physics.raycastSurface(blocks.physics.opaque, high, down, 10.0f, live, SUPERSONIC_LAYERS_ALL, 0u, nullptr, &surface), 0);
    CHECK_EQ(blocks.physics.raycastSurface(blocks.physics.opaque, high, down, 10.0f, stale, SUPERSONIC_LAYERS_ALL, 0u, nullptr, &surface), 1);
    SupersonicScriptShape ball{};
    ball.kind = SUPERSONIC_SHAPE_SPHERE;
    ball.centre[1] = 3.0f;
    ball.radius = 0.25f;
    const float fall[3] = {0.0f, -5.0f, 0.0f};
    SupersonicScriptShapeHit met{};
    CHECK_EQ(blocks.physics.shapeCastSurface(blocks.physics.opaque, &ball, fall, stale, SUPERSONIC_LAYERS_ALL, 0u, &met, &surface), 1);
    CHECK_MSG(met.entity == live && surface == 5u, "the cast met the box, of surface 5");
    CHECK_EQ(blocks.physics.shapeCastSurface(blocks.physics.opaque, &ball, fall, live, SUPERSONIC_LAYERS_ALL, 0u, &met, &surface), 0);

    // ---- 14.19: hit zones ----------------------------------------------------------------
    // A character of one joint with one sphere zone, far from the box.
    auto library = std::make_shared<AnimationLibrary>();
    Skeleton skeleton;
    skeleton.joints.resize(1);
    skeleton.joints[0].name = "root";
    library->Insert("test://one-joint", std::move(skeleton), {});
    registry.ctx().insert_or_assign<AnimationLibrary*>(library.get());
    const entt::entity zoned = registry.create();
    registry.emplace<TransformComponent>(zoned).position = glm::vec3(10.0f, 0.0f, 0.0f);
    registry.emplace<MeshComponent>(zoned).filePath = "test://one-joint";
    registry.emplace<AnimatorComponent>(zoned).simulated = true;
    Hitbox zone;
    zone.joint = "root";
    zone.radius = 0.5f;
    registry.emplace<HitboxSetComponent>(zoned).hitboxes = {zone};
    const SupersonicEntity zonedToken = ScriptEngine::TokenOf(registry, zoned);
    const float side[3] = {5.0f, 0.0f, 0.0f};
    const float along[3] = {1.0f, 0.0f, 0.0f};
    const float at[3] = {10.0f, 0.0f, 0.0f};
    SupersonicScriptHitboxHit zoneHit{};
    CHECK_EQ(blocks.physics.raycastHitboxes(blocks.physics.opaque, side, along, 10.0f, stale, SUPERSONIC_LAYERS_ALL, 0u, &zoneHit), 1);
    CHECK_MSG(zoneHit.entity == zonedToken, "the zone's character, as its token");
    CHECK_EQ(blocks.physics.raycastHitboxes(blocks.physics.opaque, side, along, 10.0f, zonedToken, SUPERSONIC_LAYERS_ALL, 0u, &zoneHit), 0);
    SupersonicScriptHitboxHit zoneHits[2] = {};
    CHECK_EQ(blocks.physics.overlapHitboxes(blocks.physics.opaque, at, 1.0f, stale, SUPERSONIC_LAYERS_ALL, 0u, zoneHits, 2), 1);
    CHECK_EQ(blocks.physics.overlapHitboxes(blocks.physics.opaque, at, 1.0f, zonedToken, SUPERSONIC_LAYERS_ALL, 0u, zoneHits, 2), 0);

    // ---- 14.19: projectiles ----------------------------------------------------------------
    // The owner: a live token is kept, one that names nothing is no owner. Nothing is made until the queue is applied, which this test does not do.
    const float origin[3] = {0.0f, 20.0f, 0.0f};
    const float speed[3] = {1.0f, 0.0f, 0.0f};
    const auto alive = [&registry] {
        std::size_t count = 0;
        for ([[maybe_unused]] const entt::entity entity : registry.view<entt::entity>()) ++count;
        return count;
    };
    const std::size_t entitiesBefore = alive();
    CHECK(blocks.projectiles.spawn(blocks.projectiles.opaque, "assets/prefabs/none.prefab", origin, speed, live) != 0);
    CHECK(blocks.projectiles.spawn(blocks.projectiles.opaque, "assets/prefabs/none.prefab", origin, speed, stale) != 0);
    CHECK(blocks.projectiles.spawn(blocks.projectiles.opaque, "assets/prefabs/none.prefab", origin, speed, 0) != 0);
    const auto* queued = registry.ctx().find<ScriptEngine::PendingCommands>();
    CHECK(queued != nullptr && queued->spawns.size() == 3);
    if (queued != nullptr && queued->spawns.size() == 3) {
        CHECK_EQ(queued->spawns[0].owner, EntityIds::Of(registry, thing));
        CHECK_EQ(queued->spawns[1].owner, EntityIds::kNone);
        CHECK_EQ(queued->spawns[2].owner, EntityIds::kNone);
    }
    CHECK_MSG(alive() == entitiesBefore, "queued, not made");

    // ---- 14.19: aim ------------------------------------------------------------------------
    registry.emplace<PlayerAimComponent>(thing);
    auto& recoil = registry.emplace<RecoilComponent>(thing);
    recoil.pattern = {glm::vec2(0.0f, 0.1f)};
    float yaw = 3.0f, pitch = 4.0f;
    CHECK_EQ(blocks.aim.angles(blocks.aim.opaque, stale, &yaw, &pitch), 0);
    CHECK_EQ(blocks.aim.angles(blocks.aim.opaque, 0, &yaw, &pitch), 0);
    CHECK_MSG(yaw == 3.0f && pitch == 4.0f, "and writes nothing");
    CHECK_EQ(blocks.aim.angles(blocks.aim.opaque, live, &yaw, &pitch), 1);
    const float start = PlayerAimComponent{}.yaw;
    CHECK(yaw == start && pitch == 0.0f);
    CHECK_EQ(blocks.aim.look(blocks.aim.opaque, stale, 0.5f, 0.0f), 0);
    CHECK(registry.get<PlayerAimComponent>(thing).yaw == start);
    CHECK_EQ(blocks.aim.look(blocks.aim.opaque, live, 0.5f, 0.0f), 1);
    CHECK(registry.get<PlayerAimComponent>(thing).yaw == PlayerAim::WrapAngle(start + 0.5f));
    CHECK_EQ(blocks.aim.kick(blocks.aim.opaque, stale, 0.1f, 0.0f), 0);
    CHECK_EQ(blocks.aim.fire(blocks.aim.opaque, stale, 1.0f), 0);
    CHECK_EQ(recoil.shots, 0u);
    CHECK_EQ(blocks.aim.kick(blocks.aim.opaque, live, 0.1f, 0.0f), 1);
    CHECK_EQ(blocks.aim.fire(blocks.aim.opaque, live, 1.0f), 1);
    CHECK_EQ(recoil.shots, 2u);
    float aimed[3] = {7, 7, 7};
    CHECK_EQ(blocks.aim.direction(blocks.aim.opaque, stale, aimed), 0);
    CHECK(aimed[0] == 7.0f && aimed[1] == 7.0f && aimed[2] == 7.0f);
    CHECK_EQ(blocks.aim.direction(blocks.aim.opaque, live, aimed), 1);
    CHECK_EQ(blocks.aim.spread(blocks.aim.opaque, stale, 0.1f, aimed), 0);
    CHECK_MSG(RandomService::Find(registry) == nullptr, "a refused spread draws nothing and makes no streams");
    CHECK_EQ(blocks.aim.spread(blocks.aim.opaque, live, 0.1f, aimed), 1);
    CHECK_EQ(RandomService::Get(registry).StreamCount(), std::size_t{1});

    // ---- 14.19: ragdolls ---------------------------------------------------------------------
    // The two queries read the component: a partial ragdoll is one that holds anchors.
    CHECK_EQ(blocks.ragdoll.isRagdoll(blocks.ragdoll.opaque, live), 0);
    registry.emplace<RagdollStateComponent>(thing).anchors.push_back(RagdollLink{});
    CHECK_EQ(blocks.ragdoll.isRagdoll(blocks.ragdoll.opaque, live), 1);
    CHECK_EQ(blocks.ragdoll.isRagdoll(blocks.ragdoll.opaque, stale), 0);
    CHECK_EQ(blocks.ragdoll.isRagdoll(blocks.ragdoll.opaque, 0), 0);
    CHECK_EQ(blocks.ragdoll.isPartial(blocks.ragdoll.opaque, live), 1);
    CHECK_EQ(blocks.ragdoll.isPartial(blocks.ragdoll.opaque, stale), 0);
    // Queued: a token that names nothing is refused and queues nothing; a live one queues one op, which this test does not apply.
    CHECK_EQ(blocks.ragdoll.activate(blocks.ragdoll.opaque, stale, nullptr, nullptr), 0);
    CHECK_EQ(blocks.ragdoll.activate(blocks.ragdoll.opaque, 0, nullptr, nullptr), 0);
    CHECK_EQ(blocks.ragdoll.deactivate(blocks.ragdoll.opaque, stale), 0);
    CHECK(queued != nullptr && queued->ragdolls.empty());
    CHECK_EQ(blocks.ragdoll.activate(blocks.ragdoll.opaque, live, nullptr, nullptr), 1);
    CHECK_EQ(blocks.ragdoll.deactivate(blocks.ragdoll.opaque, live), 1);
    CHECK(queued != nullptr && queued->ragdolls.size() == 2);
    CHECK_MSG(registry.all_of<RagdollStateComponent>(thing), "queued, not applied");
    registry.remove<RagdollStateComponent>(thing);

    // ---- 14.19: decals -----------------------------------------------------------------------
    SupersonicDecal mark{};
    mark.normal[1] = 1.0f;
    CHECK_EQ(blocks.decals.place(blocks.decals.opaque, &mark, nullptr, stale), 0);
    CHECK(queued != nullptr && queued->decals.empty());
    CHECK_EQ(blocks.decals.place(blocks.decals.opaque, &mark, nullptr, live), 1);
    CHECK_EQ(blocks.decals.place(blocks.decals.opaque, &mark, nullptr, 0), 1);
    CHECK(queued != nullptr && queued->decals.size() == 2);
    if (queued != nullptr && queued->decals.size() == 2) {
        CHECK_EQ(queued->decals[0].on, EntityIds::Of(registry, thing));
        CHECK(!queued->decals[0].world && queued->decals[1].world);
    }
    CHECK_MSG(registry.view<const DecalComponent>().empty(), "queued, not applied");

    // ---- 14.19: an effect's fog owner ----------------------------------------------------------
    // Both tokens: the effect must name something, and a named owner too (0 is no owner, which is a request of its own). Queued, not applied.
    const SupersonicScriptEffects& fx = blocks.effects;
    CHECK_EQ(fx.setOwner(fx.opaque, stale, live), 0);
    CHECK_EQ(fx.setOwner(fx.opaque, 0, live), 0);
    CHECK_EQ(fx.setOwner(fx.opaque, live, stale), 0);
    CHECK(queued != nullptr && queued->effectOwners.empty());
    CHECK_EQ(fx.setOwner(fx.opaque, live, live), 1);
    CHECK_EQ(fx.setOwner(fx.opaque, live, 0), 1);
    CHECK(queued != nullptr && queued->effectOwners.size() == 2);
    if (queued != nullptr && queued->effectOwners.size() == 2) {
        CHECK(queued->effectOwners[0].effect == EntityIds::Of(registry, thing) && queued->effectOwners[0].owner == EntityIds::Of(registry, thing));
        CHECK(queued->effectOwners[1].owner == EntityIds::kNone);
    }
    CHECK_MSG(!registry.all_of<FogOwnerComponent>(thing), "queued, not applied");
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

// --- the random block (14.3) --------------------------------------------------------------------------------

namespace {

// Three entities, written from a registry that numbers them, so a load gives them ids 1 to 3.
std::string numberedScene() {
    entt::registry authored;
    EntityIds::Attach(authored);
    for (int i = 0; i < 3; ++i) {
        const entt::entity entity = authored.create();
        authored.emplace<TransformComponent>(entity, glm::vec3(static_cast<float>(i), 0.0f, 0.0f));
        EntityIds::Assign(authored, entity);
    }
    return SceneSerializer::SerializeToString(authored);
}

} // namespace

static void testTheRandomBlockDrawsFromTheEnginesStreamsAndKeysTheEntityItself() {
    entt::registry registry;
    const entt::entity a = registry.create();
    const entt::entity b = registry.create();
    registry.emplace<TransformComponent>(a);
    registry.emplace<TransformComponent>(b);
    const SupersonicEntity tokenA = ScriptEngine::TokenOf(registry, a);   // numbers them: ids 1 and 2
    const SupersonicEntity tokenB = ScriptEngine::TokenOf(registry, b);
    CHECK_MSG(tokenA != 0 && tokenB != 0 && tokenA != tokenB, "the premise: both entities are numbered");

    ScriptEngine::RandomBinding bindA{&registry, a};
    ScriptEngine::RandomBinding bindB{&registry, b};
    const ScriptEngine::Blocks blocksA = ScriptEngine::MakeBlocks(registry, &bindA);
    const ScriptEngine::Blocks blocksB = ScriptEngine::MakeBlocks(registry, &bindB);
    const SupersonicScriptRandom& rngA = blocksA.rng;
    const SupersonicScriptRandom& rngB = blocksB.rng;

    // What the engine's own service gives, in a world of its own, from the same seed (0).
    RandomService expected;

    // SHARED (perEntity 0): both scripts draw the ONE stream of that name, so their draws interleave in it.
    CHECK_MSG(rngA.unit(rngA.opaque, "wind", 0) == expected.Stream("wind").Unit(), "the first shared draw is the stream's first");
    CHECK_MSG(rngB.unit(rngB.opaque, "wind", 0) == expected.Stream("wind").Unit(), "another script's draw is the stream's second");
    CHECK_MSG(rngA.unit(rngA.opaque, "wind", 0) == expected.Stream("wind").Unit(), "and the first script's next is the third");

    // PER ENTITY: each script draws the stream of the entity being updated, keyed by the ENGINE from that
    // entity's identity (its stable id), and the two are different streams.
    const uint64_t saltA = RandomService::EntitySalt(registry, a);
    const uint64_t saltB = RandomService::EntitySalt(registry, b);
    CHECK_MSG(saltA != saltB && saltA != 0 && saltB != 0, "two entities have two salts");
    const float ownA = rngA.unit(rngA.opaque, "jitter", 1);
    const float ownB = rngB.unit(rngB.opaque, "jitter", 1);
    CHECK_MSG(ownA == expected.Stream("jitter", saltA).Unit(), "perEntity draws the calling entity's own stream");
    CHECK_MSG(ownB == expected.Stream("jitter", saltB).Unit(), "and another entity draws its own");
    CHECK_MSG(ownA != ownB, "which are not the same numbers");
    CHECK_MSG(rngA.unit(rngA.opaque, "jitter", 1) == expected.Stream("jitter", saltA).Unit(),
              "an entity's own stream continues, whatever the other entity drew meanwhile");
    // The shared stream and the entity's own stream of the SAME name are two streams.
    CHECK_MSG(rngA.unit(rngA.opaque, "jitter", 0) == expected.Stream("jitter").Unit(), "the shared stream of that name is another");
    CHECK_MSG(RandomService::Get(registry).StreamCount() == 4, "wind, jitter shared, and two entities' own jitter");

    // The other three draws, through the same streams: the same numbers the stream's own calls give.
    RandomService mirror;
    CHECK_MSG(rngA.range(rngA.opaque, "r", 1, 2.0f, 6.0f) == mirror.Stream("r", saltA).Range(2.0f, 6.0f), "range");
    CHECK_MSG(rngA.range(rngA.opaque, "r", 1, 6.0f, 2.0f) == mirror.Stream("r", saltA).Range(6.0f, 2.0f), "range, the bounds the other way");
    CHECK_MSG(rngA.intRange(rngA.opaque, "i", 0, -5, 5) == mirror.Stream("i").IntRange(-5, 5), "intRange");
    CHECK_MSG(rngA.intRange(rngA.opaque, "i", 0, INT_MIN, INT_MAX) == mirror.Stream("i").IntRange(INT_MIN, INT_MAX), "intRange over all of int");
    CHECK_MSG(rngB.chance(rngB.opaque, "c", 1, 0.5f) == (mirror.Stream("c", saltB).Chance(0.5f) ? 1 : 0), "chance");

    // An empty range is not a draw, through the ABI too (the stream's state is what a hash sees).
    const uint64_t before = RandomService::Get(registry).Stream("e", saltA).State();
    CHECK_EQ(rngA.intRange(rngA.opaque, "e", 1, 7, 7), 7);
    CHECK_EQ(rngA.range(rngA.opaque, "e", 1, 3.0f, 3.0f), 3.0f);
    CHECK_MSG(RandomService::Get(registry).Stream("e", saltA).State() == before, "lo == hi draws nothing");
    // Chance always draws one, whatever p is.
    CHECK_EQ(rngA.chance(rngA.opaque, "e", 1, 0.0f), 0);
    CHECK_EQ(rngA.chance(rngA.opaque, "e", 1, 1.0f), 1);
    RandomStream twoDraws(before);
    twoDraws.NextU64();
    twoDraws.NextU64();
    CHECK_MSG(RandomService::Get(registry).Stream("e", saltA).State() == twoDraws.State(), "a chance always takes exactly one draw");

    // A null name is the empty name, and does not crash.
    CHECK_MSG(rngA.unit(rngA.opaque, nullptr, 0) == expected.Stream("").Unit(), "a null name is the empty name");

    // The service is in the registry's hash once drawn from, by the engine's own term.
    const uint64_t withStreams = StateHash::Compute(registry);
    RandomService::Get(registry).ResetStreams();
    CHECK_MSG(StateHash::Compute(registry) != withStreams, "the streams a script drew are in the state hash");

    // A block made with no binding has no world to draw in: it answers 0 and invents no service anywhere.
    entt::registry bare;
    const ScriptEngine::Blocks unbound = ScriptEngine::MakeBlocks(bare);
    CHECK_MSG(unbound.rng.opaque == nullptr, "no binding, no opaque");
    CHECK_EQ(unbound.rng.unit(unbound.rng.opaque, "x", 1), 0.0f);
    CHECK_EQ(unbound.rng.range(unbound.rng.opaque, "x", 1, 4.0f, 9.0f), 4.0f);
    CHECK_EQ(unbound.rng.intRange(unbound.rng.opaque, "x", 0, 3, 8), 3);
    CHECK_EQ(unbound.rng.chance(unbound.rng.opaque, "x", 0, 1.0f), 0);
    CHECK_MSG(RandomService::Find(bare) == nullptr, "and no RandomService was made");
}

static void testAPerEntityDrawIsKeyedByTheEntitysIdentityAndNotByTheTokenOrTheHandle() {
    // The mistake the engine derives the salt to make impossible. ctx->entityId is a token: the entity's id AND
    // the scene's generation, and the entity's handle carries a version, and both change with every scene load.
    // A salt taken from either would make a script's random numbers a function of how many scenes the process had
    // loaded. Registry A loads a scene once; registry B loads it three times, so both the generation and every
    // handle's version differ; the entity with the same id must draw the same numbers.
    const std::string text = numberedScene();
    entt::registry a;
    entt::registry b;
    CHECK_MSG(SceneSerializer::DeserializeFromString(a, text).ok, "A loads");
    for (int i = 0; i < 3; ++i) CHECK_MSG(SceneSerializer::DeserializeFromString(b, text).ok, "B loads");

    const entt::entity inA = EntityIds::Find(a, 1);
    const entt::entity inB = EntityIds::Find(b, 1);
    CHECK_MSG(inA != entt::null && inB != entt::null, "the entity with id 1 is in both");
    const SupersonicEntity tokenA = ScriptEngine::TokenOf(a, inA);
    const SupersonicEntity tokenB = ScriptEngine::TokenOf(b, inB);
    CHECK_MSG(tokenA != tokenB, "the premise: the tokens differ between the two registries (the scene generation)");
    CHECK_MSG(inA != inB, "and so do the handles (a version)");

    ScriptEngine::RandomBinding bindA{&a, inA};
    ScriptEngine::RandomBinding bindB{&b, inB};
    const ScriptEngine::Blocks blocksA = ScriptEngine::MakeBlocks(a, &bindA);
    const ScriptEngine::Blocks blocksB = ScriptEngine::MakeBlocks(b, &bindB);
    bool same = true;
    for (int i = 0; i < 16; ++i) {
        same = same && blocksA.rng.unit(blocksA.rng.opaque, "jitter", 1) == blocksB.rng.unit(blocksB.rng.opaque, "jitter", 1);
    }
    CHECK_MSG(same, "the same entity draws the same numbers in both, whatever the token and the handle");
    CHECK_MSG(StateHash::Compute(a) == StateHash::Compute(b), "and the two worlds hash the same");
}

// --- S5 step 0b: the ABI's spawn and destroy as they are before subtrees --------------------------------------------
//
// Nothing tested the script plugin's spawn or destroy path (searched tests/ and plugins/ for spawnPrefab, destroyEntity and
// ApplyPendingCommands: hits only in src/ and in the event suites, which destroy one entity). Both are queued by the script
// pass and applied inside the tick, and four properties of today's behaviour are about to be touched by S5, so they are pinned
// first, against the code as it is:
//
//  - at most 256 spawns are applied in a tick (a script spawning every frame by mistake must not fill memory);
//  - the root's position is overwritten with the one the script asked for, whatever the prefab was saved at;
//  - destroying a parent PROMOTES its children to roots, at the place they stood (S5 changes this one on purpose, and the
//    case that pins it is the one edited in that commit, with the reason beside it);
//  - the same entity queued twice, by two scripts, is destroyed and counted once.

namespace {

const char* g_spawnPath = "";
int g_spawnCount = 0;
float g_spawnAt[3] = {0.0f, 0.0f, 0.0f};

void spawnerScript(SupersonicScriptContext* ctx) {
    for (int i = 0; i < g_spawnCount; ++i) {
        ctx->world->spawnPrefab(ctx->world->opaque, g_spawnPath, g_spawnAt);
    }
}

size_t countTagged(entt::registry& registry, const char* tag) {
    size_t count = 0;
    for (const auto entity : registry.view<TagComponent>()) {
        if (registry.get<TagComponent>(entity).tag == tag) ++count;
    }
    return count;
}

} // namespace

// --- 14.7 (S3): raycastAll and overlap -----------------------------------------------------------------------

namespace {

struct QuerySeen {
    int all{-1}, capped{-1}, withTriggers{-1}, ignoring{-1}, masked{-1}, noMask{-1}, junkFlags{-1};
    int nullOut{-1}, noRoom{-1}, negativeRoom{-1}, nanDirection{-1}, zeroDirection{-1}, nanRange{-1}, inside{-1};
    SupersonicScriptRayHit hits[6];
    SupersonicScriptRayHit twoHits[2];
    SupersonicScriptRayHit triggerHits[6];
    SupersonicScriptRayHit ignoringHits[6];
    SupersonicScriptRayHit maskedHits[6];
    SupersonicScriptRayHit insideHits[6];
    SupersonicEntity sentinel[6];

    int sphere{-1}, capsule{-1}, capsuleCapped{-1}, box{-1}, triggersToo{-1}, ignored{-1}, junkKind{-1}, badRadius{-1};
    int nanCentre{-1}, overlapNullOut{-1}, overlapNoRoom{-1}, overlapNoShape{-1};
    int thinBox{-1}, junkKindInReach{-1}, negativeKindInReach{-1};
    int sphereUnused{-1}, capsuleUnused{-1}, boxUnused{-1};
    SupersonicEntity sphereUnusedFound[6], capsuleUnusedFound[6], boxUnusedFound[6];
    SupersonicEntity sphereFound[6], capsuleFound[6], capsuleOne[6], boxFound[6], triggersFound[6], ignoredFound[6];
    SupersonicEntity thinBoxFound[6];
};
QuerySeen g_query;
SupersonicEntity g_ignoreToken = 0;

void queryScript(SupersonicScriptContext* ctx) {
    const SupersonicScriptPhysics* p = ctx->physics;
    void* o = p->opaque;
    const float from[3] = {-5.0f, 0.5f, 0.0f};
    const float along[3] = {2.0f, 0.0f, 0.0f};   // not unit length, on purpose

    for (auto& h : g_query.hits) h = SupersonicScriptRayHit{};
    g_query.all = p->raycastAll(o, from, along, 100.0f, 0, SUPERSONIC_LAYERS_ALL, 0, g_query.hits, 6);
    g_query.capped = p->raycastAll(o, from, along, 100.0f, 0, SUPERSONIC_LAYERS_ALL, 0, g_query.twoHits, 2);
    g_query.withTriggers = p->raycastAll(o, from, along, 100.0f, 0, SUPERSONIC_LAYERS_ALL, SUPERSONIC_QUERY_TRIGGERS, g_query.triggerHits, 6);
    g_query.ignoring = p->raycastAll(o, from, along, 100.0f, g_ignoreToken, SUPERSONIC_LAYERS_ALL, 0, g_query.ignoringHits, 6);
    g_query.masked = p->raycastAll(o, from, along, 100.0f, 0, 1u, 0, g_query.maskedHits, 6);
    g_query.noMask = p->raycastAll(o, from, along, 100.0f, 0, 0u, 0, g_query.maskedHits, 6);
    g_query.junkFlags = p->raycastAll(o, from, along, 100.0f, 0, SUPERSONIC_LAYERS_ALL, 0x80u, g_query.maskedHits, 6);

    g_query.nullOut = p->raycastAll(o, from, along, 100.0f, 0, SUPERSONIC_LAYERS_ALL, 0, nullptr, 6);
    g_query.noRoom = p->raycastAll(o, from, along, 100.0f, 0, SUPERSONIC_LAYERS_ALL, 0, g_query.maskedHits, 0);
    g_query.negativeRoom = p->raycastAll(o, from, along, 100.0f, 0, SUPERSONIC_LAYERS_ALL, 0, g_query.maskedHits, -3);
    const float notANumber[3] = {std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f};
    const float nowhere[3] = {0.0f, 0.0f, 0.0f};
    g_query.nanDirection = p->raycastAll(o, from, notANumber, 100.0f, 0, SUPERSONIC_LAYERS_ALL, 0, g_query.maskedHits, 6);
    g_query.zeroDirection = p->raycastAll(o, from, nowhere, 100.0f, 0, SUPERSONIC_LAYERS_ALL, 0, g_query.maskedHits, 6);
    g_query.nanRange = p->raycastAll(o, from, along, std::numeric_limits<float>::quiet_NaN(), 0, SUPERSONIC_LAYERS_ALL, 0, g_query.maskedHits, 6);

    // Beginning inside the first box.
    const float within[3] = {0.0f, 0.5f, 0.0f};
    g_query.inside = p->raycastAll(o, within, along, 100.0f, 0, SUPERSONIC_LAYERS_ALL, 0, g_query.insideHits, 6);

    // ---- overlap ----
    SupersonicScriptShape shape{};
    shape.kind = SUPERSONIC_SHAPE_SPHERE;
    shape.centre[0] = 3.0f; shape.centre[1] = 0.5f;
    shape.radius = 0.2f;
    g_query.sphere = p->overlap(o, &shape, 0, SUPERSONIC_LAYERS_ALL, 0, g_query.sphereFound, 6);

    // A capsule lying along x (a quarter about z), radius 0.3 and 6 long over the whole row of boxes.
    shape = SupersonicScriptShape{};
    shape.kind = SUPERSONIC_SHAPE_CAPSULE;
    shape.centre[0] = 3.0f; shape.centre[1] = 0.5f;
    shape.rotation[2] = 1.5707963f;
    shape.radius = 0.3f;
    shape.height = 12.0f;
    g_query.capsule = p->overlap(o, &shape, 0, SUPERSONIC_LAYERS_ALL, 0, g_query.capsuleFound, 6);
    g_query.capsuleCapped = p->overlap(o, &shape, 0, SUPERSONIC_LAYERS_ALL, 0, g_query.capsuleOne, 1);
    g_query.triggersToo = p->overlap(o, &shape, 0, SUPERSONIC_LAYERS_ALL, SUPERSONIC_QUERY_TRIGGERS, g_query.triggersFound, 6);
    g_query.ignored = p->overlap(o, &shape, g_ignoreToken, SUPERSONIC_LAYERS_ALL, 0, g_query.ignoredFound, 6);

    shape = SupersonicScriptShape{};
    shape.kind = SUPERSONIC_SHAPE_BOX;
    shape.centre[0] = 6.0f; shape.centre[1] = 0.5f;
    shape.halfExtent[0] = 0.5f; shape.halfExtent[1] = 0.5f; shape.halfExtent[2] = 0.5f;
    g_query.box = p->overlap(o, &shape, 0, SUPERSONIC_LAYERS_ALL, 0, g_query.boxFound, 6);

    // A box is a box and not the sphere of its first half extent: a tall thin one standing on the second box, 0.1 into it
    // (a sphere of 0.1 about the same centre is a metre above it and finds nothing).
    shape = SupersonicScriptShape{};
    shape.kind = SUPERSONIC_SHAPE_BOX;
    shape.centre[0] = 3.0f; shape.centre[1] = 1.9f;
    shape.halfExtent[0] = 0.1f; shape.halfExtent[1] = 1.0f; shape.halfExtent[2] = 0.1f;
    g_query.thinBox = p->overlap(o, &shape, 0, SUPERSONIC_LAYERS_ALL, 0, g_query.thinBoxFound, 6);

    // The members a kind does not read are not read. Each shape below is one of the three above with every OTHER member set to
    // something that would change the answer if it were taken for one: a sphere with a long height, a half extent and a turn (a
    // capsule or a box by mistake finds more), a capsule with a tiny half extent (a box by mistake finds one), a box with a huge
    // radius and height (a sphere or a capsule by mistake finds everything).
    shape = SupersonicScriptShape{};
    shape.kind = SUPERSONIC_SHAPE_SPHERE;
    shape.centre[0] = 3.0f; shape.centre[1] = 0.5f;
    shape.radius = 0.2f;
    shape.height = 12.0f;
    shape.halfExtent[0] = shape.halfExtent[1] = shape.halfExtent[2] = 5.0f;
    shape.rotation[2] = 1.5707963f;
    g_query.sphereUnused = p->overlap(o, &shape, 0, SUPERSONIC_LAYERS_ALL, 0, g_query.sphereUnusedFound, 6);
    shape = SupersonicScriptShape{};
    shape.kind = SUPERSONIC_SHAPE_CAPSULE;
    shape.centre[0] = 3.0f; shape.centre[1] = 0.5f;
    shape.rotation[2] = 1.5707963f;
    shape.radius = 0.3f;
    shape.height = 12.0f;
    shape.halfExtent[0] = shape.halfExtent[1] = shape.halfExtent[2] = 0.01f;
    g_query.capsuleUnused = p->overlap(o, &shape, 0, SUPERSONIC_LAYERS_ALL, 0, g_query.capsuleUnusedFound, 6);
    shape = SupersonicScriptShape{};
    shape.kind = SUPERSONIC_SHAPE_BOX;
    shape.centre[0] = 6.0f; shape.centre[1] = 0.5f;
    shape.halfExtent[0] = 0.5f; shape.halfExtent[1] = 0.5f; shape.halfExtent[2] = 0.5f;
    shape.radius = 100.0f;
    shape.height = 100.0f;
    g_query.boxUnused = p->overlap(o, &shape, 0, SUPERSONIC_LAYERS_ALL, 0, g_query.boxUnusedFound, 6);

    // What it refuses.
    shape.kind = 9;
    g_query.junkKind = p->overlap(o, &shape, 0, SUPERSONIC_LAYERS_ALL, 0, g_query.sentinel, 6);
    // An unknown kind is nothing even where every member a sphere, a capsule or a box reads would find a collider: it is
    // never a guess at one of the three.
    shape = SupersonicScriptShape{};
    shape.kind = 9;
    shape.centre[0] = 3.0f; shape.centre[1] = 0.5f;
    shape.radius = 1.0f; shape.height = 4.0f;
    shape.halfExtent[0] = shape.halfExtent[1] = shape.halfExtent[2] = 1.0f;
    g_query.junkKindInReach = p->overlap(o, &shape, 0, SUPERSONIC_LAYERS_ALL, 0, g_query.sentinel, 6);
    shape.kind = -1;
    g_query.negativeKindInReach = p->overlap(o, &shape, 0, SUPERSONIC_LAYERS_ALL, 0, g_query.sentinel, 6);
    shape = SupersonicScriptShape{};
    shape.kind = SUPERSONIC_SHAPE_SPHERE;   // radius 0
    g_query.badRadius = p->overlap(o, &shape, 0, SUPERSONIC_LAYERS_ALL, 0, g_query.sentinel, 6);
    shape.radius = 1.0f;
    shape.centre[0] = std::numeric_limits<float>::quiet_NaN();
    g_query.nanCentre = p->overlap(o, &shape, 0, SUPERSONIC_LAYERS_ALL, 0, g_query.sentinel, 6);
    shape.centre[0] = 3.0f;
    g_query.overlapNullOut = p->overlap(o, &shape, 0, SUPERSONIC_LAYERS_ALL, 0, nullptr, 6);
    g_query.overlapNoRoom = p->overlap(o, &shape, 0, SUPERSONIC_LAYERS_ALL, 0, g_query.sentinel, 0);
    g_query.overlapNoShape = p->overlap(o, nullptr, 0, SUPERSONIC_LAYERS_ALL, 0, g_query.sentinel, 6);
}

} // namespace

static void testScriptSpawnAndDestroyThroughTheAbiAsItIsBeforeSubtrees() {
    registerProbes();
    ScriptRegistry::Get().Register("AbiSpawner", &spawnerScript, ScriptRegistry::Origin::Plugin);

    // A prefab saved at one place, to be spawned at another.
    const std::string prefab = "test_scriptabi_char_spawn_tmp.prefab";
    {
        entt::registry maker;
        const entt::entity crate = maker.create();
        maker.emplace<TagComponent>(crate, "CharCrate");
        maker.emplace<TransformComponent>(crate).position = glm::vec3(1.0f, 1.0f, 1.0f);
        CHECK(PrefabSerializer::SavePrefab(maker, crate, prefab).ok);
    }
    PrefabSerializer::ClearCache();

    // 300 spawn calls in one pass: 256 are applied, and each is where the script put it.
    {
        entt::registry registry;
        addScripted(registry, "AbiSpawner", glm::vec3(0.0f));
        g_spawnPath = prefab.c_str();
        g_spawnCount = 300;
        g_spawnAt[0] = 7.0f; g_spawnAt[1] = 8.0f; g_spawnAt[2] = 9.0f;

        size_t spawned = 0;
        ScriptEngine::Update(registry, 1.0f / 60.0f);
        ScriptEngine::ApplyPendingCommands(registry, &spawned);
        CHECK_EQ(spawned, size_t{256});
        CHECK_EQ(countTagged(registry, "CharCrate"), size_t{256});
        bool everyOneThere = true;
        for (const auto entity : registry.view<TagComponent>()) {
            if (registry.get<TagComponent>(entity).tag != "CharCrate") continue;
            const glm::vec3 at = registry.get<TransformComponent>(entity).position;
            everyOneThere = everyOneThere && at.x == 7.0f && at.y == 8.0f && at.z == 9.0f;
        }
        CHECK_MSG(everyOneThere, "the root's position is the one the script asked for, not the prefab's (1, 1, 1)");
    }

    // Destroying a parent promotes its children where they stood, and two scripts destroying one entity apply it once.
    {
        entt::registry registry;
        const entt::entity parent = registry.create();
        registry.emplace<TagComponent>(parent, "CharParent");
        registry.emplace<TransformComponent>(parent).position = glm::vec3(4.0f, 0.0f, 0.0f);
        const entt::entity child = registry.create();
        registry.emplace<TagComponent>(child, "CharChild");
        registry.emplace<TransformComponent>(child).position = glm::vec3(1.0f, 0.0f, 0.0f);
        registry.emplace<HierarchyComponent>(child, parent);
        TransformSystem::UpdateWorldTransforms(registry);

        g_target = ScriptEngine::TokenOf(registry, parent);
        addScripted(registry, "AbiDestroyer", glm::vec3(0.0f));
        addScripted(registry, "AbiDestroyer", glm::vec3(0.0f));

        size_t destroyed = 0;
        ScriptEngine::Update(registry, 1.0f / 60.0f);
        ScriptEngine::ApplyPendingCommands(registry, nullptr, &destroyed);
        CHECK_EQ(destroyed, size_t{2});   // the parent and its child, each once, however many scripts asked for the parent
        CHECK(!registry.valid(parent));
        // MOVED ON PURPOSE by card S5 (ABI 14.6), and the only assertion of this case that did. Before it the child survived its
        // parent, promoted to a root where it stood (and "world position 5" below said so); a destroy now takes the subtree, which
        // is what Unity and Godot do, and the old behaviour is the editor's "Delete (keep children)". The count of ONE entity the
        // destroy reports above is a count of scripts' targets only because this parent had no children it was told about.
        CHECK_MSG(!registry.valid(child), "a destroy takes the subtree: the child goes with its parent (it used to survive as a root)");
    }

    std::remove(prefab.c_str());
    PrefabSerializer::ClearCache();
    forgetProbes();
}


// --- S5 (ABI 14.6): spawn that answers, activation, a destroy that takes the subtree -------------------------------------------

namespace {

int g_activeValue = 0;
int g_activeSeen = -1;
SupersonicEntity g_spawnedToken = 0;
SupersonicEntity g_tokens[300];
int g_tokenCount = 0;

void activatorScript(SupersonicScriptContext* ctx) { ctx->world->setActive(ctx->world->opaque, g_target, g_activeValue); }
void switchOnScript(SupersonicScriptContext* ctx) { ctx->world->setActive(ctx->world->opaque, g_target, 1); }
void switchOffScript(SupersonicScriptContext* ctx) { ctx->world->setActive(ctx->world->opaque, g_target, 0); }
// ONE script's own two calls about one entity, in both orders (the queue's rule is order-independence across scripts, and it applies to one script's
// calls too: every switch-on before every switch-off, so neither order is "the last call wins").
void offThenOnScript(SupersonicScriptContext* ctx) {
    ctx->world->setActive(ctx->world->opaque, g_target, 0);
    ctx->world->setActive(ctx->world->opaque, g_target, 1);
}
void onThenOffScript(SupersonicScriptContext* ctx) {
    ctx->world->setActive(ctx->world->opaque, g_target, 1);
    ctx->world->setActive(ctx->world->opaque, g_target, 0);
}
void activeReaderScript(SupersonicScriptContext* ctx) { g_activeSeen = ctx->world->isActive(ctx->world->opaque, g_target); }
void switchOffAndDestroyScript(SupersonicScriptContext* ctx) {
    ctx->world->setActive(ctx->world->opaque, g_target, 0);
    ctx->world->destroyEntity(ctx->world->opaque, g_target);
}
void spawnExScript(SupersonicScriptContext* ctx) {
    g_spawnedToken = ctx->world->spawnPrefabEx(ctx->world->opaque, g_spawnPath, g_spawnAt);
}
void spawnManyExScript(SupersonicScriptContext* ctx) {
    g_tokenCount = 0;
    for (int i = 0; i < g_spawnCount && i < 300; ++i) {
        g_tokens[g_tokenCount++] = ctx->world->spawnPrefabEx(ctx->world->opaque, g_spawnPath, g_spawnAt);
    }
}
void spawnThenSwitchScript(SupersonicScriptContext* ctx) {
    g_spawnedToken = ctx->world->spawnPrefabEx(ctx->world->opaque, g_spawnPath, g_spawnAt);
    ctx->world->setActive(ctx->world->opaque, g_spawnedToken, 0);
}

void registerActivationProbes() {
    auto& scripts = ScriptRegistry::Get();
    scripts.Register("AbiActivator", &activatorScript, ScriptRegistry::Origin::Plugin);
    scripts.Register("AbiSwitchOn", &switchOnScript, ScriptRegistry::Origin::Plugin);
    scripts.Register("AbiSwitchOff", &switchOffScript, ScriptRegistry::Origin::Plugin);
    scripts.Register("AbiOffThenOn", &offThenOnScript, ScriptRegistry::Origin::Plugin);
    scripts.Register("AbiOnThenOff", &onThenOffScript, ScriptRegistry::Origin::Plugin);
    scripts.Register("AbiActiveReader", &activeReaderScript, ScriptRegistry::Origin::Plugin);
    scripts.Register("AbiSwitchOffAndDestroy", &switchOffAndDestroyScript, ScriptRegistry::Origin::Plugin);
    scripts.Register("AbiSpawnEx", &spawnExScript, ScriptRegistry::Origin::Plugin);
    scripts.Register("AbiSpawnManyEx", &spawnManyExScript, ScriptRegistry::Origin::Plugin);
    scripts.Register("AbiSpawnThenSwitch", &spawnThenSwitchScript, ScriptRegistry::Origin::Plugin);
}

std::string writePrefab(const char* name, entt::registry& maker, entt::entity root) {
    const std::string path = name;
    PrefabSerializer::SavePrefab(maker, root, path);
    PrefabSerializer::ClearCache();
    return path;
}

} // namespace

static void testSetActiveIsAppliedAtTheFrameBoundary() {
    registerProbes();
    registerActivationProbes();

    // Two scripts in one pass: A switches B off, B moves. Whichever runs first (pool order depends on how components were added),
    // B runs THIS pass - the request is queued, so no script sees a world another script changed - and is skipped from the next.
    for (const bool activatorFirst : {true, false}) {
        entt::registry registry;
        entt::entity target = entt::null;
        if (activatorFirst) {
            addScripted(registry, "AbiActivator", glm::vec3(0.0f));
            target = addScripted(registry, "AbiMover", glm::vec3(0.0f));
        } else {
            target = addScripted(registry, "AbiMover", glm::vec3(0.0f));
            addScripted(registry, "AbiActivator", glm::vec3(0.0f));
        }
        g_target = ScriptEngine::TokenOf(registry, target);
        g_activeValue = 0;

        tick(registry);
        CHECK_MSG(registry.get<TransformComponent>(target).position.x == 10.0f,
                  "the target still ran in the pass that switched it off: the request is applied at the boundary");
        CHECK_MSG(!Activation::IsActive(registry, target), "and is inactive after it");
        tick(registry);
        CHECK_MSG(registry.get<TransformComponent>(target).position.x == 10.0f, "and is skipped from the next pass");

        g_activeValue = 1;
        tick(registry);
        CHECK_MSG(Activation::IsActive(registry, target), "switched back on at the next boundary");
        CHECK_MSG(registry.get<TransformComponent>(target).position.x == 10.0f, "(it did not run in the pass that switched it on)");
        tick(registry);
        CHECK_MSG(registry.get<TransformComponent>(target).position.x == 20.0f, "and runs from the one after");
    }

    // isActive answers about the world as the pass began, whatever setActive calls the pass made.
    {
        entt::registry registry;
        addScripted(registry, "AbiActivator", glm::vec3(0.0f));
        addScripted(registry, "AbiActiveReader", glm::vec3(0.0f));
        const entt::entity target = addScripted(registry, "AbiMover", glm::vec3(0.0f));
        g_target = ScriptEngine::TokenOf(registry, target);
        g_activeValue = 0;
        g_activeSeen = -1;
        tick(registry);
        CHECK_MSG(g_activeSeen == 1, "isActive in the pass that queued the switch-off still reports active");
        tick(registry);
        CHECK_MSG(g_activeSeen == 0, "and reports inactive in the next");
        // A token that names nothing is not active.
        g_target = 0;
        tick(registry);
        CHECK_MSG(g_activeSeen == 0, "isActive of 0 is 0");
    }

    // Two scripts that DISAGREE about one entity resolve the same way in every pool order: every switch-on before every
    // switch-off, so the entity ends inactive (and neither asserts on a second emplace).
    for (const bool onFirst : {true, false}) {
        entt::registry registry;
        const entt::entity target = addScripted(registry, "AbiMover", glm::vec3(0.0f));
        if (onFirst) {
            addScripted(registry, "AbiSwitchOn", glm::vec3(0.0f));
            addScripted(registry, "AbiSwitchOff", glm::vec3(0.0f));
        } else {
            addScripted(registry, "AbiSwitchOff", glm::vec3(0.0f));
            addScripted(registry, "AbiSwitchOn", glm::vec3(0.0f));
        }
        g_target = ScriptEngine::TokenOf(registry, target);
        tick(registry);
        CHECK_MSG(!Activation::IsActive(registry, target), "two scripts disagreeing leave the entity inactive, whichever ran first");
        tick(registry);
        CHECK_MSG(!Activation::IsActive(registry, target), "and again the next pass, without asserting");
    }

    // The same rule holds for ONE script's own calls, and it is not "the last call wins": a script that releases a pooled entity and takes it
    // again in one pass (setActive(e, 0) then setActive(e, 1)) leaves it OFF, as does the reverse order. Pinned because it is a trap for a pool
    // that hands a just-released entity out again in the same pass (the header and the README say to hold it until the next pass).
    for (const char* script : {"AbiOffThenOn", "AbiOnThenOff"}) {
        for (const bool startOn : {true, false}) {
            entt::registry registry;
            const entt::entity target = addScripted(registry, "AbiMover", glm::vec3(0.0f));
            if (!startOn) Activation::SetActive(registry, target, false);
            addScripted(registry, script, glm::vec3(0.0f));
            g_target = ScriptEngine::TokenOf(registry, target);
            tick(registry);
            CHECK_MSG(!Activation::IsActive(registry, target),
                      std::string(script) + " on an entity that was " + (startOn ? "on" : "off") + ": every switch-on is applied before every switch-off, so it ends off");
        }
    }

    // A request for an entity that is destroyed in the same batch is harmless.
    {
        entt::registry registry;
        const entt::entity target = addScripted(registry, "AbiMover", glm::vec3(0.0f));
        addScripted(registry, "AbiSwitchOffAndDestroy", glm::vec3(0.0f));
        g_target = ScriptEngine::TokenOf(registry, target);
        tick(registry);
        CHECK(!registry.valid(target));
    }

    // setPosition then setActive in one pass places an interpolated entity and then switches it on: no slide in from the old place.
    {
        entt::registry registry;
        const entt::entity target = addScripted(registry, "AbiMover", glm::vec3(0.0f));
        registry.emplace<InterpolatedTransformComponent>(target);
        InterpolationSystem::BeginTick(registry);
        InterpolationSystem::EndTick(registry);
        InterpolationSystem::BeginTick(registry);
        InterpolationSystem::EndTick(registry);
        Activation::SetActive(registry, target, false);
        CHECK(registry.get<InterpolatedTransformComponent>(target).captured);
        g_target = ScriptEngine::TokenOf(registry, target);
        g_activeValue = 1;
        addScripted(registry, "AbiActivator", glm::vec3(0.0f));
        ScriptEngine::Update(registry, 1.0f / 60.0f);
        ScriptEngine::ApplyPendingCommands(registry);
        CHECK_MSG(!registry.get<InterpolatedTransformComponent>(target).captured,
                  "a script switching an entity on forgets that it was drawn where it was");
    }
    forgetProbes();
}

static void testSetActiveWithATokenOfAnotherSceneNamesNothing() {
    // A token is an id AND the scene's generation. Two registries that loaded the same numbered scene a different number of times
    // hold entities with the same ids and tokens that differ: a token of the one used on the other must not reach its entity.
    const std::string text = numberedScene();
    entt::registry a;
    entt::registry b;
    CHECK_MSG(SceneSerializer::DeserializeFromString(a, text).ok, "A loads");
    for (int i = 0; i < 3; ++i) CHECK_MSG(SceneSerializer::DeserializeFromString(b, text).ok, "B loads");
    const entt::entity inA = EntityIds::Find(a, 1);
    const entt::entity inB = EntityIds::Find(b, 1);
    CHECK_MSG(inA != entt::null && inB != entt::null, "the entity with id 1 is in both");
    if (inA == entt::null || inB == entt::null) return;
    const SupersonicEntity tokenA = ScriptEngine::TokenOf(a, inA);
    const SupersonicEntity tokenB = ScriptEngine::TokenOf(b, inB);
    CHECK_MSG(tokenA != tokenB && (tokenA & EntityIds::kMax) == (tokenB & EntityIds::kMax), "the premise: the same id under another generation");

    const ScriptEngine::Blocks blocksA = ScriptEngine::MakeBlocks(a);
    blocksA.world.setActive(blocksA.world.opaque, tokenB, 0);
    ScriptEngine::ApplyPendingCommands(a);
    CHECK_MSG(Activation::IsActive(a, inA), "another scene's token switched nothing off");
    blocksA.world.setActive(blocksA.world.opaque, tokenA, 0);
    ScriptEngine::ApplyPendingCommands(a);
    CHECK_MSG(!Activation::IsActive(a, inA), "its own token does (the control)");
}

static void testSpawnPrefabExReturnsTheTokenTheRootWillHave() {
    registerProbes();
    registerActivationProbes();

    entt::registry maker;
    const entt::entity crate = maker.create();
    maker.emplace<TagComponent>(crate, "ExCrate");
    maker.emplace<TransformComponent>(maker.create()).position = glm::vec3(0.0f);   // an unrelated entity: only `crate` is saved
    maker.emplace<TransformComponent>(crate).position = glm::vec3(1.0f, 1.0f, 1.0f);
    const std::string prefab = writePrefab("test_scriptabi_ex_spawn_tmp.prefab", maker, crate);

    g_spawnPath = prefab.c_str();
    g_spawnAt[0] = 4.0f; g_spawnAt[1] = 5.0f; g_spawnAt[2] = 6.0f;

    // One spawn: a token now, naming nothing until the boundary, then the root.
    {
        entt::registry registry;
        addScripted(registry, "AbiSpawnEx", glm::vec3(0.0f));
        g_spawnedToken = 0;
        ScriptEngine::Update(registry, 1.0f / 60.0f);
        CHECK_MSG(g_spawnedToken != 0, "spawnPrefabEx hands back a token");
        CHECK_MSG(ScriptEngine::EntityOf(registry, g_spawnedToken) == entt::null,
                  "which names nothing before the boundary: the entity does not exist yet");
        size_t spawned = 0;
        ScriptEngine::ApplyPendingCommands(registry, &spawned);
        CHECK_EQ(spawned, size_t{1});
        const entt::entity root = ScriptEngine::EntityOf(registry, g_spawnedToken);
        CHECK_MSG(root != entt::null && registry.get<TagComponent>(root).tag == "ExCrate",
                  "and names the spawned root after it");
        CHECK_MSG(root != entt::null && registry.get<TransformComponent>(root).position == glm::vec3(4.0f, 5.0f, 6.0f),
                  "placed where the script asked");
        CHECK_MSG(ScriptEngine::TokenOf(registry, root) == g_spawnedToken, "and the token is the one the entity has now");
    }

    // 300 calls: 256 are accepted and distinct, the rest answer 0 (a refusal, never a promise).
    {
        entt::registry registry;
        addScripted(registry, "AbiSpawnManyEx", glm::vec3(0.0f));
        g_spawnCount = 300;
        ScriptEngine::Update(registry, 1.0f / 60.0f);
        int accepted = 0;
        bool distinct = true;
        for (int i = 0; i < g_tokenCount; ++i) {
            if (g_tokens[i] != 0) ++accepted;
            for (int j = 0; j < i; ++j) distinct = distinct && (g_tokens[i] == 0 || g_tokens[i] != g_tokens[j]);
        }
        CHECK_EQ(accepted, 256);
        CHECK_MSG(distinct, "every token is its own");
        CHECK_MSG(g_tokens[256] == 0 && g_tokens[299] == 0, "past the cap the answer is 0");
        size_t spawned = 0;
        ScriptEngine::ApplyPendingCommands(registry, &spawned);
        CHECK_EQ(spawned, size_t{256});
        bool all = true;
        for (int i = 0; i < 256; ++i) all = all && ScriptEngine::EntityOf(registry, g_tokens[i]) != entt::null;
        CHECK_MSG(all, "and every token that was given names its entity afterwards");
    }

    // Reproducible: two fresh registries running the same script hand out the same tokens, in the same order.
    {
        SupersonicEntity first[5]{};
        for (int run = 0; run < 2; ++run) {
            entt::registry registry;
            addScripted(registry, "AbiSpawnManyEx", glm::vec3(0.0f));
            g_spawnCount = 5;
            ScriptEngine::Update(registry, 1.0f / 60.0f);
            ScriptEngine::ApplyPendingCommands(registry);
            for (int i = 0; i < 5; ++i) {
                if (run == 0) first[i] = g_tokens[i];
                else CHECK_MSG(g_tokens[i] == first[i], "a second run of the same script is given the same tokens");
            }
        }
    }

    // A spawn whose prefab is missing was promised a token and delivers nothing: it names nothing for good.
    {
        entt::registry registry;
        addScripted(registry, "AbiSpawnEx", glm::vec3(0.0f));
        g_spawnPath = "no_such_prefab_for_s5.prefab";
        ScriptEngine::Update(registry, 1.0f / 60.0f);
        const SupersonicEntity promised = g_spawnedToken;
        size_t spawned = 7;
        ScriptEngine::ApplyPendingCommands(registry, &spawned);
        CHECK_EQ(spawned, size_t{0});
        CHECK_MSG(promised != 0 && ScriptEngine::EntityOf(registry, promised) == entt::null, "the token of a failed spawn names nothing");
        g_spawnPath = prefab.c_str();
    }

    // No path: refused with 0.
    {
        entt::registry registry;
        addScripted(registry, "AbiSpawnEx", glm::vec3(0.0f));
        g_spawnPath = nullptr;
        g_spawnedToken = 99;
        ScriptEngine::Update(registry, 1.0f / 60.0f);
        CHECK_MSG(g_spawnedToken == 0, "a null path is refused with 0");
        g_spawnPath = prefab.c_str();
    }

    // The token of a spawn can be handed straight to setActive in the same pass: the entity is created switched ON and then off,
    // in call order of the queue (spawns first, then activations), so what the script sees next tick is an inactive entity.
    {
        entt::registry registry;
        addScripted(registry, "AbiSpawnThenSwitch", glm::vec3(0.0f));
        ScriptEngine::Update(registry, 1.0f / 60.0f);
        ScriptEngine::ApplyPendingCommands(registry);
        const entt::entity root = ScriptEngine::EntityOf(registry, g_spawnedToken);
        CHECK_MSG(root != entt::null && !Activation::IsActive(registry, root),
                  "a token returned by spawnPrefabEx names the entity the same boundary creates, so setActive reaches it");
    }

    // A TREE prefab: the token is the root's, and the children follow it.
    {
        entt::registry tree;
        const entt::entity root = tree.create();
        tree.emplace<TagComponent>(root, "ExRoot");
        tree.emplace<TransformComponent>(root);
        const entt::entity arm = tree.create();
        tree.emplace<TagComponent>(arm, "ExArm");
        tree.emplace<TransformComponent>(arm);
        tree.emplace<HierarchyComponent>(arm, root);
        const std::string treePrefab = writePrefab("test_scriptabi_ex_tree_tmp.prefab", tree, root);
        g_spawnPath = treePrefab.c_str();
        entt::registry registry;
        addScripted(registry, "AbiSpawnEx", glm::vec3(0.0f));
        ScriptEngine::Update(registry, 1.0f / 60.0f);
        ScriptEngine::ApplyPendingCommands(registry);
        const entt::entity top = ScriptEngine::EntityOf(registry, g_spawnedToken);
        CHECK_MSG(top != entt::null && registry.get<TagComponent>(top).tag == "ExRoot", "the token names the root of a tree");
        size_t arms = 0;
        for (const entt::entity e : registry.view<HierarchyComponent>()) {
            if (registry.get<HierarchyComponent>(e).parent == top) ++arms;
        }
        CHECK_EQ(arms, size_t{1});
        std::remove(treePrefab.c_str());
    }

    std::remove(prefab.c_str());
    PrefabSerializer::ClearCache();
    forgetProbes();
}

static void testDestroyEntityRemovesTheWholeSubtree() {
    registerProbes();
    registerActivationProbes();

    // A root with two children and a grandchild, and a bystander: destroying the root takes the four of them and not the bystander.
    {
        entt::registry registry;
        const auto make = [&registry](const char* tag, entt::entity parent) {
            const entt::entity e = registry.create();
            registry.emplace<TagComponent>(e, tag);
            registry.emplace<TransformComponent>(e);
            if (parent != entt::null) registry.emplace<HierarchyComponent>(e, parent);
            return e;
        };
        const entt::entity root = make("Root", entt::null);
        const entt::entity left = make("Left", root);
        make("Right", root);
        make("Leaf", left);
        const entt::entity bystander = make("Bystander", entt::null);
        g_target = ScriptEngine::TokenOf(registry, root);
        addScripted(registry, "AbiDestroyer", glm::vec3(0.0f));
        size_t destroyed = 0;
        ScriptEngine::Update(registry, 1.0f / 60.0f);
        ScriptEngine::ApplyPendingCommands(registry, nullptr, &destroyed);
        CHECK_EQ(destroyed, size_t{4});
        CHECK(!registry.valid(root) && !registry.valid(left));
        CHECK(registry.valid(bystander));
        size_t left_over = 0;
        for (const entt::entity e : registry.view<TagComponent>()) {
            const std::string& tag = registry.get<TagComponent>(e).tag;
            if (tag == "Root" || tag == "Left" || tag == "Right" || tag == "Leaf") ++left_over;
        }
        CHECK_MSG(left_over == 0, "no entity of the subtree is left, as a root or otherwise");
    }

    // Two roots and a descendant of one, queued together and the descendant BEFORE its root: each entity goes once.
    {
        entt::registry registry;
        const entt::entity a = registry.create();
        registry.emplace<TransformComponent>(a);
        const entt::entity a1 = registry.create();
        registry.emplace<TransformComponent>(a1);
        registry.emplace<HierarchyComponent>(a1, a);
        const entt::entity b = registry.create();
        registry.emplace<TransformComponent>(b);
        ScriptEngine::PendingCommands& queue = registry.ctx().emplace<ScriptEngine::PendingCommands>();
        queue.destroys = {a1, b, a, b};
        size_t destroyed = 0;
        ScriptEngine::ApplyPendingCommands(registry, nullptr, &destroyed);
        CHECK_EQ(destroyed, size_t{3});
        CHECK(!registry.valid(a) && !registry.valid(a1) && !registry.valid(b));
    }

    // Every entity of the subtree that has an id gets its ENTITY_DESTROYED event, in id order, once.
    {
        entt::registry registry;
        EntityIds::Attach(registry);
        const entt::entity root = registry.create();
        registry.emplace<TransformComponent>(root);
        const entt::entity child = registry.create();
        registry.emplace<TransformComponent>(child);
        registry.emplace<HierarchyComponent>(child, root);
        EntityIds::Assign(registry, root);
        EntityIds::Assign(registry, child);
        const EntityIds::Id rootId = EntityIds::Of(registry, root);
        const EntityIds::Id childId = EntityIds::Of(registry, child);
        g_target = ScriptEngine::TokenOf(registry, root);
        addScripted(registry, "AbiDestroyer", glm::vec3(0.0f));
        EventQueue::BeginTick(registry);
        ScriptEngine::Update(registry, 1.0f / 60.0f);
        ScriptEngine::ApplyPendingCommands(registry);
        const auto& pending = EventQueue::Pending(registry);
        CHECK_EQ(pending.size(), size_t{2});
        if (pending.size() == 2) {
            CHECK(pending[0].kind == EventQueue::kEntityDestroyed && pending[1].kind == EventQueue::kEntityDestroyed);
            const std::vector<EntityIds::Id> ids = {pending[0].source, pending[1].source};
            CHECK_MSG((ids[0] == std::min(rootId, childId) && ids[1] == std::max(rootId, childId)),
                      "one event per destroyed entity, the child's too, in id order");
        }
        EventQueue::EndTick(registry);
    }

    // Ids in the OTHER order from the walk's (the child holds the lower id, the walk lists the root first) and the same entity queued
    // three ways: still one event for each, ascending by id. Without the sort the events follow the walk, and without the dedupe
    // the root's is emitted twice.
    {
        entt::registry registry;
        EntityIds::Attach(registry);
        const entt::entity root = registry.create();
        registry.emplace<TransformComponent>(root);
        const entt::entity child = registry.create();
        registry.emplace<TransformComponent>(child);
        registry.emplace<HierarchyComponent>(child, root);
        EntityIds::Assign(registry, child);
        EntityIds::Assign(registry, root);
        const EntityIds::Id rootId = EntityIds::Of(registry, root);
        const EntityIds::Id childId = EntityIds::Of(registry, child);
        CHECK_MSG(childId < rootId, "the premise: the child holds the lower id");
        ScriptEngine::PendingCommands& queue = registry.ctx().emplace<ScriptEngine::PendingCommands>();
        queue.destroys = {root, child, root};
        EventQueue::BeginTick(registry);
        ScriptEngine::ApplyPendingCommands(registry);
        const auto& pending = EventQueue::Pending(registry);
        CHECK_EQ(pending.size(), size_t{2});
        if (pending.size() == 2) {
            CHECK_MSG(pending[0].source == childId && pending[1].source == rootId, "ascending by id, whatever order they were queued or walked in");
        }
        EventQueue::EndTick(registry);
    }
    forgetProbes();
}

static void testTheNewWorldSlotsRefuseWhatTheyCannotName() {
    entt::registry registry;
    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry);
    const float at[3] = {0.0f, 0.0f, 0.0f};

    // A registry nothing has put in use for ids: handing out a token for a spawn puts it in use, and the token is not the 0 of a refusal.
    CHECK_MSG(!EntityIds::InUse(registry), "the premise: no id has been handed out here");
    const SupersonicEntity token = blocks.world.spawnPrefabEx(blocks.world.opaque, "nothing.prefab", at);
    CHECK_MSG(token != 0 && EntityIds::InUse(registry), "a spawn can be named in a registry that was not in use, and now is");

    // No registry behind the pointer: refused quietly.
    CHECK_MSG(blocks.world.spawnPrefabEx(nullptr, "nothing.prefab", at) == 0, "spawnPrefabEx with no registry is a refusal");
    blocks.world.setActive(nullptr, token, 0);
    CHECK_MSG(blocks.world.isActive(nullptr, token) == 0, "isActive with no registry says no");

    // The ids have run out: the spawn cannot be named, so it is not queued.
    entt::registry spent;
    EntityIds::Attach(spent);
    const entt::entity last = spent.create();
    CHECK_MSG(EntityIds::AssignExact(spent, last, EntityIds::kMax), "the premise: kMax is taken, so none is left");
    const ScriptEngine::Blocks spentBlocks = ScriptEngine::MakeBlocks(spent);
    CHECK_MSG(spentBlocks.world.spawnPrefabEx(spentBlocks.world.opaque, "nothing.prefab", at) == 0, "with no id left a spawn is refused");
    const auto* queue = spent.ctx().find<ScriptEngine::PendingCommands>();
    CHECK_MSG(queue == nullptr || queue->spawns.empty(), "and nothing is queued for it");
}

static void testDestroyOrderGivesTheSameEntityIndicesInTwoRuns() {
    // The state hash is seeded by an entity's index when it has no stable id, and EnTT hands a freed index to the next entity
    // made, so the ORDER a script's destroys are applied in decides what the next spawn is called. Two fresh registries run
    // the same script of spawns and subtree destroys and must hash the same at every tick, spawns that reuse freed indices
    // included. (Not a pin of a value: a function of the registry's state, which two runs share.)
    registerProbes();
    registerActivationProbes();

    entt::registry maker;
    const entt::entity root = maker.create();
    maker.emplace<TagComponent>(root, "Crate");
    maker.emplace<TransformComponent>(root);
    const entt::entity kid = maker.create();
    maker.emplace<TagComponent>(kid, "CrateKid");
    maker.emplace<TransformComponent>(kid);
    maker.emplace<HierarchyComponent>(kid, root);
    const std::string prefab = writePrefab("test_scriptabi_order_tmp.prefab", maker, root);

    const auto run = [&prefab](std::vector<uint64_t>& hashes) {
        entt::registry registry;
        for (int i = 0; i < 3; ++i) {
            const entt::entity e = registry.create();
            registry.emplace<TransformComponent>(e).position = glm::vec3(static_cast<float>(i), 0.0f, 0.0f);
        }
        g_spawnPath = prefab.c_str();
        g_spawnAt[0] = g_spawnAt[1] = g_spawnAt[2] = 1.0f;
        g_spawnCount = 3;
        addScripted(registry, "AbiSpawnManyEx", glm::vec3(0.0f));
        for (int tickNumber = 0; tickNumber < 4; ++tickNumber) {
            tick(registry);
            hashes.push_back(StateHash::Compute(registry));
            if (tickNumber == 1) {
                // Destroy the first spawned crate with its child, then the next tick's spawns reuse the freed indices.
                g_target = g_tokens[0];
                auto* existing = registry.ctx().find<ScriptEngine::PendingCommands>();
                ScriptEngine::PendingCommands& queue = existing != nullptr ? *existing : registry.ctx().emplace<ScriptEngine::PendingCommands>();
                queue.destroys.push_back(ScriptEngine::EntityOf(registry, g_target));
            }
        }
    };
    std::vector<uint64_t> first;
    std::vector<uint64_t> second;
    run(first);
    run(second);
    CHECK_EQ(first.size(), size_t{4});
    CHECK_MSG(first == second, "the same script from a fresh registry hashes the same at every tick, after the freed indices are reused");
    std::remove(prefab.c_str());
    PrefabSerializer::ClearCache();
    forgetProbes();
}

static void testRaycastAllAndOverlapThroughTheScriptAbi() {
    // The sizes and offsets a plugin reads and writes by, at run time as well as in the header's own pins (which a
    // build of the header proves and nothing here can fail without a change to the header).
    CHECK_EQ(sizeof(SupersonicScriptRayHit), size_t{40});
    CHECK_EQ(offsetof(SupersonicScriptRayHit, point), size_t{0});
    CHECK_EQ(offsetof(SupersonicScriptRayHit, normal), size_t{12});
    CHECK_EQ(offsetof(SupersonicScriptRayHit, distance), size_t{24});
    CHECK_EQ(offsetof(SupersonicScriptRayHit, flags), size_t{28});
    CHECK_EQ(offsetof(SupersonicScriptRayHit, entity), size_t{32});
    CHECK_EQ(sizeof(SupersonicScriptShape), size_t{48});
    CHECK_EQ(offsetof(SupersonicScriptShape, kind), size_t{0});
    CHECK_EQ(offsetof(SupersonicScriptShape, centre), size_t{4});
    CHECK_EQ(offsetof(SupersonicScriptShape, rotation), size_t{16});
    CHECK_EQ(offsetof(SupersonicScriptShape, radius), size_t{28});
    CHECK_EQ(offsetof(SupersonicScriptShape, height), size_t{32});
    CHECK_EQ(offsetof(SupersonicScriptShape, halfExtent), size_t{36});
    CHECK_EQ(sizeof(SupersonicScriptPhysics), size_t{17} * sizeof(void*));
    CHECK_EQ(offsetof(SupersonicScriptPhysics, raycastAll), size_t{7} * sizeof(void*));
    CHECK_EQ(offsetof(SupersonicScriptPhysics, overlap), size_t{8} * sizeof(void*));
    CHECK_EQ(SUPERSONIC_QUERY_TRIGGERS, 1u);
    CHECK_EQ(SUPERSONIC_LAYERS_ALL, 0xFFFFFFFFu);
    CHECK_EQ(SUPERSONIC_HIT_STARTS_INSIDE, 1u);
    CHECK_EQ(SUPERSONIC_HIT_TRIGGER, 2u);
    CHECK_EQ(SUPERSONIC_SHAPE_SPHERE, 0);
    CHECK_EQ(SUPERSONIC_SHAPE_CAPSULE, 1);
    CHECK_EQ(SUPERSONIC_SHAPE_BOX, 2);

    // A zero-initialised block is inert: its three new pointers are null, as the old ones are.
    SupersonicScriptPhysics inert{};
    CHECK(inert.raycastAll == nullptr && inert.overlap == nullptr && inert.shapeCast == nullptr);

    // A row of boxes along +x at y = 0.5, a trigger between the first two, and a script that asks the world about them
    // from inside the pass, as a plugin does.
    entt::registry registry;
    const entt::entity first = addBox(registry, glm::vec3(0.0f, 0.5f, 0.0f));
    const entt::entity second = addBox(registry, glm::vec3(3.0f, 0.5f, 0.0f));
    const entt::entity third = addBox(registry, glm::vec3(6.0f, 0.5f, 0.0f));
    const entt::entity trigger = addBox(registry, glm::vec3(1.5f, 0.5f, 0.0f));
    registry.get<BoxColliderComponent>(trigger).size = glm::vec3(0.4f);
    registry.get<BoxColliderComponent>(trigger).isTrigger = true;
    registry.get<BoxColliderComponent>(third).layer = 2u;
    addScripted(registry, "AbiQuery", glm::vec3(0.0f, 20.0f, 0.0f));

    ScriptRegistry::Get().Register("AbiQuery", &queryScript, ScriptRegistry::Origin::Plugin);
    g_query = QuerySeen{};
    g_ignoreToken = ScriptEngine::TokenOf(registry, first);
    CHECK(g_ignoreToken != 0);
    tick(registry);
    ScriptRegistry::Get().UnregisterPluginScripts();

    const SupersonicEntity tokens[] = {ScriptEngine::TokenOf(registry, first), ScriptEngine::TokenOf(registry, second),
                                       ScriptEngine::TokenOf(registry, third), ScriptEngine::TokenOf(registry, trigger)};

    // raycastAll: the three solids, nearest first, a trigger not among them. From x = -5 the front faces are 4.5, 7.5 and
    // 10.5 away, and the direction was twice unit length.
    CHECK_EQ(g_query.all, 3);
    if (g_query.all == 3) {
        const float distances[] = {4.5f, 7.5f, 10.5f};
        for (int i = 0; i < 3; ++i) {
            CHECK_NEAR(g_query.hits[i].distance, distances[i]);
            CHECK_NEAR(g_query.hits[i].point[0], -5.0f + distances[i]);
            CHECK_NEAR(g_query.hits[i].point[1], 0.5f);
            CHECK_NEAR(g_query.hits[i].normal[0], -1.0f);
            CHECK_EQ(g_query.hits[i].flags, 0u);
        }
        CHECK_EQ(g_query.hits[0].entity, tokens[0]);
        CHECK_EQ(g_query.hits[1].entity, tokens[1]);
        CHECK_EQ(g_query.hits[2].entity, tokens[2]);
    }

    // The cut is the NEAREST two. Triggers only when asked for, and flagged. An ignored token is skipped. A mask of layer 1
    // leaves out the third (layer 2); a mask of 0 sees nothing; flag bits that are not known are ignored.
    CHECK_EQ(g_query.capped, 2);
    if (g_query.capped == 2) CHECK(g_query.twoHits[0].entity == tokens[0] && g_query.twoHits[1].entity == tokens[1]);
    CHECK_EQ(g_query.withTriggers, 4);
    if (g_query.withTriggers == 4) {
        CHECK_EQ(g_query.triggerHits[1].entity, tokens[3]);
        CHECK_EQ(g_query.triggerHits[1].flags, uint32_t{SUPERSONIC_HIT_TRIGGER});
        CHECK_NEAR(g_query.triggerHits[1].distance, 6.3f);
        CHECK_EQ(g_query.triggerHits[0].flags, 0u);
    }
    CHECK_EQ(g_query.ignoring, 2);
    if (g_query.ignoring == 2) CHECK(g_query.ignoringHits[0].entity == tokens[1] && g_query.ignoringHits[1].entity == tokens[2]);
    CHECK_EQ(g_query.masked, 2);
    CHECK_EQ(g_query.noMask, 0);
    CHECK_EQ(g_query.junkFlags, 3);

    // What it tolerates and refuses: no output array, no room, a NaN, a zero direction, a NaN range. Nothing is written.
    CHECK_EQ(g_query.nullOut, 0);
    CHECK_EQ(g_query.noRoom, 0);
    CHECK_EQ(g_query.negativeRoom, 0);
    CHECK_EQ(g_query.nanDirection, 0);
    CHECK_EQ(g_query.zeroDirection, 0);
    CHECK_EQ(g_query.nanRange, 0);

    // A ray that begins inside the first box reports it first, at distance 0, flagged.
    CHECK(g_query.inside >= 1);
    if (g_query.inside >= 1) {
        CHECK_EQ(g_query.insideHits[0].entity, tokens[0]);
        CHECK_NEAR(g_query.insideHits[0].distance, 0.0f);
        CHECK_EQ(g_query.insideHits[0].flags & SUPERSONIC_HIT_STARTS_INSIDE, SUPERSONIC_HIT_STARTS_INSIDE);
        CHECK_NEAR(g_query.insideHits[0].normal[0], -1.0f);
    }

    // overlap: a small sphere at the second box finds it alone; a long capsule lying across the row finds all three solids
    // (a trigger only when asked), in the engine's order, the first `capacity` of them; a box finds the third; an ignored
    // token is left out.
    CHECK_EQ(g_query.sphere, 1);
    if (g_query.sphere == 1) CHECK_EQ(g_query.sphereFound[0], tokens[1]);
    CHECK_EQ(g_query.capsule, 3);
    if (g_query.capsule == 3) {
        std::vector<SupersonicEntity> found(g_query.capsuleFound, g_query.capsuleFound + 3);
        std::sort(found.begin(), found.end());
        std::vector<SupersonicEntity> expected = {tokens[0], tokens[1], tokens[2]};
        std::sort(expected.begin(), expected.end());
        CHECK(found == expected);
    }
    CHECK_EQ(g_query.capsuleCapped, 1);
    if (g_query.capsuleCapped == 1 && g_query.capsule == 3) CHECK_EQ(g_query.capsuleOne[0], g_query.capsuleFound[0]);
    CHECK_EQ(g_query.triggersToo, 4);
    CHECK_EQ(g_query.ignored, 2);
    if (g_query.ignored == 2) {
        CHECK(g_query.ignoredFound[0] != tokens[0] && g_query.ignoredFound[1] != tokens[0]);
    }
    CHECK_EQ(g_query.box, 1);
    if (g_query.box == 1) CHECK_EQ(g_query.boxFound[0], tokens[2]);
    CHECK_EQ(g_query.thinBox, 1);
    if (g_query.thinBox == 1) CHECK_EQ(g_query.thinBoxFound[0], tokens[1]);

    // The members a kind does not read change nothing: the same answers as the plain shapes above.
    CHECK_EQ(g_query.sphereUnused, 1);
    if (g_query.sphereUnused == 1) CHECK_EQ(g_query.sphereUnusedFound[0], tokens[1]);
    CHECK_EQ(g_query.capsuleUnused, 3);
    if (g_query.capsuleUnused == 3) {
        std::vector<SupersonicEntity> found(g_query.capsuleUnusedFound, g_query.capsuleUnusedFound + 3);
        std::sort(found.begin(), found.end());
        std::vector<SupersonicEntity> expected = {tokens[0], tokens[1], tokens[2]};
        std::sort(expected.begin(), expected.end());
        CHECK(found == expected);
    }
    CHECK_EQ(g_query.boxUnused, 1);
    if (g_query.boxUnused == 1) CHECK_EQ(g_query.boxUnusedFound[0], tokens[2]);

    // And refuses what it cannot answer: an unknown kind, a radius of 0, a NaN, no array, no room, no shape.
    CHECK_EQ(g_query.junkKind, 0);
    CHECK_EQ(g_query.junkKindInReach, 0);
    CHECK_EQ(g_query.negativeKindInReach, 0);
    CHECK_EQ(g_query.sentinel[0], SupersonicEntity{0});   // and nothing was written for any of them
    CHECK_EQ(g_query.badRadius, 0);
    CHECK_EQ(g_query.nanCentre, 0);
    CHECK_EQ(g_query.overlapNullOut, 0);
    CHECK_EQ(g_query.overlapNoRoom, 0);
    CHECK_EQ(g_query.overlapNoShape, 0);
}

// --- 14.7 (X1): shapeCast ---------------------------------------------------------------------------------

namespace {

struct CastSeen {
    int hit{-1}, ignoring{-1}, masked{-1}, noMask{-1}, overlapping{-1}, skipped{-1}, miss{-1}, trigger{-1}, triggerSeen{-1};
    int nullShape{-1}, nullMotion{-1}, nullOut{-1}, zeroMotion{-1}, nanMotion{-1}, nanShape{-1}, junkKind{-1}, badRadius{-1}, junkFlags{-1};
    int capsule{-1}, box{-1};
    SupersonicScriptShapeHit first, second, masks, inside, skippedHit, triggerHit, capsuleHit, boxHit, junk;
};
CastSeen g_cast;

void castScript(SupersonicScriptContext* ctx) {
    const SupersonicScriptPhysics* p = ctx->physics;
    void* o = p->opaque;
    SupersonicScriptShape sphere{};
    sphere.kind = SUPERSONIC_SHAPE_SPHERE;
    sphere.centre[0] = -5.0f; sphere.centre[1] = 0.5f;
    sphere.radius = 0.5f;
    const float along[3] = {20.0f, 0.0f, 0.0f};

    g_cast.hit = p->shapeCast(o, &sphere, along, 0, SUPERSONIC_LAYERS_ALL, 0, &g_cast.first);
    g_cast.ignoring = p->shapeCast(o, &sphere, along, g_ignoreToken, SUPERSONIC_LAYERS_ALL, 0, &g_cast.second);
    g_cast.masked = p->shapeCast(o, &sphere, along, 0, 2u, 0, &g_cast.masks);
    g_cast.noMask = p->shapeCast(o, &sphere, along, 0, 0u, 0, &g_cast.junk);
    g_cast.junkFlags = p->shapeCast(o, &sphere, along, 0, SUPERSONIC_LAYERS_ALL, 0x80u, &g_cast.junk);

    // A miss: the same shape cast the other way, and one that stops short.
    const float away[3] = {-20.0f, 0.0f, 0.0f};
    g_cast.miss = p->shapeCast(o, &sphere, away, 0, SUPERSONIC_LAYERS_ALL, 0, &g_cast.junk);

    // The trigger, between the first two boxes: invisible until asked for.
    SupersonicScriptShape probe = sphere;
    probe.centre[0] = 1.0f; probe.centre[1] = 3.0f; probe.centre[2] = 0.0f;
    const float down[3] = {0.0f, -10.0f, 0.0f};
    probe.centre[0] = 1.5f;
    g_cast.trigger = p->shapeCast(o, &probe, down, 0, SUPERSONIC_LAYERS_ALL, 0, &g_cast.triggerHit);
    g_cast.triggerSeen = p->shapeCast(o, &probe, down, 0, SUPERSONIC_LAYERS_ALL, SUPERSONIC_QUERY_TRIGGERS, &g_cast.triggerHit);

    // Beginning inside the first box (0.1 deep in its +x face... the shape is at its middle): reported at fraction 0, or skipped.
    SupersonicScriptShape buried = sphere;
    buried.centre[0] = 0.0f;
    g_cast.overlapping = p->shapeCast(o, &buried, along, 0, SUPERSONIC_LAYERS_ALL, 0, &g_cast.inside);
    g_cast.skipped = p->shapeCast(o, &buried, along, 0, SUPERSONIC_LAYERS_ALL, SUPERSONIC_QUERY_SKIP_INITIAL_OVERLAP, &g_cast.skippedHit);

    // A capsule and a box (rotation in Euler radians).
    SupersonicScriptShape capsule{};
    capsule.kind = SUPERSONIC_SHAPE_CAPSULE;
    capsule.centre[0] = -5.0f; capsule.centre[1] = 0.5f;
    capsule.radius = 0.4f;
    capsule.height = 1.6f;
    g_cast.capsule = p->shapeCast(o, &capsule, along, 0, SUPERSONIC_LAYERS_ALL, 0, &g_cast.capsuleHit);
    SupersonicScriptShape box{};
    box.kind = SUPERSONIC_SHAPE_BOX;
    box.centre[0] = -5.0f; box.centre[1] = 0.5f;
    box.halfExtent[0] = 0.3f; box.halfExtent[1] = 0.3f; box.halfExtent[2] = 0.3f;
    g_cast.box = p->shapeCast(o, &box, along, 0, SUPERSONIC_LAYERS_ALL, 0, &g_cast.boxHit);

    // What it refuses: no shape, no motion, no output, a zero motion, a NaN, an unknown kind, a radius of 0.
    SupersonicScriptShapeHit scratch;
    g_cast.nullShape = p->shapeCast(o, nullptr, along, 0, SUPERSONIC_LAYERS_ALL, 0, &scratch);
    g_cast.nullMotion = p->shapeCast(o, &sphere, nullptr, 0, SUPERSONIC_LAYERS_ALL, 0, &scratch);
    g_cast.nullOut = p->shapeCast(o, &sphere, along, 0, SUPERSONIC_LAYERS_ALL, 0, nullptr);
    const float nowhere[3] = {0.0f, 0.0f, 0.0f};
    g_cast.zeroMotion = p->shapeCast(o, &sphere, nowhere, 0, SUPERSONIC_LAYERS_ALL, 0, &scratch);
    const float notANumber[3] = {std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f};
    g_cast.nanMotion = p->shapeCast(o, &sphere, notANumber, 0, SUPERSONIC_LAYERS_ALL, 0, &scratch);
    SupersonicScriptShape bad = sphere;
    bad.centre[1] = std::numeric_limits<float>::quiet_NaN();
    g_cast.nanShape = p->shapeCast(o, &bad, along, 0, SUPERSONIC_LAYERS_ALL, 0, &scratch);
    bad = sphere;
    bad.kind = 99;
    g_cast.junkKind = p->shapeCast(o, &bad, along, 0, SUPERSONIC_LAYERS_ALL, 0, &scratch);
    bad = sphere;
    bad.radius = 0.0f;
    g_cast.badRadius = p->shapeCast(o, &bad, along, 0, SUPERSONIC_LAYERS_ALL, 0, &scratch);
}

} // namespace

static void testShapeCastThroughTheScriptAbi() {
    CHECK_EQ(sizeof(SupersonicScriptShapeHit), size_t{48});
    CHECK_EQ(offsetof(SupersonicScriptShapeHit, point), size_t{0});
    CHECK_EQ(offsetof(SupersonicScriptShapeHit, normal), size_t{12});
    CHECK_EQ(offsetof(SupersonicScriptShapeHit, distance), size_t{24});
    CHECK_EQ(offsetof(SupersonicScriptShapeHit, fraction), size_t{28});
    CHECK_EQ(offsetof(SupersonicScriptShapeHit, penetration), size_t{32});
    CHECK_EQ(offsetof(SupersonicScriptShapeHit, flags), size_t{36});
    CHECK_EQ(offsetof(SupersonicScriptShapeHit, entity), size_t{40});
    CHECK_EQ(offsetof(SupersonicScriptPhysics, shapeCast), size_t{9} * sizeof(void*));
    CHECK_EQ(SUPERSONIC_QUERY_SKIP_INITIAL_OVERLAP, 2u);
    CHECK_EQ(SUPERSONIC_SHAPE_HIT_STARTS_OVERLAPPING, 1u);
    CHECK_EQ(SUPERSONIC_SHAPE_HIT_TRIGGER, 2u);
    CHECK_EQ(SUPERSONIC_SHAPE_HIT_NOT_CONVERGED, 4u);

    // The same row of boxes as the query case (x = 0, 3, 6 at y = 0.5, a trigger between the first two), and a script that casts from inside the pass.
    entt::registry registry;
    const entt::entity first = addBox(registry, glm::vec3(0.0f, 0.5f, 0.0f));
    const entt::entity second = addBox(registry, glm::vec3(3.0f, 0.5f, 0.0f));
    const entt::entity third = addBox(registry, glm::vec3(6.0f, 0.5f, 0.0f));
    const entt::entity trigger = addBox(registry, glm::vec3(1.5f, 0.5f, 0.0f));
    registry.get<BoxColliderComponent>(trigger).size = glm::vec3(0.4f);
    registry.get<BoxColliderComponent>(trigger).isTrigger = true;
    registry.get<BoxColliderComponent>(third).layer = 2u;
    addScripted(registry, "AbiCast", glm::vec3(0.0f, 20.0f, 0.0f));

    ScriptRegistry::Get().Register("AbiCast", &castScript, ScriptRegistry::Origin::Plugin);
    g_cast = CastSeen{};
    g_ignoreToken = ScriptEngine::TokenOf(registry, first);
    CHECK(g_ignoreToken != 0);
    tick(registry);
    ScriptRegistry::Get().UnregisterPluginScripts();

    const SupersonicEntity tokens[] = {ScriptEngine::TokenOf(registry, first), ScriptEngine::TokenOf(registry, second),
                                       ScriptEngine::TokenOf(registry, third), ScriptEngine::TokenOf(registry, trigger)};

    // A sphere of 0.5 from x = -5 meets the first box's face (x = -0.5) when its centre is 0.5 short of it: a travel of 4, a fraction of 0.2 of 20.
    CHECK_EQ(g_cast.hit, 1);
    if (g_cast.hit == 1) {
        CHECK_NEAR(g_cast.first.distance, 4.0f);
        CHECK_NEAR(g_cast.first.fraction, 0.2f);
        CHECK_NEAR(g_cast.first.normal[0], -1.0f);
        CHECK_NEAR(g_cast.first.normal[1], 0.0f);
        CHECK_NEAR(g_cast.first.point[0], -0.5f);
        CHECK_NEAR(g_cast.first.point[1], 0.5f);
        CHECK_NEAR(g_cast.first.penetration, 0.0f);
        CHECK_EQ(g_cast.first.flags, 0u);
        CHECK_EQ(g_cast.first.entity, tokens[0]);
    }
    // An ignored token is passed; a mask of layer 2 sees only the third box (6 - 0.5 = 5.5 and a centre at 5 gives a travel of 10); a mask of 0 nothing; junk flags are ignored.
    CHECK_EQ(g_cast.ignoring, 1);
    if (g_cast.ignoring == 1) {
        CHECK_EQ(g_cast.second.entity, tokens[1]);
        CHECK_NEAR(g_cast.second.distance, 7.0f);
    }
    CHECK_EQ(g_cast.masked, 1);
    if (g_cast.masked == 1) {
        CHECK_EQ(g_cast.masks.entity, tokens[2]);
        CHECK_NEAR(g_cast.masks.distance, 10.0f);
    }
    CHECK_EQ(g_cast.noMask, 0);
    CHECK_EQ(g_cast.junkFlags, 1);
    CHECK_EQ(g_cast.miss, 0);

    // The trigger volume (0.4 across, at x = 1.5, y = 0.5) from above: nothing until asked for, and then flagged. The shape is at y = 3 with radius 0.5,
    // so it meets the trigger's top (y = 0.7) after a travel of 3 - 0.5 - 0.7 = 1.8.
    CHECK_EQ(g_cast.trigger, 0);
    CHECK_EQ(g_cast.triggerSeen, 1);
    if (g_cast.triggerSeen == 1) {
        CHECK_EQ(g_cast.triggerHit.entity, tokens[3]);
        CHECK_EQ(g_cast.triggerHit.flags & SUPERSONIC_SHAPE_HIT_TRIGGER, SUPERSONIC_SHAPE_HIT_TRIGGER);
        CHECK_NEAR(g_cast.triggerHit.distance, 1.8f);
    }

    // Begun inside the first box: fraction 0, flagged, the way out; or skipped, and the second box is the answer (its face is at 2.5, so a centre of 2 is a travel of 2).
    CHECK_EQ(g_cast.overlapping, 1);
    if (g_cast.overlapping == 1) {
        CHECK_EQ(g_cast.inside.entity, tokens[0]);
        CHECK_NEAR(g_cast.inside.fraction, 0.0f);
        CHECK_EQ(g_cast.inside.flags & SUPERSONIC_SHAPE_HIT_STARTS_OVERLAPPING, SUPERSONIC_SHAPE_HIT_STARTS_OVERLAPPING);
        CHECK(g_cast.inside.penetration > 0.4f);
    }
    CHECK_EQ(g_cast.skipped, 1);
    if (g_cast.skipped == 1) {
        CHECK_EQ(g_cast.skippedHit.entity, tokens[1]);
        CHECK_EQ(g_cast.skippedHit.flags & SUPERSONIC_SHAPE_HIT_STARTS_OVERLAPPING, 0u);
        CHECK_NEAR(g_cast.skippedHit.distance, 2.0f);
    }

    // A capsule (r 0.4) and a box (0.3 half) meet the same face: their centres stop 0.4 and 0.3 short of x = -0.5.
    CHECK_EQ(g_cast.capsule, 1);
    if (g_cast.capsule == 1) CHECK_NEAR(g_cast.capsuleHit.distance, 4.1f);
    CHECK_EQ(g_cast.box, 1);
    if (g_cast.box == 1) CHECK_NEAR(g_cast.boxHit.distance, 4.2f);

    // What it refuses.
    CHECK_EQ(g_cast.nullShape, 0);
    CHECK_EQ(g_cast.nullMotion, 0);
    CHECK_EQ(g_cast.nullOut, 0);
    CHECK_EQ(g_cast.zeroMotion, 0);
    CHECK_EQ(g_cast.nanMotion, 0);
    CHECK_EQ(g_cast.nanShape, 0);
    CHECK_EQ(g_cast.junkKind, 0);
    CHECK_EQ(g_cast.badRadius, 0);
}

// --- the widgets block (14.11) ----------------------------------------------
//
// The block is only function pointers into the engine, so what a plugin sees is what these call: values read and written, a change heard for exactly one tick (and not by
// the script that made it), the writes of setEnabled, setFocus, setNavigation, setUiScale and setImage, and what every call does with a token that names nothing. A script
// run through ScriptEngine::Update shows the same in the order a tick takes them, and a replay of a recording is held to hand it the same values and changes whatever
// the live pointer did in between.

namespace {

entt::entity addToggleWidget(entt::registry& registry, int group, bool checked) {
    const entt::entity entity = registry.create();
    auto& toggle = registry.emplace<UIToggleComponent>(entity);
    toggle.group = group;
    toggle.checked = checked;
    return entity;
}

entt::entity addSliderWidget(entt::registry& registry, float value, float minValue, float maxValue, float step) {
    const entt::entity entity = registry.create();
    auto& slider = registry.emplace<UISliderComponent>(entity);
    slider.minValue = minValue;
    slider.maxValue = maxValue;
    slider.step = step;
    slider.value = value;
    return entity;
}

}  // namespace

// A context object of the registry, made when it is not there: a case that reads what a call should have left stands on
// an assertion, not on a null dereference, when the call did nothing.
template <typename T>
static T& ctxOf(entt::registry& registry) {
    if (T* found = registry.ctx().find<T>()) return *found;
    return registry.ctx().emplace<T>();
}

static void testTheWidgetsBlockReadsAndWritesATogglesValue() {
    entt::registry registry;
    const entt::entity box = addToggleWidget(registry, 0, false);
    const entt::entity slider = addSliderWidget(registry, 0.5f, 0.0f, 1.0f, 0.0f);
    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry);
    const SupersonicScriptWidgets& w = blocks.widgets;
    const SupersonicEntity boxToken = ScriptEngine::TokenOf(registry, box);
    const SupersonicEntity sliderToken = ScriptEngine::TokenOf(registry, slider);

    CHECK_EQ(w.isChecked(w.opaque, boxToken), 0);
    w.setChecked(w.opaque, boxToken, 1);
    CHECK_EQ(w.isChecked(w.opaque, boxToken), 1);
    CHECK_MSG(registry.get<UIToggleComponent>(box).checked, "setChecked wrote the toggle");
    w.setChecked(w.opaque, boxToken, 0);
    CHECK_EQ(w.isChecked(w.opaque, boxToken), 0);
    w.setChecked(w.opaque, boxToken, 7);
    CHECK_EQ(w.isChecked(w.opaque, boxToken), 1);   // anything but zero is checked

    // A script's own write is nobody's change: no latch is set, so the script is not told about its own write a tick later.
    CHECK_MSG(!registry.get<UIToggleComponent>(box).changedPending, "a script's own write sets no change latch");

    // A disabled toggle is still written by a script (a game sets what a player cannot).
    registry.get<UIToggleComponent>(box).enabled = false;
    w.setChecked(w.opaque, boxToken, 0);
    CHECK_EQ(w.isChecked(w.opaque, boxToken), 0);
    registry.get<UIToggleComponent>(box).visible = false;
    w.setChecked(w.opaque, boxToken, 1);
    CHECK_EQ(w.isChecked(w.opaque, boxToken), 1);   // and one that is not visible still has its value

    // A radio group: checking one unchecks the others; unchecking one only unchecks it; unchecking one that is not checked changes nothing.
    const entt::entity a = addToggleWidget(registry, 3, true);
    const entt::entity b = addToggleWidget(registry, 3, false);
    const entt::entity c = addToggleWidget(registry, 3, false);
    const entt::entity elsewhere = addToggleWidget(registry, 4, true);
    const SupersonicEntity aToken = ScriptEngine::TokenOf(registry, a);
    const SupersonicEntity bToken = ScriptEngine::TokenOf(registry, b);
    const SupersonicEntity cToken = ScriptEngine::TokenOf(registry, c);
    const SupersonicEntity elsewhereToken = ScriptEngine::TokenOf(registry, elsewhere);
    w.setChecked(w.opaque, bToken, 1);
    CHECK_MSG(w.isChecked(w.opaque, aToken) == 0 && w.isChecked(w.opaque, bToken) == 1 && w.isChecked(w.opaque, cToken) == 0, "checking a radio unchecks its group");
    CHECK_EQ(w.isChecked(w.opaque, elsewhereToken), 1);   // another group is not touched
    w.setChecked(w.opaque, bToken, 0);
    CHECK_MSG(w.isChecked(w.opaque, aToken) == 0 && w.isChecked(w.opaque, bToken) == 0 && w.isChecked(w.opaque, cToken) == 0, "unchecking the checked one leaves none");
    w.setChecked(w.opaque, cToken, 0);
    CHECK_EQ(w.isChecked(w.opaque, cToken), 0);

    // A slider: its value in its own range, clamped and snapped as a drag would be, a NaN the minimum.
    CHECK_EQ(w.getValue(w.opaque, sliderToken), 0.5f);
    w.setValue(w.opaque, sliderToken, 0.75f);
    CHECK_EQ(w.getValue(w.opaque, sliderToken), 0.75f);
    w.setValue(w.opaque, sliderToken, 5.0f);
    CHECK_EQ(w.getValue(w.opaque, sliderToken), 1.0f);
    w.setValue(w.opaque, sliderToken, -3.0f);
    CHECK_EQ(w.getValue(w.opaque, sliderToken), 0.0f);
    w.setValue(w.opaque, sliderToken, 0.6f);
    w.setValue(w.opaque, sliderToken, std::numeric_limits<float>::quiet_NaN());
    CHECK_EQ(w.getValue(w.opaque, sliderToken), 0.0f);
    CHECK_MSG(!registry.get<UISliderComponent>(slider).changedPending, "a script's own write to a slider sets no change latch");

    const entt::entity stepped = addSliderWidget(registry, 0.0f, 0.0f, 10.0f, 2.0f);
    const SupersonicEntity steppedToken = ScriptEngine::TokenOf(registry, stepped);
    w.setValue(w.opaque, steppedToken, 7.2f);
    CHECK_EQ(w.getValue(w.opaque, steppedToken), 8.0f);   // snapped to the step
    registry.get<UISliderComponent>(stepped).enabled = false;
    w.setValue(w.opaque, steppedToken, 4.0f);
    CHECK_EQ(w.getValue(w.opaque, steppedToken), 4.0f);   // a disabled slider is still written by a script

    // What each call is about: a toggle is not a slider and a slider is not a toggle.
    CHECK_EQ(w.getValue(w.opaque, boxToken), 0.0f);
    CHECK_EQ(w.isChecked(w.opaque, sliderToken), 0);
    w.setValue(w.opaque, boxToken, 1.0f);
    w.setChecked(w.opaque, sliderToken, 1);
    CHECK_MSG(registry.get<UIToggleComponent>(box).checked && registry.get<UISliderComponent>(slider).value == 0.0f, "a write of the other kind changes nothing");
    CHECK_EQ(w.wasChanged(w.opaque, boxToken), 0);
}

static void testTheWidgetsBlocksChangeIsTheTicksAndNeverTheScriptsOwnWrite() {
    entt::registry registry;
    const entt::entity box = addToggleWidget(registry, 0, false);
    const entt::entity slider = addSliderWidget(registry, 0.2f, 0.0f, 1.0f, 0.0f);
    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry);
    const SupersonicScriptWidgets& w = blocks.widgets;
    const SupersonicEntity boxToken = ScriptEngine::TokenOf(registry, box);
    const SupersonicEntity sliderToken = ScriptEngine::TokenOf(registry, slider);
    const auto changed = [&](SupersonicEntity token) { return w.wasChanged(w.opaque, token); };

    // The frame moves both: nothing has ticked, so nothing is heard yet.
    UIInput::ActivateToggle(registry, box);
    UIInput::SetSliderValue(registry, slider, 0.9f, true);
    CHECK_MSG(changed(boxToken) == 0 && changed(sliderToken) == 0, "a change the frame made is not this tick's until a tick takes it");
    UIInput::BeginTickClicks(registry);
    CHECK_MSG(changed(boxToken) == 1 && changed(sliderToken) == 1, "the first tick after the change hears it");
    UIInput::BeginTickClicks(registry);
    CHECK_MSG(changed(boxToken) == 0 && changed(sliderToken) == 0, "and the next does not: exactly one tick");

    // A script's own write is nobody's change.
    w.setChecked(w.opaque, boxToken, 0);
    w.setValue(w.opaque, sliderToken, 0.1f);
    UIInput::BeginTickClicks(registry);
    CHECK_MSG(changed(boxToken) == 0 && changed(sliderToken) == 0, "a value a script wrote is not a change it is told about");

    // A change made while nothing ticks (a pause menu, the editor) is dropped and does not fire when play resumes.
    UIInput::ActivateToggle(registry, box);
    UIInput::SetSliderValue(registry, slider, 0.7f, true);
    UIInput::DiscardPendingClicks(registry);
    UIInput::BeginTickClicks(registry);
    CHECK_MSG(changed(boxToken) == 0 && changed(sliderToken) == 0, "a change made while paused is discarded, not delivered at resume");

    // A radio group tells BOTH members: the one that lost the check and the one that gained it.
    const entt::entity a = addToggleWidget(registry, 1, true);
    const entt::entity b = addToggleWidget(registry, 1, false);
    const entt::entity c = addToggleWidget(registry, 1, false);
    const SupersonicEntity aToken = ScriptEngine::TokenOf(registry, a);
    const SupersonicEntity bToken = ScriptEngine::TokenOf(registry, b);
    const SupersonicEntity cToken = ScriptEngine::TokenOf(registry, c);
    UIInput::ActivateToggle(registry, b);
    UIInput::BeginTickClicks(registry);
    CHECK_MSG(changed(aToken) == 1 && changed(bToken) == 1 && changed(cToken) == 0, "the radio that lost the check hears it as well; a bystander does not");

    // A replayed tick takes the edge from the recording and never from the live pointer.
    UIInput::ActivateToggle(registry, box);   // the watcher clicks while a recording plays
    std::vector<Input::UiValue> recorded = UIInput::ValuesThisTick(registry);
    for (Input::UiValue& value : recorded) value.changed = false;
    UIInput::BeginReplayedTickValues(registry, recorded);
    CHECK_MSG(changed(boxToken) == 0, "a replayed tick whose recording says no change reports none, whatever the live pointer did");
    UIInput::BeginTickClicks(registry);
    CHECK_MSG(changed(boxToken) == 0, "and the live click was not left to fire on the tick after it");
    for (Input::UiValue& value : recorded) value.changed = value.key == recorded.front().key;
    UIInput::BeginReplayedTickValues(registry, recorded);
    CHECK_MSG(changed(boxToken) + changed(sliderToken) + changed(aToken) + changed(bToken) + changed(cToken) == 1, "a replayed edge is reported on the one tick that has it");

    // A token that names nothing, and an entity that is neither, hear nothing.
    CHECK_EQ(changed(0), 0);
    const entt::entity plain = registry.create();
    CHECK_EQ(changed(ScriptEngine::TokenOf(registry, plain)), 0);
}

// 14.19's setNavigationOptions: each bit is its setting's value, the times are written and clamped, a refused record writes nothing, `enabled` and the ring's look are never touched, and Stop gives back what
// Play found.
static void testTheWidgetsBlockWritesTheNavigationOptions() {
    entt::registry registry;
    registry.emplace<TransformComponent>(registry.create());
    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry);
    const SupersonicScriptWidgets& w = blocks.widgets;
    const auto settings = [&] { return registry.ctx().find<UICanvas::UINavigationSettings>(); };

    SupersonicNavigationOptions options{};
    options.flags = 0x10u;
    CHECK_EQ(w.setNavigationOptions(w.opaque, &options), 0);
    options.flags = 0u;
    options.repeatDelay = std::numeric_limits<float>::infinity();
    CHECK_EQ(w.setNavigationOptions(w.opaque, &options), 0);
    options.repeatDelay = 0.0f;
    options.repeatInterval = std::numeric_limits<float>::quiet_NaN();
    CHECK_EQ(w.setNavigationOptions(w.opaque, &options), 0);
    CHECK_EQ(w.setNavigationOptions(w.opaque, nullptr), 0);
    options.repeatInterval = 0.1f;
    CHECK_EQ(w.setNavigationOptions(nullptr, &options), 0);
    CHECK_MSG(settings() == nullptr, "a refused record makes no settings");

    UICanvas::UINavigationSettings mine;
    mine.enabled = true;
    mine.ringThickness = 7.0f;
    registry.ctx().insert_or_assign(mine);
    const auto applied = [&](unsigned int flags) {
        SupersonicNavigationOptions o{flags, 0.25f, 0.05f};
        CHECK_EQ(w.setNavigationOptions(w.opaque, &o), 1);
    };
    for (const unsigned int bit : {0u, SUPERSONIC_NAV_WRAP, SUPERSONIC_NAV_CAPTURE_GAME_INPUT, SUPERSONIC_NAV_LEFT_STICK, SUPERSONIC_NAV_TEXT_FIELDS}) {
        applied(bit);
        const auto* s = settings();
        CHECK_MSG(s->wrap == (bit == SUPERSONIC_NAV_WRAP) && s->captureGameInput == (bit == SUPERSONIC_NAV_CAPTURE_GAME_INPUT) && s->leftStick == (bit == SUPERSONIC_NAV_LEFT_STICK) &&
                      s->textFields == (bit == SUPERSONIC_NAV_TEXT_FIELDS),
                  "each bit is its own setting's value, the rest cleared: " + std::to_string(bit));
        CHECK_EQ(s->repeatDelay, 0.25f);
        CHECK_EQ(s->repeatInterval, 0.05f);
        CHECK_MSG(s->enabled && s->ringThickness == 7.0f, "navigation on or off and the ring are the game's");
    }
    SupersonicNavigationOptions negative{SUPERSONIC_NAV_DEFAULT_FLAGS, -1.0f, -2.0f};
    CHECK_EQ(w.setNavigationOptions(w.opaque, &negative), 1);
    CHECK(settings()->repeatDelay == 0.0f && settings()->repeatInterval == 0.0f && settings()->captureGameInput && !settings()->wrap);

    PlayMode play;
    CHECK(play.Play(registry).ok);
    const ScriptEngine::Blocks running = ScriptEngine::MakeBlocks(registry);
    SupersonicNavigationOptions stick{SUPERSONIC_NAV_LEFT_STICK | SUPERSONIC_NAV_WRAP, 0.5f, 0.2f};
    CHECK_EQ(running.widgets.setNavigationOptions(running.widgets.opaque, &stick), 1);
    CHECK(settings()->leftStick && settings()->wrap);
    CHECK(play.Stop(registry).ok);
    CHECK_MSG(!settings()->leftStick && !settings()->wrap && settings()->repeatDelay == 0.0f && settings()->enabled, "Stop gives back what Play found");
}

// What a script writes with setNavigation and setUiScale lives in the registry's context (UINavigationSettings, UIScaleSettings): in no scene and in no snapshot, so Stop's
// restore of the scene left it where the play session put it, and the editor, and the next Play, started from the last run's navigation and scale.
static void testStopGivesBackTheNavigationAndTheScaleAScriptSetDuringPlay() {
    entt::registry registry;
    registry.emplace<TransformComponent>(registry.create());   // something to snapshot

    // A game that made neither: whatever the script made in Play is gone at Stop, and the registry has no settings again.
    PlayMode bare;
    CHECK(bare.Play(registry).ok);
    {
        const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry);
        blocks.widgets.setNavigation(blocks.widgets.opaque, 1);
        blocks.widgets.setUiScale(blocks.widgets.opaque, 1.75f);
    }
    CHECK_MSG(registry.ctx().find<UICanvas::UINavigationSettings>() != nullptr && registry.ctx().find<UICanvas::UIScaleSettings>() != nullptr, "the premise: the script made both");
    CHECK(bare.Stop(registry).ok);
    CHECK_MSG(registry.ctx().find<UICanvas::UINavigationSettings>() == nullptr && registry.ctx().find<UICanvas::UIScaleSettings>() == nullptr,
              "Stop leaves no navigation and no scale settings where the game had none");

    // A game that had its own (a reference size, wrap, a ring colour): a script's writes are undone and nothing else is.
    {
        UICanvas::UIScaleSettings scale;
        scale.mode = UICanvas::UIScaleSettings::Mode::Shrink;
        scale.referenceHeight = 720.0f;
        scale.userScale = 1.25f;
        registry.ctx().insert_or_assign(scale);
        UICanvas::UINavigationSettings navigation;
        navigation.enabled = false;
        navigation.wrap = true;
        navigation.ringThickness = 5.0f;
        registry.ctx().insert_or_assign(navigation);
    }
    PlayMode game;
    CHECK(game.Play(registry).ok);
    {
        const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry);
        blocks.widgets.setNavigation(blocks.widgets.opaque, 1);
        blocks.widgets.setUiScale(blocks.widgets.opaque, 2.0f);
        // A pause and a resume in between are not a Stop.
        game.Pause();
        game.Play(registry);
        CHECK_EQ(blocks.widgets.uiScale(blocks.widgets.opaque), 2.0f);
    }
    CHECK(game.Stop(registry).ok);
    const auto* navigation = registry.ctx().find<UICanvas::UINavigationSettings>();
    const auto* scale = registry.ctx().find<UICanvas::UIScaleSettings>();
    CHECK_MSG(navigation != nullptr && !navigation->enabled && navigation->wrap && navigation->ringThickness == 5.0f, "Stop gives back the navigation settings the game had before Play");
    CHECK_MSG(scale != nullptr && scale->userScale == 1.25f && scale->mode == UICanvas::UIScaleSettings::Mode::Shrink && scale->referenceHeight == 720.0f,
              "and the scale settings, the game's own fields included");

    // Settings changed while NOT playing are the editor's and survive a Stop that was never preceded by a Play.
    registry.ctx().get<UICanvas::UIScaleSettings>().userScale = 1.5f;
    CHECK(game.Stop(registry).ok);
    CHECK_MSG(registry.ctx().get<UICanvas::UIScaleSettings>().userScale == 1.5f, "a Stop in edit mode changes nothing");
    // And each Play takes its own copy, not the first one's.
    CHECK(game.Play(registry).ok);
    registry.ctx().get<UICanvas::UIScaleSettings>().userScale = 3.0f;
    CHECK(game.Stop(registry).ok);
    CHECK_MSG(registry.ctx().get<UICanvas::UIScaleSettings>().userScale == 1.5f, "each Play takes its own copy: the one of the second session is 1.5, not the first's 1.25");
}

// ScriptPluginApi.h says getValue, isChecked and wasChanged are TICK scope and replay-safe: the recording keeps every widget's level on EVERY tick and a replayed tick installs
// it over whatever the live pointer did. The sample script reads on the edge only, which is a matter of taste; a game that reads every tick must replay the same.
static void testAScriptReadsTheRecordedLevelOnEveryReplayedTickWhateverTheLivePointerDid() {
    entt::registry registry;
    const entt::entity box = addToggleWidget(registry, 0, false);
    const entt::entity slider = addSliderWidget(registry, 0.2f, 0.0f, 1.0f, 0.0f);
    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry);
    const SupersonicScriptWidgets& w = blocks.widgets;
    const SupersonicEntity boxToken = ScriptEngine::TokenOf(registry, box);
    const SupersonicEntity sliderToken = ScriptEngine::TokenOf(registry, slider);

    struct Recorded {
        float slider;
        bool checked;
        bool edge;
    };
    // Six ticks: the player moves the slider on tick 2 and checks the box on tick 4; the ticks between carry the levels with no edge.
    const Recorded session[] = {{0.2f, false, false}, {0.2f, false, false}, {0.9f, false, true}, {0.9f, false, false}, {0.9f, true, true}, {0.9f, true, false}};
    const auto listOf = [&](const Recorded& tick) {
        std::vector<Input::UiValue> values;
        Input::UiValue boxValue;
        boxValue.key = UIInput::ClickKeyOf(registry, box);
        boxValue.bits = tick.checked ? 1u : 0u;
        boxValue.changed = tick.edge && tick.checked;
        values.push_back(boxValue);
        Input::UiValue sliderValue;
        sliderValue.key = UIInput::ClickKeyOf(registry, slider);
        std::memcpy(&sliderValue.bits, &tick.slider, sizeof(sliderValue.bits));
        sliderValue.slider = true;
        sliderValue.changed = tick.edge && !tick.checked;
        values.push_back(sliderValue);
        return values;
    };

    // The watcher drags the slider about and clicks the box with the mouse on every tick of the replay (the frame between ticks sets the live state); each tick reads what the
    // file says.
    const float liveDrag[] = {0.55f, 0.01f, 0.99f, 0.33f, 0.5f, 0.77f};
    int tick = 0;
    for (const Recorded& recorded : session) {
        UIInput::SetSliderValue(registry, slider, liveDrag[tick], true);
        UIInput::ActivateToggle(registry, box);
        UIInput::BeginReplayedTickValues(registry, listOf(recorded));
        CHECK_MSG(w.getValue(w.opaque, sliderToken) == recorded.slider, "tick " + std::to_string(tick) + ": the slider reads the recorded level, edge or not");
        CHECK_MSG(w.isChecked(w.opaque, boxToken) == (recorded.checked ? 1 : 0), "tick " + std::to_string(tick) + ": the box reads the recorded level, edge or not");
        CHECK_MSG(w.wasChanged(w.opaque, sliderToken) == ((recorded.edge && !recorded.checked) ? 1 : 0) && w.wasChanged(w.opaque, boxToken) == ((recorded.edge && recorded.checked) ? 1 : 0),
                  "tick " + std::to_string(tick) + ": the edge is the file's");
        ++tick;
    }
}

static void testTheWidgetsBlockEnablesFocusesAndSwitchesNavigationOn() {
    entt::registry registry;
    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry);
    const SupersonicScriptWidgets& w = blocks.widgets;

    const entt::entity button = registry.create();
    registry.emplace<UIButtonComponent>(button);
    const entt::entity field = registry.create();
    registry.emplace<UITextFieldComponent>(field);
    const entt::entity box = addToggleWidget(registry, 0, false);
    const entt::entity slider = addSliderWidget(registry, 0.0f, 0.0f, 1.0f, 0.0f);
    const entt::entity label = registry.create();
    registry.emplace<UITextComponent>(label);
    const SupersonicEntity buttonToken = ScriptEngine::TokenOf(registry, button);
    const SupersonicEntity fieldToken = ScriptEngine::TokenOf(registry, field);
    const SupersonicEntity boxToken = ScriptEngine::TokenOf(registry, box);
    const SupersonicEntity sliderToken = ScriptEngine::TokenOf(registry, slider);
    const SupersonicEntity labelToken = ScriptEngine::TokenOf(registry, label);

    // setEnabled: the four things that can be disabled, both ways; a label has no such thing.
    w.setEnabled(w.opaque, buttonToken, 0);
    w.setEnabled(w.opaque, fieldToken, 0);
    w.setEnabled(w.opaque, boxToken, 0);
    w.setEnabled(w.opaque, sliderToken, 0);
    w.setEnabled(w.opaque, labelToken, 0);
    CHECK_MSG(!registry.get<UIButtonComponent>(button).enabled && !registry.get<UITextFieldComponent>(field).enabled &&
                  !registry.get<UIToggleComponent>(box).enabled && !registry.get<UISliderComponent>(slider).enabled,
              "setEnabled(0) disables a button, a text field, a toggle and a slider");
    w.setEnabled(w.opaque, buttonToken, 5);
    w.setEnabled(w.opaque, fieldToken, 1);
    w.setEnabled(w.opaque, boxToken, 1);
    w.setEnabled(w.opaque, sliderToken, 1);
    CHECK_MSG(registry.get<UIButtonComponent>(button).enabled && registry.get<UITextFieldComponent>(field).enabled &&
                  registry.get<UIToggleComponent>(box).enabled && registry.get<UISliderComponent>(slider).enabled,
              "and any nonzero enables them again");

    // setNavigation creates the settings when the game has none (everything else at its default), and turns them off again.
    CHECK_MSG(registry.ctx().find<UICanvas::UINavigationSettings>() == nullptr, "the premise: no settings yet");
    w.setNavigation(w.opaque, 1);
    const auto* settings = registry.ctx().find<UICanvas::UINavigationSettings>();
    CHECK_MSG(settings != nullptr && settings->enabled && !settings->wrap && settings->captureGameInput, "setNavigation(1) makes the settings and turns navigation on, the rest at its defaults");
    ctxOf<UICanvas::UINavigationSettings>(registry).wrap = true;
    ctxOf<UICanvas::UINavigationSettings>(registry).captureGameInput = false;
    w.setNavigation(w.opaque, 0);
    settings = registry.ctx().find<UICanvas::UINavigationSettings>();
    CHECK_MSG(settings != nullptr && !settings->enabled, "setNavigation(0) turns it off");
    CHECK_MSG(settings != nullptr && settings->wrap && !settings->captureGameInput, "and leaves what the game set alone");
    w.setNavigation(w.opaque, 3);
    CHECK_MSG(ctxOf<UICanvas::UINavigationSettings>(registry).enabled, "nonzero is on, and an existing settings object is written in place");

    // setFocus: a button, a toggle and a slider can hold it; nothing else, and 0 takes it away. The ring is not touched.
    w.setFocus(w.opaque, sliderToken);
    const auto* state = registry.ctx().find<UICanvas::UINavigationState>();
    CHECK_MSG(state != nullptr && state->focused == slider, "setFocus puts the focus on a slider");
    CHECK_MSG(state != nullptr && !state->ringVisible, "without showing the ring: that is the player's next navigation press");
    w.setFocus(w.opaque, buttonToken);
    CHECK_MSG(ctxOf<UICanvas::UINavigationState>(registry).focused == button, "on a button");
    w.setFocus(w.opaque, boxToken);
    CHECK_MSG(ctxOf<UICanvas::UINavigationState>(registry).focused == box, "on a toggle");
    ctxOf<UICanvas::UINavigationState>(registry).ringVisible = true;
    w.setFocus(w.opaque, labelToken);
    w.setFocus(w.opaque, fieldToken);
    CHECK_MSG(ctxOf<UICanvas::UINavigationState>(registry).focused == box, "a label and a text field cannot be focused: nothing changes");
    w.setFocus(w.opaque, 0);
    CHECK_MSG(ctxOf<UICanvas::UINavigationState>(registry).focused == entt::null, "the token 0 takes the focus away");
    CHECK_MSG(ctxOf<UICanvas::UINavigationState>(registry).ringVisible, "the ring flag is the navigation's own and stays as it was");
    registry.destroy(slider);
    w.setFocus(w.opaque, sliderToken);
    CHECK_MSG(ctxOf<UICanvas::UINavigationState>(registry).focused == entt::null, "a token of an entity that is gone focuses nothing");

    // setImage: an image element's path, copied; an empty path clears it; a null one and an entity that is not an image change nothing.
    const entt::entity picture = registry.create();
    registry.emplace<UIImageComponent>(picture);
    const SupersonicEntity pictureToken = ScriptEngine::TokenOf(registry, picture);
    char path[64] = "assets/ui/crest.png";
    w.setImage(w.opaque, pictureToken, path);
    std::snprintf(path, sizeof(path), "overwritten");
    CHECK_MSG(registry.get<UIImageComponent>(picture).path == "assets/ui/crest.png", "setImage copies the path");
    w.setImage(w.opaque, pictureToken, nullptr);
    w.setImage(w.opaque, buttonToken, "assets/ui/other.png");
    w.setImage(w.opaque, 0, "assets/ui/other.png");
    CHECK_MSG(registry.get<UIImageComponent>(picture).path == "assets/ui/crest.png", "a null path, a button and the token 0 change nothing");
    w.setImage(w.opaque, pictureToken, "");
    CHECK_MSG(registry.get<UIImageComponent>(picture).path.empty(), "an empty path clears the image's file");
}

static void testTheUiScaleOfTheWidgetsBlockIsTheSettingsUserScale() {
    entt::registry registry;
    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry);
    const SupersonicScriptWidgets& w = blocks.widgets;

    CHECK_EQ(w.uiScale(w.opaque), 1.0f);
    CHECK_MSG(registry.ctx().find<UICanvas::UIScaleSettings>() == nullptr, "reading it makes no settings");
    w.setUiScale(w.opaque, 1.5f);
    const auto* settings = registry.ctx().find<UICanvas::UIScaleSettings>();
    CHECK_MSG(settings != nullptr && settings->userScale == 1.5f, "setUiScale writes the settings' userScale, making the settings if there are none");
    CHECK_EQ(w.uiScale(w.opaque), 1.5f);

    // What the game set stays: the reference height and the mode.
    ctxOf<UICanvas::UIScaleSettings>(registry).referenceHeight = 720.0f;
    ctxOf<UICanvas::UIScaleSettings>(registry).mode = UICanvas::UIScaleSettings::Mode::Shrink;
    w.setUiScale(w.opaque, 2.0f);
    CHECK_MSG(ctxOf<UICanvas::UIScaleSettings>(registry).referenceHeight == 720.0f &&
                  ctxOf<UICanvas::UIScaleSettings>(registry).mode == UICanvas::UIScaleSettings::Mode::Shrink,
              "a write changes only the player's factor");
    CHECK_EQ(w.uiScale(w.opaque), 2.0f);

    // A value that is not above zero is the default, as the engine reads the setting; a value that is no number is refused.
    w.setUiScale(w.opaque, 0.0f);
    CHECK_EQ(w.uiScale(w.opaque), 1.0f);
    w.setUiScale(w.opaque, 3.0f);
    w.setUiScale(w.opaque, -2.0f);
    CHECK_EQ(w.uiScale(w.opaque), 1.0f);
    CHECK_MSG(ctxOf<UICanvas::UIScaleSettings>(registry).userScale == 1.0f, "and it is stored as the default, not as the negative number it was given");
    w.setUiScale(w.opaque, 2.5f);
    w.setUiScale(w.opaque, std::numeric_limits<float>::quiet_NaN());
    CHECK_EQ(w.uiScale(w.opaque), 2.5f);
    w.setUiScale(w.opaque, std::numeric_limits<float>::infinity());
    CHECK_EQ(w.uiScale(w.opaque), 2.5f);

    // A settings object holding a factor the engine would not use (zero) reads as the default it would use.
    ctxOf<UICanvas::UIScaleSettings>(registry).userScale = 0.0f;
    CHECK_EQ(w.uiScale(w.opaque), 1.0f);
    // And so does one that is no finite number, as ScaleFor reads it.
    ctxOf<UICanvas::UIScaleSettings>(registry).userScale = std::numeric_limits<float>::quiet_NaN();
    CHECK_EQ(w.uiScale(w.opaque), 1.0f);
    ctxOf<UICanvas::UIScaleSettings>(registry).userScale = std::numeric_limits<float>::infinity();
    CHECK_EQ(w.uiScale(w.opaque), 1.0f);
}

static void testTheWidgetsBlockRefusesATokenThatNamesNothing() {
    entt::registry registry;
    const entt::entity box = addToggleWidget(registry, 0, true);
    const entt::entity slider = addSliderWidget(registry, 0.5f, 0.0f, 1.0f, 0.0f);
    const entt::entity button = registry.create();
    registry.emplace<UIButtonComponent>(button);
    const entt::entity picture = registry.create();
    registry.emplace<UIImageComponent>(picture).path = "assets/ui/a.png";
    const entt::entity doomed = addToggleWidget(registry, 0, true);
    const SupersonicEntity boxToken = ScriptEngine::TokenOf(registry, box);
    const SupersonicEntity sliderToken = ScriptEngine::TokenOf(registry, slider);
    const SupersonicEntity buttonToken = ScriptEngine::TokenOf(registry, button);
    const SupersonicEntity pictureToken = ScriptEngine::TokenOf(registry, picture);
    const SupersonicEntity stale = ScriptEngine::TokenOf(registry, doomed);
    registry.destroy(doomed);
    CHECK_MSG(ScriptEngine::EntityOf(registry, stale) == entt::null, "the premise: the stale token names nothing");

    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry);
    const SupersonicScriptWidgets& w = blocks.widgets;
    for (const SupersonicEntity token : {SupersonicEntity{0}, stale}) {
        CHECK_EQ(w.isChecked(w.opaque, token), 0);
        CHECK_EQ(w.getValue(w.opaque, token), 0.0f);
        CHECK_EQ(w.wasChanged(w.opaque, token), 0);
        w.setChecked(w.opaque, token, 0);
        w.setValue(w.opaque, token, 0.9f);
        w.setEnabled(w.opaque, token, 0);
        w.setFocus(w.opaque, token);
        w.setImage(w.opaque, token, "assets/ui/b.png");
    }
    CHECK_MSG(registry.get<UIToggleComponent>(box).checked && registry.get<UISliderComponent>(slider).value == 0.5f && registry.get<UIToggleComponent>(box).enabled &&
                  registry.get<UISliderComponent>(slider).enabled && registry.get<UIButtonComponent>(button).enabled && registry.get<UIImageComponent>(picture).path == "assets/ui/a.png",
              "a token that names nothing writes nothing");

    // And with the live ones every slot does its work (the first half of each pair above, called with a token that has what it needs).
    CHECK_EQ(w.isChecked(w.opaque, boxToken), 1);
    CHECK_EQ(w.getValue(w.opaque, sliderToken), 0.5f);
    w.setEnabled(w.opaque, buttonToken, 0);
    w.setImage(w.opaque, pictureToken, "assets/ui/b.png");
    CHECK_MSG(!registry.get<UIButtonComponent>(button).enabled && registry.get<UIImageComponent>(picture).path == "assets/ui/b.png", "and the live tokens are acted on");
    w.setFocus(w.opaque, buttonToken);
    const auto* state = registry.ctx().find<UICanvas::UINavigationState>();
    CHECK_MSG(state != nullptr && state->focused == button, "setFocus on a live button");
}

// A plugin that hands the block an `opaque` of null (it kept none, or cleared it) gets the answer of a token that names nothing and no crash: the guards the first
// sweep of S14's statements found nothing holding (a deleted guard dereferenced the null). Every call, with the token 0 and with a token that was live.
static void testTheWidgetsBlockToleratesAnOpaqueOfNull() {
    entt::registry registry;
    const entt::entity box = addToggleWidget(registry, 0, true);
    const SupersonicEntity boxToken = ScriptEngine::TokenOf(registry, box);
    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry);
    const SupersonicScriptWidgets& w = blocks.widgets;
    for (const SupersonicEntity token : {SupersonicEntity{0}, boxToken}) {
        CHECK_EQ(w.isChecked(nullptr, token), 0);
        CHECK_EQ(w.getValue(nullptr, token), 0.0f);
        CHECK_EQ(w.wasChanged(nullptr, token), 0);
        w.setChecked(nullptr, token, 0);
        w.setValue(nullptr, token, 0.9f);
        w.setEnabled(nullptr, token, 0);
        w.setFocus(nullptr, token);
        w.setImage(nullptr, token, "assets/ui/b.png");
    }
    w.setNavigation(nullptr, 1);
    CHECK_EQ(w.uiScale(nullptr), 1.0f);
    w.setUiScale(nullptr, 2.0f);
    CHECK_MSG(registry.get<UIToggleComponent>(box).checked && registry.get<UIToggleComponent>(box).enabled, "a null opaque writes nothing to the registry it was never given");
    CHECK_MSG(registry.ctx().find<UICanvas::UINavigationSettings>() == nullptr && registry.ctx().find<UICanvas::UIScaleSettings>() == nullptr && registry.ctx().find<UICanvas::UINavigationState>() == nullptr,
              "and makes no settings in it");
}

// ui->setVisible reached a text, a panel and a button and silently ignored every other element (the card's defect): a text field, an image, a shape, a stack, a toggle and a slider.
static void testSetVisibleReachesEveryKindOfUiElement() {
    entt::registry registry;
    const entt::entity field = registry.create();
    registry.emplace<UITextFieldComponent>(field);
    const entt::entity image = registry.create();
    registry.emplace<UIImageComponent>(image);
    const entt::entity shape = registry.create();
    registry.emplace<UIShapeComponent>(shape);
    const entt::entity stack = registry.create();
    registry.emplace<UIStackComponent>(stack);
    const entt::entity box = addToggleWidget(registry, 0, false);
    const entt::entity slider = addSliderWidget(registry, 0.0f, 0.0f, 1.0f, 0.0f);
    const entt::entity text = registry.create();
    registry.emplace<UITextComponent>(text);
    const entt::entity panel = registry.create();
    registry.emplace<UIPanelComponent>(panel);
    const entt::entity button = registry.create();
    registry.emplace<UIButtonComponent>(button);

    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry);
    const auto setVisible = [&](entt::entity entity, int visible) { blocks.ui.setVisible(blocks.ui.opaque, ScriptEngine::TokenOf(registry, entity), visible); };
    for (const entt::entity entity : {field, image, shape, stack, box, slider, text, panel, button}) setVisible(entity, 0);
    CHECK_MSG(!registry.get<UITextFieldComponent>(field).visible, "a text field is hidden");
    CHECK_MSG(!registry.get<UIImageComponent>(image).visible, "an image is hidden");
    CHECK_MSG(!registry.get<UIShapeComponent>(shape).visible, "a shape is hidden");
    CHECK_MSG(!registry.get<UIStackComponent>(stack).visible, "a stack is hidden");
    CHECK_MSG(!registry.get<UIToggleComponent>(box).visible, "a toggle is hidden");
    CHECK_MSG(!registry.get<UISliderComponent>(slider).visible, "a slider is hidden");
    CHECK_MSG(!registry.get<UITextComponent>(text).visible && !registry.get<UIPanelComponent>(panel).visible && !registry.get<UIButtonComponent>(button).visible,
              "and the three it always reached still are");
    for (const entt::entity entity : {field, image, shape, stack, box, slider, text, panel, button}) setVisible(entity, 1);
    CHECK_MSG(registry.get<UITextFieldComponent>(field).visible && registry.get<UIImageComponent>(image).visible && registry.get<UIShapeComponent>(shape).visible &&
                  registry.get<UIStackComponent>(stack).visible && registry.get<UIToggleComponent>(box).visible && registry.get<UISliderComponent>(slider).visible &&
                  registry.get<UITextComponent>(text).visible && registry.get<UIPanelComponent>(panel).visible && registry.get<UIButtonComponent>(button).visible,
              "any nonzero shows each of them again");
}

// ---- a script through the real pass: the values and changes it reads, and the event it hears the tick after ----

namespace {

struct WatchedTick {
    float value{-1.0f};
    int checked{-1};
    int toggleChanged{-1};
    int sliderChanged{-1};
    int events{0};
    float eventValue{-1.0f};
    float eventKind{-1.0f};
    SupersonicEntity eventSource{0};

    bool operator==(const WatchedTick& other) const {
        return value == other.value && checked == other.checked && toggleChanged == other.toggleChanged && sliderChanged == other.sliderChanged && events == other.events &&
               eventValue == other.eventValue && eventKind == other.eventKind && eventSource == other.eventSource;
    }
};
std::vector<WatchedTick> g_watched;
SupersonicEntity g_watchedToggle = 0;
SupersonicEntity g_watchedSlider = 0;

void widgetWatcherScript(SupersonicScriptContext* ctx) {
    WatchedTick seen;
    seen.value = ctx->widgets->getValue(ctx->widgets->opaque, g_watchedSlider);
    seen.checked = ctx->widgets->isChecked(ctx->widgets->opaque, g_watchedToggle);
    seen.toggleChanged = ctx->widgets->wasChanged(ctx->widgets->opaque, g_watchedToggle);
    seen.sliderChanged = ctx->widgets->wasChanged(ctx->widgets->opaque, g_watchedSlider);
    const int count = ctx->events->count(ctx->events->opaque);
    for (int i = 0; i < count; ++i) {
        SupersonicEvent event{};
        if (!ctx->events->at(ctx->events->opaque, i, &event) || event.kind != SUPERSONIC_EVENT_UI_VALUE_CHANGED) continue;
        ++seen.events;
        seen.eventValue = event.value[0];
        seen.eventKind = event.value[1];
        seen.eventSource = event.source;
    }
    g_watched.push_back(seen);
}

// One tick as the driver takes it, for a registry holding a toggle, a slider and a watcher: the events of the tick before are delivered, the widgets' latches are taken (from the
// live frame, or from a recorded tick), the script runs, and the tick's own changes are emitted for the next one.
void watchedTick(entt::registry& registry, const std::vector<Input::UiValue>* replayed, std::vector<Input::UiValue>* recorded) {
    EventQueue::BeginTick(registry);
    if (replayed != nullptr) {
        UIInput::BeginReplayedTickValues(registry, *replayed);
    } else {
        UIInput::BeginTickClicks(registry);
    }
    if (recorded != nullptr) *recorded = UIInput::ValuesThisTick(registry);
    UIInput::EmitValueChangedEvents(registry);
    ScriptEngine::Update(registry, 1.0f / 60.0f);
    EventQueue::EndTick(registry);
}

}  // namespace

static void testAScriptHearsAWidgetsChangeOnOneTickAndTheEventTheTickAfter() {
    ScriptRegistry::Get().Register("AbiWidgetWatcher", &widgetWatcherScript, ScriptRegistry::Origin::Plugin);
    entt::registry registry;
    const entt::entity box = addToggleWidget(registry, 0, false);
    const entt::entity slider = addSliderWidget(registry, 0.25f, 0.0f, 1.0f, 0.0f);
    addScripted(registry, "AbiWidgetWatcher", glm::vec3(0.0f));
    g_watchedToggle = ScriptEngine::TokenOf(registry, box);
    g_watchedSlider = ScriptEngine::TokenOf(registry, slider);
    g_watched.clear();

    watchedTick(registry, nullptr, nullptr);   // tick 0: nothing happened
    UIInput::ActivateToggle(registry, box);    // the frame: the player clicks the box
    watchedTick(registry, nullptr, nullptr);   // tick 1: it hears the change
    watchedTick(registry, nullptr, nullptr);   // tick 2: the event, and no change
    UIInput::SetSliderValue(registry, slider, 0.75f, true);
    watchedTick(registry, nullptr, nullptr);   // tick 3
    watchedTick(registry, nullptr, nullptr);   // tick 4
    CHECK_EQ(g_watched.size(), size_t{5});
    if (g_watched.size() == 5) {
        CHECK_MSG(g_watched[0].toggleChanged == 0 && g_watched[0].sliderChanged == 0 && g_watched[0].checked == 0 && g_watched[0].value == 0.25f, "tick 0: nothing changed, the starting values");
        CHECK_MSG(g_watched[1].toggleChanged == 1 && g_watched[1].checked == 1 && g_watched[1].sliderChanged == 0 && g_watched[1].events == 0,
                  "tick 1: the toggle's change is heard on this tick and its event is not delivered yet");
        CHECK_MSG(g_watched[2].toggleChanged == 0 && g_watched[2].events == 1 && g_watched[2].eventSource == g_watchedToggle && g_watched[2].eventValue == 1.0f && g_watched[2].eventKind == 0.0f,
                  "tick 2: the change is over, and the event naming the toggle, its new value and its kind arrives");
        CHECK_MSG(g_watched[3].sliderChanged == 1 && g_watched[3].value == 0.75f && g_watched[3].toggleChanged == 0 && g_watched[3].events == 0, "tick 3: the slider's change, on its own tick");
        CHECK_MSG(g_watched[4].sliderChanged == 0 && g_watched[4].events == 1 && g_watched[4].eventSource == g_watchedSlider && g_watched[4].eventValue == 0.75f && g_watched[4].eventKind == 1.0f,
                  "tick 4: the slider's event, with its value and the slider kind");
    }
    forgetProbes();
}

// A recording of the widgets replays the same to a script whatever the pointer does while it plays (the card's property for everything that is recorded): the values it reads, the ticks on
// which it hears a change, and the events it is delivered.
static void testAReplayHandsAScriptTheRecordedValuesAndChangesWhateverTheLivePointerDid() {
    ScriptRegistry::Get().Register("AbiWidgetWatcher", &widgetWatcherScript, ScriptRegistry::Origin::Plugin);
    const auto build = [](entt::registry& registry) {
        const entt::entity box = addToggleWidget(registry, 0, false);
        const entt::entity slider = addSliderWidget(registry, 0.25f, 0.0f, 1.0f, 0.0f);
        addScripted(registry, "AbiWidgetWatcher", glm::vec3(0.0f));
        g_watchedToggle = ScriptEngine::TokenOf(registry, box);
        g_watchedSlider = ScriptEngine::TokenOf(registry, slider);
        return std::make_pair(box, slider);
    };

    // The original run: a person clicks, drags, and moves the slider away and back between two ticks (a change whose level did not move).
    std::vector<std::vector<Input::UiValue>> recording;
    std::vector<WatchedTick> original;
    {
        entt::registry registry;
        const auto [box, slider] = build(registry);
        g_watched.clear();
        for (int tick = 0; tick < 8; ++tick) {
            if (tick == 1) UIInput::ActivateToggle(registry, box);
            if (tick == 3) UIInput::SetSliderValue(registry, slider, 0.9f, true);
            if (tick == 5) {
                UIInput::SetSliderValue(registry, slider, 0.4f, true);
                UIInput::SetSliderValue(registry, slider, 0.9f, true);   // away and back: changed, and the same level as the tick before
            }
            if (tick == 6) UIInput::ActivateToggle(registry, box);
            std::vector<Input::UiValue> values;
            watchedTick(registry, nullptr, &values);
            recording.push_back(values);
        }
        original = g_watched;
    }
    CHECK_EQ(original.size(), size_t{8});
    int changeTicks = 0;
    for (const WatchedTick& tick : original) changeTicks += (tick.toggleChanged != 0 || tick.sliderChanged != 0) ? 1 : 0;
    CHECK_MSG(changeTicks == 4, "the premise: the original run heard a change on four ticks (the click, the drag, away-and-back, the second click): " + std::to_string(changeTicks));

    // The replay: a watcher with a mouse in hand does something else every tick, and the recording says what each tick was handed.
    std::vector<WatchedTick> replayed;
    {
        entt::registry registry;
        const auto [box, slider] = build(registry);
        g_watched.clear();
        for (int tick = 0; tick < 8; ++tick) {
            UIInput::ActivateToggle(registry, box);
            UIInput::SetSliderValue(registry, slider, tick % 2 == 0 ? 0.05f : 0.95f, true);
            watchedTick(registry, &recording[static_cast<size_t>(tick)], nullptr);
        }
        replayed = g_watched;
    }
    CHECK_EQ(replayed.size(), original.size());
    bool same = replayed.size() == original.size();
    for (size_t i = 0; same && i < original.size(); ++i) same = replayed[i] == original[i];
    CHECK_MSG(same, "a script is handed the same values, the same changes on the same ticks and the same events by a replay as by the run that was recorded");
    forgetProbes();
}


// ---- the animation gameplay block (14.12, S18) ------------------------------------------------------------------------------------------------------------------------------------------

namespace {

entt::entity addTweenable(entt::registry& registry) {
    const entt::entity entity = registry.create();
    registry.emplace<TransformComponent>(entity);
    return entity;
}

// A four-cell, non-looping flipbook at four cells a second, so one 0.25 s tick enters one cell. Optionally with an event on the cells in `keys`.
entt::entity addFlipbook(entt::registry& registry, std::initializer_list<SpriteEventKey> keys = {}) {
    const entt::entity entity = registry.create();
    auto& sprite = registry.emplace<SpriteAnimationComponent>(entity);
    sprite.columns = 4;
    sprite.rows = 1;
    sprite.frameCount = 4;
    sprite.framesPerSecond = 4.0f;
    sprite.loop = false;
    if (keys.size() > 0) registry.emplace<SpriteEventsComponent>(entity).events.assign(keys.begin(), keys.end());
    return entity;
}

}  // namespace

// --- the emitter block (14.13) ----------------------------------------------
//
// Five writes of presentation state, by the token of the entity that carries the emitter: what each does to an emitter, that a count that is not positive asks for nothing
// and a huge one saturates, what every call does with a token that names nothing or an entity with no emitter, that a null opaque is survived, that a script run through
// ScriptEngine::Update is handed the block and its calls land, and that nothing a call writes is in the state hash.

namespace {

entt::entity addEmitterEntity(entt::registry& registry, float rate) {
    const entt::entity entity = registry.create();
    registry.emplace<TransformComponent>(entity);
    auto& emitter = registry.emplace<ParticleEmitterComponent>(entity);
    emitter.maxParticles = 256;
    emitter.emitRate = rate;
    emitter.particleLifetime = 1000.0f;
    emitter.playOnAwake = false;
    return entity;
}

size_t liveParticles(const ParticleEmitterComponent& emitter) {
    size_t live = 0;
    for (const Particle& particle : emitter.particles) live += particle.active ? 1u : 0u;
    return live;
}

}  // namespace

static void testTheAnimationExBlockStartsRunsAndStopsATween() {
    entt::registry registry;
    const entt::entity entity = addTweenable(registry);
    const SupersonicEntity token = ScriptEngine::TokenOf(registry, entity);
    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry);
    const SupersonicScriptAnimationEx& a = blocks.animationEx;
    const float from[4] = {0.0f, 1.0f, 2.0f, 0.0f};
    const float to[4] = {10.0f, 1.0f, 6.0f, 0.0f};

    // The first value is written at once, the id is 1, and the tween runs on the tick (TweenSystem::Update) by the fixed step it is given.
    const unsigned int id = a.tweenStart(a.opaque, token, SUPERSONIC_TWEEN_POSITION, 0, SUPERSONIC_TWEEN_ONCE, from, to, 1.0f, nullptr);
    CHECK_EQ(id, 1u);
    CHECK_MSG(registry.get<TransformComponent>(entity).position == glm::vec3(0.0f, 1.0f, 2.0f), "the first value is written at once");
    CHECK_EQ(a.tweenIsActive(a.opaque, token, id), 1);
    CHECK_EQ(a.tweenIsActive(a.opaque, token, 0), 1);
    CHECK_EQ(a.tweenIsFinished(a.opaque, token, id), 0);
    CHECK_EQ(a.tweenIsFinished(a.opaque, token, 0), 0);   // id 0 is any tween of the entity, and none of them has finished
    TweenSystem::Update(registry, 0.25f);
    CHECK_MSG(registry.get<TransformComponent>(entity).position == glm::vec3(2.5f, 1.0f, 3.0f), "a quarter of the way in a linear tween is a quarter of the way");
    TweenSystem::Update(registry, 0.25f);
    TweenSystem::Update(registry, 0.25f);
    CHECK_EQ(a.tweenIsFinished(a.opaque, token, id), 0);
    TweenSystem::Update(registry, 0.25f);
    CHECK_MSG(registry.get<TransformComponent>(entity).position == glm::vec3(10.0f, 1.0f, 6.0f), "a completed Once tween lands on `to` exactly");
    CHECK_EQ(a.tweenIsFinished(a.opaque, token, id), 1);
    CHECK_EQ(a.tweenIsFinished(a.opaque, token, 0), 1);   // id 0 is any tween of the entity
    CHECK_EQ(a.tweenIsActive(a.opaque, token, id), 0);
    CHECK_EQ(a.tweenIsActive(a.opaque, token, 0), 0);
    TweenSystem::Update(registry, 0.25f);
    CHECK_EQ(a.tweenIsFinished(a.opaque, token, id), 0);
    CHECK_EQ(a.tweenIsFinished(a.opaque, token, 0), 0);
    CHECK_MSG(registry.try_get<TweenComponent>(entity) == nullptr, "and the component goes with its last tween");

    // Two at once, one that completes and one that does not: id 0 reads "any", and each id its own.
    const unsigned int brief = a.tweenStart(a.opaque, token, SUPERSONIC_TWEEN_POSITION, 0, SUPERSONIC_TWEEN_ONCE, from, to, 0.25f, nullptr);
    const unsigned int long_ = a.tweenStart(a.opaque, token, SUPERSONIC_TWEEN_SCALE, 0, SUPERSONIC_TWEEN_LOOP, from, to, 2.0f, nullptr);
    TweenSystem::Update(registry, 0.25f);
    CHECK_EQ(a.tweenIsFinished(a.opaque, token, 0), 1);
    CHECK_EQ(a.tweenIsActive(a.opaque, token, 0), 1);
    CHECK_EQ(a.tweenIsFinished(a.opaque, token, brief), 1);
    CHECK_EQ(a.tweenIsActive(a.opaque, token, brief), 0);
    CHECK_EQ(a.tweenIsFinished(a.opaque, token, long_), 0);
    CHECK_EQ(a.tweenIsActive(a.opaque, token, long_), 1);
    CHECK_EQ(a.tweenStop(a.opaque, token, 0), 2u);   // both go, the one that is only waiting to be seen included
    CHECK_MSG(registry.try_get<TweenComponent>(entity) == nullptr, "(and nothing is left of either)");

    // Ids count up per entity; stop(id) stops that one, stop(0) every one, and what stopped is counted.
    const unsigned int first = a.tweenStart(a.opaque, token, SUPERSONIC_TWEEN_SCALE, 0, SUPERSONIC_TWEEN_LOOP, from, to, 2.0f, nullptr);
    const unsigned int second = a.tweenStart(a.opaque, token, SUPERSONIC_TWEEN_ROTATION, 0, SUPERSONIC_TWEEN_PING_PONG, from, to, 2.0f, nullptr);
    CHECK_MSG(first != 0u && second == first + 1u, "ids count up on the entity");
    CHECK_EQ(a.tweenStop(a.opaque, token, first), 1u);
    CHECK_EQ(a.tweenIsActive(a.opaque, token, first), 0);
    CHECK_EQ(a.tweenIsActive(a.opaque, token, second), 1);
    CHECK_EQ(a.tweenStop(a.opaque, token, first), 0u);
    CHECK_EQ(a.tweenStop(a.opaque, token, 0), 1u);
    CHECK_EQ(a.tweenIsActive(a.opaque, token, 0), 0);
    // A looping tween never finishes, and a tween that is not there is not finished.
    const unsigned int looping = a.tweenStart(a.opaque, token, SUPERSONIC_TWEEN_SCALE, 0, SUPERSONIC_TWEEN_LOOP, from, to, 0.5f, nullptr);
    for (int i = 0; i < 8; ++i) TweenSystem::Update(registry, 0.25f);
    CHECK_EQ(a.tweenIsFinished(a.opaque, token, looping), 0);
    CHECK_EQ(a.tweenIsActive(a.opaque, token, looping), 1);
    CHECK_EQ(a.tweenIsFinished(a.opaque, token, 99), 0);
    CHECK_EQ(a.tweenIsActive(a.opaque, token, 99), 0);
}

static void testTheAnimationExBlockTweensEveryTargetAndTheEasingNumbersAreTheTables() {
    entt::registry registry;
    const entt::entity entity = addTweenable(registry);
    registry.emplace<MaterialComponent>(entity);
    CameraComponent camera;
    camera.orthoHeight = 10.0f;
    registry.emplace<CameraComponent>(entity, camera);
    registry.emplace<ScriptComponent>(entity);
    const SupersonicEntity token = ScriptEngine::TokenOf(registry, entity);
    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry);
    const SupersonicScriptAnimationEx& a = blocks.animationEx;
    const float from[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    const float to[4] = {8.0f, 4.0f, 2.0f, 1.0f};

    CHECK_NE(a.tweenStart(a.opaque, token, SUPERSONIC_TWEEN_ROTATION, 0, SUPERSONIC_TWEEN_ONCE, from, to, 1.0f, nullptr), 0u);
    CHECK_NE(a.tweenStart(a.opaque, token, SUPERSONIC_TWEEN_SCALE, 0, SUPERSONIC_TWEEN_ONCE, from, to, 1.0f, nullptr), 0u);
    CHECK_NE(a.tweenStart(a.opaque, token, SUPERSONIC_TWEEN_MATERIAL_TINT, 0, SUPERSONIC_TWEEN_ONCE, from, to, 1.0f, nullptr), 0u);
    CHECK_NE(a.tweenStart(a.opaque, token, SUPERSONIC_TWEEN_ORTHO_HEIGHT, 0, SUPERSONIC_TWEEN_ONCE, from, to, 1.0f, nullptr), 0u);
    CHECK_NE(a.tweenStart(a.opaque, token, SUPERSONIC_TWEEN_STATE_VALUE, 0, SUPERSONIC_TWEEN_ONCE, from, to, 1.0f, "glow"), 0u);
    for (int i = 0; i < 4; ++i) TweenSystem::Update(registry, 0.25f);
    CHECK_MSG(registry.get<TransformComponent>(entity).rotation == glm::vec3(8.0f, 4.0f, 2.0f), "rotation: three values");
    CHECK_MSG(registry.get<TransformComponent>(entity).scale == glm::vec3(8.0f, 4.0f, 2.0f), "scale: three values");
    CHECK_MSG(registry.get<MaterialComponent>(entity).albedoColor == glm::vec4(8.0f, 4.0f, 2.0f, 1.0f), "material tint: four values");
    CHECK_EQ(registry.get<CameraComponent>(entity).orthoHeight, 8.0f);
    float glow = -1.0f;
    for (const auto& [name, value] : registry.get<ScriptComponent>(entity).state) if (name == "glow") glow = value;
    CHECK_EQ(glow, 8.0f);

    // The easing number is the table's: 30 is InOutBounce, and a number the table does not have is a straight line.
    const entt::entity other = addTweenable(registry);
    const entt::entity straight = addTweenable(registry);
    const SupersonicEntity otherToken = ScriptEngine::TokenOf(registry, other);
    const SupersonicEntity straightToken = ScriptEngine::TokenOf(registry, straight);
    const float one[4] = {1.0f, 0.0f, 0.0f, 0.0f};
    const float zero[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    CHECK_NE(a.tweenStart(a.opaque, otherToken, SUPERSONIC_TWEEN_POSITION, 30, SUPERSONIC_TWEEN_ONCE, zero, one, 1.0f, nullptr), 0u);
    CHECK_NE(a.tweenStart(a.opaque, straightToken, SUPERSONIC_TWEEN_POSITION, 9999, SUPERSONIC_TWEEN_ONCE, zero, one, 1.0f, nullptr), 0u);
    TweenSystem::Update(registry, 0.375f);
    CHECK_EQ(registry.get<TransformComponent>(other).position.x, Easing::Evaluate(30, 0.375f));
    CHECK_EQ(registry.get<TransformComponent>(straight).position.x, 0.375f);
    CHECK_MSG(Easing::Evaluate(30, 0.375f) != 0.375f, "the premise: InOutBounce is not a straight line there");
}

static void testTheAnimationExBlockRefusesATweenItCannotMake() {
    entt::registry registry;
    const entt::entity entity = addTweenable(registry);
    registry.emplace<ScriptComponent>(entity);   // so that a state value has somewhere to go, and only the missing name refuses it
    const entt::entity doomed = addTweenable(registry);
    const SupersonicEntity token = ScriptEngine::TokenOf(registry, entity);
    const SupersonicEntity stale = ScriptEngine::TokenOf(registry, doomed);
    registry.destroy(doomed);
    CHECK_MSG(ScriptEngine::EntityOf(registry, stale) == entt::null, "the premise: the stale token names nothing");
    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry);
    const SupersonicScriptAnimationEx& a = blocks.animationEx;
    const float zero[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    const float one[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    const float nan[4] = {std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f, 0.0f};
    const float inf[4] = {0.0f, 0.0f, std::numeric_limits<float>::infinity(), 0.0f};
    const float nan3[4] = {0.0f, 0.0f, 0.0f, std::numeric_limits<float>::quiet_NaN()};

    CHECK_EQ(a.tweenStart(a.opaque, 0, SUPERSONIC_TWEEN_POSITION, 0, SUPERSONIC_TWEEN_ONCE, zero, one, 1.0f, nullptr), 0u);
    CHECK_EQ(a.tweenStart(a.opaque, stale, SUPERSONIC_TWEEN_POSITION, 0, SUPERSONIC_TWEEN_ONCE, zero, one, 1.0f, nullptr), 0u);
    CHECK_EQ(a.tweenStart(a.opaque, token, 6, 0, SUPERSONIC_TWEEN_ONCE, zero, one, 1.0f, nullptr), 0u);
    CHECK_EQ(a.tweenStart(a.opaque, token, -1, 0, SUPERSONIC_TWEEN_ONCE, zero, one, 1.0f, nullptr), 0u);
    CHECK_EQ(a.tweenStart(a.opaque, token, SUPERSONIC_TWEEN_POSITION, 0, 3, zero, one, 1.0f, nullptr), 0u);
    CHECK_EQ(a.tweenStart(a.opaque, token, SUPERSONIC_TWEEN_POSITION, 0, -1, zero, one, 1.0f, nullptr), 0u);
    // A number that is a good one when read as the eight bits an enum of a byte holds (256 is 0, 257 and -255 are 1) is still not a target or a loop mode.
    CHECK_EQ(a.tweenStart(a.opaque, token, 256, 0, SUPERSONIC_TWEEN_ONCE, zero, one, 1.0f, nullptr), 0u);
    CHECK_EQ(a.tweenStart(a.opaque, token, 257, 0, SUPERSONIC_TWEEN_ONCE, zero, one, 1.0f, nullptr), 0u);
    CHECK_EQ(a.tweenStart(a.opaque, token, -255, 0, SUPERSONIC_TWEEN_ONCE, zero, one, 1.0f, nullptr), 0u);
    CHECK_EQ(a.tweenStart(a.opaque, token, SUPERSONIC_TWEEN_POSITION, 0, 256, zero, one, 1.0f, nullptr), 0u);
    CHECK_EQ(a.tweenStart(a.opaque, token, SUPERSONIC_TWEEN_POSITION, 0, 257, zero, one, 1.0f, nullptr), 0u);
    CHECK_EQ(a.tweenStart(a.opaque, token, SUPERSONIC_TWEEN_POSITION, 0, -255, zero, one, 1.0f, nullptr), 0u);
    CHECK_EQ(a.tweenStart(a.opaque, token, SUPERSONIC_TWEEN_POSITION, 0, SUPERSONIC_TWEEN_ONCE, nullptr, one, 1.0f, nullptr), 0u);
    CHECK_EQ(a.tweenStart(a.opaque, token, SUPERSONIC_TWEEN_POSITION, 0, SUPERSONIC_TWEEN_ONCE, zero, nullptr, 1.0f, nullptr), 0u);
    CHECK_EQ(a.tweenStart(a.opaque, token, SUPERSONIC_TWEEN_POSITION, 0, SUPERSONIC_TWEEN_ONCE, nan, one, 1.0f, nullptr), 0u);
    CHECK_EQ(a.tweenStart(a.opaque, token, SUPERSONIC_TWEEN_POSITION, 0, SUPERSONIC_TWEEN_ONCE, zero, inf, 1.0f, nullptr), 0u);
    CHECK_EQ(a.tweenStart(a.opaque, token, SUPERSONIC_TWEEN_POSITION, 0, SUPERSONIC_TWEEN_ONCE, zero, one, -1.0f, nullptr), 0u);
    CHECK_EQ(a.tweenStart(a.opaque, token, SUPERSONIC_TWEEN_POSITION, 0, SUPERSONIC_TWEEN_ONCE, zero, one, std::numeric_limits<float>::quiet_NaN(), nullptr), 0u);
    CHECK_EQ(a.tweenStart(a.opaque, token, SUPERSONIC_TWEEN_STATE_VALUE, 0, SUPERSONIC_TWEEN_ONCE, zero, one, 1.0f, nullptr), 0u);
    CHECK_EQ(a.tweenStart(a.opaque, token, SUPERSONIC_TWEEN_STATE_VALUE, 0, SUPERSONIC_TWEEN_ONCE, zero, one, 1.0f, ""), 0u);
    CHECK_MSG(registry.try_get<TweenComponent>(entity) == nullptr, "a refused start leaves no tween and no component behind");
    // A value past the target's channels is not read: a position tween's fourth value may be NaN without harm.
    CHECK_NE(a.tweenStart(a.opaque, token, SUPERSONIC_TWEEN_POSITION, 0, SUPERSONIC_TWEEN_ONCE, nan3, one, 1.0f, nullptr), 0u);
    CHECK_EQ(a.tweenStop(a.opaque, token, 0), 1u);
    // A duration of zero completes at once.
    const unsigned int instant = a.tweenStart(a.opaque, token, SUPERSONIC_TWEEN_POSITION, 0, SUPERSONIC_TWEEN_ONCE, zero, one, 0.0f, nullptr);
    CHECK_NE(instant, 0u);
    TweenSystem::Update(registry, 1.0f / 60.0f);
    CHECK_MSG(registry.get<TransformComponent>(entity).position == glm::vec3(1.0f), "a duration of zero lands on `to` on the first tick");

    // Sixteen running is the most; the seventeenth is refused, and a stop frees a place.
    a.tweenStop(a.opaque, token, 0);
    TweenSystem::Update(registry, 1.0f / 60.0f);
    for (int i = 0; i < 16; ++i) CHECK_NE(a.tweenStart(a.opaque, token, SUPERSONIC_TWEEN_SCALE, 0, SUPERSONIC_TWEEN_LOOP, zero, one, 1.0f, nullptr), 0u);
    CHECK_EQ(a.tweenStart(a.opaque, token, SUPERSONIC_TWEEN_SCALE, 0, SUPERSONIC_TWEEN_LOOP, zero, one, 1.0f, nullptr), 0u);
    CHECK_EQ(a.tweenStop(a.opaque, token, 3), 1u);
    CHECK_NE(a.tweenStart(a.opaque, token, SUPERSONIC_TWEEN_SCALE, 0, SUPERSONIC_TWEEN_LOOP, zero, one, 1.0f, nullptr), 0u);

    // An entity without what the target writes is refused.
    const entt::entity bare = addTweenable(registry);
    const SupersonicEntity bareToken = ScriptEngine::TokenOf(registry, bare);
    CHECK_EQ(a.tweenStart(a.opaque, bareToken, SUPERSONIC_TWEEN_MATERIAL_TINT, 0, SUPERSONIC_TWEEN_ONCE, zero, one, 1.0f, nullptr), 0u);
    CHECK_EQ(a.tweenStart(a.opaque, bareToken, SUPERSONIC_TWEEN_ORTHO_HEIGHT, 0, SUPERSONIC_TWEEN_ONCE, zero, one, 1.0f, nullptr), 0u);
    CHECK_EQ(a.tweenStart(a.opaque, bareToken, SUPERSONIC_TWEEN_STATE_VALUE, 0, SUPERSONIC_TWEEN_ONCE, zero, one, 1.0f, "x"), 0u);
    // A cycle with no length has no value to hold: a looping tween of duration 0 is refused.
    CHECK_EQ(a.tweenStart(a.opaque, bareToken, SUPERSONIC_TWEEN_POSITION, 0, SUPERSONIC_TWEEN_LOOP, zero, one, 0.0f, nullptr), 0u);
    CHECK_EQ(a.tweenStart(a.opaque, bareToken, SUPERSONIC_TWEEN_POSITION, 0, SUPERSONIC_TWEEN_PING_PONG, zero, one, 0.0f, nullptr), 0u);

    // And the reads and stops with a token that names nothing.
    CHECK_EQ(a.tweenStop(a.opaque, stale, 0), 0u);
    CHECK_EQ(a.tweenIsActive(a.opaque, stale, 0), 0);
    CHECK_EQ(a.tweenIsFinished(a.opaque, 0, 1), 0);
}

static void testTheAnimationExBlockControlsAFlipbook() {
    entt::registry registry;
    const entt::entity entity = addFlipbook(registry);
    const SupersonicEntity token = ScriptEngine::TokenOf(registry, entity);
    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry);
    const SupersonicScriptAnimationEx& a = blocks.animationEx;
    auto& sprite = registry.get<SpriteAnimationComponent>(entity);

    for (int i = 0; i < 3; ++i) SpriteAnimationSystem::Update(registry, 0.25f);
    CHECK_EQ(sprite.frame, 3u);
    CHECK_MSG(sprite.playing && a.spriteIsFinished(a.opaque, token) == 0, "on its last cell, still playing: it stops when the next step would leave it");
    SpriteAnimationSystem::Update(registry, 0.25f);
    CHECK_MSG(!sprite.playing, "the run stopped on its last cell");
    CHECK_EQ(a.spriteIsFinished(a.opaque, token), 1);

    // Play on a finished non-looping run starts it again from the first cell, with no time carried into it (some a layer left there).
    sprite.elapsed = 0.125f;
    a.spritePlay(a.opaque, token);
    CHECK_MSG(sprite.playing && sprite.frame == 0u && sprite.elapsed == 0.0f, "play on a finished run starts it from the first cell");
    CHECK_EQ(a.spriteIsFinished(a.opaque, token), 0);

    // Stop keeps the frame and the carried time; play goes on from there.
    SpriteAnimationSystem::Update(registry, 0.375f);
    CHECK_EQ(sprite.frame, 1u);
    const float carried = sprite.elapsed;
    CHECK_MSG(carried > 0.0f, "the premise: there is time carried past the frame");
    a.spriteStop(a.opaque, token);
    CHECK_MSG(!sprite.playing && sprite.frame == 1u && sprite.elapsed == carried, "stop keeps the frame and the carried time");
    SpriteAnimationSystem::Update(registry, 1.0f);
    CHECK_EQ(sprite.frame, 1u);
    a.spritePlay(a.opaque, token);
    CHECK_MSG(sprite.playing && sprite.frame == 1u && sprite.elapsed == carried, "play on a stopped, unfinished run goes on from where it stood");

    // Set frame: clamped to the run, the carried time cleared, play state untouched, no event (nothing was stepped).
    a.spriteSetFrame(a.opaque, token, 2);
    CHECK_MSG(sprite.frame == 2u && sprite.elapsed == 0.0f && sprite.playing, "set frame shows that cell and keeps playing");
    a.spriteStop(a.opaque, token);
    a.spriteSetFrame(a.opaque, token, 99);
    CHECK_MSG(sprite.frame == 3u && !sprite.playing, "a frame past the run is the last cell, and a stopped run stays stopped");
    CHECK_EQ(a.spriteIsFinished(a.opaque, token), 1);
    a.spriteSetFrame(a.opaque, token, 0);
    CHECK_EQ(sprite.frame, 0u);
    CHECK_EQ(a.spriteIsFinished(a.opaque, token), 0);

    // Restart: the first cell, no carried time, playing.
    sprite.frame = 2;
    sprite.elapsed = 0.1f;
    sprite.playing = false;
    a.spriteRestart(a.opaque, token);
    CHECK_MSG(sprite.frame == 0u && sprite.elapsed == 0.0f && sprite.playing, "restart is the first cell, no carried time, playing");

    // A looping run is never finished.
    sprite.loop = true;
    sprite.frame = 3;
    sprite.playing = false;
    CHECK_EQ(a.spriteIsFinished(a.opaque, token), 0);
}

static void testTheAnimationExBlockRefusesWhatItCannotNameOrControl() {
    entt::registry registry;
    const entt::entity plain = addTweenable(registry);   // no flipbook
    const entt::entity doomed = addFlipbook(registry);
    const entt::entity live = addFlipbook(registry);
    const SupersonicEntity plainToken = ScriptEngine::TokenOf(registry, plain);
    const SupersonicEntity stale = ScriptEngine::TokenOf(registry, doomed);
    const SupersonicEntity liveToken = ScriptEngine::TokenOf(registry, live);
    registry.destroy(doomed);
    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry);
    const SupersonicScriptAnimationEx& a = blocks.animationEx;
    const SpriteAnimationComponent before = registry.get<SpriteAnimationComponent>(live);
    for (const SupersonicEntity token : {SupersonicEntity{0}, stale, plainToken}) {
        a.spritePlay(a.opaque, token);
        a.spriteStop(a.opaque, token);
        a.spriteRestart(a.opaque, token);
        a.spriteSetFrame(a.opaque, token, 2);
        CHECK_EQ(a.spriteIsFinished(a.opaque, token), 0);
    }
    const SpriteAnimationComponent& after = registry.get<SpriteAnimationComponent>(live);
    CHECK_MSG(after.frame == before.frame && after.playing == before.playing && after.elapsed == before.elapsed, "a token that names nothing, or no flipbook, writes nothing");
    a.spriteSetFrame(a.opaque, liveToken, 2);
    CHECK_EQ(registry.get<SpriteAnimationComponent>(live).frame, 2u);
    // A run with no cells has nothing to show: set frame writes nothing.
    registry.get<SpriteAnimationComponent>(live).columns = 0;
    registry.get<SpriteAnimationComponent>(live).frameCount = 0;
    a.spriteSetFrame(a.opaque, liveToken, 1);
    CHECK_EQ(registry.get<SpriteAnimationComponent>(live).frame, 2u);
}

static void testTheAnimationExBlockReadsSpriteEventsByQuery() {
    entt::registry registry;
    const entt::entity entity = addFlipbook(registry, {{1, "step"}, {3, "land"}, {3, "dust"}});
    const SupersonicEntity token = ScriptEngine::TokenOf(registry, entity);
    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry);
    const SupersonicScriptAnimationEx& a = blocks.animationEx;
    SupersonicAnimationEvent event;
    std::memset(&event, 0xAB, sizeof(event));

    // Nothing authored has fired: an empty list, and at refuses everything.
    CHECK_EQ(a.spriteEventCount(a.opaque), 0);
    CHECK_EQ(a.spriteEventAt(a.opaque, 0, &event), 0);

    // Tick 1 enters cell 1: one event, the name as the id events->nameId gives, the cell, the owner's token, a zero clip and time.
    SpriteEvents::Collect(registry, 0.25f);
    SpriteAnimationSystem::Update(registry, 0.25f);
    CHECK_EQ(a.spriteEventCount(a.opaque), 1);
    CHECK_EQ(a.spriteEventAt(a.opaque, 0, &event), 1);
    CHECK_EQ(event.kind, static_cast<unsigned int>(SUPERSONIC_ANIM_EVENT_SPRITE_FRAME));
    CHECK_EQ(event.entity, token);
    CHECK_EQ(event.name, blocks.events.nameId(blocks.events.opaque, "step"));
    CHECK_EQ(event.frame, 1u);
    CHECK_EQ(event.clip, 0u);
    CHECK_EQ(event.time, 0.0f);
    CHECK_EQ(event.reserved, 0u);
    CHECK_EQ(a.spriteEventAt(a.opaque, 1, &event), 0);
    CHECK_EQ(a.spriteEventAt(a.opaque, -1, &event), 0);
    CHECK_EQ(a.spriteEventAt(a.opaque, 0, nullptr), 0);

    // Tick 2 enters cell 2, which names nothing: the list is rebuilt, and is empty.
    SpriteEvents::Collect(registry, 0.25f);
    SpriteAnimationSystem::Update(registry, 0.25f);
    CHECK_EQ(a.spriteEventCount(a.opaque), 0);

    // Tick 3 enters the last cell: both events of it, in authored order.
    SpriteEvents::Collect(registry, 0.25f);
    SpriteAnimationSystem::Update(registry, 0.25f);
    CHECK_EQ(a.spriteEventCount(a.opaque), 2);
    CHECK_MSG(a.spriteEventAt(a.opaque, 0, &event) == 1 && event.name == blocks.events.nameId(blocks.events.opaque, "land") && event.frame == 3u, "land first");
    CHECK_MSG(a.spriteEventAt(a.opaque, 1, &event) == 1 && event.name == blocks.events.nameId(blocks.events.opaque, "dust") && event.frame == 3u, "dust second");

    // Tick 4 leaves nothing to enter: the run stops, which is the finish, with no name and no cell.
    SpriteEvents::Collect(registry, 0.25f);
    SpriteAnimationSystem::Update(registry, 0.25f);
    CHECK_EQ(a.spriteEventCount(a.opaque), 1);
    CHECK_MSG(a.spriteEventAt(a.opaque, 0, &event) == 1 && event.kind == static_cast<unsigned int>(SUPERSONIC_ANIM_EVENT_SPRITE_FINISHED) && event.name == 0u && event.entity == token,
              "the finish, with no name");

    // A tick the world was held (the engine clears the list) reads empty, and a destroyed owner's entry names nothing.
    SpriteEvents::Clear(registry);
    CHECK_EQ(a.spriteEventCount(a.opaque), 0);
    a.spriteRestart(a.opaque, token);
    SpriteEvents::Collect(registry, 0.25f);
    registry.destroy(entity);
    CHECK_EQ(a.spriteEventCount(a.opaque), 1);
    CHECK_MSG(a.spriteEventAt(a.opaque, 0, &event) == 1 && event.entity == 0u, "an event whose owner is gone names no entity");
}

// The record has the fields of a skeletal entry (`clip`, `time`) and a script is not given them: whatever an entry of the sprite list holds there, the script reads zero, and the
// two kinds of the engine's skeletal entries are not numbers the ABI hands out.
static void testTheAnimationExRecordCarriesNothingOfASkeletalEntry() {
    entt::registry registry;
    const entt::entity entity = registry.create();
    registry.emplace<TransformComponent>(entity);
    const SupersonicEntity token = ScriptEngine::TokenOf(registry, entity);
    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry);
    const SupersonicScriptAnimationEx& a = blocks.animationEx;
    SupersonicAnimationEvent event;
    std::memset(&event, 0xAB, sizeof event);

    auto& lists = registry.ctx().emplace<AnimationEvents>();
    AnimationEvent entry;
    entry.entity = entity;
    entry.kind = AnimationEvent::SpriteFrame;
    entry.nameId = EventQueue::NameId("step");
    entry.name = "step";
    entry.frame = 3;
    entry.time = 0.5f;     // a skeletal entry's fields, in a sprite entry: a defect elsewhere, not a number a script is shown
    entry.clip = "walk";
    lists.sprite.push_back(entry);
    // The frame clock's own list is there and is not read by any slot.
    AnimationEvent key;
    key.entity = entity;
    key.kind = AnimationEvent::SkeletalKey;
    key.nameId = EventQueue::NameId("footstep");
    key.clip = "walk";
    lists.skeletal.push_back(key);

    CHECK_EQ(a.spriteEventCount(a.opaque), 1);
    CHECK_EQ(a.spriteEventAt(a.opaque, 0, &event), 1);
    CHECK_EQ(event.entity, token);
    CHECK_EQ(event.kind, static_cast<unsigned int>(SUPERSONIC_ANIM_EVENT_SPRITE_FRAME));
    CHECK_EQ(event.name, blocks.events.nameId(blocks.events.opaque, "step"));
    CHECK_EQ(event.frame, 3u);
    CHECK_EQ(event.clip, 0u);
    CHECK_EQ(event.time, 0.0f);
    CHECK_EQ(event.reserved, 0u);
    CHECK_EQ(a.spriteEventAt(a.opaque, 1, &event), 0);
}

// REVIEW PASS (S18): a script runs only inside a tick, so whatever the block lets it read is read BY THE SIMULATION, and the simulation may read only what a replay
// reproduces. The skeletal event list and an animator's `finished` are the FRAME clock's (AnimationSystem::Advance, once a frame, outside the hash, absent headless), so a
// script that let one decide anything (a footstep sound is the header's own example) made the hash a function of the frame rate. Two worlds the hash cannot tell apart, one
// of which has a skeletal event pending and a finished clip, must give a script exactly the same answers to everything the block can be asked, and the same hash after it.
static void testNoReadOfTheAnimationBlockDependsOnTheFrameClock() {
    struct World {
        entt::registry registry;
        entt::entity entity{entt::null};
        SupersonicEntity token{0};
    };
    const auto build = [](World& w, bool frameClockState) {
        EntityIds::Attach(w.registry);
        w.entity = addFlipbook(w.registry, {{1, "step"}});
        w.registry.emplace<TransformComponent>(w.entity);
        auto& animator = w.registry.emplace<AnimatorComponent>(w.entity);
        EntityIds::Assign(w.registry, w.entity);
        w.token = ScriptEngine::TokenOf(w.registry, w.entity);
        if (frameClockState) {
            animator.finished = true;
            auto& lists = w.registry.ctx().emplace<AnimationEvents>();
            AnimationEvent key;
            key.entity = w.entity;
            key.kind = AnimationEvent::SkeletalKey;
            key.nameId = EventQueue::NameId("footstep");
            key.name = "footstep";
            key.clip = "walk";
            lists.skeletal.push_back(key);
        }
    };
    World quiet, busy;
    build(quiet, false);
    build(busy, true);
    CHECK_MSG(StateHash::Compute(quiet.registry) == StateHash::Compute(busy.registry), "the two worlds hash alike: the frame clock's state is not in the hash");

    // The whole read surface of the block, as one list of numbers. (A slot added to the block is a change of its size, pinned above, and has to be added HERE.)
    const auto readEverything = [](World& w) {
        std::vector<long long> answers;
        const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(w.registry);
        const SupersonicScriptAnimationEx& a = blocks.animationEx;
        answers.push_back(a.tweenIsActive(a.opaque, w.token, 0));
        answers.push_back(a.tweenIsFinished(a.opaque, w.token, 0));
        answers.push_back(a.spriteIsFinished(a.opaque, w.token));
        answers.push_back(a.spriteEventCount(a.opaque));
        SupersonicAnimationEvent event;
        answers.push_back(a.spriteEventAt(a.opaque, 0, &event));
        return answers;
    };
    CHECK_MSG(readEverything(quiet) == readEverything(busy), "everything a script can read of the animation block is the same in a world with a skeletal event pending and a clip finished");

    // And what a script does with what it CAN read: the sound it plays on the strength of an answer enters the audio ledger, which the hash folds, so the hash after it must not
    // depend on the frame clock either. (With the skeletal reads this was the footstep script the header first advertised, and it did.)
    const auto sound = [](World& w) {
        const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(w.registry);
        const SupersonicScriptAnimationEx& a = blocks.animationEx;
        if (a.spriteEventCount(a.opaque) > 0 || a.spriteIsFinished(a.opaque, w.token)) blocks.audio.play(blocks.audio.opaque, "step.wav", 1.0f, 1.0f, 0, 0);
        blocks.audio.play(blocks.audio.opaque, "always.wav", 1.0f, 1.0f, 0, 0);
    };
    sound(quiet);
    sound(busy);
    CHECK_MSG(StateHash::Compute(quiet.registry) == StateHash::Compute(busy.registry), "a tick script that plays a sound on what the block lets it read leaves the two worlds hashing alike");
    // The frame clock's state is still there, untouched: nothing in the block read it, wrote it or cleared it.
    CHECK_MSG(busy.registry.get<AnimatorComponent>(busy.entity).finished && busy.registry.ctx().find<AnimationEvents>() != nullptr &&
                  busy.registry.ctx().find<AnimationEvents>()->skeletal.size() == 1u,
              "and the skeletal list and the finished flag are as the frame left them");
}

static void testTheAnimationExBlockToleratesAnOpaqueOfNull() {
    entt::registry registry;
    const entt::entity entity = addFlipbook(registry, {{1, "step"}});
    registry.emplace<TransformComponent>(entity);
    registry.emplace<AnimatorComponent>(entity).finished = true;
    const SupersonicEntity token = ScriptEngine::TokenOf(registry, entity);
    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry);
    const SupersonicScriptAnimationEx& a = blocks.animationEx;
    SpriteEvents::Collect(registry, 0.25f);
    SpriteAnimationSystem::Update(registry, 0.25f);
    const float zero[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    const float one[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    SupersonicAnimationEvent event;

    for (const SupersonicEntity t : {SupersonicEntity{0}, token}) {
        CHECK_EQ(a.tweenStart(nullptr, t, SUPERSONIC_TWEEN_POSITION, 0, SUPERSONIC_TWEEN_ONCE, zero, one, 1.0f, nullptr), 0u);
        CHECK_EQ(a.tweenStop(nullptr, t, 0), 0u);
        CHECK_EQ(a.tweenIsActive(nullptr, t, 0), 0);
        CHECK_EQ(a.tweenIsFinished(nullptr, t, 1), 0);
        a.spritePlay(nullptr, t);
        a.spriteStop(nullptr, t);
        a.spriteRestart(nullptr, t);
        a.spriteSetFrame(nullptr, t, 3);
        CHECK_EQ(a.spriteIsFinished(nullptr, t), 0);
    }
    CHECK_EQ(a.spriteEventCount(nullptr), 0);
    CHECK_EQ(a.spriteEventAt(nullptr, 0, &event), 0);
    CHECK_MSG(registry.try_get<TweenComponent>(entity) == nullptr && registry.get<SpriteAnimationComponent>(entity).frame == 1u && registry.get<SpriteAnimationComponent>(entity).playing,
              "a null opaque writes nothing to the registry it was never given");
    CHECK_EQ(a.spriteEventCount(blocks.animationEx.opaque), 1);   // and the one the real opaque reads is still there
}

static void testTheEmitterBlockRunsAnEmittersPlayControl() {
    entt::registry registry;
    const entt::entity entity = addEmitterEntity(registry, 30.0f);
    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry);
    const SupersonicScriptEmitter& e = blocks.emitter;
    const SupersonicEntity token = ScriptEngine::TokenOf(registry, entity);
    auto& emitter = registry.get<ParticleEmitterComponent>(entity);

    CHECK_MSG(emitter.playState == EmitterPlayState::Idle, "the premise: an emitter with playOnAwake off waits");
    ParticleSystem::Update(registry, 1.0f);
    CHECK_MSG(emitter.spawnCount == 0u, "and throws nothing until it is told to");

    e.play(e.opaque, token);
    CHECK_MSG(emitter.playState == EmitterPlayState::Playing, "play starts it");
    ParticleSystem::Update(registry, 0.5f);
    CHECK_MSG(emitter.spawnCount == 15u && liveParticles(emitter) == 15u, "and the frame's update throws what the rate says (30 a second for half a second)");

    e.pause(e.opaque, token);
    CHECK_MSG(emitter.playState == EmitterPlayState::Paused, "pause freezes it");
    ParticleSystem::Update(registry, 0.5f);
    CHECK_MSG(emitter.spawnCount == 15u, "a paused emitter throws nothing");
    e.play(e.opaque, token);
    CHECK_MSG(emitter.playState == EmitterPlayState::Playing && emitter.spawnCount == 15u && liveParticles(emitter) == 15u, "play resumes it where it was, and keeps the pool");

    e.clear(e.opaque, token);
    CHECK_MSG(liveParticles(emitter) == 0u && emitter.playState == EmitterPlayState::Playing, "clear removes what is alive and leaves a playing emitter playing");

    ParticleSystem::Update(registry, 0.5f);
    CHECK_MSG(liveParticles(emitter) > 0u, "the control: it goes on emitting");
    e.stop(e.opaque, token);
    CHECK_MSG(emitter.playState == EmitterPlayState::Stopped, "stop ends emission");
    const uint64_t counted = emitter.spawnCount;
    ParticleSystem::Update(registry, 0.5f);
    CHECK_MSG(emitter.spawnCount == counted && liveParticles(emitter) > 0u, "nothing new is thrown and the live ones are still there to finish");

    e.play(e.opaque, token);
    CHECK_MSG(emitter.playState == EmitterPlayState::Playing && emitter.systemTime == 0.0f && emitter.spawnCount == counted,
              "play after a stop begins a new run (the run's clock at 0) and the fountain's sequence goes on");
}

static void testTheEmitterBlocksBurstAddsUpAndRefusesWhatIsNotPositive() {
    entt::registry registry;
    const entt::entity entity = addEmitterEntity(registry, 0.0f);
    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry);
    const SupersonicScriptEmitter& e = blocks.emitter;
    const SupersonicEntity token = ScriptEngine::TokenOf(registry, entity);
    auto& emitter = registry.get<ParticleEmitterComponent>(entity);

    e.burst(e.opaque, token, 5);
    e.burst(e.opaque, token, 3);
    CHECK_MSG(emitter.pendingBurst == 8u, "bursts add up");
    e.burst(e.opaque, token, 0);
    e.burst(e.opaque, token, -4);
    e.burst(e.opaque, token, std::numeric_limits<int>::min());
    CHECK_MSG(emitter.pendingBurst == 8u, "a count of 0 or less asks for nothing (and does not become four billion)");
    CHECK_MSG(emitter.playState == EmitterPlayState::Idle, "and a burst does not start an idle emitter");

    ParticleSystem::Update(registry, 1.0f / 60.0f);
    CHECK_MSG(emitter.pendingBurst == 0u && emitter.spawnCount == 8u && liveParticles(emitter) == 8u, "the next update throws all eight");
    CHECK_MSG(emitter.playState == EmitterPlayState::Idle, "still idle: the burst was the script's, not a run's");

    for (int i = 0; i < 3; ++i) e.burst(e.opaque, token, std::numeric_limits<int>::max());
    CHECK_MSG(emitter.pendingBurst == 0xFFFFFFFFu, "the requests saturate and do not wrap");
}

static void testTheEmitterBlockRefusesATokenThatNamesNothingAndAnEntityWithNoEmitter() {
    entt::registry registry;
    const entt::entity entity = addEmitterEntity(registry, 30.0f);
    const entt::entity plain = registry.create();
    registry.emplace<TransformComponent>(plain);
    const entt::entity doomed = addEmitterEntity(registry, 30.0f);
    const SupersonicEntity entityToken = ScriptEngine::TokenOf(registry, entity);
    const SupersonicEntity plainToken = ScriptEngine::TokenOf(registry, plain);
    const SupersonicEntity stale = ScriptEngine::TokenOf(registry, doomed);
    registry.destroy(doomed);
    CHECK_MSG(ScriptEngine::EntityOf(registry, stale) == entt::null, "the premise: the stale token names nothing");

    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry);
    const SupersonicScriptEmitter& e = blocks.emitter;
    for (const SupersonicEntity token : {SupersonicEntity{0}, stale, plainToken}) {
        e.play(e.opaque, token);
        e.pause(e.opaque, token);
        e.stop(e.opaque, token);
        e.clear(e.opaque, token);
        e.burst(e.opaque, token, 10);
    }
    const auto& emitter = registry.get<ParticleEmitterComponent>(entity);
    CHECK_MSG(emitter.playState == EmitterPlayState::Idle && emitter.pendingBurst == 0u && emitter.spawnCount == 0u,
              "a token that names nothing, one of a destroyed entity and one of an entity with no emitter write nothing to the emitter that is there");
    CHECK_MSG(!registry.all_of<ParticleEmitterComponent>(plain), "and make no emitter on the entity that has none");

    e.play(e.opaque, entityToken);
    CHECK_MSG(emitter.playState == EmitterPlayState::Playing, "the control: the live token is acted on");
}

static void testTheEmitterBlockToleratesAnOpaqueOfNull() {
    entt::registry registry;
    const entt::entity entity = addEmitterEntity(registry, 30.0f);
    const SupersonicEntity token = ScriptEngine::TokenOf(registry, entity);
    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry);
    const SupersonicScriptEmitter& e = blocks.emitter;
    for (const SupersonicEntity t : {SupersonicEntity{0}, token}) {
        e.play(nullptr, t);
        e.pause(nullptr, t);
        e.stop(nullptr, t);
        e.clear(nullptr, t);
        e.burst(nullptr, t, 10);
    }
    const auto& emitter = registry.get<ParticleEmitterComponent>(entity);
    CHECK_MSG(emitter.playState == EmitterPlayState::Idle && emitter.pendingBurst == 0u, "a null opaque is the answer of a token that names nothing, and no crash");
}

namespace {

// What a registered script saw through ctx->animationEx on each call, and the tween and flipbook it was pointed at.
struct AnimScriptSeen {
    int calls{0};
    int blockPresent{0};
    unsigned int started{0};
    int activeAfterStart{-1};
    int spriteEvents{0};
    int spriteFinishedKinds{0};
};
AnimScriptSeen g_animSeen;
SupersonicEntity g_animTweenTarget = 0;
SupersonicEntity g_animFlipbook = 0;

void animationExScript(SupersonicScriptContext* ctx) {
    const SupersonicScriptAnimationEx* a = ctx->animationEx;
    ++g_animSeen.calls;
    if (!a) return;
    g_animSeen.blockPresent = 1;
    if (g_animSeen.started == 0) {
        const float from[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        const float to[4] = {4.0f, 0.0f, 0.0f, 0.0f};
        g_animSeen.started = a->tweenStart(a->opaque, g_animTweenTarget, SUPERSONIC_TWEEN_POSITION, 0, SUPERSONIC_TWEEN_ONCE, from, to, 1.0f, nullptr);
        g_animSeen.activeAfterStart = a->tweenIsActive(a->opaque, g_animTweenTarget, g_animSeen.started);
    }
    const int count = a->spriteEventCount(a->opaque);
    for (int i = 0; i < count; ++i) {
        SupersonicAnimationEvent event;
        if (!a->spriteEventAt(a->opaque, i, &event)) continue;
        if (event.entity != g_animFlipbook) continue;
        if (event.kind == SUPERSONIC_ANIM_EVENT_SPRITE_FRAME) ++g_animSeen.spriteEvents;
        if (event.kind == SUPERSONIC_ANIM_EVENT_SPRITE_FINISHED) ++g_animSeen.spriteFinishedKinds;
    }
}

SupersonicEntity g_emitterTarget = 0;
int g_emitterScriptRuns = 0;
int g_emitterBlockWasNull = 0;

void emitterDriverScript(SupersonicScriptContext* ctx) {
    ++g_emitterScriptRuns;
    if (ctx->emitter == nullptr) { ++g_emitterBlockWasNull; return; }
    const SupersonicScriptEmitter* e = ctx->emitter;
    if (g_emitterScriptRuns == 1) e->play(e->opaque, g_emitterTarget);
    if (g_emitterScriptRuns == 2) e->burst(e->opaque, g_emitterTarget, 6);
    if (g_emitterScriptRuns == 3) e->pause(e->opaque, g_emitterTarget);
}

SupersonicEntity g_effectToken = 0;
SupersonicEntity g_effectTokenAtAsk = 0;
int g_effectScriptRuns = 0;
int g_effectBlockWasNull = 0;
std::string g_effectPath;

void effectDriverScript(SupersonicScriptContext* ctx) {
    ++g_effectScriptRuns;
    if (ctx->effects == nullptr) { ++g_effectBlockWasNull; return; }
    const SupersonicScriptEffects* fx = ctx->effects;
    if (g_effectScriptRuns == 1) {
        SupersonicEffectParams params{};
        params.flags = SUPERSONIC_EFFECT_COUNT_SCALE;
        params.countScale = 0.5f;
        const float where[3] = {1.0f, 2.0f, 3.0f};
        g_effectToken = fx->playEffect(fx->opaque, g_effectPath.c_str(), where, &params);
        g_effectTokenAtAsk = g_effectToken;
    }
    if (g_effectScriptRuns == 3) fx->stopEffect(fx->opaque, g_effectToken);
}

}  // namespace

// A registered script through the real pass: the pass hands it the block, a tween it starts runs on the tick steps that follow, and it reads the sprite events of the tick it runs in.
static void testAScriptStartsATweenAndHearsASpriteEventThroughTheRealPass() {
    entt::registry registry;
    const entt::entity mover = addTweenable(registry);   // no script of its own: a scripted entity's write-back would race the first value
    const entt::entity flip = addFlipbook(registry, {{2, "land"}});
    const entt::entity runner = registry.create();
    registry.emplace<TransformComponent>(runner);
    registry.emplace<ScriptComponent>(runner).scriptName = "AbiAnimationEx";
    g_animTweenTarget = ScriptEngine::TokenOf(registry, mover);
    g_animFlipbook = ScriptEngine::TokenOf(registry, flip);
    g_animSeen = AnimScriptSeen{};
    ScriptRegistry::Get().Register("AbiAnimationEx", &animationExScript, ScriptRegistry::Origin::Plugin);

    // The order of the engine's tick: the sprites step (collect, flipbooks, tweens), then the scripts.
    for (int tickNumber = 0; tickNumber < 6; ++tickNumber) {
        SpriteEvents::Collect(registry, 0.25f);
        SpriteAnimationSystem::Update(registry, 0.25f);
        TweenSystem::Update(registry, 0.25f);
        ScriptEngine::Update(registry, 0.25f);
        ScriptEngine::ApplyPendingCommands(registry);
        if (tickNumber == 0) CHECK_MSG(registry.get<TransformComponent>(mover).position.x == 0.0f, "the tween's first value is written at once");
        if (tickNumber == 1) CHECK_EQ(registry.get<TransformComponent>(mover).position.x, 1.0f);   // the script started it at tick 0; this tick's step moved it a quarter
    }
    CHECK_EQ(g_animSeen.blockPresent, 1);
    CHECK_NE(g_animSeen.started, 0u);
    CHECK_EQ(g_animSeen.activeAfterStart, 1);
    CHECK_MSG(registry.get<TransformComponent>(mover).position.x == 4.0f && !registry.all_of<TweenComponent>(mover), "the tween ran to its end on the tick steps and was removed");
    CHECK_EQ(g_animSeen.spriteEvents, 1);   // cell 2 was entered on one tick, and the script ran on that tick
    CHECK_EQ(g_animSeen.spriteFinishedKinds, 1);
    ScriptRegistry::Get().UnregisterPluginScripts();
}

// ---- The camera block (14.14, S16) ----

namespace {

// A rig camera in a registry in use: the scene's primary camera follows a target that stands at (5, 3). A second rig camera that is NOT primary is made FIRST, so that "the primary
// camera" cannot be mistaken for "the first camera"; a camera with no rig and an entity that is no camera are there for the answers of 0.
struct CameraWorld {
    entt::registry registry;
    entt::entity decoy{entt::null};     // a rig camera, not primary, made first
    entt::entity camera{entt::null};    // the primary rig camera
    entt::entity plainCamera{entt::null};
    entt::entity target{entt::null};
    entt::entity other{entt::null};
    entt::entity prop{entt::null};

    CameraWorld() {
        EntityIds::Attach(registry);
        decoy = makeCamera(false, true);
        camera = makeCamera(true, true);
        plainCamera = makeCamera(false, false);
        target = makeEntity(glm::vec3(5.0f, 3.0f, 0.0f));
        other = makeEntity(glm::vec3(-4.0f, 1.0f, 0.0f));
        prop = makeEntity(glm::vec3(0.0f));
        registry.get<CameraFollowComponent>(camera).target.id = EntityIds::Of(registry, target);
    }
    entt::entity makeEntity(const glm::vec3& at) {
        const entt::entity entity = registry.create();
        registry.emplace<TransformComponent>(entity).position = at;
        EntityIds::Assign(registry, entity);
        return entity;
    }
    entt::entity makeCamera(bool primary, bool rig) {
        const entt::entity entity = registry.create();
        auto& view = registry.emplace<CameraComponent>(entity);
        view.projection = CameraComponent::Projection::Orthographic;
        view.orthoHeight = 10.0f;
        view.isPrimary = primary;
        view.position = glm::vec3(0.0f, 0.0f, 20.0f);
        if (rig) registry.emplace<CameraFollowComponent>(entity);
        return entity;
    }
    SupersonicEntity token(entt::entity entity) { return ScriptEngine::TokenOf(registry, entity); }
    CameraFollowComponent& rig(entt::entity entity) { return registry.get<CameraFollowComponent>(entity); }
};

}

// The four calls reach the rig of the camera they name, the token 0 is the PRIMARY camera and not the first one, and every call answers 1 only when it reached a rig and wrote.
static void testTheCameraBlockWritesTheRigOfTheCameraItNamesAndAnswersForWhatItReached() {
    CameraWorld world;
    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(world.registry);
    const SupersonicScriptCamera& c = blocks.camera;
    CHECK(c.opaque == &world.registry);

    // shake: adds, by token and by the token 0, and holds to 1.
    CHECK_EQ(c.shake(c.opaque, world.token(world.camera), 0.4f), 1);
    CHECK_EQ(world.rig(world.camera).trauma, 0.4f);
    CHECK_EQ(c.shake(c.opaque, 0, 0.3f), 1);
    CHECK_NEAR(world.rig(world.camera).trauma, 0.7f);
    CHECK_MSG(world.rig(world.decoy).trauma == 0.0f, "the token 0 is the primary camera, and the camera made first (which is no primary) was not touched");
    CHECK_EQ(c.shake(c.opaque, world.token(world.camera), 0.6f), 1);
    CHECK_EQ(world.rig(world.camera).trauma, 1.0f);
    CHECK_EQ(c.shake(c.opaque, world.token(world.decoy), 0.25f), 1);
    CHECK_EQ(world.rig(world.decoy).trauma, 0.25f);

    // shake: a number it cannot use adds nothing and answers 0.
    world.rig(world.camera).trauma = 0.5f;
    const float kNaN = std::numeric_limits<float>::quiet_NaN();
    const float kInf = std::numeric_limits<float>::infinity();
    for (const float bad : {0.0f, -0.5f, -kInf, kNaN, kInf}) {
        CHECK_EQ(c.shake(c.opaque, world.token(world.camera), bad), 0);
        CHECK_EQ(c.shake(c.opaque, 0, bad), 0);
    }
    CHECK_EQ(world.rig(world.camera).trauma, 0.5f);

    // setTarget: a token points the rig at the entity's stable id; 0 clears; a token that names nothing keeps what the rig had.
    CHECK_EQ(c.setTarget(c.opaque, world.token(world.camera), world.token(world.other)), 1);
    CHECK_EQ(world.rig(world.camera).target.id, EntityIds::Of(world.registry, world.other));
    CHECK_EQ(c.setTarget(c.opaque, 0, world.token(world.target)), 1);
    CHECK_EQ(world.rig(world.camera).target.id, EntityIds::Of(world.registry, world.target));
    CHECK_MSG(world.rig(world.decoy).target.id == EntityIds::kNone, "the token 0 pointed the primary camera and not the first");
    const SupersonicEntity gone = world.token(world.prop);
    world.registry.destroy(world.prop);
    CHECK_EQ(c.setTarget(c.opaque, 0, gone), 0);
    CHECK_MSG(world.rig(world.camera).target.id == EntityIds::Of(world.registry, world.target), "a destroyed entity's token is a mistake and not a clear: the rig keeps its target");
    CHECK_EQ(c.setTarget(c.opaque, 0, SupersonicEntity{0x7fffffffffffull}), 0);
    CHECK_EQ(c.setTarget(c.opaque, 0, 0), 1);
    CHECK_EQ(world.rig(world.camera).target.id, EntityIds::kNone);

    // setZoom: a height, 0 lets go, below zero and not finite change nothing and answer 0.
    CHECK_EQ(c.setZoom(c.opaque, world.token(world.camera), 6.0f), 1);
    CHECK_EQ(world.rig(world.camera).zoomTarget, 6.0f);
    CHECK_EQ(c.setZoom(c.opaque, 0, 4.5f), 1);
    CHECK_EQ(world.rig(world.camera).zoomTarget, 4.5f);
    CHECK_EQ(world.rig(world.decoy).zoomTarget, 0.0f);
    for (const float bad : {-0.001f, -kInf, kNaN, kInf}) {
        CHECK_EQ(c.setZoom(c.opaque, 0, bad), 0);
        CHECK_EQ(world.rig(world.camera).zoomTarget, 4.5f);
    }
    CHECK_EQ(c.setZoom(c.opaque, 0, 0.0f), 1);
    CHECK_EQ(world.rig(world.camera).zoomTarget, 0.0f);

    // cut: the rig's next tick puts the camera on its goal; the token 0 is the primary camera.
    world.rig(world.camera).initialised = true;
    world.rig(world.camera).velocity = glm::vec2(3.0f, -2.0f);
    world.rig(world.decoy).initialised = true;
    CHECK_EQ(c.cut(c.opaque, 0), 1);
    CHECK(!world.rig(world.camera).initialised);
    CHECK(world.rig(world.camera).velocity == glm::vec2(0.0f));
    CHECK_MSG(world.rig(world.decoy).initialised, "the decoy was not cut");
    CHECK_EQ(c.cut(c.opaque, world.token(world.decoy)), 1);
    CHECK(!world.rig(world.decoy).initialised);

    // A camera with no rig, an entity that is no camera and a token that names nothing: 0 from all four, and nothing written anywhere.
    const SupersonicEntity plain = world.token(world.plainCamera);
    const SupersonicEntity notACamera = world.token(world.other);
    for (const SupersonicEntity token : {plain, notACamera, gone, SupersonicEntity{0x7fffffffffffull}}) {
        CHECK_EQ(c.shake(c.opaque, token, 0.5f), 0);
        CHECK_EQ(c.setTarget(c.opaque, token, world.token(world.target)), 0);
        CHECK_EQ(c.setZoom(c.opaque, token, 5.0f), 0);
        CHECK_EQ(c.cut(c.opaque, token), 0);
    }
    CHECK_MSG(!world.registry.all_of<CameraFollowComponent>(world.plainCamera) && !world.registry.all_of<CameraFollowComponent>(world.other),
              "a refused call makes no rig where there was none");
    CHECK_EQ(world.rig(world.camera).trauma, 0.5f);
    CHECK_EQ(world.rig(world.camera).zoomTarget, 0.0f);
}

// With no camera in the scene the token 0 names nothing; with a camera that has no rig it names a camera that cannot be written; a null opaque is nobody's registry.
static void testTheCameraBlockToleratesNoCameraAndANullOpaque() {
    {
        entt::registry registry;
        const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry);
        const SupersonicScriptCamera& c = blocks.camera;
        CHECK_EQ(c.shake(c.opaque, 0, 0.5f), 0);
        CHECK_EQ(c.setTarget(c.opaque, 0, 0), 0);
        CHECK_EQ(c.setZoom(c.opaque, 0, 5.0f), 0);
        CHECK_EQ(c.cut(c.opaque, 0), 0);
    }
    {
        // A scene whose only camera has no rig: the token 0 finds the camera and the camera has nothing to write.
        CameraWorld world;
        world.registry.remove<CameraFollowComponent>(world.camera);
        world.registry.remove<CameraFollowComponent>(world.decoy);
        const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(world.registry);
        const SupersonicScriptCamera& c = blocks.camera;
        CHECK_EQ(c.shake(c.opaque, 0, 0.5f), 0);
        CHECK_EQ(c.setZoom(c.opaque, 0, 5.0f), 0);
        CHECK_EQ(c.cut(c.opaque, 0), 0);
        CHECK_EQ(c.setTarget(c.opaque, 0, world.token(world.target)), 0);
    }
    {
        CameraWorld world;
        const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(world.registry);
        const SupersonicScriptCamera& c = blocks.camera;
        const SupersonicEntity cameraToken = world.token(world.camera);
        CHECK_EQ(c.shake(nullptr, cameraToken, 0.5f), 0);
        CHECK_EQ(c.setTarget(nullptr, cameraToken, 0), 0);
        CHECK_EQ(c.setZoom(nullptr, cameraToken, 5.0f), 0);
        CHECK_EQ(c.cut(nullptr, cameraToken), 0);
        CHECK_MSG(world.rig(world.camera).trauma == 0.0f && world.rig(world.camera).target.id == EntityIds::Of(world.registry, world.target) && world.rig(world.camera).zoomTarget == 0.0f,
                  "a null opaque writes nothing to a registry it was never given");
    }
}

// A switched-off primary camera is not the scene's camera (FindPrimaryCamera, which the renderer uses too): the token 0 follows the picture.
static void testTheTokenZeroFollowsTheCameraThePictureIsMadeFrom() {
    CameraWorld world;
    world.registry.get<CameraComponent>(world.camera).isPrimary = false;
    world.registry.get<CameraComponent>(world.decoy).isPrimary = true;
    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(world.registry);
    const SupersonicScriptCamera& c = blocks.camera;
    CHECK_EQ(c.shake(c.opaque, 0, 0.3f), 1);
    CHECK_EQ(world.rig(world.decoy).trauma, 0.3f);
    CHECK_EQ(world.rig(world.camera).trauma, 0.0f);
    CHECK_EQ(c.setZoom(c.opaque, 0, 7.0f), 1);
    CHECK_EQ(world.rig(world.decoy).zoomTarget, 7.0f);
    CHECK_EQ(world.rig(world.camera).zoomTarget, 0.0f);
}

namespace {

// What the camera script of the next case asks of the camera, and what it was answered.
struct CameraAsk {
    float shake{0.0f};
    SupersonicEntity target{0};
    bool setTarget{false};
    float zoom{-1.0f};
    bool cut{false};
    int answers[4]{-1, -1, -1, -1};
};
CameraAsk g_cameraAsk;

void cameraScript(SupersonicScriptContext* ctx) {
    const SupersonicScriptCamera* camera = ctx->camera;
    if (g_cameraAsk.shake > 0.0f) g_cameraAsk.answers[0] = camera->shake(camera->opaque, 0, g_cameraAsk.shake);
    if (g_cameraAsk.setTarget) g_cameraAsk.answers[1] = camera->setTarget(camera->opaque, 0, g_cameraAsk.target);
    if (g_cameraAsk.zoom >= 0.0f) g_cameraAsk.answers[2] = camera->setZoom(camera->opaque, 0, g_cameraAsk.zoom);
    if (g_cameraAsk.cut) g_cameraAsk.answers[3] = camera->cut(camera->opaque, 0);
}

void secondCameraScript(SupersonicScriptContext* ctx) {
    ctx->camera->shake(ctx->camera->opaque, 0, 0.3f);
}

}

// What a script asks in the script pass is in the picture of the SAME tick: the rig runs after every script, so a cut and a target in one pass put the camera on the target in the tick that asked.
static void testACameraCallInAScriptIsInTheCameraOfTheSameTick() {
    ScriptRegistry::Get().Register("AbiCameraScript", &cameraScript, ScriptRegistry::Origin::Plugin);
    ScriptRegistry::Get().Register("AbiSecondCameraScript", &secondCameraScript, ScriptRegistry::Origin::Plugin);
    {
        CameraWorld world;
        world.registry.get<CameraFollowComponent>(world.camera).target.id = EntityIds::kNone;
        world.rig(world.camera).traumaDecay = 0.0f;
        world.rig(world.camera).model = CameraFollowComponent::Model::Damped;
        addScripted(world.registry, "AbiCameraScript", glm::vec3(0.0f));
        g_cameraAsk = CameraAsk{};
        g_cameraAsk.shake = 0.5f;
        g_cameraAsk.target = ScriptEngine::TokenOf(world.registry, world.target);
        g_cameraAsk.setTarget = true;
        g_cameraAsk.zoom = 3.0f;
        g_cameraAsk.cut = true;

        // The rig has already run once with no target (it leaves the camera where it is), so what moves it below is the script.
        CameraFollowSystem::Update(world.registry, 1.0f / 60.0f);
        CHECK_EQ(world.registry.get<CameraComponent>(world.camera).position.x, 0.0f);
        tick(world.registry);
        for (int i = 0; i < 4; ++i) CHECK_MSG(g_cameraAsk.answers[i] == 1, "the script's call " + std::to_string(i) + " reached the rig: " + std::to_string(g_cameraAsk.answers[i]));
        CameraFollowSystem::Update(world.registry, 1.0f / 60.0f);
        const CameraComponent& view = world.registry.get<CameraComponent>(world.camera);
        CHECK_MSG(view.position.x == 5.0f && view.position.y == 3.0f, "the cut put the camera exactly on the target the script chose, in the tick that asked");
        CHECK_MSG(view.orthoHeight == 3.0f, "and the zoom on the height the script asked for");
        CHECK_EQ(world.rig(world.camera).trauma, 0.5f);
        CHECK_EQ(world.rig(world.camera).target.id, EntityIds::Of(world.registry, world.target));
    }
    {
        // Two scripts that shake in one pass add, whichever runs first.
        float traumaOf[2] = {-1.0f, -1.0f};
        for (int order = 0; order < 2; ++order) {
            CameraWorld world;
            world.rig(world.camera).traumaDecay = 0.0f;
            addScripted(world.registry, order == 0 ? "AbiCameraScript" : "AbiSecondCameraScript", glm::vec3(0.0f));
            addScripted(world.registry, order == 0 ? "AbiSecondCameraScript" : "AbiCameraScript", glm::vec3(0.0f));
            g_cameraAsk = CameraAsk{};
            g_cameraAsk.shake = 0.2f;
            tick(world.registry);
            traumaOf[order] = world.rig(world.camera).trauma;
        }
        CHECK_NEAR(traumaOf[0], 0.5f);
        CHECK_MSG(std::memcmp(&traumaOf[0], &traumaOf[1], sizeof(float)) == 0, "two shakes in one pass from a trauma of zero add to the same bits in either order (a + b == b + a)");
    }
    {
        // The same two scripts from a trauma that is NOT zero. Float addition is not associative, so (t + a) + b and (t + b) + a can differ in the last bit: what the rig
        // holds is the shakes folded one after the other IN THE ORDER THE SCRIPTS RAN IN, which is the pool's order and so the same in every run and every replay, and not
        // an order-free sum (the review of S16: the header and UPGRADING said "in either order, with the same bits", which only a start from zero makes true).
        float traumaOf[2] = {-1.0f, -1.0f};
        for (int order = 0; order < 2; ++order) {
            CameraWorld world;
            world.rig(world.camera).traumaDecay = 0.0f;
            world.rig(world.camera).trauma = 0.02f;
            addScripted(world.registry, order == 0 ? "AbiCameraScript" : "AbiSecondCameraScript", glm::vec3(0.0f));
            addScripted(world.registry, order == 0 ? "AbiSecondCameraScript" : "AbiCameraScript", glm::vec3(0.0f));
            g_cameraAsk = CameraAsk{};
            g_cameraAsk.shake = 0.2f;
            tick(world.registry);
            traumaOf[order] = world.rig(world.camera).trauma;
        }
        const float aThenB = CameraFollow::AddTrauma(CameraFollow::AddTrauma(0.02f, 0.2f), 0.3f);   // 0x3f051eb8
        const float bThenA = CameraFollow::AddTrauma(CameraFollow::AddTrauma(0.02f, 0.3f), 0.2f);   // 0x3f051eb9
        CHECK_MSG(std::memcmp(&aThenB, &bThenA, sizeof(float)) != 0, "the premise: from 0.02 the two orders of 0.2 and 0.3 differ in the last bit");
        for (int order = 0; order < 2; ++order) {
            CHECK_NEAR(traumaOf[order], 0.52f);
            CHECK_MSG(std::memcmp(&traumaOf[order], &aThenB, sizeof(float)) == 0 || std::memcmp(&traumaOf[order], &bThenA, sizeof(float)) == 0,
                      "the trauma is the shakes folded in the order they ran in, one of the two sequential results and never another number");
        }
    }
    forgetProbes();
}

static void testAScriptRunThroughTheEnginePassIsHandedTheEmitterBlockAndItsCallsLand() {
    entt::registry registry;
    const entt::entity target = addEmitterEntity(registry, 0.0f);
    g_emitterTarget = ScriptEngine::TokenOf(registry, target);
    g_emitterScriptRuns = 0;
    g_emitterBlockWasNull = 0;
    ScriptRegistry::Get().Register("AbiEmitterDriver", &emitterDriverScript, ScriptRegistry::Origin::Plugin);
    addScripted(registry, "AbiEmitterDriver", glm::vec3(0.0f));

    const auto& emitter = registry.get<ParticleEmitterComponent>(target);
    tick(registry);
    CHECK_MSG(g_emitterBlockWasNull == 0 && emitter.playState == EmitterPlayState::Playing, "the pass hands a script the block, and play from the first tick lands");
    tick(registry);
    CHECK_MSG(emitter.pendingBurst == 6u, "a burst from the second tick is pending for the frame's update");
    tick(registry);
    CHECK_MSG(emitter.playState == EmitterPlayState::Paused, "and a pause from the third");
    ScriptRegistry::Get().UnregisterPluginScripts();
}

static void testTheEmitterBlocksCallsAreInNoHash() {
    entt::registry registry;
    const entt::entity entity = addEmitterEntity(registry, 60.0f);
    registry.emplace<TagComponent>(entity, "E");
    const SupersonicScriptEmitter e = ScriptEngine::MakeBlocks(registry).emitter;
    const SupersonicEntity token = ScriptEngine::TokenOf(registry, entity);
    const uint64_t before = StateHash::Compute(registry);
    e.play(e.opaque, token);
    e.burst(e.opaque, token, 9);
    for (int i = 0; i < 30; ++i) ParticleSystem::Update(registry, 1.0f / 60.0f);
    e.pause(e.opaque, token);
    e.clear(e.opaque, token);
    e.stop(e.opaque, token);
    CHECK_MSG(registry.get<ParticleEmitterComponent>(entity).spawnCount > 0u, "particles were thrown");
    CHECK_MSG(StateHash::Compute(registry) == before, "and the hash did not move");
}


static void testAScriptRunThroughTheEnginePassIsHandedTheEffectsBlockAndItsEffectLandsAtTheEndOfTheTick() {
    g_effectPath = "test_scriptabi_effect.prefab";
    {
        entt::registry source;
        const entt::entity root = source.create();
        source.emplace<TagComponent>(root, "AbiFx");
        source.emplace<TransformComponent>(root);
        auto& emitter = source.emplace<ParticleEmitterComponent>(root);
        emitter.maxParticles = 40;
        emitter.particleLifetime = 0.5f;
        CHECK(PrefabSerializer::SavePrefab(source, root, g_effectPath).ok);
    }
    entt::registry registry;
    g_effectToken = 0;
    g_effectTokenAtAsk = 0;
    g_effectScriptRuns = 0;
    g_effectBlockWasNull = 0;
    ScriptRegistry::Get().Register("AbiEffectDriver", &effectDriverScript, ScriptRegistry::Origin::Plugin);
    addScripted(registry, "AbiEffectDriver", glm::vec3(0.0f));
    const auto effectsOf = [&] {
        std::vector<entt::entity> found;
        for (const auto entity : registry.view<TagComponent>()) {
            if (registry.get<TagComponent>(entity).tag == "AbiFx") found.push_back(entity);
        }
        return found;
    };

    ScriptEngine::Update(registry, 1.0f / 60.0f);   // the script pass of tick 1: it asks
    CHECK_MSG(g_effectBlockWasNull == 0 && g_effectTokenAtAsk != SUPERSONIC_ENTITY_NONE, "the pass hands a script the effects block, and playEffect answers a token");
    CHECK_MSG(effectsOf().empty() && ScriptEngine::EntityOf(registry, g_effectToken) == entt::null, "which names nothing until the end of the tick that asked: no effect yet");
    ScriptEngine::ApplyPendingCommands(registry);   // the commands step of tick 1
    const auto made = effectsOf();
    CHECK_MSG(made.size() == 1u && ScriptEngine::EntityOf(registry, g_effectToken) == made.front(), "the effect is made when the tick's commands are applied, and the token names it");
    if (made.size() != 1u) {
        ScriptRegistry::Get().UnregisterPluginScripts();
        std::remove(g_effectPath.c_str());
        return;
    }
    CHECK_MSG(registry.get<TransformComponent>(made.front()).position == glm::vec3(1.0f, 2.0f, 3.0f) && registry.get<ParticleEmitterComponent>(made.front()).maxParticles == 20u,
              "where the script asked and at the count it asked for");
    tick(registry);   // tick 2
    CHECK_MSG(registry.get<ParticleEmitterComponent>(made.front()).playState != EmitterPlayState::Stopped, "still emitting");
    tick(registry);   // tick 3: stopEffect, applied at its end
    CHECK_MSG(registry.get<ParticleEmitterComponent>(made.front()).playState == EmitterPlayState::Stopped, "and stopped by the end of the tick that asked");
    ScriptRegistry::Get().UnregisterPluginScripts();
    std::remove(g_effectPath.c_str());
}

static void testTheEffectsBlocksCallsAreRefusedWithAnOpaqueOfNullAndATokenThatNamesNothing() {
    entt::registry registry;
    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry);
    const SupersonicScriptEffects& fx = blocks.effects;
    const float where[3] = {0.0f, 0.0f, 0.0f};
    CHECK_MSG(fx.playEffect(nullptr, "x.prefab", where, nullptr) == SUPERSONIC_ENTITY_NONE, "a null opaque plays nothing");
    CHECK_MSG(fx.stopEffect(nullptr, SupersonicEntity{1}) == 0, "and stops nothing");
    CHECK_MSG(fx.setOwner(nullptr, SupersonicEntity{1}, SupersonicEntity{0}) == 0, "and gives nothing an owner");
    CHECK_MSG(fx.setOwner(fx.opaque, SUPERSONIC_ENTITY_NONE, SUPERSONIC_ENTITY_NONE) == 0 && fx.setOwner(fx.opaque, SupersonicEntity{0x7777}, SUPERSONIC_ENTITY_NONE) == 0, "nor for a token of nothing");
    CHECK_MSG(fx.playEffect(fx.opaque, nullptr, where, nullptr) == SUPERSONIC_ENTITY_NONE, "a null path plays nothing");
    CHECK_MSG(fx.stopEffect(fx.opaque, SUPERSONIC_ENTITY_NONE) == 0 && fx.stopEffect(fx.opaque, SupersonicEntity{0x7777}) == 0, "a token that names nothing in this scene stops nothing");
    const auto* queue = registry.ctx().find<ScriptEngine::PendingCommands>();
    CHECK_MSG(queue == nullptr || queue->Empty(), "and queues nothing");
}

static void testTheHeaderAndTheEngineNameTheEndOfTheTickAndNotAFrameBoundaryForQueuedSpawns() {
    const std::string header = readFile("src/core/ScriptPluginApi.h");
    const std::string engine = readFile("src/core/ScriptEngine.cpp");
    CHECK_MSG(!header.empty() && !engine.empty(), "both sources are read from the repository root");
    for (const char* stale : {"until the boundary", "until the frame boundary", "does not exist until the frame boundary"}) {
        CHECK_MSG(header.find(stale) == std::string::npos, std::string("ScriptPluginApi.h does not say '") + stale + "' of a spawn (it is applied at the end of the tick that asked)");
        CHECK_MSG(engine.find(stale) == std::string::npos, std::string("ScriptEngine.cpp does not say '") + stale + "' of a spawn");
    }
    CHECK_MSG(header.find("END OF THE TICK THAT ASKED") != std::string::npos, "the header says in capitals what the queued calls wait for");
}

// ---- 14.16 (S19): the globals block ---------------------------------------------------------------------------------------------------------

namespace {

struct GlobalsSeen {
    bool blockWasNull{true};
    int hadBefore{-1};
    float readBefore{-1.0f};
    int setAnswer{-1};
    float readAfter{-1.0f};
    int hasAfter{-1};
    int stringSet{-1};
    int stringLength{-9};
    char stringOut[16]{};
    int notThere{-9};
} g_globalsSeen;

int g_globalsScriptRuns = 0;

void globalsDriverScript(SupersonicScriptContext* ctx) {
    ++g_globalsScriptRuns;
    g_globalsSeen.blockWasNull = ctx->globals == nullptr;
    if (ctx->globals == nullptr) return;
    const SupersonicScriptGlobals* g = ctx->globals;
    if (g_globalsScriptRuns == 1) {
        g_globalsSeen.hadBefore = g->hasGlobal(g->opaque, "score");
        g_globalsSeen.readBefore = g->getGlobal(g->opaque, "score", 3.5f);
        g_globalsSeen.setAnswer = g->setGlobal(g->opaque, "score", 40.0f);
        g_globalsSeen.readAfter = g->getGlobal(g->opaque, "score", 3.5f);   // in the SAME call: the store acts at once, it is not queued to the end of the tick
        g_globalsSeen.hasAfter = g->hasGlobal(g->opaque, "score");
        g_globalsSeen.stringSet = g->setGlobalString(g->opaque, "slot", "slot B");
        g_globalsSeen.stringLength = g->getGlobalString(g->opaque, "slot", g_globalsSeen.stringOut, static_cast<int>(sizeof(g_globalsSeen.stringOut)));
        g_globalsSeen.notThere = g->getGlobalString(g->opaque, "score", g_globalsSeen.stringOut, 0);   // a number's name holds no string
    }
}

int warningsOfScriptGlobals() {
    int count = 0;
    for (const Log::Entry& entry : Log::Snapshot()) {
        if (entry.level == Log::Level::Warning && entry.category == "ScriptGlobals") ++count;
    }
    return count;
}

entt::entity makeKept(entt::registry& registry, const char* name, bool kept) {
    const entt::entity entity = registry.create();
    registry.emplace<TagComponent>(entity, name);
    registry.emplace<TransformComponent>(entity);
    EntityIds::Assign(registry, entity);
    if (kept) registry.emplace<PersistOnLoadComponent>(entity);
    return entity;
}

} // namespace

static void testAScriptRunThroughTheEnginePassIsHandedTheGlobalsBlockAndItsStoreActsAtOnce() {
    entt::registry registry;
    g_globalsSeen = GlobalsSeen{};
    g_globalsScriptRuns = 0;
    ScriptRegistry::Get().Register("AbiGlobalsDriver", &globalsDriverScript, ScriptRegistry::Origin::Plugin);
    addScripted(registry, "AbiGlobalsDriver", glm::vec3(0.0f));
    const uint64_t before = StateHash::Compute(registry);
    tick(registry);
    ScriptRegistry::Get().UnregisterPluginScripts();

    CHECK_MSG(!g_globalsSeen.blockWasNull, "the pass hands a script the globals block");
    CHECK_MSG(g_globalsSeen.hadBefore == 0 && g_globalsSeen.readBefore == 3.5f, "a name nothing set is not there, and reads as the fallback");
    CHECK_MSG(g_globalsSeen.setAnswer == 1 && g_globalsSeen.readAfter == 40.0f && g_globalsSeen.hasAfter == 1, "a set is stored and read back in the same call: it is not queued to the end of the tick");
    CHECK_MSG(g_globalsSeen.stringSet == 1 && g_globalsSeen.stringLength == 6 && std::string(g_globalsSeen.stringOut) == "slot B", "a string is stored and copied out, with its length");
    CHECK_MSG(g_globalsSeen.notThere == -1, "a name that holds a number holds no string");
    const GlobalState* store = GlobalState::Find(static_cast<const entt::registry&>(registry));
    CHECK_MSG(store != nullptr && store->GetFloat("score") == 40.0f && store->GetString("slot") == "slot B", "and what the script wrote is the engine's store");
    CHECK_MSG(StateHash::Compute(registry) != before, "which is state: the hash moved");
}

// ---- 14.18 (HP13): the animation graph block ---------------------------------------------------------------------------------------------

namespace {

struct GraphScriptSeen {
    int blockWasNull{1};
    int set{-1}, trigger{-1}, unknown{-1}, notATrigger{-1}, notFinite{-1}, noGraph{-1};
    float got{-1.0f}, gotDefault{-1.0f}, gotUnknown{-1.0f};
    int inIdle{-1}, inOtherLayer{-1}, inNamedLayer{-1}, inWalk{-1};
} g_graphSeen;

SupersonicEntity g_graphBare = 0;

void graphDriverScript(SupersonicScriptContext* ctx) {
    g_graphSeen.blockWasNull = ctx->animGraph == nullptr ? 1 : 0;
    if (ctx->animGraph == nullptr) return;
    const SupersonicScriptAnimationGraph* g = ctx->animGraph;
    g_graphSeen.gotDefault = g->getParameter(g->opaque, ctx->entityId, "speed", -5.0f);
    g_graphSeen.set = g->setParameter(g->opaque, ctx->entityId, "speed", 0.75f);
    g_graphSeen.got = g->getParameter(g->opaque, ctx->entityId, "speed", -5.0f);
    g_graphSeen.trigger = g->setTrigger(g->opaque, ctx->entityId, "go");
    g_graphSeen.unknown = g->setParameter(g->opaque, ctx->entityId, "spede", 1.0f);
    g_graphSeen.gotUnknown = g->getParameter(g->opaque, ctx->entityId, "spede", -5.0f);
    g_graphSeen.notATrigger = g->setTrigger(g->opaque, ctx->entityId, "speed");
    g_graphSeen.notFinite = g->setParameter(g->opaque, ctx->entityId, "speed", std::numeric_limits<float>::infinity());
    g_graphSeen.noGraph = g->setParameter(g->opaque, g_graphBare, "speed", 1.0f);
    g_graphSeen.inIdle = g->isInState(g->opaque, ctx->entityId, nullptr, "Idle");
    g_graphSeen.inNamedLayer = g->isInState(g->opaque, ctx->entityId, "Base", "Idle");
    g_graphSeen.inOtherLayer = g->isInState(g->opaque, ctx->entityId, "Top", "Idle");
    g_graphSeen.inWalk = g->isInState(g->opaque, ctx->entityId, "", "Walk");
}

// An animator driven by a graph written beside the test, one step taken (so it is in its entry state).
void graphed(entt::registry& registry, entt::entity entity, bool simulated) {
    const std::filesystem::path path = std::filesystem::temp_directory_path() / "supersonic_scriptabi_hp13.animgraph";
    std::ofstream(path, std::ios::binary) << R"({ "Version": 1,
      "Parameters": [ { "Name": "speed", "Type": "Float", "Default": 0.25 }, { "Name": "go", "Type": "Trigger" } ],
      "Layers": [ { "Name": "Base", "States": [ { "Name": "Idle" }, { "Name": "Walk" } ] } ] })";
    registry.emplace<AnimatorComponent>(entity).simulated = simulated;
    auto& driven = registry.emplace<AnimationGraphComponent>(entity);
    driven.graphPath = path.generic_string();
    AnimationGraphLayerState layer;
    layer.state = "Idle";
    driven.layers.push_back(layer);
}

} // namespace

static void testAScriptDrivesAnAnimationGraphThroughTheBlock() {
    entt::registry registry;
    g_graphSeen = GraphScriptSeen{};
    ScriptRegistry::Get().Register("AbiGraphDriver", &graphDriverScript, ScriptRegistry::Origin::Plugin);
    const entt::entity driven = addScripted(registry, "AbiGraphDriver", glm::vec3(0.0f));
    graphed(registry, driven, true);
    const entt::entity bare = registry.create();
    registry.emplace<TransformComponent>(bare);
    g_graphBare = ScriptEngine::TokenOf(registry, bare);
    tick(registry);
    ScriptRegistry::Get().UnregisterPluginScripts();

    CHECK(g_graphSeen.blockWasNull == 0);
    CHECK_EQ(g_graphSeen.gotDefault, 0.25f);
    CHECK(g_graphSeen.set == 1 && g_graphSeen.got == 0.75f);
    CHECK(g_graphSeen.trigger == 1);
    CHECK_MSG(g_graphSeen.unknown == 0 && g_graphSeen.gotUnknown == -5.0f, "a name the graph does not declare is refused");
    CHECK(g_graphSeen.notATrigger == 0 && g_graphSeen.notFinite == 0 && g_graphSeen.noGraph == 0);
    CHECK(g_graphSeen.inIdle == 1 && g_graphSeen.inNamedLayer == 1 && g_graphSeen.inOtherLayer == 0 && g_graphSeen.inWalk == 0);
    const auto& component = registry.get<AnimationGraphComponent>(driven);
    double value = 0.0;
    CHECK(AnimationGraphSystem::FindParameter(component, "speed", value) && value == 0.75);
    CHECK(AnimationGraphSystem::FindParameter(component, "go", value) && value == 1.0);
    CHECK(!AnimationGraphSystem::FindParameter(component, "spede", value));
    CHECK(!registry.all_of<AnimationGraphComponent>(bare));
}

static void testOnTheFrameClockAScriptMayWriteAGraphButNotReadIt() {
    entt::registry registry;
    g_graphSeen = GraphScriptSeen{};
    ScriptRegistry::Get().Register("AbiGraphDriver", &graphDriverScript, ScriptRegistry::Origin::Plugin);
    const entt::entity driven = addScripted(registry, "AbiGraphDriver", glm::vec3(0.0f));
    graphed(registry, driven, false);
    g_graphBare = 0;
    tick(registry);
    ScriptRegistry::Get().UnregisterPluginScripts();

    CHECK(g_graphSeen.set == 1 && g_graphSeen.trigger == 1);
    CHECK_MSG(g_graphSeen.gotDefault == -5.0f && g_graphSeen.got == -5.0f, "a frame graph's parameters are not read by a tick");
    CHECK(g_graphSeen.inIdle == 0 && g_graphSeen.inNamedLayer == 0);
}

static void testTheGlobalsBlockCopiesAStringTheWaySnprintfDoes() {
    entt::registry registry;
    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry);
    const SupersonicScriptGlobals& g = blocks.globals;
    CHECK(g.setGlobalString(g.opaque, "name", "Wolf Brigade") == 1);
    char exact[13];
    std::memset(exact, 'x', sizeof(exact));
    CHECK_MSG(g.getGlobalString(g.opaque, "name", exact, 13) == 12 && std::strcmp(exact, "Wolf Brigade") == 0, "a buffer that fits it exactly gets it and its zero");
    char small[5];
    std::memset(small, 'x', sizeof(small));
    CHECK_MSG(g.getGlobalString(g.opaque, "name", small, 5) == 12 && std::strcmp(small, "Wolf") == 0, "a buffer too small gets the front of it, zero-terminated, and the FULL length comes back");
    char untouched[4] = {'a', 'b', 'c', 'd'};
    CHECK_MSG(g.getGlobalString(g.opaque, "name", untouched, 0) == 12 && std::memcmp(untouched, "abcd", 4) == 0, "an outSize of 0 writes nothing and still answers the length");
    CHECK_MSG(g.getGlobalString(g.opaque, "name", nullptr, 8) == 12, "so does a null buffer");
    char one[1] = {'q'};
    CHECK_MSG(g.getGlobalString(g.opaque, "name", one, 1) == 12 && one[0] == '\0', "a buffer of one byte gets the zero");
    CHECK(g.setGlobalString(g.opaque, "empty", "") == 1);
    char buffer[4] = {'z', 'z', 'z', 'z'};
    CHECK_MSG(g.getGlobalString(g.opaque, "empty", buffer, 4) == 0 && buffer[0] == '\0', "an empty string is length 0, present, and written as a zero");
    std::memset(buffer, 'z', sizeof(buffer));
    CHECK_MSG(g.getGlobalString(g.opaque, "nothing", buffer, 4) == -1 && buffer[0] == '\0', "a name that holds no string is -1 and an empty string is written");
    CHECK_MSG(g.getGlobalString(g.opaque, nullptr, buffer, 4) == -1 && g.getGlobalString(g.opaque, "", buffer, 4) == -1, "a null or empty name holds none");
    CHECK(g.setGlobal(g.opaque, "n", 1.0f) == 1);
    CHECK_MSG(g.hasGlobal(g.opaque, "name") == 0 && g.getGlobalString(g.opaque, "n", buffer, 4) == -1, "a string's name is not a number's, nor the other way round");
    CHECK_MSG(g.setGlobalString(g.opaque, "name", "Pup") == 1 && g.getGlobalString(g.opaque, "name", exact, 13) == 3 && std::strcmp(exact, "Pup") == 0, "a second set replaces the value");
}

static void testTheGlobalsBlockRefusesWhatTheStoreRefusesAndSaysSoOncePerReason() {
    entt::registry registry;
    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry);
    const SupersonicScriptGlobals& g = blocks.globals;
    CHECK(g.setGlobal(g.opaque, "kept", 1.0f) == 1);
    CHECK(g.setGlobalString(g.opaque, "keptString", "x") == 1);
    // A store that exists and holds other names answers the caller's fallback for one it does not hold (the mutation pass of S19: reading 0 there survived every case with an empty store).
    CHECK_MSG(g.getGlobal(g.opaque, "absent", 3.5f) == 3.5f && g.getGlobal(g.opaque, "absent", -2.0f) == -2.0f && g.hasGlobal(g.opaque, "absent") == 0,
              "a name the store does not hold reads the fallback the caller gave, whatever else it holds");
    const uint64_t held = StateHash::Compute(registry);
    const int linesBefore = warningsOfScriptGlobals();

    const std::string tooLongName(GlobalState::kMaxNameBytes + 1, 'n');
    const std::string tooLongValue(GlobalState::kMaxStringBytes + 1, 's');
    for (int repeat = 0; repeat < 5; ++repeat) {
        CHECK_MSG(g.setGlobal(g.opaque, tooLongName.c_str(), 1.0f) == 0 && g.setGlobal(g.opaque, "", 1.0f) == 0 && g.setGlobal(g.opaque, nullptr, 1.0f) == 0 &&
                      g.setGlobal(g.opaque, "tab\there", 1.0f) == 0, "a name the store refuses is refused: " + std::to_string(repeat));
        CHECK_MSG(g.setGlobal(g.opaque, "nan", std::numeric_limits<float>::quiet_NaN()) == 0 && g.setGlobal(g.opaque, "inf", std::numeric_limits<float>::infinity()) == 0,
                  "a NaN and an infinity are refused");
        CHECK_MSG(g.setGlobalString(g.opaque, "long", tooLongValue.c_str()) == 0 && g.setGlobalString(g.opaque, "null", nullptr) == 0 && g.setGlobalString(g.opaque, nullptr, "x") == 0,
                  "a string past the bound, a null value and a null name are refused");
    }
    CHECK_MSG(StateHash::Compute(registry) == held, "none of them changed the store");
    // Four reasons (a bad name, a number that is not finite, a string that is too long, and a store that is full) say so once each, and a null pointer is a plain refusal.
    for (size_t i = 0; i < GlobalState::kMaxEntries; ++i) g.setGlobal(g.opaque, ("n" + std::to_string(i)).c_str(), 1.0f);
    for (int repeat = 0; repeat < 3; ++repeat) CHECK_MSG(g.setGlobal(g.opaque, "one-too-many", 1.0f) == 0, "a new name in a full store is refused");
    CHECK_MSG(g.setGlobal(g.opaque, "n7", 9.0f) == 1 && g.getGlobal(g.opaque, "n7", 0.0f) == 9.0f, "and a name it holds is still replaced");
    const int said = warningsOfScriptGlobals() - linesBefore;
    CHECK_MSG(said == 4, "four reasons, said once each however often the call repeats: " + std::to_string(said));

    // A null opaque (a plugin that calls with a pointer it was never given) answers nothing and writes nothing.
    char out[8] = {'k'};
    CHECK_MSG(g.hasGlobal(nullptr, "kept") == 0 && g.getGlobal(nullptr, "kept", 7.0f) == 7.0f && g.setGlobal(nullptr, "kept", 2.0f) == 0 && g.getGlobalString(nullptr, "keptString", out, 8) == -1 &&
                  g.setGlobalString(nullptr, "keptString", "y") == 0 && g.lastLoadFailed(nullptr) == 0, "a null opaque answers the fallback and refuses the writes");
    CHECK_MSG(out[0] == '\0', "and a string read through it leaves an empty string, not what the buffer held (the statement sweep of S19)");
    char outToo[8] = {'k'};
    CHECK_MSG(g.getGlobalString(g.opaque, nullptr, outToo, 8) == -1 && outToo[0] == '\0', "so does a read of a null name through a real block");
    g.loadSceneMode(nullptr, "x.scene", SUPERSONIC_LOAD_SWITCH);
    CHECK_MSG(g.getGlobal(g.opaque, "kept", 0.0f) == 1.0f, "and the store is as it was");
}

static void testLoadSceneModeAsksForTheKindOfLoadAndLastLoadFailedReadsTheAnswer() {
    const std::string level = "test_scriptabi_globals_level_tmp.scene";
    {
        entt::registry source;
        EntityIds::Attach(source);
        makeKept(source, "FileA", false);
        makeKept(source, "FileB", false);
        CHECK(SceneSerializer::Serialize(source, level).ok);
    }
    const auto build = [&](entt::registry& registry, SceneManager& scenes) {
        EntityIds::Attach(registry);
        registry.ctx().emplace<SceneManager*>(&scenes);
        makeKept(registry, "Player", true);
        makeKept(registry, "Doomed", false);
    };
    const auto find = [](entt::registry& registry, const char* name) {
        for (const entt::entity entity : registry.view<TagComponent>()) {
            if (registry.get<TagComponent>(entity).tag == name) return entity;
        }
        return entt::entity{entt::null};
    };

    // A Switch: the tagged entity stays, the other goes, the file's entities arrive, and the load says what it was.
    {
        entt::registry registry;
        SceneManager scenes;
        build(registry, scenes);
        const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry);
        const SupersonicScriptGlobals& g = blocks.globals;
        g.loadSceneMode(g.opaque, level.c_str(), SUPERSONIC_LOAD_SWITCH);
        SerializationResult result{};
        CHECK_MSG(scenes.ApplyPending(registry, result) && result.ok, "a Switch was queued and the frame's end applies it");
        const auto* info = registry.ctx().find<const SceneLoadInfo>();
        CHECK_MSG(info != nullptr && info->mode == LoadMode::Switch, "the load published that it was a Switch");
        CHECK_MSG(find(registry, "Player") != entt::null && find(registry, "Doomed") == entt::null && find(registry, "FileA") != entt::null && find(registry, "FileB") != entt::null,
                  "the tagged entity stayed, the other went, and the file's came");
        CHECK_MSG(g.lastLoadFailed(g.opaque) == 0, "and the load did not fail");
    }
    // A Replace by number, and by the void loadScene: both the whole world.
    for (const bool byNumber : {true, false}) {
        entt::registry registry;
        SceneManager scenes;
        build(registry, scenes);
        const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry);
        if (byNumber) blocks.globals.loadSceneMode(blocks.globals.opaque, level.c_str(), SUPERSONIC_LOAD_REPLACE);
        else blocks.world.loadScene(blocks.world.opaque, level.c_str());
        SerializationResult result{};
        CHECK(scenes.ApplyPending(registry, result) && result.ok);
        const auto* info = registry.ctx().find<const SceneLoadInfo>();
        CHECK_MSG(info != nullptr && info->mode == LoadMode::Replace, "a Replace says so");
        CHECK_MSG(find(registry, "Player") == entt::null && find(registry, "Doomed") == entt::null && find(registry, "FileA") != entt::null,
                  std::string("the whole world went (") + (byNumber ? "loadSceneMode 0" : "loadScene") + ")");
    }
    // A later request replaces an earlier one, its mode with it.
    {
        entt::registry registry;
        SceneManager scenes;
        build(registry, scenes);
        const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry);
        blocks.globals.loadSceneMode(blocks.globals.opaque, level.c_str(), SUPERSONIC_LOAD_SWITCH);
        blocks.globals.loadSceneMode(blocks.globals.opaque, level.c_str(), SUPERSONIC_LOAD_REPLACE);
        SerializationResult result{};
        CHECK(scenes.ApplyPending(registry, result));
        CHECK_MSG(find(registry, "Player") == entt::null, "the later Replace is the one that was applied");
    }
    // What it refuses queues nothing: a mode that is neither number (with one line in the log), a null and an empty path.
    {
        entt::registry registry;
        SceneManager scenes;
        build(registry, scenes);
        const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry);
        const SupersonicScriptGlobals& g = blocks.globals;
        const int linesBefore = warningsOfScriptGlobals();
        g.loadSceneMode(g.opaque, level.c_str(), 2);
        g.loadSceneMode(g.opaque, level.c_str(), -1);
        g.loadSceneMode(g.opaque, level.c_str(), 2);
        g.loadSceneMode(g.opaque, nullptr, SUPERSONIC_LOAD_SWITCH);
        g.loadSceneMode(g.opaque, "", SUPERSONIC_LOAD_SWITCH);
        SerializationResult result{};
        CHECK_MSG(!scenes.ApplyPending(registry, result), "none of them queued a load");
        CHECK_MSG(warningsOfScriptGlobals() == linesBefore + 1, "and an unknown mode says so once: " + std::to_string(warningsOfScriptGlobals() - linesBefore));
        CHECK_MSG(find(registry, "Player") != entt::null && find(registry, "Doomed") != entt::null, "the world is as it was");
    }
    // lastLoadFailed: the answer to the request, a frame later.
    {
        entt::registry registry;
        SceneManager scenes;
        build(registry, scenes);
        const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry);
        const SupersonicScriptGlobals& g = blocks.globals;
        CHECK_MSG(g.lastLoadFailed(g.opaque) == 0, "before any load was applied it is 0");
        g.loadSceneMode(g.opaque, "test_scriptabi_globals_no_such_scene.scene", SUPERSONIC_LOAD_SWITCH);
        SerializationResult result{};
        CHECK(scenes.ApplyPending(registry, result));
        CHECK_MSG(!result.ok && g.lastLoadFailed(g.opaque) == 1, "a load that failed is 1");
        CHECK_MSG(find(registry, "Player") != entt::null && find(registry, "Doomed") != entt::null, "and a failed Switch took nothing");
        g.loadSceneMode(g.opaque, level.c_str(), SUPERSONIC_LOAD_SWITCH);
        CHECK(scenes.ApplyPending(registry, result));
        CHECK_MSG(result.ok && g.lastLoadFailed(g.opaque) == 0, "the next load that works clears it");
    }
    // No frame loop (no manager published): a no-op, as loadScene is, and 0.
    {
        entt::registry registry;
        const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry);
        blocks.globals.loadSceneMode(blocks.globals.opaque, level.c_str(), SUPERSONIC_LOAD_SWITCH);
        CHECK_MSG(blocks.globals.lastLoadFailed(blocks.globals.opaque) == 0, "with nobody driving a frame loop a request is a no-op and nothing failed");
    }
    std::remove(level.c_str());
}

// 14.17 (HU4): a script names a key of the game's string tables and puts values into it; a literal set afterwards takes the key back.
static void testAScriptNamesAKeyAndItsArgumentsAndSetTextTakesTheKeyBack() {
    entt::registry registry;
    const entt::entity element = registry.create();
    registry.emplace<UITextComponent>(element);
    registry.emplace<UIButtonComponent>(element);
    registry.emplace<UITextFieldComponent>(element).text = "typed";
    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry);
    const SupersonicScriptUI& ui = blocks.ui;
    const SupersonicEntity token = ScriptEngine::TokenOf(registry, element);
    const auto described = [&] {
        const auto one = [](const std::string& key, const std::vector<TextArg>& args) {
            std::string out = key;
            for (const TextArg& arg : args) out += "," + arg.name + "=" + arg.value;
            return out;
        };
        return one(registry.get<UITextComponent>(element).textKey, registry.get<UITextComponent>(element).args) + "|" +
               one(registry.get<UIButtonComponent>(element).textKey, registry.get<UIButtonComponent>(element).args) + "|" +
               one(registry.get<UITextFieldComponent>(element).textKey, registry.get<UITextFieldComponent>(element).args);
    };
    const auto all = [](const std::string& one) { return one + "|" + one + "|" + one; };

    ui.setTextKey(ui.opaque, token, "hud.coins");
    CHECK_MSG(described() == all("hud.coins"), described());
    ui.setTextArg(ui.opaque, token, "count", "3");
    ui.setTextArg(ui.opaque, token, "who", "Ada");
    ui.setTextArg(ui.opaque, token, "count", "4");
    CHECK_MSG(described() == all("hud.coins,count=4,who=Ada"), described());
    // The same key again keeps the values, so a script may say both every tick.
    ui.setTextKey(ui.opaque, token, "hud.coins");
    CHECK_MSG(described() == all("hud.coins,count=4,who=Ada"), described());
    ui.setTextArg(ui.opaque, token, "who", nullptr);
    CHECK_MSG(described() == all("hud.coins,count=4"), described());
    // Another key starts with none: a value left over would move what {1} means.
    ui.setTextKey(ui.opaque, token, "hud.lives");
    CHECK_MSG(described() == all("hud.lives"), described());
    ui.setTextArg(ui.opaque, token, "count", "1");
    CHECK(registry.get<UITextFieldComponent>(element).text == "typed");   // a key is the placeholder's, never the player's words

    // A literal takes the key back from a label and a button. A field's key is its placeholder's and setText writes what the player typed, so it stays.
    ui.setText(ui.opaque, token, "a literal");
    CHECK_MSG(described() == "||hud.lives,count=1", described());
    CHECK(registry.get<UITextComponent>(element).text == "a literal" && registry.get<UIButtonComponent>(element).label == "a literal" &&
          registry.get<UITextFieldComponent>(element).text == "a literal");

    ui.setTextKey(ui.opaque, token, "hud.coins");
    ui.setTextArg(ui.opaque, token, "count", "2");
    ui.setTextKey(ui.opaque, token, "");
    CHECK_MSG(described() == all(""), described());
    ui.setTextKey(ui.opaque, token, "hud.coins");
    ui.setTextKey(ui.opaque, token, nullptr);
    CHECK_MSG(described() == all(""), described());

    // Nothing to name, nothing happens: no entity, a token of nobody, a null name.
    ui.setTextKey(ui.opaque, token, "hud.coins");
    ui.setTextArg(ui.opaque, token, nullptr, "1");
    ui.setTextArg(ui.opaque, token, "", "1");
    CHECK_MSG(described() == all("hud.coins"), described());
    ui.setTextKey(ui.opaque, 0, "x");
    ui.setTextArg(ui.opaque, 0, "x", "1");
    ui.setTextKey(ui.opaque, token + 1000, "x");
    CHECK_MSG(described() == all("hud.coins"), described());
}

// The same calls reach a toggle's caption and an on-screen touch button's: no new slot, since each call writes every captioned component the entity has.
static void testAScriptNamesTheKeyOfAToggleAndATouchButton() {
    entt::registry registry;
    const entt::entity element = registry.create();
    registry.emplace<UIToggleComponent>(element);
    registry.emplace<UITouchButtonComponent>(element);
    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry);
    const SupersonicScriptUI& ui = blocks.ui;
    const SupersonicEntity token = ScriptEngine::TokenOf(registry, element);
    const auto described = [&] {
        const auto one = [](const std::string& key, const std::vector<TextArg>& args) {
            std::string out = key;
            for (const TextArg& arg : args) out += "," + arg.name + "=" + arg.value;
            return out;
        };
        return one(registry.get<UIToggleComponent>(element).textKey, registry.get<UIToggleComponent>(element).args) + "|" +
               one(registry.get<UITouchButtonComponent>(element).textKey, registry.get<UITouchButtonComponent>(element).args);
    };

    ui.setTextKey(ui.opaque, token, "hud.coins");
    ui.setTextArg(ui.opaque, token, "count", "3");
    CHECK_MSG(described() == "hud.coins,count=3|hud.coins,count=3", described());
    ui.setText(ui.opaque, token, "a literal");
    CHECK_MSG(described() == "|", described());
    CHECK(registry.get<UIToggleComponent>(element).label == "a literal" && registry.get<UITouchButtonComponent>(element).label == "a literal");
}

static void runTests() {
    const ::test::OwnTempFolder ownTemp("scriptabi");
    testEverySlotOfEveryBlockTheEngineBuildsIsWired();
    testAScriptNamesAKeyAndItsArgumentsAndSetTextTakesTheKeyBack();
    testAScriptNamesTheKeyOfAToggleAndATouchButton();
    testThePinsAreUnconditionalAndHoldForEveryMinor();
    testTheGuardAgainstConditionalPinsCatchesEverySpellingOfOne();
    testThePluginGate();
    testATokenNamesAnEntityAndAStaleOneIsRefused();
    testATokenFromBeforeASceneReplacementResolvesToNothing();
    testAContactExitNamingADestroyedPartnerGivesNoneAndMintsNothing();
    testWorldPositionComposesFromLocalsAndNotFromTheFrameCache();
    testWorldPositionCostsTheDepthOfTheHierarchyAndNotItsSquare();
    testWorldPositionOfADeepOrCyclicHierarchyIsExactAtTheEdgesOfTheGuard();
    testScriptsSeeThePassStartWorldWhateverTheirOrder();
    testARayAndAGroundingQueryInThePassSeeAColliderWhereThePassFoundIt();
    testSetPositionIsQueuedAndConflictsResolveTheSameInEveryOrder();
    testMouseDeltaThroughTheAbiIsTheTicksAndNotTheFrames();
    testWasSubmittedThroughTheAbiIsTheTicksAndNotTheFrames();
    testEveryEntityTakingSlotResolvesItsTokenAndRefusesOneThatNamesNothing();
    testTheWidgetsBlockReadsAndWritesATogglesValue();
    testTheWidgetsBlocksChangeIsTheTicksAndNeverTheScriptsOwnWrite();
    testTheWidgetsBlockEnablesFocusesAndSwitchesNavigationOn();
    testAScriptReadsTheRecordedLevelOnEveryReplayedTickWhateverTheLivePointerDid();
    testStopGivesBackTheNavigationAndTheScaleAScriptSetDuringPlay();
    testTheWidgetsBlockWritesTheNavigationOptions();
    testTheUiScaleOfTheWidgetsBlockIsTheSettingsUserScale();
    testTheWidgetsBlockRefusesATokenThatNamesNothing();
    testTheWidgetsBlockToleratesAnOpaqueOfNull();
    testSetVisibleReachesEveryKindOfUiElement();
    testAScriptHearsAWidgetsChangeOnOneTickAndTheEventTheTickAfter();
    testAReplayHandsAScriptTheRecordedValuesAndChangesWhateverTheLivePointerDid();
    testTheContextCarriesTheTokenAndTheLogReachesTheEnginesLog();
    testTheRandomBlockDrawsFromTheEnginesStreamsAndKeysTheEntityItself();
    testAPerEntityDrawIsKeyedByTheEntitysIdentityAndNotByTheTokenOrTheHandle();
    testScriptSpawnAndDestroyThroughTheAbiAsItIsBeforeSubtrees();
    testSetActiveIsAppliedAtTheFrameBoundary();
    testSetActiveWithATokenOfAnotherSceneNamesNothing();
    testTheNewWorldSlotsRefuseWhatTheyCannotName();
    testSpawnPrefabExReturnsTheTokenTheRootWillHave();
    testDestroyEntityRemovesTheWholeSubtree();
    testDestroyOrderGivesTheSameEntityIndicesInTwoRuns();
    testRaycastAllAndOverlapThroughTheScriptAbi();
    testShapeCastThroughTheScriptAbi();
    testTheAnimationExBlockStartsRunsAndStopsATween();
    testTheAnimationExBlockTweensEveryTargetAndTheEasingNumbersAreTheTables();
    testTheAnimationExBlockRefusesATweenItCannotMake();
    testTheAnimationExBlockControlsAFlipbook();
    testTheAnimationExBlockRefusesWhatItCannotNameOrControl();
    testTheAnimationExBlockReadsSpriteEventsByQuery();
    testTheAnimationExRecordCarriesNothingOfASkeletalEntry();
    testNoReadOfTheAnimationBlockDependsOnTheFrameClock();
    testTheAnimationExBlockToleratesAnOpaqueOfNull();
    testAScriptStartsATweenAndHearsASpriteEventThroughTheRealPass();
    testTheCameraBlockWritesTheRigOfTheCameraItNamesAndAnswersForWhatItReached();
    testTheCameraBlockToleratesNoCameraAndANullOpaque();
    testTheTokenZeroFollowsTheCameraThePictureIsMadeFrom();
    testACameraCallInAScriptIsInTheCameraOfTheSameTick();
    testTheEmitterBlockRunsAnEmittersPlayControl();
    testTheEmitterBlocksBurstAddsUpAndRefusesWhatIsNotPositive();
    testTheEmitterBlockRefusesATokenThatNamesNothingAndAnEntityWithNoEmitter();
    testTheEmitterBlockToleratesAnOpaqueOfNull();
    testAScriptRunThroughTheEnginePassIsHandedTheEmitterBlockAndItsCallsLand();
    testTheEmitterBlocksCallsAreInNoHash();
    testAScriptRunThroughTheEnginePassIsHandedTheEffectsBlockAndItsEffectLandsAtTheEndOfTheTick();
    testTheEffectsBlocksCallsAreRefusedWithAnOpaqueOfNullAndATokenThatNamesNothing();
    testTheHeaderAndTheEngineNameTheEndOfTheTickAndNotAFrameBoundaryForQueuedSpawns();
    testAScriptRunThroughTheEnginePassIsHandedTheGlobalsBlockAndItsStoreActsAtOnce();
    testAScriptDrivesAnAnimationGraphThroughTheBlock();
    testOnTheFrameClockAScriptMayWriteAGraphButNotReadIt();
    testTheGlobalsBlockCopiesAStringTheWaySnprintfDoes();
    testTheGlobalsBlockRefusesWhatTheStoreRefusesAndSaysSoOncePerReason();
    testLoadSceneModeAsksForTheKindOfLoadAndLastLoadFailedReadsTheAnswer();
}

// 1515 checks measured at S19 step 6 (GCC 13.3, Release; the suite has no configuration that changes its count: no device, no plugin), which is 1424 at S27 step 3 (the Wave 3 merge's 1387 plus the effects block's
// slot, layout and behaviour cases) plus the globals block's slot, layout and behaviour cases (1512 at step 5) plus the three checks the mutation pass and the statement sweep added (a fallback read from a store that holds
// other names; a string read through a null opaque and through a null name leaves an empty string); the floor is that count.
TEST_MAIN("test_scriptabi", 1515)
