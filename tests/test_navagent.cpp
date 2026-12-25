// Agent movement and steering (card HS5): the pure steering functions, the movement system (acceleration, turning, walls, ground,
// goals, arrival, stuck), its state in the hash and the checkpoint, a replay, a soak, and 20 Hz against 60 Hz. CPU only, no device.
//
// Positions on an XZ ground are (x, z) and a unit's forward is +Z; a yaw is atan2(x, z) of its heading.

#include "TestHarness.hpp"

#include "core/Application.hpp"
#include "core/Components.hpp"
#include "core/DetMath.hpp"
#include "core/EntityIds.hpp"
#include "core/EntityLookup.hpp"
#include "core/Input.hpp"
#include "core/NavAgentSystem.hpp"
#include "core/RandomService.hpp"
#include "core/RuntimeState.hpp"
#include "core/SaveGame.hpp"
#include "core/SceneSerializer.hpp"
#include "core/SimulationHost.hpp"
#include "core/StateHash.hpp"
#include "core/Steering.hpp"

#include <entt/entt.hpp>
#include <glm/glm.hpp>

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
    CHECK_VEC(Steering::Arrive({0, 0}, {0.25f, 0}, 4.0f, 16.0f, 0.05f), glm::vec2(std::sqrt(8.0f), 0));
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

void runTests() {
    testLimitSeekAndFlee();
    testArriveBrakesAndDoesNotOvershoot();
    testPursueLeadsAMovingTarget();
    testWanderIsARandomWalkOfTheCallersStream();
    testSeparatePushesAwayByHowDeepTheOverlapIs();
    testTheSceneKeepsTheAuthoredFieldsAndNotTheRunningState();
    testEveryFieldOfTheRunningStateMovesTheHash();
    testACheckpointBringsTheRunningStateBack();
}

TEST_MAIN("test_navagent", 1)
