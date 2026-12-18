// Feedback and juice (S27): the lifetime of an effect, the presentation random stream, the sound cue, the effect
// API and the glue from animation events.
//
// The first claim held here is the one a picture would never show: an effect is a set of ordinary entities, the
// state hash walks every one of them, so the TICK an effect ends on is simulation state. The built-in
// TimedDestroyScript counts it in its own (hashed) script state, one per run of the script, and ends the entity on
// exactly the Nth; a frame rate, a switched-off entity or a held world can not move it.

#include "TestHarness.hpp"

#include "core/Activation.hpp"
#include "core/AssetRepointer.hpp"
#include "core/AudioEngine.hpp"
#include "core/AudioLedger.hpp"
#include "core/AudioSystem.hpp"
#include "core/Components.hpp"
#include "core/PresentationRandom.hpp"
#include "core/RandomService.hpp"
#include "core/SoundCue.hpp"
#include "core/EntityIds.hpp"
#include "core/Effects.hpp"
#include "core/ScriptEngine.hpp"
#include "core/ScriptRegistry.hpp"
#include "core/SimulationClock.hpp"
#include "core/StateHash.hpp"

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
    };
    for (const auto& row : bad) {
        SoundCue cue;
        cue.volumeMin = 0.123f;   // an untouched output on a refusal
        std::string error;
        CHECK_MSG(!SoundCue::Parse(row.text, "bad.cue", cue, error), std::string("refused: ") + row.why);
        CHECK_MSG(!error.empty(), std::string("with a reason: ") + row.why);
        CHECK_MSG(cue.volumeMin == 0.123f && cue.clips.empty(), std::string("and the output left as it was: ") + row.why);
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

    // Taking the cue away hands the source back to its own file.
    source.failedToLoad = false;
    source.cue.clear();
    source.soundFile = "generated:a";
    AudioSystem::Update(registry, engine, 0.016f);
    CHECK_MSG(pathOfVoice(engine, source) == "generated:a" && source.cueResolved.empty() && source.cueClip.empty(), "without a cue it is the source it was, and forgets the cue");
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
    CHECK_EQ(AudioSystem::ReloadClip(registry, engine, cuePath), size_t{1});
    CHECK_MSG(source.voice == AudioEngine::kInvalidVoice, "an edited cue stops the sound it chose");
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
    testTheCuesVariationIsSpreadOverSourcesAndOverRestartsAndIsTheSameEveryRun();
    testACooldownKeepsASecondSourceQuietUntilItsSecondsPass();
    testACueSourceIsHeardAtTheCuesVolumeAndPitchTimesItsOwn();
    testACueSourceNeverTouchesTheHashTheLedgerOrASimulationStream();
    testAnEditedCueFileIsHeardAfterReloadClipAndARetryReadsAFileThatAppeared();
    testARenamedCueFileIsFollowedByTheSourcesThatNameIt();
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

TEST_MAIN("test_feedback", 19812)
