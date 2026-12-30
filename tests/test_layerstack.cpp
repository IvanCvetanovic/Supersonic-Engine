// Tests for the seam a game lives in.
//
// The engine was an application with an editor fused into it: the registry was
// private and the frame was a closed sequence of calls to engine systems, so
// there was nowhere for anyone else's code to run. A game had two options -
// edit SupersonicApp.cpp, or express its logic through the script plugin's C
// ABI, which is deliberately POD-only and is not where a simulation's own data
// structures belong.
//
// The stack itself is small. What is worth testing is the four rules it makes:
// layers run in push order, they come apart in the reverse of it, a layer may
// push another from inside its own tick, and the registry it is handed is the
// scene rather than a copy of it.

#include "TestHarness.hpp"
#include "core/LayerStack.hpp"
#include "core/Components.hpp"
#include "core/SceneLoadInfo.hpp"
#include "core/SceneManager.hpp"
#include "core/SceneSerializer.hpp"

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace Supersonic;

namespace {

// A layer that writes down everything that happens to it, into a log the test
// owns. Shared rather than static so two stacks in one suite cannot see each
// other's history.
struct Recorder : EngineLayer {
    Recorder(std::string name, std::vector<std::string>* log)
        : m_name(std::move(name)), m_log(log) {}

    const char* Name() const override { return m_name.c_str(); }

    void OnAttach(entt::registry&) override { m_log->push_back(m_name + ":attach"); }
    void OnDetach(entt::registry&) override { m_log->push_back(m_name + ":detach"); }
    void OnFixedUpdate(entt::registry&, float dt) override {
        m_log->push_back(m_name + ":fixed");
        lastFixedDelta = dt;
        ++fixedTicks;
    }
    void OnUpdate(entt::registry&, float dt) override {
        m_log->push_back(m_name + ":update");
        lastDelta = dt;
    }

    float lastFixedDelta{-1.0f};
    float lastDelta{-1.0f};
    int fixedTicks{0};

private:
    std::string m_name;
    std::vector<std::string>* m_log;
};

} // namespace

static void testLayersRunInPushOrder() {
    // Push order and nothing else - no priorities, no sorting. A game that
    // needs its systems sequenced pushes them in sequence, which is a thing it
    // knows and the engine never could.
    entt::registry registry;
    std::vector<std::string> log;
    LayerStack stack;

    stack.Push(std::make_unique<Recorder>("first", &log), registry);
    stack.Push(std::make_unique<Recorder>("second", &log), registry);
    stack.Push(std::make_unique<Recorder>("third", &log), registry);

    CHECK_EQ(stack.Size(), size_t{3});
    CHECK(log.size() == 3 && log[0] == "first:attach" && log[2] == "third:attach");

    log.clear();
    stack.FixedUpdate(registry, 1.0f / 60.0f);
    CHECK_MSG(log.size() == 3, "every layer must tick: got " + std::to_string(log.size()));
    CHECK(log[0] == "first:fixed");
    CHECK(log[1] == "second:fixed");
    CHECK_MSG(log[2] == "third:fixed", "and in the order they were pushed");

    log.clear();
    stack.Update(registry, 0.016f);
    CHECK(log[0] == "first:update" && log[2] == "third:update");
}

static void testLayersDetachInReverse() {
    // The only safe order when layers were pushed in dependency order: the last
    // one pushed may be built on the ones before it, so it has to come apart
    // first. Detaching forwards tears out the foundation while something is
    // still standing on it.
    entt::registry registry;
    std::vector<std::string> log;

    {
        LayerStack stack;
        stack.Push(std::make_unique<Recorder>("engine", &log), registry);
        stack.Push(std::make_unique<Recorder>("game", &log), registry);
        stack.Push(std::make_unique<Recorder>("ui", &log), registry);
        log.clear();
        stack.Clear(&registry);

        CHECK_MSG(log.size() == 3, "every layer must be detached: got " +
                                       std::to_string(log.size()));
        CHECK(log[0] == "ui:detach");
        CHECK(log[1] == "game:detach");
        CHECK_MSG(log[2] == "engine:detach", "the first pushed is the last detached");
        CHECK_MSG(stack.Empty(), "and the stack is empty afterwards");
    }
}

static void testTheFixedStepDeltaIsTheFixedStep() {
    // The whole reason OnFixedUpdate is separate from OnUpdate. A simulation
    // driven from a variable delta cannot be replayed and cannot agree with
    // itself across two machines; this callback must always be handed the same
    // number.
    entt::registry registry;
    std::vector<std::string> log;
    LayerStack stack;

    auto owned = std::make_unique<Recorder>("sim", &log);
    Recorder* sim = owned.get();
    stack.Push(std::move(owned), registry);

    stack.FixedUpdate(registry, 1.0f / 60.0f);
    stack.FixedUpdate(registry, 1.0f / 60.0f);
    stack.Update(registry, 0.0331f);

    CHECK_EQ(sim->fixedTicks, 2);
    CHECK_NEAR(sim->lastFixedDelta, 1.0f / 60.0f);
    CHECK_MSG(std::fabs(sim->lastDelta - 0.0331f) < 1e-6f,
              "the per-frame callback gets the real elapsed time, not the step");
}

namespace {

// Pushes a second layer from inside its own tick - a game starting a match, a
// level loading the systems it needs. That reallocates the vector being walked,
// which is why the walk is indexed rather than iterated.
struct Spawner : EngineLayer {
    Spawner(LayerStack* stack, std::vector<std::string>* log) : m_stack(stack), m_log(log) {}
    const char* Name() const override { return "spawner"; }

    void OnFixedUpdate(entt::registry& registry, float) override {
        m_log->push_back("spawner:fixed");
        if (!m_spawned) {
            m_spawned = true;
            m_stack->Push(std::make_unique<Recorder>("spawned", m_log), registry);
        }
    }

private:
    LayerStack* m_stack;
    std::vector<std::string>* m_log;
    bool m_spawned{false};
};

} // namespace

static void testALayerMayPushAnotherFromInsideItsTick() {
    // Iterating the vector here is a dangling iterator the moment the push
    // reallocates - a crash, or worse, a tick against freed memory.
    entt::registry registry;
    std::vector<std::string> log;
    LayerStack stack;

    stack.Push(std::make_unique<Spawner>(&stack, &log), registry);
    log.clear();

    stack.FixedUpdate(registry, 1.0f / 60.0f);

    CHECK_MSG(stack.Size() == 2, "the pushed layer must be in the stack: got " +
                                     std::to_string(stack.Size()));
    // Attached during the pass, and ticked at the end of the same one rather
    // than being skipped until the next frame.
    CHECK_MSG(log.size() == 3, "expected spawner tick, attach, spawned tick: got " +
                                   std::to_string(log.size()));
    CHECK(log[0] == "spawner:fixed");
    CHECK(log[1] == "spawned:attach");
    CHECK(log[2] == "spawned:fixed");

    // And the next pass is ordinary.
    log.clear();
    stack.FixedUpdate(registry, 1.0f / 60.0f);
    CHECK(log.size() == 2 && log[0] == "spawner:fixed" && log[1] == "spawned:fixed");

    stack.Clear(&registry);
}

namespace {

// Builds an entity in OnAttach and moves it every tick, which is the shape of
// every game that will ever use this.
struct WorldBuilder : EngineLayer {
    const char* Name() const override { return "world"; }

    void OnAttach(entt::registry& registry) override {
        entity = registry.create();
        registry.emplace<TagComponent>(entity, "Built by a layer");
        registry.emplace<TransformComponent>(entity);
    }

    void OnFixedUpdate(entt::registry& registry, float dt) override {
        registry.get<TransformComponent>(entity).position.x += dt;
    }

    entt::entity entity{entt::null};
};

} // namespace

static void testALayerOperatesOnTheRealScene() {
    // Not a copy, not a filtered view. The registry a layer is handed is the
    // one the engine's own systems read, or a game could build a world nothing
    // would ever draw.
    entt::registry registry;
    LayerStack stack;

    auto owned = std::make_unique<WorldBuilder>();
    WorldBuilder* builder = owned.get();
    stack.Push(std::move(owned), registry);

    CHECK_MSG(registry.valid(builder->entity), "the layer's entity must exist in the scene");
    CHECK_MSG(registry.all_of<TagComponent>(builder->entity),
              "with the components it gave it");

    for (int i = 0; i < 10; ++i) stack.FixedUpdate(registry, 0.1f);

    const float x = registry.get<TransformComponent>(builder->entity).position.x;
    CHECK_MSG(std::fabs(x - 1.0f) < 1e-4f,
              "ten ticks of 0.1 must have moved it one unit: got " + std::to_string(x));

    stack.Clear(&registry);
}

static void testANullLayerIsIgnoredRatherThanStored() {
    // A stack holding a null entry crashes on the next tick, a long way from
    // the push that did it.
    entt::registry registry;
    LayerStack stack;

    stack.Push(nullptr, registry);
    CHECK_MSG(stack.Empty(), "a null push must not grow the stack");

    stack.FixedUpdate(registry, 1.0f / 60.0f);
    stack.Update(registry, 0.016f);
    CHECK(true); // reaching here without a crash is the assertion
}

// --- being told the scene was replaced -----------------------------------------
//
// A scene load, an undo, Stop and a New scene all replace every entity in the registry, and a
// layer holding handles into the old scene was told nothing: SupersonicApp told the editor and
// no one else. The generation check lives in LayerStack, not in the app, because the app cannot
// be constructed in a suite and a mechanism that only the app owns is a mechanism no test can
// reach. SupersonicApp makes the one call; this is the rest.

namespace {

struct SceneWatcher : EngineLayer {
    SceneWatcher(std::string name, std::vector<std::string>* log) : m_name(std::move(name)), m_log(log) {}
    const char* Name() const override { return m_name.c_str(); }
    void OnAttach(entt::registry&) override { m_log->push_back(m_name + ":attach"); }
    void OnSceneChanged(entt::registry&) override {
        m_log->push_back(m_name + ":scene");
        if (pushFromInside != nullptr && stack != nullptr && registry != nullptr) {
            // A layer pushed from inside the callback, which the walk has to survive and must
            // not then tell about the scene it was built for.
            LayerStack* target = stack;
            stack = nullptr;
            target->Push(std::make_unique<SceneWatcher>(*pushFromInside, m_log), *registry);
        }
    }

    const std::string* pushFromInside{nullptr};
    LayerStack* stack{nullptr};
    entt::registry* registry{nullptr};

private:
    std::string m_name;
    std::vector<std::string>* m_log;
};

const char* kOneEntityScene = R"({"Version": 3, "Entities": [{"Tag": "P", "Id": 5}]})";

std::size_t countOf(const std::vector<std::string>& log, const std::string& entry) {
    std::size_t n = 0;
    for (const std::string& line : log) n += line == entry ? 1 : 0;
    return n;
}

} // namespace

static void testALayerIsToldWhenTheSceneIsReplaced() {
    entt::registry registry;
    std::vector<std::string> log;
    LayerStack stack;
    stack.Push(std::make_unique<SceneWatcher>("first", &log), registry);

    // Nothing has been replaced: not told, however often it is asked.
    stack.SyncScene(registry);
    stack.SyncScene(registry);
    CHECK_MSG(countOf(log, "first:scene") == 0, "a scene nobody replaced is not announced");

    // A load (SceneManager, a script's loadScene, a New scene).
    CHECK(SceneSerializer::DeserializeFromString(registry, kOneEntityScene).ok);
    stack.SyncScene(registry);
    CHECK_MSG(countOf(log, "first:scene") == 1, "told once after a load");
    stack.SyncScene(registry);
    CHECK_MSG(countOf(log, "first:scene") == 1, "and not again for the same scene");

    // The undo and Stop path restores a snapshot through the same loader.
    CHECK(SceneSerializer::DeserializeFromString(registry, SceneSerializer::SerializeSnapshot(registry)).ok);
    stack.SyncScene(registry);
    CHECK_MSG(countOf(log, "first:scene") == 2, "told again after a snapshot restore");

    // Two replacements between two syncs are one announcement: the layer is told the scene
    // is not the one it knew, not how many there were.
    CHECK(SceneSerializer::DeserializeFromString(registry, kOneEntityScene).ok);
    CHECK(SceneSerializer::DeserializeFromString(registry, kOneEntityScene).ok);
    stack.SyncScene(registry);
    CHECK_MSG(countOf(log, "first:scene") == 3, "a layer is told once however many scenes passed");

    // A layer pushed after a replacement is not told about the scene it was built for.
    stack.Push(std::make_unique<SceneWatcher>("late", &log), registry);
    stack.SyncScene(registry);
    CHECK_MSG(countOf(log, "late:scene") == 0, "a layer pushed into this scene is not told about it");
    CHECK(SceneSerializer::DeserializeFromString(registry, kOneEntityScene).ok);
    stack.SyncScene(registry);
    CHECK_MSG(countOf(log, "late:scene") == 1 && countOf(log, "first:scene") == 4, "but is told of the next one");

    // And in push order.
    log.clear();
    CHECK(SceneSerializer::DeserializeFromString(registry, kOneEntityScene).ok);
    stack.SyncScene(registry);
    CHECK(log.size() == 2 && log[0] == "first:scene" && log[1] == "late:scene");
    stack.Clear(&registry);
}

static void testALayerPushedFromInsideTheSceneCallbackIsAttachedAndNotToldAboutThatScene() {
    entt::registry registry;
    std::vector<std::string> log;
    LayerStack stack;
    const std::string childName = "child";

    auto parent = std::make_unique<SceneWatcher>("parent", &log);
    parent->pushFromInside = &childName;
    parent->stack = &stack;
    parent->registry = &registry;
    stack.Push(std::move(parent), registry);

    CHECK(SceneSerializer::DeserializeFromString(registry, kOneEntityScene).ok);
    stack.SyncScene(registry);

    CHECK_MSG(stack.Size() == 2, "the layer pushed from inside the callback joined the stack");
    CHECK_MSG(countOf(log, "child:attach") == 1, "and was attached at once");
    CHECK_MSG(countOf(log, "child:scene") == 0, "and is not told about the scene it was built for");
    stack.SyncScene(registry);
    CHECK_MSG(countOf(log, "child:scene") == 0 && countOf(log, "parent:scene") == 1,
              "not on the next sync either, and the parent is still told once");

    CHECK(SceneSerializer::DeserializeFromString(registry, kOneEntityScene).ok);
    stack.SyncScene(registry);
    CHECK_MSG(countOf(log, "child:scene") == 1, "it is told of the next replacement like any other");
    stack.Clear(&registry);
}

static void testEveryRouteThatReplacesTheSceneIsToldAndEveryRefusedOneIsNot() {
    // The routes into the one place that counts scenes (the end of the serializer's apply), each
    // as the engine takes it: a file (a game's loadScene and the editor's Open both end in
    // SceneSerializer::Deserialize), a string (undo, redo and Stop), the scene manager's deferred
    // New and Load (what ApplyPending does from inside a frame), and the loads that are REFUSED -
    // a file that is not there, text that does not parse, a scene that parses and is structurally
    // wrong - which leave the registry as it was and so must announce nothing: a layer told about
    // a replacement that did not happen would throw away entities that are still there.
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "supersonic-test-layerstack";
    std::error_code ec;
    fs::create_directories(dir, ec);
    const std::string scenePath = (dir / "one.scene").string();

    entt::registry registry;
    std::vector<std::string> log;
    LayerStack stack;
    stack.Push(std::make_unique<SceneWatcher>("watcher", &log), registry);
    const auto told = [&]() {
        stack.SyncScene(registry);
        return countOf(log, "watcher:scene");
    };

    // A file written by the engine, then read back.
    CHECK(SceneSerializer::DeserializeFromString(registry, kOneEntityScene).ok);
    CHECK_EQ(told(), size_t{1});
    CHECK(SceneSerializer::Serialize(registry, scenePath).ok);
    CHECK_EQ(told(), size_t{1});   // writing a scene replaces nothing

    const auto fromFile = SceneSerializer::Deserialize(registry, scenePath);
    CHECK_MSG(fromFile.ok, "the scene file loads: " + fromFile.message);
    CHECK_MSG(told() == 2, "told once after a load from a file");

    // The scene manager, as ApplyPending does it from inside a frame: nothing happens until then.
    SceneManager manager;
    SerializationResult result;
    manager.RequestLoad(scenePath);
    CHECK_MSG(told() == 2, "a load that is only requested has replaced nothing");
    CHECK(manager.ApplyPending(registry, result) && result.ok);
    CHECK_MSG(told() == 3, "told once after the manager applies a load");

    manager.RequestNew();
    CHECK_MSG(told() == 3, "and a New scene that is only requested has replaced nothing");
    CHECK(manager.ApplyPending(registry, result) && result.ok);
    CHECK_MSG(told() == 4 && registry.storage<entt::entity>().free_list() == 0u,
              "told once after the manager applies a New scene (which loads an empty one)");

    // Refused loads leave the scene as it was and are announced to nobody.
    const std::string before = SceneSerializer::SerializeToString(registry);
    manager.RequestLoad((dir / "no_such.scene").string());
    CHECK(manager.ApplyPending(registry, result));
    CHECK_MSG(!result.ok, "a scene file that is not there is refused");
    CHECK_MSG(told() == 4, "and announced to nobody");

    const auto garbage = SceneSerializer::DeserializeFromString(registry, "this is not json {");
    CHECK_MSG(!garbage.ok, "text that does not parse is refused");
    CHECK_MSG(told() == 4, "and announced to nobody");

    const auto malformed = SceneSerializer::DeserializeFromString(registry, R"({"Version": 3, "Entities": 7})");
    CHECK_MSG(!malformed.ok, "a scene whose entity list is not a list is refused: " + malformed.message);
    CHECK_MSG(told() == 4, "and announced to nobody");

    {
        std::ofstream broken(dir / "broken.scene");
        broken << R"({"Version": 3, "Entities": [{"Tag": "A", "Id": 2}, {"Tag": "B", "Id": 2}]})";   // a duplicate id
    }
    const auto duplicate = SceneSerializer::Deserialize(registry, (dir / "broken.scene").string());
    CHECK_MSG(!duplicate.ok, "a scene file with two entities of one id is refused: " + duplicate.message);
    CHECK_MSG(told() == 4, "and announced to nobody");
    CHECK_MSG(SceneSerializer::SerializeToString(registry) == before, "the scene is as it was after every refusal");

    stack.Clear(&registry);
}

// S19, step 1. The one announcement stays OnSceneChanged; what a layer reads INSIDE it to learn which replacement this was is the
// SceneLoadInfo that SceneManager::ApplyPending published, matched to the generation. An undo or a Stop replaces the scene and
// publishes no info, so the match is the test, and no second hook or counter exists to ask.
namespace {

struct LoadReader : EngineLayer {
    const char* Name() const override { return "reader"; }
    void OnSceneChanged(entt::registry& registry) override {
        ++told;
        const auto* info = registry.ctx().find<const SceneLoadInfo>();
        const auto* generation = registry.ctx().find<const SceneGeneration>();
        wasALoad = info != nullptr && generation != nullptr && info->generation == generation->value;
        to = wasALoad ? info->to : std::string();
        wasNew = wasALoad && info->isNew;
    }
    int told{0};
    bool wasALoad{false};
    bool wasNew{false};
    std::string to;
};

} // namespace

static void testALayerToldOfAReplacementCanTellALoadFromARestore() {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "supersonic-test-layerstack-info";
    std::error_code ec;
    fs::create_directories(dir, ec);
    const std::string scenePath = (dir / "one.scene").string();
    {
        std::ofstream file(scenePath);
        file << kOneEntityScene;
    }

    entt::registry registry;
    LayerStack stack;
    auto owned = std::make_unique<LoadReader>();
    LoadReader* reader = owned.get();
    stack.Push(std::move(owned), registry);
    SceneManager manager;
    SerializationResult result;

    manager.RequestLoad(scenePath);
    CHECK(manager.ApplyPending(registry, result) && result.ok);
    stack.SyncScene(registry);
    CHECK_MSG(reader->told == 1 && reader->wasALoad && reader->to == scenePath, "told of a manager's load, it finds the info of THAT load: " + reader->to);
    CHECK_MSG(!reader->wasNew, "and that it was not a New scene");

    // Undo, redo and Stop restore a snapshot: the layer is told, and the info it finds is the older load's.
    CHECK(SceneSerializer::DeserializeFromString(registry, SceneSerializer::SerializeSnapshot(registry)).ok);
    stack.SyncScene(registry);
    CHECK_MSG(reader->told == 2 && !reader->wasALoad, "told of a restore, it finds no info that describes it: the info is the load before");

    manager.RequestNew();
    CHECK(manager.ApplyPending(registry, result) && result.ok);
    stack.SyncScene(registry);
    CHECK_MSG(reader->told == 3 && reader->wasALoad && reader->wasNew, "a New scene is a load, and says it is new");

    // A refused load announces nothing, and a request that is not applied yet announces nothing.
    manager.RequestLoad((dir / "no_such.scene").string());
    stack.SyncScene(registry);
    CHECK(manager.ApplyPending(registry, result) && !result.ok);
    stack.SyncScene(registry);
    CHECK_MSG(reader->told == 3, "a load that failed replaced nothing, so nothing is announced");
    CHECK_MSG(manager.LastLoadFailed(), "and the manager says it failed");

    // Two loads between two syncs are one announcement, whose info is the LAST load's.
    manager.RequestLoad(scenePath);
    CHECK(manager.ApplyPending(registry, result) && result.ok);
    manager.RequestNew();
    CHECK(manager.ApplyPending(registry, result) && result.ok);
    stack.SyncScene(registry);
    CHECK_MSG(reader->told == 4 && reader->wasALoad && reader->wasNew, "two loads in one sync interval are told once, and the info is the later one's");
    stack.Clear(&registry);
    fs::remove_all(dir, ec);
}

static void runTests() {
    const ::test::OwnTempFolder ownTemp("layerstack");
    testALayerIsToldWhenTheSceneIsReplaced();
    testALayerToldOfAReplacementCanTellALoadFromARestore();
    testEveryRouteThatReplacesTheSceneIsToldAndEveryRefusedOneIsNot();
    testALayerPushedFromInsideTheSceneCallbackIsAttachedAndNotToldAboutThatScene();
    testLayersRunInPushOrder();
    testLayersDetachInReverse();
    testTheFixedStepDeltaIsTheFixedStep();
    testALayerMayPushAnotherFromInsideItsTick();
    testALayerOperatesOnTheRealScene();
    testANullLayerIsIgnoredRatherThanStored();
}

// S19 step 1 added one case (a layer told of a replacement can tell a load from a restore through SceneLoadInfo): 82 checks, none conditional on the machine, and the floor is the count.
TEST_MAIN("test_layerstack", 82)
