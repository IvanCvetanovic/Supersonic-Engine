// The event queue (card S6): one place for one part of a game to signal another, delivered in an
// order that depends on nothing the emitters did.
//
// The rules this suite holds, each of which has a way of going wrong that no replay would show until
// it did:
//
//  - ONE TICK LATER. An event emitted during tick T is delivered in tick T+1 and only then, to native
//    layers and scripts alike. Delivering it to the scripts that run after the emitter in the SAME tick
//    would make the result depend on which script ran first, and that is pool order, which depends on
//    how components were added.
//  - A TOTAL ORDER. The delivered list is sorted by (source, target, kind, name, value bits). Sorting by
//    source alone, which the first draft did, leaves two events from one source in emission order, and
//    emission order across scripts is pool order. Events that compare equal are byte-identical, so their
//    relative order cannot be seen.
//  - ONLY INSIDE A TICK. OnUpdate runs once per FRAME, so an event emitted from it would land in pending,
//    which is hashed at the top of the next tick, and WHICH tick delivered it would depend on frame
//    cadence. Emit outside a tick is refused, counted and logged.
//  - BOUNDED, with the overflow counted rather than silent.
//  - A SCENE REPLACEMENT clears what is pending and the first tick after it is told, once, with a
//    synthesized SCENE_LOADED that is derived from the scene generation and so is not state.
//  - PENDING EVENTS ARE IN THE HASH, folded so that emission order is not state; an empty queue adds
//    nothing, so a game that never emits hashes as it did.
//  - THE ABI: a script emits and polls through real blocks; the queue holds raw stable ids and the ABI
//    turns them into tokens only when it hands one over, so a scene-generation bump cannot reach the
//    queue or the hash.
//  - A DESTROYED ENTITY is named by an event whose source no longer exists.
//  - A WORLD HOLD (TimeControl) STOPS THE QUEUE'S CLOCK WITH THE WORLD'S. A held tick skips every script, so
//    the tick that used to move pending to current and clear it would have handed an event to the layers and
//    thrown it away before any script could read it: a script that emitted "boss_dead" and asked for a hold in
//    the same tick (the natural pairing) was never heard by its listeners. A held tick delivers nothing and
//    keeps what is pending; what a layer emits during it joins that; the first tick after the hold delivers
//    all of it, to layers and scripts alike.
//
// SupersonicApp cannot be constructed by a suite, so its two wiring calls (BeginTick after the tick's
// input is settled, EndTick after the queued commands are applied) are exercised here only as the
// functions they call, in the order the app calls them (see tick() below); tools/verify-replay.sh on
// assets/scenes/SignalDemo.scene runs the real ones.

#include "TestHarness.hpp"

#include "core/Components.hpp"
#include "core/EngineLayer.hpp"
#include "core/EntityIds.hpp"
#include "core/EntityLookup.hpp"
#include "core/EventQueue.hpp"
#include "core/LayerStack.hpp"
#include "core/Log.hpp"
#include "core/PlayMode.hpp"
#include "core/SceneSerializer.hpp"
#include "core/ScriptEngine.hpp"
#include "core/ScriptPluginApi.h"
#include "core/ScriptRegistry.hpp"
#include "core/StateHash.hpp"
#include "core/TickPacer.hpp"
#include "core/TimeControl.hpp"
#include "editor/EditHistory.hpp"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <tuple>
#include <vector>

using namespace Supersonic;

namespace {

using Event = EventQueue::Event;

uint32_t bitsOf(float value) {
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}

// The delivery key, written out here and not taken from the implementation: ascending under THIS is
// what the card asks for.
auto keyOf(const Event& e) {
    return std::make_tuple(e.source, e.target, e.kind, e.name, bitsOf(e.value[0]), bitsOf(e.value[1]),
                           bitsOf(e.value[2]), bitsOf(e.value[3]));
}
bool sameEvent(const Event& a, const Event& b) { return std::memcmp(&a, &b, sizeof(Event)) == 0; }
bool sameList(const std::vector<Event>& a, const std::vector<Event>& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (!sameEvent(a[i], b[i])) return false;
    }
    return true;
}
bool ascending(const std::vector<Event>& list) {
    for (size_t i = 1; i < list.size(); ++i) {
        if (!(keyOf(list[i - 1]) <= keyOf(list[i]))) return false;
    }
    return true;
}

Event make(uint32_t kind, uint32_t name, uint64_t source, uint64_t target, float v0 = 0.0f, float v1 = 0.0f,
           float v2 = 0.0f, float v3 = 0.0f) {
    Event e{};
    e.kind = kind;
    e.name = name;
    e.source = source;
    e.target = target;
    e.value[0] = v0; e.value[1] = v1; e.value[2] = v2; e.value[3] = v3;
    return e;
}

size_t logged(const std::string& category, const std::string& needle) {
    size_t n = 0;
    for (const Log::Entry& entry : Log::Snapshot()) {
        if (entry.category == category && entry.message.find(needle) != std::string::npos) ++n;
    }
    return n;
}

// A native layer that emits and reads, the way a game's own layer would.
struct ProbeLayer : EngineLayer {
    std::vector<Event> toEmit;                 // emitted from OnFixedUpdate
    std::vector<Event> emitInUpdate;           // emitted from OnUpdate (a frame path)
    std::vector<Event> sawInFixedUpdate;       // what Current() held there
    std::vector<Event> sawInUpdate;            // and in OnUpdate
    bool lastEmitResult{true};
    const char* Name() const override { return "ProbeLayer"; }
    void OnFixedUpdate(entt::registry& registry, float) override {
        sawInFixedUpdate = EventQueue::Current(registry);
        for (const Event& e : toEmit) lastEmitResult = EventQueue::Emit(registry, e);
    }
    void OnUpdate(entt::registry& registry, float) override {
        sawInUpdate = EventQueue::Current(registry);
        for (const Event& e : emitInUpdate) lastEmitResult = EventQueue::Emit(registry, e);
    }
};

// One tick in the order SupersonicApp runs it: the queue's BeginTick after the tick's input is
// settled, the native layers, the script pass, the commands the scripts queued, then EndTick.
void tick(entt::registry& registry, LayerStack* layers = nullptr) {
    EventQueue::BeginTick(registry);
    if (layers != nullptr) layers->FixedUpdate(registry, 1.0f / 60.0f);
    ScriptEngine::Update(registry, 1.0f / 60.0f);
    ScriptEngine::ApplyPendingCommands(registry);
    EventQueue::EndTick(registry);
}

// A tick driven by the REAL pacer and the real dial, in the order SupersonicApp::Run runs it: the pacer's plan,
// the queue's BeginTick told whether the tick is held, the layers, the script pass only when the plan runs
// scripts, the commands, the queue's EndTick. One frame of exactly one tick each time.
struct HoldRig {
    TimeControl& time;
    TickPacer pacer;
    explicit HoldRig(entt::registry& registry) : time(TimeControl::Get(registry)) {}

    TimeControl::TickPlan Tick(entt::registry& registry, LayerStack& layers) {
        pacer.BeginFrame(time, 1.0f / 60.0f, 1.0f / 60.0f);
        TimeControl::TickPlan plan;
        while (pacer.NextTick()) {
            plan = pacer.BeginTick();
            EventQueue::BeginTick(registry, plan.held);
            layers.FixedUpdate(registry, 1.0f / 60.0f);
            if (plan.runScripts) ScriptEngine::Update(registry, 1.0f / 60.0f);
            ScriptEngine::ApplyPendingCommands(registry);
            EventQueue::EndTick(registry);
            pacer.EndTick();
        }
        pacer.EndFrame();
        return plan;
    }
};

entt::entity makeEntity(entt::registry& registry, const std::string& name) {
    const entt::entity entity = registry.create();
    registry.emplace<TagComponent>(entity, name);
    registry.emplace<TransformComponent>(entity);
    return entity;
}

entt::entity addScript(entt::registry& registry, const char* script) {
    const entt::entity entity = registry.create();
    registry.emplace<TransformComponent>(entity);
    registry.emplace<ScriptComponent>(entity).scriptName = script;
    return entity;
}

// --- script probes ---------------------------------------------------------------------

SupersonicEntity g_sourceToken = 0;       // the entity events are said to come from
SupersonicEntity g_targetToken = 0;
std::vector<SupersonicEvent> g_polled;    // what a poller saw this tick, in delivery order
int g_pollerCount = -1;
std::vector<int> g_ranOrder;

void emitDoorOpened(SupersonicScriptContext* ctx) {
    const float value[4] = {7.5f, 0.0f, 0.0f, 0.0f};
    ctx->events->emit(ctx->events->opaque, "door_opened", ctx->entityId, 0, value);
}

// Three emitters for the order case. Two of them use the SAME source token.
void emitA(SupersonicScriptContext* ctx) {
    g_ranOrder.push_back(1);
    const float value[4] = {1.0f, 0.0f, 0.0f, 0.0f};
    ctx->events->emit(ctx->events->opaque, "alpha", g_sourceToken, g_targetToken, value);
}
void emitB(SupersonicScriptContext* ctx) {
    g_ranOrder.push_back(2);
    const float value[4] = {2.0f, 0.0f, 0.0f, 0.0f};
    ctx->events->emit(ctx->events->opaque, "beta", g_sourceToken, 0, value);
}
void emitC(SupersonicScriptContext* ctx) {
    g_ranOrder.push_back(3);
    const float value[4] = {3.0f, 4.0f, 5.0f, 6.0f};
    ctx->events->emit(ctx->events->opaque, "alpha", ctx->entityId, g_sourceToken, value);
}

// Emits "boss_dead" and asks the engine for a hold of g_holdTicks ticks, once: the natural pairing, in one tick.
int g_holdTicks = 0;
bool g_holdAsked = false;
void emitBossDeadAndHold(SupersonicScriptContext* ctx) {
    if (g_holdAsked) return;
    g_holdAsked = true;
    const float value[4] = {9.0f, 0.0f, 0.0f, 0.0f};
    ctx->events->emit(ctx->events->opaque, "boss_dead", ctx->entityId, 0, value);
    ctx->timeControl->requestWorldHold(ctx->timeControl->opaque, g_holdTicks);
}

void poller(SupersonicScriptContext* ctx) {
    g_pollerCount = ctx->events->count(ctx->events->opaque);
    g_polled.clear();
    for (int i = 0; i < g_pollerCount; ++i) {
        SupersonicEvent event{};
        if (ctx->events->at(ctx->events->opaque, i, &event)) g_polled.push_back(event);
    }
}

void destroyTarget(SupersonicScriptContext* ctx) {
    ctx->world->destroyEntity(ctx->world->opaque, g_targetToken);
}

// Destroys every token in g_destroyList, in the list's order: the queue order of a destroy-heavy script.
std::vector<SupersonicEntity> g_destroyList;
void destroyMany(SupersonicScriptContext* ctx) {
    for (const SupersonicEntity token : g_destroyList) ctx->world->destroyEntity(ctx->world->opaque, token);
}

void registerProbes() {
    auto& scripts = ScriptRegistry::Get();
    scripts.Register("EvDoorOpened", &emitDoorOpened, ScriptRegistry::Origin::Plugin);
    scripts.Register("EvEmitA", &emitA, ScriptRegistry::Origin::Plugin);
    scripts.Register("EvEmitB", &emitB, ScriptRegistry::Origin::Plugin);
    scripts.Register("EvEmitC", &emitC, ScriptRegistry::Origin::Plugin);
    scripts.Register("EvPoller", &poller, ScriptRegistry::Origin::Plugin);
    scripts.Register("EvEmitAndHold", &emitBossDeadAndHold, ScriptRegistry::Origin::Plugin);
    scripts.Register("EvDestroyTarget", &destroyTarget, ScriptRegistry::Origin::Plugin);
    scripts.Register("EvDestroyMany", &destroyMany, ScriptRegistry::Origin::Plugin);
}
void forgetProbes() { ScriptRegistry::Get().UnregisterPluginScripts(); }

} // namespace

// --- the queue --------------------------------------------------------------------------

static void testTheRecordIsRawIdsAndTheNameIdIsFnv1a() {
    CHECK_EQ(sizeof(Event), size_t{40});
    CHECK_MSG(sizeof(Event::source) == 8 && sizeof(Event::target) == 8,
              "the queue's record carries 64-bit ids, never a token: a token carries the scene generation");

    // The ABI's numbers are part of what a plugin compiles against.
    CHECK_EQ(SUPERSONIC_EVENT_USER, 0);
    CHECK_EQ(SUPERSONIC_EVENT_ENTITY_DESTROYED, 1);
    CHECK_EQ(SUPERSONIC_EVENT_SCENE_LOADED, 2);
    CHECK_EQ(SUPERSONIC_EVENT_UI_VALUE_CHANGED, 3);   // S14 (script ABI 14.11, provisional): a toggle or a slider changed
    CHECK_EQ(static_cast<uint32_t>(EventQueue::kUser), 0u);
    CHECK_EQ(static_cast<uint32_t>(EventQueue::kEntityDestroyed), 1u);
    CHECK_EQ(static_cast<uint32_t>(EventQueue::kSceneLoaded), 2u);
    CHECK_EQ(static_cast<uint32_t>(EventQueue::kUiValueChanged), 3u);
    CHECK_EQ(static_cast<uint32_t>(EventQueue::kUiValueChanged), static_cast<uint32_t>(SUPERSONIC_EVENT_UI_VALUE_CHANGED));

    // 32-bit FNV-1a over the UTF-8 bytes: the published vectors.
    CHECK_EQ(EventQueue::NameId(""), 0x811C9DC5u);
    CHECK_EQ(EventQueue::NameId("a"), 0xE40C292Cu);
    CHECK_EQ(EventQueue::NameId("foobar"), 0xBF9CF968u);
    CHECK_MSG(EventQueue::NameId("door_opened") != EventQueue::NameId("door_closed"), "and distinct names differ");
    CHECK_MSG(EventQueue::NameId("caf\xC3\xA9") != EventQueue::NameId("cafe"), "bytes, not characters");
}

static void testAnEventEmittedInATickIsVisibleNextTickAndOnlyThen() {
    registerProbes();
    entt::registry registry;
    EntityIds::Attach(registry);
    LayerStack layers;
    auto probeOwner = std::make_unique<ProbeLayer>();
    ProbeLayer* probe = probeOwner.get();
    layers.Push(std::move(probeOwner), registry);
    addScript(registry, "EvPoller");

    const Event sent = make(SUPERSONIC_EVENT_USER, EventQueue::NameId("ping"), 5, 6, 1.0f, 2.0f, 3.0f, 4.0f);

    // Tick T: emitted, and not visible to anything in T - not to the layer, not to the script.
    EventQueue::BeginTick(registry);
    CHECK(EventQueue::InTick(registry));
    CHECK(EventQueue::Emit(registry, sent));
    CHECK_MSG(EventQueue::Current(registry).empty(), "an event emitted in tick T is not visible in tick T");
    layers.FixedUpdate(registry, 1.0f / 60.0f);
    ScriptEngine::Update(registry, 1.0f / 60.0f);
    CHECK_MSG(probe->sawInFixedUpdate.empty() && g_pollerCount == 0, "not to a layer that runs after the emit, and not to a script");
    ScriptEngine::ApplyPendingCommands(registry);
    EventQueue::EndTick(registry);
    CHECK(!EventQueue::InTick(registry));
    CHECK_MSG(EventQueue::Pending(registry).size() == 1, "it waits in pending between the ticks");
    CHECK_MSG(EventQueue::Current(registry).empty(), "and is not current outside a tick");

    // Tick T+1: delivered, the same list to the native layer and to the script.
    g_pollerCount = -1;
    tick(registry, &layers);
    CHECK_MSG(probe->sawInFixedUpdate.size() == 1 && sameEvent(probe->sawInFixedUpdate[0], sent),
              "in tick T+1 the native layer's OnFixedUpdate reads it");
    CHECK_EQ(g_pollerCount, 1);
    CHECK_MSG(g_polled.size() == 1 && g_polled[0].kind == SUPERSONIC_EVENT_USER &&
                  g_polled[0].name == sent.name && g_polled[0].value[0] == 1.0f && g_polled[0].value[3] == 4.0f,
              "and the script reads the same event through the ABI");
    CHECK_MSG(EventQueue::Pending(registry).empty(), "pending was moved, not copied");

    // Tick T+2: gone.
    probe->sawInFixedUpdate = {sent};
    g_pollerCount = -1;
    tick(registry, &layers);
    CHECK_MSG(probe->sawInFixedUpdate.empty() && g_pollerCount == 0, "in tick T+2 it is empty again");
    layers.Update(registry, 1.0f / 60.0f);
    CHECK_MSG(probe->sawInUpdate.empty(), "and a per-frame layer never sees one: Current is cleared at EndTick");
    forgetProbes();
}

static void testAHeldTickDeliversNothingAndTheFirstRealTickDeliversWhatWaited() {
    registerProbes();
    g_holdAsked = false;
    g_holdTicks = 3;
    entt::registry registry;
    EntityIds::Attach(registry);
    LayerStack layers;
    auto probeOwner = std::make_unique<ProbeLayer>();
    ProbeLayer* probe = probeOwner.get();
    layers.Push(std::move(probeOwner), registry);
    addScript(registry, "EvEmitAndHold");
    addScript(registry, "EvPoller");
    HoldRig rig(registry);

    // Tick 1 runs: the script emits "boss_dead" and asks for a hold of 3 ticks.
    g_pollerCount = -1;
    TimeControl::TickPlan plan = rig.Tick(registry, layers);
    CHECK_MSG(!plan.held && g_pollerCount == 0, "tick 1 is a real tick and its poller ran: nothing was delivered yet");
    CHECK_EQ(rig.time.holdTicksRemaining, 3u);
    CHECK_MSG(EventQueue::Pending(registry).size() == 1, "the event waits in pending, as it always does");
    const uint32_t bossDead = EventQueue::NameId("boss_dead");

    // Ticks 2 to 4 are held. A layer emits "menu_opened" in the first of them (layers tick under a hold, and
    // Emit is legal for them), and in none of them is anything delivered: the world's signals wait with the world.
    const Event menu = make(SUPERSONIC_EVENT_USER, EventQueue::NameId("menu_opened"), 0, 0, 1.0f);
    probe->toEmit = {menu};
    g_pollerCount = -1;
    probe->sawInFixedUpdate = {menu};                  // so "empty" below is something the layer wrote
    plan = rig.Tick(registry, layers);
    probe->toEmit.clear();
    CHECK_MSG(plan.held, "tick 2 is held");
    CHECK_MSG(probe->lastEmitResult, "a layer may emit during a held tick: it is a tick");
    CHECK_MSG(probe->sawInFixedUpdate.empty(), "a held tick delivers nothing to the layer that ticks under it");
    CHECK_EQ(g_pollerCount, -1);                       // not run: scripts are skipped while held
    CHECK_MSG(EventQueue::Pending(registry).size() == 2, "what the layer emitted joins what waited");
    for (int heldTick = 3; heldTick <= 4; ++heldTick) {
        probe->sawInFixedUpdate = {menu};
        plan = rig.Tick(registry, layers);
        CHECK_MSG(plan.held && probe->sawInFixedUpdate.empty() && g_pollerCount == -1,
                  "every held tick delivers nothing, and no script runs");
        CHECK_MSG(EventQueue::Pending(registry).size() == 2, "and clears nothing: both events still wait");
        CHECK_MSG(EventQueue::Current(registry).empty(), "Current is empty outside the tick, held or not");
    }
    CHECK_EQ(rig.time.holdTicksRemaining, 0u);

    // Tick 5 is the first real tick after the hold: everything that waited is delivered, sorted by the total
    // key, to the layer and to the script alike, once.
    plan = rig.Tick(registry, layers);
    CHECK_MSG(!plan.held, "the hold covered exactly three ticks");
    CHECK_MSG(probe->sawInFixedUpdate.size() == 2 && ascending(probe->sawInFixedUpdate),
              "the layer reads both events in the total order");
    CHECK_EQ(g_pollerCount, 2);
    bool heardBossDead = false;
    bool heardMenu = false;
    for (const SupersonicEvent& event : g_polled) {
        if (event.name == bossDead && event.value[0] == 9.0f) heardBossDead = true;
        if (event.name == menu.name && event.value[0] == 1.0f) heardMenu = true;
    }
    CHECK_MSG(heardBossDead, "the listener script hears the event emitted in the tick that asked for the hold");
    CHECK_MSG(heardMenu, "and the one a layer emitted while the world was held");
    CHECK_MSG(EventQueue::Pending(registry).empty(), "pending was delivered, not copied");

    // Tick 6: delivered once and gone.
    g_pollerCount = -1;
    rig.Tick(registry, layers);
    CHECK_MSG(probe->sawInFixedUpdate.empty() && g_pollerCount == 0, "and not delivered again");
    forgetProbes();
}

static void testWhatWaitsOutAHoldIsStillInTheHashAndTheRunReproducesItself() {
    // Pending is state and a held tick keeps it: the hash taken mid-hold still sees the event that waits, and
    // two runs of the same hold agree tick for tick.
    registerProbes();
    uint64_t trail[2][6] = {};
    for (int run = 0; run < 2; ++run) {
        g_holdAsked = false;
        g_holdTicks = 3;
        entt::registry registry;
        EntityIds::Attach(registry);
        LayerStack layers;
        addScript(registry, "EvEmitAndHold");
        addScript(registry, "EvPoller");
        HoldRig rig(registry);
        for (int tickNumber = 0; tickNumber < 6; ++tickNumber) {
            trail[run][tickNumber] = StateHash::Compute(registry);   // at the top of the tick, as a checkpoint is
            rig.Tick(registry, layers);
        }
    }
    for (int tickNumber = 0; tickNumber < 6; ++tickNumber) {
        CHECK_MSG(trail[0][tickNumber] == trail[1][tickNumber],
                  "the checkpoint at the top of tick " + std::to_string(tickNumber + 1) + " is the same in both runs");
    }

    // And the hash does read the waiting event: the same moment, with the queue emptied, hashes differently.
    g_holdAsked = false;
    g_holdTicks = 3;
    entt::registry registry;
    EntityIds::Attach(registry);
    LayerStack layers;
    addScript(registry, "EvEmitAndHold");
    HoldRig rig(registry);
    rig.Tick(registry, layers);                         // emits, asks for the hold
    rig.Tick(registry, layers);                         // held: the event is still waiting
    CHECK_EQ(EventQueue::Pending(registry).size(), size_t{1});
    const uint64_t withEvent = StateHash::Compute(registry);
    EventQueue::Clear(registry);
    CHECK_MSG(StateHash::Compute(registry) != withEvent, "an event that waits out a hold is part of the state the hash reads");
    forgetProbes();
}

static void testDeliveryOrderIsATotalOrderWhateverTheEmissionOrder() {
    registerProbes();

    std::vector<std::vector<Event>> delivered;
    std::vector<std::vector<int>> runOrders;
    for (const bool reversedPool : {false, true}) {
        entt::registry registry;
        EntityIds::Attach(registry);
        const entt::entity source = makeEntity(registry, "source");
        const entt::entity target = makeEntity(registry, "target");
        g_sourceToken = ScriptEngine::TokenOf(registry, source);
        g_targetToken = ScriptEngine::TokenOf(registry, target);
        const EntityIds::Id sourceId = EntityIds::Of(registry, source);
        const EntityIds::Id targetId = EntityIds::Of(registry, target);

        // The scripts, created in the opposite order in the second registry: the ScriptComponent pool
        // is the order they run in, and it depends on how components were added. Each is given its id
        // by hand, because an entity that has none is given one when it is first handed to its own
        // script, in the order the scripts run - the S4 rule - and a world restored from a file has them
        // all from the file. (EvEmitC emits with its own id as the source, so that would otherwise differ.)
        const auto addWithId = [&registry](const char* script, EntityIds::Id id) {
            const entt::entity entity = addScript(registry, script);
            CHECK(EntityIds::AssignExact(registry, entity, id));
        };
        if (!reversedPool) { addWithId("EvEmitA", 101); addWithId("EvEmitB", 102); addWithId("EvEmitC", 103); }
        else               { addWithId("EvEmitC", 103); addWithId("EvEmitB", 102); addWithId("EvEmitA", 101); }

        // A native layer emitting with the SAME source as two of the scripts, differing in target,
        // kind, name and value only. Pushed in the same order in both worlds.
        LayerStack layers;
        auto owner = std::make_unique<ProbeLayer>();
        owner->toEmit = {
            make(SUPERSONIC_EVENT_USER, EventQueue::NameId("alpha"), sourceId, targetId, 9.0f),
            make(SUPERSONIC_EVENT_USER, EventQueue::NameId("alpha"), sourceId, targetId, 0.5f),
            make(SUPERSONIC_EVENT_USER, EventQueue::NameId("zeta"), sourceId, targetId, 0.5f),
            make(SUPERSONIC_EVENT_ENTITY_DESTROYED, 0, sourceId, 0),
        };
        layers.Push(std::move(owner), registry);

        g_ranOrder.clear();
        tick(registry, &layers);            // emits
        runOrders.push_back(g_ranOrder);
        EventQueue::BeginTick(registry);    // delivers
        delivered.push_back(EventQueue::Current(registry));
        EventQueue::EndTick(registry);
    }

    CHECK_MSG(runOrders[0] != runOrders[1], "the premise: the scripts ran in a different order in the two worlds");
    CHECK_MSG(delivered[0].size() == 7 && delivered[1].size() == 7, "seven events in each (three scripts, four from the layer)");
    CHECK_MSG(sameList(delivered[0], delivered[1]), "the delivered list is identical element for element");
    CHECK_MSG(ascending(delivered[0]), "and ascending under (source, target, kind, name, value bits)");

    // Two events that differ in nothing but one value bit are still ordered by it.
    entt::registry registry;
    EventQueue::BeginTick(registry);
    CHECK(EventQueue::Emit(registry, make(SUPERSONIC_EVENT_USER, 1, 2, 3, 2.0f)));
    CHECK(EventQueue::Emit(registry, make(SUPERSONIC_EVENT_USER, 1, 2, 3, 1.0f)));
    CHECK(EventQueue::Emit(registry, make(SUPERSONIC_EVENT_USER, 1, 2, 3, -1.0f)));
    EventQueue::EndTick(registry);
    EventQueue::BeginTick(registry);
    const std::vector<Event>& sorted = EventQueue::Current(registry);
    CHECK_MSG(sorted.size() == 3 && ascending(sorted), "the value's bit patterns are part of the key");
    // The order is by BITS, not numerically: that is a rule that can be stated, and any total order will do.
    CHECK_MSG(sorted.size() == 3 && bitsOf(sorted[0].value[0]) < bitsOf(sorted[1].value[0]) &&
                  bitsOf(sorted[1].value[0]) < bitsOf(sorted[2].value[0]),
              "ascending in the bit patterns (so -1.0f, whose sign bit is set, comes last)");
    EventQueue::EndTick(registry);
    forgetProbes();
}

static void testEmitOutsideATickIsRefusedAndCounted() {
    entt::registry registry;
    EntityIds::Attach(registry);
    makeEntity(registry, "world");
    const uint64_t hashBefore = StateHash::Compute(registry);
    const Event e = make(SUPERSONIC_EVENT_USER, 77, 1, 2, 3.0f);

    Log::Clear();
    CHECK_EQ(EventQueue::Dropped(registry), uint64_t{0});

    // Before any tick has begun.
    CHECK_MSG(!EventQueue::Emit(registry, e), "refused before BeginTick");
    CHECK_EQ(EventQueue::Dropped(registry), uint64_t{1});

    // A frame path: a layer's OnUpdate, three times in the one frame.
    LayerStack layers;
    auto owner = std::make_unique<ProbeLayer>();
    ProbeLayer* probe = owner.get();
    probe->emitInUpdate = {e, e, e};
    layers.Push(std::move(owner), registry);
    layers.Update(registry, 1.0f / 60.0f);
    CHECK_MSG(!probe->lastEmitResult, "refused from OnUpdate");
    CHECK_EQ(EventQueue::Dropped(registry), uint64_t{4});
    CHECK_MSG(EventQueue::Pending(registry).empty(), "nothing reached pending");
    CHECK_MSG(StateHash::Compute(registry) == hashBefore, "and the hash did not move");
    CHECK_EQ(logged("EventQueue", "outside a tick"), size_t{1});

    // Inside a tick it works, and the log line is allowed again the next time.
    EventQueue::BeginTick(registry);
    CHECK_MSG(EventQueue::Emit(registry, e), "the same Emit between BeginTick and EndTick succeeds");
    CHECK_EQ(EventQueue::Dropped(registry), uint64_t{4});
    EventQueue::EndTick(registry);
    CHECK_EQ(EventQueue::Pending(registry).size(), size_t{1});

    // After EndTick: refused again, counted, and pending is untouched.
    CHECK_MSG(!EventQueue::Emit(registry, e), "refused after EndTick");
    CHECK_EQ(EventQueue::Dropped(registry), uint64_t{5});
    CHECK_EQ(EventQueue::Pending(registry).size(), size_t{1});
    layers.Update(registry, 1.0f / 60.0f);
    CHECK_EQ(EventQueue::Dropped(registry), uint64_t{8});
    CHECK_MSG(logged("EventQueue", "outside a tick") == 2, "one line per tick boundary, not one per call: the refusals of a frame that ran no tick add none");

    // And through the ABI, from a script that runs outside the tick loop.
    registerProbes();
    entt::registry scripted;
    EntityIds::Attach(scripted);
    addScript(scripted, "EvDoorOpened");
    ScriptEngine::Update(scripted, 1.0f / 60.0f);   // no BeginTick: not a tick
    CHECK_EQ(EventQueue::Dropped(scripted), uint64_t{1});
    CHECK(EventQueue::Pending(scripted).empty());
    forgetProbes();
}

static void testTheQueueIsBoundedAndCountsWhatItDropped() {
    entt::registry registry;
    Log::Clear();
    EventQueue::BeginTick(registry);
    size_t accepted = 0;
    for (uint64_t i = 0; i < EventQueue::kMaxPerTick + 1; ++i) {
        if (EventQueue::Emit(registry, make(SUPERSONIC_EVENT_USER, 1, i, 0))) ++accepted;
    }
    CHECK_EQ(accepted, EventQueue::kMaxPerTick);
    CHECK_EQ(EventQueue::kMaxPerTick, size_t{4096});
    CHECK_EQ(EventQueue::Pending(registry).size(), size_t{4096});
    CHECK_EQ(EventQueue::Dropped(registry), uint64_t{1});
    CHECK_MSG(!EventQueue::Emit(registry, make(SUPERSONIC_EVENT_USER, 1, 99999, 0)), "and it stays full");
    CHECK_MSG(!EventQueue::Emit(registry, make(SUPERSONIC_EVENT_USER, 1, 99998, 0)), "for as many as are sent");
    CHECK_EQ(EventQueue::Dropped(registry), uint64_t{3});
    CHECK_MSG(logged("EventQueue", "full") == 1, "one log line for the tick, not one per drop");
    // The newest are the ones dropped: the oldest 4096 are kept, so which are kept is a function of
    // the order they were emitted in (the one hazard of a game that emits this many).
    CHECK_MSG(EventQueue::Pending(registry).front().source == 0 && EventQueue::Pending(registry).back().source == 4095,
              "the oldest are kept and the newest dropped");
    EventQueue::EndTick(registry);

    // The next tick delivers all 4096 and starts clean.
    EventQueue::BeginTick(registry);
    CHECK_EQ(EventQueue::Current(registry).size(), size_t{4096});
    CHECK_MSG(EventQueue::Pending(registry).empty(), "pending is empty again");
    size_t acceptedAgain = 0;
    for (uint64_t i = 0; i < EventQueue::kMaxPerTick; ++i) {
        if (EventQueue::Emit(registry, make(SUPERSONIC_EVENT_USER, 2, i, 0))) ++acceptedAgain;
    }
    CHECK_MSG(acceptedAgain == EventQueue::kMaxPerTick && EventQueue::Dropped(registry) == 3,
              "the next tick can emit a full queue again and drops nothing");
    EventQueue::EndTick(registry);
    // A drop in a later tick is logged again.
    EventQueue::BeginTick(registry);
    for (uint64_t i = 0; i < EventQueue::kMaxPerTick + 1; ++i) EventQueue::Emit(registry, make(SUPERSONIC_EVENT_USER, 3, i, 0));
    EventQueue::EndTick(registry);
    CHECK_MSG(logged("EventQueue", "full") == 2 && EventQueue::Dropped(registry) == 4, "and counted and logged once more for that tick");
}

static void testASceneReplacementClearsTheQueueAndTheFirstTickSeesSceneLoaded() {
    const auto sceneLoadedCount = [](const std::vector<Event>& list) {
        return std::count_if(list.begin(), list.end(), [](const Event& e) { return e.kind == SUPERSONIC_EVENT_SCENE_LOADED; });
    };

    entt::registry registry;
    EntityIds::Attach(registry);
    CHECK(SceneSerializer::DeserializeFromString(registry,
        R"({"Version": 3, "Scene": "S", "NextEntityId": 2, "Entities": [{"Id": 1, "Tag": "E"}]})").ok);
    const std::string snapshot = SceneSerializer::SerializeSnapshot(registry);

    // A registry that has never loaded a scene has nothing to announce.
    entt::registry never;
    EventQueue::BeginTick(never);
    CHECK_MSG(EventQueue::Current(never).empty(), "no scene was ever loaded, so no SCENE_LOADED");
    EventQueue::EndTick(never);

    // The first tick after the first load is told, exactly once, and FIRST.
    EventQueue::BeginTick(registry);
    CHECK(EventQueue::Emit(registry, make(SUPERSONIC_EVENT_USER, 1, 1, 0)));
    CHECK_MSG(EventQueue::Current(registry).size() == 1 && EventQueue::Current(registry)[0].kind == SUPERSONIC_EVENT_SCENE_LOADED &&
                  EventQueue::Current(registry)[0].source == 0 && EventQueue::Current(registry)[0].target == 0,
              "the first tick delivers exactly one SCENE_LOADED, with no entity in it");
    EventQueue::EndTick(registry);
    EventQueue::BeginTick(registry);
    CHECK_MSG(sceneLoadedCount(EventQueue::Current(registry)) == 0 && EventQueue::Current(registry).size() == 1,
              "a second tick does not repeat it, and delivers what was emitted");
    CHECK(EventQueue::Emit(registry, make(SUPERSONIC_EVENT_USER, 1, 2, 0)));
    EventQueue::EndTick(registry);
    CHECK_EQ(EventQueue::Pending(registry).size(), size_t{1});

    // 1. A load.
    CHECK(SceneSerializer::DeserializeFromString(registry, snapshot).ok);
    CHECK_MSG(EventQueue::Pending(registry).empty(), "pending events are gone after a load");
    EventQueue::BeginTick(registry);
    CHECK_MSG(EventQueue::Current(registry).size() == 1 && sceneLoadedCount(EventQueue::Current(registry)) == 1 &&
                  EventQueue::Current(registry)[0].kind == SUPERSONIC_EVENT_SCENE_LOADED,
              "the first tick after the load delivers exactly one SCENE_LOADED, and nothing from the scene before");
    CHECK(EventQueue::Emit(registry, make(SUPERSONIC_EVENT_USER, 1, 3, 0)));
    EventQueue::EndTick(registry);
    EventQueue::BeginTick(registry);
    CHECK_MSG(sceneLoadedCount(EventQueue::Current(registry)) == 0 && EventQueue::Current(registry).size() == 1, "and not the second");
    EventQueue::EndTick(registry);

    // 2. Two replacements between two ticks are one announcement.
    CHECK(EventQueue::Emit(registry, make(SUPERSONIC_EVENT_USER, 1, 4, 0)) == false);   // not in a tick
    EventQueue::BeginTick(registry);
    CHECK(EventQueue::Emit(registry, make(SUPERSONIC_EVENT_USER, 1, 4, 0)));
    EventQueue::EndTick(registry);
    CHECK(SceneSerializer::DeserializeFromString(registry, snapshot).ok);
    CHECK(SceneSerializer::DeserializeFromString(registry, snapshot).ok);
    CHECK_MSG(EventQueue::Pending(registry).empty(), "cleared");
    EventQueue::BeginTick(registry);
    CHECK_MSG(sceneLoadedCount(EventQueue::Current(registry)) == 1 && EventQueue::Current(registry).size() == 1,
              "two loads before one tick are announced once");
    EventQueue::EndTick(registry);

    // 3. An editor undo restore.
    EditHistory history;
    history.Reset(registry);
    registry.get<TagComponent>(EntityIds::Find(registry, 1)).tag = "Renamed";
    CHECK(history.CommitIfChanged(registry));
    EventQueue::BeginTick(registry);
    CHECK(EventQueue::Emit(registry, make(SUPERSONIC_EVENT_USER, 1, 5, 0)));
    EventQueue::EndTick(registry);
    CHECK(history.Undo(registry));
    CHECK_MSG(EventQueue::Pending(registry).empty(), "pending events are gone after an undo restore");
    EventQueue::BeginTick(registry);
    CHECK_MSG(sceneLoadedCount(EventQueue::Current(registry)) == 1 && EventQueue::Current(registry).size() == 1, "and the next tick is told");
    EventQueue::EndTick(registry);

    // 4. Stop after Play.
    PlayMode play;
    CHECK(play.Play(registry).ok);
    EventQueue::BeginTick(registry);
    CHECK(EventQueue::Emit(registry, make(SUPERSONIC_EVENT_USER, 1, 6, 0)));
    EventQueue::EndTick(registry);
    CHECK(play.Stop(registry).ok);
    CHECK_MSG(EventQueue::Pending(registry).empty(), "pending events are gone after Stop");
    EventQueue::BeginTick(registry);
    CHECK_MSG(sceneLoadedCount(EventQueue::Current(registry)) == 1 && EventQueue::Current(registry).size() == 1, "and the next tick is told");
    EventQueue::EndTick(registry);

    // A load that is REFUSED leaves the scene, and the queue, alone.
    EventQueue::BeginTick(registry);
    CHECK(EventQueue::Emit(registry, make(SUPERSONIC_EVENT_USER, 1, 7, 0)));
    EventQueue::EndTick(registry);
    CHECK(!SceneSerializer::DeserializeFromString(registry, "{ not a scene").ok);
    CHECK_MSG(EventQueue::Pending(registry).size() == 1, "a refused load changes nothing, pending included");
    EventQueue::BeginTick(registry);
    CHECK_MSG(sceneLoadedCount(EventQueue::Current(registry)) == 0 && EventQueue::Current(registry).size() == 1,
              "and announces nothing");
    EventQueue::EndTick(registry);

    // 5. A replacement made INSIDE a tick, by a layer that loads a scene from OnFixedUpdate: what this tick
    // was delivered is about the world that is gone, and the layers and scripts that run after the load
    // must not read it. Clear forgets current as well as pending.
    EventQueue::BeginTick(registry);
    CHECK(EventQueue::Emit(registry, make(SUPERSONIC_EVENT_USER, 1, 8, 0)));
    EventQueue::EndTick(registry);
    EventQueue::BeginTick(registry);
    CHECK(EventQueue::Emit(registry, make(SUPERSONIC_EVENT_USER, 1, 9, 0)));
    CHECK_MSG(EventQueue::Current(registry).size() == 1 && EventQueue::Pending(registry).size() == 1,
              "mid-tick: one event delivered to this tick and one emitted by it");
    CHECK(SceneSerializer::DeserializeFromString(registry, snapshot).ok);
    CHECK_MSG(EventQueue::Current(registry).empty(), "a replacement inside a tick empties what the tick was delivered");
    CHECK_MSG(EventQueue::Pending(registry).empty(), "and what it emitted");
    CHECK_MSG(EventQueue::InTick(registry), "the tick is still running: only the events are forgotten");
    EventQueue::EndTick(registry);
    EventQueue::BeginTick(registry);
    CHECK_MSG(EventQueue::Current(registry).size() == 1 && sceneLoadedCount(EventQueue::Current(registry)) == 1,
              "and the next tick is told, with nothing from the world before it");
    EventQueue::EndTick(registry);
}

static void testPendingEventsAreInTheHashAndAnEmptyQueueIsNot() {
    const auto world = []() {
        auto registry = std::make_unique<entt::registry>();
        EntityIds::Attach(*registry);
        const entt::entity entity = makeEntity(*registry, "world");
        EntityIds::Assign(*registry, entity);
        return registry;
    };
    const Event a = make(SUPERSONIC_EVENT_USER, 10, 1, 2, 1.0f);
    const Event b = make(SUPERSONIC_EVENT_USER, 11, 1, 3, 2.0f);
    const Event c = make(SUPERSONIC_EVENT_ENTITY_DESTROYED, 0, 4, 0);
    const auto emit = [](entt::registry& registry, const std::vector<Event>& events) {
        EventQueue::BeginTick(registry);
        for (const Event& e : events) CHECK(EventQueue::Emit(registry, e));
        EventQueue::EndTick(registry);
    };

    const auto plain = world();
    const uint64_t baseline = StateHash::Compute(*plain);

    // Nothing pending: the hash is the registry's without any queue, whether or not the queue has
    // ever been used, and with SCENE_LOADED the only thing delivered.
    {
        const auto used = world();
        emit(*used, {});
        CHECK_MSG(StateHash::Compute(*used) == baseline, "an empty queue adds nothing");
        const auto sceneLoaded = world();
        CHECK(SceneSerializer::DeserializeFromString(*sceneLoaded, SceneSerializer::SerializeSnapshot(*sceneLoaded)).ok);
        const uint64_t afterLoad = StateHash::Compute(*sceneLoaded);
        EventQueue::BeginTick(*sceneLoaded);
        CHECK(EventQueue::Current(*sceneLoaded).size() == 1);
        CHECK_MSG(StateHash::Compute(*sceneLoaded) == afterLoad, "SCENE_LOADED is derived and not state: delivering it moves nothing");
        EventQueue::EndTick(*sceneLoaded);
        CHECK_MSG(StateHash::Compute(*sceneLoaded) == afterLoad, "nor does the tick that delivered it");
    }

    // One pending event is state.
    const auto one = world();
    emit(*one, {a});
    const uint64_t withA = StateHash::Compute(*one);
    CHECK_MSG(withA != baseline, "two registries equal except for one pending event hash differently");

    // Every field of the record is in it.
    for (int field = 0; field < 7; ++field) {
        Event changed = a;
        switch (field) {
            case 0: changed.kind = SUPERSONIC_EVENT_ENTITY_DESTROYED; break;
            case 1: changed.name += 1; break;
            case 2: changed.source += 1; break;
            case 3: changed.target += 1; break;
            case 4: changed.value[0] = 1.5f; break;
            case 5: changed.value[3] = 1.5f; break;
            default: changed.value[2] = -0.0f; break;
        }
        const auto other = world();
        emit(*other, {changed});
        CHECK_MSG(StateHash::Compute(*other) != withA, "a change in field " + std::to_string(field) + " of a pending event moves the hash");
    }

    // The same multiset emitted in two different orders hashes equal.
    const auto forward = world();
    const auto backward = world();
    const auto shuffled = world();
    emit(*forward, {a, b, c});
    emit(*backward, {c, b, a});
    emit(*shuffled, {b, a, c});
    CHECK_MSG(StateHash::Compute(*forward) == StateHash::Compute(*backward) &&
                  StateHash::Compute(*forward) == StateHash::Compute(*shuffled),
              "the same events emitted in a different order are the same state");
    CHECK_MSG(StateHash::Compute(*forward) != withA, "and three events are not one");

    // A multiset, not a set: the same event twice is not once.
    const auto twice = world();
    emit(*twice, {a, a});
    CHECK_MSG(StateHash::Compute(*twice) != withA, "a duplicate counts");
    // Two different events are not one event twice. This is all the case shows: the COUNT folded beside
    // the sum in StateHash.cpp is defence in depth, and no case isolates it (two multisets of different
    // sizes whose mixed values add to the same sum cannot be built from outside the fold), so deleting
    // the count would fail nothing here and is not claimed to.
    const auto pair = world();
    emit(*pair, {a, b});
    const auto repeated = world();
    emit(*repeated, {a, a});
    CHECK_MSG(StateHash::Compute(*pair) != StateHash::Compute(*repeated), "a pair of different events is not one event twice");

    // Delivered events are gone from the hash: what is pending is what the NEXT tick reads.
    const auto delivered = world();
    emit(*delivered, {a});
    EventQueue::BeginTick(*delivered);
    CHECK_MSG(StateHash::Compute(*delivered) == baseline, "once moved to the tick it is delivered in, it is not pending, and not hashed");
    EventQueue::EndTick(*delivered);
    CHECK(StateHash::Compute(*delivered) == baseline);

    // (That tokens and scene generations never reach it is held through the ABI, below.)
}

static void testAScriptRoundTripsASignalThroughTheAbi() {
    registerProbes();
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity emitter = addScript(registry, "EvDoorOpened");
    const entt::entity listener = addScript(registry, "EvPoller");
    (void)listener;
    registry.ctx().emplace<SceneGeneration>(SceneGeneration{3});
    // The scene generation is 3, as after a few loads; nothing has been delivered yet, so the first
    // tick will announce it. Run that tick first so the queue is quiet.
    tick(registry);
    const EntityIds::Id emitterId = EntityIds::Of(registry, emitter);
    CHECK_MSG(emitterId != EntityIds::kNone, "the emitter was given an id when it was handed to itself");

    // The tick that emitted it was the one above (the script ran in it): it is pending now.
    CHECK_EQ(EventQueue::Pending(registry).size(), size_t{1});
    // Copied with a guard: a failure here must read as a failure and not as a crash.
    const Event stored = EventQueue::Pending(registry).empty() ? Event{} : EventQueue::Pending(registry)[0];
    CHECK_MSG(stored.kind == SUPERSONIC_EVENT_USER && stored.name == EventQueue::NameId("door_opened") &&
                  stored.source == emitterId && stored.target == 0 && stored.value[0] == 7.5f,
              "the queue holds the RAW stable id as the source, the name's hash, and the value");

    // A scene-generation bump cannot reach the queue or the hash.
    const uint64_t hashBefore = StateHash::Compute(registry);
    const std::vector<Event> pendingBefore = EventQueue::Pending(registry);
    registry.ctx().get<SceneGeneration>().value += 7;
    CHECK_MSG(sameList(EventQueue::Pending(registry), pendingBefore), "the pending list is unchanged after a generation bump");
    CHECK_MSG(StateHash::Compute(registry) == hashBefore, "and so is the hash: tokens carry the generation and the queue holds none");

    // The next tick delivers it to the poller, after the SCENE_LOADED that the bump caused.
    g_pollerCount = -1;
    tick(registry);
    CHECK_EQ(g_pollerCount, 2);
    CHECK_MSG(g_polled.size() == 2 && g_polled[0].kind == SUPERSONIC_EVENT_SCENE_LOADED && g_polled[1].kind == SUPERSONIC_EVENT_USER,
              "SCENE_LOADED first, then the signal");
    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry);
    CHECK_MSG(g_polled.size() == 2 && g_polled[1].name == blocks.events.nameId(blocks.events.opaque, "door_opened"),
              "compared against nameId('door_opened')");
    CHECK_MSG(g_polled.size() == 2 && ScriptEngine::EntityOf(registry, g_polled[1].source) == emitter,
              "the source is a token that resolves back to the emitting entity");
    CHECK_MSG(g_polled.size() == 2 && g_polled[1].value[0] == 7.5f && g_polled[1].target == 0, "with its value and no target");
    forgetProbes();
}

static void testTheEventsBlockRefusesWhatItShouldAndConvertsAtTheBoundary() {
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity a = makeEntity(registry, "a");
    const entt::entity b = makeEntity(registry, "b");
    const SupersonicEntity tokenA = ScriptEngine::TokenOf(registry, a);
    const SupersonicEntity tokenB = ScriptEngine::TokenOf(registry, b);
    const ScriptEngine::Blocks blocks = ScriptEngine::MakeBlocks(registry);
    const SupersonicScriptEvents& events = blocks.events;

    CHECK_EQ(events.nameId(events.opaque, "a"), 0xE40C292Cu);
    CHECK_EQ(events.nameId(events.opaque, ""), 0x811C9DC5u);
    CHECK_MSG(events.nameId(events.opaque, nullptr) == 0x811C9DC5u, "a null name is the empty name");

    // Outside a tick: refused, counted, and count() is 0.
    const float v[4] = {1, 2, 3, 4};
    events.emit(events.opaque, "x", tokenA, tokenB, v);
    CHECK_EQ(EventQueue::Dropped(registry), uint64_t{1});
    CHECK_EQ(events.count(events.opaque), 0);
    SupersonicEvent out{};
    CHECK_EQ(events.at(events.opaque, 0, &out), 0);

    EventQueue::BeginTick(registry);
    events.emit(events.opaque, "x", tokenA, tokenB, v);
    events.emit(events.opaque, nullptr, 0, 0, nullptr);              // null name and null value: the empty name, zeros
    events.emit(events.opaque, "stale", 0xFFFFFFFFFFFFFFFFull, 12345, v);   // not tokens of this scene: ids 0
    EventQueue::EndTick(registry);
    CHECK_EQ(EventQueue::Pending(registry).size(), size_t{3});
    EventQueue::BeginTick(registry);
    const std::vector<Event>& current = EventQueue::Current(registry);
    CHECK_EQ(current.size(), size_t{3});

    CHECK_EQ(events.count(events.opaque), 3);
    // Sorted by source: the two with source 0 first.
    SupersonicEvent got[3] = {};
    for (int i = 0; i < 3; ++i) CHECK_EQ(events.at(events.opaque, i, &got[i]), 1);
    CHECK_MSG(got[0].source == 0 && got[1].source == 0 && got[2].source == tokenA, "sorted by source id, zero first");
    CHECK_MSG(got[2].target == tokenB && got[2].value[3] == 4.0f && got[2].name == EventQueue::NameId("x"),
              "ids become this scene's tokens at the boundary");
    bool sawEmptyName = false;
    for (int i = 0; i < 2; ++i) {
        if (got[i].name == EventQueue::NameId("")) {
            sawEmptyName = true;
            CHECK_MSG(got[i].value[0] == 0.0f && got[i].value[3] == 0.0f, "a null value is four zeros");
        }
    }
    CHECK_MSG(sawEmptyName, "the null name was delivered as the empty name");

    CHECK_EQ(events.at(events.opaque, -1, &got[0]), 0);
    CHECK_EQ(events.at(events.opaque, 3, &got[0]), 0);
    CHECK_EQ(events.at(events.opaque, 0, nullptr), 0);
    EventQueue::EndTick(registry);

    // A token of a scene that has been replaced names no id: it is carried as 0, not as an old id.
    const std::string snapshot = SceneSerializer::SerializeSnapshot(registry);
    CHECK(SceneSerializer::DeserializeFromString(registry, snapshot).ok);
    EventQueue::BeginTick(registry);
    const uint64_t droppedBefore = EventQueue::Dropped(registry);
    events.emit(events.opaque, "old", tokenA, tokenB, v);
    EventQueue::EndTick(registry);
    CHECK_EQ(EventQueue::Dropped(registry), droppedBefore);
    CHECK_MSG(EventQueue::Pending(registry).size() == 1 && EventQueue::Pending(registry)[0].source == 0 &&
                  EventQueue::Pending(registry)[0].target == 0,
              "an old scene's tokens are carried as no entity");
}

static void testEntityDestroyedNamesAnEntityThatIsGone() {
    registerProbes();
    entt::registry registry;
    EntityIds::Attach(registry);
    const entt::entity victim = makeEntity(registry, "victim");
    CHECK(EntityIds::AssignExact(registry, victim, 12));
    g_targetToken = ScriptEngine::TokenOf(registry, victim);
    const entt::entity bystander = makeEntity(registry, "bystander");
    EntityIds::Assign(registry, bystander);
    const entt::entity idless = makeEntity(registry, "idless");   // no id: there is nothing to name
    addScript(registry, "EvDestroyTarget");
    addScript(registry, "EvPoller");

    // A native destroy emits nothing; neither does a destroy of an entity with no id, nor a clear.
    tick(registry);   // the script queues the destroy, and it is applied in this tick
    CHECK_MSG(!registry.valid(victim), "the script's destroy was applied");
    CHECK_MSG(EntityIds::Find(registry, 12) == entt::null, "and the id names nothing now");
    CHECK_EQ(EventQueue::Pending(registry).size(), size_t{1});
    const Event destroyed = EventQueue::Pending(registry).empty() ? Event{} : EventQueue::Pending(registry)[0];
    CHECK_MSG(destroyed.kind == SUPERSONIC_EVENT_ENTITY_DESTROYED && destroyed.source == 12 && destroyed.target == 0,
              "an ENTITY_DESTROYED event with the destroyed entity's id as its source");

    registry.destroy(bystander);   // native, from game code
    g_pollerCount = -1;
    tick(registry);
    CHECK_MSG(EventQueue::Pending(registry).empty(),
              "a second tick destroys nothing more (the script's target is gone) and emits nothing");
    CHECK_MSG(g_polled.size() == 1 && g_polled[0].kind == SUPERSONIC_EVENT_ENTITY_DESTROYED, "next tick the poller sees the event");
    CHECK_MSG(g_polled.size() == 1 && ScriptEngine::EntityOf(registry, g_polled[0].source) == entt::null,
              "and the token it carries names nothing: the entity is gone");
    CHECK_MSG(g_polled.size() == 1 && (g_polled[0].source & EntityIds::kMax) == 12, "but the id inside it is the destroyed entity's");
    CHECK_MSG(EventQueue::Current(registry).size() == 0, "the tick is over");

    // The native destroy of the bystander and the clear of everything emitted nothing.
    registry.clear();
    CHECK_MSG(EventQueue::Pending(registry).empty(), "a native registry.destroy() and registry.clear() emit nothing");
    (void)idless;

    // Two scripts naming one target in one tick: one event (the second destroy finds it gone).
    entt::registry twice;
    EntityIds::Attach(twice);
    const entt::entity target = makeEntity(twice, "target");
    g_targetToken = ScriptEngine::TokenOf(twice, target);
    addScript(twice, "EvDestroyTarget");
    addScript(twice, "EvDestroyTarget");
    tick(twice);
    CHECK_MSG(EventQueue::Pending(twice).size() == 1, "two scripts destroying one entity in one tick make one event");

    // ApplyPendingCommands outside a tick (a game driving its own loop, a suite) emits nothing and
    // counts no refusal: the engine did that destroy, not an author.
    entt::registry outside;
    EntityIds::Attach(outside);
    const entt::entity lone = makeEntity(outside, "lone");
    g_targetToken = ScriptEngine::TokenOf(outside, lone);
    addScript(outside, "EvDestroyTarget");
    ScriptEngine::Update(outside, 1.0f / 60.0f);
    ScriptEngine::ApplyPendingCommands(outside);
    CHECK_MSG(!outside.valid(lone) && EventQueue::Pending(outside).empty() && EventQueue::Dropped(outside) == 0,
              "outside a tick the destroy is applied, no event is made and nothing is counted as refused");
    forgetProbes();
}

static void testDestroyedEventsPastTheBoundAreTheLowestIdsWhateverTheQueueOrder() {
    // The bound keeps the first 4096 events emitted, so WHICH events survive it follows the order they
    // were emitted in. A script's queued destroy emits ENTITY_DESTROYED from the engine, in the order the
    // destroys were queued, which is script order and so pool order: 5000 destroys queued forward and
    // queued reversed kept different 4096 and hashed differently, though the author never called emit.
    // The engine emits them in id order instead, so the survivors are the lowest ids whatever the queue
    // order was.
    registerProbes();
    constexpr uint64_t kVictims = EventQueue::kMaxPerTick + 904;   // 5000

    struct Outcome {
        std::vector<Event> pending;
        uint64_t dropped{0};
        uint64_t hash{0};
        size_t left{0};
    };
    const auto run = [&](bool reversed) {
        entt::registry registry;
        EntityIds::Attach(registry);
        g_destroyList.clear();
        bool assigned = true;
        for (uint64_t id = 1; id <= kVictims; ++id) {
            const entt::entity victim = makeEntity(registry, "victim");
            assigned = EntityIds::AssignExact(registry, victim, id) && assigned;
            g_destroyList.push_back(ScriptEngine::TokenOf(registry, victim));
        }
        CHECK_MSG(assigned, "5000 victims, ids 1 to 5000");
        if (reversed) std::reverse(g_destroyList.begin(), g_destroyList.end());
        addScript(registry, "EvDestroyMany");
        tick(registry);
        Outcome outcome;
        outcome.pending = EventQueue::Pending(registry);
        outcome.dropped = EventQueue::Dropped(registry);
        outcome.hash = StateHash::Compute(registry);
        outcome.left = registry.view<TagComponent>().size();
        return outcome;
    };

    const Outcome forward = run(false);
    const Outcome backward = run(true);
    CHECK_MSG(forward.left == 0 && backward.left == 0, "every queued destroy was applied, whatever the events did");
    CHECK_MSG(forward.pending.size() == EventQueue::kMaxPerTick && backward.pending.size() == EventQueue::kMaxPerTick,
              "the bound held: 4096 kept");
    CHECK_MSG(forward.dropped == 904 && backward.dropped == 904, "and the 904 beyond it were counted");

    // The survivors are ids 1..4096, once each, in either queue order.
    for (const Outcome* outcome : {&forward, &backward}) {
        std::vector<bool> seen(kVictims + 1, false);
        size_t distinctLow = 0;
        for (const Event& e : outcome->pending) {
            if (e.kind == SUPERSONIC_EVENT_ENTITY_DESTROYED && e.source >= 1 && e.source <= EventQueue::kMaxPerTick &&
                !seen[e.source]) {
                seen[e.source] = true;
                ++distinctLow;
            }
        }
        CHECK_MSG(distinctLow == EventQueue::kMaxPerTick, "the events kept name ids 1 to 4096, each once");
    }
    CHECK_MSG(forward.hash == backward.hash,
              "so the state does not depend on the order the destroys were queued in");
    forgetProbes();
}

static void testTheSignalDemoSceneLoadsWithItsEmitterAndListeners() {
    // assets/scenes/SignalDemo.scene is what tools/verify-replay.sh records and replays to show that
    // pending events, groups and a destroyed entity are in the hash and reproduce. The scripts it names
    // live in the sample plugin (plugins/sample_scripts), which a suite does not load; this holds the
    // scene to what that run needs of it. Read from the repository root, like the other suites' files.
    entt::registry registry;
    const SerializationResult loaded = SceneSerializer::Deserialize(registry, "assets/scenes/SignalDemo.scene");
    CHECK_MSG(loaded.ok, loaded.message);
    CHECK_MSG(EntityIds::InUse(registry), "the scene carries ids (it was saved by the engine at format 3)");

    const entt::entity emitter = EntityLookup::FindByName(registry, "Signal Emitter");
    const entt::entity a = EntityLookup::FindByName(registry, "Listener A");
    const entt::entity b = EntityLookup::FindByName(registry, "Listener B");
    const entt::entity doomed = EntityLookup::FindByName(registry, "Doomed");
    CHECK_MSG(emitter != entt::null && a != entt::null && b != entt::null && doomed != entt::null,
              "one emitter, two listeners and the entity the emitter destroys by name");
    if (emitter == entt::null || a == entt::null || b == entt::null || doomed == entt::null) return;

    CHECK_MSG(registry.get<ScriptComponent>(emitter).scriptName == "EventEmitScript" &&
                  registry.get<ScriptComponent>(a).scriptName == "EventListenScript" &&
                  registry.get<ScriptComponent>(b).scriptName == "EventListenScript" &&
                  !registry.all_of<ScriptComponent>(doomed),
              "the scripts the sample plugin registers");
    const auto& parameters = registry.get<ScriptComponent>(emitter).parameters;
    const auto parameter = [&parameters](const char* name) {
        for (const auto& [key, value] : parameters) if (key == name) return value;
        return -1.0f;
    };
    CHECK_MSG(parameter("period") == 30.0f && parameter("destroyAt") == 119.0f,
              "a ping every 30 ticks, and the destroy on tick 119, so that an event is pending at the "
              "checkpoints of tick 60, 120 and 180 of a 180-tick run");

    // It is what the engine's own writer writes: loaded and saved again, the bytes are the file's. That
    // holds the two 'Groups' lines that were added by hand to where the writer puts them (directly under
    // 'Tag'), and it means the next person to open this scene in the editor and save it changes nothing.
    {
        std::ifstream file("assets/scenes/SignalDemo.scene", std::ios::binary);
        std::string onDisk((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        // The writer emits LF and .gitattributes keeps *.scene LF on every checkout; a working copy made before
        // that rule, on a machine whose git converts text files to CRLF, must not fail for the line endings.
        onDisk.erase(std::remove(onDisk.begin(), onDisk.end(), '\r'), onDisk.end());
        const std::string resaved = SceneSerializer::SerializeToString(registry);
        CHECK_MSG(!onDisk.empty() && resaved == onDisk, "the scene loads and re-saves to the same bytes");
    }

    std::vector<entt::entity> listeners;
    EntityLookup::FindInGroup(registry, "listeners", listeners);
    CHECK_MSG(listeners.size() == 2 && listeners[0] == a && listeners[1] == b, "the listeners are in a group, in id order");
    CHECK_MSG(EntityLookup::InGroup(registry, doomed, "props") && !registry.all_of<GroupsComponent>(emitter),
              "and the emitter has none yet: it joins 'emitters' by script on its first tick");
}

static void runTests() {
    testTheRecordIsRawIdsAndTheNameIdIsFnv1a();
    testAnEventEmittedInATickIsVisibleNextTickAndOnlyThen();
    testAHeldTickDeliversNothingAndTheFirstRealTickDeliversWhatWaited();
    testWhatWaitsOutAHoldIsStillInTheHashAndTheRunReproducesItself();
    testDeliveryOrderIsATotalOrderWhateverTheEmissionOrder();
    testEmitOutsideATickIsRefusedAndCounted();
    testTheQueueIsBoundedAndCountsWhatItDropped();
    testASceneReplacementClearsTheQueueAndTheFirstTickSeesSceneLoaded();
    testPendingEventsAreInTheHashAndAnEmptyQueueIsNot();
    testAScriptRoundTripsASignalThroughTheAbi();
    testTheEventsBlockRefusesWhatItShouldAndConvertsAtTheBoundary();
    testEntityDestroyedNamesAnEntityThatIsGone();
    testDestroyedEventsPastTheBoundAreTheLowestIdsWhateverTheQueueOrder();
    testTheSignalDemoSceneLoadsWithItsEmitterAndListeners();
}

TEST_MAIN("test_events", 249)
