// AI debugging (card HS9): the history of the watched agents (core/AiTrace.hpp), its text, the overlay and the labels (core/AiDebug.hpp), and the
// proof that none of it moves the simulation. CPU only, no device.

#include "TestHarness.hpp"

#include "core/AiTrace.hpp"
#include "core/AiWorld.hpp"
#include "core/Commands.hpp"
#include "core/Components.hpp"
#include "core/EntityIds.hpp"
#include "core/SimulationClock.hpp"

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include <algorithm>
#include <cstdint>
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

} // namespace

static void runTests() {
    testATreeThinkIsKeptStepByStep();
    testAnotherBrainGivesAnotherHistory();
    testAStateThinkKeepsItsTransitionsAndHooks();
    testCommandsAreKept();
    testTheRingKeepsTheNewest();
    testALeafMayStopItsOwnWatch();
    testAReplacedBrainForgetsAndARestoreStartsOver();
    testInspectShowsAnAgent();
    testPublishedWorlds();
}

TEST_MAIN("test_aidebug", 1)
