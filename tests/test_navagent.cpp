// Agent movement and steering (card HS5): the pure steering functions, the movement system (acceleration, turning, walls, ground,
// goals, arrival, stuck), its state in the hash and the checkpoint, a replay, a soak, and 20 Hz against 60 Hz. CPU only, no device.
//
// Positions on an XZ ground are (x, z) and a unit's forward is +Z; a yaw is atan2(x, z) of its heading.

#include "TestHarness.hpp"

#include "core/Activation.hpp"
#include "core/Application.hpp"
#include "core/Components.hpp"
#include "core/DetMath.hpp"
#include "core/EntityIds.hpp"
#include "core/EntityLookup.hpp"
#include "core/FlowFieldCache.hpp"
#include "core/HeightfieldCache.hpp"
#include "core/NavClearance.hpp"
#include "core/NavGrid.hpp"
#include "core/NavSystem.hpp"
#include "core/Input.hpp"
#include "core/NavAgentSystem.hpp"
#include "core/RandomService.hpp"
#include "core/RuntimeState.hpp"
#include "core/SaveGame.hpp"
#include "core/SceneSerializer.hpp"
#include "core/SimulationHost.hpp"
#include "core/StateHash.hpp"
#include "core/Steering.hpp"
#include "core/TransformSystem.hpp"
#include "editor/InspectorPanel.hpp"

#include <imgui.h>
#include <imgui_internal.h>

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <limits>
#include <string>
#include <vector>

using namespace Supersonic;
namespace fs = std::filesystem;
namespace sg = Supersonic::SaveGame;

namespace {

bool close(const glm::vec2& a, const glm::vec2& b, float tolerance = 1e-5f) {
    return std::fabs(a.x - b.x) <= tolerance && std::fabs(a.y - b.y) <= tolerance;
}

std::string show(const glm::vec2& v) { return "(" + std::to_string(v.x) + ", " + std::to_string(v.y) + ")"; }

#define CHECK_VEC(a, b) CHECK_MSG(close((a), (b)), "got " + show(a) + ", expected " + show(b))

const float kNan = std::numeric_limits<float>::quiet_NaN();
const float kInf = std::numeric_limits<float>::infinity();

// A unit with an id, at a point, as a scene would have it.
entt::entity makeUnit(entt::registry& registry, const std::string& name, const glm::vec3& at) {
    EntityIds::Attach(registry);
    const entt::entity e = registry.create();
    registry.emplace<TagComponent>(e, TagComponent{name});
    registry.emplace<TransformComponent>(e).position = at;
    registry.emplace<NavAgentComponent>(e);
    EntityIds::Assign(registry, e);
    return e;
}

// Fields of the running state, each set to something a fresh unit does not have.
void fillState(NavAgentComponent::State& s) {
    s.velocity = {1.5f, -2.25f};
    s.heading = {0.0f, -1.0f};
    s.goal = NavAgentComponent::Goal::Path;
    s.status = NavAgentComponent::Status::Moving;
    s.target = {3.0f, 0.5f, -4.0f};
    s.path = {{1.0f, 0.0f, 1.0f}, {2.0f, 0.0f, 3.0f}};
    s.cursor = 1;
    s.windowTicks = 7;
    s.windowStart = {0.25f, -0.75f};
    s.windowRemaining = 9.5f;
    s.repaths = 1;
}

bool sameState(const NavAgentComponent::State& a, const NavAgentComponent::State& b) {
    return a.velocity == b.velocity && a.heading == b.heading && a.goal == b.goal && a.status == b.status && a.target == b.target && a.path == b.path &&
           a.cursor == b.cursor && a.windowTicks == b.windowTicks && a.windowStart == b.windowStart && a.windowRemaining == b.windowRemaining &&
           a.repaths == b.repaths;
}

// A host leaves the process's input and quit latch as it found them; the next one starts from a quiet frame (tests/test_checkpoint.cpp).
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

LaunchOptions headlessOptions(const fs::path& scene, float step = 1.0f / 60.0f) {
    LaunchOptions options;
    options.headless = true;
    options.scenePath = scene.string();
    options.maxFrames = 100000;
    options.fixedDelta = step;
    return options;
}

fs::path scratch(const std::string& name) {
    const fs::path folder = fs::temp_directory_path() / ("ss_hs5_" + name);
    std::error_code ec;
    fs::remove_all(folder, ec);
    fs::create_directories(folder, ec);
    return folder;
}

} // namespace

// ---- steering ------------------------------------------------------------------------------------------------------------------

static void testLimitSeekAndFlee() {
    CHECK_VEC(Steering::Limit({3, 4}, 10.0f), glm::vec2(3, 4));
    CHECK_VEC(Steering::Limit({3, 4}, 2.5f), glm::vec2(1.5f, 2.0f));
    CHECK_VEC(Steering::Limit({0, 0}, 1.0f), glm::vec2(0));
    CHECK_VEC(Steering::Limit({3, 4}, -1.0f), glm::vec2(0));
    CHECK_VEC(Steering::Limit({kNan, 4}, 1.0f), glm::vec2(0));

    CHECK_VEC(Steering::Seek({0, 0}, {3, 4}, 10.0f), glm::vec2(6, 8));
    CHECK_VEC(Steering::Seek({1, 1}, {4, 5}, 5.0f), glm::vec2(3, 4));
    CHECK_VEC(Steering::Seek({2, 2}, {2, 2}, 5.0f), glm::vec2(0));
    CHECK_VEC(Steering::Flee({0, 0}, {3, 4}, 10.0f), glm::vec2(-6, -8));
    CHECK_VEC(Steering::Flee({2, 2}, {2, 2}, 5.0f), glm::vec2(0));
    for (const float bad : {kNan, kInf}) {
        CHECK_VEC(Steering::Seek({bad, 0}, {1, 0}, 4.0f), glm::vec2(0));
        CHECK_VEC(Steering::Flee({0, 0}, {bad, 0}, 4.0f), glm::vec2(0));
    }
    CHECK_VEC(Steering::Seek({0, 0}, {1, 0}, -4.0f), glm::vec2(0));
    CHECK_VEC(Steering::Seek({0, 0}, {1, 0}, kNan), glm::vec2(0));
}

static void testArriveBrakesAndDoesNotOvershoot() {
    // Far away: full speed. The control beside it: near, it is not.
    CHECK_VEC(Steering::Arrive({0, 0}, {10, 0}, 4.0f, 16.0f, 0.05f), glm::vec2(4, 0));
    // What a unit stepped in ticks can stop from: v dt + (v^2 / 2a - v dt / 2) = d, so v = sqrt((a dt / 2)^2 + 2 a d) - a dt / 2.
    CHECK_VEC(Steering::Arrive({0, 0}, {0.25f, 0}, 4.0f, 16.0f, 0.05f), glm::vec2(std::sqrt(8.16f) - 0.4f, 0));
    // Braking by a dt a tick from that speed ends on the target, not past it.
    {
        float at = 0.0f;
        float speed = 4.0f;
        float furthest = 0.0f;
        for (int tick = 0; tick < 60; ++tick) {
            const float wanted = Steering::Arrive({at, 0}, {3.0f, 0}, 4.0f, 16.0f, 0.05f).x;
            speed += std::max(-0.8f, std::min(0.8f, wanted - speed));
            at += speed * 0.05f;
            furthest = std::max(furthest, at);
        }
        CHECK_MSG(furthest < 3.02f, "overshot to " + std::to_string(furthest));
        CHECK_NEAR(at, 3.0f);
    }
    // The last step: no further than the target.
    CHECK_VEC(Steering::Arrive({0, 0}, {0.01f, 0}, 4.0f, 16.0f, 0.05f), glm::vec2(0.2f, 0));
    CHECK_VEC(Steering::Arrive({0, 0}, {0, -0.01f}, 4.0f, 16.0f, 0.05f), glm::vec2(0, -0.2f));
    // No acceleration limit: only the step's. No dt: only the braking's.
    CHECK_VEC(Steering::Arrive({0, 0}, {0.25f, 0}, 4.0f, 0.0f, 0.05f), glm::vec2(4, 0));
    CHECK_VEC(Steering::Arrive({0, 0}, {0.25f, 0}, 4.0f, 16.0f, 0.0f), glm::vec2(std::sqrt(8.0f), 0));
    CHECK_VEC(Steering::Arrive({1, 1}, {1, 1}, 4.0f, 16.0f, 0.05f), glm::vec2(0));
    CHECK_VEC(Steering::Arrive({0, 0}, {kInf, 0}, 4.0f, 16.0f, 0.05f), glm::vec2(0));
}

static void testPursueLeadsAMovingTarget() {
    // 8 m at 4 m/s is 2 s: the target will be at (8, 8), and the control, standing still, is chased where it is.
    CHECK_VEC(Steering::Pursue({0, 0}, {8, 0}, {0, 4}, 4.0f), glm::vec2(std::sqrt(8.0f), std::sqrt(8.0f)));
    CHECK_VEC(Steering::Pursue({0, 0}, {8, 0}, {0, 0}, 4.0f), glm::vec2(4, 0));
    CHECK_VEC(Steering::Pursue({0, 0}, {8, 0}, {kNan, 0}, 4.0f), glm::vec2(0));
    CHECK_VEC(Steering::Pursue({0, 0}, {8, 0}, {0, 4}, 0.0f), glm::vec2(0));
}

static void testWanderIsARandomWalkOfTheCallersStream() {
    RandomStream still(42);
    float angle = 0.0f;
    CHECK_VEC(Steering::Wander(angle, 3.0f, 0.0f, 0.1f, still), glm::vec2(3, 0));
    CHECK_MSG(still.State() == 42u && angle == 0.0f, "no jitter, no draw");

    RandomStream stream(42);
    RandomStream copy(42);
    const float step = copy.Range(-0.1f, 0.1f);
    const glm::vec2 v = Steering::Wander(angle, 3.0f, 1.0f, 0.1f, stream);
    CHECK_MSG(angle == step, "the angle moves by the draw");
    CHECK_VEC(v, glm::vec2(DetMath::cos(step), DetMath::sin(step)) * 3.0f);
    CHECK_MSG(stream.State() == copy.State(), "exactly one draw");
    CHECK_MSG(std::fabs(angle) <= 0.1f, "no more than jitter * dt");

    // Another stream walks elsewhere.
    RandomStream other(43);
    float otherAngle = 0.0f;
    float sameAngle = 0.0f;
    RandomStream same(42);
    for (int i = 0; i < 20; ++i) {
        Steering::Wander(otherAngle, 3.0f, 1.0f, 0.1f, other);
        Steering::Wander(sameAngle, 3.0f, 1.0f, 0.1f, same);
    }
    float walk = 0.0f;
    RandomStream again(42);
    for (int i = 0; i < 20; ++i) Steering::Wander(walk, 3.0f, 1.0f, 0.1f, again);
    CHECK_MSG(walk == sameAngle, "the walk is the stream's");
    CHECK_MSG(walk != otherAngle, "and another stream's is another");

    float kept = 0.5f;
    CHECK_VEC(Steering::Wander(kept, kNan, 1.0f, 0.1f, again), glm::vec2(0));
    CHECK_MSG(kept == 0.5f, "a bad speed moves nothing");
}

static void testSeparatePushesAwayByHowDeepTheOverlapIs() {
    using Steering::Neighbour;
    const std::vector<Neighbour> one{{{0.5f, 0.0f}, 0.5f, 2}};
    CHECK_VEC(Steering::Separate({0, 0}, 0.5f, 1, one, 4.0f), glm::vec2(-2, 0));
    const std::vector<Neighbour> touching{{{1.0f, 0.0f}, 0.5f, 2}};
    CHECK_VEC(Steering::Separate({0, 0}, 0.5f, 1, touching, 4.0f), glm::vec2(0));
    const std::vector<Neighbour> margin{{{1.2f, 0.0f}, 0.5f, 2}};
    CHECK_VEC(Steering::Separate({0, 0}, 0.5f, 1, margin, 4.0f), glm::vec2(0));
    CHECK_VEC(Steering::Separate({0, 0}, 0.5f, 1, margin, 4.0f, 0.5f), glm::vec2(-0.8f, 0));
    const std::vector<Neighbour> both{{{0.5f, 0.0f}, 0.5f, 2}, {{-0.5f, 0.0f}, 0.5f, 3}};
    CHECK_VEC(Steering::Separate({0, 0}, 0.5f, 1, both, 4.0f), glm::vec2(0));
    // The sum is cut to the speed.
    const std::vector<Neighbour> pile{{{0.1f, 0.0f}, 0.5f, 2}, {{0.1f, 0.0f}, 0.5f, 3}, {{0.1f, 0.0f}, 0.5f, 4}};
    CHECK_VEC(Steering::Separate({0, 0}, 0.5f, 1, pile, 4.0f), glm::vec2(-4, 0));
    // On one spot: the lower id goes -x and the higher +x, so the two part.
    const std::vector<Neighbour> onTop{{{0, 0}, 0.5f, 2}};
    const std::vector<Neighbour> under{{{0, 0}, 0.5f, 1}};
    CHECK_VEC(Steering::Separate({0, 0}, 0.5f, 1, onTop, 4.0f), glm::vec2(-4, 0));
    CHECK_VEC(Steering::Separate({0, 0}, 0.5f, 2, under, 4.0f), glm::vec2(4, 0));
    // A neighbour that is not a number is nobody.
    const std::vector<Neighbour> bad{{{kNan, 0}, 0.5f, 2}, {{0.5f, 0.0f}, -1.0f, 3}};
    CHECK_VEC(Steering::Separate({0, 0}, 0.5f, 1, bad, 4.0f), glm::vec2(0));
    CHECK_VEC(Steering::Separate({0, 0}, 0.5f, 1, {}, 4.0f), glm::vec2(0));
}

// ---- the component: scene, hash, checkpoint -------------------------------------------------------------------------------------

static void testTheSceneKeepsTheAuthoredFieldsAndNotTheRunningState() {
    entt::registry registry;
    const entt::entity unit = makeUnit(registry, "Unit", {1.0f, 0.0f, 2.0f});
    auto& agent = registry.get<NavAgentComponent>(unit);
    agent.radius = 0.75f;
    agent.maxSpeed = 2.5f;
    agent.maxAcceleration = 5.0f;
    agent.maxTurnRate = 3.0f;
    agent.arriveRadius = 0.5f;
    agent.stuckSeconds = 4.0f;
    agent.sizeClass = 2;
    agent.faceHeading = false;
    agent.followGround = false;
    agent.groupArrival = false;
    fillState(agent.state);
    const entt::entity plain = registry.create();
    registry.emplace<TagComponent>(plain, TagComponent{"Plain"});
    registry.emplace<TransformComponent>(plain);
    EntityIds::Assign(registry, plain);

    const std::string text = SceneSerializer::SerializeSnapshot(registry);
    size_t found = 0;
    for (size_t at = text.find("\"NavAgent\""); at != std::string::npos; at = text.find("\"NavAgent\"", at + 1)) ++found;
    CHECK_EQ(found, size_t(1));

    entt::registry loaded;
    CHECK(SceneSerializer::DeserializeFromString(loaded, text).ok);
    const entt::entity again = EntityLookup::FindByName(loaded, "Unit");
    CHECK(again != entt::null);
    const auto* read = loaded.try_get<NavAgentComponent>(again);
    CHECK(read != nullptr);
    if (read != nullptr) {
        CHECK_NEAR(read->radius, 0.75f);
        CHECK_NEAR(read->maxSpeed, 2.5f);
        CHECK_NEAR(read->maxAcceleration, 5.0f);
        CHECK_NEAR(read->maxTurnRate, 3.0f);
        CHECK_NEAR(read->arriveRadius, 0.5f);
        CHECK_NEAR(read->stuckSeconds, 4.0f);
        CHECK_EQ(read->sizeClass, 2u);
        CHECK(!read->faceHeading && !read->followGround && !read->groupArrival);
        CHECK_MSG(sameState(read->state, NavAgentComponent::State{}), "a loaded unit has no orders");
    }
    CHECK_MSG(SceneSerializer::SerializeSnapshot(loaded) == text, "the text does not change across a load");

    // A file that asks for a silly size class is given the largest; one with no fields has the defaults.
    std::string silly = text;
    const size_t at = silly.find("\"SizeClass\": 2");
    CHECK(at != std::string::npos);
    if (at != std::string::npos) silly.replace(at, std::string("\"SizeClass\": 2").size(), "\"SizeClass\": 4000000000");
    entt::registry big;
    CHECK(SceneSerializer::DeserializeFromString(big, silly).ok);
    const entt::entity bigUnit = EntityLookup::FindByName(big, "Unit");
    const auto* capped = bigUnit != entt::null ? big.try_get<NavAgentComponent>(bigUnit) : nullptr;
    CHECK(capped != nullptr);
    if (capped != nullptr) CHECK_EQ(capped->sizeClass, kNavAgentMaxSizeClass);
    entt::registry bare;
    CHECK(SceneSerializer::DeserializeFromString(bare, R"({"Version": 3, "Entities": [{"Tag": "Unit", "NavAgent": {}}]})").ok);
    const entt::entity bareUnit = EntityLookup::FindByName(bare, "Unit");
    CHECK(bareUnit != entt::null && bare.all_of<NavAgentComponent>(bareUnit));
    if (bareUnit != entt::null && bare.all_of<NavAgentComponent>(bareUnit)) {
        const NavAgentComponent fresh{};
        const auto& a = bare.get<NavAgentComponent>(bareUnit);
        CHECK(a.radius == fresh.radius && a.maxSpeed == fresh.maxSpeed && a.maxTurnRate == fresh.maxTurnRate && a.sizeClass == 0u && a.faceHeading && a.followGround && a.groupArrival);
    }
}

static void testEveryFieldOfTheRunningStateMovesTheHash() {
    entt::registry registry;
    const entt::entity unit = makeUnit(registry, "Unit", {0.0f, 0.0f, 0.0f});
    fillState(registry.get<NavAgentComponent>(unit).state);
    const uint64_t base = StateHash::Compute(registry);
    const NavAgentComponent::State kept = registry.get<NavAgentComponent>(unit).state;

    const auto changes = [&](const char* what, auto&& edit) {
        auto& state = registry.get<NavAgentComponent>(unit).state;
        edit(state);
        CHECK_MSG(StateHash::Compute(registry) != base, std::string("the hash does not see ") + what);
        state = kept;
        CHECK_MSG(StateHash::Compute(registry) == base, std::string("the hash does not come back after ") + what);
    };
    changes("velocity x", [](auto& s) { s.velocity.x += 1.0f; });
    changes("velocity y", [](auto& s) { s.velocity.y += 1.0f; });
    changes("heading", [](auto& s) { s.heading = {1.0f, 0.0f}; });
    changes("goal", [](auto& s) { s.goal = NavAgentComponent::Goal::Flow; });
    changes("status", [](auto& s) { s.status = NavAgentComponent::Status::Stuck; });
    changes("target", [](auto& s) { s.target.y += 1.0f; });
    changes("a waypoint", [](auto& s) { s.path[1].z += 1.0f; });
    changes("the waypoint count", [](auto& s) { s.path.pop_back(); });
    changes("cursor", [](auto& s) { s.cursor = 0; });
    changes("window ticks", [](auto& s) { s.windowTicks = 8; });
    changes("window start", [](auto& s) { s.windowStart.y += 1.0f; });
    changes("window remaining", [](auto& s) { s.windowRemaining += 1.0f; });
    changes("repaths", [](auto& s) { s.repaths = 2; });

    // Authored fields are not state: what the tick reads of them shows in the transforms. A world with no unit has nothing of this to fold.
    registry.get<NavAgentComponent>(unit).maxSpeed = 99.0f;
    CHECK(StateHash::Compute(registry) == base);
}

static void testACheckpointBringsTheRunningStateBack() {
    const fs::path root = scratch("checkpoint");
    const fs::path world = root / "world.scene";
    const fs::path start = root / "start.scene";
    {
        entt::registry registry;
        makeUnit(registry, "Unit", {1.0f, 0.0f, 2.0f});
        CHECK(SceneSerializer::Serialize(registry, world.string()).ok);
        entt::registry other;
        makeUnit(other, "Nobody", {0.0f, 0.0f, 0.0f});
        other.remove<NavAgentComponent>(EntityLookup::FindByName(other, "Nobody"));
        CHECK(SceneSerializer::Serialize(other, start.string()).ok);
    }
    sg::WriteOptions write;
    write.mode = sg::SnapshotMode::Runtime;
    write.slot.name = "checkpoint";
    write.slot.savedAt = 1798000000.0;
    sg::WriteOptions gameplayWrite = write;
    gameplayWrite.mode = sg::SnapshotMode::Gameplay;

    NavAgentComponent::State saved;
    fillState(saved);
    for (const bool runtime : {true, false}) {
        const fs::path folder = root / (runtime ? "runtime" : "gameplay");
        restProcess();
        {
            SimulationHost host(headlessOptions(world));
            host.RunFrames(2);
            auto& registry = host.Registry();
            const entt::entity unit = EntityLookup::FindByName(registry, "Unit");
            CHECK(unit != entt::null && registry.all_of<NavAgentComponent>(unit));
            if (unit != entt::null) registry.get_or_emplace<NavAgentComponent>(unit).state = saved;
            const sg::WriteResult written = sg::Write(folder, "checkpoint", registry, runtime ? write : gameplayWrite);
            CHECK_MSG(written.ok, written.error);
        }
        restProcess();
        {
            SimulationHost host(headlessOptions(start));
            sg::RestoreOptions restore;
            restore.mode = runtime ? sg::SnapshotMode::Runtime : sg::SnapshotMode::Gameplay;
            restore.recover = false;
            const sg::RestoreResult restored = sg::Restore(host.Registry(), folder, "checkpoint", restore);
            CHECK_MSG(restored.queued, restored.error);
            host.RunFrames(1);
            const entt::entity unit = EntityLookup::FindByName(host.Registry(), "Unit");
            CHECK(unit != entt::null && host.Registry().all_of<NavAgentComponent>(unit));
            if (unit != entt::null && host.Registry().all_of<NavAgentComponent>(unit)) {
                const auto& state = host.Registry().get<NavAgentComponent>(unit).state;
                if (runtime) {
                    CHECK_MSG(sameState(state, saved), "a runtime checkpoint keeps the whole running state");
                } else {
                    CHECK_MSG(sameState(state, NavAgentComponent::State{}), "the control: a gameplay save keeps no orders");
                }
            }
        }
        restProcess();
    }
    std::error_code ec;
    fs::remove_all(root, ec);
}

// ---- movement -------------------------------------------------------------------------------------------------------------------

constexpr float kTick = 0.05f;   // the design rate, 20 Hz
constexpr float kHalfPi = 1.5707963267948966f;

const NavAgentWorld kOpen{};   // no grid: nothing to walk into

glm::vec3 positionOf(const entt::registry& registry, entt::entity e) { return registry.get<TransformComponent>(e).position; }
const NavAgentComponent::State& stateOf(const entt::registry& registry, entt::entity e) { return registry.get<NavAgentComponent>(e).state; }

static void testAUnitSpeedsUpAtItsLimit() {
    for (const float accel : {16.0f, 0.0f}) {
        entt::registry registry;
        const entt::entity unit = makeUnit(registry, "Unit", {0, 0, 0});
        registry.get<NavAgentComponent>(unit).maxAcceleration = accel;
        CHECK(NavAgentSystem::MoveTo(registry, unit, {0, 0, 100}));
        float expectedZ = 0.0f;
        for (int tick = 1; tick <= 8; ++tick) {
            NavAgentSystem::Update(registry, kOpen, kTick);
            const float speed = accel > 0.0f ? std::min(4.0f, 0.8f * static_cast<float>(tick)) : 4.0f;
            expectedZ += speed * kTick;
            CHECK_VEC(stateOf(registry, unit).velocity, glm::vec2(0.0f, speed));
            CHECK_NEAR(positionOf(registry, unit).z, expectedZ);
            CHECK_NEAR(positionOf(registry, unit).x, 0.0f);
            CHECK(stateOf(registry, unit).status == NavAgentComponent::Status::Moving);
        }
        CHECK_NEAR(registry.get<TransformComponent>(unit).rotation.y, 0.0f);
    }
}

static void testAUnitTurnsAtItsRateAndSlowsWhileItDoes() {
    entt::registry registry;
    const entt::entity unit = makeUnit(registry, "Unit", {0, 0, 0});
    auto& agent = registry.get<NavAgentComponent>(unit);
    agent.maxTurnRate = 3.14159265f;   // 180 degrees a second: 9 a tick
    CHECK(NavAgentSystem::MoveTo(registry, unit, {100, 0, 0}));
    NavAgentSystem::Update(registry, kOpen, kTick);
    const float nine = 9.0f * 3.14159265f / 180.0f;
    CHECK_NEAR(registry.get<TransformComponent>(unit).rotation.y, nine);
    CHECK_VEC(stateOf(registry, unit).heading, glm::vec2(std::sin(nine), std::cos(nine)));
    // The speed asked for is the one the heading covers (cos of the 81 degrees left), under the acceleration's 0.8.
    CHECK_NEAR(glm::length(stateOf(registry, unit).velocity), 4.0f * std::cos(81.0f * 3.14159265f / 180.0f));
    for (int tick = 2; tick <= 10; ++tick) NavAgentSystem::Update(registry, kOpen, kTick);
    CHECK_NEAR(registry.get<TransformComponent>(unit).rotation.y, kHalfPi);
    CHECK_VEC(stateOf(registry, unit).heading, glm::vec2(1, 0));
    // Turned about: 180 degrees takes twenty ticks, always the same way round, and it stays put while it faces away.
    {
        auto& state = registry.get<NavAgentComponent>(unit).state;
        state.heading = {1.0f, 0.0f};
        state.velocity = glm::vec2(0.0f);
        registry.get<TransformComponent>(unit).position = glm::vec3(0.0f);
    }
    CHECK(NavAgentSystem::MoveTo(registry, unit, {-100, 0, 0}));
    for (int tick = 0; tick < 10; ++tick) NavAgentSystem::Update(registry, kOpen, kTick);
    CHECK_VEC(stateOf(registry, unit).heading, glm::vec2(0, 1));
    CHECK_MSG(glm::length(positionOf(registry, unit)) < 1e-5f, "it drove off while facing away");
    for (int tick = 0; tick < 10; ++tick) NavAgentSystem::Update(registry, kOpen, kTick);
    CHECK_VEC(stateOf(registry, unit).heading, glm::vec2(-1, 0));
    CHECK_NEAR(registry.get<TransformComponent>(unit).rotation.y, -kHalfPi);

    // The control: no turn limit, and the first tick faces the goal.
    entt::registry other;
    const entt::entity quick = makeUnit(other, "Unit", {0, 0, 0});
    other.get<NavAgentComponent>(quick).maxTurnRate = 0.0f;
    CHECK(NavAgentSystem::MoveTo(other, quick, {100, 0, 0}));
    NavAgentSystem::Update(other, kOpen, kTick);
    CHECK_NEAR(other.get<TransformComponent>(quick).rotation.y, kHalfPi);
    CHECK_VEC(stateOf(other, quick).velocity, glm::vec2(0.8f, 0));

    // A turret keeps its own rotation.
    entt::registry turret;
    const entt::entity gun = makeUnit(turret, "Unit", {0, 0, 0});
    turret.get<NavAgentComponent>(gun).faceHeading = false;
    turret.get<TransformComponent>(gun).rotation = {0.25f, 3.0f, 0.5f};
    CHECK(NavAgentSystem::MoveTo(turret, gun, {100, 0, 0}));
    for (int tick = 0; tick < 20; ++tick) NavAgentSystem::Update(turret, kOpen, kTick);
    CHECK(turret.get<TransformComponent>(gun).rotation == glm::vec3(0.25f, 3.0f, 0.5f));
    CHECK(positionOf(turret, gun).x > 1.0f);
}

static void testAnIdleUnitIsLeftAlone() {
    entt::registry registry;
    const entt::entity unit = makeUnit(registry, "Unit", {1.25f, 2.5f, -3.0f});
    registry.get<TransformComponent>(unit).rotation = {0.0f, 4.0f, 0.0f};
    const uint64_t before = StateHash::Compute(registry);
    for (int tick = 0; tick < 10; ++tick) NavAgentSystem::Update(registry, kOpen, kTick);
    CHECK(positionOf(registry, unit) == glm::vec3(1.25f, 2.5f, -3.0f));
    CHECK(registry.get<TransformComponent>(unit).rotation == glm::vec3(0.0f, 4.0f, 0.0f));
    CHECK(sameState(stateOf(registry, unit), NavAgentComponent::State{}));
    CHECK(StateHash::Compute(registry) == before);
}

static void testStopBrakesAUnit() {
    entt::registry registry;
    const entt::entity unit = makeUnit(registry, "Unit", {0, 0, 0});
    CHECK(NavAgentSystem::MoveTo(registry, unit, {0, 0, 100}));
    for (int tick = 0; tick < 10; ++tick) NavAgentSystem::Update(registry, kOpen, kTick);
    CHECK_VEC(stateOf(registry, unit).velocity, glm::vec2(0, 4));
    CHECK(NavAgentSystem::Stop(registry, unit));
    CHECK(stateOf(registry, unit).goal == NavAgentComponent::Goal::None && stateOf(registry, unit).status == NavAgentComponent::Status::Idle);
    for (int tick = 1; tick <= 5; ++tick) {
        NavAgentSystem::Update(registry, kOpen, kTick);
        CHECK_VEC(stateOf(registry, unit).velocity, glm::vec2(0, 4.0f - 0.8f * static_cast<float>(tick)));
    }
    const glm::vec3 rested = positionOf(registry, unit);
    for (int tick = 0; tick < 5; ++tick) NavAgentSystem::Update(registry, kOpen, kTick);
    CHECK(positionOf(registry, unit) == rested);

    // Orders are refused without a unit or for a point that is not a number.
    const entt::entity plain = registry.create();
    registry.emplace<TransformComponent>(plain);
    CHECK(!NavAgentSystem::MoveTo(registry, plain, {1, 0, 1}));
    CHECK(!NavAgentSystem::Stop(registry, plain));
    CHECK(!NavAgentSystem::MoveTo(registry, unit, {kNan, 0, 1}));
    CHECK(!NavAgentSystem::MoveTo(registry, entt::null, {1, 0, 1}));
    CHECK(stateOf(registry, unit).goal == NavAgentComponent::Goal::None);
}

static void testUnitsThatAreNotMoved() {
    entt::registry registry;
    const entt::entity parent = registry.create();
    registry.emplace<TransformComponent>(parent);
    const entt::entity child = makeUnit(registry, "Child", {0, 0, 0});
    registry.emplace<HierarchyComponent>(child).parent = parent;
    const entt::entity body = makeUnit(registry, "Body", {2, 0, 0});
    registry.emplace<RigidBodyComponent>(body);
    const entt::entity kinematic = makeUnit(registry, "Kinematic", {4, 0, 0});
    registry.emplace<RigidBodyComponent>(kinematic).isKinematic = true;
    const entt::entity off = makeUnit(registry, "Off", {6, 0, 0});
    Activation::SetActive(registry, off, false);
    for (const entt::entity e : {child, body, kinematic, off}) CHECK(NavAgentSystem::MoveTo(registry, e, positionOf(registry, e) + glm::vec3(0, 0, 10)));
    for (int tick = 0; tick < 10; ++tick) NavAgentSystem::Update(registry, kOpen, kTick);
    CHECK(positionOf(registry, child).z == 0.0f);
    CHECK(positionOf(registry, body).z == 0.0f);
    CHECK(positionOf(registry, off).z == 0.0f);
    CHECK_MSG(positionOf(registry, kinematic).z > 1.0f, "the control: a kinematic body is moved");

    // A step that is not one is nothing.
    for (const float dt : {0.0f, -0.05f, kNan}) NavAgentSystem::Update(registry, kOpen, dt);
    CHECK(positionOf(registry, child).z == 0.0f);
}

// ---- walls -------------------------------------------------------------------------------------------------------------------------

// A square grid of unit cells with its corner at the origin, row y at z in [y, y + 1).
struct Field {
    NavGrid grid;
    NavClearance classes;
    NavAgentWorld world;
    Field(uint32_t width, uint32_t height) {
        CHECK(grid.Resize(width, height));
        world.grid = &grid;
        world.classes = &classes;
    }
    void wall(uint32_t x, uint32_t y) { grid.SetCost(x, y, NavGrid::kBlocked); }
    bool blockedAt(const glm::vec3& at, const NavCostMap& map) const {
        uint32_t x = 0, y = 0;
        if (!world.bounds.CellAt(at, map.Width(), map.Height(), x, y)) return true;
        return map.Blocked(x, y);
    }
    // Ticks a unit and checks, every tick, that its middle stands on an open cell of its class's map. Returns how many ticks did not.
    int run(entt::registry& registry, entt::entity unit, int ticks) {
        const uint32_t radius = registry.get<NavAgentComponent>(unit).sizeClass;
        int inWall = 0;
        for (int tick = 0; tick < ticks; ++tick) {
            NavAgentSystem::Update(registry, world, kTick);
            if (blockedAt(positionOf(registry, unit), classes.Map(grid.CostMap(), radius))) ++inWall;
        }
        return inWall;
    }
};

static void testAUnitDoesNotGoThroughAWallAndSlidesAlongIt() {
    // Column 5 is a wall from z = 0 to 9, with row 9 open.
    for (const bool walls : {true, false}) {
        Field field(12, 10);
        for (uint32_t y = 0; y < 9; ++y) field.wall(5, y);
        if (!walls) field.world.grid = nullptr;
        entt::registry registry;
        const entt::entity unit = makeUnit(registry, "Unit", {2.5f, 0, 2.5f});
        CHECK(NavAgentSystem::MoveTo(registry, unit, {8.5f, 0, 2.5f}));
        const int inWall = field.run(registry, unit, 80);
        const glm::vec3 at = positionOf(registry, unit);
        if (walls) {
            CHECK_EQ(inWall, 0);
            CHECK_MSG(at.x > 4.5f && at.x < 5.0f, "pressed against the wall, at " + std::to_string(at.x));
            CHECK_MSG(std::fabs(at.z - 2.5f) < 0.01f, "it stayed on its line, at " + std::to_string(at.z));
        } else {
            CHECK_MSG(inWall > 0, "the control: with no grid it walks through");
            CHECK_MSG(std::fabs(at.x - 8.5f) <= 0.25f, "it arrived, at " + std::to_string(at.x));
        }
    }

    // A diagonal goal: the unit slides down the wall, finds the gap at row 9 and arrives.
    Field field(12, 10);
    for (uint32_t y = 0; y < 9; ++y) field.wall(5, y);
    entt::registry registry;
    const entt::entity unit = makeUnit(registry, "Unit", {2.5f, 0, 6.5f});
    CHECK(NavAgentSystem::MoveTo(registry, unit, {9.5f, 0, 9.9f}));
    CHECK_EQ(field.run(registry, unit, 200), 0);
    CHECK(stateOf(registry, unit).status == NavAgentComponent::Status::Arrived);
    CHECK(glm::distance(positionOf(registry, unit), glm::vec3(9.5f, 0, 9.9f)) < 0.35f);
}

static void testAUnitDoesNotSqueezeBetweenTwoWallsAtACorner() {
    for (const bool corners : {true, false}) {
        Field field(3, 3);
        if (corners) {
            field.wall(1, 0);
            field.wall(0, 1);
        }
        entt::registry registry;
        const entt::entity unit = makeUnit(registry, "Unit", {0.5f, 0, 0.5f});
        CHECK(NavAgentSystem::MoveTo(registry, unit, {1.5f, 0, 1.5f}));
        CHECK_EQ(field.run(registry, unit, 60), 0);
        const glm::vec3 at = positionOf(registry, unit);
        if (corners) {
            CHECK_MSG(at.x < 1.0f && at.z < 1.0f, "stayed in its cell");
        } else {
            CHECK_MSG(at.x > 1.0f && at.z > 1.0f, "the control: with the corner open it goes");
        }
    }
}

static void testAFastUnitDoesNotGoThroughAWall() {
    for (const float speed : {100.0f, 1.0e9f}) {
        Field field(40, 3);
        for (uint32_t y = 0; y < 3; ++y) field.wall(10, y);
        entt::registry registry;
        const entt::entity unit = makeUnit(registry, "Unit", {1.5f, 0, 1.5f});
        auto& agent = registry.get<NavAgentComponent>(unit);
        agent.maxSpeed = speed;
        agent.maxAcceleration = 0.0f;
        CHECK(NavAgentSystem::MoveTo(registry, unit, {30.5f, 0, 1.5f}));
        CHECK_EQ(field.run(registry, unit, 40), 0);
        CHECK_MSG(positionOf(registry, unit).x < 10.0f, "stopped before the wall");
    }
}

static void testAUnitInAWallMayLeaveItAndNoUnitLeavesTheGrid() {
    Field field(6, 6);
    field.wall(2, 2);
    entt::registry registry;
    const entt::entity unit = makeUnit(registry, "Unit", {2.5f, 0, 2.5f});
    CHECK(NavAgentSystem::MoveTo(registry, unit, {4.5f, 0, 2.5f}));
    field.run(registry, unit, 60);
    CHECK_MSG(std::fabs(positionOf(registry, unit).x - 4.5f) <= 0.25f, "it got out and arrived");
    CHECK(NavAgentSystem::MoveTo(registry, unit, {20.0f, 0, -20.0f}));
    CHECK_EQ(field.run(registry, unit, 200), 0);
    const glm::vec3 at = positionOf(registry, unit);
    CHECK_MSG(at.x < 6.0f && at.z >= 0.0f, "held by the edge of the grid");
    CHECK_MSG(at.x > 5.9f && at.z < 0.1f, "and pushed into its corner");
}

static void testALargerSizeClassKeepsOffTheWalls() {
    // A wall across the middle with a gap one cell wide: a point goes through, a unit of class 1 does not.
    for (const uint32_t radius : {0u, 1u}) {
        Field field(9, 11);
        for (uint32_t x = 0; x < 9; ++x) {
            if (x != 4) field.wall(x, 5);
        }
        entt::registry registry;
        const entt::entity unit = makeUnit(registry, "Unit", {4.5f, 0, 2.5f});
        registry.get<NavAgentComponent>(unit).sizeClass = radius;
        CHECK(NavAgentSystem::MoveTo(registry, unit, {4.5f, 0, 8.5f}));
        CHECK_EQ(field.run(registry, unit, 120), 0);
        if (radius == 0) {
            CHECK_MSG(std::fabs(positionOf(registry, unit).z - 8.5f) <= 0.25f, "through the gap and arrived");
        } else {
            CHECK_MSG(positionOf(registry, unit).z < 5.0f, "the gap is too narrow for it");
        }
    }
}

// ---- ground and planes ---------------------------------------------------------------------------------------------------------

static void testAUnitStandsOnTheTerrain() {
    for (const bool follow : {true, false}) {
        entt::registry registry;
        const entt::entity ground = registry.create();
        registry.emplace<TransformComponent>(ground).position = {16.0f, 1.0f, 16.0f};
        auto& terrain = registry.emplace<HeightfieldColliderComponent>(ground);
        terrain.width = 32;
        terrain.depth = 32;
        terrain.heightScale = 2.0f;
        TransformSystem::UpdateWorldTransforms(registry);
        const Heightfield* field = HeightfieldCache::For(registry).Get(terrain);
        CHECK(field != nullptr);
        if (field == nullptr) return;

        const entt::entity unit = makeUnit(registry, "Unit", {10.25f, 7.0f, 12.5f});
        registry.get<NavAgentComponent>(unit).followGround = follow;
        CHECK(NavAgentSystem::MoveTo(registry, unit, {22.0f, 0.0f, 19.0f}));
        std::vector<float> heights;
        for (int tick = 0; tick < 60; ++tick) {
            NavAgentSystem::Update(registry, kOpen, kTick);
            const glm::vec3 at = positionOf(registry, unit);
            float local = 0.0f;
            CHECK(field->HeightAt(at.x - 16.0f, at.z - 16.0f, local));
            if (follow) {
                CHECK_NEAR(at.y, 1.0f + local);
            } else {
                CHECK_NEAR(at.y, 7.0f);
            }
            heights.push_back(local);
        }
        CHECK_MSG(*std::max_element(heights.begin(), heights.end()) - *std::min_element(heights.begin(), heights.end()) > 0.05f, "the ground it crossed is not flat");
        float out = -1.0f;
        CHECK(NavAgentSystem::GroundHeight(registry, 100.0f, 100.0f, out) == false && out == -1.0f);
        CHECK(NavAgentSystem::GroundHeight(registry, 16.5f, 16.5f, out));
        // A trigger is nobody's ground, and nor is one that is switched off.
        registry.get<HeightfieldColliderComponent>(ground).isTrigger = true;
        CHECK(!NavAgentSystem::GroundHeight(registry, 16.5f, 16.5f, out));
    }
}

static void testTheHighestTerrainUnderAUnitWins() {
    entt::registry registry;
    const auto terrainAt = [&registry](float y) {
        const entt::entity e = registry.create();
        registry.emplace<TransformComponent>(e).position = {16.0f, y, 16.0f};
        auto& terrain = registry.emplace<HeightfieldColliderComponent>(e);
        terrain.width = 32;
        terrain.depth = 32;
        terrain.heightScale = 0.5f;
        return e;
    };
    const entt::entity low = terrainAt(0.0f);
    const entt::entity high = terrainAt(3.0f);
    TransformSystem::UpdateWorldTransforms(registry);
    float out = 0.0f;
    CHECK(NavAgentSystem::GroundHeight(registry, 16.0f, 16.0f, out));
    CHECK_MSG(out >= 2.0f, "the upper of two, " + std::to_string(out));
    Activation::SetActive(registry, high, false);
    CHECK(NavAgentSystem::GroundHeight(registry, 16.0f, 16.0f, out));
    CHECK_MSG(out <= 1.0f, "the control: with the upper switched off, the lower, " + std::to_string(out));
    Activation::SetActive(registry, low, false);
    CHECK(!NavAgentSystem::GroundHeight(registry, 16.0f, 16.0f, out));
}

static void testAUnitOnTheXYPlane() {
    entt::registry registry;
    const entt::entity unit = makeUnit(registry, "Unit", {1.0f, 1.0f, 5.0f});
    registry.get<NavAgentComponent>(unit).maxTurnRate = 0.0f;
    NavAgentWorld flat;
    flat.bounds.plane = NavBounds::Plane::XY;
    CHECK(NavAgentSystem::MoveTo(registry, unit, {1.0f, 4.0f, 0.0f}));
    for (int tick = 0; tick < 40; ++tick) NavAgentSystem::Update(registry, flat, kTick);
    CHECK_NEAR(positionOf(registry, unit).x, 1.0f);
    CHECK_MSG(std::fabs(positionOf(registry, unit).y - 4.0f) <= 0.25f, "arrived along y");
    CHECK_NEAR(positionOf(registry, unit).z, 5.0f);
    CHECK_NEAR(registry.get<TransformComponent>(unit).rotation.z, kHalfPi);
    CHECK_NEAR(registry.get<TransformComponent>(unit).rotation.y, 0.0f);
}

// ---- paths, flow fields, crowds, stuck ------------------------------------------------------------------------------------------------

// Column 5 a wall from row 0 to 8, row 9 open, on a 12 x 10 field.
void gateWall(Field& field) {
    for (uint32_t y = 0; y < 9; ++y) field.wall(5, y);
}

static void testAUnitFollowsAPathRoundAWall() {
    Field field(12, 10);
    gateWall(field);
    entt::registry registry;
    const entt::entity unit = makeUnit(registry, "Unit", {2.5f, 0, 2.5f});
    const glm::vec3 goal(8.5f, 0, 2.5f);
    const NavRoute route = NavSystem::FindRoute(field.grid, field.world.bounds, positionOf(registry, unit), goal);
    CHECK(route.found && route.waypoints.size() >= 3);
    CHECK(NavAgentSystem::FollowPath(registry, unit, route.waypoints));
    CHECK(stateOf(registry, unit).goal == NavAgentComponent::Goal::Path);
    CHECK(stateOf(registry, unit).target == route.waypoints.back());
    uint32_t cursor = 0;
    bool forwards = true;
    float highest = 0.0f;
    int inWall = 0;
    for (int tick = 0; tick < 400; ++tick) {
        inWall += field.run(registry, unit, 1);
        forwards = forwards && stateOf(registry, unit).cursor >= cursor;
        cursor = stateOf(registry, unit).cursor;
        highest = std::max(highest, positionOf(registry, unit).z);
    }
    CHECK_EQ(inWall, 0);
    CHECK(forwards);
    CHECK_MSG(highest > 8.5f, "round by the gap at the top");
    CHECK(stateOf(registry, unit).status == NavAgentComponent::Status::Arrived);
    CHECK(glm::distance(positionOf(registry, unit), goal) <= 0.25f);

    // The control: sent straight there, it ends against the wall.
    entt::registry straight;
    const entt::entity blind = makeUnit(straight, "Unit", {2.5f, 0, 2.5f});
    CHECK(NavAgentSystem::MoveTo(straight, blind, goal));
    for (int tick = 0; tick < 400; ++tick) field.run(straight, blind, 1);
    CHECK(positionOf(straight, blind).x < 5.0f);

    CHECK(!NavAgentSystem::FollowPath(registry, unit, {}));
    const std::vector<glm::vec3> bad{{1, 0, 1}, {kNan, 0, 1}};
    CHECK(!NavAgentSystem::FollowPath(registry, unit, bad));
    CHECK(!NavAgentSystem::FlowTo(registry, unit, {kInf, 0, 1}));
}

static void testAUnitDoesNotWalkBackToAWaypointItHasPassed() {
    // A route's first waypoint is the middle of the unit's own cell, which it may already be past: it goes on, never back.
    entt::registry registry;
    const entt::entity unit = makeUnit(registry, "Unit", {1.2f, 0, 0.5f});
    const std::vector<glm::vec3> path{{0.5f, 0, 0.5f}, {8.5f, 0, 0.5f}};
    CHECK(NavAgentSystem::FollowPath(registry, unit, path));
    float lowest = 1.2f;
    for (int tick = 0; tick < 60; ++tick) {
        NavAgentSystem::Update(registry, kOpen, kTick);
        lowest = std::min(lowest, positionOf(registry, unit).x);
    }
    CHECK_NEAR(lowest, 1.2f);
    CHECK(stateOf(registry, unit).status == NavAgentComponent::Status::Arrived);
}

static void testAUnitFollowsAFlowField() {
    Field field(12, 10);
    gateWall(field);
    FlowFieldCache cache;
    field.world.flows = &cache;
    entt::registry registry;
    const entt::entity unit = makeUnit(registry, "Unit", {2.5f, 0, 2.5f});
    CHECK(NavAgentSystem::FlowTo(registry, unit, {8.5f, 0, 2.5f}));
    CHECK(stateOf(registry, unit).goal == NavAgentComponent::Goal::Flow);
    // The field is not built: the unit waits, far past the stuck window, and does not give up.
    for (int tick = 0; tick < 100; ++tick) NavAgentSystem::Update(registry, field.world, kTick);
    CHECK(positionOf(registry, unit) == glm::vec3(2.5f, 0, 2.5f));
    CHECK(stateOf(registry, unit).status == NavAgentComponent::Status::Moving);
    int inWall = 0;
    for (int tick = 0; tick < 400; ++tick) {
        inWall += field.run(registry, unit, 1);
        cache.Step(10000);
    }
    CHECK_EQ(inWall, 0);
    CHECK_EQ(cache.Size(), size_t(1));
    CHECK_EQ(cache.Begun(), uint64_t(1));
    CHECK(stateOf(registry, unit).status == NavAgentComponent::Status::Arrived);
    CHECK(glm::distance(positionOf(registry, unit), glm::vec3(8.5f, 0, 2.5f)) <= 0.25f);

    // A goal inside a wall: the nearest open cell.
    CHECK(NavAgentSystem::FlowTo(registry, unit, {5.5f, 0, 4.5f}));
    for (int tick = 0; tick < 400; ++tick) {
        field.run(registry, unit, 1);
        cache.Step(10000);
    }
    CHECK(stateOf(registry, unit).status == NavAgentComponent::Status::Arrived);
    CHECK(glm::distance(positionOf(registry, unit), glm::vec3(5.5f, 0, 4.5f)) < 1.75f);
    CHECK(!field.blockedAt(positionOf(registry, unit), field.grid.CostMap()));

    // A goal nothing reaches: a gives up once its field is current; with no cache at all it gives up at once.
    for (uint32_t x = 8; x < 11; ++x) {
        field.wall(x, 0);
        field.wall(x, 2);
    }
    field.wall(8, 1);
    field.wall(10, 1);
    CHECK(NavAgentSystem::FlowTo(registry, unit, {9.5f, 0, 1.5f}));
    for (int tick = 0; tick < 5; ++tick) {
        field.run(registry, unit, 1);
        cache.Step(10000);
    }
    field.run(registry, unit, 1);
    CHECK(stateOf(registry, unit).status == NavAgentComponent::Status::Stuck);
    field.world.flows = nullptr;
    CHECK(NavAgentSystem::FlowTo(registry, unit, {8.5f, 0, 5.5f}));
    field.run(registry, unit, 1);
    CHECK(stateOf(registry, unit).status == NavAgentComponent::Status::Stuck);
}

static void testAUnitWaitsForTheNewFieldBeforeItGivesUp() {
    // A field built while the goal was walled off is still the cache's answer after the wall is gone, marked not current: it must not be believed.
    Field field(9, 3);
    for (uint32_t y = 0; y < 3; ++y) field.wall(4, y);
    FlowFieldCache cache;
    field.world.flows = &cache;
    (void)cache.Request(field.grid.CostMap(), {{7, 1}}, 0, 0);
    cache.Step(10000);
    for (uint32_t y = 0; y < 3; ++y) field.grid.SetCost(4, y, NavGrid::kNormal);
    entt::registry registry;
    const entt::entity unit = makeUnit(registry, "Unit", {1.5f, 0, 1.5f});
    CHECK(NavAgentSystem::FlowTo(registry, unit, {7.5f, 0, 1.5f}));
    field.run(registry, unit, 1);
    CHECK(stateOf(registry, unit).status == NavAgentComponent::Status::Moving);
    CHECK(positionOf(registry, unit) == glm::vec3(1.5f, 0, 1.5f));
    for (int tick = 0; tick < 100; ++tick) {
        cache.Step(10000);
        field.run(registry, unit, 1);
    }
    CHECK(stateOf(registry, unit).status == NavAgentComponent::Status::Arrived);
}

// 200 units on a 40 x 40 open field, all sent to one point. Returns the furthest a unit ends from it.
float crowdAtOnePoint(bool group, int& arrived, int& still) {
    Field field(40, 40);
    entt::registry registry;
    std::vector<entt::entity> units;
    for (int i = 0; i < 200; ++i) {
        const glm::vec3 at(5.5f + static_cast<float>(i % 20) * 1.5f, 0.0f, 3.5f + static_cast<float>(i / 20) * 1.5f);
        const entt::entity unit = makeUnit(registry, "Unit " + std::to_string(i), at);
        registry.get<NavAgentComponent>(unit).groupArrival = group;
        units.push_back(unit);
        CHECK(NavAgentSystem::MoveTo(registry, unit, {20.0f, 0.0f, 30.0f}));
    }
    for (int tick = 0; tick < 500; ++tick) NavAgentSystem::Update(registry, field.world, kTick);
    float furthest = 0.0f;
    arrived = 0;
    still = 0;
    for (const entt::entity unit : units) {
        if (stateOf(registry, unit).status == NavAgentComponent::Status::Arrived) ++arrived;
        if (glm::length(stateOf(registry, unit).velocity) < 1e-6f) ++still;
        furthest = std::max(furthest, glm::distance(positionOf(registry, unit), glm::vec3(20.0f, 0.0f, 30.0f)));
    }
    return furthest;
}

static void testACrowdArrivesAtOnePoint() {
    int arrived = 0;
    int still = 0;
    const float disc = crowdAtOnePoint(true, arrived, still);
    CHECK_EQ(arrived, 200);
    CHECK_EQ(still, 200);
    const float most = 0.25f + 1.2f * 0.4f * std::sqrt(199.0f);
    CHECK_MSG(disc <= most && disc > 2.0f, "the disc is " + std::to_string(disc) + " across, at most " + std::to_string(most));
    const float point = crowdAtOnePoint(false, arrived, still);
    CHECK_EQ(arrived, 200);
    CHECK_MSG(point <= 0.25f, "the control: with no group rule they all finish at the point, " + std::to_string(point));
}

static void testAGroupDoesNotArriveThroughAWall() {
    Field field(12, 6);
    for (uint32_t y = 0; y < 6; ++y) field.wall(5, y);
    entt::registry registry;
    const glm::vec3 goal(6.5f, 0, 2.5f);
    for (int i = 0; i < 20; ++i) {
        const entt::entity unit = makeUnit(registry, "Unit " + std::to_string(i), {6.5f + 0.2f * static_cast<float>(i % 5), 0, 2.5f + 0.2f * static_cast<float>(i / 5)});
        CHECK(NavAgentSystem::MoveTo(registry, unit, goal));
    }
    for (int tick = 0; tick < 100; ++tick) NavAgentSystem::Update(registry, field.world, kTick);
    const entt::entity across = makeUnit(registry, "Across", {4.5f, 0, 2.5f});
    CHECK(NavAgentSystem::MoveTo(registry, across, goal));
    for (int tick = 0; tick < 100; ++tick) NavAgentSystem::Update(registry, field.world, kTick);
    CHECK(stateOf(registry, across).status == NavAgentComponent::Status::Stuck);
    CHECK(positionOf(registry, across).x < 5.0f);
}

static void testAStuckUnitGivesUp() {
    for (const float patience : {1.5f, 0.0f}) {
        Field field(5, 5);
        for (uint32_t y = 0; y < 5; ++y) field.wall(2, y);
        entt::registry registry;
        const entt::entity unit = makeUnit(registry, "Unit", {0.5f, 0, 2.5f});
        registry.get<NavAgentComponent>(unit).stuckSeconds = patience;
        CHECK(NavAgentSystem::MoveTo(registry, unit, {4.5f, 0, 2.5f}));
        for (int tick = 0; tick < 25; ++tick) NavAgentSystem::Update(registry, field.world, kTick);
        CHECK(stateOf(registry, unit).status == NavAgentComponent::Status::Moving);
        for (int tick = 0; tick < 200; ++tick) NavAgentSystem::Update(registry, field.world, kTick);
        if (patience > 0.0f) {
            CHECK(stateOf(registry, unit).status == NavAgentComponent::Status::Stuck);
            CHECK(stateOf(registry, unit).velocity == glm::vec2(0.0f));
        } else {
            CHECK_MSG(stateOf(registry, unit).status == NavAgentComponent::Status::Moving, "the control: with no stuck rule it pushes for ever");
        }
    }
}

static void testAStuckPathUnitAsksForAnotherRoute() {
    for (const bool retries : {true, false}) {
        Field field(12, 5);
        entt::registry registry;
        const entt::entity unit = makeUnit(registry, "Unit", {1.5f, 0, 2.5f});
        if (!retries) registry.get<NavAgentComponent>(unit).stuckSeconds = 0.0f;
        const NavRoute route = NavSystem::FindRoute(field.grid, field.world.bounds, positionOf(registry, unit), {10.5f, 0, 2.5f});
        CHECK(NavAgentSystem::FollowPath(registry, unit, route.waypoints));
        // A building dropped across the way, with a gap at the bottom row.
        for (uint32_t y = 1; y < 5; ++y) field.wall(5, y);
        CHECK_EQ(field.run(registry, unit, 400), 0);
        if (retries) {
            CHECK(stateOf(registry, unit).status == NavAgentComponent::Status::Arrived);
            CHECK_EQ(stateOf(registry, unit).repaths, 1u);
            CHECK(glm::distance(positionOf(registry, unit), glm::vec3(10.5f, 0, 2.5f)) <= 0.25f);
        } else {
            CHECK_MSG(positionOf(registry, unit).x < 5.0f, "the control: no rule, no new route");
        }
    }
    // A unit that cannot move at all asks twice and then gives up.
    Field field(12, 5);
    entt::registry registry;
    const entt::entity unit = makeUnit(registry, "Unit", {1.5f, 0, 2.5f});
    registry.get<NavAgentComponent>(unit).maxSpeed = 0.0f;
    const std::vector<glm::vec3> path{{10.5f, 0, 2.5f}};
    CHECK(NavAgentSystem::FollowPath(registry, unit, path));
    field.run(registry, unit, 61);
    CHECK_EQ(stateOf(registry, unit).repaths, 2u);
    CHECK(stateOf(registry, unit).status == NavAgentComponent::Status::Moving);
    field.run(registry, unit, 30);
    CHECK(stateOf(registry, unit).status == NavAgentComponent::Status::Stuck);
}

// ---- the inspector -----------------------------------------------------------------------------------------------------------------

// The inspector's section, drawn by the real panel with a pointer fed to ImGui by hand (no window, no device; tests/test_projectiles.cpp).
struct InspectorFrames {
    InspectorFrames(entt::registry& registry, entt::entity entity) : registry(registry), entity(entity) {
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(1280.0f, 4000.0f);
        io.DeltaTime = 1.0f / 60.0f;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.IniFilename = nullptr;
        io.AddFocusEvent(true);
    }
    ~InspectorFrames() { ImGui::DestroyContext(); }
    void frame() {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(700.0f, 3900.0f));
        panel.OnImGuiRender(registry, entity);
        hovered = ImGui::GetCurrentContext()->HoveredId;
        ImGui::Render();
    }
    // Points at the widget with this label, sweeping down the panel; false when no row is it.
    bool pointAt(const char* label) {
        const ImGuiWindow* window = ImGui::FindWindowByName("Inspector");
        const int entityKey = static_cast<int>(entt::to_integral(entity));
        const ImGuiID id = ImHashStr(label, 0, ImHashData(&entityKey, sizeof(entityKey), window ? window->ID : 0));
        for (float y = 5.0f; y < 3800.0f; y += 3.0f) {
            ImGui::GetIO().AddMousePosEvent(30.0f, y);
            frame();
            if (hovered == id) return true;
        }
        return false;
    }
    void click() {
        ImGui::GetIO().AddMouseButtonEvent(0, true);
        frame();
        ImGui::GetIO().AddMouseButtonEvent(0, false);
        frame();
    }
    entt::registry& registry;
    entt::entity entity;
    InspectorPanel panel;
    ImGuiID hovered{0};
};

static void testTheInspectorShowsAnAgent() {
    for (const bool has : {true, false}) {
        entt::registry registry;
        const entt::entity unit = makeUnit(registry, "Unit", {0, 0, 0});
        if (!has) registry.remove<NavAgentComponent>(unit);
        InspectorFrames inspector(registry, unit);
        for (int i = 0; i < 3; ++i) inspector.frame();
        const bool found = inspector.pointAt("Group Arrival##navagent");
        CHECK_MSG(found == has, has ? "the section draws" : "no section without the component");
        if (!found || !has) continue;
        inspector.click();
        CHECK_MSG(!registry.get<NavAgentComponent>(unit).groupArrival, "the box is the component's");
    }
}

void runTests() {
    testLimitSeekAndFlee();
    testArriveBrakesAndDoesNotOvershoot();
    testPursueLeadsAMovingTarget();
    testWanderIsARandomWalkOfTheCallersStream();
    testSeparatePushesAwayByHowDeepTheOverlapIs();
    testTheSceneKeepsTheAuthoredFieldsAndNotTheRunningState();
    testEveryFieldOfTheRunningStateMovesTheHash();
    testACheckpointBringsTheRunningStateBack();
    testAUnitSpeedsUpAtItsLimit();
    testAUnitTurnsAtItsRateAndSlowsWhileItDoes();
    testAnIdleUnitIsLeftAlone();
    testStopBrakesAUnit();
    testUnitsThatAreNotMoved();
    testAUnitDoesNotGoThroughAWallAndSlidesAlongIt();
    testAUnitDoesNotSqueezeBetweenTwoWallsAtACorner();
    testAFastUnitDoesNotGoThroughAWall();
    testAUnitInAWallMayLeaveItAndNoUnitLeavesTheGrid();
    testALargerSizeClassKeepsOffTheWalls();
    testAUnitStandsOnTheTerrain();
    testTheHighestTerrainUnderAUnitWins();
    testAUnitOnTheXYPlane();
    testAUnitFollowsAPathRoundAWall();
    testAUnitDoesNotWalkBackToAWaypointItHasPassed();
    testAUnitFollowsAFlowField();
    testAUnitWaitsForTheNewFieldBeforeItGivesUp();
    testACrowdArrivesAtOnePoint();
    testAGroupDoesNotArriveThroughAWall();
    testAStuckUnitGivesUp();
    testAStuckPathUnitAsksForAnotherRoute();
    testTheInspectorShowsAnAgent();
}

TEST_MAIN("test_navagent", 1)
