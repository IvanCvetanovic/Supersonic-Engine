// Feedback and juice (S27): the lifetime of an effect, the presentation random stream, the sound cue, the effect
// API and the glue from animation events.
//
// The first claim held here is the one a picture would never show: an effect is a set of ordinary entities, the
// state hash walks every one of them, so the TICK an effect ends on is simulation state. The built-in
// TimedDestroyScript counts it in its own (hashed) script state, one per run of the script, and ends the entity on
// exactly the Nth; a frame rate, a switched-off entity or a held world can not move it.

#include "TestHarness.hpp"

#include "core/Activation.hpp"
#include "core/Components.hpp"
#include "core/EntityIds.hpp"
#include "core/Effects.hpp"
#include "core/ScriptEngine.hpp"
#include "core/ScriptRegistry.hpp"
#include "core/SimulationClock.hpp"
#include "core/StateHash.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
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

} // namespace

void runTests() {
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

TEST_MAIN("test_feedback", 443)
