// Feedback and juice (S27): the lifetime of an effect, the presentation random stream, the sound cue, the effect
// API and the glue from animation events.
//
// The first claim held here is the one a picture would never show: an effect is a set of ordinary entities, the
// state hash walks every one of them, so the TICK an effect ends on is simulation state. The built-in
// TimedDestroyScript counts it in its own (hashed) script state, one per run of the script, and ends the entity on
// exactly the Nth; a frame rate, a switched-off entity or a held world can not move it.

#include "TestHarness.hpp"

#include "core/Activation.hpp"
#include "core/AnimationEvents.hpp"
#include "core/AnimationFeedback.hpp"
#include "core/AssetRepointer.hpp"
#include "core/AudioEngine.hpp"
#include "core/AudioLedger.hpp"
#include "core/Application.hpp"
#include "core/AudioSystem.hpp"
#include "core/Components.hpp"
#include "core/PresentationRandom.hpp"
#include "core/RandomService.hpp"
#include "core/SoundCue.hpp"
#include "core/EngineLayer.hpp"
#include "core/EntityIds.hpp"
#include "core/Input.hpp"
#include "core/Log.hpp"
#include "core/Effects.hpp"
#include "core/ParticleSystem.hpp"
#include "core/PrefabSerializer.hpp"
#include "core/ScriptEngine.hpp"
#include "core/ScriptRegistry.hpp"
#include "core/SceneSerializer.hpp"
#include "core/SimulationClock.hpp"
#include "core/SimulationHost.hpp"
#include "core/SpriteAnimationSystem.hpp"
#include "core/SpriteEvents.hpp"
#include "core/StateHash.hpp"
#include "core/TimeControl.hpp"
#include "editor/InspectorPanel.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <utility>
#include <vector>

#include <imgui.h>
#include <imgui_internal.h>

using namespace Supersonic;

namespace {

constexpr float kStep = 1.0f / 60.0f;

// The built-ins are registered once for the process, as the app does at construction (a second registration only logs that it replaced the first).
void registerBuiltIns() {
    static const bool once = (ScriptEngine::RegisterBuiltInScripts(), true);
    (void)once;
}

// A world with one anchor entity (so the hash is of something) and the built-ins registered.
struct World {
    entt::registry registry;
    entt::entity anchor{entt::null};

    World() {
        registerBuiltIns();
        EntityIds::Attach(registry);
        anchor = registry.create();
        registry.emplace<TransformComponent>(anchor);
        EntityIds::Assign(registry, anchor);
    }

    // An effect: a transform and a TimedDestroyScript with the authored Lifetime in seconds (a negative `lifetime`
    // authors no parameter at all).
    entt::entity addEffect(float lifetime) {
        const auto entity = registry.create();
        registry.emplace<TransformComponent>(entity);
        EntityIds::Assign(registry, entity);
        auto& script = registry.emplace<ScriptComponent>(entity);
        script.scriptName = Effects::kTimedDestroyScript;
        script.isEnabled = true;
        if (lifetime >= 0.0f) script.parameters.emplace_back(Effects::kLifetimeParameter, lifetime);
        return entity;
    }

    // One tick, as the driver runs it: the script pass, then the queued commands.
    void tick(float step = kStep) {
        // The clock's step comes first, as the driver's `clock` step does; a world with no clock has none.
        if (auto* clock = registry.ctx().find<SimulationClock>()) ++clock->tick;
        ScriptEngine::Update(registry, step);
        ScriptEngine::ApplyPendingCommands(registry);
    }

    size_t entityCount() const {
        const auto* storage = registry.storage<entt::entity>();
        return storage ? static_cast<size_t>(storage->free_list()) : 0;
    }
};

// The tick (1-based) after whose commands `entity` no longer exists, or 0 if it still does after `limit` ticks.
int goneOnTick(World& world, entt::entity entity, float step, int limit) {
    for (int tick = 1; tick <= limit; ++tick) {
        world.tick(step);
        if (!world.registry.valid(entity)) return tick;
    }
    return 0;
}

// The warnings of one category in the log since it was last cleared.
size_t warningsOf(const char* category) {
    size_t n = 0;
    for (const Log::Entry& entry : Log::Snapshot()) n += entry.category == category && entry.level == Log::Level::Warning ? 1u : 0u;
    return n;
}

// ---- the sound cue and its stream: tables made by tools/cue_ref.py -----------------------------------------------------

// BEGIN GOLDEN cue
struct CueKeyRow { uint64_t cueId, counter, caller, ordinal, key, draw0, draw1, draw2; };
constexpr CueKeyRow kCueKeys[] = {
    {0x0000000000000000ULL, 0x0000000000000000ULL, 0x0000000000000000ULL, 0x0000000000000000ULL, 0x0000000000000000ULL, 0x0000000000000000ULL, 0xE220A8397B1DCDAFULL, 0x6E789E6AA1B965F4ULL},
    {0x0000000000000001ULL, 0x0000000000000000ULL, 0x0000000000000000ULL, 0x0000000000000000ULL, 0x71CAC37448049CE4ULL, 0x683B5FC0CA803DC3ULL, 0x1A2A69903431E5B4ULL, 0x4381E1E32B6F2047ULL},
    {0x0000000000000000ULL, 0x0000000000000001ULL, 0x0000000000000000ULL, 0x0000000000000000ULL, 0x33FE8BD4F9C57863ULL, 0x1957A7604E215178ULL, 0x2CE809AE01CAB7D7ULL, 0x7924AC0FED68CB52ULL},
    {0x0000000000000000ULL, 0x0000000000000000ULL, 0x0000000000000001ULL, 0x0000000000000000ULL, 0x48218226FF3CD4BFULL, 0x33FE8BD4F9C57863ULL, 0x568A9B0B1A2C05ECULL, 0x44E5B8B147EF718BULL},
    {0x0000000000000000ULL, 0x0000000000000000ULL, 0x0000000000000000ULL, 0x0000000000000001ULL, 0xE220A8397B1DCDAFULL, 0x48218226FF3CD4BFULL, 0xA706DD2F4D197E6FULL, 0xB382A305F4414F5EULL},
    {0x0123456789ABCDEFULL, 0x0000000000001092ULL, 0x00000000000000ABULL, 0x0000000000000003ULL, 0x151675A8EF4EA9F0ULL, 0x6B27807A73A0BBFAULL, 0xEE5AB1C6A9403DCCULL, 0x2BE44369FE5E5A48ULL},
    {0xFFFFFFFFFFFFFFFFULL, 0xFFFFFFFFFFFFFFFFULL, 0xFFFFFFFFFFFFFFFFULL, 0xFFFFFFFFFFFFFFFFULL, 0x718E7E47D204DDE3ULL, 0x1D7259E325F1D364ULL, 0xE3D6C91276182CEFULL, 0x9148CAE5E1D40EBEULL},
    {0x6CEED6D431040B7AULL, 0x0000000000000064ULL, 0x000000000000004DULL, 0x0000000000000000ULL, 0x7B60388A7E970EEEULL, 0xC858248B7B5B3259ULL, 0x1E9F55734801A03AULL, 0x9F5CD4360DCD71ADULL},
};
constexpr uint64_t kCueNameKeyRandom = 0x6CEED6D431040B7AULL;
struct CueUnitRow { uint32_t weightBits; uint32_t units; };
constexpr CueUnitRow kCueUnits[] = {
    {0x00000000u, 0}, // 0.0
    {0xBF800000u, 0}, // -1.0
    {0x39D1B717u, 0}, // 0.0004
    {0x3A03126Fu, 1}, // 0.0005
    {0x3A83126Fu, 1}, // 0.001
    {0x3F000000u, 512}, // 0.5
    {0x3F800000u, 1024}, // 1.0
    {0x3FC00000u, 1536}, // 1.5
    {0x40400000u, 3072}, // 3.0
    {0x447FFF5Cu, 1048566}, // 1023.99
    {0x44800000u, 1048576}, // 1024.0
    {0x459C4000u, 1048576}, // 5000.0
    {0x7F800000u, 1048576}, // inf
    {0x0DA24260u, 0}, // 1e-30
};
struct CueDrawRow { int clip; uint32_t volumeBits; uint32_t pitchBits; };
// Random: five clips of weight 1, 2, 0.5, 0, 1; counters 0 to 15, caller 0x1234, ordinal 0.
constexpr CueDrawRow kCueRandom[16] = {
    {0, 0x3F48C2DCu, 0x3F58E752u},
    {0, 0x3F32A84Eu, 0x3F622D4Eu},
    {0, 0x3F469022u, 0x3F8867EDu},
    {4, 0x3F6E829Du, 0x3F5BEB05u},
    {4, 0x3F3F8EBDu, 0x3F7DA556u},
    {4, 0x3F53038Eu, 0x3F4499ABu},
    {0, 0x3F0ED96Cu, 0x3F816CE0u},
    {1, 0x3F23CC45u, 0x3F46716Eu},
    {0, 0x3F7CD600u, 0x3F767DE7u},
    {4, 0x3F1988E8u, 0x3F9AD894u},
    {0, 0x3F2B9E3Du, 0x3F476F16u},
    {4, 0x3F6559D4u, 0x3F9290B0u},
    {1, 0x3F57079Au, 0x3F51CF62u},
    {1, 0x3F250954u, 0x3F9BB30Eu},
    {1, 0x3F419089u, 0x3F99993Eu},
    {2, 0x3F049BCCu, 0x3F67D50Cu},
};
// NoRepeat: four clips of weight 1, 1, 2, 1; counters 0 to 23, caller 7, ordinal 0.
constexpr int kCueNoRepeat[24] = {0, 1, 0, 3, 2, 3, 2, 3, 2, 3, 2, 0, 2, 0, 3, 2, 1, 3, 2, 3, 1, 2, 3, 0};
// Shuffle with 4 clips that can play (weights 1, 0, 3, 1, 2): the first forty plays.
constexpr int kCueShuffle4[40] = {2, 0, 4, 3, 2, 4, 0, 3, 0, 3, 2, 4, 2, 4, 3, 0, 3, 0, 2, 4, 0, 2, 3, 4, 2, 4, 0, 3, 2, 4, 3, 0, 2, 0, 4, 3, 0, 3, 4, 2};
// Shuffle with 3 clips that can play (weights 1, 1, 1): the first forty plays.
constexpr int kCueShuffle3[40] = {0, 1, 2, 0, 2, 1, 0, 1, 2, 0, 2, 1, 0, 2, 1, 0, 2, 1, 2, 1, 0, 2, 0, 1, 2, 1, 0, 2, 0, 1, 0, 1, 2, 1, 2, 0, 2, 0, 1, 2};
// Shuffle with 2 clips that can play (weights 0, 5, 1): the first forty plays.
constexpr int kCueShuffle2[40] = {1, 2, 1, 2, 1, 2, 1, 2, 1, 2, 1, 2, 1, 2, 1, 2, 1, 2, 1, 2, 1, 2, 1, 2, 1, 2, 1, 2, 1, 2, 1, 2, 1, 2, 1, 2, 1, 2, 1, 2};
// Shuffle with 5 clips that can play (weights 1, 1, 1, 1, 1): the first forty plays.
constexpr int kCueShuffle5[40] = {3, 0, 1, 2, 4, 3, 0, 4, 1, 2, 4, 1, 2, 3, 0, 2, 1, 4, 3, 0, 2, 1, 0, 4, 3, 4, 3, 2, 0, 1, 3, 2, 4, 1, 0, 2, 0, 4, 3, 1};
// END GOLDEN cue

// ---- the arithmetic ------------------------------------------------------------------------------------------------

void testLifetimeTicksRoundsToTheNearestTickAndHasAFloorOfOne() {
    struct Row { float seconds; float step; uint32_t ticks; };
    const Row rows[] = {
        {1.0f, 1.0f / 60.0f, 60},   {0.5f, 1.0f / 60.0f, 30},    {2.0f, 1.0f / 60.0f, 120},
        {0.5f, 1.0f / 30.0f, 15},   {0.5f, 1.0f / 120.0f, 60},   {0.5f, 0.02f, 25},
        {2.0f, 0.05f, 40},          {0.05f, 1.0f / 60.0f, 3},
        // The nearest tick, and a half rounds up: 0.508 s is 30.48 ticks, 0.51 s is 30.6, 1.25 s at half a second is 2.5.
        {0.508f, 1.0f / 60.0f, 30}, {0.51f, 1.0f / 60.0f, 31},   {1.25f, 0.5f, 3},
        // Never less than one tick: an effect always lives to be seen once.
        {0.001f, 1.0f / 60.0f, 1},  {0.0083f, 1.0f / 60.0f, 1},  {1.0f / 60.0f, 1.0f / 60.0f, 1},
    };
    for (const Row& row : rows) {
        CHECK_MSG(Effects::LifetimeTicks(row.seconds, row.step) == row.ticks,
                  "lifetime " + std::to_string(row.seconds) + " s at a step of " + std::to_string(row.step) + " is " + std::to_string(row.ticks) +
                      " ticks, not " + std::to_string(Effects::LifetimeTicks(row.seconds, row.step)));
    }
}

void testLifetimeTicksReadsNonsenseAsOneTickAndCapsTheLongest() {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    CHECK_EQ(Effects::LifetimeTicks(0.0f, kStep), 1u);
    CHECK_EQ(Effects::LifetimeTicks(-1.0f, kStep), 1u);
    CHECK_EQ(Effects::LifetimeTicks(-0.0f, kStep), 1u);
    CHECK_EQ(Effects::LifetimeTicks(nan, kStep), 1u);
    CHECK_EQ(Effects::LifetimeTicks(inf, kStep), 1u);
    CHECK_EQ(Effects::LifetimeTicks(-inf, kStep), 1u);
    CHECK_EQ(Effects::LifetimeTicks(1.0f, 0.0f), 1u);
    CHECK_EQ(Effects::LifetimeTicks(1.0f, -kStep), 1u);
    CHECK_EQ(Effects::LifetimeTicks(1.0f, nan), 1u);
    CHECK_EQ(Effects::LifetimeTicks(1.0f, inf), 1u);
    // Longer than a float can count: clamped before it is cast, so it neither wraps nor is undefined.
    CHECK_EQ(Effects::LifetimeTicks(1.0e9f, kStep), Effects::kMaxLifetimeTicks);
    CHECK_EQ(Effects::LifetimeTicks(std::numeric_limits<float>::max(), kStep), Effects::kMaxLifetimeTicks);
    CHECK_EQ(Effects::LifetimeTicks(1.0f, std::numeric_limits<float>::denorm_min()), Effects::kMaxLifetimeTicks);
    CHECK_EQ(Effects::kMaxLifetimeTicks, 16777216u);
    // Just under the cap is still exact.
    CHECK_EQ(Effects::LifetimeTicks(16777215.0f, 1.0f), 16777215u);
    CHECK_EQ(Effects::LifetimeTicks(16777216.0f, 1.0f), Effects::kMaxLifetimeTicks);
}

// ---- the built-in script --------------------------------------------------------------------------------------------

void testTheScriptIsRegisteredWithTheOtherBuiltIns() {
    registerBuiltIns();
    const auto& registry = ScriptRegistry::Get();
    const auto* entry = registry.Find(Effects::kTimedDestroyScript);
    CHECK_MSG(entry != nullptr && entry->update != nullptr, "TimedDestroyScript is registered");
    if (entry) CHECK_MSG(entry->origin == ScriptRegistry::Origin::BuiltIn, "as a built-in: a plugin reload does not drop it");
    CHECK_MSG(std::string(Effects::kTimedDestroyScript) == "TimedDestroyScript", "its name is the one a scene file stores");
    for (const char* other : {"RotatorScript", "OscillatorScript", "SpinnerScript", "PulseScript"}) {
        CHECK_MSG(registry.Find(other) != nullptr, std::string(other) + " is still registered beside it");
    }
}

void testAnEntityIsGoneOnExactlyTheNthTickAtEveryStep() {
    struct Row { float lifetime; float step; int ticks; };
    const Row rows[] = {
        {0.5f, 1.0f / 60.0f, 30},  {1.0f, 1.0f / 60.0f, 60},  {0.05f, 1.0f / 60.0f, 3},   {0.0f, 1.0f / 60.0f, 1},
        {0.001f, 1.0f / 60.0f, 1}, {0.5f, 1.0f / 30.0f, 15},  {0.5f, 1.0f / 120.0f, 60},  {0.5f, 0.02f, 25},
        {2.0f, 0.05f, 40},         {0.51f, 1.0f / 60.0f, 31}, {0.508f, 1.0f / 60.0f, 30},
    };
    for (const Row& row : rows) {
        World world;
        const auto effect = world.addEffect(row.lifetime);
        const std::string what = "Lifetime " + std::to_string(row.lifetime) + " at step " + std::to_string(row.step);
        // The destroy is QUEUED by the script and applied at the end of the same tick: during the script pass it still exists.
        for (int tick = 1; tick < row.ticks; ++tick) {
            ScriptEngine::Update(world.registry, row.step);
            ScriptEngine::ApplyPendingCommands(world.registry);
            CHECK_MSG(world.registry.valid(effect), what + ": alive after tick " + std::to_string(tick) + " of " + std::to_string(row.ticks));
        }
        ScriptEngine::Update(world.registry, row.step);
        CHECK_MSG(world.registry.valid(effect), what + ": the Nth script pass only QUEUES the destroy");
        ScriptEngine::ApplyPendingCommands(world.registry);
        CHECK_MSG(!world.registry.valid(effect), what + ": gone at the end of tick " + std::to_string(row.ticks));
        CHECK_EQ(world.entityCount(), size_t{1});   // the anchor is all that is left
        // And nothing left behind to do it again: further ticks are quiet.
        for (int tick = 0; tick < 5; ++tick) world.tick(row.step);
        CHECK_EQ(world.entityCount(), size_t{1});
    }
}

void testAMissingParameterLivesTheDefaultSecondAndTheOthersAreNotTouched() {
    World world;
    const auto noParameter = world.addEffect(-1.0f);
    const auto short1 = world.addEffect(0.1f);
    const auto long1 = world.addEffect(0.2f);
    int goneNoParameter = 0, goneShort = 0, goneLong = 0;
    for (int tick = 1; tick <= 80; ++tick) {
        world.tick();
        if (!goneShort && !world.registry.valid(short1)) goneShort = tick;
        if (!goneLong && !world.registry.valid(long1)) goneLong = tick;
        if (!goneNoParameter && !world.registry.valid(noParameter)) goneNoParameter = tick;
        // The one that is still alive was never shortened by the others ending.
        if (tick == goneShort) CHECK_MSG(world.registry.valid(long1) && world.registry.valid(noParameter), "the shorter effect ending leaves the others");
    }
    CHECK_EQ(Effects::LifetimeTicks(Effects::kDefaultLifetimeSeconds, kStep), 60u);
    CHECK_EQ(goneShort, 6);
    CHECK_EQ(goneLong, 12);
    CHECK_EQ(goneNoParameter, 60);
}

void testOnlyTheTicksTheScriptRunsAreCounted() {
    // A held world runs no scripts (TickPlan::runScripts is false), and a switched-off entity's script does not run:
    // neither is a tick of the effect's life. The count is the script's own, not the clock's.
    World world;
    const auto effect = world.addEffect(0.1f);   // 6 ticks
    for (int tick = 0; tick < 3; ++tick) world.tick();   // three counted
    for (int held = 0; held < 20; ++held) ScriptEngine::ApplyPendingCommands(world.registry);   // a held world: the commands step, no scripts
    CHECK_MSG(world.registry.valid(effect), "alive after a hold");
    CHECK_EQ(goneOnTick(world, effect, kStep, 50), 3);   // three more

    World off;
    const auto sleeper = off.addEffect(0.1f);
    off.tick();
    CHECK_MSG(Activation::SetActive(off.registry, sleeper, false), "switched off");
    for (int tick = 0; tick < 30; ++tick) off.tick();
    CHECK_MSG(off.registry.valid(sleeper), "a switched-off effect does not age");
    CHECK_MSG(Activation::SetActive(off.registry, sleeper, true), "switched on again");
    CHECK_EQ(goneOnTick(off, sleeper, kStep, 50), 5);   // it had lived one tick of six
}

void testTheEndDoesNotReadTheClockOrTheFrame() {
    // The same effect in a world whose simulation clock is far along, and one whose clock never ran, ends on the same tick: the
    // count is the script's, not `elapsed`, which is a float of the world's seconds and loses whole ticks late in a long run.
    World fresh;
    World late;
    fresh.registry.ctx().emplace<SimulationClock>();
    SimulationClock clock;
    clock.tick = 400000000;   // ~77 days of 1/60 s ticks
    late.registry.ctx().emplace<SimulationClock>(clock);
    const auto a = fresh.addEffect(0.5f);
    const auto b = late.addEffect(0.5f);
    CHECK_EQ(goneOnTick(fresh, a, kStep, 100), 30);
    CHECK_EQ(goneOnTick(late, b, kStep, 100), 30);
}

void testEndAtShortensAndNeverLengthens() {
    struct Row { float lifetime; float endAt; int gone; const char* what; };
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const Row rows[] = {
        {1.0f, 5.0f, 5, "an earlier end wins"},
        {0.1f, 100.0f, 6, "a later end does not lengthen"},
        {1.0f, 0.0f, 1, "an end of zero ends it on its first run"},
        {0.1f, -1.0f, 6, "a negative end is no end"},
        {0.1f, nan, 6, "a NaN end is no end"},
        {1.0f, 2.5f, 3, "a fractional end is met by the first count that reaches it"},
    };
    for (const Row& row : rows) {
        World world;
        const auto effect = world.addEffect(row.lifetime);
        world.registry.get<ScriptComponent>(effect).state.emplace_back(Effects::kEndAtState, row.endAt);
        CHECK_MSG(goneOnTick(world, effect, kStep, 100) == row.gone, std::string(row.what) + ": gone on " + std::to_string(row.gone));
    }
}

void testTheCountIsHashedStateSoAReplayAndACorruptionAreSeen() {
    // Two worlds that are the same: the same hash on every tick, until the effect ends and the entity count returns.
    World a, b;
    const auto ea = a.addEffect(0.25f);   // 15 ticks
    const auto eb = b.addEffect(0.25f);
    // A world that never had an effect, and one that made and destroyed an ordinary entity: the hash folds the id allocator's counter
    // ("what the next spawn will be called", StateHash.cpp), so what an ended effect leaves in the hash is that counter and nothing else.
    World without, spent;
    {
        const auto throwaway = spent.registry.create();
        spent.registry.emplace<TransformComponent>(throwaway);
        EntityIds::Assign(spent.registry, throwaway);
        spent.registry.destroy(throwaway);
    }
    for (int tick = 1; tick <= 20; ++tick) {
        a.tick();
        b.tick();
        without.tick();
        spent.tick();
        CHECK_MSG(StateHash::Compute(a.registry) == StateHash::Compute(b.registry), "two runs hash alike at tick " + std::to_string(tick));
        if (tick < 15) {
            CHECK_MSG(a.registry.valid(ea) && b.registry.valid(eb), "alive");
            CHECK_MSG(StateHash::Compute(a.registry) != StateHash::Compute(spent.registry), "the effect is in the hash while it lives");
        }
    }
    CHECK_MSG(!a.registry.valid(ea), "gone");
    CHECK_EQ(a.entityCount(), without.entityCount());
    CHECK_MSG(StateHash::Compute(a.registry) == StateHash::Compute(spent.registry),
              "once it is gone the world hashes as one that made and destroyed an entity: nothing of the effect is left");
    CHECK_MSG(StateHash::Compute(a.registry) != StateHash::Compute(without.registry),
              "and the id counter is the difference from a world that never made one, by the hash's own rule");

    // A counter that was changed (a corrupted checkpoint, a hand-edited state) is not the same state: the hash says so at once, and the
    // end moves with it, which is the replay's way of noticing.
    World good, bad;
    const auto eg = good.addEffect(0.25f);
    const auto ebad = bad.addEffect(0.25f);
    for (int tick = 0; tick < 5; ++tick) { good.tick(); bad.tick(); }
    CHECK_MSG(StateHash::Compute(good.registry) == StateHash::Compute(bad.registry), "alike before the edit");
    auto& state = bad.registry.get<ScriptComponent>(ebad).state;
    const auto counter = std::find_if(state.begin(), state.end(), [](const auto& entry) { return entry.first == Effects::kTicksRunState; });
    CHECK_MSG(counter != state.end(), "the count is script state, which the hash folds");
    if (counter != state.end()) {
        CHECK_EQ(counter->second, 5.0f);
        counter->second += 1.0f;
    }
    CHECK_MSG(StateHash::Compute(good.registry) != StateHash::Compute(bad.registry), "an edited count is a different hash");
    CHECK_EQ(goneOnTick(good, eg, kStep, 50), 10);
    CHECK_EQ(goneOnTick(bad, ebad, kStep, 50), 9);
}


// ---- the presentation stream and the cue -------------------------------------------------------------------------------

uint32_t bitsOf(float value) {
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}

float floatOf(uint32_t bits) {
    float value = 0.0f;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

// The scenarios of tools/cue_ref.py, written again here (the block above holds only what they produce).
SoundCue makeCue(const std::string& path, SoundCueMode mode, const std::vector<float>& weights, float volumeMin = 1.0f, float volumeMax = 1.0f,
                 float pitchMin = 1.0f, float pitchMax = 1.0f, float cooldown = 0.0f) {
    SoundCue cue;
    cue.id = RandomService::NameKey(path);
    cue.mode = mode;
    for (size_t i = 0; i < weights.size(); ++i) cue.clips.push_back(SoundCueClip{"clip" + std::to_string(i) + ".wav", weights[i]});
    cue.volumeMin = volumeMin;
    cue.volumeMax = volumeMax;
    cue.pitchMin = pitchMin;
    cue.pitchMax = pitchMax;
    cue.cooldown = cooldown;
    return cue;
}

SoundCueRequest request(uint64_t counter, uint64_t key = 0, uint64_t ordinal = 0, double now = 0.0) {
    SoundCueRequest r;
    r.counter = counter;
    r.key = key;
    r.ordinal = ordinal;
    r.now = now;
    return r;
}

void testTheKeyAndTheDrawsAreTheTranscriptionBitForBit() {
    for (const CueKeyRow& row : kCueKeys) {
        const uint64_t key = PresentationRandom::Key(row.cueId, row.counter, row.caller, row.ordinal);
        CHECK_MSG(key == row.key, "key of (" + std::to_string(row.cueId) + ", " + std::to_string(row.counter) + ", " + std::to_string(row.caller) + ", " +
                                      std::to_string(row.ordinal) + ")");
        CHECK_MSG(PresentationRandom::Draw(key, PresentationRandom::kDrawClip) == row.draw0, "draw 0");
        CHECK_MSG(PresentationRandom::Draw(key, PresentationRandom::kDrawVolume) == row.draw1, "draw 1");
        CHECK_MSG(PresentationRandom::Draw(key, PresentationRandom::kDrawPitch) == row.draw2, "draw 2");
    }
    CHECK_EQ(PresentationRandom::kDrawClip, 0u);
    CHECK_EQ(PresentationRandom::kDrawVolume, 1u);
    CHECK_EQ(PresentationRandom::kDrawPitch, 2u);
    CHECK_MSG(RandomService::NameKey("tests/cues/random.cue") == kCueNameKeyRandom, "a cue's id is the FNV-1a of its path");
    // Each of the four inputs and the draw index changes the draw: a stream that ignored one would give two sounds one variant.
    const uint64_t base = PresentationRandom::Key(11, 22, 33, 44);
    CHECK_MSG(base != PresentationRandom::Key(12, 22, 33, 44), "the cue is in the key");
    CHECK_MSG(base != PresentationRandom::Key(11, 23, 33, 44), "the counter is in the key");
    CHECK_MSG(base != PresentationRandom::Key(11, 22, 34, 44), "the caller is in the key");
    CHECK_MSG(base != PresentationRandom::Key(11, 22, 33, 45), "the ordinal is in the key");
    CHECK_MSG(PresentationRandom::Key(1, 2, 3, 4) != PresentationRandom::Key(4, 3, 2, 1), "and the order of the four");
}

void testBelowAndLerpAreIntegerAndOnceRounded() {
    CHECK_EQ(PresentationRandom::Below(0, 10), 0u);
    CHECK_EQ(PresentationRandom::Below(~uint64_t{0}, 10), 9u);
    CHECK_EQ(PresentationRandom::Below(uint64_t{1} << 63, 10), 5u);
    CHECK_EQ(PresentationRandom::Below(~uint64_t{0}, 1), 0u);
    CHECK_EQ(PresentationRandom::Below(~uint64_t{0}, 0), 0u);
    CHECK_EQ(PresentationRandom::Below(0x123456789ABCDEF0ull, 1u << 28), static_cast<uint32_t>((0x12345678ull * (1ull << 28)) >> 32));
    for (uint64_t i = 0; i < 2000; ++i) CHECK_MSG(PresentationRandom::Below(RandomService::Hash(5, i), 7) < 7, "always below the total");
    // A range whose top is not above its bottom is its bottom, whatever the draw says.
    CHECK_EQ(bitsOf(PresentationRandom::Lerp(0.75f, 0.75f, ~uint64_t{0})), bitsOf(0.75f));
    CHECK_EQ(bitsOf(PresentationRandom::Lerp(0.75f, 0.5f, 123)), bitsOf(0.75f));
    // A reversed range is its bottom for a draw that would have moved it as well (123 is a unit of zero, which any reading gives the bottom for),
    // and so is a top that is not a number.
    for (const uint64_t bits : {~uint64_t{0}, uint64_t{1} << 63, (uint64_t{1} << 63) + 12345u}) {
        CHECK_EQ(bitsOf(PresentationRandom::Lerp(0.75f, 0.5f, bits)), bitsOf(0.75f));
        CHECK_EQ(bitsOf(PresentationRandom::Lerp(2.0f, -3.0f, bits)), bitsOf(2.0f));
        CHECK_EQ(bitsOf(PresentationRandom::Lerp(1.0f, std::numeric_limits<float>::quiet_NaN(), bits)), bitsOf(1.0f));
    }
    CHECK_EQ(bitsOf(PresentationRandom::Lerp(0.5f, 1.0f, 0)), bitsOf(0.5f));
    // The top of the draw is the top of the range at most, never over it. (It can BE the top: 0.5 + 0.5 * (1 - 2^-24) is half way between the
    // last float under 1 and 1, and a tie rounds to even.)
    const float top = PresentationRandom::Lerp(0.5f, 1.0f, ~uint64_t{0});
    CHECK_MSG(top <= 1.0f && top > 0.999f, "the highest draw is at most the top of the range: " + std::to_string(top));
}

void testWeightsAreIntegerUnitsAndTheEdgesRead() {
    for (const CueUnitRow& row : kCueUnits) {
        CHECK_MSG(SoundCue::WeightUnits(floatOf(row.weightBits)) == row.units, "units of weight bits " + std::to_string(row.weightBits));
    }
    CHECK_EQ(SoundCue::WeightUnits(std::numeric_limits<float>::quiet_NaN()), 0u);
    CHECK_EQ(SoundCue::WeightUnits(-0.0f), 0u);
    CHECK_EQ(SoundCue::kWeightUnit, 1024u);
    CHECK_EQ(SoundCue::kMaxWeightUnits, 1048576u);
}

void testRandomIsTheTranscriptionBitForBit() {
    const SoundCue cue = makeCue("tests/cues/random.cue", SoundCueMode::Random, {1.0f, 2.0f, 0.5f, 0.0f, 1.0f}, 0.5f, 1.0f, 0.75f, 1.25f);
    SoundCueHistory history;
    for (uint64_t counter = 0; counter < 16; ++counter) {
        const SoundCueResult result = cue.Resolve(history, request(counter, 0x1234, 0));
        const CueDrawRow& row = kCueRandom[counter];
        CHECK_MSG(result.Plays(), "a cue with clips plays");
        CHECK_MSG(result.clip == row.clip, "counter " + std::to_string(counter) + " picks clip " + std::to_string(row.clip) + ", not " + std::to_string(result.clip));
        CHECK_MSG(bitsOf(result.volume) == row.volumeBits, "counter " + std::to_string(counter) + " volume bits");
        CHECK_MSG(bitsOf(result.pitch) == row.pitchBits, "counter " + std::to_string(counter) + " pitch bits");
    }
    CHECK_EQ(history.plays, uint64_t{16});
}

void testRandomDependsOnItsFourInputsAndOnNoMemory() {
    const SoundCue cue = makeCue("tests/cues/memory.cue", SoundCueMode::Random, {1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f}, 0.0f, 1.0f, 0.5f, 2.0f);
    // The history has no say in Random: any history gives the sound the request names.
    SoundCueHistory fresh, old;
    old.plays = 987654;
    old.last = 3;
    old.lastAt = 12345.0;
    for (uint64_t counter = 0; counter < 64; ++counter) {
        SoundCueHistory a = fresh, b = old;
        const SoundCueResult x = cue.Resolve(a, request(counter, 9, 2));
        const SoundCueResult y = cue.Resolve(b, request(counter, 9, 2, 1.0e6));
        CHECK_MSG(x.clip == y.clip && bitsOf(x.volume) == bitsOf(y.volume) && bitsOf(x.pitch) == bitsOf(y.pitch), "the same request is the same sound, whatever came before");
        // And asking twice (a replay of the same tick) is the same again.
        SoundCueHistory c = fresh;
        const SoundCueResult z = cue.Resolve(c, request(counter, 9, 2));
        CHECK_MSG(z.clip == x.clip && bitsOf(z.volume) == bitsOf(x.volume), "asked twice, answered alike");
    }
    // The four inputs each move the sound: over 64 values of one, the clips are not all the same.
    const auto varies = [&](auto make) {
        int first = -2;
        bool moved = false;
        for (uint64_t v = 0; v < 64; ++v) {
            SoundCueHistory h;
            const int clip = cue.Resolve(h, make(v)).clip;
            if (first == -2) first = clip;
            if (clip != first) moved = true;
        }
        return moved;
    };
    CHECK_MSG(varies([](uint64_t v) { return request(v, 5, 6); }), "the counter moves the pick");
    CHECK_MSG(varies([](uint64_t v) { return request(5, v, 6); }), "the caller moves the pick");
    CHECK_MSG(varies([](uint64_t v) { return request(5, 6, v); }), "the ordinal moves the pick");
    const SoundCue other = makeCue("tests/cues/other.cue", SoundCueMode::Random, {1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f});
    int differing = 0;
    for (uint64_t counter = 0; counter < 64; ++counter) {
        SoundCueHistory a, b;
        if (cue.Resolve(a, request(counter, 1)).clip != other.Resolve(b, request(counter, 1)).clip) ++differing;
    }
    CHECK_MSG(differing > 20, "another cue (another id) is another stream: " + std::to_string(differing));
}

void testAWeightIsHowOftenAClipIsChosenAndAZeroWeightNeverIs() {
    const SoundCue cue = makeCue("tests/cues/weights.cue", SoundCueMode::Random, {1.0f, 3.0f, 0.0f, -2.0f, std::numeric_limits<float>::quiet_NaN()});
    int counts[5] = {0, 0, 0, 0, 0};
    for (uint64_t counter = 0; counter < 8000; ++counter) {
        SoundCueHistory h;
        const SoundCueResult r = cue.Resolve(h, request(counter, 1));
        CHECK_MSG(r.Plays() && r.clip >= 0 && r.clip < 5, "a pick");
        if (r.clip >= 0 && r.clip < 5) ++counts[r.clip];
    }
    CHECK_EQ(counts[2] + counts[3] + counts[4], 0);
    CHECK_MSG(counts[1] > counts[0] * 2.6 && counts[1] < counts[0] * 3.4, "a weight of 3 is about three times a weight of 1: " + std::to_string(counts[0]) + " and " + std::to_string(counts[1]));
}

void testNoRepeatIsTheTranscriptionAndNeverRepeatsWhenAnotherCanPlay() {
    const SoundCue cue = makeCue("tests/cues/norepeat.cue", SoundCueMode::NoRepeat, {1.0f, 1.0f, 2.0f, 1.0f});
    SoundCueHistory history;
    for (uint64_t counter = 0; counter < 24; ++counter) {
        const SoundCueResult r = cue.Resolve(history, request(counter, 7, 0));
        CHECK_MSG(r.clip == kCueNoRepeat[counter], "play " + std::to_string(counter) + " is clip " + std::to_string(kCueNoRepeat[counter]) + ", not " + std::to_string(r.clip));
    }
    SoundCueHistory long_;
    int previous = -1;
    for (uint64_t counter = 0; counter < 3000; ++counter) {
        const int clip = cue.Resolve(long_, request(counter, 7, 0)).clip;
        CHECK_MSG(clip != previous, "no clip twice in a row");
        previous = clip;
    }
    // A cue with ONE clip that can play has nothing else to play: it repeats, and does not go silent.
    const SoundCue one = makeCue("tests/cues/one.cue", SoundCueMode::NoRepeat, {0.0f, 1.0f, 0.0f});
    SoundCueHistory h;
    for (uint64_t counter = 0; counter < 5; ++counter) CHECK_EQ(one.Resolve(h, request(counter)).clip, 1);
    // A remembered clip that is no longer in the cue (it was edited to fewer clips) is no exclusion at all.
    SoundCueHistory stale;
    stale.last = 40;
    stale.plays = 3;
    CHECK_MSG(cue.Resolve(stale, request(0)).Plays(), "an index past the clips excludes nothing");
}

void testShuffleIsTheTranscriptionAndEveryRoundIsEveryClipOnce() {
    const struct { const char* path; std::vector<float> weights; const int* golden; size_t eligible; } rows[] = {
        {"tests/cues/shuffle4.cue", {1.0f, 0.0f, 3.0f, 1.0f, 2.0f}, kCueShuffle4, 4},
        {"tests/cues/shuffle3.cue", {1.0f, 1.0f, 1.0f}, kCueShuffle3, 3},
        {"tests/cues/shuffle2.cue", {0.0f, 5.0f, 1.0f}, kCueShuffle2, 2},
        {"tests/cues/shuffle5.cue", {1.0f, 1.0f, 1.0f, 1.0f, 1.0f}, kCueShuffle5, 5},
    };
    for (const auto& row : rows) {
        const SoundCue cue = makeCue(row.path, SoundCueMode::Shuffle, row.weights);
        SoundCueHistory history;
        std::vector<int> played;
        for (uint64_t play = 0; play < 600; ++play) {
            // The counter and the caller are what they like: a shuffle is of the cue, not of the moment.
            const SoundCueResult r = cue.Resolve(history, request(play * 31, play, play % 3));
            played.push_back(r.clip);
            if (play < 40) CHECK_MSG(r.clip == row.golden[play], std::string(row.path) + ": play " + std::to_string(play) + " is " + std::to_string(row.golden[play]));
        }
        const size_t k = row.eligible;
        for (size_t round = 0; round + 1 <= played.size() / k; ++round) {
            std::vector<int> bag(played.begin() + static_cast<long>(round * k), played.begin() + static_cast<long>((round + 1) * k));
            std::sort(bag.begin(), bag.end());
            CHECK_MSG(std::adjacent_find(bag.begin(), bag.end()) == bag.end() && bag.size() == k, std::string(row.path) + ": round " + std::to_string(round) + " plays each clip once");
            for (const int clip : bag) CHECK_MSG(row.weights[static_cast<size_t>(clip)] > 0.0f, "a clip of weight 0 is not in the bag");
        }
        for (size_t i = 1; i < played.size(); ++i) CHECK_MSG(played[i] != played[i - 1], std::string(row.path) + ": no clip twice in a row, round boundaries included");
    }
}

void testAShuffleOnlyReadsTheCuesOwnPlayCountNotTheMomentOrTheCaller() {
    const SoundCue cue = makeCue("tests/cues/shuffle3.cue", SoundCueMode::Shuffle, {1.0f, 1.0f, 1.0f});
    for (uint64_t plays = 0; plays < 30; ++plays) {
        SoundCueHistory a, b;
        a.plays = plays;
        b.plays = plays;
        b.last = 2;   // the clip last played is not what a shuffle reads
        const int x = cue.Resolve(a, request(1, 2, 3)).clip;
        const int y = cue.Resolve(b, request(99, 100, 101)).clip;
        CHECK_MSG(x == y, "the " + std::to_string(plays) + "th sound is the same for any caller and any last clip");
        CHECK_EQ(a.plays, plays + 1);
    }
    // One clip: nothing to shuffle, it plays. Weights only tell 0 from not 0: 1 and 1000 shuffle the same way.
    const SoundCue single = makeCue("tests/cues/single.cue", SoundCueMode::Shuffle, {0.0f, 4.0f});
    SoundCueHistory h;
    for (int i = 0; i < 4; ++i) CHECK_EQ(single.Resolve(h, request(i)).clip, 1);
    const SoundCue heavy = makeCue("tests/cues/shuffle3.cue", SoundCueMode::Shuffle, {1000.0f, 0.001f, 7.0f});
    SoundCueHistory h1, h2;
    for (int i = 0; i < 30; ++i) CHECK_EQ(heavy.Resolve(h1, request(i)).clip, cue.Resolve(h2, request(i)).clip);
}

void testACuePlaysNothingWhenItHasNothingToPlayAndLeavesItsHistoryAlone() {
    const SoundCue empty = makeCue("tests/cues/none.cue", SoundCueMode::Random, {});
    const SoundCue zeros = makeCue("tests/cues/zeros.cue", SoundCueMode::Shuffle, {0.0f, -1.0f, std::numeric_limits<float>::quiet_NaN()});
    for (const SoundCue* cue : {&empty, &zeros}) {
        SoundCueHistory h;
        h.plays = 5;
        h.last = 1;
        h.lastAt = 2.5;
        const SoundCueResult r = cue->Resolve(h, request(1, 2, 3, 100.0));
        CHECK_MSG(!r.Plays() && r.outcome == SoundCueOutcome::Empty && r.clip == -1, "nothing to play is Empty");
        CHECK_MSG(h.plays == 5 && h.last == 1 && h.lastAt == 2.5, "and the history is as it was");
    }
    for (const SoundCueMode mode : {SoundCueMode::Random, SoundCueMode::Shuffle, SoundCueMode::NoRepeat}) {
        const SoundCue cue = makeCue("tests/cues/m.cue", mode, {0.0f, 0.0f});
        SoundCueHistory h;
        CHECK_MSG(cue.Resolve(h, request(0)).outcome == SoundCueOutcome::Empty, "every mode agrees");
    }
}

void testCooldownSilencesTheCueUntilItsSecondsHavePassed() {
    const SoundCue cue = makeCue("tests/cues/cooldown.cue", SoundCueMode::Random, {1.0f, 1.0f}, 1.0f, 1.0f, 1.0f, 1.0f, 0.5f);
    SoundCueHistory h;
    // The very first sound is never held back, at any time on the clock.
    CHECK_MSG(cue.Resolve(h, request(0, 0, 0, 0.0)).Plays(), "the first sound plays at time 0");
    CHECK_EQ(h.plays, uint64_t{1});
    const int lastClip = h.last;
    const SoundCueResult early = cue.Resolve(h, request(1, 0, 0, 0.25));
    CHECK_MSG(early.outcome == SoundCueOutcome::Cooldown && !early.Plays() && early.clip == -1, "a quarter second later is held back");
    CHECK_MSG(h.plays == 1 && h.last == lastClip && h.lastAt == 0.0, "and the held request changes nothing, so it does not extend the cooldown");
    CHECK_MSG(cue.Resolve(h, request(2, 0, 0, 0.4999)).outcome == SoundCueOutcome::Cooldown, "just under the cooldown is held back");
    CHECK_MSG(cue.Resolve(h, request(3, 0, 0, 0.5)).Plays(), "exactly the cooldown later plays");
    CHECK_MSG(h.plays == 2 && h.lastAt == 0.5, "and starts the next cooldown from there");
    CHECK_MSG(cue.Resolve(h, request(4, 0, 0, 0.75)).outcome == SoundCueOutcome::Cooldown, "from the latest sound");
    // A NaN time reads as 0 and never as "long ago"; an infinite one the same.
    SoundCueHistory n;
    CHECK_MSG(cue.Resolve(n, request(0, 0, 0, std::numeric_limits<double>::quiet_NaN())).Plays(), "NaN: the first sound plays");
    CHECK_MSG(n.lastAt == 0.0, "and is remembered at time 0");
    CHECK_MSG(cue.Resolve(n, request(1, 0, 0, std::numeric_limits<double>::infinity())).outcome == SoundCueOutcome::Cooldown, "an infinite time is time 0, not the far future");
    // No cooldown: every request plays, at any time.
    const SoundCue free = makeCue("tests/cues/free.cue", SoundCueMode::Random, {1.0f});
    SoundCueHistory f;
    for (int i = 0; i < 5; ++i) CHECK_MSG(free.Resolve(f, request(i, 0, 0, 0.0)).Plays(), "no cooldown, no holding back");
}

void testTheRangesAreWhereTheyAreAndADegenerateRangeIsExact() {
    const SoundCue cue = makeCue("tests/cues/range.cue", SoundCueMode::Random, {1.0f}, 0.25f, 0.75f, 0.5f, 2.0f);
    float lowest = 9.0f, highest = -9.0f, lowPitch = 9.0f, highPitch = -9.0f;
    for (uint64_t counter = 0; counter < 2000; ++counter) {
        SoundCueHistory h;
        const SoundCueResult r = cue.Resolve(h, request(counter));
        lowest = std::min(lowest, r.volume);
        highest = std::max(highest, r.volume);
        lowPitch = std::min(lowPitch, r.pitch);
        highPitch = std::max(highPitch, r.pitch);
    }
    CHECK_MSG(lowest >= 0.25f && highest <= 0.75f && highest > 0.74f && lowest < 0.26f, "volume stays in [0.25, 0.75] and spans it: " + std::to_string(lowest) + " to " + std::to_string(highest));
    CHECK_MSG(lowPitch >= 0.5f && highPitch <= 2.0f && highPitch > 1.95f && lowPitch < 0.55f, "pitch stays in [0.5, 2] and spans it: " + std::to_string(lowPitch) + " to " + std::to_string(highPitch));
    const SoundCue still = makeCue("tests/cues/still.cue", SoundCueMode::Random, {1.0f}, 0.6f, 0.6f, 1.25f, 1.25f);
    for (uint64_t counter = 0; counter < 50; ++counter) {
        SoundCueHistory h;
        const SoundCueResult r = still.Resolve(h, request(counter));
        CHECK_MSG(bitsOf(r.volume) == bitsOf(0.6f) && bitsOf(r.pitch) == bitsOf(1.25f), "a degenerate range is its value, to the bit");
    }
}

void testACueNeverTouchesASimulationStreamOrTheHash() {
    entt::registry registry;
    EntityIds::Attach(registry);
    const auto entity = registry.create();
    registry.emplace<TransformComponent>(entity);
    EntityIds::Assign(registry, entity);
    RandomService& random = RandomService::Get(registry);
    random.Stream("gameplay", 1).NextU64();
    const uint64_t before = StateHash::Compute(registry);
    const size_t streams = random.StreamCount();
    const uint64_t state = random.Stream("gameplay", 1).State();
    const SoundCue cue = makeCue("tests/cues/hash.cue", SoundCueMode::Shuffle, {1.0f, 1.0f, 1.0f}, 0.5f, 1.0f, 0.9f, 1.1f);
    SoundCueHistory history;
    for (uint64_t counter = 0; counter < 100; ++counter) cue.Resolve(history, request(counter, RandomService::EntitySalt(registry, entity), counter % 4));
    CHECK_MSG(StateHash::Compute(registry) == before, "a hundred sounds, and the state hash has not moved");
    CHECK_EQ(random.StreamCount(), streams);
    CHECK_MSG(random.Stream("gameplay", 1).State() == state, "a simulation stream was not advanced");
    CHECK_MSG(history.plays == 100, "the cue's own memory is the only thing that moved");
}

// ---- the file ------------------------------------------------------------------------------------------------------

const char* kGoodCue = R"({
  "Version": 1, "Mode": "NoRepeat",
  "Clips": [ { "Path": "assets/audio/step_a.wav", "Weight": 2 }, "assets/audio/step_b.wav", { "Path": "assets/audio/step_c.wav", "Weight": 0 } ],
  "Volume": [0.9, 0.6], "Pitch": 1.5, "Cooldown": 0.08
})";

void testACueFileIsReadFieldByField() {
    SoundCue cue;
    std::string error;
    CHECK_MSG(SoundCue::Parse(kGoodCue, "assets/cues/step.cue", cue, error), "a good cue parses: " + error);
    CHECK_MSG(cue.mode == SoundCueMode::NoRepeat, "mode");
    CHECK_EQ(cue.clips.size(), size_t{3});
    CHECK_MSG(cue.clips.size() == 3 && cue.clips[0].path == "assets/audio/step_a.wav" && cue.clips[0].weight == 2.0f, "an object clip with its weight");
    CHECK_MSG(cue.clips.size() == 3 && cue.clips[1].path == "assets/audio/step_b.wav" && cue.clips[1].weight == 1.0f, "a bare string is weight 1");
    CHECK_MSG(cue.clips.size() == 3 && cue.clips[2].weight == 0.0f, "weight 0 is read as 0 (and never plays)");
    CHECK_MSG(bitsOf(cue.volumeMin) == bitsOf(0.6f) && bitsOf(cue.volumeMax) == bitsOf(0.9f), "a reversed pair is turned round");
    CHECK_MSG(cue.pitchMin == 1.5f && cue.pitchMax == 1.5f, "a single number is both ends");
    CHECK_MSG(cue.cooldown > 0.0799f && cue.cooldown < 0.0801f, "cooldown");
    CHECK_MSG(cue.id == RandomService::NameKey("assets/cues/step.cue"), "the id is the key of the name it was read under");

    SoundCue minimal;
    CHECK_MSG(SoundCue::Parse(R"({"Clips": ["a.wav"]})", "m.cue", minimal, error), "only Clips is required: " + error);
    CHECK_MSG(minimal.mode == SoundCueMode::Random && minimal.volumeMin == 1.0f && minimal.volumeMax == 1.0f && minimal.pitchMin == 1.0f && minimal.cooldown == 0.0f, "and the rest is the default");

    // Out of range is clamped to what the mixer can do, so what is authored is what is heard.
    SoundCue clamped;
    CHECK_MSG(SoundCue::Parse(R"({"Clips": ["a.wav"], "Volume": [-3, 7], "Pitch": [0.01, 40], "Cooldown": 1e9})", "c.cue", clamped, error), "an out-of-range cue parses: " + error);
    CHECK_MSG(clamped.volumeMin == 0.0f && clamped.volumeMax == SoundCue::kMaxVolume, "volume clamped to [0, 1]");
    CHECK_MSG(clamped.pitchMin == SoundCue::kMinPitch && clamped.pitchMax == SoundCue::kMaxPitch, "pitch clamped to [0.5, 2]");
    CHECK_MSG(clamped.cooldown == SoundCue::kMaxCooldown, "cooldown clamped");
}

void testACueThatCannotBeUsedIsRefusedWithAReason() {
    const struct { const char* text; const char* why; } bad[] = {
        {"", "no text"},
        {"{", "truncated"},
        {"[1, 2]", "an array is not a cue"},
        {"3", "a number is not a cue"},
        {R"({"Version": 2, "Clips": ["a.wav"]})", "a Version this engine does not read"},
        {R"({"Version": "1", "Clips": ["a.wav"]})", "a Version that is not a number"},
        {R"({"Mode": "Loud", "Clips": ["a.wav"]})", "an unknown Mode"},
        {R"({"Mode": 3, "Clips": ["a.wav"]})", "a Mode that is not a word"},
        {R"({"Mode": "random", "Clips": ["a.wav"]})", "a Mode in the wrong case"},
        {R"({})", "no Clips"},
        {R"({"Clips": []})", "an empty Clips"},
        {R"({"Clips": "a.wav"})", "Clips that is not an array"},
        {R"({"Clips": [{"Weight": 1}]})", "a clip with no Path"},
        {R"({"Clips": [""]})", "a clip with an empty path"},
        {R"({"Clips": [3]})", "a clip that is a number"},
        {R"({"Clips": [{"Path": "a.wav", "Weight": "heavy"}]})", "a Weight that is not a number"},
        {R"({"Clips": ["a.wav"], "Volume": "loud"})", "a Volume that is not a number or a pair"},
        {R"({"Clips": ["a.wav"], "Volume": [1, 2, 3]})", "a Volume of three"},
        {R"({"Clips": ["a.wav"], "Pitch": [1]})", "a Pitch of one"},
        {R"({"Clips": ["a.wav"], "Pitch": ["a", "b"]})", "a Pitch of words"},
        {R"({"Clips": ["a.wav"], "Cooldown": "soon"})", "a Cooldown that is not a number"},
        {R"({"Clips": ["a.wav"], "Volume": NaN})", "a NaN literal, which JSON has no word for (so a number the cue reads is never one)"},
    };
    for (const auto& row : bad) {
        SoundCue cue;
        cue.volumeMin = 0.123f;   // an untouched output on a refusal
        std::string error;
        CHECK_MSG(!SoundCue::Parse(row.text, "bad.cue", cue, error), std::string("refused: ") + row.why);
        CHECK_MSG(!error.empty(), std::string("with a reason: ") + row.why);
        CHECK_MSG(cue.volumeMin == 0.123f && cue.clips.empty(), std::string("and the output left as it was: ") + row.why);
    }
    // Text that is not JSON says so, and is not read as the next thing it fails to be (an empty reason would be too little, a wrong one a lie).
    for (const char* text : {"", "{", "{ not json", "Clips: a.wav"}) {
        SoundCue unreadable;
        std::string reason;
        CHECK_MSG(!SoundCue::Parse(text, "bad.cue", unreadable, reason) && reason.rfind("not JSON", 0) == 0, std::string("text that is not JSON is called that: ") + reason);
    }
    // More clips than a cue may hold.
    std::string many = R"({"Clips": [)";
    for (size_t i = 0; i <= SoundCue::kMaxClips; ++i) many += std::string(i ? "," : "") + "\"c" + std::to_string(i) + ".wav\"";
    many += "]}";
    SoundCue cue;
    std::string error;
    CHECK_MSG(!SoundCue::Parse(many, "many.cue", cue, error), "more than 256 clips is refused");
    many = R"({"Clips": [)";
    for (size_t i = 0; i < SoundCue::kMaxClips; ++i) many += std::string(i ? "," : "") + "\"c" + std::to_string(i) + ".wav\"";
    many += "]}";
    CHECK_MSG(SoundCue::Parse(many, "many.cue", cue, error) && cue.clips.size() == SoundCue::kMaxClips, "exactly 256 is fine");
}

void testTheLibraryReadsACueOnceRemembersAFailureAndReadsAgainWhenForgotten() {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "supersonic_s27_cues";
    fs::remove_all(dir);
    fs::create_directories(dir);
    const std::string good = (dir / "good.cue").string();
    const std::string broken = (dir / "broken.cue").string();
    const std::string missing = (dir / "missing.cue").string();
    {
        std::ofstream(good) << R"({"Mode": "Shuffle", "Clips": ["a.wav", "b.wav"]})";
        std::ofstream(broken) << "{ not json";
    }

    entt::registry registry;
    SoundCueLibrary& library = SoundCueLibrary::For(registry);
    CHECK_MSG(&library == &SoundCueLibrary::For(registry) && SoundCueLibrary::Find(registry) == &library, "one library to a registry, found where it was made");
    const SoundCue* first = library.Acquire(good);
    CHECK_MSG(first != nullptr && first->mode == SoundCueMode::Shuffle && first->clips.size() == 2, "a cue on disk is read");
    CHECK_MSG(library.Acquire(good) == first, "and only once: the second acquire is the same cue");
    CHECK_MSG(library.Acquire(broken) == nullptr, "a file that is not a cue is nothing");
    CHECK_MSG(library.Acquire(missing) == nullptr, "and a file that is not there");
    CHECK_EQ(library.Count(), size_t{3});

    // A failure is remembered: writing the file now does not make it a cue until it is forgotten (the asset watcher's call).
    std::ofstream(missing) << R"({"Clips": ["c.wav"]})" << std::flush;
    CHECK_MSG(library.Acquire(missing) == nullptr, "a cue that failed is not retried by itself");
    library.Forget(missing);
    const SoundCue* later = library.Acquire(missing);
    CHECK_MSG(later != nullptr && later->clips.size() == 1, "forgotten, it is read again");

    // An edit to a cue that was read is seen after a Forget and not before.
    std::ofstream(good) << R"({"Mode": "Random", "Clips": ["a.wav", "b.wav", "c.wav"]})" << std::flush;
    const auto clipsOf = [](const SoundCue* cue) { return cue ? cue->clips.size() : size_t{0}; };
    CHECK_MSG(clipsOf(library.Acquire(good)) == 2, "still the one it read");
    library.Forget(good);
    const SoundCue* edited = library.Acquire(good);
    CHECK_MSG(clipsOf(edited) == 3 && edited && edited->mode == SoundCueMode::Random, "the edit, once forgotten");

    const SoundCue* inserted = library.Insert("memory.cue", R"({"Clips": ["m.wav"]})");
    CHECK_MSG(inserted != nullptr && library.Acquire("memory.cue") == inserted, "a cue made in memory is found by its name");
    CHECK_MSG(library.Insert("bad.cue", "[]") == nullptr && library.Acquire("bad.cue") == nullptr, "and a bad one is nothing");
    library.Clear();
    CHECK_EQ(library.Count(), size_t{0});

    SoundCueHistories& histories = SoundCueHistories::For(registry);
    CHECK_MSG(&histories == &SoundCueHistories::For(registry) && SoundCueHistories::Find(registry) == &histories, "one set of histories to a registry");
    CHECK_MSG(histories.now == 0.0 && histories.frames == 0 && histories.byCue.empty(), "which starts empty");
    entt::registry untouched;
    CHECK_MSG(SoundCueLibrary::Find(untouched) == nullptr && SoundCueHistories::Find(untouched) == nullptr, "a registry that never used a cue has neither");
    fs::remove_all(dir);
}


// ---- S27 step 2b: a source with a Cue ---------------------------------------------------------------------------------------

// A mono 16-bit clip of `frames` frames: a saw of small integers, so that every frame differs from its neighbours.
AudioClip sawClip(size_t frames, uint32_t rate = 48000) {
    AudioClip clip;
    clip.channels = 1;
    clip.sampleRate = rate;
    clip.bitsPerSample = 16;
    clip.pcm.resize(frames * sizeof(int16_t));
    for (size_t i = 0; i < frames; ++i) {
        const int16_t v = static_cast<int16_t>(static_cast<int>(i * 37u % 2001u) - 1000);
        std::memcpy(clip.pcm.data() + i * sizeof(int16_t), &v, sizeof(v));
    }
    return clip;
}

AudioEngineOptions headlessOptions() {
    AudioEngineOptions options;
    options.headless = true;
    options.sampleRate = 48000;
    options.autoPump = false;
    return options;
}

entt::entity addCueSource(entt::registry& registry, const std::string& cue, bool loop, const char* file = "generated:unused") {
    const entt::entity entity = registry.create();
    registry.emplace<TransformComponent>(entity);
    auto& source = registry.emplace<AudioSourceComponent>(entity);
    source.soundFile = file;
    source.cue = cue;
    source.loop = loop;
    source.isPlaying = true;
    source.spatialBlend = 0.0f;
    return entity;
}

std::string pathOfVoice(AudioEngine& engine, const AudioSourceComponent& source) {
    return source.voice == AudioEngine::kInvalidVoice ? std::string("<none>") : engine.PathOf(source.voice);
}

void testACueSourcePlaysTheClipItsCueChoosesAndNotItsOwnFile() {
    AudioEngine engine(headlessOptions());
    CHECK(engine.AddClip("generated:a", sawClip(4800)) != nullptr);
    entt::registry registry;
    AudioSystem::Attach(registry, engine);
    SoundCueLibrary::For(registry).Insert("memory.cue", R"({"Clips": ["generated:a"]})");

    const entt::entity cued = addCueSource(registry, "memory.cue", true, "generated:there_is_no_such_clip");
    AudioSystem::Update(registry, engine, 0.016f);
    const AudioSourceComponent& source = registry.get<AudioSourceComponent>(cued);
    CHECK_MSG(source.voice != AudioEngine::kInvalidVoice && !source.failedToLoad, "a source with a cue starts a voice");
    CHECK_MSG(pathOfVoice(engine, source) == "generated:a", "on the clip the cue chose, not the file the source names: " + pathOfVoice(engine, source));
    CHECK_MSG(source.cueClip == "generated:a" && source.cueResolved == "memory.cue" && source.cueStarts == 1, "and it remembers which, and how many sounds");

    // The control: the same source with no cue names a clip that is not there, and has no voice.
    const entt::entity plain = addCueSource(registry, "", true, "generated:there_is_no_such_clip");
    AudioSystem::Update(registry, engine, 0.016f);
    const AudioSourceComponent& control = registry.get<AudioSourceComponent>(plain);
    CHECK_MSG(control.voice == AudioEngine::kInvalidVoice && control.failedToLoad, "without the cue the same source has nothing to play");
    CHECK_MSG(control.cueStarts == 0 && control.cueResolved.empty() && control.cueClip.empty(), "and keeps nothing of a cue");
    AudioSystem::Detach(registry);
}

void testALoopingCueSourceKeepsItsVoiceAndAChangedCueStartsAnother() {
    AudioEngine engine(headlessOptions());
    CHECK(engine.AddClip("generated:a", sawClip(4800)) != nullptr);
    CHECK(engine.AddClip("generated:b", sawClip(4800)) != nullptr);
    entt::registry registry;
    AudioSystem::Attach(registry, engine);
    SoundCueLibrary& library = SoundCueLibrary::For(registry);
    library.Insert("a.cue", R"({"Clips": ["generated:a"]})");
    library.Insert("b.cue", R"({"Clips": ["generated:b"]})");
    library.Insert("empty.cue", R"({"Clips": [{"Path": "generated:a", "Weight": 0}]})");

    const entt::entity entity = addCueSource(registry, "a.cue", true);
    AudioSystem::Update(registry, engine, 0.016f);
    const AudioEngine::VoiceId first = registry.get<AudioSourceComponent>(entity).voice;
    CHECK(first != AudioEngine::kInvalidVoice);
    for (int i = 0; i < 5; ++i) AudioSystem::Update(registry, engine, 0.016f);
    AudioSourceComponent& source = registry.get<AudioSourceComponent>(entity);
    CHECK_MSG(source.voice == first && source.cueStarts == 1, "a loop is one sound: the cue is asked once, not every frame");

    source.cue = "b.cue";
    AudioSystem::Update(registry, engine, 0.016f);
    CHECK_MSG(source.voice != AudioEngine::kInvalidVoice && source.voice != first, "pointed at another cue it starts another voice");
    CHECK_MSG(pathOfVoice(engine, source) == "generated:b" && source.cueResolved == "b.cue" && source.cueStarts == 2, "from that cue");

    source.cue = "no/such/file.cue";
    AudioSystem::Update(registry, engine, 0.016f);
    CHECK_MSG(source.voice == AudioEngine::kInvalidVoice && source.failedToLoad, "a cue that is not there stops the old sound and fails the source");
    source.failedToLoad = false;
    source.cue = "empty.cue";
    AudioSystem::Update(registry, engine, 0.016f);
    CHECK_MSG(source.voice == AudioEngine::kInvalidVoice && source.failedToLoad, "and so does a cue with nothing in it that can play");
    CHECK_MSG(source.cueClip == "generated:b" && source.cueStarts == 2, "which asked the engine for nothing: the clip it last started is the one it still names");

    // Taking the cue away hands the source back to its own file, and nothing of the cue is kept (its multipliers are the neutral ones).
    source.failedToLoad = false;
    source.cueVolume = 0.5f;
    source.cuePitch = 0.5f;
    source.cue.clear();
    source.soundFile = "generated:a";
    AudioSystem::Update(registry, engine, 0.016f);
    CHECK_MSG(pathOfVoice(engine, source) == "generated:a" && source.cueResolved.empty() && source.cueClip.empty(), "without a cue it is the source it was, and forgets the cue");
    CHECK_MSG(source.cueVolume == 1.0f && source.cuePitch == 1.0f, "and its multipliers are the neutral ones again");
    AudioSystem::Detach(registry);
}

void testAOneShotCueSourcePlaysOnceAndAgainWhenToldTo() {
    AudioEngine engine(headlessOptions());
    CHECK(engine.AddClip("generated:a", sawClip(4800)) != nullptr);
    entt::registry registry;
    AudioSystem::Attach(registry, engine);
    SoundCueLibrary::For(registry).Insert("a.cue", R"({"Clips": ["generated:a"]})");
    const entt::entity entity = addCueSource(registry, "a.cue", false);
    AudioSourceComponent& source = registry.get<AudioSourceComponent>(entity);

    AudioSystem::Update(registry, engine, 0.016f);
    CHECK_MSG(source.voice != AudioEngine::kInvalidVoice && engine.IsVoicePlaying(source.voice), "the sound starts");
    engine.PumpHeadless(5000);
    AudioSystem::Update(registry, engine, 0.016f);
    CHECK_MSG(source.voice == AudioEngine::kInvalidVoice && source.finishedCue == "a.cue", "and when it has played through the source is over");
    for (int i = 0; i < 5; ++i) AudioSystem::Update(registry, engine, 0.016f);
    CHECK_MSG(source.voice == AudioEngine::kInvalidVoice && source.cueStarts == 1, "and does not start again, as a clip that played does not");

    source.isPlaying = false;
    AudioSystem::Update(registry, engine, 0.016f);
    CHECK_MSG(source.finishedCue.empty(), "turned off, it forgets that it played");
    source.isPlaying = true;
    AudioSystem::Update(registry, engine, 0.016f);
    CHECK_MSG(source.voice != AudioEngine::kInvalidVoice && source.cueStarts == 2, "and on again it sounds a second time");

    // A one-shot pointed at another cue, after it played, plays that one.
    engine.PumpHeadless(5000);
    AudioSystem::Update(registry, engine, 0.016f);
    CHECK_MSG(source.voice == AudioEngine::kInvalidVoice && source.finishedCue == "a.cue", "played through again");
    SoundCueLibrary::For(registry).Insert("b.cue", R"({"Clips": ["generated:a"]})");
    source.cue = "b.cue";
    AudioSystem::Update(registry, engine, 0.016f);
    CHECK_MSG(source.voice != AudioEngine::kInvalidVoice && source.cueResolved == "b.cue", "another cue is another sound");
    AudioSystem::Detach(registry);
}

// A source's start is the cue's own draw for (the frame it starts on, the entity's key, how many starts of its own it has made).
void testASourcesStartIsTheCuesDrawForTheFrameTheEntityAndItsOwnStartNumber() {
    AudioEngine engine(headlessOptions());
    for (const char* name : {"generated:a", "generated:b", "generated:c"}) CHECK(engine.AddClip(name, sawClip(4800)) != nullptr);
    entt::registry registry;
    AudioSystem::Attach(registry, engine);
    SoundCueLibrary& library = SoundCueLibrary::For(registry);
    library.Insert("three.cue", R"({"Mode": "Random", "Clips": ["generated:a", "generated:b", "generated:c"], "Volume": [0.3, 0.9], "Pitch": [0.8, 1.2]})");
    const SoundCue* cue = library.Acquire("three.cue");
    CHECK(cue != nullptr);
    if (cue == nullptr) return;
    const entt::entity entity = addCueSource(registry, "three.cue", false);
    AudioSourceComponent& source = registry.get<AudioSourceComponent>(entity);
    const uint64_t key = RandomService::EntitySalt(registry, entity);
    for (uint64_t start = 0; start < 24; ++start) {
        source.isPlaying = false;
        AudioSystem::Update(registry, engine, 0.016f);
        source.isPlaying = true;
        AudioSystem::Update(registry, engine, 0.016f);
        const SoundCueHistories* histories = SoundCueHistories::Find(registry);
        CHECK(histories != nullptr);
        if (histories == nullptr) return;
        SoundCueRequest request;
        request.counter = histories->frames;
        request.key = key;
        request.ordinal = start;
        request.now = histories->now;
        SoundCueHistory fresh;
        const SoundCueResult want = cue->Resolve(fresh, request);
        CHECK_MSG(want.Plays() && source.cueStarts == start + 1 && pathOfVoice(engine, source) == cue->clips[static_cast<size_t>(want.clip)].path &&
                      source.cueVolume == want.volume && source.cuePitch == want.pitch,
                  "start " + std::to_string(start) + " is the cue's draw for its frame, its key and its start number (clip, volume and pitch)");
    }
}

// A start the engine does not make is a start the cue does not remember, whatever it had remembered before: the memory goes back to what it was.
void testARefusedStartLeavesTheCuesMemoryOfTheStartsThatSounded() {
    AudioEngine engine(headlessOptions());
    CHECK(engine.AddClip("generated:a", sawClip(4800)) != nullptr);
    entt::registry registry;
    AudioSystem::Attach(registry, engine);
    SoundCueLibrary& library = SoundCueLibrary::For(registry);
    library.Insert("once.cue", R"({"Clips": ["generated:a"]})");
    const SoundCue* cue = library.Acquire("once.cue");
    CHECK(cue != nullptr);
    if (cue == nullptr) return;
    const entt::entity entity = addCueSource(registry, "once.cue", false);
    AudioSourceComponent& source = registry.get<AudioSourceComponent>(entity);
    AudioSystem::Update(registry, engine, 0.016f);
    CHECK(source.voice != AudioEngine::kInvalidVoice);
    const SoundCueHistories* histories = SoundCueHistories::Find(registry);
    CHECK(histories != nullptr);
    if (histories == nullptr) return;
    const auto playsOf = [&]() {
        const auto found = histories->byCue.find(cue->id);
        return found == histories->byCue.end() ? uint64_t{999} : static_cast<uint64_t>(found->second.plays);
    };
    CHECK_EQ(playsOf(), uint64_t{1});
    engine.PumpHeadless(5000);
    AudioSystem::Update(registry, engine, 0.016f);
    CHECK(engine.UnloadClip("generated:a"));   // the clip is gone: the next start is one the engine cannot make
    source.isPlaying = false;
    AudioSystem::Update(registry, engine, 0.016f);
    source.isPlaying = true;
    AudioSystem::Update(registry, engine, 0.016f);
    CHECK_MSG(source.voice == AudioEngine::kInvalidVoice && source.failedToLoad, "(premise: the start was refused)");
    CHECK_MSG(playsOf() == 1u, "and the cue remembers the one start that sounded, not none and not two: " + std::to_string(playsOf()));
}

// A one-shot cue source the voice cap has no room for is over, as a clip's source is: it does not ask again when the room appears.
void testAOneShotCueSourceTheCapRefusedIsOverAndAsksNoMore() {
    AudioEngine engine(headlessOptions());
    CHECK(engine.AddClip("generated:a", sawClip(48000)) != nullptr);
    engine.SetMaxVoices(1);
    AudioPlayParams held;
    held.loop = true;
    held.priority = 255;
    const AudioEngine::VoiceId holder = engine.Play("generated:a", held);
    CHECK(holder != AudioEngine::kInvalidVoice);
    entt::registry registry;
    AudioSystem::Attach(registry, engine);
    SoundCueLibrary::For(registry).Insert("a.cue", R"({"Clips": ["generated:a"]})");
    const entt::entity entity = addCueSource(registry, "a.cue", false);
    AudioSourceComponent& source = registry.get<AudioSourceComponent>(entity);
    AudioSystem::Update(registry, engine, 0.016f);
    CHECK_MSG(source.voice == AudioEngine::kInvalidVoice && !source.failedToLoad && source.finishedCue == "a.cue", "a full cap is not a failure, and the one-shot is over");
    engine.Stop(holder);
    for (int i = 0; i < 4; ++i) AudioSystem::Update(registry, engine, 0.016f);
    CHECK_MSG(source.voice == AudioEngine::kInvalidVoice && source.cueStarts == 0u, "and with room again it does not start");
    AudioSystem::Detach(registry);
}

// A source that played a file through, and is then given a cue, is a new sound: it is not held back by the file it finished.
void testAPlainSourceThatPlayedThroughSoundsWhenItIsGivenACue() {
    AudioEngine engine(headlessOptions());
    CHECK(engine.AddClip("generated:a", sawClip(4800)) != nullptr);
    CHECK(engine.AddClip("generated:b", sawClip(4800)) != nullptr);
    entt::registry registry;
    AudioSystem::Attach(registry, engine);
    SoundCueLibrary::For(registry).Insert("b.cue", R"({"Clips": ["generated:b"]})");
    const entt::entity entity = addCueSource(registry, "", false, "generated:a");
    AudioSourceComponent& source = registry.get<AudioSourceComponent>(entity);
    AudioSystem::Update(registry, engine, 0.016f);
    CHECK(source.voice != AudioEngine::kInvalidVoice);
    engine.PumpHeadless(5000);
    AudioSystem::Update(registry, engine, 0.016f);
    CHECK_MSG(source.voice == AudioEngine::kInvalidVoice && source.finishedFile == "generated:a", "(premise: it played its file through and is over)");
    source.cue = "b.cue";
    AudioSystem::Update(registry, engine, 0.016f);
    CHECK_MSG(pathOfVoice(engine, source) == "generated:b" && source.cueStarts == 1u, "given a cue it sounds the cue's clip, the file it finished is not what holds it back");
}

void testTheCuesVariationIsSpreadOverSourcesAndOverRestartsAndIsTheSameEveryRun() {
    const auto run = [](std::string& clips, std::string& restarts) {
        AudioEngine engine(headlessOptions());
        CHECK(engine.AddClip("generated:a", sawClip(4800)) != nullptr);
        CHECK(engine.AddClip("generated:b", sawClip(4800)) != nullptr);
        entt::registry registry;
        AudioSystem::Attach(registry, engine);
        SoundCueLibrary::For(registry).Insert("two.cue", R"({"Mode": "Random", "Clips": ["generated:a", "generated:b"]})");
        std::vector<entt::entity> entities;
        for (int i = 0; i < 48; ++i) entities.push_back(addCueSource(registry, "two.cue", false));
        AudioSystem::Update(registry, engine, 0.016f);
        for (const entt::entity entity : entities) {
            clips += pathOfVoice(engine, registry.get<AudioSourceComponent>(entity)) == "generated:a" ? 'a' : 'b';
        }
        // One source, restarted on 40 different frames: its n-th sound is its own draw.
        const entt::entity lone = entities.front();
        for (int i = 0; i < 40; ++i) {
            AudioSourceComponent& source = registry.get<AudioSourceComponent>(lone);
            source.isPlaying = false;
            AudioSystem::Update(registry, engine, 0.016f);
            source.isPlaying = true;
            AudioSystem::Update(registry, engine, 0.016f);
            restarts += pathOfVoice(engine, source) == "generated:a" ? 'a' : 'b';
        }
        AudioSystem::Detach(registry);
    };
    std::string clipsOne, restartsOne, clipsTwo, restartsTwo;
    run(clipsOne, restartsOne);
    run(clipsTwo, restartsTwo);
    const auto count = [](const std::string& text, char c) { return static_cast<int>(std::count(text.begin(), text.end(), c)); };
    CHECK_MSG(count(clipsOne, 'a') >= 8 && count(clipsOne, 'b') >= 8, "forty-eight sources of one cue, on one frame, do not all sound alike: " + clipsOne);
    CHECK_MSG(count(restartsOne, 'a') >= 8 && count(restartsOne, 'b') >= 8, "nor does one source restarted forty times: " + restartsOne);
    CHECK_MSG(clipsOne == clipsTwo && restartsOne == restartsTwo, "and two runs sound the same, to the clip: nothing of it is a clock or an address");
}

void testACooldownKeepsASecondSourceQuietUntilItsSecondsPass() {
    AudioEngine engine(headlessOptions());
    CHECK(engine.AddClip("generated:a", sawClip(48000)) != nullptr);
    entt::registry registry;
    AudioSystem::Attach(registry, engine);
    SoundCueLibrary::For(registry).Insert("step.cue", R"({"Clips": ["generated:a"], "Cooldown": 1.0})");

    // One-shots: the second of the same frame is over before it began, as one the cap took the place of is.
    const entt::entity first = addCueSource(registry, "step.cue", false);
    const entt::entity second = addCueSource(registry, "step.cue", false);
    AudioSystem::Update(registry, engine, 0.016f);
    const AudioSourceComponent& a = registry.get<AudioSourceComponent>(first);
    const AudioSourceComponent& b = registry.get<AudioSourceComponent>(second);
    CHECK_MSG((a.voice != AudioEngine::kInvalidVoice) != (b.voice != AudioEngine::kInvalidVoice), "of two one-shots of one cue on one frame exactly one sounds");
    const AudioSourceComponent& quiet = a.voice == AudioEngine::kInvalidVoice ? a : b;
    CHECK_MSG(quiet.finishedCue == "step.cue" && quiet.cueStarts == 0, "the other is over, and did not count as a sound");

    // Loops wait and ask again: it sounds when the second is up, measured on the frames' own deltas.
    entt::registry registry2;
    AudioSystem::Attach(registry2, engine);
    SoundCueLibrary::For(registry2).Insert("step.cue", R"({"Clips": ["generated:a"], "Cooldown": 1.0})");
    const entt::entity loopA = addCueSource(registry2, "step.cue", true);
    const entt::entity loopB = addCueSource(registry2, "step.cue", true);
    AudioSystem::Update(registry2, engine, 0.016f);
    const AudioSourceComponent& la = registry2.get<AudioSourceComponent>(loopA);
    const AudioSourceComponent& lb = registry2.get<AudioSourceComponent>(loopB);
    const AudioSourceComponent& waiting = la.voice == AudioEngine::kInvalidVoice ? la : lb;
    CHECK_MSG((la.voice == AudioEngine::kInvalidVoice) != (lb.voice == AudioEngine::kInvalidVoice), "of two loops one sounds and one waits");
    CHECK_MSG(waiting.retryAfter > 0.0f, "the waiting one will ask again");
    AudioSystem::Update(registry2, engine, 0.3f);
    CHECK_MSG(waiting.voice == AudioEngine::kInvalidVoice, "0.3 seconds on, the cue is still resting");
    AudioSystem::Update(registry2, engine, 0.8f);
    CHECK_MSG(waiting.voice != AudioEngine::kInvalidVoice && waiting.cueStarts == 1, "1.1 seconds on, it sounds");
    AudioSystem::Detach(registry2);
    AudioSystem::Detach(registry);
}

void testACueSourceIsHeardAtTheCuesVolumeAndPitchTimesItsOwn() {
    // A cue source with source volume 0.5 and a cue volume of 0.5 is heard as a plain source with volume 0.25, sample for sample,
    // and the same for pitch (1 x 1.5 against 1.5), from the first frame and after the source's own values are edited.
    const auto render = [](bool cued, float sourceVolume, float sourcePitch, float editedVolume, float editedPitch, std::vector<float>& first,
                           std::vector<float>& second) {
        AudioEngine engine(headlessOptions());
        CHECK(engine.AddClip("generated:a", sawClip(48000)) != nullptr);
        entt::registry registry;
        AudioSystem::Attach(registry, engine);
        SoundCueLibrary::For(registry).Insert("loud.cue", R"({"Clips": ["generated:a"], "Volume": 0.5, "Pitch": 1.5})");
        const entt::entity entity = addCueSource(registry, cued ? "loud.cue" : "", true, "generated:a");
        AudioSourceComponent& source = registry.get<AudioSourceComponent>(entity);
        source.volume = sourceVolume;
        source.pitch = sourcePitch;
        AudioSystem::Update(registry, engine, 0.016f);
        first.assign(2 * 64, 0.0f);
        engine.PumpHeadless(64, first.data());
        source.volume = editedVolume;
        source.pitch = editedPitch;
        AudioSystem::Update(registry, engine, 0.016f);
        engine.PumpHeadless(600);   // the ramp to the new values is 128 frames
        second.assign(2 * 64, 0.0f);
        engine.PumpHeadless(64, second.data());
        AudioSystem::Detach(registry);
    };
    std::vector<float> cuedFirst, cuedSecond, plainFirst, plainSecond, wrongFirst, wrongSecond;
    render(true, 0.5f, 1.0f, 1.0f, 0.5f, cuedFirst, cuedSecond);
    render(false, 0.25f, 1.5f, 0.5f, 0.75f, plainFirst, plainSecond);
    CHECK_MSG(cuedFirst == plainFirst, "the first frames: the cue's 0.5 and 1.5 are in the voice's first volume and pitch");
    CHECK_MSG(cuedSecond == plainSecond, "and after the source's own values are edited, the multipliers are still in");
    render(false, 0.5f, 1.0f, 1.0f, 0.5f, wrongFirst, wrongSecond);
    CHECK_MSG(cuedFirst != wrongFirst && cuedSecond != wrongSecond, "against the same source with no cue, which is heard differently");
    // The edit is heard at all: the same cue source left as it started sounds another second window (a frame that never told the voice its
    // parameters would leave the two the same, and the comparison with the plain source above would still hold).
    std::vector<float> leftFirst, leftSecond;
    render(true, 0.5f, 1.0f, 0.5f, 1.0f, leftFirst, leftSecond);
    CHECK_MSG(leftFirst == cuedFirst && leftSecond != cuedSecond, "an edit made while it sounds reaches the voice");
    float peak = 0.0f;
    for (const float sample : cuedFirst) peak = std::max(peak, std::abs(sample));
    CHECK_MSG(peak > 0.0f, "(and it is heard at all)");
}

void testACueSourceNeverTouchesTheHashTheLedgerOrASimulationStream() {
    AudioEngine engine(headlessOptions());
    CHECK(engine.AddClip("generated:a", sawClip(4800)) != nullptr);
    entt::registry registry;
    AudioSystem::Attach(registry, engine);
    SoundCueLibrary::For(registry).Insert("a.cue", R"({"Mode": "Shuffle", "Clips": ["generated:a", "generated:a"], "Volume": [0.5, 1], "Pitch": [0.9, 1.1]})");
    for (int i = 0; i < 6; ++i) {
        const entt::entity entity = addCueSource(registry, "a.cue", i % 2 == 0);
        registry.emplace<TagComponent>(entity, "Source" + std::to_string(i));
    }
    const uint64_t before = StateHash::Compute(registry);
    CHECK(RandomService::Find(registry) == nullptr);
    for (int i = 0; i < 20; ++i) AudioSystem::Update(registry, engine, 0.016f);
    size_t voices = 0;
    for (const auto entity : registry.view<AudioSourceComponent>()) voices += registry.get<AudioSourceComponent>(entity).voice != AudioEngine::kInvalidVoice ? 1 : 0;
    CHECK_MSG(voices >= 3, "(the sources are sounding)");
    CHECK_MSG(StateHash::Compute(registry) == before, "twenty frames of cue sounds leave the state hash where it was");
    CHECK_MSG(RandomService::Find(registry) == nullptr, "no simulation stream was made, so none was advanced");
    CHECK_MSG(registry.ctx().find<AudioLedger>() == nullptr, "and no ledger was made: a cue is not something the simulation asked for");
    AudioSystem::Detach(registry);

    // A registry with plain sources only never makes a cue library or a history.
    entt::registry plain;
    AudioSystem::Attach(plain, engine);
    addCueSource(plain, "", true, "generated:a");
    AudioSystem::Update(plain, engine, 0.016f);
    CHECK_MSG(SoundCueLibrary::Find(plain) == nullptr && SoundCueHistories::Find(plain) == nullptr, "and a registry of plain sources makes neither");
    AudioSystem::Detach(plain);
}

void testAnEditedCueFileIsHeardAfterReloadClipAndARetryReadsAFileThatAppeared() {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "supersonic_s27_cue_reload";
    fs::remove_all(dir);
    fs::create_directories(dir);
    const std::string cuePath = (dir / "live.cue").string();

    AudioEngine engine(headlessOptions());
    CHECK(engine.AddClip("generated:a", sawClip(48000)) != nullptr);
    CHECK(engine.AddClip("generated:b", sawClip(48000)) != nullptr);
    entt::registry registry;
    AudioSystem::Attach(registry, engine);
    const entt::entity entity = addCueSource(registry, cuePath, true);
    AudioSourceComponent& source = registry.get<AudioSourceComponent>(entity);

    // The file is not there yet.
    AudioSystem::Update(registry, engine, 0.016f);
    CHECK_MSG(source.failedToLoad && source.voice == AudioEngine::kInvalidVoice, "a cue file that is not there fails the source");
    std::ofstream(cuePath) << R"({"Clips": ["generated:a"]})" << std::flush;
    AudioSystem::Update(registry, engine, 0.016f);
    CHECK_MSG(source.failedToLoad, "and the failure is remembered, not retried every frame");
    CHECK_EQ(AudioSystem::ReloadClip(registry, engine, cuePath), size_t{0});
    CHECK_MSG(!source.failedToLoad, "the watcher's reload of the cue's path lets it try again");
    AudioSystem::Update(registry, engine, 0.016f);
    CHECK_MSG(pathOfVoice(engine, source) == "generated:a", "and it sounds the cue that has appeared");

    // An edit: the old sound stops (one voice interrupted) and the new cue is chosen from.
    std::ofstream(cuePath) << R"({"Clips": ["generated:b"]})" << std::flush;
    const AudioEngine::VoiceId chosenBefore = source.voice;
    CHECK(chosenBefore != AudioEngine::kInvalidVoice && engine.IsVoicePlaying(chosenBefore));
    CHECK_EQ(AudioSystem::ReloadClip(registry, engine, cuePath), size_t{1});
    CHECK_MSG(source.voice == AudioEngine::kInvalidVoice, "an edited cue stops the sound it chose");
    CHECK_MSG(!engine.IsVoicePlaying(chosenBefore), "and the voice is not left sounding with nobody to stop it");
    AudioSystem::Update(registry, engine, 0.016f);
    CHECK_MSG(pathOfVoice(engine, source) == "generated:b", "and the next start is from the edited file");

    // A reload of a clip the cue named is the clip's own: the voice reading it stops, and the source starts it again.
    CHECK_EQ(AudioSystem::ReloadClip(registry, engine, "generated:b"), size_t{1});
    CHECK_MSG(source.voice == AudioEngine::kInvalidVoice, "the voice that was reading the clip is stopped");
    CHECK(engine.AddClip("generated:b", sawClip(48000)) != nullptr);   // the file, back (a clip made in memory does not survive its unload)
    AudioSystem::Update(registry, engine, 0.016f);
    CHECK_MSG(pathOfVoice(engine, source) == "generated:b", "a cue source whose clip was reloaded starts it again");

    // A cue whose clip would not load is a failed source until that clip is reloaded: the clip is what ReloadClip is told about.
    std::ofstream(cuePath) << R"({"Clips": ["generated:late"]})" << std::flush;
    CHECK_EQ(AudioSystem::ReloadClip(registry, engine, cuePath), size_t{1});
    AudioSystem::Update(registry, engine, 0.016f);
    CHECK_MSG(source.failedToLoad && source.voice == AudioEngine::kInvalidVoice, "a clip that is not there fails the cue source");
    CHECK_EQ(AudioSystem::ReloadClip(registry, engine, "generated:late"), size_t{0});
    CHECK_MSG(!source.failedToLoad, "and the reload of that clip's path lets it try again");
    CHECK(engine.AddClip("generated:late", sawClip(48000)) != nullptr);
    AudioSystem::Update(registry, engine, 0.016f);
    CHECK_MSG(pathOfVoice(engine, source) == "generated:late", "which it then sounds");
    AudioSystem::Detach(registry);
    fs::remove_all(dir);
}

void testARenamedCueFileIsFollowedByTheSourcesThatNameIt() {
    entt::registry registry;
    const entt::entity cued = addCueSource(registry, "assets/audio/step.cue", true);
    const entt::entity other = addCueSource(registry, "assets/audio/other.cue", true);
    const entt::entity plain = addCueSource(registry, "", true, "assets/audio/step.cue");
    AssetDatabase::Move move;
    move.from = "assets/audio/step.cue";
    move.to = "assets/audio/footstep.cue";
    const RepointResult result = RepointAssets(registry, nullptr, {move});
    CHECK_MSG(registry.get<AudioSourceComponent>(cued).cue == "assets/audio/footstep.cue", "the cue a source names follows the file");
    CHECK_MSG(registry.get<AudioSourceComponent>(other).cue == "assets/audio/other.cue", "another cue does not");
    CHECK_MSG(registry.get<AudioSourceComponent>(plain).soundFile == "assets/audio/footstep.cue" && registry.get<AudioSourceComponent>(plain).cue.empty(),
              "and a clip field that happened to hold the same text follows it as it always did");
    CHECK_EQ(result.componentFields, size_t{2});
}


// ---- S27 step 3: Effects::Play and Stop, and the queued form -------------------------------------------------------------------------

// A prefab file in the working directory, removed with the object.
struct TempFile {
    std::string path;
    explicit TempFile(std::string name) : path(std::move(name)) { std::remove(path.c_str()); }
    ~TempFile() { std::remove(path.c_str()); }
};

enum class RootScript { None, TimedDestroy, Other };

// An effect prefab: a root with an emitter and a child with another (different alphas, rates, capacities and bursts, so a mix-up of the two shows), the root
// carrying no script, the lifetime script with an authored two seconds, or another script.
void writeSparkPrefab(const std::string& path, RootScript script, bool emitters = true, bool authoredLifetime = true) {
    entt::registry source;
    const entt::entity root = source.create();
    source.emplace<TagComponent>(root, "Spark");
    source.emplace<TransformComponent>(root);
    const entt::entity child = source.create();
    source.emplace<TagComponent>(child, "Smoke");
    source.emplace<TransformComponent>(child);
    source.emplace<HierarchyComponent>(child, root);
    if (emitters) {
        auto& a = source.emplace<ParticleEmitterComponent>(root);
        a.maxParticles = 100;
        a.emitRate = 20.0f;
        a.particleLifetime = 1.5f;
        a.startColor = glm::vec4(1.0f, 0.5f, 0.25f, 0.8f);
        a.endColor = glm::vec4(1.0f, 0.0f, 0.0f, 0.5f);
        a.bursts = {EmitterBurst{0.0f, 10, 1, 0.1f}, EmitterBurst{0.5f, 3, 1, 0.1f}};
        auto& b = source.emplace<ParticleEmitterComponent>(child);
        b.maxParticles = 40;
        b.emitRate = 5.0f;
        b.particleLifetime = 2.5f;
        b.startColor = glm::vec4(0.5f, 0.5f, 0.5f, 0.5f);
        b.endColor = glm::vec4(0.25f, 0.25f, 0.25f, 0.0f);
        b.bursts = {EmitterBurst{0.0f, 1, 1, 0.1f}};
    }
    if (script != RootScript::None) {
        auto& component = source.emplace<ScriptComponent>(root);
        component.scriptName = script == RootScript::TimedDestroy ? Effects::kTimedDestroyScript : "RotatorScript";
        component.isEnabled = true;
        if (script == RootScript::TimedDestroy && authoredLifetime) component.parameters.emplace_back(Effects::kLifetimeParameter, 10.0f);
    }
    CHECK(PrefabSerializer::SavePrefab(source, root, path).ok);
}

// The root and the child of a freshly played Spark, found by tag.
struct Spark {
    entt::entity root{entt::null};
    entt::entity child{entt::null};
};
Spark findSpark(entt::registry& registry) {
    Spark spark;
    for (const auto entity : registry.view<TagComponent>()) {
        const std::string& tag = registry.get<TagComponent>(entity).tag;
        if (tag == "Spark") spark.root = entity;
        if (tag == "Smoke") spark.child = entity;
    }
    return spark;
}

void testScaleCountRoundsHalfUpHasAFloorOfOneAndReadsNonsenseAsNoScale() {
    CHECK_EQ(Effects::ScaleCount(10, 0.5f), 5u);
    CHECK_EQ(Effects::ScaleCount(3, 0.5f), 2u);          // 1.5 rounds up
    CHECK_EQ(Effects::ScaleCount(1, 0.1f), 1u);          // never to 0 from above 0
    CHECK_EQ(Effects::ScaleCount(2, 0.25f), 1u);         // 0.5 + 0.5 = 1
    CHECK_EQ(Effects::ScaleCount(5, 0.25f), 1u);         // 1.25 + 0.5 = 1.75
    CHECK_EQ(Effects::ScaleCount(6, 0.25f), 2u);         // 1.5 + 0.5 = 2
    CHECK_EQ(Effects::ScaleCount(0, 5.0f), 0u);          // nothing stays nothing
    CHECK_EQ(Effects::ScaleCount(100, 1.0f), 100u);
    CHECK_EQ(Effects::ScaleCount(100, 2.5f), 250u);
    CHECK_EQ(Effects::ScaleCount(7, std::numeric_limits<float>::quiet_NaN()), 7u);
    CHECK_EQ(Effects::ScaleCount(7, 0.0f), 7u);
    CHECK_EQ(Effects::ScaleCount(7, -2.0f), 7u);
    CHECK_EQ(Effects::ScaleCount(7, std::numeric_limits<float>::infinity()), 7u);
    CHECK_EQ(Effects::ScaleCount(1u << 19, 4.0f), Effects::kMaxScaledCount);
    CHECK_EQ(Effects::ScaleCount(3, 1.0e9f), Effects::kMaxScaledCount);
    CHECK_EQ(Effects::ScaleCount(4000000000u, 1.0f), Effects::kMaxScaledCount);
    CHECK_MSG(Effects::kMaxScaledCount == ParticleSystem::kMaxParticlesPerEmitter, "the cap is the particle system's own");
}

void testStopTicksIsTheCeilingOfTheLongestParticleLifetimeInTicks() {
    const float step = 1.0f / 60.0f;
    CHECK_EQ(Effects::StopTicks(1.5f, step), 90u);
    CHECK_EQ(Effects::StopTicks(0.5f, step), 30u);
    CHECK_EQ(Effects::StopTicks(2.5f, step), 150u);
    CHECK_EQ(Effects::StopTicks(1.51f, step), 91u);      // the particle needs a tick of its own past the whole ones
    CHECK_EQ(Effects::StopTicks(1.0f, 0.02f), 50u);      // 1 / float(0.02) is 50.0000011: a whole number of ticks is read as it is
    CHECK_EQ(Effects::StopTicks(0.0001f, step), 1u);     // at least one
    CHECK_EQ(Effects::StopTicks(1.0e-6f, step), 1u);     // a tick and a hair under: the ceiling of a quotient below the hair is 0, and the floor of one is applied
    for (const float bad : {0.0f, -1.0f, std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()}) {
        CHECK_EQ(Effects::StopTicks(bad, step), 1u);
    }
    for (const float bad : {0.0f, -1.0f, std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()}) {
        CHECK_EQ(Effects::StopTicks(1.5f, bad), 1u);
    }
    CHECK_EQ(Effects::StopTicks(1.0e30f, step), Effects::kMaxLifetimeTicks);
}

void testPlayMakesTheEffectWhereItIsAskedAsAuthoredAndWithTheIdItWasGiven() {
    TempFile file("test_feedback_spark.prefab");
    writeSparkPrefab(file.path, RootScript::None);
    World world;
    const size_t before = world.entityCount();
    const EntityIds::Id reserved = EntityIds::Reserve(world.registry);
    CHECK(reserved != EntityIds::kNone);
    std::string message;
    const entt::entity root = Effects::Play(world.registry, file.path, glm::vec3(1.0f, 2.0f, 3.0f), nullptr, reserved, &message);
    CHECK_MSG(root != entt::null && world.registry.valid(root), "the effect is made: " + message);
    if (root == entt::null) return;
    CHECK_MSG(world.entityCount() == before + 2, "a root and a child");
    CHECK_MSG(world.registry.get<TransformComponent>(root).position == glm::vec3(1.0f, 2.0f, 3.0f), "the root is where it was asked");
    CHECK_MSG(EntityIds::Of(world.registry, root) == reserved, "and has the id it was reserved");
    const Spark spark = findSpark(world.registry);
    CHECK_MSG(spark.root == root && spark.child != entt::null, "the root is the one returned and the child came with it");
    const auto& rootEmitter = world.registry.get<ParticleEmitterComponent>(root);
    CHECK_MSG(rootEmitter.maxParticles == 100 && rootEmitter.emitRate == 20.0f && rootEmitter.startColor == glm::vec4(1.0f, 0.5f, 0.25f, 0.8f) &&
                  rootEmitter.bursts.size() == 2 && rootEmitter.bursts[0].count == 10 && rootEmitter.bursts[1].count == 3,
              "with no parameters the emitters are as authored");
    CHECK_MSG(!world.registry.all_of<ScriptComponent>(root), "and no script is added to a root that had none");

    // A parameter record that sets no flag changes nothing either.
    Effects::Parameters nothing;
    nothing.colour = glm::vec4(0.0f);
    nothing.countScale = 9.0f;
    nothing.lifetime = 0.01f;
    const entt::entity second = Effects::Play(world.registry, file.path, glm::vec3(0.0f), &nothing);
    CHECK_MSG(second != entt::null && world.registry.get<ParticleEmitterComponent>(second).maxParticles == 100 && !world.registry.all_of<ScriptComponent>(second),
              "a record with no flag set is no parameters");

    // A prefab that is not there: nothing made, nothing changed, and the reason given.
    const size_t now = world.entityCount();
    message.clear();
    CHECK(Effects::Play(world.registry, "tests/no/such/effect.prefab", glm::vec3(0.0f), nullptr, EntityIds::kNone, &message) == entt::null);
    CHECK_MSG(!message.empty() && world.entityCount() == now, "a prefab that is not there is nothing, with a reason: " + message);
}

void testColourTintsEveryEmitterAndScalesItsAlphas() {
    TempFile file("test_feedback_spark_colour.prefab");
    writeSparkPrefab(file.path, RootScript::None);
    World world;
    Effects::Parameters tint;
    tint.flags = Effects::kApplyColour;
    tint.colour = glm::vec4(0.25f, 0.5f, 0.75f, 0.5f);
    const entt::entity root = Effects::Play(world.registry, file.path, glm::vec3(0.0f), &tint);
    CHECK(root != entt::null);
    if (root == entt::null) return;
    const Spark spark = findSpark(world.registry);
    if (spark.root == entt::null || spark.child == entt::null) return;
    const auto& a = world.registry.get<ParticleEmitterComponent>(spark.root);
    const auto& b = world.registry.get<ParticleEmitterComponent>(spark.child);
    CHECK_MSG(a.startColor == glm::vec4(0.25f, 0.5f, 0.75f, 0.4f) && a.endColor == glm::vec4(0.25f, 0.5f, 0.75f, 0.25f),
              "the root's emitter: the tint's rgb at both ends, each alpha halved (0.8 and 0.5)");
    CHECK_MSG(b.startColor == glm::vec4(0.25f, 0.5f, 0.75f, 0.25f) && b.endColor == glm::vec4(0.25f, 0.5f, 0.75f, 0.0f),
              "the child's emitter too, from its own alphas (0.5 and 0)");
    CHECK_MSG(a.maxParticles == 100 && a.emitRate == 20.0f && b.maxParticles == 40, "and nothing else of them moved");

    // A tint that is not a number is left out, and the rest of the record is still applied.
    Effects::Parameters mixed;
    mixed.flags = Effects::kApplyColour | Effects::kApplyCountScale;
    mixed.colour = glm::vec4(std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f, 1.0f);
    mixed.countScale = 0.5f;
    const entt::entity again = Effects::Play(world.registry, file.path, glm::vec3(0.0f), &mixed);
    CHECK(again != entt::null);
    if (again == entt::null) return;
    const auto& c = world.registry.get<ParticleEmitterComponent>(again);
    CHECK_MSG(c.startColor == glm::vec4(1.0f, 0.5f, 0.25f, 0.8f), "a NaN tint changes no colour");
    CHECK_MSG(c.maxParticles == 50, "and the count scale of the same record still applies");
}

void testCountScaleScalesCapacityRateAndEveryBurst() {
    TempFile file("test_feedback_spark_count.prefab");
    writeSparkPrefab(file.path, RootScript::None);
    World world;
    Effects::Parameters scale;
    scale.flags = Effects::kApplyCountScale;
    scale.countScale = 0.5f;
    CHECK(Effects::Play(world.registry, file.path, glm::vec3(0.0f), &scale) != entt::null);
    const Spark spark = findSpark(world.registry);
    if (spark.root == entt::null || spark.child == entt::null) return;
    const auto& a = world.registry.get<ParticleEmitterComponent>(spark.root);
    const auto& b = world.registry.get<ParticleEmitterComponent>(spark.child);
    CHECK_MSG(a.maxParticles == 50 && a.emitRate == 10.0f, "the capacity and the rate of the root's emitter are halved");
    CHECK_MSG(a.bursts.size() == 2 && a.bursts[0].count == 5 && a.bursts[1].count == 2, "and its bursts: 10 to 5, and 3 to 2 (a half rounds up)");
    CHECK_MSG(a.bursts[0].time == 0.0f && a.bursts[1].time == 0.5f && a.bursts[1].interval == 0.1f, "with their times unchanged");
    CHECK_MSG(b.maxParticles == 20 && b.emitRate == 2.5f && b.bursts.size() == 1 && b.bursts[0].count == 1, "the child's emitter too, its burst of one staying one");
    CHECK_MSG(a.startColor == glm::vec4(1.0f, 0.5f, 0.25f, 0.8f), "the colours are not touched by a count");

    // Bigger: the capacity is held to what the particle system allows.
    Effects::Parameters huge;
    huge.flags = Effects::kApplyCountScale;
    huge.countScale = 1.0e9f;
    CHECK(Effects::Play(world.registry, file.path, glm::vec3(0.0f), &huge) != entt::null);
    bool capped = false;
    for (const auto entity : world.registry.view<ParticleEmitterComponent>()) {
        capped |= world.registry.get<ParticleEmitterComponent>(entity).maxParticles == ParticleSystem::kMaxParticlesPerEmitter;
    }
    CHECK_MSG(capped, "a scale far past the cap holds the capacity at the cap");
}

void testALifetimeGivesTheRootTheLifetimeScriptAndEndsItOnTheNthTick() {
    TempFile none("test_feedback_spark_none.prefab"), timed("test_feedback_spark_timed.prefab"), other("test_feedback_spark_other.prefab");
    writeSparkPrefab(none.path, RootScript::None);
    writeSparkPrefab(timed.path, RootScript::TimedDestroy);
    writeSparkPrefab(other.path, RootScript::Other);
    World world;
    Effects::Parameters life;
    life.flags = Effects::kApplyLifetime;
    life.lifetime = 0.25f;   // fifteen ticks of 1/60

    const entt::entity bare = Effects::Play(world.registry, none.path, glm::vec3(0.0f), &life);
    CHECK(bare != entt::null);
    if (bare == entt::null) return;
    const auto* script = world.registry.try_get<ScriptComponent>(bare);
    CHECK_MSG(script && script->scriptName == Effects::kTimedDestroyScript && script->isEnabled, "a root with no script is given the lifetime script");
    CHECK_MSG(script && script->parameters.size() == 1 && script->parameters[0].first == Effects::kLifetimeParameter && script->parameters[0].second == 0.25f, "with the Lifetime asked for");
    CHECK_EQ(goneOnTick(world, bare, kStep, 60), 15);

    // A root that already has the lifetime script has its Lifetime replaced, not a second one added.
    const entt::entity authored = Effects::Play(world.registry, timed.path, glm::vec3(0.0f), &life);
    CHECK(authored != entt::null);
    if (authored == entt::null) return;
    const auto& replaced = world.registry.get<ScriptComponent>(authored);
    CHECK_MSG(replaced.parameters.size() == 1 && replaced.parameters[0].second == 0.25f, "an authored Lifetime of ten seconds is replaced by the quarter second");
    CHECK_EQ(goneOnTick(world, authored, kStep, 60), 15);

    // A root with a script of its own keeps it, and is not given the lifetime script; the other parameters of the record still apply.
    Effects::Parameters both = life;
    both.flags |= Effects::kApplyCountScale;
    both.countScale = 0.5f;
    const entt::entity owned = Effects::Play(world.registry, other.path, glm::vec3(0.0f), &both);
    CHECK(owned != entt::null);
    if (owned == entt::null) return;
    const auto& kept = world.registry.get<ScriptComponent>(owned);
    CHECK_MSG(kept.scriptName == "RotatorScript" && kept.parameters.empty(), "a root with another script keeps it and gains no Lifetime");
    CHECK_MSG(world.registry.get<ParticleEmitterComponent>(owned).maxParticles == 50, "and the count scale of the same record applied");

    // A lifetime that is not a number is one tick, as LifetimeTicks reads it: the effect never lingers by accident.
    // The number written into the script is a usable one as well: one tick's seconds, so that no NaN is left in a snapshot or a save made while the effect lives.
    for (const float bad : {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(), 0.0f, -1.0f}) {
        Effects::Parameters nonsense;
        nonsense.flags = Effects::kApplyLifetime;
        nonsense.lifetime = bad;
        const entt::entity quick = Effects::Play(world.registry, none.path, glm::vec3(0.0f), &nonsense);
        CHECK(quick != entt::null);
        if (quick == entt::null) continue;
        const auto& written = world.registry.get<ScriptComponent>(quick);
        CHECK_MSG(written.parameters.size() == 1 && written.parameters[0].second == kStep, "an unusable lifetime is written as one tick's seconds");
        CHECK_EQ(goneOnTick(world, quick, kStep, 10), 1);
    }
}

void testStopEndsAnEffectAfterItsLongestParticleLifetimeAndStopsItsEmitters() {
    TempFile timed("test_feedback_stop_timed.prefab"), none("test_feedback_stop_none.prefab"), other("test_feedback_stop_other.prefab"), bare("test_feedback_stop_bare.prefab");
    writeSparkPrefab(timed.path, RootScript::TimedDestroy);
    writeSparkPrefab(none.path, RootScript::None);
    writeSparkPrefab(other.path, RootScript::Other);
    writeSparkPrefab(bare.path, RootScript::None, false);
    World world;

    // With the lifetime script (ten seconds authored): stopped on its fifth tick it ends 150 ticks later, 2.5 seconds being the longest particle in the tree.
    const entt::entity a = Effects::Play(world.registry, timed.path, glm::vec3(0.0f));
    CHECK(a != entt::null);
    if (a == entt::null) return;
    const Spark spark = findSpark(world.registry);
    if (spark.root == entt::null || spark.child == entt::null) return;
    for (int i = 0; i < 5; ++i) world.tick();
    CHECK_MSG(Effects::Stop(world.registry, a), "a root with the lifetime script has an end of its own");
    CHECK_MSG(world.registry.get<ParticleEmitterComponent>(spark.root).playState == EmitterPlayState::Stopped &&
                  world.registry.get<ParticleEmitterComponent>(spark.child).playState == EmitterPlayState::Stopped,
              "the emitters of the whole subtree stop emitting");
    for (int i = 0; i < 149; ++i) world.tick();
    CHECK_MSG(world.registry.valid(a), "alive until its particles have had their 2.5 seconds");
    world.tick();
    CHECK_MSG(!world.registry.valid(a), "and gone on the 150th tick after the stop");

    // A second stop later never lengthens what the first set.
    World second;
    const entt::entity b = Effects::Play(second.registry, none.path, glm::vec3(0.0f));
    CHECK(b != entt::null);
    if (b == entt::null) return;
    CHECK_MSG(!second.registry.all_of<ScriptComponent>(b), "(premise: this one has no script)");
    for (int i = 0; i < 5; ++i) second.tick();
    CHECK(Effects::Stop(second.registry, b));
    CHECK_MSG(second.registry.all_of<ScriptComponent>(b) && second.registry.get<ScriptComponent>(b).scriptName == Effects::kTimedDestroyScript,
              "a root with no script is given the lifetime script to end it");
    for (int i = 0; i < 15; ++i) second.tick();
    CHECK(Effects::Stop(second.registry, b));
    for (int i = 0; i < 134; ++i) second.tick();
    CHECK_MSG(second.registry.valid(b), "alive on the 149th tick after the first stop");
    second.tick();
    CHECK_MSG(!second.registry.valid(b), "gone on the 150th: the second stop did not move it");

    // A lifetime that is sooner than the stop's end is kept: a stop ends an effect earlier than its lifetime says and never later.
    World early;
    Effects::Parameters brief;
    brief.flags = Effects::kApplyLifetime;
    brief.lifetime = 0.5f;   // thirty ticks, against the 150 the stop would give
    const entt::entity e = Effects::Play(early.registry, none.path, glm::vec3(0.0f), &brief);
    CHECK(e != entt::null);
    if (e == entt::null) return;
    for (int i = 0; i < 5; ++i) early.tick();
    CHECK(Effects::Stop(early.registry, e));
    CHECK_EQ(goneOnTick(early, e, kStep, 400), 25);

    // An effect with no emitters ends on the next tick.
    World third;
    const entt::entity c = Effects::Play(third.registry, bare.path, glm::vec3(0.0f));
    CHECK(c != entt::null);
    if (c == entt::null) return;
    CHECK(Effects::Stop(third.registry, c));
    third.tick();
    CHECK_MSG(!third.registry.valid(c), "an effect with no particles has none to wait for: one tick");

    // A root with a script of its own: its emitters stop, the script is left to end it, and the answer says it was not ended here.
    World fourth;
    const entt::entity d = Effects::Play(fourth.registry, other.path, glm::vec3(0.0f));
    CHECK(d != entt::null);
    if (d == entt::null) return;
    CHECK_MSG(!Effects::Stop(fourth.registry, d), "a root with another script is not ended by Stop");
    CHECK_MSG(fourth.registry.get<ParticleEmitterComponent>(d).playState == EmitterPlayState::Stopped, "but its emitters are stopped");
    CHECK_MSG(fourth.registry.get<ScriptComponent>(d).scriptName == "RotatorScript", "and its script is untouched");
    for (int i = 0; i < 400; ++i) fourth.tick();
    CHECK_MSG(fourth.registry.valid(d), "so it is still there");

    // An entity that is gone.
    const entt::entity gone = fourth.registry.create();
    fourth.registry.destroy(gone);
    CHECK(!Effects::Stop(fourth.registry, gone));
    CHECK(!Effects::Stop(fourth.registry, entt::null));
}

// A clock whose step is not a positive number is a world the driver runs at kDefaultGameTick (SimulationDriver::Simulate hands the pacer, the scripts and the recording that
// instead), so a lifetime or a stop read in the clock's own step would count seconds in a unit the world does not tick in: Stop would end the effect after ONE tick, and a root
// with no script would be given a Lifetime of zero seconds. Both read the step the driver does.
void testAClockWithNoUsableStepIsReadAsTheDefaultTickByPlayAndStop() {
    TempFile timed("test_feedback_degenerate_timed.prefab"), none("test_feedback_degenerate_none.prefab");
    writeSparkPrefab(timed.path, RootScript::TimedDestroy);
    writeSparkPrefab(none.path, RootScript::None);
    const float nan = std::numeric_limits<float>::quiet_NaN();
    for (const float badStep : {0.0f, -1.0f, nan}) {
        const std::string which = " (a clock step of " + std::to_string(badStep) + ")";
        // With the lifetime script: stopped on its fifth tick it ends 150 ticks later (2.5 s, the longest particle, at the 1/60 the world ticks in), not on the next.
        {
            World world;
            world.registry.ctx().emplace<SimulationClock>().fixedDelta = badStep;
            const entt::entity root = Effects::Play(world.registry, timed.path, glm::vec3(0.0f));
            CHECK(root != entt::null);
            if (root == entt::null) return;
            for (int i = 0; i < 5; ++i) world.tick();
            CHECK(Effects::Stop(world.registry, root));
            for (int i = 0; i < 149; ++i) world.tick();
            CHECK_MSG(world.registry.valid(root), "stopped, the effect lives its particles' 2.5 seconds of ticks of 1/60" + which);
            world.tick();
            CHECK_MSG(!world.registry.valid(root), "and is gone on the 150th tick after the stop" + which);
        }
        // With no script: the one it is given must not end it before the stop does (a Lifetime of zero seconds is one tick).
        {
            World world;
            world.registry.ctx().emplace<SimulationClock>().fixedDelta = badStep;
            const entt::entity root = Effects::Play(world.registry, none.path, glm::vec3(0.0f));
            CHECK(root != entt::null);
            if (root == entt::null) return;
            CHECK(Effects::Stop(world.registry, root));
            const auto* script = world.registry.try_get<ScriptComponent>(root);
            CHECK(script != nullptr);
            if (script == nullptr) return;
            float lifetime = -1.0f;
            for (const auto& [name, value] : script->parameters) {
                if (name == Effects::kLifetimeParameter) lifetime = value;
            }
            CHECK_MSG(Effects::LifetimeTicks(lifetime, kStep) == Effects::kMaxLifetimeTicks,
                      "the script it is given has a Lifetime that is the longest there is, in ticks of 1/60 (" + std::to_string(lifetime) + " s)" + which);
            for (int i = 0; i < 149; ++i) world.tick();
            CHECK_MSG(world.registry.valid(root), "alive on the 149th tick after the stop" + which);
            world.tick();
            CHECK_MSG(!world.registry.valid(root), "gone on the 150th" + which);
        }
        // A lifetime asked for and a nonsense one: the first is its seconds, the second is one tick of the step the world ticks in.
        {
            World world;
            world.registry.ctx().emplace<SimulationClock>().fixedDelta = badStep;
            Effects::Parameters brief;
            brief.flags = Effects::kApplyLifetime;
            brief.lifetime = 0.5f;
            const entt::entity root = Effects::Play(world.registry, none.path, glm::vec3(0.0f), &brief);
            CHECK(root != entt::null);
            if (root == entt::null) return;
            CHECK_EQ(goneOnTick(world, root, kStep, 400), 30);
            World nonsense;
            nonsense.registry.ctx().emplace<SimulationClock>().fixedDelta = badStep;
            brief.lifetime = nan;
            const entt::entity other = Effects::Play(nonsense.registry, none.path, glm::vec3(0.0f), &brief);
            CHECK(other != entt::null);
            if (other == entt::null) return;
            const auto* script = nonsense.registry.try_get<ScriptComponent>(other);
            float lifetime = -1.0f;
            if (script) {
                for (const auto& [name, value] : script->parameters) {
                    if (name == Effects::kLifetimeParameter) lifetime = value;
                }
            }
            CHECK_MSG(std::fabs(lifetime - 1.0f / 60.0f) < 1.0e-7f, "an unusable lifetime is one tick of 1/60, not zero seconds" + which + " (" + std::to_string(lifetime) + ")");
        }
    }
}

// ---- the inspector's Cue field, through a headless ImGui frame ----------------------------------------------------------
//
// A frame of the real InspectorPanel over an audio source with a cue, a pointer and a keyboard fed to ImGui by hand (no window, no device). The widget is found by
// its ImGui id (the panel pushes the entity under the window's own id, and every widget's id is the label hashed under that), and the pointer is swept down the panel
// until ImGui says it hovers it, so the check does not depend on where the layout puts a row.
struct InspectorRig {
    InspectorRig() {
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(1280.0f, 4000.0f);
        io.DeltaTime = 1.0f / 60.0f;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.IniFilename = nullptr;
        io.AddFocusEvent(true);
        entity = registry.create();
        registry.emplace<TagComponent>(entity, "Source");
        registry.emplace<TransformComponent>(entity);
    }
    ~InspectorRig() { ImGui::DestroyContext(); }
    InspectorRig(const InspectorRig&) = delete;
    InspectorRig& operator=(const InspectorRig&) = delete;

    entt::registry registry;
    entt::entity entity{entt::null};
    InspectorPanel panel;
    ImGuiID hovered{0};   // what ImGui said the pointer was over at the end of the last frame's panel

    void frame() {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(700.0f, 3900.0f));
        panel.OnImGuiRender(registry, entity);
        hovered = ImGui::GetCurrentContext()->HoveredId;
        ImGui::Render();
    }
    void frames(int n) {
        for (int i = 0; i < n; ++i) frame();
    }
    // The id the panel gives a widget with this label.
    ImGuiID idOf(const char* label) const {
        const ImGuiWindow* window = ImGui::FindWindowByName("Inspector");
        const int entityKey = static_cast<int>(entt::to_integral(entity));
        const ImGuiID seed = ImHashData(&entityKey, sizeof(entityKey), window ? window->ID : 0);
        return ImHashStr(label, 0, seed);
    }
    ImGuiID active() const { return ImGui::GetCurrentContext()->ActiveId; }
    // The pointer over the widget `id`, found by sweeping it down the panel; false when no row of the panel is it.
    bool pointAt(ImGuiID id, float x = 330.0f) {
        ImGuiIO& io = ImGui::GetIO();
        for (float y = 5.0f; y < 3800.0f; y += 3.0f) {
            io.AddMousePosEvent(x, y);
            frame();
            if (hovered == id) return true;
        }
        return false;
    }
    void click() {
        ImGuiIO& io = ImGui::GetIO();
        io.AddMouseButtonEvent(0, true);
        frame();
        io.AddMouseButtonEvent(0, false);
        frame();
    }
    void key(ImGuiKey which) {
        ImGuiIO& io = ImGui::GetIO();
        io.AddKeyEvent(which, true);
        frame();
        io.AddKeyEvent(which, false);
        frame();
    }
    void type(const char* text) {
        ImGui::GetIO().AddInputCharactersUTF8(text);
        frame();
    }
};

void testTheInspectorsCueFieldIsAppliedOnEnterOrWhenLeftAndNotAtEveryKey() {
    InspectorRig rig;
    auto& audio = rig.registry.emplace<AudioSourceComponent>(rig.entity);
    audio.cue = "tests/audio/step.cue";
    audio.failedToLoad = true;   // a failed source: the first edit that APPLIES clears it, a keystroke that does not apply leaves it
    SoundCueLibrary& library = SoundCueLibrary::For(rig.registry);
    rig.frames(3);
    const ImGuiID cueId = rig.idOf("Cue");
    CHECK_MSG(rig.pointAt(cueId), "the sweep found the Cue field (the panel's ids are the window's, the entity's, then the label's)");
    if (rig.hovered != cueId) return;

    // Typing into the box: no key reaches the component, so no prefix of a path is a path the audio system could be asked for (every prefix of a cue's path would be
    // an Acquire in Play, a log line, a slot kept for the session and a path the asset watcher stats every frame).
    rig.click();
    CHECK_MSG(rig.active() == cueId, "a click makes the box the active widget");
    rig.type("x");
    rig.type("y");
    CHECK_MSG(audio.cue == "tests/audio/step.cue", "two keys typed: the component's cue is still the one it had (it is applied on Enter or when the box is left)");
    CHECK_MSG(audio.failedToLoad, "and a source that failed is not told to try again for a key");
    CHECK_MSG(rig.active() == cueId, "the box is still being edited");

    // Enter applies it, once.
    rig.key(ImGuiKey_Enter);
    CHECK_MSG(audio.cue == "tests/audio/step.cuexy", "Enter applies what was typed (it was typed at the end of the text the click ended in)");
    CHECK_MSG(!audio.failedToLoad, "and a changed cue is a chance to load again");

    // Leaving the box applies it too: a click on empty space outside the panel.
    audio.failedToLoad = true;
    CHECK_MSG(rig.pointAt(cueId), "the box again");
    rig.click();
    CHECK_MSG(rig.active() == cueId, "(active again)");
    rig.type("z");
    CHECK_MSG(audio.cue == "tests/audio/step.cuexy", "a third key: still not applied");
    ImGuiIO& io = ImGui::GetIO();
    io.AddMousePosEvent(1250.0f, 3990.0f);
    rig.frame();
    io.AddMouseButtonEvent(0, true);
    rig.frame();
    io.AddMouseButtonEvent(0, false);
    rig.frames(2);
    CHECK_MSG(audio.cue == "tests/audio/step.cuexyz" && !audio.failedToLoad, "leaving the box with a click elsewhere applies it");

    // Escape gives the edit up: the component keeps what it had.
    CHECK_MSG(rig.pointAt(cueId), "the box a third time");
    rig.click();
    rig.type("q");
    rig.key(ImGuiKey_Escape);
    rig.frames(2);
    CHECK_MSG(audio.cue == "tests/audio/step.cuexyz", "Escape drops what was typed and keeps the cue");

    // And nothing was asked of the library for any of the prefixes: the box never put a half-typed path where the audio system or the watcher reads it.
    CHECK_MSG(library.Count() == 0u, "no half-typed path reached the cue library");

    // A path longer than a fixed buffer would hold is shown and edited whole: the box grows with the text, and editing it cuts nothing.
    const std::string longPath = std::string(700, 'a') + ".cue";
    audio.cue = longPath;
    rig.frames(2);
    CHECK_MSG(rig.pointAt(cueId), "the box with a long path");
    rig.click();
    rig.key(ImGuiKey_End);
    rig.type("x");
    rig.key(ImGuiKey_Enter);
    CHECK_MSG(audio.cue == longPath + "x", "a 704-byte path keeps every byte of it when a letter is added at its end (" + std::to_string(audio.cue.size()) + " bytes)");

    // Enter in a box nothing was typed in is no edit: the cue is what it was and a failed source stays failed (trying again is the Retry Load button's, and an edit's).
    audio.cue = "tests/audio/step.cue";
    audio.failedToLoad = true;
    rig.frames(2);
    CHECK_MSG(rig.pointAt(cueId), "the box once more, with its short path");
    rig.click();
    rig.key(ImGuiKey_Enter);
    rig.frames(2);
    CHECK_MSG(audio.cue == "tests/audio/step.cue" && audio.failedToLoad, "Enter with nothing typed changes nothing and does not clear a failure");
}

void testTheInspectorsRetryLoadClearsTheFailureAndMakesTheCueBeReadAgain() {
    InspectorRig rig;
    auto& audio = rig.registry.emplace<AudioSourceComponent>(rig.entity);
    audio.cue = "tests/audio/retry.cue";
    SoundCueLibrary& library = SoundCueLibrary::For(rig.registry);
    // The failure the library remembers (a path it could not read is not read again until something forgets it).
    CHECK(library.Acquire(audio.cue) == nullptr);
    CHECK_MSG(library.Count() == 1u, "(premise: the failure is kept)");
    audio.failedToLoad = true;
    rig.frames(3);
    const ImGuiID retryId = rig.idOf("Retry Load");
    CHECK_MSG(rig.pointAt(retryId, 30.0f), "a failed source offers Retry Load");
    if (rig.hovered != retryId) return;
    rig.click();
    CHECK_MSG(!audio.failedToLoad, "Retry Load clears the failure");
    CHECK_MSG(library.Count() == 0u, "and makes the library forget the cue it remembered as missing, so the next start reads the file again");

    // A source with no cue that failed on its CLIP: Retry only clears the flag, and touches no library.
    audio.cue.clear();
    audio.failedToLoad = true;
    SoundCueLibrary::For(rig.registry).Insert("tests/audio/other.cue", R"({"Clips": ["generated:a"]})");
    rig.frames(2);
    CHECK_MSG(rig.pointAt(retryId, 30.0f), "a clip that failed offers it too");
    rig.click();
    CHECK_MSG(!audio.failedToLoad && SoundCueLibrary::For(rig.registry).Count() == 1u, "Retry on a clip clears the flag and leaves the cue library alone");
}

// A HUD Text, a HUD Button and a HUD Text Field on one entity each have a Text Key box, argument boxes and buttons of the same labels (HU4). Sharing an ImGui id, a
// click into one box writes its text over another component's, and a button answers for the first one only. Nothing here knows the panel's ids: the panel is swept and
// ImGui's own count of items with the hovered id says whether two share one, and every text box is entered and left without typing.
void testTheHudComponentsOfOneEntityShareNoWidgetIdAndLeavingABoxChangesNothing() {
    InspectorRig rig;
    rig.registry.emplace<UITextComponent>(rig.entity);
    rig.registry.emplace<UIButtonComponent>(rig.entity);
    rig.registry.emplace<UITextFieldComponent>(rig.entity);
    auto& label = rig.registry.get<UITextComponent>(rig.entity);
    auto& button = rig.registry.get<UIButtonComponent>(rig.entity);
    auto& field = rig.registry.get<UITextFieldComponent>(rig.entity);
    label.textKey = "label.key";
    label.args = {{"who", "label"}};
    button.textKey = "button.key.longer";
    button.args = {{"whom", "the button"}};
    field.textKey = "f";
    field.args = {{"n", "field"}};
    const auto held = [&] {
        std::string out;
        for (const auto* part : {&label.textKey, &button.textKey, &field.textKey}) out += *part + "|";
        for (const auto* args : {&label.args, &button.args, &field.args}) {
            for (const TextArg& arg : *args) out += arg.name + "=" + arg.value + ";";
            out += "|";
        }
        return out;
    };
    rig.frames(3);

    ImGuiIO& io = ImGui::GetIO();
    std::vector<ImVec2> boxes;   // one point in each text box of the panel
    std::string shared;          // the rows on which two widgets had one id
    for (const float x : {60.0f, 330.0f, 637.0f}) {
        ImGuiID previous = 0;
        for (float y = 5.0f; y < 3800.0f; y += 3.0f) {
            io.AddMousePosEvent(x, y);
            rig.frames(2);
            const ImGuiID id = ImGui::GetCurrentContext()->HoveredId;
            if (id != 0 && ImGui::GetCurrentContext()->HoveredIdPreviousFrameItemCount > 1) {
                shared += " (" + std::to_string(static_cast<int>(x)) + "," + std::to_string(static_cast<int>(y)) + ")";
            }
            if (id != 0 && id != previous && ImGui::GetMouseCursor() == ImGuiMouseCursor_TextInput) boxes.emplace_back(x, y);
            previous = id;
        }
    }
    CHECK_MSG(shared.empty(), "no two widgets of the panel share an ImGui id; shared at (x,y):" + shared);
    CHECK_MSG(boxes.size() >= 12u, "(premise: the sweep found the text boxes, " + std::to_string(boxes.size()) + ")");

    const std::string before = held();
    for (const ImVec2& box : boxes) {
        io.AddMousePosEvent(box.x, box.y);
        rig.frames(2);
        rig.click();
        io.AddMousePosEvent(1250.0f, 3990.0f);
        rig.frame();
        rig.click();
        rig.frames(2);
        const std::string now = held();
        if (now != before) {
            CHECK_MSG(false, "entering the box at (" + std::to_string(static_cast<int>(box.x)) + "," + std::to_string(static_cast<int>(box.y)) +
                                 ") and leaving it changed " + before + " into " + now);
            return;
        }
    }
    CHECK_MSG(held() == before, "entering and leaving every text box changed nothing");
}

// ---- an effect's lifetime through the real driver, at several frame cadences ---------------------------------------------
//
// Everything above runs ScriptEngine::Update by hand. This is the tick as the driver runs it (SimulationHost: the same SimulationDriver::RunFrame the app's frame is
// held to), with a layer that makes one effect entity whose TimedDestroyScript has a one-second Lifetime and records, in every tick's `layers` step, the state hash and
// whether the effect is still there. The claim held: the tick the effect ends on, and the hash of every tick, are functions of the TICK, and not of how many ticks a frame
// ran, of a hit-stop, of a slowed clock or of a counted hold (which passes ticks in which no script runs and so ages nothing).
// What the layer asks of the dial, and on which tick (a layer is not copyable, so the scenario is data).
struct ProbeSetup {
    uint64_t holdAtTick{0};        // 0: never. The tick that asks (inside a tick, as a hold must be) for `holdTicks` held ticks after it
    uint32_t holdTicks{0};
    uint64_t hitStopAtTick{0};     // the tick that asks for a hit-stop of `hitStopSeconds` (real seconds of FRAME time: it takes more frames at a faster display)
    float hitStopSeconds{0.0f};
    uint64_t scaleAtTick{0};       // the tick that sets the dial's time scale to `scale`
    float scale{1.0f};
};

struct EffectProbe final : EngineLayer {
    ProbeSetup setup;
    entt::entity effect{entt::null};
    std::vector<uint64_t> hashByTick;     // the hash the layers saw in tick k (index k; index 0 unused)
    std::vector<char> aliveByTick;        // whether the effect existed then
    uint64_t lastTick{0};

    const char* Name() const override { return "EffectProbe"; }
    void OnAttach(entt::registry& registry) override {
        effect = registry.create();
        registry.emplace<TagComponent>(effect, "Effect");
        registry.emplace<TransformComponent>(effect);
        EntityIds::Assign(registry, effect);
        auto& script = registry.emplace<ScriptComponent>(effect);
        script.scriptName = Effects::kTimedDestroyScript;
        script.isEnabled = true;
        script.parameters.emplace_back(Effects::kLifetimeParameter, 1.0f);
    }
    void OnFixedUpdate(entt::registry& registry, float) override {
        const auto* clock = registry.ctx().find<SimulationClock>();
        if (clock == nullptr) return;
        const uint64_t tick = clock->tick;
        if (hashByTick.size() <= tick) {
            hashByTick.resize(static_cast<size_t>(tick) + 1, 0);
            aliveByTick.resize(static_cast<size_t>(tick) + 1, 0);
        }
        hashByTick[static_cast<size_t>(tick)] = StateHash::Compute(registry);
        aliveByTick[static_cast<size_t>(tick)] = registry.valid(effect) ? 1 : 0;
        lastTick = tick;
        TimeControl& dial = TimeControl::Get(registry);
        if (setup.holdAtTick != 0 && tick == setup.holdAtTick) dial.RequestWorldHold(setup.holdTicks);
        if (setup.hitStopAtTick != 0 && tick == setup.hitStopAtTick) dial.RequestHitStop(setup.hitStopSeconds);
        if (setup.scaleAtTick != 0 && tick == setup.scaleAtTick) dial.SetScale(setup.scale);
    }
    // The first tick in whose layers step the effect was gone; 0 if it never was.
    uint64_t firstTickSeenGone() const {
        for (size_t tick = 1; tick < aliveByTick.size(); ++tick) {
            if (aliveByTick[tick] == 0) return tick;
        }
        return 0;
    }
};

// The process as a host case begins and ends it (a host resets no process global): devices live again, the quit latch clear.
void restHostProcess() {
    Input::IgnoreLiveDevices(false);
    Input::ClearBindings();
    Input::SetCursorMode(CursorMode::Normal);
    Input::SuppressCursorCapture(false);
    Input::SetWindowFocused(true);
    Input::Update(RawInputState{});
    Input::Update(RawInputState{});
    Input::BeginTickInput();
    Input::DiscardPendingTickInput();
    Application::ClearQuitRequest();
}

// The probe's record of a run that fed the driver frames of `frameSeconds` until the world had run `untilTick` ticks (the tick LENGTH is 1/60 throughout).
struct DriverRun {
    std::vector<uint64_t> hashByTick;
    uint64_t goneAt{0};
    int frames{0};
    bool ran{false};
};
DriverRun runEffectThroughTheDriver(const std::string& scene, float frameSeconds, uint64_t untilTick, const ProbeSetup& setup) {
    restHostProcess();
    LaunchOptions options;
    options.headless = true;
    options.scenePath = scene;
    options.maxFrames = 100000;
    options.fixedDelta = kStep;
    DriverRun run;
    {
        SimulationHost host(options);
        auto layer = std::make_unique<EffectProbe>();
        layer->setup = setup;
        EffectProbe* probe = layer.get();
        host.PushLayer(std::move(layer));
        while (probe->lastTick < untilTick && run.frames < 20000) {
            host.RunFrame(frameSeconds);
            ++run.frames;
        }
        run.hashByTick = probe->hashByTick;
        run.goneAt = probe->firstTickSeenGone();
        run.ran = probe->lastTick >= untilTick;
    }
    restHostProcess();
    return run;
}

void testATimedEffectEndsOnTheSameTickAndHashesTheSameAtEveryFrameCadence() {
    const std::string scene = "test_feedback_driver.scene";
    TempFile file(scene);
    {
        entt::registry source;
        EntityIds::Attach(source);
        const entt::entity anchor = source.create();
        source.emplace<TagComponent>(anchor, "Anchor");
        source.emplace<TransformComponent>(anchor);
        EntityIds::Assign(source, anchor);
        CHECK(SceneSerializer::Serialize(source, scene).ok);
    }

    struct Scenario {
        const char* name;
        ProbeSetup setup;
        uint64_t expectedGone;   // a one-second lifetime is 60 runs; the first tick whose layers see the effect gone is the one after the 60th run
    };
    ProbeSetup plain;
    ProbeSetup held;
    held.holdAtTick = 20;
    held.holdTicks = 5;                 // ticks 21 to 25 pass no world time: the script does not run and the effect does not age
    ProbeSetup stopped;
    stopped.hitStopAtTick = 30;
    stopped.hitStopSeconds = 0.1f;      // frames pass with no tick at all
    ProbeSetup slowed;
    slowed.scaleAtTick = 10;
    slowed.scale = 0.5f;                // the world is fed half the time: half the ticks a second, and every one of them is a tick
    ProbeSetup everything;
    everything.holdAtTick = 15;
    everything.holdTicks = 3;
    everything.scaleAtTick = 25;
    everything.scale = 0.5f;
    everything.hitStopAtTick = 40;
    everything.hitStopSeconds = 0.05f;
    const Scenario scenarios[] = {
        {"no dial", plain, 61},
        {"a counted hold of five ticks", held, 66},
        {"a hit-stop", stopped, 61},
        {"a time scale of one half", slowed, 61},
        {"a hold, a time scale and a hit-stop", everything, 64},
    };
    constexpr uint64_t kUntil = 90;
    // Frames of 1/60 s (a tick a frame), 1/30 (two ticks a frame), 1/120 (a tick every second frame) and 1/20 (three ticks a frame, as far as a float step can say).
    const float cadences[] = {kStep, 1.0f / 30.0f, 1.0f / 120.0f, 0.05f};
    for (const Scenario& scenario : scenarios) {
        std::vector<DriverRun> runs;
        for (const float cadence : cadences) runs.push_back(runEffectThroughTheDriver(scene, cadence, kUntil, scenario.setup));
        for (size_t i = 0; i < runs.size(); ++i) {
            const std::string where = std::string(scenario.name) + ", frames of " + std::to_string(cadences[i]) + " s";
            CHECK_MSG(runs[i].ran, where + ": the run reached tick " + std::to_string(kUntil));
            if (!runs[i].ran) continue;
            CHECK_MSG(runs[i].goneAt == scenario.expectedGone, where + ": the effect was first seen gone on tick " + std::to_string(runs[i].goneAt) + ", not " + std::to_string(scenario.expectedGone) +
                                                                  " (its 60 runs, plus the held ticks that did not run it)");
            // Every tick's hash is the one the first cadence saw: the hash is a function of the tick, whatever number of ticks a frame held.
            const size_t common = std::min(runs[0].hashByTick.size(), runs[i].hashByTick.size());
            size_t firstDifferent = 0;
            for (size_t tick = 1; tick < common && firstDifferent == 0; ++tick) {
                if (runs[0].hashByTick[tick] != runs[i].hashByTick[tick]) firstDifferent = tick;
            }
            CHECK_MSG(firstDifferent == 0, where + ": the hash of tick " + std::to_string(firstDifferent) + " differs from the one a tick a frame saw");
            CHECK_MSG(common > static_cast<size_t>(kUntil), where + ": a hash for every tick to " + std::to_string(kUntil));
        }
    }

    // The control: a hold and no hold are different runs (the gone tick moves by the held ticks and the hashes part where the hold begins), so the cases above see a hold.
    const DriverRun withHold = runEffectThroughTheDriver(scene, kStep, kUntil, held);
    const DriverRun without = runEffectThroughTheDriver(scene, kStep, kUntil, plain);
    CHECK_MSG(withHold.goneAt == without.goneAt + 5, "(control) the hold moves the end by its five ticks");
    size_t parts = 0;
    for (size_t tick = 1; tick < std::min(withHold.hashByTick.size(), without.hashByTick.size()) && parts == 0; ++tick) {
        if (withHold.hashByTick[tick] != without.hashByTick[tick]) parts = tick;
    }
    CHECK_MSG(parts >= 21 && parts <= 22, "(control) and the two hashes part where the hold begins (tick " + std::to_string(parts) + ")");
}

void testTheQueuedPlayMakesTheEffectAtTheEndOfTheTickAndItsTokenNamesIt() {
    TempFile file("test_feedback_queued.prefab");
    writeSparkPrefab(file.path, RootScript::None);
    World world;
    ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(world.registry, nullptr, nullptr);
    const SupersonicScriptEffects& effects = blocks.effects;
    const size_t before = world.entityCount();

    SupersonicEffectParams params{};
    params.flags = SUPERSONIC_EFFECT_COLOUR | SUPERSONIC_EFFECT_COUNT_SCALE | SUPERSONIC_EFFECT_LIFETIME;
    params.colour[0] = 0.25f; params.colour[1] = 0.5f; params.colour[2] = 0.75f; params.colour[3] = 0.5f;
    params.countScale = 0.5f;
    params.lifetime = 0.25f;
    const float where[3] = {4.0f, 5.0f, 6.0f};
    const SupersonicEntity token = effects.playEffect(effects.opaque, file.path.c_str(), where, &params);
    CHECK_MSG(token != SUPERSONIC_ENTITY_NONE, "a token is handed back");
    CHECK_MSG(ScriptEngine::EntityOf(world.registry, token) == entt::null && world.entityCount() == before, "which names nothing, and nothing is made, until the end of the tick");
    size_t spawned = 0, destroyed = 0;
    ScriptEngine::ApplyPendingCommands(world.registry, &spawned, &destroyed);
    const entt::entity root = ScriptEngine::EntityOf(world.registry, token);
    CHECK_MSG(spawned == 1 && root != entt::null && world.registry.valid(root), "the root is made when the commands are applied, and the token names it");
    if (root == entt::null) return;
    CHECK_MSG(world.registry.get<TransformComponent>(root).position == glm::vec3(4.0f, 5.0f, 6.0f), "at the position asked for");
    const auto& emitter = world.registry.get<ParticleEmitterComponent>(root);
    CHECK_MSG(emitter.startColor == glm::vec4(0.25f, 0.5f, 0.75f, 0.4f) && emitter.maxParticles == 50, "with the colour and the count asked for");
    CHECK_MSG(world.registry.all_of<ScriptComponent>(root) && world.registry.get<ScriptComponent>(root).scriptName == Effects::kTimedDestroyScript, "and the lifetime script");
    CHECK_EQ(goneOnTick(world, root, kStep, 60), 15);

    // Without parameters it is the prefab as authored, at the origin when no position is given.
    const SupersonicEntity plain = effects.playEffect(effects.opaque, file.path.c_str(), nullptr, nullptr);
    CHECK(plain != SUPERSONIC_ENTITY_NONE);
    ScriptEngine::ApplyPendingCommands(world.registry);
    const entt::entity plainRoot = ScriptEngine::EntityOf(world.registry, plain);
    CHECK_MSG(plainRoot != entt::null && world.registry.get<TransformComponent>(plainRoot).position == glm::vec3(0.0f) &&
                  world.registry.get<ParticleEmitterComponent>(plainRoot).maxParticles == 100 && !world.registry.all_of<ScriptComponent>(plainRoot),
              "a null record and a null position are the prefab as authored, at the origin");

    // Refusals: no path, an empty one, a null opaque; and a prefab that is not there is a token that names nothing for good.
    CHECK_EQ(effects.playEffect(effects.opaque, nullptr, where, nullptr), SUPERSONIC_ENTITY_NONE);
    CHECK_EQ(effects.playEffect(effects.opaque, "", where, nullptr), SUPERSONIC_ENTITY_NONE);
    CHECK_EQ(effects.playEffect(nullptr, file.path.c_str(), where, nullptr), SUPERSONIC_ENTITY_NONE);
    const size_t now = world.entityCount();
    const SupersonicEntity lost = effects.playEffect(effects.opaque, "tests/no/such/effect.prefab", where, nullptr);
    CHECK(lost != SUPERSONIC_ENTITY_NONE);
    ScriptEngine::ApplyPendingCommands(world.registry, &spawned, &destroyed);
    CHECK_MSG(spawned == 0 && world.entityCount() == now && ScriptEngine::EntityOf(world.registry, lost) == entt::null, "a prefab that is not there makes nothing and its token names nothing");

    // The cap of spawns a tick is shared with spawnPrefab: 256 in all.
    for (int i = 0; i < 200; ++i) blocks.world.spawnPrefab(blocks.world.opaque, file.path.c_str(), where);
    int accepted = 0;
    for (int i = 0; i < 100; ++i) accepted += effects.playEffect(effects.opaque, file.path.c_str(), where, nullptr) != SUPERSONIC_ENTITY_NONE ? 1 : 0;
    CHECK_MSG(accepted == 56, "256 spawns a frame in all, spawnPrefab's and playEffect's together: " + std::to_string(accepted));
    ScriptEngine::PendingCommands* queue = world.registry.ctx().find<ScriptEngine::PendingCommands>();
    CHECK_MSG(queue != nullptr && queue->spawns.size() == 256, "and the queue holds exactly the cap");
    ScriptEngine::ApplyPendingCommands(world.registry, &spawned, &destroyed);
    CHECK_EQ(spawned, size_t{256});
}

void testTheQueuedStopEndsTheEffectAndTwoStopsAreOneInEveryOrder() {
    TempFile file("test_feedback_queued_stop.prefab");
    writeSparkPrefab(file.path, RootScript::None);
    const auto makeWorld = [&](World& world, SupersonicEntity& a, SupersonicEntity& b) {
        ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(world.registry, nullptr, nullptr);
        const SupersonicScriptEffects& effects = blocks.effects;
        a = effects.playEffect(effects.opaque, file.path.c_str(), nullptr, nullptr);
        b = effects.playEffect(effects.opaque, file.path.c_str(), nullptr, nullptr);
        ScriptEngine::ApplyPendingCommands(world.registry);
    };
    World first, second;
    SupersonicEntity a1{}, b1{}, a2{}, b2{};
    makeWorld(first, a1, b1);
    makeWorld(second, a2, b2);
    CHECK_MSG(a1 == a2 && b1 == b2, "the two worlds are alike: the same tokens");
    ScriptEngine::Blocks blocks1 = ScriptEngine::MakeBlocks(first.registry, nullptr, nullptr);
    ScriptEngine::Blocks blocks2 = ScriptEngine::MakeBlocks(second.registry, nullptr, nullptr);

    // A tick on which two scripts stop the same effect, and a third stops the other, in two different orders.
    CHECK_EQ(blocks1.effects.stopEffect(blocks1.effects.opaque, a1), 1);
    CHECK_EQ(blocks1.effects.stopEffect(blocks1.effects.opaque, b1), 1);
    CHECK_EQ(blocks1.effects.stopEffect(blocks1.effects.opaque, a1), 1);
    CHECK_EQ(blocks2.effects.stopEffect(blocks2.effects.opaque, b2), 1);
    CHECK_EQ(blocks2.effects.stopEffect(blocks2.effects.opaque, a2), 1);
    ScriptEngine::PendingCommands* queue = first.registry.ctx().find<ScriptEngine::PendingCommands>();
    CHECK_MSG(queue != nullptr && !queue->Empty(), "a tick whose only request is a stop is not an empty queue");
    ScriptEngine::ApplyPendingCommands(first.registry);
    ScriptEngine::ApplyPendingCommands(second.registry);
    CHECK_MSG(StateHash::Compute(first.registry) == StateHash::Compute(second.registry), "the order of the stops does not reach the hash");
    const entt::entity rootA = ScriptEngine::EntityOf(first.registry, a1);
    CHECK_MSG(rootA != entt::null && first.registry.all_of<ScriptComponent>(rootA), "a stopped effect has the lifetime script that ends it");
    const Spark spark = findSpark(first.registry);
    if (spark.root == entt::null) return;
    CHECK_MSG(spark.root != entt::null && first.registry.get<ParticleEmitterComponent>(spark.root).playState == EmitterPlayState::Stopped, "and its emitters are stopped");
    CHECK_EQ(goneOnTick(first, rootA, kStep, 400), 150);

    // The token 0, a token of nothing the engine made, and a null opaque queue nothing.
    CHECK_EQ(blocks1.effects.stopEffect(blocks1.effects.opaque, SUPERSONIC_ENTITY_NONE), 0);
    CHECK_EQ(blocks1.effects.stopEffect(blocks1.effects.opaque, SupersonicEntity{0x1234}), 0);
    CHECK_EQ(blocks1.effects.stopEffect(nullptr, a1), 0);
    ScriptEngine::PendingCommands* after = first.registry.ctx().find<ScriptEngine::PendingCommands>();
    CHECK_MSG(after == nullptr || after->stopEffects.empty(), "nothing was queued by the refusals");

    // A stop played and asked for in one tick is applied after the spawn.
    World same;
    ScriptEngine::Blocks blocks3 = ScriptEngine::MakeBlocks(same.registry, nullptr, nullptr);
    const SupersonicEntity token = blocks3.effects.playEffect(blocks3.effects.opaque, file.path.c_str(), nullptr, nullptr);
    CHECK_EQ(blocks3.effects.stopEffect(blocks3.effects.opaque, token), 1);
    ScriptEngine::ApplyPendingCommands(same.registry);
    const entt::entity root = ScriptEngine::EntityOf(same.registry, token);
    CHECK_MSG(root != entt::null && same.registry.get<ParticleEmitterComponent>(root).playState == EmitterPlayState::Stopped, "an effect made and stopped on one tick is stopped");
}


// ---- S27 step 4: the glue from an animation event to a cue or an effect -----------------------------------------------------------------

// A world with one flipbook that enters cell 1 on its first tick and carries one authored event there, `eventName`, and whose position is
// `where` (its parent's position added when `parented`).
struct SpriteWorld {
    entt::registry registry;
    entt::entity sprite{entt::null};
    entt::entity parent{entt::null};
    uint64_t tickNumber{0};

    SpriteWorld(const std::string& eventName, const glm::vec3& where, bool parented = false) {
        registerBuiltIns();
        EntityIds::Attach(registry);
        const entt::entity anchor = registry.create();
        registry.emplace<TransformComponent>(anchor);
        EntityIds::Assign(registry, anchor);
        sprite = registry.create();
        registry.emplace<TransformComponent>(sprite).position = where;
        if (parented) {
            parent = registry.create();
            registry.emplace<TransformComponent>(parent).position = glm::vec3(10.0f, 0.0f, 0.0f);
            EntityIds::Assign(registry, parent);
            registry.emplace<HierarchyComponent>(sprite, parent);
        }
        auto& animation = registry.emplace<SpriteAnimationComponent>(sprite);
        animation.columns = 4;
        animation.framesPerSecond = 60.0f;
        animation.loop = false;
        SpriteEventsComponent track;
        track.events = {{1, eventName}};
        registry.emplace<SpriteEventsComponent>(sprite, std::move(track));
        EntityIds::Assign(registry, sprite);
    }

    // One tick as the driver runs it up to the commands: the clock, the sprites step (the flipbooks, then the glue when `glue`), the scripts, the commands.
    void tick(bool glue = true) {
        ++tickNumber;
        SpriteEvents::Collect(registry, kStep);
        SpriteAnimationSystem::Update(registry, kStep);
        if (glue) AnimationFeedback::DispatchSprite(registry, tickNumber);
        ScriptEngine::Update(registry, kStep);
        ScriptEngine::ApplyPendingCommands(registry);
    }

    size_t entityCount() const {
        const auto* storage = registry.storage<entt::entity>();
        return storage ? static_cast<size_t>(storage->free_list()) : 0;
    }
};

void testAnEventNameIsAPrefixAndAPathOrNothing() {
    using AnimationFeedback::Classify;
    using AnimationFeedback::Kind;
    const auto cue = Classify("cue:assets/audio/step.cue");
    CHECK_MSG(cue.kind == Kind::Cue && cue.path == "assets/audio/step.cue", "cue: names a cue, and the path is what follows");
    const auto fx = Classify("fx:assets/prefabs/SparkBurst.prefab");
    CHECK_MSG(fx.kind == Kind::Effect && fx.path == "assets/prefabs/SparkBurst.prefab", "fx: names a prefab, and the path is what follows");
    CHECK_MSG(Classify("cue:a").kind == Kind::Cue && Classify("fx:a").kind == Kind::Effect, "one character is a path");
    for (const char* none : {"", "step", "footstep", "cue", "fx", "cue:", "fx:", "Cue:a", "CUE:a", "FX:a", " cue:a", " fx:a", "cue :a", "xcue:a", "cues:a", "fx", "fxx:a", "cue;a", "e:cue:a"}) {
        CHECK_MSG(Classify(none).kind == Kind::None && Classify(none).path.empty(), std::string("'") + none + "' names nothing");
    }
    CHECK_MSG(Classify("cue:fx:a").kind == Kind::Cue && Classify("cue:fx:a").path == "fx:a", "the first prefix wins and the rest is the path");
}

void testAnEventWithNoPrefixAndAnEmptyListDoNothingAtAll() {
    // Names with no prefix, and the lists that are empty or absent: the pass makes nothing (no queue, no pending command, no id reserved) and the hash
    // of every tick is the hash of a world that never called it.
    SpriteWorld with("footstep", glm::vec3(1.0f, 2.0f, 3.0f));
    SpriteWorld without("footstep", glm::vec3(1.0f, 2.0f, 3.0f));
    Log::Clear();
    for (int i = 0; i < 6; ++i) {
        with.tick(true);
        without.tick(false);
        CHECK_MSG(StateHash::Compute(with.registry) == StateHash::Compute(without.registry), "a plain event name: the hash is that of a world that never ran the pass, tick " + std::to_string(i + 1));
    }
    CHECK_MSG(warningsOf("AnimationFeedback") == 0u, "and a name that asks for nothing is not refused, so nothing is said of it in the log");
    CHECK_MSG(with.registry.ctx().find<AnimationEvents>() != nullptr, "(premise: the flipbook's event list exists)");
    CHECK_MSG(PresentationCueQueue::Find(with.registry) == nullptr, "no queue was made");
    CHECK_MSG(with.registry.ctx().find<ScriptEngine::PendingCommands>() == nullptr, "no command was queued");
    CHECK_MSG(EntityIds::NextToAllocate(with.registry) == EntityIds::NextToAllocate(without.registry), "and no id was reserved");

    entt::registry bare;
    AnimationFeedback::DispatchSprite(bare, 1);
    AnimationFeedback::DispatchSkeletal(bare);
    CHECK_MSG(bare.ctx().find<AnimationEvents>() == nullptr && PresentationCueQueue::Find(bare) == nullptr, "a registry with no event list is left as it was");
    bare.ctx().emplace<AnimationEvents>();
    AnimationFeedback::DispatchSprite(bare, 1);
    AnimationFeedback::DispatchSkeletal(bare);
    CHECK_MSG(PresentationCueQueue::Find(bare) == nullptr, "and so is one with an empty list");
}

void testASpriteFxEventMakesTheEffectOnTheTickItFiresAtTheEntitysWorldPosition() {
    TempFile file("test_feedback_glue_fx.prefab");
    writeSparkPrefab(file.path, RootScript::TimedDestroy);
    SpriteWorld world("fx:" + file.path, glm::vec3(4.0f, 5.0f, 6.0f), true);
    const size_t before = world.entityCount();
    world.tick();   // tick 1 enters cell 1: the event fires and the spawn is applied in the same tick's commands
    CHECK_MSG(world.entityCount() == before + 2, "the effect (a root and a child) exists at the end of the tick the event fired on");
    const Spark spark = findSpark(world.registry);
    CHECK_MSG(spark.root != entt::null && world.registry.get<TransformComponent>(spark.root).position == glm::vec3(14.0f, 5.0f, 6.0f), "at the entity's WORLD position (its parent's x added)");
    CHECK_MSG(PresentationCueQueue::Find(world.registry) == nullptr, "an effect pushes no cue request");
    for (int i = 0; i < 20; ++i) world.tick();
    CHECK_MSG(world.entityCount() == before + 2, "and it was made once: the flipbook entered its cell once");

    // Twice from one recording is one state: the id the effect took, its lifetime script and every tick's hash.
    SpriteWorld again("fx:" + file.path, glm::vec3(4.0f, 5.0f, 6.0f), true);
    SpriteWorld control("fx:" + file.path, glm::vec3(4.0f, 5.0f, 6.0f), true);
    for (int i = 0; i < 12; ++i) {
        again.tick();
        control.tick();
        CHECK_MSG(StateHash::Compute(again.registry) == StateHash::Compute(control.registry), "two identical worlds hash alike on tick " + std::to_string(i + 1));
    }
    // The effect IS simulation state: a world whose event names no prefix has fewer entities, and does not hash the same.
    SpriteWorld plain("fx_not_a_prefix", glm::vec3(4.0f, 5.0f, 6.0f), true);
    for (int i = 0; i < 12; ++i) plain.tick();
    CHECK_MSG(plain.entityCount() == again.entityCount() - 2, "an event with no prefix made no effect");
    CHECK_MSG(StateHash::Compute(plain.registry) != StateHash::Compute(again.registry), "and the effect is in the hash");
}

void testASpriteFxEventInAHeldTickAndAMissingPrefabMakeNothing() {
    // A prefab that is not there: the spawn is queued and fails in the commands step (a log line), nothing is made and nothing breaks.
    SpriteWorld missing("fx:tests/no/such/effect.prefab", glm::vec3(0.0f));
    const size_t before = missing.entityCount();
    for (int i = 0; i < 4; ++i) missing.tick();
    CHECK_MSG(missing.entityCount() == before, "a prefab that is not there is no entity");

    // A held tick runs no sprites step: the driver clears the list (SpriteEvents::Clear) and does not call the glue, so a list that was left from a
    // tick before the hold fires nothing twice. Here: the pass over a list that Clear emptied.
    TempFile file("test_feedback_glue_held.prefab");
    writeSparkPrefab(file.path, RootScript::None);
    SpriteWorld world("fx:" + file.path, glm::vec3(0.0f));
    world.tick();
    const size_t made = world.entityCount();
    SpriteEvents::Clear(world.registry);
    AnimationFeedback::DispatchSprite(world.registry, 2);
    ScriptEngine::ApplyPendingCommands(world.registry);
    CHECK_MSG(world.entityCount() == made, "a cleared list makes nothing, however often the pass is called");
}

void testASpriteCueEventQueuesARequestWithTheTickTheKeyAndTheWorldPosition() {
    SpriteWorld world("cue:assets/audio/step.cue", glm::vec3(4.0f, 5.0f, 6.0f), true);
    SpriteWorld control("cue:assets/audio/step.cue", glm::vec3(4.0f, 5.0f, 6.0f), true);
    world.tick();
    control.tick(false);
    PresentationCueQueue* queue = PresentationCueQueue::Find(world.registry);
    CHECK_MSG(queue != nullptr && queue->requests.size() == 1u, "one request");
    if (queue == nullptr || queue->requests.size() != 1u) return;
    const PresentationCueRequest& request = queue->requests.front();
    CHECK_MSG(request.cue == "assets/audio/step.cue" && !request.frameCounter && request.counter == 1u, "the cue's path, the tick as the counter");
    CHECK_MSG(request.key == RandomService::EntitySalt(world.registry, world.sprite), "the entity's salt as the key (its stable id)");
    CHECK_MSG(request.position == glm::vec3(14.0f, 5.0f, 6.0f), "and the entity's world position");
    CHECK_MSG(world.registry.ctx().find<ScriptEngine::PendingCommands>() == nullptr && EntityIds::NextToAllocate(world.registry) == EntityIds::NextToAllocate(control.registry),
              "a cue queues no spawn and reserves no id");
    CHECK_MSG(world.registry.ctx().find<AudioLedger>() == nullptr, "and enters no ledger");
    for (int i = 0; i < 6; ++i) {
        world.tick();
        control.tick(false);
        CHECK_MSG(StateHash::Compute(world.registry) == StateHash::Compute(control.registry), "the hash is that of a world that never ran the pass, tick " + std::to_string(i + 2));
    }
    CHECK_MSG(PresentationCueQueue::Find(world.registry)->requests.size() == 1u, "and the event fired once");
}

void testTheQueueIsBoundedAndRefusesWhatItCannotHold() {
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity entity = registry.create();
    registry.emplace<TransformComponent>(entity);
    EntityIds::Assign(registry, entity);
    auto& events = registry.ctx().emplace<AnimationEvents>();
    for (int i = 0; i < 300; ++i) {
        AnimationEvent event;
        event.entity = entity;
        event.kind = AnimationEvent::SpriteFrame;
        event.name = "cue:a.cue";
        events.sprite.push_back(event);
    }
    AnimationFeedback::DispatchSprite(registry, 9);
    PresentationCueQueue* queue = PresentationCueQueue::Find(registry);
    CHECK_MSG(queue != nullptr && queue->requests.size() == kMaxPresentationCues && queue->dropped == 300u - kMaxPresentationCues, "256 are held and the rest are counted");
    if (queue == nullptr) return;

    // An event on an entity that is gone is skipped, and so is a Finished entry (it names nothing).
    registry.ctx().find<PresentationCueQueue>()->requests.clear();
    registry.ctx().find<PresentationCueQueue>()->dropped = 0;
    events.sprite.clear();
    AnimationEvent gone;
    gone.entity = registry.create();
    registry.destroy(gone.entity);
    gone.kind = AnimationEvent::SpriteFrame;
    gone.name = "cue:a.cue";
    events.sprite.push_back(gone);
    AnimationEvent finished;
    finished.entity = entity;
    finished.kind = AnimationEvent::SpriteFinished;
    events.sprite.push_back(finished);
    AnimationFeedback::DispatchSprite(registry, 10);
    CHECK_MSG(queue->requests.empty() && queue->dropped == 0u, "an entity that is gone, and a Finished entry, queue nothing");
}

void testASkeletalCueIsAFrameRequestAndASkeletalEffectIsRefusedOnce() {
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity entity = registry.create();
    registry.emplace<TransformComponent>(entity).position = glm::vec3(1.0f, 2.0f, 3.0f);
    EntityIds::Assign(registry, entity);
    const uint64_t hashBefore = StateHash::Compute(registry);
    const EntityIds::Id nextBefore = EntityIds::NextToAllocate(registry);
    auto& events = registry.ctx().emplace<AnimationEvents>();
    const auto skeletal = [&](const char* name, uint8_t kind = AnimationEvent::SkeletalKey) {
        AnimationEvent event;
        event.entity = entity;
        event.kind = kind;
        event.name = name;
        events.skeletal.push_back(event);
    };
    skeletal("cue:assets/audio/step.cue");
    skeletal("fx:assets/prefabs/Dust.prefab");
    skeletal("fx:assets/prefabs/Dust.prefab");
    skeletal("footstep");
    skeletal("", AnimationEvent::SkeletalFinished);
    skeletal("cue:assets/audio/never.cue", AnimationEvent::SkeletalFinished);   // a Finished entry names nothing, whatever it carries
    skeletal("fx:assets/prefabs/Dust.prefab");
    // An event whose entity has since been destroyed is dropped before it is counted or queued.
    const entt::entity gone = registry.create();
    registry.destroy(gone);
    for (const char* name : {"cue:assets/audio/gone.cue", "fx:assets/prefabs/Gone.prefab"}) {
        AnimationEvent event;
        event.entity = gone;
        event.kind = AnimationEvent::SkeletalKey;
        event.name = name;
        events.skeletal.push_back(event);
    }
    AnimationFeedback::DispatchSkeletal(registry);
    PresentationCueQueue* queue = PresentationCueQueue::Find(registry);
    CHECK_MSG(queue != nullptr && queue->requests.size() == 1u, "one cue request from the clip's events");
    if (queue == nullptr || queue->requests.size() != 1u) return;
    CHECK_MSG(queue->requests[0].frameCounter && queue->requests[0].cue == "assets/audio/step.cue" && queue->requests[0].position == glm::vec3(1.0f, 2.0f, 3.0f),
              "marked as a frame-clock request, with the path and the position");
    CHECK_MSG(queue->refusedEffects == 3u && queue->warnedSkeletalEffect, "the three effects are refused and counted, and the log line is the first and only");
    CHECK_MSG(registry.ctx().find<ScriptEngine::PendingCommands>() == nullptr && EntityIds::NextToAllocate(registry) == nextBefore, "no spawn is queued and no id reserved");
    CHECK_MSG(StateHash::Compute(registry) == hashBefore, "the hash did not move");
    AnimationFeedback::DispatchSkeletal(registry);
    CHECK_MSG(queue->refusedEffects == 6u && queue->requests.size() == 2u, "a second frame counts again and queues again (the list is the frame's, cleared by Advance)");
}

// What a cue says for a request, from a fresh history: the oracle of the drain's choice (the drain uses the library's own cue and the histories').
int expectedClip(const SoundCue& cue, SoundCueHistory history, uint64_t counter, uint64_t key, uint64_t ordinal, double now) {
    SoundCueRequest request;
    request.counter = counter;
    request.key = key;
    request.ordinal = ordinal;
    request.now = now;
    const SoundCueResult result = cue.Resolve(history, request);
    return result.Plays() ? result.clip : -1;
}

void testTheAudioSystemPlaysAQueuedCueFromWhereItFiredAndTouchesNoHashOrLedger() {
    AudioEngine engine(headlessOptions());
    CHECK(engine.AddClip("generated:a", sawClip(4800)) != nullptr);
    CHECK(engine.AddClip("generated:b", sawClip(4800)) != nullptr);
    CHECK(engine.AddClip("generated:c", sawClip(4800)) != nullptr);
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity entity = registry.create();
    registry.emplace<TransformComponent>(entity);
    EntityIds::Assign(registry, entity);
    AudioSystem::Attach(registry, engine);
    SoundCueLibrary& library = SoundCueLibrary::For(registry);
    library.Insert("three.cue", R"({"Mode": "Random", "Clips": ["generated:a", "generated:b", "generated:c"], "Volume": [0.5, 0.75], "Pitch": [0.9, 1.1]})");
    const SoundCue* cue = library.Acquire("three.cue");
    CHECK(cue != nullptr);
    if (cue == nullptr) return;
    const uint64_t key = RandomService::EntitySalt(registry, entity);
    const uint64_t hashBefore = StateHash::Compute(registry);

    // Eight sprite-clock requests of eight ticks, drained by one update each: the clip each drain chose is the cue's own choice for (tick, key, ordinal 0, now 0).
    std::vector<std::string> heard;
    for (uint64_t tick = 1; tick <= 8; ++tick) {
        PresentationCueQueue::For(registry).requests.push_back({"three.cue", glm::vec3(0.0f, 0.0f, 0.5f), tick, key, false});
        AudioSystem::Update(registry, engine, 0.0f);
        PresentationCueQueue* queue = PresentationCueQueue::Find(registry);
        CHECK_MSG(queue != nullptr && queue->requests.empty() && queue->played.size() == 1u, "the request is spent by the update that follows it, and one sound starts");
        if (queue == nullptr || queue->played.size() != 1u) return;
        const int want = expectedClip(*cue, SoundCueHistory{}, tick, key, 0, 0.0);
        CHECK_MSG(want >= 0 && queue->played[0].clip == cue->clips[static_cast<size_t>(want)].path && queue->played[0].counter == tick,
                  "tick " + std::to_string(tick) + " sounds the clip the cue's draw for that tick says: " + queue->played[0].clip);
        CHECK_MSG(queue->played[0].voice != AudioEngine::kInvalidVoice && engine.IsVoicePlaying(queue->played[0].voice), "on a live voice");
        CHECK_MSG(queue->played[0].volume >= 0.5f - 1.0e-6f && queue->played[0].volume <= 0.75f + 1.0e-6f && queue->played[0].pitch >= 0.9f && queue->played[0].pitch <= 1.1f, "at the cue's volume and pitch");
        heard.push_back(queue->played[0].clip);
    }
    CHECK_MSG(std::find(heard.begin(), heard.end(), heard.front()) != heard.end() && std::any_of(heard.begin(), heard.end(), [&](const std::string& s) { return s != heard.front(); }),
              "and the eight do not all sound alike");
    CHECK_MSG(StateHash::Compute(registry) == hashBefore && registry.ctx().find<AudioLedger>() == nullptr, "no hash moved and no ledger was made");

    // A request for a cue that is not there, and one whose cue has nothing that can play, make no sound and no trouble.
    library.Insert("silent.cue", R"({"Clips": [{"Path": "generated:a", "Weight": 0}]})");
    PresentationCueQueue::For(registry).requests.push_back({"tests/no/such.cue", glm::vec3(0.0f), 1, key, false});
    PresentationCueQueue::For(registry).requests.push_back({"silent.cue", glm::vec3(0.0f), 1, key, false});
    AudioSystem::Update(registry, engine, 0.0f);
    CHECK_MSG(PresentationCueQueue::Find(registry)->requests.empty() && PresentationCueQueue::Find(registry)->played.empty(), "a cue that is missing or empty sounds nothing");
}

void testAQueuedCueFromAClipUsesTheAudioSystemsFrameCountAndTwoInOneTickDiffer() {
    AudioEngine engine(headlessOptions());
    CHECK(engine.AddClip("generated:a", sawClip(4800)) != nullptr);
    CHECK(engine.AddClip("generated:b", sawClip(4800)) != nullptr);
    entt::registry registry;
    EntityIds::Attach(registry);
    AudioSystem::Attach(registry, engine);
    SoundCueLibrary& library = SoundCueLibrary::For(registry);
    library.Insert("two.cue", R"({"Clips": ["generated:a", "generated:b"]})");
    const SoundCue* cue = library.Acquire("two.cue");
    CHECK(cue != nullptr);
    if (cue == nullptr) return;

    // The histories begin with the first drain; from then each update counts a frame. A frame request carries no counter of its own: the drain's.
    PresentationCueQueue::For(registry).requests.push_back({"two.cue", glm::vec3(0.0f), 0, 5, true});
    AudioSystem::Update(registry, engine, 0.0f);   // makes the histories (frames 0) and plays the first
    CHECK_MSG(PresentationCueQueue::Find(registry)->played.size() == 1u && PresentationCueQueue::Find(registry)->played[0].counter == 0u, "the first drain is frame 0");
    for (int i = 0; i < 6; ++i) AudioSystem::Update(registry, engine, 0.0f);
    PresentationCueQueue::For(registry).requests.push_back({"two.cue", glm::vec3(0.0f), 123456, 5, true});
    AudioSystem::Update(registry, engine, 0.0f);
    const SoundCueHistories* histories = SoundCueHistories::Find(registry);
    CHECK_MSG(histories != nullptr && PresentationCueQueue::Find(registry)->played.size() == 1u, "a frame request sounds");
    if (histories == nullptr || PresentationCueQueue::Find(registry)->played.size() != 1u) return;
    CHECK_MSG(PresentationCueQueue::Find(registry)->played[0].counter == histories->frames && histories->frames == 7u, "and its counter is the audio system's frame count (7), not the one the request carried");

    // Two requests of one cue and one key in one drain are the cue's first and second sounds of that moment: their ordinals differ, so the draws can.
    const uint64_t frames = histories->frames;
    PresentationCueQueue& queue = PresentationCueQueue::For(registry);
    for (int i = 0; i < 2; ++i) queue.requests.push_back({"two.cue", glm::vec3(0.0f), 0, 9, true});
    AudioSystem::Update(registry, engine, 0.0f);
    CHECK_MSG(queue.played.size() == 2u && queue.played[0].counter == frames + 1 && queue.played[1].counter == frames + 1, "two sounds, both of the same frame");
    if (queue.played.size() != 2u) return;
    const int first = expectedClip(*cue, SoundCueHistory{}, frames + 1, 9, 0, 0.0);
    const int second = expectedClip(*cue, SoundCueHistory{}, frames + 1, 9, 1, 0.0);
    CHECK_MSG(first >= 0 && second >= 0 && queue.played[0].clip == cue->clips[static_cast<size_t>(first)].path && queue.played[1].clip == cue->clips[static_cast<size_t>(second)].path,
              "the first is the cue's draw for ordinal 0 and the second for ordinal 1");
}

void testAQueuedCueIsHeardFromWhereItFiredAndACooldownKeepsTheSecondQuiet() {
    AudioEngine engine(headlessOptions());
    CHECK(engine.AddClip("generated:a", sawClip(4800)) != nullptr);
    entt::registry registry;
    EntityIds::Attach(registry);
    AudioSystem::Attach(registry, engine);
    SoundCueLibrary::For(registry).Insert("step.cue", R"({"Clips": ["generated:a"], "Cooldown": 1.0})");
    SoundCueLibrary::For(registry).Insert("loud.cue", R"({"Clips": ["generated:a"]})");

    // Near and far: a sound 1000 units from the listener (the origin, no camera) is past the source defaults' maximum distance and starts no voice, and the
    // cue counts it all the same (its variation does not depend on where the listener stands).
    PresentationCueQueue::For(registry).requests.push_back({"loud.cue", glm::vec3(0.0f, 0.0f, 1.0f), 1, 1, false});
    PresentationCueQueue::For(registry).requests.push_back({"loud.cue", glm::vec3(1000.0f, 0.0f, 0.0f), 1, 2, false});
    PresentationCueQueue::For(registry).requests.push_back({"loud.cue", glm::vec3(10.0f, 0.0f, 0.0f), 1, 3, false});
    AudioSystem::Update(registry, engine, 0.0f);
    const auto& played = PresentationCueQueue::Find(registry)->played;
    CHECK_MSG(played.size() == 2u, "the near one and the one ten units away start a voice, the one past the range does not");
    if (played.size() != 2u) return;
    CHECK_MSG(played[0].volume == 1.0f && played[1].volume > 0.0f && played[1].volume < played[0].volume, "the near one is at the cue's volume, the one ten units away quieter");
    CHECK_MSG(played[0].pan == 0.0f && played[1].pan > 0.0f, "and a sound to the listener's right is panned right");
    const SoundCue* loud = SoundCueLibrary::For(registry).Acquire("loud.cue");
    CHECK_MSG(loud != nullptr && SoundCueHistories::For(registry).byCue[loud->id].plays == 3u, "the cue's history counts all three");

    // The cooldown is the cue's memory in the drain's seconds: the second request in the same drain is refused, one a second later is not.
    PresentationCueQueue::For(registry).requests.push_back({"step.cue", glm::vec3(0.0f), 1, 1, false});
    PresentationCueQueue::For(registry).requests.push_back({"step.cue", glm::vec3(0.0f), 1, 2, false});
    AudioSystem::Update(registry, engine, 0.5f);
    CHECK_MSG(PresentationCueQueue::Find(registry)->played.size() == 1u, "two requests of a cue with a cooldown: one sounds");
    PresentationCueQueue::For(registry).requests.push_back({"step.cue", glm::vec3(0.0f), 2, 1, false});
    AudioSystem::Update(registry, engine, 0.25f);
    CHECK_MSG(PresentationCueQueue::Find(registry)->played.empty(), "and one 0.25 s later is still inside it");
    PresentationCueQueue::For(registry).requests.push_back({"step.cue", glm::vec3(0.0f), 3, 1, false});
    AudioSystem::Update(registry, engine, 1.0f);
    CHECK_MSG(PresentationCueQueue::Find(registry)->played.size() == 1u, "and one after the second is heard");
}


// Three sounds of one cue, one key and one clock in one drain are that cue's sounds number 0, 1 and 2 of the moment: each ordinal is its own draw. (Two in a drain cannot tell
// "the n-th" from "the second": the third is the one that does.)
void testThreeSoundsOfOneCueAndKeyInOneDrainAreOrdinalsZeroOneAndTwo() {
    AudioEngine engine(headlessOptions());
    const char* names[] = {"generated:a", "generated:b", "generated:c", "generated:d", "generated:e", "generated:f"};
    for (const char* name : names) CHECK(engine.AddClip(name, sawClip(4800)) != nullptr);
    entt::registry registry;
    EntityIds::Attach(registry);
    AudioSystem::Attach(registry, engine);
    SoundCueLibrary& library = SoundCueLibrary::For(registry);
    library.Insert("six.cue", R"({"Clips": ["generated:a", "generated:b", "generated:c", "generated:d", "generated:e", "generated:f"], "Volume": [0.2, 0.9], "Pitch": [0.8, 1.2]})");
    const SoundCue* cue = library.Acquire("six.cue");
    CHECK(cue != nullptr);
    if (cue == nullptr) return;

    // Three on the tick's clock and one on the frame's, in the order tick, tick, frame, tick: the tick's are its sounds 0, 1 and 2, the frame's is the frame clock's own sound 0
    // (the two clocks do not share a count: they are different counters of a different draw).
    PresentationCueQueue& queue = PresentationCueQueue::For(registry);
    queue.requests.push_back({"six.cue", glm::vec3(0.0f), 4, 11, false});
    queue.requests.push_back({"six.cue", glm::vec3(0.0f), 4, 11, false});
    queue.requests.push_back({"six.cue", glm::vec3(0.0f), 0, 11, true});
    queue.requests.push_back({"six.cue", glm::vec3(0.0f), 4, 11, false});
    AudioSystem::Update(registry, engine, 0.0f);
    CHECK_MSG(queue.played.size() == 4u, "four requests, four sounds");
    const SoundCueHistories* histories = SoundCueHistories::Find(registry);
    CHECK(histories != nullptr);
    if (queue.played.size() != 4u || histories == nullptr) return;
    const uint64_t counters[4] = {4, 4, histories->frames, 4};
    const uint64_t ordinals[4] = {0, 1, 0, 2};
    for (size_t i = 0; i < 4; ++i) {
        SoundCueRequest request;
        request.counter = counters[i];
        request.key = 11;
        request.ordinal = ordinals[i];
        SoundCueHistory fresh;
        const SoundCueResult want = cue->Resolve(fresh, request);
        const auto& played = queue.played[i];
        CHECK_MSG(want.Plays() && played.clip == cue->clips[static_cast<size_t>(want.clip)].path && played.volume == want.volume && played.pitch == want.pitch && played.counter == counters[i],
                  "sound " + std::to_string(i) + " is the cue's draw for ordinal " + std::to_string(ordinals[i]) + " on its own clock (clip, volume, pitch and counter)");
    }
    CHECK_MSG(queue.played[0].volume != queue.played[1].volume && queue.played[1].volume != queue.played[3].volume && queue.played[0].volume != queue.played[3].volume,
              "and no two of the tick's three have the same volume: each ordinal is a draw of its own");
}

// A sprite cue's variant is a function of (cue, TICK, key, ordinal), and of nothing the frame batched. Two ticks of one cue and one entity that reach ONE drain (the frame ran
// two ticks) are each their own tick's sound 0, exactly as if each had been drained alone: the ordinal counts the sounds of one tick, not the sounds of one drain. Before the
// review pass of S27 the drain numbered them 0 and 1, so the later tick drew for ordinal 1 and a replay at another frame rate, or after a hitch, heard other footsteps.
void testASpriteCuesVariantIsTheTicksOwnWhateverNumberOfTicksAFrameBatched() {
    const char* names[] = {"generated:a", "generated:b", "generated:c", "generated:d", "generated:e", "generated:f"};
    constexpr uint64_t kTicks = 12;
    constexpr uint64_t kKey = 11;
    SoundCue oracle;
    {
        entt::registry scratch;
        SoundCueLibrary& library = SoundCueLibrary::For(scratch);
        library.Insert("six.cue", R"({"Clips": ["generated:a", "generated:b", "generated:c", "generated:d", "generated:e", "generated:f"], "Volume": [0.2, 0.9], "Pitch": [0.8, 1.2]})");
        const SoundCue* cue = library.Acquire("six.cue");
        CHECK(cue != nullptr);
        if (cue == nullptr) return;
        oracle = *cue;
    }

    // Twelve ticks, each with one sound of the cue, batched `perFrame` ticks to a drain: what the drains started, in tick order.
    auto heardWith = [&](uint64_t perFrame) {
        AudioEngine engine(headlessOptions());
        for (const char* name : names) CHECK(engine.AddClip(name, sawClip(4800)) != nullptr);
        entt::registry registry;
        EntityIds::Attach(registry);
        AudioSystem::Attach(registry, engine);
        SoundCueLibrary::For(registry).Insert("six.cue", R"({"Clips": ["generated:a", "generated:b", "generated:c", "generated:d", "generated:e", "generated:f"], "Volume": [0.2, 0.9], "Pitch": [0.8, 1.2]})");
        PresentationCueQueue& queue = PresentationCueQueue::For(registry);
        std::vector<PresentationCuePlayed> heard;
        for (uint64_t tick = 1; tick <= kTicks;) {
            for (uint64_t i = 0; i < perFrame && tick <= kTicks; ++i, ++tick) queue.requests.push_back({"six.cue", glm::vec3(0.0f), tick, kKey, false});
            AudioSystem::Update(registry, engine, 0.0f);
            for (const PresentationCuePlayed& played : queue.played) heard.push_back(played);
        }
        return heard;
    };

    for (const uint64_t perFrame : {1u, 2u, 3u, 5u, 12u}) {
        const std::vector<PresentationCuePlayed> heard = heardWith(perFrame);
        CHECK_MSG(heard.size() == kTicks, std::to_string(perFrame) + " tick(s) a frame: every tick's sound starts");
        if (heard.size() != kTicks) continue;
        for (uint64_t tick = 1; tick <= kTicks; ++tick) {
            SoundCueRequest request;
            request.counter = tick;
            request.key = kKey;
            request.ordinal = 0;
            SoundCueHistory fresh;
            const SoundCueResult want = oracle.Resolve(fresh, request);
            const PresentationCuePlayed& got = heard[static_cast<size_t>(tick - 1)];
            CHECK_MSG(want.Plays() && got.counter == tick && got.clip == oracle.clips[static_cast<size_t>(want.clip)].path && got.volume == want.volume && got.pitch == want.pitch,
                      "tick " + std::to_string(tick) + " with " + std::to_string(perFrame) + " tick(s) a frame is the cue's draw for (tick, key, ordinal 0): " + got.clip);
        }
    }
}

// The other half of the clock fix: a clock whose step IS usable but is not the default is the step the world ticks in, so Stop counts the longest particle's 2.5 seconds in it
// (75 ticks of 1/30, 300 of 1/120) and not in the default's 150. (The degenerate cases above all fall back to 1/60, so a `tickSecondsOf` that never read the clock passed them.)
void testAUsableClockStepThatIsNotTheDefaultIsTheOneStopCountsIn() {
    TempFile timed("test_feedback_usable_timed.prefab");
    writeSparkPrefab(timed.path, RootScript::TimedDestroy);
    struct Case {
        float step;
        int ticksAfterTheStop;
    };
    for (const Case& c : {Case{1.0f / 30.0f, 75}, Case{1.0f / 120.0f, 300}}) {
        const std::string which = " (a clock step of 1/" + std::to_string(static_cast<int>(1.0f / c.step + 0.5f)) + ")";
        World world;
        world.registry.ctx().emplace<SimulationClock>().fixedDelta = c.step;
        const entt::entity root = Effects::Play(world.registry, timed.path, glm::vec3(0.0f));
        CHECK(root != entt::null);
        if (root == entt::null) return;
        for (int i = 0; i < 5; ++i) world.tick();
        CHECK(Effects::Stop(world.registry, root));
        for (int i = 0; i < c.ticksAfterTheStop - 1; ++i) world.tick();
        CHECK_MSG(world.registry.valid(root), "stopped, the effect lives its particles' 2.5 seconds in ticks of the clock's own step" + which);
        world.tick();
        CHECK_MSG(!world.registry.valid(root), "and is gone on the " + std::to_string(c.ticksAfterTheStop) + "th tick after the stop" + which);
    }
}

// The ordinal counts the sounds of ONE cue, ONE key and ONE clock reading in a drain, and nothing wider: a second entity, a second cue and the next tick each start again at
// 0, and the skeletal (frame) requests of a drain, which share the drain's one frame count, count among themselves whatever counter field they carry. Each sound is held to
// `SoundCue::Resolve` for the number it should have, so a tally that shares a number it should not, or splits one it should keep, is another variant. (The review pass of S27
// found no case that told a tally per cue and key from one per key, or per cue, and none for the frame requests' own count.)
void testTheDrainsOrdinalIsPerCueKeyClockAndTickAndNothingWider() {
    AudioEngine engine(headlessOptions());
    const char* names[] = {"generated:a", "generated:b", "generated:c", "generated:d", "generated:e", "generated:f"};
    for (const char* name : names) CHECK(engine.AddClip(name, sawClip(4800)) != nullptr);
    entt::registry registry;
    EntityIds::Attach(registry);
    AudioSystem::Attach(registry, engine);
    SoundCueLibrary& library = SoundCueLibrary::For(registry);
    const char* text = R"({"Clips": ["generated:a", "generated:b", "generated:c", "generated:d", "generated:e", "generated:f"], "Volume": [0.2, 0.9], "Pitch": [0.8, 1.2]})";
    library.Insert("six.cue", text);
    library.Insert("alt.cue", text);
    const SoundCue* six = library.Acquire("six.cue");
    const SoundCue* alt = library.Acquire("alt.cue");
    CHECK(six != nullptr && alt != nullptr);
    if (six == nullptr || alt == nullptr) return;

    struct Sound {
        const char* cue;
        uint64_t counter;
        uint64_t key;
        bool frame;
        uint64_t ordinal;   // what the drain must number it
    };
    const Sound sounds[] = {
        {"six.cue", 4, 11, false, 0},   // the first of (six, 11, tick 4)
        {"six.cue", 4, 12, false, 0},   // another entity on the same tick: its own count
        {"alt.cue", 4, 11, false, 0},   // another cue of the same entity on the same tick: its own count
        {"six.cue", 4, 11, false, 1},   // the second of (six, 11, tick 4)
        {"six.cue", 5, 11, false, 0},   // the next tick: from 0 again
        {"six.cue", 7, 11, true, 0},    // a frame request: the first of the frame's
        {"six.cue", 9, 11, true, 1},    // and a frame request that carries another counter field is still the frame's second (they share the drain's frame count)
    };
    PresentationCueQueue& queue = PresentationCueQueue::For(registry);
    for (const Sound& sound : sounds) queue.requests.push_back({sound.cue, glm::vec3(0.0f), sound.counter, sound.key, sound.frame});
    AudioSystem::Update(registry, engine, 0.0f);
    constexpr size_t kSounds = sizeof(sounds) / sizeof(sounds[0]);
    CHECK_MSG(queue.played.size() == kSounds, "seven requests, seven sounds");
    const SoundCueHistories* histories = SoundCueHistories::Find(registry);
    CHECK(histories != nullptr);
    if (queue.played.size() != kSounds || histories == nullptr) return;
    for (size_t i = 0; i < kSounds; ++i) {
        const SoundCue& cue = sounds[i].cue == std::string("alt.cue") ? *alt : *six;
        SoundCueRequest request;
        request.counter = sounds[i].frame ? histories->frames : sounds[i].counter;
        request.key = sounds[i].key;
        request.ordinal = sounds[i].ordinal;
        SoundCueHistory fresh;
        const SoundCueResult want = cue.Resolve(fresh, request);
        const auto& played = queue.played[i];
        CHECK_MSG(want.Plays() && played.clip == cue.clips[static_cast<size_t>(want.clip)].path && played.volume == want.volume && played.pitch == want.pitch && played.counter == request.counter,
                  "sound " + std::to_string(i) + " (" + sounds[i].cue + ", key " + std::to_string(sounds[i].key) + ", " + (sounds[i].frame ? "frame" : "tick " + std::to_string(sounds[i].counter)) +
                      ") is the cue's draw for ordinal " + std::to_string(sounds[i].ordinal));
    }
}

// A sound the engine does not start (here a clip that is not there) is a sound nobody heard: the cue's memory is as it was, so its cooldown has not begun, its play count has not moved
// and a shuffle is not a clip further on. The same cue with a clip that plays is the control: its memory does move.
void testASoundTheEngineRefusesLeavesTheCuesMemoryAsItWas() {
    AudioEngine engine(headlessOptions());
    CHECK(engine.AddClip("generated:a", sawClip(4800)) != nullptr);
    entt::registry registry;
    EntityIds::Attach(registry);
    AudioSystem::Attach(registry, engine);
    SoundCueLibrary& library = SoundCueLibrary::For(registry);
    library.Insert("gone.cue", R"({"Clips": ["tests/audio/there_is_no_such_clip.wav"], "Cooldown": 1.0})");
    library.Insert("here.cue", R"({"Clips": ["generated:a"], "Cooldown": 1.0})");
    const SoundCue* gone = library.Acquire("gone.cue");
    const SoundCue* here = library.Acquire("here.cue");
    CHECK(gone != nullptr && here != nullptr);
    if (gone == nullptr || here == nullptr) return;

    PresentationCueQueue& queue = PresentationCueQueue::For(registry);
    queue.requests.push_back({"gone.cue", glm::vec3(0.0f), 1, 1, false});
    queue.requests.push_back({"gone.cue", glm::vec3(0.0f), 1, 2, false});
    AudioSystem::Update(registry, engine, 0.5f);
    CHECK_MSG(queue.requests.empty() && queue.played.empty(), "a clip the engine cannot play sounds nothing");
    SoundCueHistories& histories = SoundCueHistories::For(registry);
    const SoundCueHistory& refused = histories.byCue[gone->id];
    CHECK_MSG(refused.plays == 0u && refused.last == -1 && refused.lastAt == 0.0, "and the cue did not count it, remember its clip or begin its cooldown");

    queue.requests.push_back({"here.cue", glm::vec3(0.0f), 1, 1, false});
    AudioSystem::Update(registry, engine, 0.5f);
    const SoundCueHistory& heard = histories.byCue[here->id];
    CHECK_MSG(queue.played.size() == 1u && heard.plays == 1u && heard.last == 0, "a clip that plays is counted (the control: the memory does move)");
}

// The effects block hands the engine only the flags it knows: a plugin of a later minor that sets a bit this engine lacks has the parts this one has applied, and the queued
// spawn holds nothing else.
void testTheEffectsBlockQueuesOnlyTheFlagsThisEngineKnows() {
    TempFile file("test_feedback_flags.prefab");
    writeSparkPrefab(file.path, RootScript::None);
    World world;
    ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(world.registry, nullptr, nullptr);
    const SupersonicScriptEffects& effects = blocks.effects;

    SupersonicEffectParams params{};
    params.flags = 0x80000000u | 0x40u | SUPERSONIC_EFFECT_COLOUR;
    params.colour[0] = 0.25f; params.colour[1] = 0.5f; params.colour[2] = 0.75f; params.colour[3] = 0.5f;
    params.countScale = 2.0f;
    params.lifetime = 3.0f;
    const float where[3] = {1.0f, 2.0f, 3.0f};
    CHECK(effects.playEffect(effects.opaque, file.path.c_str(), where, &params) != SUPERSONIC_ENTITY_NONE);
    const ScriptEngine::PendingCommands* queue = world.registry.ctx().find<ScriptEngine::PendingCommands>();
    CHECK_MSG(queue != nullptr && queue->spawns.size() == 1u, "one spawn is queued");
    if (queue == nullptr || queue->spawns.size() != 1u) return;
    const auto& spawn = queue->spawns[0];
    CHECK_MSG(spawn.hasParameters && spawn.parameters.flags == Effects::kApplyColour, "with the colour flag and the bits it does not know dropped");
    CHECK_MSG(spawn.position == glm::vec3(1.0f, 2.0f, 3.0f) && spawn.parameters.colour == glm::vec4(0.25f, 0.5f, 0.75f, 0.5f), "at the position and with the colour that were handed");
}


// A part whose flag is not set is not applied, whatever the rest of the record holds: the record is read by flag, so a field a caller did not mean is the prefab's own.
void testAPartWhoseFlagIsNotSetIsNotApplied() {
    TempFile file("test_feedback_flags_unset.prefab");
    writeSparkPrefab(file.path, RootScript::None);
    World world;
    struct Case { uint32_t flags; bool colour, count, lifetime; const char* what; };
    const Case cases[] = {
        {Effects::kApplyColour, true, false, false, "only the colour's flag: the counts and the lifetime are the prefab's"},
        {Effects::kApplyCountScale, false, true, false, "only the count's flag: the colours and the lifetime are the prefab's"},
        {Effects::kApplyLifetime, false, false, true, "only the lifetime's flag: the colours and the counts are the prefab's"},
    };
    for (const Case& c : cases) {
        Effects::Parameters parameters;
        parameters.flags = c.flags;
        parameters.colour = glm::vec4(0.25f, 0.5f, 0.75f, 0.5f);
        parameters.countScale = 0.5f;
        parameters.lifetime = 3.0f;
        const entt::entity root = Effects::Play(world.registry, file.path, glm::vec3(0.0f), &parameters);
        CHECK_MSG(root != entt::null, std::string("made: ") + c.what);
        if (root == entt::null) continue;
        const auto& emitter = world.registry.get<ParticleEmitterComponent>(root);
        const bool tinted = emitter.startColor.x == 0.25f;
        const bool scaled = emitter.maxParticles == 50;
        const bool timed = world.registry.all_of<ScriptComponent>(root);
        CHECK_MSG(tinted == c.colour && scaled == c.count && timed == c.lifetime, c.what);
    }
}

// The script a lifetime is made of is a function of its context, and a context a host built wrongly is nothing: no data block, no world block or no destroy call, and it returns.
void testTheLifetimeScriptDoesNothingWithAContextThatLacksWhatItNeeds() {
    registerBuiltIns();
    const auto* entry = ScriptRegistry::Get().Find(Effects::kTimedDestroyScript);
    CHECK(entry != nullptr && entry->update != nullptr);
    if (entry == nullptr || entry->update == nullptr) return;
    World world;
    ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(world.registry, nullptr, nullptr);

    SupersonicScriptContext empty{};
    entry->update(&empty);   // nothing at all
    SupersonicScriptContext noWorld{};
    noWorld.data = &blocks.data;
    entry->update(&noWorld);   // a data block and no world block
    SupersonicScriptWorld noDestroy = blocks.world;
    noDestroy.destroyEntity = nullptr;
    SupersonicScriptContext noCall{};
    noCall.data = &blocks.data;
    noCall.world = &noDestroy;
    entry->update(&noCall);   // a world block with no destroyEntity
    CHECK_MSG(world.registry.valid(world.anchor), "all three came back and nothing was destroyed");
}

// A tick cannot queue more stops than it could have played effects: the 257th is refused, and a refused call is 0.
void testTheStopQueueHoldsExactlyTheSpawnCap() {
    TempFile file("test_feedback_stopcap.prefab");
    writeSparkPrefab(file.path, RootScript::None);
    World world;
    ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(world.registry, nullptr, nullptr);
    const SupersonicScriptEffects& effects = blocks.effects;
    const SupersonicEntity token = effects.playEffect(effects.opaque, file.path.c_str(), nullptr, nullptr);
    ScriptEngine::ApplyPendingCommands(world.registry);
    CHECK(ScriptEngine::EntityOf(world.registry, token) != entt::null);
    int accepted = 0;
    for (int i = 0; i < 300; ++i) accepted += effects.stopEffect(effects.opaque, token);
    CHECK_MSG(accepted == 256, "256 stops are queued in a tick and the rest are refused: " + std::to_string(accepted));
    const ScriptEngine::PendingCommands* queue = world.registry.ctx().find<ScriptEngine::PendingCommands>();
    CHECK_MSG(queue != nullptr && queue->stopEffects.size() == 256u, "and the queue holds exactly the cap");
}

// A queue that exists and is empty is a frame with nothing asked of the cues: the audio system makes no library and no history for it, as for a registry that never had one.
void testAnEmptyCueQueueMakesNoLibraryAndNoHistory() {
    AudioEngine engine(headlessOptions());
    entt::registry registry;
    EntityIds::Attach(registry);
    AudioSystem::Attach(registry, engine);
    PresentationCueQueue::For(registry);
    for (int i = 0; i < 3; ++i) AudioSystem::Update(registry, engine, 0.016f);
    CHECK_MSG(SoundCueLibrary::Find(registry) == nullptr && SoundCueHistories::Find(registry) == nullptr, "nothing was made for an empty queue");
}

// A sound a queued cue starts is in the Sfx group, as a source's default is: pausing that group freezes it and pausing another does not.
void testAQueuedCueSoundsInTheSfxGroup() {
    AudioEngine engine(headlessOptions());
    CHECK(engine.AddClip("generated:a", sawClip(48000)) != nullptr);
    entt::registry registry;
    EntityIds::Attach(registry);
    AudioSystem::Attach(registry, engine);
    SoundCueLibrary::For(registry).Insert("sfx.cue", R"({"Clips": ["generated:a"]})");
    PresentationCueQueue::For(registry).requests.push_back({"sfx.cue", glm::vec3(0.0f), 1, 1, false});
    AudioSystem::Update(registry, engine, 0.0f);
    const PresentationCueQueue* queue = PresentationCueQueue::Find(registry);
    CHECK(queue != nullptr && queue->played.size() == 1u);
    if (queue == nullptr || queue->played.size() != 1u) return;
    const AudioEngine::VoiceId voice = queue->played[0].voice;

    engine.PumpHeadless(4800);
    const double started = engine.VoicePositionSeconds(voice);
    CHECK_MSG(started > 0.09, "it plays: " + std::to_string(started));
    engine.SetGroupPaused(AudioGroups::Music, true, 0.0f);
    engine.PumpHeadless(4800);
    const double afterMusic = engine.VoicePositionSeconds(voice);
    CHECK_MSG(afterMusic > started + 0.09, "pausing the Music group does not touch it");
    engine.SetGroupPaused(AudioGroups::Sfx, true, 0.0f);
    engine.PumpHeadless(4800);
    engine.PumpHeadless(4800);
    CHECK_MSG(engine.VoicePositionSeconds(voice) < afterMusic + 0.02, "pausing the Sfx group freezes it");
}

// The refusal of an effect named by a skeletal event is logged ONCE however many keys name one, and a position that is not a number is the origin: a request never carries a NaN.
void testTheSkeletalRefusalIsLoggedOnceAndANonFinitePositionIsTheOrigin() {
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity entity = registry.create();
    registry.emplace<TransformComponent>(entity).position = glm::vec3(std::numeric_limits<float>::quiet_NaN(), 2.0f, 3.0f);
    EntityIds::Assign(registry, entity);
    auto& events = registry.ctx().emplace<AnimationEvents>();
    const auto add = [&](std::vector<AnimationEvent>& list, const char* name, uint8_t kind) {
        AnimationEvent event;
        event.entity = entity;
        event.kind = kind;
        event.name = name;
        list.push_back(event);
    };
    add(events.skeletal, "cue:assets/audio/step.cue", AnimationEvent::SkeletalKey);
    for (int i = 0; i < 4; ++i) add(events.skeletal, "fx:assets/prefabs/Dust.prefab", AnimationEvent::SkeletalKey);
    Log::Clear();
    AnimationFeedback::DispatchSkeletal(registry);
    size_t refusals = 0;
    for (const Log::Entry& entry : Log::Snapshot()) refusals += entry.category == "AnimationFeedback" && entry.level == Log::Level::Warning ? 1u : 0u;
    PresentationCueQueue* queue = PresentationCueQueue::Find(registry);
    CHECK_MSG(queue != nullptr && queue->refusedEffects == 4u, "four effects were refused");
    CHECK_MSG(refusals == 1u, "and the log says so once: " + std::to_string(refusals));
    CHECK_MSG(queue != nullptr && queue->requests.size() == 1u && queue->requests[0].position == glm::vec3(0.0f), "the cue of an entity whose position is NaN is heard from the origin");

    // A sprite cue is the same: its position is finite whatever the transform said. An entry of the Finished kind names nothing, whatever text it carries.
    add(events.sprite, "cue:assets/audio/other.cue", AnimationEvent::SpriteFrame);
    add(events.sprite, "cue:assets/audio/not_a_key.cue", AnimationEvent::SpriteFinished);
    add(events.sprite, "fx:assets/prefabs/NotAKey.prefab", AnimationEvent::SpriteFinished);
    AnimationFeedback::DispatchSprite(registry, 7);
    CHECK_MSG(queue != nullptr && queue->requests.size() == 2u && queue->requests[1].cue == "assets/audio/other.cue" && queue->requests[1].position == glm::vec3(0.0f),
              "the sprite cue of that entity is heard from the origin too, and the two Finished entries made nothing");
    CHECK_MSG(registry.ctx().find<ScriptEngine::PendingCommands>() == nullptr, "no effect was queued by a Finished entry");
}


// Two stops of one effect in one tick are applied once (each effect once, in id order): the second would be refused by the first's end all the same, and the proof that it is not
// even tried is the log of a root whose own script ends it, which says so once.
void testTwoQueuedStopsOfOneEffectAreAppliedOnce() {
    TempFile file("test_feedback_stoponce.prefab");
    writeSparkPrefab(file.path, RootScript::Other);
    World world;
    ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(world.registry, nullptr, nullptr);
    const SupersonicScriptEffects& effects = blocks.effects;
    const SupersonicEntity token = effects.playEffect(effects.opaque, file.path.c_str(), nullptr, nullptr);
    ScriptEngine::ApplyPendingCommands(world.registry);
    CHECK(ScriptEngine::EntityOf(world.registry, token) != entt::null);
    for (int i = 0; i < 3; ++i) CHECK_EQ(effects.stopEffect(effects.opaque, token), 1);
    Log::Clear();
    ScriptEngine::ApplyPendingCommands(world.registry);
    size_t warnings = 0;
    for (const Log::Entry& entry : Log::Snapshot()) warnings += entry.category == "Effects" && entry.level == Log::Level::Warning ? 1u : 0u;
    CHECK_MSG(warnings == 1u, "three stops of one effect are one stop: " + std::to_string(warnings));
}

// How many entries of a script's state carry `name`.
size_t entriesNamed(const ScriptComponent& script, const char* name) {
    size_t n = 0;
    for (const auto& entry : script.state) n += entry.first == name ? 1u : 0u;
    return n;
}

void testASpriteEffectThatIsRefusedIsSaidOncePerPassAndAnEventWhoseEntityIsGoneIsDropped() {
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity entity = registry.create();
    registry.emplace<TransformComponent>(entity);
    EntityIds::Assign(registry, entity);
    const entt::entity gone = registry.create();
    registry.destroy(gone);
    // The spawn cap is used up: every effect this pass asks for is refused.
    for (int i = 0; i < 256; ++i) CHECK(ScriptEngine::QueueEffect(registry, "tests/no/such/effect.prefab", glm::vec3(0.0f), nullptr) != SUPERSONIC_ENTITY_NONE);
    auto& events = registry.ctx().emplace<AnimationEvents>();
    const auto sprite = [&](entt::entity target, const char* name) {
        AnimationEvent event;
        event.entity = target;
        event.kind = AnimationEvent::SpriteFrame;
        event.name = name;
        events.sprite.push_back(event);
    };
    sprite(entity, "fx:one.prefab");
    sprite(entity, "fx:two.prefab");
    sprite(entity, "fx:three.prefab");
    sprite(gone, "fx:four.prefab");
    sprite(gone, "cue:gone.cue");
    Log::Clear();
    AnimationFeedback::DispatchSprite(registry, 7);
    CHECK_MSG(warningsOf("AnimationFeedback") == 1u, "three refused effects in one pass are one line: " + std::to_string(warningsOf("AnimationFeedback")));
    const PresentationCueQueue* queue = PresentationCueQueue::Find(registry);
    CHECK_MSG(queue == nullptr || queue->requests.empty(), "and an event whose entity is gone queued no cue");
    AnimationFeedback::DispatchSprite(registry, 8);
    CHECK_MSG(warningsOf("AnimationFeedback") == 2u, "the next pass says it again, once");
}

void testTheQueueNamesNoEffectItCannotMakeAndAFailedEffectIsNotCounted() {
    const glm::vec3 at(0.0f);
    {
        entt::registry registry;
        CHECK_MSG(ScriptEngine::QueueEffect(registry, "", at, nullptr) == SUPERSONIC_ENTITY_NONE, "an empty path names no effect");
        const auto* queue = registry.ctx().find<ScriptEngine::PendingCommands>();
        CHECK_MSG(queue == nullptr || queue->spawns.empty(), "and queues nothing");
        CHECK_MSG(ScriptEngine::QueueEffect(registry, nullptr, at, nullptr) == SUPERSONIC_ENTITY_NONE, "nor does no path at all");
    }
    {
        entt::registry spent;
        EntityIds::Attach(spent);
        const entt::entity last = spent.create();
        CHECK_MSG(EntityIds::AssignExact(spent, last, EntityIds::kMax), "(premise: the last id is taken, so none is left)");
        CHECK_MSG(ScriptEngine::QueueEffect(spent, "tests/no/such/effect.prefab", at, nullptr) == SUPERSONIC_ENTITY_NONE, "with no id left an effect cannot be named");
        const auto* queue = spent.ctx().find<ScriptEngine::PendingCommands>();
        CHECK_MSG(queue == nullptr || queue->spawns.empty(), "and none is queued");
    }
    {
        TempFile file("test_feedback_counted.prefab");
        writeSparkPrefab(file.path, RootScript::None);
        entt::registry registry;
        Effects::Parameters nothing;
        CHECK(ScriptEngine::QueueEffect(registry, "tests/no/such/effect.prefab", at, &nothing) != SUPERSONIC_ENTITY_NONE);
        CHECK(ScriptEngine::QueueEffect(registry, file.path.c_str(), at, &nothing) != SUPERSONIC_ENTITY_NONE);
        CHECK(ScriptEngine::QueueEffect(registry, "tests/no/other/effect.prefab", at, &nothing) != SUPERSONIC_ENTITY_NONE);
        size_t spawned = 99, destroyed = 99;
        ScriptEngine::ApplyPendingCommands(registry, &spawned, &destroyed);
        CHECK_MSG(spawned == 1u && destroyed == 0u, "of three effects one could be made, and one is what is counted: " + std::to_string(spawned));
    }
}

void testAMissingOrRefusedCueIsSaidOnceInTheLogAndNotAgain() {
    entt::registry registry;
    SoundCueLibrary& library = SoundCueLibrary::For(registry);
    Log::Clear();
    CHECK(library.Acquire("tests/no/such/file.cue") == nullptr);
    CHECK_MSG(warningsOf("SoundCue") == 1u, "a cue file that is not there is one line: " + std::to_string(warningsOf("SoundCue")));
    CHECK(library.Acquire("tests/no/such/file.cue") == nullptr);
    CHECK_MSG(warningsOf("SoundCue") == 1u, "and is not said again by a source that asks every frame");
    CHECK(library.Insert("refused.cue", "[]") == nullptr);
    CHECK_MSG(warningsOf("SoundCue") == 2u, "a cue that is refused is one line");
    CHECK(library.Insert("fine.cue", R"({"Clips": ["a.wav"]})") != nullptr);
    CHECK_MSG(warningsOf("SoundCue") == 2u, "and one that is fine says nothing");
}

void testAStopThatEndsItSoonerRewritesTheEndAndNeverAddsASecondEntry() {
    TempFile file("test_feedback_stop_sooner.prefab");
    writeSparkPrefab(file.path, RootScript::None);
    World world;
    const entt::entity root = Effects::Play(world.registry, file.path, glm::vec3(0.0f));
    CHECK(root != entt::null);
    if (root == entt::null) return;
    const Spark spark = findSpark(world.registry);
    if (spark.root == entt::null || spark.child == entt::null) return;
    CHECK(Effects::Stop(world.registry, root));
    const auto& script = world.registry.get<ScriptComponent>(root);
    CHECK_EQ(entriesNamed(script, Effects::kEndAtState), size_t{1});
    // Its particles turn out shorter lived than they were (an edit, a swap): a second stop ends it sooner, in the entry the first one made.
    world.registry.get<ParticleEmitterComponent>(spark.root).particleLifetime = 0.5f;
    world.registry.get<ParticleEmitterComponent>(spark.child).particleLifetime = 0.5f;
    for (int i = 0; i < 15; ++i) world.tick();
    CHECK(Effects::Stop(world.registry, root));
    CHECK_MSG(entriesNamed(world.registry.get<ScriptComponent>(root), Effects::kEndAtState) == 1u, "one end, rewritten, not a second one beside it");
    CHECK_EQ(goneOnTick(world, root, kStep, 400), 30);
}

void testAStopWithNoRoomInTheScriptsStateWritesNothingAndSaysSo() {
    TempFile file("test_feedback_stop_full.prefab");
    writeSparkPrefab(file.path, RootScript::TimedDestroy);
    World world;
    const entt::entity root = Effects::Play(world.registry, file.path, glm::vec3(0.0f));
    CHECK(root != entt::null);
    if (root == entt::null) return;
    auto& script = world.registry.get<ScriptComponent>(root);
    for (int i = 0; i < 32; ++i) script.state.emplace_back("other" + std::to_string(i), 0.0f);
    CHECK_MSG(!Effects::Stop(world.registry, root), "no room for the end the stop would write is a stop that did not end the effect");
    CHECK_MSG(world.registry.get<ScriptComponent>(root).state.size() == 32u, "and the script's state is as the engine's own cap leaves it");
    CHECK_MSG(entriesNamed(world.registry.get<ScriptComponent>(root), Effects::kEndAtState) == 0u, "with no end written");
    // The same stop on a script with room for one more succeeds.
    World roomy;
    const entt::entity second = Effects::Play(roomy.registry, file.path, glm::vec3(0.0f));
    CHECK(second != entt::null);
    if (second == entt::null) return;
    auto& other = roomy.registry.get<ScriptComponent>(second);
    for (int i = 0; i < 31; ++i) other.state.emplace_back("other" + std::to_string(i), 0.0f);
    CHECK_MSG(Effects::Stop(roomy.registry, second) && roomy.registry.get<ScriptComponent>(second).state.size() == 32u, "a thirty-second entry is the last one the cap allows");
}

void testALifetimeIsWrittenForARootWhoseScriptHasNoneAndNothingIsMadeForAMissingPrefab() {
    TempFile file("test_feedback_noparam.prefab");
    writeSparkPrefab(file.path, RootScript::TimedDestroy, true, false);
    World world;
    Effects::Parameters life;
    life.flags = Effects::kApplyLifetime;
    life.lifetime = 0.25f;
    const entt::entity root = Effects::Play(world.registry, file.path, glm::vec3(0.0f), &life);
    CHECK(root != entt::null);
    if (root == entt::null) return;
    const auto& script = world.registry.get<ScriptComponent>(root);
    CHECK_MSG(script.parameters.size() == 1u && script.parameters[0].first == Effects::kLifetimeParameter && script.parameters[0].second == 0.25f,
              "a lifetime script authored with no Lifetime is given the one asked for");
    CHECK_EQ(goneOnTick(world, root, kStep, 100), 15);

    // A prefab that is not there, with every parameter asked for: nothing is made, and nothing is written to the entity it did not make.
    World missing;
    const size_t entitiesBefore = missing.entityCount();
    Effects::Parameters everything;
    everything.flags = Effects::kApplyColour | Effects::kApplyCountScale | Effects::kApplyLifetime;
    everything.colour = glm::vec4(1.0f, 0.0f, 0.0f, 1.0f);
    everything.countScale = 2.0f;
    everything.lifetime = 1.0f;
    std::string message;
    CHECK(Effects::Play(missing.registry, "tests/no/such/effect.prefab", glm::vec3(0.0f), &everything, EntityIds::kNone, &message) == entt::null);
    size_t scripts = 0;
    for (const auto entity : missing.registry.view<ScriptComponent>()) {
        (void)entity;
        ++scripts;
    }
    CHECK_MSG(scripts == 0u && missing.entityCount() == entitiesBefore, "a prefab that is not there leaves no script and no entity behind it");
}

} // namespace

void runTests() {
    testTheKeyAndTheDrawsAreTheTranscriptionBitForBit();
    testBelowAndLerpAreIntegerAndOnceRounded();
    testWeightsAreIntegerUnitsAndTheEdgesRead();
    testRandomIsTheTranscriptionBitForBit();
    testRandomDependsOnItsFourInputsAndOnNoMemory();
    testAWeightIsHowOftenAClipIsChosenAndAZeroWeightNeverIs();
    testNoRepeatIsTheTranscriptionAndNeverRepeatsWhenAnotherCanPlay();
    testShuffleIsTheTranscriptionAndEveryRoundIsEveryClipOnce();
    testAShuffleOnlyReadsTheCuesOwnPlayCountNotTheMomentOrTheCaller();
    testACuePlaysNothingWhenItHasNothingToPlayAndLeavesItsHistoryAlone();
    testCooldownSilencesTheCueUntilItsSecondsHavePassed();
    testTheRangesAreWhereTheyAreAndADegenerateRangeIsExact();
    testACueNeverTouchesASimulationStreamOrTheHash();
    testACueFileIsReadFieldByField();
    testACueThatCannotBeUsedIsRefusedWithAReason();
    testTheLibraryReadsACueOnceRemembersAFailureAndReadsAgainWhenForgotten();
    testACueSourcePlaysTheClipItsCueChoosesAndNotItsOwnFile();
    testALoopingCueSourceKeepsItsVoiceAndAChangedCueStartsAnother();
    testAOneShotCueSourcePlaysOnceAndAgainWhenToldTo();
    testASourcesStartIsTheCuesDrawForTheFrameTheEntityAndItsOwnStartNumber();
    testARefusedStartLeavesTheCuesMemoryOfTheStartsThatSounded();
    testAPlainSourceThatPlayedThroughSoundsWhenItIsGivenACue();
    testAOneShotCueSourceTheCapRefusedIsOverAndAsksNoMore();
    testTheCuesVariationIsSpreadOverSourcesAndOverRestartsAndIsTheSameEveryRun();
    testACooldownKeepsASecondSourceQuietUntilItsSecondsPass();
    testACueSourceIsHeardAtTheCuesVolumeAndPitchTimesItsOwn();
    testACueSourceNeverTouchesTheHashTheLedgerOrASimulationStream();
    testAnEditedCueFileIsHeardAfterReloadClipAndARetryReadsAFileThatAppeared();
    testTheInspectorsCueFieldIsAppliedOnEnterOrWhenLeftAndNotAtEveryKey();
    testTheInspectorsRetryLoadClearsTheFailureAndMakesTheCueBeReadAgain();
    testTheHudComponentsOfOneEntityShareNoWidgetIdAndLeavingABoxChangesNothing();
    testATimedEffectEndsOnTheSameTickAndHashesTheSameAtEveryFrameCadence();
    testARenamedCueFileIsFollowedByTheSourcesThatNameIt();
    testScaleCountRoundsHalfUpHasAFloorOfOneAndReadsNonsenseAsNoScale();
    testStopTicksIsTheCeilingOfTheLongestParticleLifetimeInTicks();
    testPlayMakesTheEffectWhereItIsAskedAsAuthoredAndWithTheIdItWasGiven();
    testColourTintsEveryEmitterAndScalesItsAlphas();
    testCountScaleScalesCapacityRateAndEveryBurst();
    testALifetimeGivesTheRootTheLifetimeScriptAndEndsItOnTheNthTick();
    testStopEndsAnEffectAfterItsLongestParticleLifetimeAndStopsItsEmitters();
    testAClockWithNoUsableStepIsReadAsTheDefaultTickByPlayAndStop();
    testTheQueuedPlayMakesTheEffectAtTheEndOfTheTickAndItsTokenNamesIt();
    testTheQueuedStopEndsTheEffectAndTwoStopsAreOneInEveryOrder();
    testAnEventNameIsAPrefixAndAPathOrNothing();
    testAnEventWithNoPrefixAndAnEmptyListDoNothingAtAll();
    testASpriteFxEventMakesTheEffectOnTheTickItFiresAtTheEntitysWorldPosition();
    testASpriteFxEventInAHeldTickAndAMissingPrefabMakeNothing();
    testASpriteCueEventQueuesARequestWithTheTickTheKeyAndTheWorldPosition();
    testTheQueueIsBoundedAndRefusesWhatItCannotHold();
    testASkeletalCueIsAFrameRequestAndASkeletalEffectIsRefusedOnce();
    testTheAudioSystemPlaysAQueuedCueFromWhereItFiredAndTouchesNoHashOrLedger();
    testAQueuedCueFromAClipUsesTheAudioSystemsFrameCountAndTwoInOneTickDiffer();
    testAQueuedCueIsHeardFromWhereItFiredAndACooldownKeepsTheSecondQuiet();
    testThreeSoundsOfOneCueAndKeyInOneDrainAreOrdinalsZeroOneAndTwo();
    testASpriteCuesVariantIsTheTicksOwnWhateverNumberOfTicksAFrameBatched();
    testAUsableClockStepThatIsNotTheDefaultIsTheOneStopCountsIn();
    testTheDrainsOrdinalIsPerCueKeyClockAndTickAndNothingWider();
    testASoundTheEngineRefusesLeavesTheCuesMemoryAsItWas();
    testTheEffectsBlockQueuesOnlyTheFlagsThisEngineKnows();
    testAPartWhoseFlagIsNotSetIsNotApplied();
    testTheLifetimeScriptDoesNothingWithAContextThatLacksWhatItNeeds();
    testTheStopQueueHoldsExactlyTheSpawnCap();
    testAnEmptyCueQueueMakesNoLibraryAndNoHistory();
    testAQueuedCueSoundsInTheSfxGroup();
    testTheSkeletalRefusalIsLoggedOnceAndANonFinitePositionIsTheOrigin();
    testTwoQueuedStopsOfOneEffectAreAppliedOnce();
    testASpriteEffectThatIsRefusedIsSaidOncePerPassAndAnEventWhoseEntityIsGoneIsDropped();
    testTheQueueNamesNoEffectItCannotMakeAndAFailedEffectIsNotCounted();
    testAMissingOrRefusedCueIsSaidOnceInTheLogAndNotAgain();
    testAStopThatEndsItSoonerRewritesTheEndAndNeverAddsASecondEntry();
    testAStopWithNoRoomInTheScriptsStateWritesNothingAndSaysSo();
    testALifetimeIsWrittenForARootWhoseScriptHasNoneAndNothingIsMadeForAMissingPrefab();
    testLifetimeTicksRoundsToTheNearestTickAndHasAFloorOfOne();
    testLifetimeTicksReadsNonsenseAsOneTickAndCapsTheLongest();
    testTheScriptIsRegisteredWithTheOtherBuiltIns();
    testAnEntityIsGoneOnExactlyTheNthTickAtEveryStep();
    testAMissingParameterLivesTheDefaultSecondAndTheOthersAreNotTouched();
    testOnlyTheTicksTheScriptRunsAreCounted();
    testTheEndDoesNotReadTheClockOrTheFrame();
    testEndAtShortensAndNeverLengthens();
    testTheCountIsHashedStateSoAReplayAndACorruptionAreSeen();
}

TEST_MAIN("test_feedback", 20814)
