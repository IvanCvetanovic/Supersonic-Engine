// AI debugging (card HS9): the history of the watched agents (core/AiTrace.hpp), its text, the overlay and the labels (core/AiDebug.hpp), and the
// proof that none of it moves the simulation. CPU only, no device.

#include "TestHarness.hpp"

#define SUPERSONIC_DEFINE_ALLOCATION_COUNTER
#include "AllocationCounter.hpp"

#include "core/AiDebug.hpp"
#include "core/CrowdAvoidance.hpp"
#include "core/DebugDraw.hpp"
#include "core/NavAgentSystem.hpp"
#include "core/SpatialIndex.hpp"
#include "core/StateHash.hpp"
#include "editor/AiDebugPanel.hpp"
#include "core/WorldShapes.hpp"
#include "core/Activation.hpp"
#include "core/AiTrace.hpp"
#include "core/AiWorld.hpp"
#include "core/Commands.hpp"
#include "core/Components.hpp"
#include "core/Application.hpp"
#include "core/EngineLayer.hpp"
#include "core/EntityIds.hpp"
#include "core/HeadlessRun.hpp"
#include "core/Input.hpp"
#include "core/LaunchOptions.hpp"
#include "core/OrderSystem.hpp"
#include "core/RandomService.hpp"
#include "core/RuntimeState.hpp"
#include "core/SceneSerializer.hpp"
#include "core/SimulationHost.hpp"
#include "core/Log.hpp"
#include "core/SimulationClock.hpp"

#include <entt/entt.hpp>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <imgui.h>

#include <algorithm>
#include <cstdio>
#include <bit>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

using namespace Supersonic;

namespace {

// ---- leaves and brains -----------------------------------------------------------------------------------------------------------------------

bool wants(AiContext& c) { return c.Int(c.Key("go")) != 0; }
AiStatus count(AiContext& c) {
    const AiKey n = c.Key("n");
    c.SetInt(n, c.Int(n) - 1);
    return c.Int(n) > 0 ? AiStatus::Running : AiStatus::Success;
}
AiStatus wander(AiContext&) { return AiStatus::Running; }
AiStatus arrive(AiContext&) { return AiStatus::Success; }
AiStatus order(AiContext& c) {
    c.Issue(CommandType::Move, glm::vec3(3.0f, 0.0f, 4.0f), 7);
    return AiStatus::Success;
}

void registerLeaves(AiLeafRegistry& leaves) {
    CHECK(leaves.RegisterCondition("wants", wants));
    CHECK(leaves.RegisterAction("count", count));
    CHECK(leaves.RegisterAction("wander", wander));
    CHECK(leaves.RegisterAction("arrive", arrive));
    CHECK(leaves.RegisterAction("order", order));
}

// Nodes: 0 Selector, 1 Sequence, 2 wander, 3 wants, 4 count.
const char* kTree = R"({"Version": 1,
 "Blackboard": [ {"Key": "go", "Type": "Int"}, {"Key": "n", "Type": "Int", "Default": 3} ],
 "Tree": {"Type": "Selector", "Reactive": true, "Children": [
   {"Type": "Sequence", "Reactive": true, "Children": [ {"Type": "Condition", "Leaf": "wants"}, {"Type": "Action", "Leaf": "count"} ]},
   {"Type": "Action", "Leaf": "wander"} ]}})";

const char* kStates = R"({"Version": 1,
 "Blackboard": [ {"Key": "go", "Type": "Int"} ],
 "States": [
   {"Name": "Idle", "Update": "wander", "Transitions": [ {"To": "Act", "When": ["wants"], "AfterTicks": 2} ]},
   {"Name": "Act", "Enter": "arrive", "Update": "wander", "Exit": "arrive",
    "Transitions": [ {"To": "Idle", "When": [ {"Leaf": "wants", "Not": true} ]} ]} ]})";

bool loads(AiWorld& world, const std::string& name, const std::string& text) {
    std::string error;
    const bool ok = world.LoadBrain(name, text, error);
    CHECK_MSG(ok, error);
    return ok;
}

entt::entity makeUnit(entt::registry& registry, float x = 0.0f, float z = 0.0f) {
    EntityIds::Attach(registry);
    const entt::entity e = registry.create();
    registry.emplace<TransformComponent>(e).position = glm::vec3(x, 0.0f, z);
    return e;
}

uint64_t idOf(const entt::registry& registry, entt::entity e) { return EntityIds::Of(registry, e); }

// ---- the history as text -----------------------------------------------------------------------------------------------------------------------

std::string steps(const AiTraceThink& think) {
    static const char* kKinds = "NATEUX";
    static const char* kStatus = "IRSF";
    std::string out;
    for (const AiTraceStep& step : think.steps) {
        if (!out.empty()) out += ' ';
        out += kKinds[static_cast<int>(step.kind)];
        out += std::to_string(step.index);
        out += '=';
        out += kStatus[static_cast<int>(step.status)];
    }
    return out;
}

// "0:0>1 1:3>2!" : key, before, after, ! when the think wrote it.
std::string changes(const AiTraceThink& think) {
    std::string out;
    for (const AiTraceChange& change : think.changes) {
        if (!out.empty()) out += ' ';
        out += std::to_string(change.key) + ":" + std::to_string(static_cast<int32_t>(change.before[0])) + ">" +
               std::to_string(static_cast<int32_t>(change.after[0])) + (change.byThink ? "!" : "");
    }
    return out;
}

const AiTraceThink* last(const AiWorld& world, uint64_t id) {
    const size_t count = world.Trace().Thinks(id);
    return count == 0 ? nullptr : world.Trace().Think(id, count - 1);
}

#define CHECK_TEXT(got, want)                                                                                                            \
    do {                                                                                                                                 \
        const std::string g = (got);                                                                                                     \
        const std::string w = (want);                                                                                                    \
        CHECK_MSG(g == w, "got \"" + g + "\", want \"" + w + "\"");                                                                     \
    } while (0)

// ---- the history --------------------------------------------------------------------------------------------------------------------------------

void testATreeThinkIsKeptStepByStep() {
    AiLeafRegistry leaves;
    registerLeaves(leaves);
    AiWorld world(leaves);
    loads(world, "t", kTree);
    entt::registry registry;
    const entt::entity unit = makeUnit(registry);
    CHECK(world.Add(registry, unit, "t"));
    const uint64_t id = idOf(registry, unit);
    SimulationClock& clock = registry.ctx().emplace<SimulationClock>();

    clock.runTick = 1;
    world.Update(registry);
    CHECK_MSG(world.Trace().Thinks(id) == 0 && world.Trace().Empty(), "an agent nobody watches has a history");

    CHECK(world.Trace().Watch(id));
    clock.runTick = 2;
    world.Update(registry);
    CHECK(world.Trace().Thinks(id) == 1);
    const AiTraceThink* think = last(world, id);
    if (think == nullptr) return;
    CHECK(think->tick == 1 && think->run == 2 && think->brain == 0 && think->status == AiStatus::Running);
    CHECK_TEXT(steps(*think), "N0=R N1=F N3=F N2=R");
    CHECK_TEXT(changes(*think), "");   // the first kept think has nothing to measure "between" from

    // The game sets a fact between thinks: the next one is reactive, leaves the running child, and counts down.
    CHECK(world.SetInt(id, world.Key("go"), 1));
    clock.runTick = 3;
    world.Update(registry);
    think = last(world, id);
    if (think == nullptr) return;
    CHECK(think->tick == 2 && think->run == 3);
    CHECK_TEXT(steps(*think), "N0=R N1=R N3=S N4=R A2=I");
    CHECK_TEXT(changes(*think), "0:0>1 1:3>2!");

    clock.runTick = 4;
    world.Update(registry);
    think = last(world, id);
    if (think == nullptr) return;
    CHECK_TEXT(steps(*think), "N0=R N1=R N3=S N4=R");
    CHECK_TEXT(changes(*think), "1:2>1!");
    CHECK(think->commands.empty());
    CHECK(world.Trace().Thinks(id) == 3);
    CHECK_TEXT(steps(*world.Trace().Think(id, 0)), "N0=R N1=F N3=F N2=R");   // the oldest first
    CHECK(world.Trace().Think(id, 3) == nullptr);
    CHECK(world.Trace().Watched() == std::vector<uint64_t>{id});

    // Unwatching drops it all; nothing is kept after.
    CHECK(world.Trace().Unwatch(id));
    CHECK(!world.Trace().Unwatch(id));
    world.Update(registry);
    CHECK(world.Trace().Thinks(id) == 0 && world.Trace().Empty());
}

// The same script on another brain gives another history: the control of the case above.
void testAnotherBrainGivesAnotherHistory() {
    AiLeafRegistry leaves;
    registerLeaves(leaves);
    AiWorld world(leaves);
    std::string plain = kTree;
    plain.erase(plain.find(", \"Reactive\": true, \"Children\": [\n   {\"Type\": \"Sequence\""), std::string(", \"Reactive\": true").size());
    loads(world, "p", plain);
    entt::registry registry;
    const entt::entity unit = makeUnit(registry);
    CHECK(world.Add(registry, unit, "p"));
    const uint64_t id = idOf(registry, unit);
    CHECK(world.Trace().Watch(id));
    world.Update(registry);
    CHECK(world.SetInt(id, world.Key("go"), 1));
    world.Update(registry);
    const AiTraceThink* think = last(world, id);
    CHECK(think != nullptr);
    // A selector that resumes goes on with the running child and asks nothing before it.
    if (think != nullptr) CHECK_TEXT(steps(*think), "N0=R N2=R");
}

void testAStateThinkKeepsItsTransitionsAndHooks() {
    AiLeafRegistry leaves;
    registerLeaves(leaves);
    AiWorld world(leaves);
    loads(world, "s", kStates);
    entt::registry registry;
    const entt::entity unit = makeUnit(registry);
    CHECK(world.Add(registry, unit, "s"));
    const uint64_t id = idOf(registry, unit);
    CHECK(world.Trace().Watch(id));

    world.Update(registry);   // tick 0: enters Idle, which has no Enter
    const AiTraceThink* think = last(world, id);
    CHECK(think != nullptr && think->fromState == 0 && think->state == 0 && think->status == AiStatus::Running);
    if (think != nullptr) CHECK_TEXT(steps(*think), "U0=R");
    CHECK(world.SetInt(id, world.Key("go"), 1));
    world.Update(registry);   // tick 1: AfterTicks 2 not passed
    think = last(world, id);
    if (think != nullptr) CHECK_TEXT(steps(*think), "T0=I U0=R");
    world.Update(registry);   // tick 2: taken
    think = last(world, id);
    CHECK(think != nullptr && think->fromState == 0 && think->state == 1);
    if (think != nullptr) CHECK_TEXT(steps(*think), "T0=S E1=S U1=R");
    world.Update(registry);   // tick 3: its condition fails
    think = last(world, id);
    CHECK(think != nullptr && think->fromState == 1 && think->state == 1);
    if (think != nullptr) CHECK_TEXT(steps(*think), "T0=F U1=R");
    CHECK(world.SetInt(id, world.Key("go"), 0));
    world.Update(registry);   // tick 4: back, with Act's Exit
    think = last(world, id);
    CHECK(think != nullptr && think->fromState == 1 && think->state == 0);
    if (think != nullptr) CHECK_TEXT(steps(*think), "T0=S X1=S U0=R");
    if (think != nullptr) CHECK_TEXT(changes(*think), "0:1>0");
}

void testCommandsAreKept() {
    AiLeafRegistry leaves;
    registerLeaves(leaves);
    AiWorld world(leaves);
    loads(world, "o", R"({"Version": 1, "Tree": {"Type": "Action", "Leaf": "order"}})");
    entt::registry registry;
    const entt::entity a = makeUnit(registry), b = makeUnit(registry);
    CHECK(world.Add(registry, a, "o"));
    CHECK(world.Add(registry, b, "o"));
    CHECK(world.Trace().Watch(idOf(registry, b)));
    std::vector<Command> commands;
    AiInputs inputs;
    inputs.commands = &commands;
    world.Update(registry, inputs);
    CHECK(commands.size() == 2);
    CHECK(world.Trace().Thinks(idOf(registry, a)) == 0);
    const AiTraceThink* think = last(world, idOf(registry, b));
    CHECK(think != nullptr && think->commands.size() == 1);
    if (think != nullptr && think->commands.size() == 1 && commands.size() == 2) CHECK(think->commands[0] == commands[1]);
}

void testTheRingKeepsTheNewest() {
    AiLeafRegistry leaves;
    registerLeaves(leaves);
    AiWorld world(leaves);
    loads(world, "t", kTree);
    entt::registry registry;
    const entt::entity unit = makeUnit(registry);
    CHECK(world.Add(registry, unit, "t"));
    const uint64_t id = idOf(registry, unit);
    CHECK(world.Trace().Watch(id, 3));
    for (int i = 0; i < 8; ++i) {
        CHECK(world.SetInt(id, world.Key("n"), 100 + i));
        world.Update(registry);
    }
    CHECK(world.Trace().Thinks(id) == 3);
    std::string kept;
    for (size_t i = 0; i < 3; ++i) {
        const AiTraceThink* think = world.Trace().Think(id, i);
        if (think != nullptr) kept += std::to_string(think->tick) + "[" + changes(*think) + "]";
    }
    CHECK_TEXT(kept, "5[1:104>105]6[1:105>106]7[1:106>107]");
    CHECK(world.Trace().Watch(id, 3));   // again: the history starts over
    CHECK(world.Trace().Thinks(id) == 0);

    CHECK(!world.Trace().Watch(0));
    CHECK(!world.Trace().Watch(id, 0));
    CHECK(!world.Trace().Watch(id, AiTrace::kMaxThinks + 1));
    CHECK(world.Trace().Watch(id, AiTrace::kMaxThinks));
    AiTrace many;
    size_t taken = 0;
    for (uint64_t n = 1; n <= AiTrace::kMaxAgents + 5; ++n) taken += many.Watch(n, 1) ? 1 : 0;
    CHECK_MSG(taken == AiTrace::kMaxAgents, std::to_string(taken));
    CHECK(many.Watch(3, 2));   // one already watched is not a new one
    many.UnwatchAll();
    CHECK(many.Empty());
}

// A leaf that stops the watch while it runs: the think it is in is not kept, and nothing is touched that is gone.
AiWorld* g_world = nullptr;
AiStatus unwatchMe(AiContext& c) {
    g_world->Trace().Unwatch(c.Self());
    return AiStatus::Running;
}

void testALeafMayStopItsOwnWatch() {
    AiLeafRegistry leaves;
    CHECK(leaves.RegisterAction("unwatch", unwatchMe));
    AiWorld world(leaves);
    loads(world, "u", R"({"Version": 1, "Tree": {"Type": "Action", "Leaf": "unwatch"}})");
    entt::registry registry;
    const entt::entity unit = makeUnit(registry);
    CHECK(world.Add(registry, unit, "u"));
    CHECK(world.Trace().Watch(idOf(registry, unit)));
    g_world = &world;
    world.Update(registry);
    CHECK(world.Trace().Thinks(idOf(registry, unit)) == 0 && world.Trace().Empty());
}

void testAReplacedBrainForgetsAndARestoreStartsOver() {
    AiLeafRegistry leaves;
    registerLeaves(leaves);
    AiWorld world(leaves);
    loads(world, "t", kTree);
    loads(world, "o", R"({"Version": 1, "Tree": {"Type": "Action", "Leaf": "wander"}})");
    entt::registry registry;
    const entt::entity a = makeUnit(registry), b = makeUnit(registry);
    CHECK(world.Add(registry, a, "t"));
    CHECK(world.Add(registry, b, "o"));
    const uint64_t ida = idOf(registry, a), idb = idOf(registry, b);
    CHECK(world.Trace().Watch(ida));
    CHECK(world.Trace().Watch(idb));
    for (int i = 0; i < 4; ++i) world.Update(registry);
    CHECK(world.Trace().Thinks(ida) == 4 && world.Trace().Thinks(idb) == 4);

    loads(world, "o", R"({"Version": 1, "Tree": {"Type": "Action", "Leaf": "arrive"}})");
    CHECK_MSG(world.Trace().Thinks(idb) == 0 && world.Trace().Watching(idb), "the replaced brain's agent keeps node numbers of the old file");
    CHECK(world.Trace().Thinks(ida) == 4);

    const std::string bytes = world.Encode();
    world.Update(registry);
    CHECK(world.Decode("nonsense") == false);
    CHECK(world.Trace().Thinks(ida) == 5);   // refused: nothing changed
    CHECK(world.Decode(bytes));
    CHECK(world.Trace().Thinks(ida) == 0 && world.Trace().Watching(ida) && world.Trace().Watching(idb));
    world.Update(registry);
    CHECK(world.Trace().Thinks(ida) == 1);
    const AiTraceThink* think = last(world, ida);
    if (think != nullptr) CHECK_TEXT(changes(*think), "");   // nothing to measure from after a restore
    world.Clear();
    CHECK(world.Trace().Thinks(ida) == 0 && world.Trace().Watching(ida));
}

// Add again is how a game switches an agent's brain: the blackboard starts at the new brain's defaults, which nobody "set".
void testAddingAnAgentAgainStartsItsHistoryOver() {
    AiLeafRegistry leaves;
    registerLeaves(leaves);
    AiWorld world(leaves);
    loads(world, "t", kTree);
    loads(world, "u", R"({"Version": 1, "Blackboard": [ {"Key": "other", "Type": "Int", "Default": 9}, {"Key": "also", "Type": "Int"} ], "Tree": {"Type": "Action", "Leaf": "wander"}})");
    entt::registry registry;
    const entt::entity unit = makeUnit(registry);
    CHECK(world.Add(registry, unit, "t"));
    const uint64_t id = idOf(registry, unit);
    CHECK(world.Trace().Watch(id));
    world.Update(registry);
    CHECK(world.Trace().Thinks(id) == 1);

    CHECK(world.Add(registry, unit, "u"));
    CHECK_MSG(world.Trace().Thinks(id) == 0 && world.Trace().Watching(id), "the history of the agent it was is kept");
    world.Update(registry);
    const AiTraceThink* think = last(world, id);
    CHECK(think != nullptr);
    if (think != nullptr) CHECK_TEXT(changes(*think), "");
    // Refused: nothing is forgotten.
    CHECK(!world.Add(registry, unit, "nobody"));
    CHECK(world.Trace().Thinks(id) == 1);
}

void testInspectShowsAnAgent() {
    AiLeafRegistry leaves;
    registerLeaves(leaves);
    AiSettings settings;
    settings.maxThinksPerTick = 1;
    AiWorld world(leaves, settings);
    loads(world, "t", kTree);
    loads(world, "s", kStates);
    entt::registry registry;
    const entt::entity a = makeUnit(registry), b = makeUnit(registry);
    CHECK(world.Add(registry, a, "t"));
    CHECK(world.Add(registry, b, "s", 3));
    const uint64_t ida = idOf(registry, a), idb = idOf(registry, b);
    AiAgentView view;
    CHECK(!world.Inspect(999, view));
    CHECK(world.Inspect(ida, view));
    CHECK(view.id == ida && view.brain == 0 && view.brainName == "t" && view.data != nullptr && view.data->IsTree() && view.resolved && view.period == 1);
    CHECK(view.status == AiStatus::Idle && view.nodes.size() == 5 && view.values.size() == 2);
    if (view.values.size() == 2) CHECK(view.values[1][0] == 3u);
    CHECK(world.Inspect(idb, view) && view.brainName == "s" && view.period == 3 && !view.entered && view.nodes.empty() && view.values.size() == 1);
    CHECK(world.BrainData(0) != nullptr && world.BrainData(0)->nodes.size() == 5 && world.BrainData(2) == nullptr);
    CHECK(world.BrainName(1) == "s" && world.BrainName(2).empty());

    // Tick 0: only the agent of period 1 is due. Tick 1: both (1 % 3 == 2 % 3 is not, so again only a). Tick 2: both are due and the cap holds one back.
    for (int i = 0; i < 3; ++i) world.Update(registry);
    CHECK(world.Inspect(ida, view));
    CHECK(view.status == AiStatus::Running && view.nodes.size() == 5 && view.nodes[0] == AiStatus::Running && view.nodes[1] == AiStatus::Failure);
    CHECK(world.Inspect(idb, view) && view.waiting && !view.entered);
    world.Update(registry);
    CHECK(world.Inspect(idb, view) && view.entered && view.state == 0 && view.status == AiStatus::Running);
}

void testPublishedWorlds() {
    AiLeafRegistry leaves;
    AiWorld one(leaves), two(leaves);
    entt::registry registry;
    CHECK(AiWorld::Published(registry).empty());
    AiWorld::Publish(registry, "b.ai", &two);
    AiWorld::Publish(registry, "a.ai", &one);
    const auto found = AiWorld::Published(registry);
    CHECK(found.size() == 2 && found[0].first == "a.ai" && found[0].second == &one && found[1].second == &two);
    AiWorld::Publish(registry, "a.ai", nullptr);
    CHECK(AiWorld::Published(registry).size() == 1);
}


// ---- the text -----------------------------------------------------------------------------------------------------------------------------------

AiStatus writeValues(AiContext& c) {
    c.SetFloat(c.Key("speed"), 1.5f);
    c.SetId(c.Key("enemy"), 77);
    c.SetVec3(c.Key("goal"), glm::vec3(1.0f, -2.0f, 0.25f));
    return AiStatus::Success;
}

void testDescribeAndDumpOfATree() {
    AiLeafRegistry leaves;
    registerLeaves(leaves);
    AiWorld world(leaves);
    loads(world, "t", kTree);
    entt::registry registry;
    const entt::entity unit = makeUnit(registry);
    CHECK(world.Add(registry, unit, "t"));
    const uint64_t id = idOf(registry, unit);
    const std::string n = std::to_string(id);
    SimulationClock& clock = registry.ctx().emplace<SimulationClock>();
    CHECK(AiDebug::Describe(world, id + 1).empty());
    CHECK(world.Trace().Watch(id));
    clock.runTick = 1;
    world.Update(registry);
    CHECK(world.SetInt(id, world.Key("go"), 1));
    clock.runTick = 2;
    world.Update(registry);

    CHECK_TEXT(AiDebug::Describe(world, id),
               "agent " + n + " brain t, tree, status Running, period 1\n"
               "  0 Selector reactive [Running]\n"
               "    1 Sequence reactive [Running]\n"
               "      3 Condition wants [Success]\n"
               "      4 Action count [Running]\n"
               "    2 Action wander [Idle]\n"
               "blackboard\n"
               "  go Int 1\n"
               "  n Int 2\n");
    const std::string dump =
        "# Supersonic AI trace 1\n"
        "world w\n"
        "agent " + n + " brain t thinks 2\n"
        "think tick 0 run 1 status Running\n"
        "  node 0 Selector Running\n"
        "  node 1 Sequence Failure\n"
        "  node 3 Condition wants Failure\n"
        "  node 2 Action wander Running\n"
        "think tick 1 run 2 status Running\n"
        "  node 0 Selector Running\n"
        "  node 1 Sequence Running\n"
        "  node 3 Condition wants Success\n"
        "  node 4 Action count Running\n"
        "  abandoned 2 Action wander\n"
        "  set go Int 0 -> 1\n"
        "  wrote n Int 3 -> 2\n";
    CHECK_TEXT(AiDebug::Dump(world, "w"), dump);

    // Through the registry: the published name heads it, and an unpublished world is not in it.
    CHECK_TEXT(AiDebug::Dump(registry), "# Supersonic AI trace 1\n");
    AiWorld::Publish(registry, "w", &world);
    CHECK_TEXT(AiDebug::Dump(registry), dump);
    AiWorld::Publish(registry, "w", nullptr);
}

void testDescribeAndDumpOfAStateMachine() {
    AiLeafRegistry leaves;
    registerLeaves(leaves);
    AiWorld world(leaves);
    loads(world, "s", kStates);
    entt::registry registry;
    const entt::entity unit = makeUnit(registry);
    CHECK(world.Add(registry, unit, "s"));
    const uint64_t id = idOf(registry, unit);
    const std::string n = std::to_string(id);
    CHECK(world.Trace().Watch(id));
    world.Update(registry);
    CHECK(world.SetInt(id, world.Key("go"), 1));
    world.Update(registry);
    world.Update(registry);
    CHECK_TEXT(AiDebug::Describe(world, id),
               "agent " + n + " brain s, states, status Running, period 1\n"
               "    Idle\n"
               "  > Act (since tick 2)\n"
               "blackboard\n"
               "  go Int 1\n");
    CHECK_TEXT(AiDebug::Dump(world),
               "# Supersonic AI trace 1\n"
               "world \n"
               "agent " + n + " brain s thinks 3\n"
               "think tick 0 run 0 status Running state Idle\n"
               "  update Idle Running\n"
               "think tick 1 run 0 status Running state Idle\n"
               "  transition 0 Idle -> Act too early\n"
               "  update Idle Running\n"
               "  set go Int 0 -> 1\n"
               "think tick 2 run 0 status Running state Idle -> Act\n"
               "  transition 0 Idle -> Act taken\n"
               "  enter Act Success\n"
               "  update Act Running\n");
    world.Update(registry);
    CHECK(AiDebug::Dump(world).find("  transition 0 Act -> Idle refused\n") != std::string::npos);
}

void testTheValuesAndCommandsAsText() {
    AiLeafRegistry leaves;
    registerLeaves(leaves);
    CHECK(leaves.RegisterAction("write", writeValues));
    AiWorld world(leaves);
    loads(world, "v", R"({"Version": 1,
 "Blackboard": [ {"Key": "speed", "Type": "Float"}, {"Key": "enemy", "Type": "Id"}, {"Key": "goal", "Type": "Vec3"} ],
 "Tree": {"Type": "Sequence", "Children": [ {"Type": "Action", "Leaf": "write"}, {"Type": "Action", "Leaf": "order"} ]}})");
    entt::registry registry;
    const entt::entity unit = makeUnit(registry);
    CHECK(world.Add(registry, unit, "v"));
    const uint64_t id = idOf(registry, unit);
    CHECK(world.Trace().Watch(id));
    std::vector<Command> commands;
    AiInputs inputs;
    inputs.commands = &commands;
    world.Update(registry, inputs);
    const std::string dump = AiDebug::Dump(world);
    CHECK_MSG(dump.find("  wrote speed Float 0 -> 1.5\n  wrote enemy Id 0 -> 77\n  wrote goal Vec3 (0 0 0) -> (1 -2 0.25)\n") != std::string::npos, dump);
    CHECK_MSG(dump.find("  issued Move point 3 0 4 target 7 flags 0 units " + std::to_string(id) + "\n") != std::string::npos, dump);
    const std::string now = AiDebug::Describe(world, id);
    CHECK_MSG(now.find("blackboard\n  speed Float 1.5\n  enemy Id 77\n  goal Vec3 (1 -2 0.25)\n") != std::string::npos, now);
}

void testTheDumpFile() {
    const std::filesystem::path folder = std::filesystem::temp_directory_path() / "ss_hs9_aidebug";
    std::filesystem::remove_all(folder);
    std::filesystem::create_directories(folder);
    const std::string path = (folder / "trace.txt").string();
    const std::string text = "# Supersonic AI trace 1\nworld w\n";
    CHECK(AiDebug::WriteDump(path, text));
    {   // closed before the folder is removed: Windows will not delete an open file
        std::ifstream in(path, std::ios::binary);
        const std::string read((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        CHECK_TEXT(read, text);   // as written, newlines and all
    }
    // Control: nowhere to write it. Refused, and the log says so under Ai.
    const std::string nowhere = (folder / "no-such-folder" / "trace.txt").string();
    CHECK(!AiDebug::WriteDump(nowhere, text));
    bool said = false;
    for (const Log::Entry& entry : Log::Snapshot()) said = said || (entry.category == "Ai" && entry.level == Log::Level::Warning);
    CHECK(said);
    std::filesystem::remove_all(folder);
}


// ---- the overlay --------------------------------------------------------------------------------------------------------------------------------

struct Segment {
    glm::vec3 from, to;
};

std::vector<Segment> linesOf(const WorldShapes& shapes, const glm::vec4& colour, bool overlay = true) {
    const std::vector<WorldShapes::Vertex>& list = overlay ? shapes.OverlayVertices() : shapes.Vertices();
    std::vector<Segment> out;
    for (size_t i = 0; i + 1 < list.size(); i += 2) {
        if (list[i].color == colour) out.push_back({list[i].position, list[i + 1].position});
    }
    return out;
}

bool near(const glm::vec3& a, const glm::vec3& b) { return glm::length(a - b) < 1e-3f; }

bool hasLine(const std::vector<Segment>& lines, const glm::vec3& from, const glm::vec3& to) {
    for (const Segment& line : lines) {
        if (near(line.from, from) && near(line.to, to)) return true;
    }
    return false;
}

std::string listed(const std::vector<Segment>& lines) {
    std::string out;
    for (const Segment& line : lines) {
        out += "(" + std::to_string(line.from.x) + " " + std::to_string(line.from.y) + " " + std::to_string(line.from.z) + ")-(" + std::to_string(line.to.x) + " " +
               std::to_string(line.to.y) + " " + std::to_string(line.to.z) + ") ";
    }
    return out;
}

const char* kSees = R"({"Version": 1,
 "Blackboard": [ {"Key": "enemy", "Type": "Id"}, {"Key": "goal", "Type": "Vec3"}, {"Key": "perception.range", "Type": "Float", "Default": 5},
                 {"Key": "perception.angle", "Type": "Float", "Default": 90} ],
 "Tree": {"Type": "Action", "Leaf": "wander"}})";

struct Scene {
    AiLeafRegistry leaves;
    AiWorld world{leaves};
    entt::registry registry;
    entt::entity unit{entt::null};
    uint64_t id{0};

    explicit Scene(const char* brain = kTree) {
        registerLeaves(leaves);
        loads(world, "t", brain);
        unit = makeUnit(registry, 1.0f, 2.0f);
        CHECK(world.Add(registry, unit, "t"));
        id = idOf(registry, unit);
        AiWorld::Publish(registry, "w", &world);
    }

    WorldShapes draw(const DebugDrawSettings* settings = nullptr) {
        WorldShapes shapes;
        DebugDrawSettings ai;
        ai.ai = true;
        AiDebug::Emit(registry, shapes, settings != nullptr ? *settings : ai);
        return shapes;
    }
};

const DebugDrawPalette kPalette;

void testTheMarkTheListsAndWhoIsDrawn() {
    Scene s;
    WorldShapes shapes = s.draw();
    const std::vector<Segment> mark = linesOf(shapes, kPalette.aiAgent);
    CHECK_MSG(mark.size() == 3 && hasLine(mark, {0.8f, 0.05f, 2.0f}, {1.2f, 0.05f, 2.0f}), listed(mark));
    CHECK(shapes.Vertices().empty() && shapes.OverlayVertices().size() == 6);   // only the mark: nothing else to say
    DebugDrawSettings tested;
    tested.ai = true;
    tested.throughGeometry = false;
    const WorldShapes below = s.draw(&tested);
    CHECK(below.OverlayVertices().empty() && below.Vertices().size() == 6);

    // None watched: every agent. One watched: that one.
    const entt::entity other = makeUnit(s.registry, 9.0f, 9.0f);
    CHECK(s.world.Add(s.registry, other, "t"));
    CHECK(linesOf(s.draw(), kPalette.aiAgent).size() == 6);
    CHECK(s.world.Trace().Watch(idOf(s.registry, other)));
    const std::vector<Segment> one = linesOf(s.draw(), kPalette.aiAgent);
    CHECK_MSG(one.size() == 3 && hasLine(one, {8.8f, 0.05f, 9.0f}, {9.2f, 0.05f, 9.0f}), listed(one));
    // Watched in one world means only the watched in every world.
    AiLeafRegistry leaves;
    registerLeaves(leaves);
    AiWorld second(leaves);
    loads(second, "t", kTree);
    const entt::entity third = makeUnit(s.registry, -5.0f, -5.0f);
    CHECK(second.Add(s.registry, third, "t"));
    AiWorld::Publish(s.registry, "x", &second);
    CHECK(linesOf(s.draw(), kPalette.aiAgent).size() == 3);
    s.world.Trace().UnwatchAll();
    CHECK(linesOf(s.draw(), kPalette.aiAgent).size() == 9);
    AiWorld::Publish(s.registry, "x", nullptr);

    // Unpublished, nothing; an agent with no transform is left out.
    AiWorld::Publish(s.registry, "w", nullptr);
    CHECK(s.draw().Empty());
    AiWorld::Publish(s.registry, "w", &s.world);
    CHECK(Activation::SetActive(s.registry, other, false));
    CHECK(linesOf(s.draw(), kPalette.aiAgent).size() == 3);
    CHECK(Activation::SetActive(s.registry, other, true));
    CHECK(linesOf(s.draw(), kPalette.aiAgent).size() == 6);
    s.registry.remove<TransformComponent>(other);
    CHECK(linesOf(s.draw(), kPalette.aiAgent).size() == 3);
}

void testThePathTargetAndVelocity() {
    Scene s;
    NavAgentComponent& agent = s.registry.emplace<NavAgentComponent>(s.unit);
    CHECK(linesOf(s.draw(), kPalette.aiPath).empty());   // going nowhere

    agent.state.goal = NavAgentComponent::Goal::Path;
    agent.state.status = NavAgentComponent::Status::Moving;
    agent.state.path = {glm::vec3(3.0f, 0.0f, 2.0f), glm::vec3(3.0f, 0.0f, 5.0f)};
    agent.state.target = agent.state.path.back();
    std::vector<Segment> path = linesOf(s.draw(), kPalette.aiPath);
    CHECK_MSG(hasLine(path, {1.0f, 0.05f, 2.0f}, {3.0f, 0.05f, 2.0f}) && hasLine(path, {3.0f, 0.05f, 2.0f}, {3.0f, 0.05f, 5.0f}), listed(path));
    CHECK_MSG(path.size() == 2 + 12, std::to_string(path.size()));   // the way and a ring of twelve at its end
    bool ringed = true;
    for (size_t i = 2; i < path.size(); ++i) ringed = ringed && std::fabs(glm::length(path[i].from - glm::vec3(3.0f, 0.05f, 5.0f)) - 0.25f) < 1e-3f;
    CHECK_MSG(ringed, listed(path));

    agent.state.cursor = 1;
    path = linesOf(s.draw(), kPalette.aiPath);
    CHECK_MSG(path.size() == 1 + 12 && hasLine(path, {1.0f, 0.05f, 2.0f}, {3.0f, 0.05f, 5.0f}), listed(path));

    agent.state.goal = NavAgentComponent::Goal::Direct;
    agent.state.path.clear();
    agent.state.cursor = 0;
    agent.state.target = glm::vec3(7.0f, 0.0f, 2.0f);
    path = linesOf(s.draw(), kPalette.aiPath);
    CHECK_MSG(path.size() == 1 + 12 && hasLine(path, {1.0f, 0.05f, 2.0f}, {7.0f, 0.05f, 2.0f}), listed(path));
    agent.state.status = NavAgentComponent::Status::Arrived;
    CHECK(linesOf(s.draw(), kPalette.aiPath).empty());
    agent.state.status = NavAgentComponent::Status::Stuck;   // a stuck unit still has somewhere it wanted to go
    CHECK(linesOf(s.draw(), kPalette.aiPath).size() == 13);

    CHECK(linesOf(s.draw(), kPalette.aiVelocity).empty());
    agent.state.velocity = glm::vec2(2.0f, 0.0f);   // half a second of it
    const std::vector<Segment> velocity = linesOf(s.draw(), kPalette.aiVelocity);
    CHECK_MSG(hasLine(velocity, {1.0f, 0.05f, 2.0f}, {2.0f, 0.05f, 2.0f}) && velocity.size() == 5, listed(velocity));

    // What the crowd says it wanted, from the game's store (one more unit before it, so that the slot is found by key).
    CrowdStore crowd;
    crowd.Add(999, glm::vec2(9.0f, 9.0f), glm::vec2(0.0f), glm::vec2(1.0f, 0.0f), 0.5f, 5.0f);
    crowd.Add(SpatialKey(s.registry, s.unit), glm::vec2(1.0f, 2.0f), glm::vec2(2.0f, 0.0f), glm::vec2(0.0f, 4.0f), 0.5f, 5.0f);
    CHECK(linesOf(s.draw(), kPalette.aiPreferred).empty());
    AiDebug::Settings settings;
    settings.crowd = &crowd;
    s.registry.ctx().emplace<AiDebug::Settings>(settings);
    const std::vector<Segment> wanted = linesOf(s.draw(), kPalette.aiPreferred);
    CHECK_MSG(hasLine(wanted, {1.0f, 0.05f, 2.0f}, {1.0f, 0.05f, 4.0f}), listed(wanted));
}

void testTheBlackboardsLinksAndPoints() {
    Scene s(kSees);
    const entt::entity enemy = makeUnit(s.registry, 4.0f, 4.0f);
    EntityIds::Assign(s.registry, enemy);
    CHECK(linesOf(s.draw(), kPalette.aiLink).empty() && linesOf(s.draw(), kPalette.aiPoint).empty());
    CHECK(s.world.SetId(s.id, s.world.Key("enemy"), idOf(s.registry, enemy)));
    CHECK(s.world.SetVec3(s.id, s.world.Key("goal"), glm::vec3(2.0f, 0.0f, 7.0f)));
    const std::vector<Segment> link = linesOf(s.draw(), kPalette.aiLink);
    CHECK_MSG(link.size() == 1 && hasLine(link, {1.0f, 0.05f, 2.0f}, {4.0f, 0.05f, 4.0f}), listed(link));
    const std::vector<Segment> point = linesOf(s.draw(), kPalette.aiPoint);
    CHECK_MSG(point.size() == 3 && hasLine(point, {1.8f, 0.05f, 7.0f}, {2.2f, 0.05f, 7.0f}), listed(point));
    CHECK(s.world.SetId(s.id, s.world.Key("enemy"), 12345));   // nothing has that id
    CHECK(linesOf(s.draw(), kPalette.aiLink).empty());
}

void testThePerceptionCone() {
    Scene s(kSees);
    NavAgentComponent& agent = s.registry.emplace<NavAgentComponent>(s.unit);
    agent.state.heading = glm::vec2(1.0f, 0.0f);   // +x
    const float c = std::sqrt(0.5f);
    const glm::vec3 centre(1.0f, 0.05f, 2.0f);
    std::vector<Segment> cone = linesOf(s.draw(), kPalette.aiPerception);
    CHECK_MSG(hasLine(cone, centre, centre + glm::vec3(5.0f * c, 0.0f, 5.0f * c)) && hasLine(cone, centre, centre + glm::vec3(5.0f * c, 0.0f, -5.0f * c)), listed(cone));
    const auto allInside = [&](const std::vector<Segment>& lines, float halfDegrees) {
        for (const Segment& line : lines) {
            if (near(line.from, centre)) continue;
            for (const glm::vec3& p : {line.from, line.to}) {
                const glm::vec3 d = p - centre;
                if (std::fabs(glm::length(d) - 5.0f) > 1e-3f) return false;
                if (std::atan2(std::fabs(d.z), d.x) > glm::radians(halfDegrees) + 1e-3f) return false;
            }
        }
        return true;
    };
    CHECK_MSG(cone.size() > 2 && allInside(cone, 45.0f), listed(cone));
    CHECK_MSG(!allInside(cone, 30.0f), "the arc does not reach the edges");

    // No heading yet: the transform's yaw, which on XZ is +z at rest and turns to +x.
    agent.state.heading = glm::vec2(0.0f);
    cone = linesOf(s.draw(), kPalette.aiPerception);
    CHECK_MSG(hasLine(cone, centre, centre + glm::vec3(5.0f * c, 0.0f, 5.0f * c)) && hasLine(cone, centre, centre + glm::vec3(-5.0f * c, 0.0f, 5.0f * c)), listed(cone));
    s.registry.get<TransformComponent>(s.unit).rotation.y = glm::half_pi<float>();
    cone = linesOf(s.draw(), kPalette.aiPerception);
    CHECK_MSG(hasLine(cone, centre, centre + glm::vec3(5.0f * c, 0.0f, 5.0f * c)) && hasLine(cone, centre, centre + glm::vec3(5.0f * c, 0.0f, -5.0f * c)), listed(cone));

    // No angle, or a whole turn: a circle with no edges; no range: nothing.
    CHECK(s.world.SetFloat(s.id, s.world.Key("perception.angle"), 360.0f));
    cone = linesOf(s.draw(), kPalette.aiPerception);
    bool touches = false;
    bool behind = false;
    for (const Segment& line : cone) {
        touches = touches || near(line.from, centre) || near(line.to, centre);
        behind = behind || line.from.x < centre.x - 4.0f;
    }
    CHECK_MSG(!cone.empty() && !touches && behind, listed(cone));
    CHECK(s.world.SetFloat(s.id, s.world.Key("perception.range"), 0.0f));
    CHECK(linesOf(s.draw(), kPalette.aiPerception).empty());

    // Another key name, and a brain without one.
    CHECK(s.world.SetFloat(s.id, s.world.Key("perception.range"), 5.0f));
    AiDebug::Settings settings;
    settings.rangeKey = "sight";
    s.registry.ctx().emplace<AiDebug::Settings>(settings);
    CHECK(linesOf(s.draw(), kPalette.aiPerception).empty());
}

void testAnXyWorld() {
    Scene s;
    s.registry.get<TransformComponent>(s.unit).position = glm::vec3(1.0f, 2.0f, 0.0f);
    NavAgentComponent& agent = s.registry.emplace<NavAgentComponent>(s.unit);
    agent.state.velocity = glm::vec2(0.0f, 2.0f);
    AiDebug::Settings settings;
    settings.plane = NavBounds::Plane::XY;
    s.registry.ctx().emplace<AiDebug::Settings>(settings);
    const std::vector<Segment> velocity = linesOf(s.draw(), kPalette.aiVelocity);
    CHECK_MSG(hasLine(velocity, {1.0f, 2.0f, 0.05f}, {1.0f, 3.0f, 0.05f}), listed(velocity));
}

void testTheSharedDebugDraw() {
    Scene s;
    WorldShapes shapes;
    DebugDrawSettings off;
    CHECK(!off.Any());
    CHECK(DebugDraw::Emit(s.registry, shapes, off, nullptr).aiLines == 0 && shapes.Empty());
    DebugDrawSettings ai;
    ai.ai = true;
    CHECK(ai.Any());
    const DebugDrawStats stats = DebugDraw::Emit(s.registry, shapes, ai, nullptr);
    CHECK(stats.aiLines == 3 && stats.TotalLines() == 3 && shapes.LineCount() == 3);
    const std::string block = DebugDraw::FormatDebugDrawBlock({stats}, ai);
    CHECK_MSG(block.find("  AI lines: 3 (worst 3)\n") != std::string::npos, block);
    CHECK(DebugDraw::FormatDebugDrawBlock({stats}, off).empty());
    for (const glm::vec4& colour : {kPalette.aiAgent, kPalette.aiPath, kPalette.aiLink, kPalette.aiPoint, kPalette.aiVelocity, kPalette.aiPreferred, kPalette.aiPerception}) {
        CHECK(colour.x <= 0.8f && colour.y <= 0.8f && colour.z <= 0.8f);
    }
}

void testTheLabels() {
    Scene s;
    s.registry.emplace<TagComponent>(s.unit).tag = "scout";
    CHECK(AiDebug::CollectLabels(s.registry).empty());   // only the watched are labelled
    CHECK(s.world.Trace().Watch(s.id));
    std::vector<AiDebug::Label> labels = AiDebug::CollectLabels(s.registry);
    CHECK(labels.size() == 1);
    if (labels.size() == 1) {
        CHECK(labels[0].id == s.id && near(labels[0].position, {1.0f, 2.0f, 2.0f}));
        CHECK_TEXT(labels[0].text, "scout | t: [Idle]");   // not thought yet
    }
    s.world.Update(s.registry);
    labels = AiDebug::CollectLabels(s.registry);
    if (labels.size() == 1) CHECK_TEXT(labels[0].text, "scout | t: wander [Running]");
    CHECK(s.world.SetInt(s.id, s.world.Key("go"), 1));
    s.world.Update(s.registry);
    labels = AiDebug::CollectLabels(s.registry);
    if (labels.size() == 1) CHECK_TEXT(labels[0].text, "scout | t: count [Running]");

    loads(s.world, "s", kStates);
    const entt::entity second = makeUnit(s.registry);
    CHECK(s.world.Add(s.registry, second, "s"));
    CHECK(s.world.Trace().Watch(idOf(s.registry, second)));
    loads(s.world, "o", R"({"Version": 1, "Tree": {"Type": "Action", "Leaf": "arrive"}})");
    const entt::entity third = makeUnit(s.registry);
    CHECK(s.world.Add(s.registry, third, "o"));
    CHECK(s.world.Trace().Watch(idOf(s.registry, third)));
    s.world.Update(s.registry);
    labels = AiDebug::CollectLabels(s.registry);
    CHECK(labels.size() == 3);
    if (labels.size() == 3) {
        CHECK_TEXT(labels[1].text, "#" + std::to_string(idOf(s.registry, second)) + " | s: Idle [Running]");
        CHECK_TEXT(labels[2].text, "#" + std::to_string(idOf(s.registry, third)) + " | o: [Success]");
    }
}


// ---- the panel ----------------------------------------------------------------------------------------------------------------------------------

struct HeadlessImGui {
    HeadlessImGui() {
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(1280.0f, 2000.0f);
        io.DeltaTime = 1.0f / 60.0f;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.IniFilename = nullptr;
        io.AddFocusEvent(true);
    }
    ~HeadlessImGui() { ImGui::DestroyContext(); }
    HeadlessImGui(const HeadlessImGui&) = delete;
    HeadlessImGui& operator=(const HeadlessImGui&) = delete;
};

int drawnVertices() {
    int total = 0;
    const ImDrawData* data = ImGui::GetDrawData();
    for (int n = 0; n < data->CmdListsCount; ++n) total += data->CmdLists[n]->VtxBuffer.Size;
    return total;
}

size_t storages(const entt::registry& registry) {
    size_t n = 0;
    for (auto&& storage : registry.storage()) {
        (void)storage;
        ++n;
    }
    return n;
}

void testThePanelReadsAndWatches() {
    Scene s;
    s.registry.emplace<TagComponent>(s.unit).tag = "scout";
    const entt::entity other = makeUnit(s.registry, 5.0f, 5.0f);
    CHECK(s.world.Add(s.registry, other, "t"));
    const uint64_t otherId = idOf(s.registry, other);
    s.world.Update(s.registry);

    AiDebugPanel panel;
    CHECK(!panel.IsOpen());
    panel.Open();
    CHECK(panel.IsOpen());
    HeadlessImGui imgui;
    bool isError = false;
    const auto draw = [&] {
        for (int i = 0; i < 3; ++i) {
            ImGui::NewFrame();
            const std::string said = panel.OnImGuiRender(s.registry, isError);
            ImGui::Render();
            CHECK_MSG(said.empty() && !isError, said);
        }
        return drawnVertices();
    };
    const int listOnly = draw();
    CHECK(listOnly > 100);

    panel.Follow(s.registry, s.unit);
    CHECK(panel.World() == "w" && panel.Agent() == s.id);
    const int chosen = draw();
    CHECK_MSG(chosen > listOnly + 400, std::to_string(listOnly) + " " + std::to_string(chosen));   // the tree and the blackboard

    // The panel's own choice stands while the hierarchy's selection stays; a new selection of a non-agent leaves it.
    panel.Select("w", otherId);
    panel.Follow(s.registry, s.unit);
    CHECK(panel.Agent() == otherId);
    panel.Follow(s.registry, makeUnit(s.registry));
    CHECK(panel.Agent() == otherId);
    panel.Follow(s.registry, s.unit);
    CHECK(panel.Agent() == s.id);

    CHECK(!panel.Watch(s.registry, "w", 999, true));
    CHECK(!panel.Watch(s.registry, "none", s.id, true));
    CHECK(!s.world.Trace().Watching(s.id));
    CHECK(panel.Watch(s.registry, "w", s.id, true));
    CHECK(s.world.Trace().Watching(s.id));
    s.world.Update(s.registry);
    s.world.Update(s.registry);
    CHECK_MSG(draw() > chosen + 200, "its recent thinks are listed");
    CHECK(!AiDebug::History(s.world, s.id, 1).empty() && AiDebug::History(s.world, s.id, 1).find("think tick 2 ") == 0 && AiDebug::History(s.world, otherId, 5).empty());

    // Reading it moves nothing: the state, the AI bytes and the registry's pools are what they were.
    const uint64_t hash = StateHash::Compute(s.registry);
    const std::string bytes = s.world.Encode();
    const size_t pools = storages(s.registry);
    draw();
    CHECK(StateHash::Compute(s.registry) == hash && s.world.Encode() == bytes && storages(s.registry) == pools);

    // The write button.
    const std::filesystem::path folder = std::filesystem::temp_directory_path() / "ss_hs9_panel";
    std::filesystem::remove_all(folder);
    std::filesystem::create_directories(folder);
    const std::string path = (folder / "t.txt").string();
    const std::string said = panel.WriteTrace(s.registry, path, isError);
    CHECK_MSG(!isError && said.find(path) != std::string::npos, said);
    {
        std::ifstream in(path, std::ios::binary);
        CHECK_TEXT(std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()), AiDebug::Dump(s.registry));
    }
    CHECK(!panel.WriteTrace(s.registry, (folder / "no" / "t.txt").string(), isError).empty() && isError);
    std::filesystem::remove_all(folder);

    CHECK(panel.Watch(s.registry, "w", s.id, false));
    CHECK(!s.world.Trace().Watching(s.id));

    // Selected before its world is published (a level still starting): picked up once it is, and only then.
    AiDebugPanel early;
    AiWorld::Publish(s.registry, "w", nullptr);
    early.Follow(s.registry, s.unit);
    CHECK(early.Agent() == 0);
    AiWorld::Publish(s.registry, "w", &s.world);
    early.Follow(s.registry, s.unit);
    CHECK(early.Agent() == s.id);
    early.Select("w", otherId);
    early.Follow(s.registry, s.unit);
    CHECK(early.Agent() == otherId);

    panel.Close();
    CHECK(!panel.IsOpen());
}

void testTheLabelsOverThePicture() {
    Scene s;
    s.registry.emplace<TagComponent>(s.unit).tag = "scout";
    CHECK(s.world.Trace().Watch(s.id));
    DebugDrawSettings& settings = s.registry.ctx().emplace<DebugDrawSettings>();
    HeadlessImGui imgui;
    const UIRect screen{glm::vec2(0.0f), glm::vec2(1280.0f, 720.0f)};
    const glm::mat4 ahead = glm::ortho(-10.0f, 10.0f, -10.0f, 10.0f, -100.0f, 100.0f);
    const glm::mat4 behind = glm::perspective(glm::radians(60.0f), 16.0f / 9.0f, 0.1f, 100.0f) *
                             glm::lookAt(glm::vec3(0.0f, 0.0f, -10.0f), glm::vec3(0.0f, 0.0f, -20.0f), glm::vec3(0.0f, 1.0f, 0.0f));
    const auto draw = [&](const glm::mat4& viewProj, size_t& drawn) {
        ImGui::NewFrame();
        ImGui::SetNextWindowSize(ImVec2(1280.0f, 720.0f));
        ImGui::Begin("over", nullptr, ImGuiWindowFlags_NoDecoration);
        drawn = DrawAiLabels(s.registry, viewProj, screen, *ImGui::GetWindowDrawList());
        ImGui::End();
        ImGui::Render();
        return drawnVertices();
    };
    size_t drawn = 9;
    const int off = draw(ahead, drawn);
    CHECK(drawn == 0);   // the switch is off
    settings.ai = true;
    const int on = draw(ahead, drawn);
    CHECK_MSG(drawn == 1 && on > off + 40, std::to_string(drawn) + " " + std::to_string(on - off));
    draw(behind, drawn);
    CHECK(drawn == 0);   // behind the camera
}

// "Selected only" (DebugDrawSettings): the lines and the labels of the selected unit, and of what is under it, and no other's.
void testSelectedOnlyFiltersTheOverlayAndTheLabels() {
    Scene s;
    const entt::entity second = makeUnit(s.registry, 5.0f);
    CHECK(s.world.Add(s.registry, second, "t"));
    CHECK(s.world.Trace().Watch(s.id));
    CHECK(s.world.Trace().Watch(idOf(s.registry, second)));
    s.world.Update(s.registry);
    DebugDrawSettings& settings = s.registry.ctx().emplace<DebugDrawSettings>();
    settings.ai = true;
    const auto lines = [&] {
        WorldShapes shapes;
        return DebugDraw::Emit(s.registry, shapes, settings, nullptr).aiLines;
    };
    HeadlessImGui imgui;
    const UIRect screen{glm::vec2(0.0f), glm::vec2(1280.0f, 720.0f)};
    const glm::mat4 ahead = glm::ortho(-10.0f, 10.0f, -10.0f, 10.0f, -100.0f, 100.0f);
    const auto labels = [&] {
        ImGui::NewFrame();
        ImGui::SetNextWindowSize(ImVec2(1280.0f, 720.0f));
        ImGui::Begin("over", nullptr, ImGuiWindowFlags_NoDecoration);
        const size_t drawn = DrawAiLabels(s.registry, ahead, screen, *ImGui::GetWindowDrawList());
        ImGui::End();
        ImGui::Render();
        return drawn;
    };
    const uint32_t both = lines();
    CHECK(both == 6 && labels() == 2);
    settings.selectedOnly = true;
    settings.selected = second;
    CHECK_MSG(lines() == 3 && labels() == 1, "the selected unit alone");
    settings.selected = entt::null;
    CHECK_MSG(lines() == 0 && labels() == 0, "nothing selected, nothing drawn");
    settings.selectedOnly = false;
    CHECK(lines() == both && labels() == 2);
}


// ---- the simulation does not see any of it ---------------------------------------------------------------------------------------------------------

// A leaf that draws a random number and orders a walk there: what a trace must not disturb (the stream, the commands, the units).
AiStatus stroll(AiContext& c) {
    const float x = c.Random().Range(2.0f, 30.0f);
    const float z = c.Random().Range(2.0f, 30.0f);
    c.SetVec3(c.Key("goal"), glm::vec3(x, 0.0f, z));
    c.Issue(CommandType::Move, glm::vec3(x, 0.0f, z));
    return AiStatus::Success;
}

std::string walkerBrain(int rest) {
    return std::string("{\"Version\": 1, \"Period\": 3, \"Blackboard\": [{\"Key\": \"goal\", \"Type\": \"Vec3\"}, {\"Key\": \"perception.range\", \"Type\": \"Float\", \"Default\": 4}], ") +
           "\"Tree\": {\"Type\": \"Sequence\", \"Children\": [{\"Type\": \"Action\", \"Leaf\": \"stroll\"}, {\"Type\": \"Wait\", \"Ticks\": " + std::to_string(rest) + "}]}}";
}

constexpr float kTick = 1.0f / 60.0f;

struct Game {
    AiLeafRegistry leaves;
    std::unique_ptr<AiWorld> world;
    OrderWorld orders;
    CrowdStore crowd;
    std::vector<Command> commands;
    bool watchAll{false};   // and look at everything, every tick
    size_t looked{0};       // characters and lines looked at, so that the looking is not nothing

    explicit Game(int rest = 20) {
        CHECK(leaves.RegisterAction("stroll", stroll));
        world = std::make_unique<AiWorld>(leaves, AiSettings{5});
        CHECK(loads(*world, "walker", walkerBrain(rest)));
        orders.nav.crowd = &crowd;
    }

    void add(entt::registry& registry) {
        std::vector<entt::entity> units;
        for (const entt::entity e : registry.view<const NavAgentComponent>()) units.push_back(e);
        std::sort(units.begin(), units.end(), [&registry](entt::entity a, entt::entity b) { return EntityIds::Before(registry, a, b); });
        for (const entt::entity e : units) CHECK(world->Add(registry, e, "walker"));
    }

    void look(entt::registry& registry) {
        for (const uint64_t id : world->Agents()) {
            if (!world->Trace().Watching(id)) CHECK(world->Trace().Watch(id, 8));
        }
        AiDebug::Settings settings;
        settings.crowd = &crowd;
        registry.ctx().insert_or_assign<AiDebug::Settings>(std::move(settings));
        DebugDrawSettings draw;
        draw.ai = true;
        draw.colliders = true;
        WorldShapes shapes;
        looked += DebugDraw::Emit(registry, shapes, draw, nullptr).aiLines;
        looked += AiDebug::CollectLabels(registry).size();
        for (const uint64_t id : world->Agents()) looked += AiDebug::Describe(*world, id).size() + AiDebug::History(*world, id, 4).size();
        looked += AiDebug::Dump(registry).size();
    }

    void step(entt::registry& registry) {
        commands.clear();
        AiInputs inputs;
        inputs.commands = &commands;
        world->Update(registry, inputs);
        OrderSystem::Update(registry, commands, orders);
        NavAgentSystem::Update(registry, orders.nav, kTick);
        if (watchAll) look(registry);
    }
};

void makeWalkers(entt::registry& registry, bool assign) {
    for (int i = 0; i < 12; ++i) {
        const entt::entity e = makeUnit(registry, 4.0f + static_cast<float>(i % 4) * 2.0f, 4.0f + static_cast<float>(i / 4) * 2.0f);
        registry.emplace<NavAgentComponent>(e).maxSpeed = 3.0f;
        registry.emplace<OwnerComponent>(e, OwnerComponent{PlayerId{1}, TeamId{1}});
        if (assign) EntityIds::Assign(registry, e);
    }
}

struct Run {
    std::vector<uint64_t> hashes;
    std::string bytes;
    std::string places;
    size_t looked{0};
};

// `disturb` at tick 40: 1 one blackboard value, 2 a text label made as an entity (what labels would be if they were entities).
Run play(bool looking, int disturb = 0) {
    Run run;
    Game game;
    game.watchAll = false;
    entt::registry registry;
    EntityIds::Attach(registry);
    makeWalkers(registry, true);
    game.add(registry);
    AiWorld::Publish(registry, "game.ai", game.world.get());
    SimulationClock& clock = registry.ctx().emplace<SimulationClock>();
    for (int tick = 1; tick <= 120; ++tick) {
        clock.tick = static_cast<uint64_t>(tick);
        clock.runTick = static_cast<uint64_t>(tick);
        if (tick == 10) game.watchAll = looking;   // watching starts in the middle of a run
        game.step(registry);
        if (tick == 40 && disturb == 1) CHECK(game.world->SetVec3(game.world->Agents()[5], game.world->Key("goal"), glm::vec3(1.0f, 0.0f, 1.0f)));
        if (tick == 40 && disturb == 2) registry.emplace<UITextComponent>(registry.create()).text = "walker";
        run.hashes.push_back(StateHash::Compute(registry));
    }
    run.bytes = game.world->Encode();
    for (const entt::entity e : registry.view<const NavAgentComponent, const TransformComponent>()) {
        const glm::vec3 p = registry.get<TransformComponent>(e).position;
        run.places += std::to_string(std::bit_cast<uint32_t>(p.x)) + "," + std::to_string(std::bit_cast<uint32_t>(p.z)) + " ";
    }
    run.looked = game.looked;
    AiWorld::Publish(registry, "game.ai", nullptr);
    return run;
}

void testLookingDoesNotMoveTheSimulation() {
    StateHash::ClearContributors();
    StateHash::RegisterExtendedCoverage();
    RuntimeState::ClearContributors();
    CHECK(AiWorld::RegisterContributor("game.ai"));
    const Run plain = play(false);
    const Run watched = play(true);
    CHECK(plain.looked == 0 && watched.looked > 100000);
    CHECK_MSG(plain.hashes == watched.hashes, "watching, drawing, labelling and dumping every tick moved the state hash");
    CHECK(plain.bytes == watched.bytes && plain.places == watched.places);
    CHECK(plain.hashes.front() != plain.hashes.back());   // the units move
    // Controls: the comparison sees one changed value, and labels that were entities.
    const Run nudged = play(false, 1);
    CHECK(nudged.hashes[38] == plain.hashes[38] && nudged.hashes[39] != plain.hashes[39]);
    const Run labelled = play(false, 2);
    CHECK_MSG(labelled.hashes[38] == plain.hashes[38] && labelled.hashes[39] != plain.hashes[39], "an entity for a label would be in the state hash");
    StateHash::ClearContributors();
    RuntimeState::ClearContributors();
    StateHash::RegisterExtendedCoverage();
}

struct GameLayer final : EngineLayer {
    Game* game;
    explicit GameLayer(Game& g) : game(&g) {}
    const char* Name() const override { return "AiDebugGame"; }
    void OnAttach(entt::registry& registry) override { AiWorld::Publish(registry, "game.ai", game->world.get()); }
    void OnDetach(entt::registry& registry) override { AiWorld::Publish(registry, "game.ai", nullptr); }
    void OnFixedUpdate(entt::registry& registry, float) override {
        const auto* clock = registry.ctx().find<const SimulationClock>();
        if (clock != nullptr && clock->tick == 1) game->add(registry);
        game->step(registry);
    }
};

void restProcess() {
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

// Recorded with nothing looked at, replayed with everything looked at.
void testARecordingReplaysWhileWatched() {
    StateHash::ClearContributors();
    StateHash::RegisterExtendedCoverage();
    RuntimeState::ClearContributors();
    CHECK(AiWorld::RegisterContributor("game.ai"));
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "ss_hs9_replay";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);
    const std::filesystem::path scene = root / "walkers.scene";
    {
        entt::registry registry;
        EntityIds::Attach(registry);
        makeWalkers(registry, true);
        CHECK(SceneSerializer::Serialize(registry, scene.string()).ok);
    }
    const auto run = [&](const LaunchOptions& options, int rest, bool looking, std::string& said, size_t& looked) {
        restProcess();
        Game game(rest);
        game.watchAll = looking;
        std::ostringstream outText;
        std::ostringstream errText;
        const int code = RunHeadless(options, nullptr, [&](SimulationHost& host) { host.PushLayer(std::make_unique<GameLayer>(game)); }, {&outText, &errText});
        said = outText.str() + errText.str();
        looked = game.looked;
        restProcess();
        return code;
    };
    LaunchOptions record;
    record.headless = true;
    record.scenePath = scene.string();
    record.maxFrames = 200;
    record.fixedDelta = kTick;
    record.recordPath = (root / "run.replay").string();
    std::string said;
    size_t looked = 0;
    CHECK_MSG(run(record, 20, false, said, looked) == 0, said);
    CHECK(looked == 0);
    LaunchOptions replay = record;
    replay.maxFrames = 0;
    replay.recordPath.clear();
    replay.replayPath = record.recordPath;
    CHECK_MSG(run(replay, 20, true, said, looked) == 0, said);
    CHECK_MSG(said.find("Replay reproduced 200 of 200") != std::string::npos, said);
    CHECK(looked > 100000);
    // Control: a brain that rests one tick longer does not reproduce it.
    CHECK_MSG(run(replay, 21, true, said, looked) == 1, said);
    CHECK_MSG(said.find("Replay diverged at tick") != std::string::npos, said);
    std::filesystem::remove_all(root);
    StateHash::ClearContributors();
    RuntimeState::ClearContributors();
    StateHash::RegisterExtendedCoverage();
}

// ---- off, it allocates nothing ---------------------------------------------------------------------------------------------------------------------

void testNothingWatchedAllocatesNothing() {
    AiLeafRegistry leaves;
    registerLeaves(leaves);
    AiWorld world(leaves);
    loads(world, "t", kTree);
    loads(world, "s", kStates);
    entt::registry registry;
    for (int i = 0; i < 40; ++i) {
        const entt::entity unit = makeUnit(registry);
        CHECK(world.Add(registry, unit, i % 2 == 0 ? "t" : "s"));
    }
    const uint64_t first = world.Agents().front();
    for (int i = 0; i < 10; ++i) world.Update(registry);
    // Set and update, with no check in the loop: a check builds a message, which allocates, and a build that cannot count checks the same number of things.
    bool written = true;
    const auto run = [&](int ticks) {
        for (int i = 0; i < ticks; ++i) {
            written = world.SetInt(first, world.Key("go"), i % 2) && written;
            world.Update(registry);
        }
    };
    if (!Allocations::Countable()) {
        std::printf("  not counted: %s\n", Allocations::WhyNotCounted());
        return;
    }
    uint64_t before = Allocations::Count();
    run(100);
    uint64_t made = Allocations::Count() - before;   // read before the message below is made, which allocates
    CHECK_MSG(made == 0, std::to_string(made) + " allocations with nothing watched");
    // Control: watched, the first thinks allocate; a full ring then allocates nothing more.
    CHECK(world.Trace().Watch(first, 4));
    before = Allocations::Count();
    world.Update(registry);
    CHECK(Allocations::Count() > before);
    run(100);
    before = Allocations::Count();
    run(100);
    made = Allocations::Count() - before;
    CHECK_MSG(made == 0, std::to_string(made) + " allocations with a full ring");
    world.Trace().UnwatchAll();
    before = Allocations::Count();
    for (int i = 0; i < 100; ++i) world.Update(registry);
    CHECK(Allocations::Count() == before);
    CHECK(written);
}

} // namespace

static void runTests() {
    testATreeThinkIsKeptStepByStep();
    testAnotherBrainGivesAnotherHistory();
    testAStateThinkKeepsItsTransitionsAndHooks();
    testCommandsAreKept();
    testTheRingKeepsTheNewest();
    testALeafMayStopItsOwnWatch();
    testAReplacedBrainForgetsAndARestoreStartsOver();
    testAddingAnAgentAgainStartsItsHistoryOver();
    testInspectShowsAnAgent();
    testPublishedWorlds();
    testDescribeAndDumpOfATree();
    testDescribeAndDumpOfAStateMachine();
    testTheValuesAndCommandsAsText();
    testTheDumpFile();
    testTheMarkTheListsAndWhoIsDrawn();
    testThePathTargetAndVelocity();
    testTheBlackboardsLinksAndPoints();
    testThePerceptionCone();
    testAnXyWorld();
    testTheSharedDebugDraw();
    testTheLabels();
    testThePanelReadsAndWatches();
    testTheLabelsOverThePicture();
    testSelectedOnlyFiltersTheOverlayAndTheLabels();
    testLookingDoesNotMoveTheSimulation();
    testARecordingReplaysWhileWatched();
    testNothingWatchedAllocatesNothing();
}

TEST_MAIN("test_aidebug", 570)
