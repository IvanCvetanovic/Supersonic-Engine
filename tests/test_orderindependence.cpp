// HS18: order independence of the simulation (docs/planning/2026-11-27-plan/cards/HS18.md).
//
// One world, with the same stable ids, components and inputs, is computed through histories that leave its pools in different orders: the entities
// made in another order, some destroyed and made again under their own ids, the world written to a Gameplay slot and read back, a run checkpointed
// half way and restored. A tick walks its views in the order the pools' history left them, so the histories diverge: that is the control that shows
// this harness can see. The natural history holds the values the engine computed before this card.

#include "TestHarness.hpp"

#include "core/AnimationEvents.hpp"
#include "core/AiBrain.hpp"
#include "core/AiWorld.hpp"
#include "core/AnimationLibrary.hpp"
#include "core/Application.hpp"
#include "core/CameraRig3D.hpp"
#include "core/CameraRig3DSystem.hpp"
#include "core/CharacterController.hpp"
#include "core/Commands.hpp"
#include "core/Components.hpp"
#include "core/ContactTracker.hpp"
#include "core/CrowdAvoidance.hpp"
#include "core/EcsUtils.hpp"
#include "core/EngineLayer.hpp"
#include "core/EntityIds.hpp"
#include "core/FlowFieldCache.hpp"
#include "core/Formations.hpp"
#include "core/Input.hpp"
#include "core/LaunchOptions.hpp"
#include "core/NavAgentSystem.hpp"
#include "core/NavClearance.hpp"
#include "core/NavGrid.hpp"
#include "core/NavSystem.hpp"
#include "core/OrderSystem.hpp"
#include "core/PhysicsSettings.hpp"
#include "core/PhysicsSystem.hpp"
#include "core/PrefabSerializer.hpp"
#include "core/ProjectileSystem.hpp"
#include "core/Ragdoll.hpp"
#include "core/RagdollSystem.hpp"
#include "core/RandomService.hpp"
#include "core/RootMotion.hpp"
#include "core/RuntimeState.hpp"
#include "core/SaveGame.hpp"
#include "core/SceneSerializer.hpp"
#include "core/ScriptEngine.hpp"
#include "core/ScriptRegistry.hpp"
#include "core/SpatialIndex.hpp"
#include "core/SimulationClock.hpp"
#include "core/SimulationHost.hpp"
#include "core/Skeleton.hpp"
#include "core/SplineComponents.hpp"
#include "core/SpriteEvents.hpp"
#include "core/TerrainPick.hpp"
#include "core/StateBreakdown.hpp"
#include "core/StateHash.hpp"
#include "core/TweenSystem.hpp"
#include "core/VisionSystem.hpp"

#include <entt/entt.hpp>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <bit>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <numeric>
#include <cmath>
#include <random>
#include <set>
#include <string>
#include <vector>

using namespace Supersonic;

namespace {

constexpr float kTick = 1.0f / 60.0f;

// ---- a world as a list of logical entities ------------------------------------------------------------------------------------------------------
// The entity of spec i has the stable id i + 1 in every history. `parts` are its components, added in any order. What names another entity names it
// by id, so nothing is linked after.
using Part = std::function<void(entt::registry&, entt::entity)>;

struct World {
    std::vector<std::vector<Part>> specs;
    EntityIds::Id add(std::vector<Part> parts) {
        specs.push_back(std::move(parts));
        return static_cast<EntityIds::Id>(specs.size());
    }
    // The id the next add will have, for a part that names its own neighbour.
    EntityIds::Id next() const { return static_cast<EntityIds::Id>(specs.size() + 1); }
};

enum class History { Natural, Shuffled, Churned, ChurnedAgain };
constexpr History kOthers[] = {History::Shuffled, History::Churned, History::ChurnedAgain};


// std::shuffle and the distributions differ between standard libraries; an mt19937 and a remainder do not.
void shuffleBy(std::vector<std::size_t>& values, std::mt19937& random) {
    for (std::size_t i = values.size(); i > 1; --i) std::swap(values[i - 1], values[random() % i]);
}

std::vector<std::size_t> upTo(std::size_t n) {
    std::vector<std::size_t> values(n);
    std::iota(values.begin(), values.end(), std::size_t{0});
    return values;
}

// Makes the world in `registry`. A history but the natural one makes the entities in another order and adds their components in another order; a
// churned one also makes entities that are destroyed again between them (with the same components, so the same pools move), then destroys half of
// the real ones and makes them again under the same ids.
void build(entt::registry& registry, const World& world, History history) {
    EntityIds::Attach(registry);
    const bool shuffled = history != History::Natural;
    const bool churned = history == History::Churned || history == History::ChurnedAgain;
    std::mt19937 random(history == History::Shuffled ? 11u : history == History::Churned ? 23u : 47u);
    std::vector<entt::entity> made(world.specs.size(), entt::entity{entt::null});
    std::vector<entt::entity> junk;
    bool assigned = true;

    const auto dress = [&](entt::entity entity, const std::vector<Part>& parts) {
        std::vector<std::size_t> order = upTo(parts.size());
        if (shuffled) shuffleBy(order, random);
        for (const std::size_t p : order) parts[p](registry, entity);
    };
    const auto make = [&](std::size_t i) {
        made[i] = registry.create();
        dress(made[i], world.specs[i]);
        assigned = EntityIds::AssignExact(registry, made[i], static_cast<EntityIds::Id>(i + 1)) && assigned;
    };

    std::vector<std::size_t> order = upTo(world.specs.size());
    if (shuffled) shuffleBy(order, random);
    for (const std::size_t i : order) {
        if (churned && random() % 2 == 0) {
            junk.push_back(registry.create());
            dress(junk.back(), world.specs[random() % world.specs.size()]);
        }
        make(i);
        if (churned && !junk.empty() && random() % 3 == 0) {
            const std::size_t gone = random() % junk.size();
            registry.destroy(junk[gone]);
            junk.erase(junk.begin() + static_cast<std::ptrdiff_t>(gone));
        }
    }
    if (churned) {
        std::vector<std::size_t> again = upTo(world.specs.size());
        shuffleBy(again, random);
        again.resize(again.size() / 2);
        for (const std::size_t i : again) registry.destroy(made[i]);
        shuffleBy(again, random);
        for (const std::size_t i : again) make(i);
        for (const entt::entity entity : junk) registry.destroy(entity);
    }
    CHECK_MSG(assigned, "an entity of the world could not have its id");
}

// ---- a run --------------------------------------------------------------------------------------------------------------------------------------
struct Trail {
    std::map<uint64_t, uint64_t> hashes;      // by the clock's tick, after the frame that ran it
    std::map<uint64_t, std::string> seen;     // what the layer saw in that tick
    StateHash::StateBreakdown state;          // at the tick asked for, when one was
};

// What a scenario was seen to do, so that a test can say its world was not idle.
using Witness = std::shared_ptr<std::set<std::string>>;

struct Scenario {
    std::string name;
    Witness witnessed{std::make_shared<std::set<std::string>>()};
    World world;
    int ticks{120};
    std::function<void(entt::registry&)> setup;   // the context, before the world is made
    std::function<void(entt::registry&, uint64_t, std::string&)> drive;   // a tick's layer work and what it saw. Restart safe: it reads the clock.
};

struct Watch final : EngineLayer {
    const Scenario* scenario;
    Trail* trail;
    Watch(const Scenario& s, Trail& t) : scenario(&s), trail(&t) {}
    const char* Name() const override { return "OrderWatch"; }
    void OnFixedUpdate(entt::registry& registry, float) override {
        const auto* clock = registry.ctx().find<const SimulationClock>();
        if (clock == nullptr || !scenario->drive) return;
        std::string seen;
        scenario->drive(registry, clock->tick, seen);
        trail->seen[clock->tick] += seen;
    }
};

uint64_t clockOf(const entt::registry& registry) {
    const auto* clock = registry.ctx().find<const SimulationClock>();
    return clock != nullptr ? clock->tick : 0;
}

void restProcess() {
    Input::IgnoreLiveDevices(false);
    Input::ClearBindings();
    Input::Update(RawInputState{});
    Input::Update(RawInputState{});
    Input::BeginTickInput();
    Input::DiscardPendingTickInput();
    Application::ClearQuitRequest();
}

std::filesystem::path scratch(const std::string& name) {
    const std::filesystem::path folder = std::filesystem::temp_directory_path() / ("ss_hs18_" + name);
    std::error_code ec;
    std::filesystem::remove_all(folder, ec);
    std::filesystem::create_directories(folder, ec);
    return folder;
}

const std::filesystem::path& emptyScene() {
    static const std::filesystem::path path = [] {
        const std::filesystem::path file = scratch("scene") / "empty.scene";
        entt::registry empty;
        EntityIds::Attach(empty);
        CHECK(SceneSerializer::Serialize(empty, file.string()).ok);
        return file;
    }();
    return path;
}

LaunchOptions headless() {
    LaunchOptions options;
    options.headless = true;
    options.scenePath = emptyScene().string();
    options.maxFrames = 100000;
    options.fixedDelta = kTick;
    return options;
}

PhysicsSettings& settingsOf(entt::registry& registry) {
    if (auto* settings = registry.ctx().find<PhysicsSettings>()) return *settings;
    return registry.ctx().emplace<PhysicsSettings>();
}

// Gives every joint its other end, by the id its tag names: a history may make the other end later, so `run` links them once the world is made.
void linkJoints(entt::registry& registry) {
    for (const entt::entity entity : registry.view<JointComponent, TagComponent>()) {
        const std::string& tag = registry.get<TagComponent>(entity).tag;
        if (tag.rfind("joint:", 0) != 0) continue;
        registry.get<JointComponent>(entity).connectedBody = EntityIds::Find(registry, std::stoull(tag.substr(6)));
    }
}

using Configure = std::function<void(PhysicsSettings&)>;

Trail run(const Scenario& scenario, History history, const Configure& configure, uint64_t breakAt = 0) {
    restProcess();
    Trail trail;
    {
        SimulationHost host(headless());
        entt::registry& registry = host.Registry();
        if (scenario.setup) scenario.setup(registry);
        build(registry, scenario.world, history);
        linkJoints(registry);
        if (configure) configure(settingsOf(registry));
        host.PushLayer(std::make_unique<Watch>(scenario, trail));
        for (int i = 0; i < scenario.ticks; ++i) {
            host.RunFrames(1);
            trail.hashes[clockOf(registry)] = host.Hash();
            if (breakAt != 0 && clockOf(registry) == breakAt) trail.state = StateHash::Breakdown(registry);
        }
    }
    restProcess();
    return trail;
}

// The first tick from `from` on at which two trails differ, or 0.
struct Difference {
    uint64_t tick{0};
    std::string what;
};

Difference firstDifference(const Trail& a, const Trail& b, uint64_t from = 1) {
    static const std::string nothing;
    for (const auto& [tick, hash] : a.hashes) {
        if (tick < from) continue;
        const auto other = b.hashes.find(tick);
        if (other == b.hashes.end()) return {tick, "the other run has no such tick"};
        const auto mine = a.seen.find(tick);
        const auto theirs = b.seen.find(tick);
        const std::string& x = mine != a.seen.end() ? mine->second : nothing;
        const std::string& y = theirs != b.seen.end() ? theirs->second : nothing;
        if (x != y) {
            std::size_t at = 0;
            while (at < x.size() && at < y.size() && x[at] == y[at]) ++at;
            const std::size_t back = at > 60 ? at - 60 : 0;
            return {tick, "the layer saw \"" + x.substr(back, 120) + "\" and \"" + y.substr(back, 120) + "\""};
        }
        if (other->second != hash) return {tick, "the state hash"};
    }
    return {};
}

// The control: at least one other history computes something else, so a harness that says "equal" is able to say "different".
int historiesThatDiffer(const Scenario& scenario, const Configure& configure) {
    const Trail natural = run(scenario, History::Natural, configure);
    int differing = 0;
    for (const History history : kOthers) differing += firstDifference(natural, run(scenario, history, configure)).tick != 0 ? 1 : 0;
    return differing;
}

// One number for a whole trail: every hash and everything seen, in order (FNV-1a).
uint64_t digestOf(const Trail& trail) {
    uint64_t digest = 1469598103934665603ull;
    const auto fold = [&digest](const void* bytes, std::size_t size) {
        const auto* p = static_cast<const unsigned char*>(bytes);
        for (std::size_t i = 0; i < size; ++i) {
            digest ^= p[i];
            digest *= 1099511628211ull;
        }
    };
    for (const auto& [tick, hash] : trail.hashes) {
        fold(&tick, sizeof tick);
        fold(&hash, sizeof hash);
        const auto seen = trail.seen.find(tick);
        if (seen != trail.seen.end()) fold(seen->second.data(), seen->second.size());
    }
    return digest;
}

// ---- parts --------------------------------------------------------------------------------------------------------------------------------------
template <class T>
Part with(T value) {
    return [value](entt::registry& registry, entt::entity entity) { registry.emplace<T>(entity, value); };
}

Part place(const glm::vec3& position, const glm::vec3& scale = glm::vec3(1.0f), const glm::vec3& rotation = glm::vec3(0.0f)) {
    TransformComponent transform;
    transform.position = position;
    transform.scale = scale;
    transform.rotation = rotation;
    return with(transform);
}

Part boxed(const glm::vec3& size, bool trigger = false) {
    BoxColliderComponent collider;
    collider.size = size;
    collider.isTrigger = trigger;
    return with(collider);
}

Part ball(float radius, bool trigger = false) {
    SphereColliderComponent collider;
    collider.radius = radius;
    collider.isTrigger = trigger;
    return with(collider);
}

Part capsuled(float radius, float height) {
    CapsuleColliderComponent collider;
    collider.radius = radius;
    collider.height = height;
    return with(collider);
}

Part hulled() {
    ConvexHullColliderComponent collider;
    collider.sourcePrimitive = "Cube";
    return with(collider);
}

Part meshed() {
    MeshColliderComponent collider;
    collider.sourcePrimitive = "Cube";
    return with(collider);
}

Part compounded() {
    CompoundColliderComponent compound;
    ColliderPart left;
    left.shape = ColliderPart::Shape::Box;
    left.center = {0.25f, 0.0f, 0.0f};
    left.size = {0.4f, 0.4f, 0.4f};
    ColliderPart right;
    right.shape = ColliderPart::Shape::Sphere;
    right.center = {-0.25f, 0.0f, 0.0f};
    right.radius = 0.25f;
    compound.parts = {left, right};
    return with(compound);
}

Part body(float mass) {
    RigidBodyComponent rigid;
    rigid.mass = mass;
    return with(rigid);
}

Part kinematic() {
    RigidBodyComponent rigid;
    rigid.isKinematic = true;
    return with(rigid);
}

Part joint(JointComponent::Type type, EntityIds::Id to, const glm::vec3& anchor, const glm::vec3& connectedAnchor) {
    return [=](entt::registry& registry, entt::entity entity) {
        JointComponent made;
        made.type = type;
        made.anchor = anchor;
        made.connectedAnchor = connectedAnchor;
        made.distance = 1.0f;
        made.rope = type == JointComponent::Type::Distance;
        // The other end may not exist yet in this history: `linkJoints` gives it once the world is made, from the tag.
        registry.emplace<JointComponent>(entity, made);
        registry.emplace<TagComponent>(entity, TagComponent{"joint:" + std::to_string(to)});
    };
}

// ---- the rig of the ragdoll and the walker ------------------------------------------------------------------------------------------------------
struct JointAt {
    const char* name;
    int parent;
    glm::vec3 at;
};

Skeleton humanoidRig() {
    static const std::vector<JointAt> joints = {
        {"hips", -1, {0.0f, 1.0f, 0.0f}},        {"spine", 0, {0.0f, 1.2f, 0.0f}},       {"chest", 1, {0.0f, 1.4f, 0.0f}},
        {"neck", 2, {0.0f, 1.6f, 0.0f}},         {"head", 3, {0.0f, 1.76f, 0.0f}},       {"headTop", 4, {0.0f, 1.98f, 0.0f}},
        {"shoulder.L", 2, {0.06f, 1.55f, 0.0f}}, {"arm.L", 6, {0.2f, 1.55f, 0.0f}},      {"forearm.L", 7, {0.5f, 1.55f, 0.0f}},
        {"hand.L", 8, {0.76f, 1.55f, 0.0f}},     {"finger.L", 9, {0.84f, 1.55f, 0.0f}},  {"shoulder.R", 2, {-0.06f, 1.55f, 0.0f}},
        {"arm.R", 11, {-0.2f, 1.55f, 0.0f}},     {"forearm.R", 12, {-0.5f, 1.55f, 0.0f}}, {"hand.R", 13, {-0.76f, 1.55f, 0.0f}},
        {"finger.R", 14, {-0.84f, 1.55f, 0.0f}}, {"thigh.L", 0, {0.1f, 0.95f, 0.0f}},    {"shin.L", 16, {0.1f, 0.52f, 0.0f}},
        {"foot.L", 17, {0.1f, 0.08f, 0.0f}},     {"toe.L", 18, {0.1f, 0.02f, 0.17f}},    {"thigh.R", 0, {-0.1f, 0.95f, 0.0f}},
        {"shin.R", 20, {-0.1f, 0.52f, 0.0f}},    {"foot.R", 21, {-0.1f, 0.08f, 0.0f}},   {"toe.R", 22, {-0.1f, 0.02f, 0.17f}},
    };
    Skeleton skeleton;
    for (const JointAt& at : joints) {
        Joint made;
        made.name = at.name;
        made.parent = at.parent;
        made.restTranslation = at.at - (at.parent >= 0 ? joints[static_cast<std::size_t>(at.parent)].at : glm::vec3(0.0f));
        skeleton.joints.push_back(made);
    }
    const std::vector<glm::mat4> rest = Ragdoll::RestMatrices(skeleton);
    for (std::size_t i = 0; i < skeleton.joints.size(); ++i) skeleton.joints[i].inverseBind = glm::inverse(rest[i]);
    return skeleton;
}

std::vector<AnimationClip> rigClips() {
    AnimationClip droop;
    droop.name = "Droop";
    droop.duration = 1.0f;
    AnimChannel arm;
    arm.joint = 7;
    arm.path = AnimPath::Rotation;
    arm.times = {0.0f, 1.0f};
    const glm::quat down(0.7071068f, 0.0f, 0.0f, -0.7071068f);
    arm.values = {glm::vec4(down.x, down.y, down.z, down.w), glm::vec4(down.x, down.y, down.z, down.w)};
    droop.channels = {arm};

    AnimationClip walk;
    walk.name = "Walk";
    walk.duration = 1.0f;
    AnimChannel hips;
    hips.joint = 0;
    hips.path = AnimPath::Translation;
    hips.times = {0.0f, 1.0f};
    hips.values = {glm::vec4(0.0f, 1.0f, 0.0f, 0.0f), glm::vec4(0.0f, 1.0f, 1.5f, 0.0f)};
    walk.channels = {hips};
    return {droop, walk};
}

void publishRig(entt::registry& registry) {
    auto* const* library = registry.ctx().find<AnimationLibrary*>();
    CHECK_MSG(library != nullptr, "the host has no animation library");
    if (library != nullptr) (*library)->Insert("test://humanoid", humanoidRig(), rigClips());
}

Part skinned(const char* clip, bool simulated) {
    return [=](entt::registry& registry, entt::entity entity) {
        registry.emplace<MeshComponent>(entity).filePath = "test://humanoid";
        auto& animator = registry.emplace<AnimatorComponent>(entity);
        animator.clipName = clip;
        animator.simulated = simulated;
    };
}

// ---- what a layer sees --------------------------------------------------------------------------------------------------------------------------
void note(std::string& seen, float value) { seen += std::to_string(std::bit_cast<uint32_t>(value)) + ","; }

void note(std::string& seen, const entt::registry& registry, entt::entity entity) {
    seen += std::to_string(entity == entt::null ? 0 : EntityIds::Of(registry, entity)) + " ";
}

// Set for a run by testNoSwitchIsTheEngineAsItWas: an entity's Exit events are written down in the order of what they say, not in the order the tracker lists them. With no switch on
// that is the order the tracker's std::unordered_set walks its pairs, which is the C++ library's (PhysicsSettings::sortedContactExits).
bool g_exitsInAnyOrder = false;

// The contact events of every entity with an id, in id order, each entity's in the order the tracker lists them (but see g_exitsInAnyOrder).
void noteContacts(entt::registry& registry, std::string& seen, std::set<std::string>& witnessed) {
    auto* const* tracker = registry.ctx().find<ContactTracker*>();
    if (tracker == nullptr) return;
    for (EntityIds::Id id = 1; id < EntityIds::NextToAllocate(registry); ++id) {
        const entt::entity entity = EntityIds::Find(registry, id);
        if (entity == entt::null) continue;
        const auto* events = (*tracker)->For(entity);
        if (events == nullptr) continue;
        seen += "C" + std::to_string(id) + ":";
        std::vector<std::string> exits;
        for (const ContactTracker::Event& event : *events) {
            witnessed.insert(event.isTrigger ? "trigger" : "contact");
            if (event.phase == ContactTracker::Phase::Exit) witnessed.insert("exit");
            std::string one;
            note(one, registry, event.other);
            one += std::to_string(static_cast<int>(event.phase)) + (event.isTrigger ? "t" : "s");
            note(one, event.impulse);
            note(one, event.point.x);
            note(one, event.normal.y);
            if (g_exitsInAnyOrder && event.phase == ContactTracker::Phase::Exit) exits.push_back(std::move(one));
            else seen += one;
        }
        std::sort(exits.begin(), exits.end());
        for (const std::string& one : exits) seen += one;
        seen += ";";
    }
}

// Each kind of query over the pile, in the order each answers.
void noteQueries(entt::registry& registry, std::string& seen, std::set<std::string>& witnessed) {
    QueryFilter filter;
    filter.includeTriggers = true;
    seen += "R:";
    for (int x = -1; x <= 1; ++x) {
        for (int z = -1; z <= 1; ++z) {
            const PhysicsSystem::RayHit hit = PhysicsSystem::Raycast(registry, {0.5f * static_cast<float>(x), 14.0f, 0.5f * static_cast<float>(z)},
                                                                     {0.0f, -1.0f, 0.0f}, 20.0f, filter);
            note(seen, registry, hit.entity);
            note(seen, hit.distance);
        }
    }
    std::vector<PhysicsSystem::RayHit> rays;
    PhysicsSystem::RaycastAll(registry, {-12.0f, 0.6f, 0.05f}, {1.0f, 0.0f, 0.0f}, 30.0f, filter, rays);
    seen += " A:";
    for (const auto& hit : rays) note(seen, registry, hit.entity);
    std::vector<entt::entity> near;
    PhysicsSystem::OverlapSphere(registry, {0.0f, 1.0f, 0.0f}, 2.5f, near);
    seen += " O:";
    for (const entt::entity entity : near) note(seen, registry, entity);
    std::vector<entt::entity> at;
    PhysicsSystem::OverlapPoint(registry, {0.0f, 0.3f, 0.0f}, at, filter);
    seen += " P:";
    for (const entt::entity entity : at) note(seen, registry, entity);
    std::vector<ShapeCastHit> cast;
    PhysicsSystem::ShapeCastAll(registry, PhysicsShape::MakeSphere({0.0f, 12.0f, 0.0f}, 0.6f), {0.0f, -13.0f, 0.0f}, filter, ShapeCastOptions{}, cast);
    seen += " S:";
    for (const auto& hit : cast) {
        note(seen, registry, hit.entity);
        note(seen, hit.fraction);
    }
    if (!rays.empty() && !near.empty() && !at.empty() && !cast.empty()) witnessed.insert("queries");
    seen += " H:";
    for (const ProjectileHit& hit : ProjectileSystem::Hits(registry)) {
        witnessed.insert("projectile hit");
        note(seen, registry, hit.projectile);
        note(seen, registry, hit.other);
    }
    if (const AnimationEvents* events = FindAnimationEvents(registry)) {
        seen += " E:";
        for (const AnimationEvent& event : events->sprite) {
            witnessed.insert("sprite event");
            note(seen, registry, event.entity);
        }
    }
}

// ---- the yard: a pile, joints, a character, projectiles, platforms, a ragdoll, a walker, sprites and a tween -------------------------------------
struct YardIds {
    EntityIds::Id character{0};
    EntityIds::Id ragdoll{0};
    EntityIds::Id walker{0};
    EntityIds::Id tweened{0};
    EntityIds::Id platform{0};
    EntityIds::Id follower{0};
    EntityIds::Id chainEnd{0};
};

Scenario yardScenario() {
    Scenario yard;
    yard.name = "yard";
    yard.ticks = 100;
    World& w = yard.world;
    auto ids = std::make_shared<YardIds>();

    // The ground: a floor, two walls that keep the pile together, a mesh block, a height field and a tile map, each with something dropped on it.
    w.add({place({0.0f, -0.5f, 0.0f}), boxed({40.0f, 1.0f, 40.0f})});
    w.add({place({-1.6f, 1.0f, 0.0f}), boxed({0.5f, 2.0f, 5.0f})});
    w.add({place({1.6f, 1.0f, 0.0f}), boxed({0.5f, 2.0f, 5.0f})});
    w.add({place({7.0f, 0.5f, 0.0f}, {3.0f, 1.0f, 3.0f}), meshed()});
    {
        HeightfieldColliderComponent field;
        field.width = 12;
        field.depth = 12;
        field.heightScale = 1.0f;
        w.add({place({-9.0f, 0.3f, 0.0f}), with(field)});
        TilemapComponent map;
        map.width = 6;
        map.height = 2;
        map.cells.assign(12, 0);
        w.add({place({0.0f, 1.0f, -9.0f}), with(map), with(TilemapColliderComponent{})});
    }
    w.add({place({7.2f, 2.2f, 0.1f}), body(1.0f), ball(0.4f)});
    w.add({place({-9.2f, 3.0f, 0.1f}), body(1.0f), boxed({0.6f, 0.6f, 0.6f})});
    w.add({place({-8.7f, 4.0f, 0.3f}), body(1.0f), ball(0.4f)});
    w.add({place({0.3f, 4.0f, -9.0f}), body(1.0f), boxed({0.6f, 0.6f, 0.6f})});

    // The pile: every collider kind that can move, close enough to push each other from the first ticks.
    for (int i = 0; i < 20; ++i) {
        const glm::vec3 at(0.32f * static_cast<float>(i % 3 - 1), 0.6f + 0.4f * static_cast<float>(i), 0.3f * static_cast<float>((i / 3) % 3 - 1));
        const float mass = 1.0f + 0.25f * static_cast<float>(i % 4);
        switch (i % 5) {
            case 0: w.add({place(at), body(mass), boxed({0.7f, 0.7f, 0.7f})}); break;
            case 1: w.add({place(at), body(mass), ball(0.42f)}); break;
            case 2: w.add({place(at), body(mass), capsuled(0.28f, 1.0f)}); break;
            case 3: w.add({place(at, glm::vec3(0.65f)), body(mass), hulled()}); break;
            default: w.add({place(at), body(mass), compounded()}); break;
        }
    }
    w.add({place({0.0f, 0.8f, 0.0f}), boxed({2.6f, 1.6f, 3.0f}, true)});
    w.add({place({0.0f, 2.2f, 0.0f}), ball(1.2f, true)});

    // Joints, all with solveOrder 0: a chain from one anchor, and one of each other type hung from the same anchor.
    const EntityIds::Id anchor = w.add({place({4.0f, 5.0f, 2.0f}), boxed({0.2f, 0.2f, 0.2f})});
    EntityIds::Id previous = anchor;
    for (int i = 1; i <= 4; ++i) {
        previous = w.add({place({4.0f + 0.6f * static_cast<float>(i), 5.0f, 2.0f}), body(1.0f), ball(0.2f),
                          joint(JointComponent::Type::Point, previous, {-0.3f, 0.0f, 0.0f}, {0.3f, 0.0f, 0.0f})});
    }
    ids->chainEnd = previous;
    w.add({place({3.4f, 5.0f, 2.0f}), body(2.0f), boxed({0.3f, 0.3f, 0.3f}), joint(JointComponent::Type::Hinge, anchor, {0.3f, 0.0f, 0.0f}, {-0.3f, 0.0f, 0.0f})});
    w.add({place({4.0f, 5.0f, 2.7f}), body(1.5f), boxed({0.3f, 0.3f, 0.3f}), joint(JointComponent::Type::Weld, anchor, {0.0f, 0.0f, -0.35f}, {0.0f, 0.0f, 0.35f})});
    w.add({place({4.0f, 4.0f, 2.0f}), body(1.0f), ball(0.2f), joint(JointComponent::Type::Distance, anchor, {0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f})});
    w.add({place({4.0f, 5.0f, 1.3f}), body(1.0f), capsuled(0.15f, 0.6f), joint(JointComponent::Type::ConeTwist, anchor, {0.0f, 0.0f, 0.35f}, {0.0f, 0.0f, -0.35f})});

    // A character walking into the pile, three projectiles flying through it, a platform with a box on it and a follower on a path.
    ids->character = w.add({place({-3.2f, 0.82f, 0.2f}), kinematic(), capsuled(0.4f, 1.6f), with(CharacterControllerComponent{})});
    for (int i = 0; i < 3; ++i) {
        ProjectileComponent shot;
        shot.velocity = {14.0f + static_cast<float>(i), 0.0f, 0.2f * static_cast<float>(i)};
        shot.radius = 0.1f;
        shot.gravityScale = 0.1f;
        shot.pushMass = 1.0f;
        shot.pierceCount = 1;
        shot.bounceCount = 2;
        shot.lifetimeTicks = 90;
        w.add({place({-7.0f, 0.5f + 0.4f * static_cast<float>(i), -0.4f + 0.4f * static_cast<float>(i)}), with(shot)});
    }
    {
        MovingPlatformComponent platform;
        platform.waypoints = {{5.0f, 1.0f, -5.0f}, {8.0f, 1.0f, -5.0f}};
        platform.speed = 2.0f;
        ids->platform = w.add({place({5.0f, 1.0f, -5.0f}), kinematic(), boxed({2.0f, 0.3f, 2.0f}), with(platform)});
        w.add({place({5.0f, 1.6f, -5.0f}), body(1.0f), boxed({0.5f, 0.5f, 0.5f})});
        SplineComponent spline;
        spline.points = {{0.0f, 1.0f, 6.0f}, {3.0f, 2.0f, 6.0f}, {6.0f, 1.0f, 6.0f}};
        const EntityIds::Id path = w.add({with(spline)});
        PathFollowerComponent follower;
        follower.spline = EntityRef{path};
        follower.speed = 3.0f;
        follower.mode = PathMode::PingPong;
        ids->follower = w.add({place({0.0f, 1.0f, 6.0f}), kinematic(), ball(0.3f), with(follower)});
    }

    // A ragdoll (made at tick 8, so its bodies are made in a tick) and a walker whose clip moves it.
    ids->ragdoll = w.add({place({2.6f, 0.0f, 3.0f}), skinned("Droop", false)});
    ids->walker = w.add({place({-3.0f, 0.0f, 4.0f}), kinematic(), skinned("Walk", true), with(RootMotionComponent{})});

    // Sprites with events, and an entity a tween moves.
    for (int i = 0; i < 5; ++i) {
        SpriteAnimationComponent flipbook;
        flipbook.columns = 4;
        flipbook.frameCount = 4;
        flipbook.framesPerSecond = 24.0f + 6.0f * static_cast<float>(i);
        SpriteEventsComponent events;
        events.events = {{1, "step"}, {3, "land"}};
        w.add({place({static_cast<float>(i), 3.0f, 8.0f}), with(flipbook), with(events)});
    }
    ids->tweened = w.add({place({-6.0f, 2.0f, 5.0f}), ball(0.3f), kinematic()});

    yard.setup = [](entt::registry& registry) {
        publishRig(registry);
        settingsOf(registry);
    };
    yard.drive = [ids, witnessed = yard.witnessed](entt::registry& registry, uint64_t tick, std::string& seen) {
        const entt::entity walker = EntityIds::Find(registry, ids->character);
        if (walker != entt::null) {
            const CharacterMoveResult moved = CharacterController::Move(registry, walker, {2.5f, 0.0f, 0.0f}, kTick);
            seen += "M:";
            note(seen, moved.moved.x);
            note(seen, moved.moved.z);
            if (moved.slides > 0) witnessed->insert("character slid");
        }
        if (tick == 3) {
            const float from[4] = {-6.0f, 2.0f, 5.0f, 0.0f};
            const float to[4] = {-4.0f, 2.0f, 5.0f, 0.0f};
            TweenSystem::Start(registry, EntityIds::Find(registry, ids->tweened), TweenTarget::Position, 0, from, to, 0.4f, TweenLoop::PingPong);
        }
        if (tick == 8) {
            RagdollActivation activation;
            activation.impulse = {-30.0f, 10.0f, 4.0f};
            CHECK(RagdollSystem::Activate(registry, EntityIds::Find(registry, ids->ragdoll), activation));
        }
        noteContacts(registry, seen, *witnessed);
        noteQueries(registry, seen, *witnessed);
        const auto moved = [&](EntityIds::Id id, const glm::vec3& from) {
            const entt::entity entity = EntityIds::Find(registry, id);
            return entity != entt::null && glm::length(registry.get<TransformComponent>(entity).position - from) > 0.2f;
        };
        if (RagdollSystem::BodyCount(registry) >= 10) witnessed->insert("ragdoll");
        if (moved(ids->tweened, {-6.0f, 2.0f, 5.0f})) witnessed->insert("tween");
        if (moved(ids->walker, {-3.0f, 0.0f, 4.0f})) witnessed->insert("root motion");
        if (moved(ids->platform, {5.0f, 1.0f, -5.0f})) witnessed->insert("platform");
        if (moved(ids->follower, {0.0f, 1.0f, 6.0f})) witnessed->insert("path follower");
        if (moved(ids->chainEnd, {6.4f, 5.0f, 2.0f})) witnessed->insert("joint chain");
    };
    return yard;
}

// ---- scripts: a shared random stream, events, spawns and destroys ------------------------------------------------------------------------------
// Each wanderer draws its step from a SHARED stream, so who draws first decides who gets which number; it counts what it hears in a fold whose
// value depends on the order; spawners take ids as they ask, in the order they are run.
void wanderScript(SupersonicScriptContext* ctx) {
    const SupersonicScriptRandom* rng = ctx->rng;
    const SupersonicScriptData* data = ctx->data;
    const SupersonicScriptEvents* events = ctx->events;
    const SupersonicEntity self = ctx->entityId;
    const float step = rng->range(rng->opaque, "shared", 0, 0.01f, 0.05f);
    ctx->position[0] += step;
    for (int i = 0; i < events->count(events->opaque); ++i) {
        SupersonicEvent event{};
        if (events->at(events->opaque, i, &event) != 0) {
            const float heard = data->getState(data->opaque, self, "heard", 0.0f);
            data->setState(data->opaque, self, "heard", heard * 0.5f + event.value[0]);
        }
    }
    if (rng->chance(rng->opaque, "say", 1, 0.2f) != 0) {
        const float value[4] = {step, 0.0f, 0.0f, 0.0f};
        events->emit(events->opaque, "ping", self, 0, value);
    }
}

std::string& spawnedPrefab() {
    static std::string path;
    return path;
}

void spawnerScript(SupersonicScriptContext* ctx) {
    const SupersonicScriptData* data = ctx->data;
    const SupersonicEntity self = ctx->entityId;
    const float count = data->getState(data->opaque, self, "ticks", 0.0f) + 1.0f;
    data->setState(data->opaque, self, "ticks", count);
    if (count == 4.0f || count == 9.0f) {
        const float at[3] = {ctx->position[0], ctx->position[1] + 2.0f, ctx->position[2]};
        ctx->world->spawnPrefabEx(ctx->world->opaque, spawnedPrefab().c_str(), at);
    }
}

Part scripted(const char* name) {
    ScriptComponent script;
    script.scriptName = name;
    return with(script);
}

Scenario scriptScenario() {
    Scenario scripts;
    scripts.name = "scripts";
    scripts.ticks = 60;
    World& w = scripts.world;
    w.add({place({0.0f, -0.5f, 0.0f}), boxed({40.0f, 1.0f, 40.0f})});
    for (int i = 0; i < 9; ++i) w.add({place({static_cast<float>(i) - 4.0f, 1.0f, 0.0f}), body(1.0f), ball(0.3f), scripted("Hs18Wander")});
    for (int i = 0; i < 3; ++i) w.add({place({static_cast<float>(3 * i) - 3.0f, 0.2f, 4.0f}), scripted("Hs18Spawner")});
    scripts.setup = [](entt::registry& registry) {
        ScriptRegistry::Get().Register("Hs18Wander", wanderScript, ScriptRegistry::Origin::Plugin);
        ScriptRegistry::Get().Register("Hs18Spawner", spawnerScript, ScriptRegistry::Origin::Plugin);
        settingsOf(registry);
        if (spawnedPrefab().empty()) {
            entt::registry source;
            const entt::entity entity = source.create();
            source.emplace<TagComponent>(entity, TagComponent{"spawned"});
            source.emplace<TransformComponent>(entity);
            source.emplace<RigidBodyComponent>(entity);
            source.emplace<SphereColliderComponent>(entity).radius = 0.3f;
            const std::string path = (scratch("prefab") / "spawned.prefab").string();
            CHECK(PrefabSerializer::SavePrefab(source, entity, path).ok);
            spawnedPrefab() = path;
        }
    };
    scripts.drive = [witnessed = scripts.witnessed](entt::registry& registry, uint64_t, std::string& seen) {
        noteContacts(registry, seen, *witnessed);
        for (const auto [entity, tag] : registry.view<const TagComponent>().each()) {
            if (tag.tag == "spawned" && EntityIds::Of(registry, entity) != EntityIds::kNone) witnessed->insert("spawned");
        }
        for (EntityIds::Id id = 1; id < EntityIds::NextToAllocate(registry); ++id) {
            const entt::entity entity = EntityIds::Find(registry, id);
            const auto* script = entity != entt::null ? registry.try_get<ScriptComponent>(entity) : nullptr;
            if (script == nullptr) continue;
            seen += std::to_string(id) + ":";
            for (const auto& [name, value] : script->state) {
                if (name == "heard" && value != 0.0f) witnessed->insert("event heard");
                seen += name + "=";
                note(seen, value);
            }
        }
    };
    return scripts;
}

// ---- the game's services: orders, nav agents, flow fields, formations, the spatial grid, vision and AI agents, driven as a layer drives them ---
bool foeNear(AiContext& c) {
    const AiKey foes = c.Key("foes"), foe = c.Key("foe");
    const uint64_t seen = c.Nearest(static_cast<float>(c.Arg(0)), static_cast<uint32_t>(c.Int(foes)));
    c.SetId(foe, seen);
    return seen != 0;
}

AiStatus charge(AiContext& c) {
    glm::vec3 at;
    if (!c.PositionOf(c.Id(c.Key("foe")), at)) return AiStatus::Failure;
    if (c.Entering() || c.Tick() % 16 == 0) c.Issue(CommandType::AttackMove, at);
    return glm::length(at - c.Position()) > 1.5f ? AiStatus::Running : AiStatus::Success;
}

AiStatus wander(AiContext& c) {
    const float x = c.Random().Range(2.0f, 30.0f);
    const float z = c.Random().Range(2.0f, 30.0f);
    c.Issue(CommandType::Move, glm::vec3(x, 0.0f, z));
    return AiStatus::Success;
}

const char* const kSoldierBrain =
    "{\"Version\": 1, \"Period\": 4, \"Blackboard\": [{\"Key\": \"foes\", \"Type\": \"Int\"}, {\"Key\": \"foe\", \"Type\": \"Id\"}], "
    "\"Tree\": {\"Type\": \"Selector\", \"Reactive\": true, \"Children\": ["
    "{\"Type\": \"Sequence\", \"Reactive\": true, \"Children\": [{\"Type\": \"Condition\", \"Leaf\": \"foe_near\", \"Args\": [6]}, {\"Type\": \"Action\", \"Leaf\": \"charge\"}]},"
    "{\"Type\": \"Sequence\", \"Children\": [{\"Type\": \"Action\", \"Leaf\": \"wander\"}, {\"Type\": \"Wait\", \"Ticks\": 30}]}]}}";

uint32_t sideOf(const entt::registry& registry, entt::entity entity) {
    const OwnerComponent* owner = registry.try_get<OwnerComponent>(entity);
    return owner != nullptr ? owner->team : 0u;
}

struct AgentGame {
    NavGrid grid;
    NavClearance classes;
    FlowFieldCache flows;
    CrowdStore crowd;
    OrderWorld orders;
    SpatialIndex index;
    FormationStore formations;
    AiLeafRegistry leaves;
    std::unique_ptr<AiWorld> brains;
    uint32_t group{0};

    AgentGame() {
        CHECK(grid.Resize(32, 32));
        orders.nav.grid = &grid;
        orders.nav.classes = &classes;
        orders.nav.flows = &flows;
        orders.nav.crowd = &crowd;
        CHECK(leaves.RegisterCondition("foe_near", foeNear));
        CHECK(leaves.RegisterAction("charge", charge));
        CHECK(leaves.RegisterAction("wander", wander));
        brains = std::make_unique<AiWorld>(leaves, AiSettings{6});
        std::string error;
        CHECK_MSG(brains->LoadBrain("soldier", kSoldierBrain, error), error);
        SpatialGrid::Config config;
        config.bounds.cellSize = 4.0f;
        config.width = config.height = 8;
        CHECK(index.Configure(config));
    }
};

// `nudged`: the first unit starts one representable step further along x, which a run that sees the world must see.
Scenario agentScenario(bool nudged = false) {
    Scenario agents;
    agents.name = "agents";
    agents.ticks = 90;
    World& w = agents.world;
    std::vector<EntityIds::Id> units;
    // Four walls to path round and to hide behind, and 24 units of two sides.
    for (int i = 0; i < 4; ++i) {
        w.add({place({8.0f + 5.0f * static_cast<float>(i), 1.0f, 14.0f + static_cast<float>(i % 2) * 3.0f}), boxed({1.0f, 2.0f, 6.0f})});
    }
    for (int i = 0; i < 24; ++i) {
        const float x = 3.0f + 2.0f * static_cast<float>(i % 8) + 0.1f * static_cast<float>(i / 8);
        const float z = 4.0f + 2.0f * static_cast<float>(i / 8) + (i % 2 == 0 ? 0.0f : 16.0f);
        const PlayerId side = static_cast<PlayerId>(1 + i % 2);
        NavAgentComponent agent;
        agent.maxSpeed = 2.0f + 0.5f * static_cast<float>(i % 3);
        VisionComponent vision;
        vision.team = static_cast<uint32_t>(i % 2);
        vision.sightRange = 8.0f;
        units.push_back(w.add({place({nudged && i == 0 ? std::nextafter(x, 100.0f) : x, 0.0f, z}), with(agent), with(OwnerComponent{side, static_cast<TeamId>(side)}), with(vision)}));
    }
    const auto game = std::make_shared<std::unique_ptr<AgentGame>>();
    agents.setup = [game](entt::registry& registry) {
        *game = std::make_unique<AgentGame>();
        settingsOf(registry);
    };
    agents.drive = [game, units, witnessed = agents.witnessed](entt::registry& registry, uint64_t tick, std::string& seen) {
        AgentGame& g = **game;
        const auto unit = [&](std::size_t i) { return EntityIds::Find(registry, units[i]); };
        if (tick == 1) {
            NavSystem::StampColliders(registry, g.orders.nav.bounds, g.grid);
            VisionConfig vision;
            vision.width = vision.height = 32;
            CHECK(VisionSystem::Configure(registry, vision));
            std::vector<entt::entity> ranks;
            for (std::size_t i = 16; i < 24; ++i) ranks.push_back(unit(i));
            g.group = g.formations.Form(registry, ranks, FormationTemplate{});
            CHECK(g.group != 0 && g.formations.Move(g.group, {28.0f, 0.0f, 26.0f}));
            for (std::size_t i = 0; i < 8; ++i) {
                CHECK(g.brains->Add(registry, unit(i), "soldier"));
                CHECK(g.brains->SetInt(units[i], g.brains->Key("foes"), sideOf(registry, unit(i)) == 1 ? 2 : 1));
            }
        }
        // As a game writes it: the range in the view's order.
        std::vector<entt::entity> all;
        for (const entt::entity e : registry.view<const NavAgentComponent>()) all.push_back(e);
        g.index.Rebuild(registry, all, [&](entt::entity e) { return std::optional<SpatialShape>{{0.4f, 1u << (sideOf(registry, e) == 2 ? 1u : 0u)}}; });
        std::vector<Command> commands;
        AiInputs inputs;
        inputs.spatial = &g.index;
        inputs.commands = &commands;
        g.brains->Update(registry, inputs);
        if (!commands.empty()) witnessed->insert("agents command");
        if (tick == 2) {
            std::vector<EntityIds::Id> marching(units.begin() + 8, units.begin() + 16);
            Command move;
            move.type = static_cast<uint8_t>(CommandType::Move);
            move.player = 1;
            move.sequence = 1;
            for (const EntityIds::Id id : marching) {
                if (sideOf(registry, EntityIds::Find(registry, id)) == 1) move.units.push_back(id);
            }
            CHECK(Commands::Quantise({24.0f, 0.0f, 5.0f}, move.point));
            commands.push_back(move);
        }
        if (OrderSystem::Update(registry, commands, g.orders).applied > 0) witnessed->insert("orders");
        g.formations.Update(registry, g.orders.nav, kTick);
        NavAgentSystem::Update(registry, g.orders.nav, kTick);
        g.flows.Step(300);
        if (g.flows.Begun() > 0) witnessed->insert("flow field");
        VisionSystem::Update(registry);
        for (std::size_t i = 0; i < units.size(); ++i) {
            std::vector<entt::entity> near;
            g.index.NearestN(registry.get<TransformComponent>(unit(i)).position, 4, 8.0f, near);
            seen += "N:";
            for (const entt::entity e : near) note(seen, registry, e);
            if (near.size() > 1) witnessed->insert("spatial");
            seen += std::to_string(static_cast<int>(registry.get<NavAgentComponent>(unit(i)).state.status)) + ";";
        }
        if (const VisionState* vision = VisionSystem::Find(registry)) {
            for (uint32_t team = 0; team < 2; ++team) {
                seen += "V:";
                for (const VisionState::Seen& target : vision->VisibleTo(team)) {
                    witnessed->insert("vision");
                    note(seen, registry, target.entity);
                }
            }
        }
        if (const Formation* formation = g.formations.Find(g.group)) {
            seen += "F:" + std::to_string(static_cast<int>(formation->status)) + ",";
            if (formation->leader.x > 12.0f) witnessed->insert("formation");
            note(seen, formation->leader.x);
            note(seen, formation->heading.x);
        }
        const std::string brains = g.brains->Encode();
        seen += "B:" + std::to_string(brains.size()) + ":";
        uint64_t digest = 1469598103934665603ull;
        for (const char c : brains) digest = (digest ^ static_cast<unsigned char>(c)) * 1099511628211ull;
        seen += std::to_string(digest);
    };
    return agents;
}

} // namespace

// ---- with no switch, the engine is as it was ----------------------------------------------------------------------------------------------------
namespace {

// What each scenario is built to do, it does: an idle world would agree with itself whatever order it was walked in.
void testTheScenariosDoWhatTheyAreFor() {
    const std::vector<std::pair<Scenario, std::vector<std::string>>> expected = {
        {yardScenario(), {"contact", "trigger", "exit", "queries", "projectile hit", "sprite event", "character slid", "ragdoll", "tween", "root motion",
                          "platform", "path follower", "joint chain"}},
        {scriptScenario(), {"contact", "spawned", "event heard"}},
        {agentScenario(), {"agents command", "orders", "flow field", "vision", "formation", "spatial"}},
    };
    for (const auto& [scenario, names] : expected) {
        run(scenario, History::Natural, {});
        for (const std::string& name : names) CHECK_MSG(scenario.witnessed->count(name) == 1, scenario.name + " did not show: " + name);
    }
}

// The values the unchanged engine computed (recorded before HS18 touched a source file, GCC 13.3, Linux x64): a world with no switch on computes them
// still. A digest is every tick's state hash and everything the layer saw (queries, contact events, hits), in order.
constexpr uint64_t kYardDigest = 1371850271917778958ull;
constexpr uint64_t kScriptDigest = 16612825895341731706ull;
constexpr uint64_t kAgentDigest = 12888704638601139221ull;

// The same trails with each entity's Exit events written down in an order that does not depend on the C++ library (g_exitsInAnyOrder). The order the tracker lists them in is the one
// thing in the digests above that does: it is the order its std::unordered_set walks the last tick's pairs, so a Windows (MSVC) build of this engine gives other digests for the yard
// and the scripts than a Linux (libstdc++) one with every state hash and every other observation equal. These two were recorded on 27 December 2026 (GCC 13.3, Linux x64) by the runs
// that reproduce the digests above, so they are what the engine before HS18 computed too. The agents' world has no contact events.
constexpr uint64_t kYardDigestAnyExitOrder = 3731128382937227306ull;
constexpr uint64_t kScriptDigestAnyExitOrder = 1207600024279214202ull;

void testNoSwitchIsTheEngineAsItWas() {
    struct Pinned {
        Scenario scenario;
        uint64_t digest;         // as the tracker lists the events
        uint64_t anyExitOrder;   // with each entity's Exit events sorted
    };
    const Pinned pinned[] = {{yardScenario(), kYardDigest, kYardDigestAnyExitOrder},
                             {scriptScenario(), kScriptDigest, kScriptDigestAnyExitOrder},
                             {agentScenario(), kAgentDigest, kAgentDigest}};
    for (const auto& [scenario, digest, anyExitOrder] : pinned) {
        g_exitsInAnyOrder = true;
        const uint64_t sorted = digestOf(run(scenario, History::Natural, {}));
        g_exitsInAnyOrder = false;
        CHECK_MSG(sorted == anyExitOrder, scenario.name + " with no switch, its Exit events sorted, hashed to " + std::to_string(sorted) + " and the engine before HS18 gave " + std::to_string(anyExitOrder));
#if !defined(__GLIBCXX__)
        // Where the world has contact events, the digest with the tracker's own order is libstdc++'s order of an unordered_set, which no other library walks in.
        if (digest != anyExitOrder) {
            ::test::notChecked(scenario.name + " with no switch, in the order the tracker lists Exit events: that order is the C++ library's (std::unordered_set), and the pinned digest is libstdc++'s");
            continue;
        }
#endif
        const uint64_t got = digestOf(run(scenario, History::Natural, {}));
        CHECK_MSG(got == digest, scenario.name + " with no switch hashed to " + std::to_string(got) + " and the engine before HS18 gave " + std::to_string(digest));
    }
}

// The control of the harness: without a switch the yard and the scripts differ by history. The services (orders, agents, formations, flow fields,
// the spatial grid, vision, AI) walk by id already, so for them the control is a world that differs by one representable step.
void testAHistoryIsSeenWithoutTheSwitches() {
    CHECK_EQ(historiesThatDiffer(yardScenario(), {}), 3);
    CHECK_EQ(historiesThatDiffer(scriptScenario(), {}), 3);
    CHECK_EQ(historiesThatDiffer(agentScenario(), {}), 0);
    CHECK(firstDifference(run(agentScenario(), History::Natural, {}), run(agentScenario(true), History::Natural, {})).tick != 0);
}

// ---- slots --------------------------------------------------------------------------------------------------------------------------------------
namespace sg = Supersonic::SaveGame;

void writeSlot(entt::registry& registry, const std::filesystem::path& folder, sg::SnapshotMode mode) {
    sg::WriteOptions options;
    options.mode = mode;
    options.slot.name = "s";
    options.slot.savedAt = 1798000000.0;
    const sg::WriteResult written = sg::Write(folder, "s", registry, options);
    CHECK_MSG(written.ok, written.error);
}

// `scenario` read from the slot in a fresh host and run: the frame that applies the load, then the scenario's ticks.
Trail runFromSlot(const Scenario& scenario, const std::filesystem::path& folder, sg::SnapshotMode mode, int ticks) {
    restProcess();
    Trail trail;
    {
        SimulationHost host(headless());
        entt::registry& registry = host.Registry();
        if (scenario.setup) scenario.setup(registry);
        host.PushLayer(std::make_unique<Watch>(scenario, trail));
        sg::RestoreOptions options;
        options.mode = mode;
        options.recover = false;
        const sg::RestoreResult restored = sg::Restore(registry, folder, "s", options);
        CHECK_MSG(restored.queued, restored.error);
        host.RunFrames(1);
        trail.seen.clear();   // what the empty world saw in the frame that loads
        for (int i = 0; i < ticks; ++i) {
            host.RunFrames(1);
            trail.hashes[clockOf(registry)] = host.Hash();
        }
    }
    restProcess();
    return trail;
}

// ---- the switches --------------------------------------------------------------------------------------------------------------------------------
const Configure kOrdered = [](PhysicsSettings& settings) {
    settings.canonicalOrder = true;
    settings.canonicalScriptOrder = true;
};

// Every other history of `scenario` computes the natural one's ticks with `configure` on both; where one does not, the first tick and the state
// that differs there.
void checkEveryHistoryAgrees(const Scenario& scenario, const Configure& configure, const std::string& label) {
    const Trail natural = run(scenario, History::Natural, configure);
    CHECK_EQ(natural.hashes.size(), static_cast<std::size_t>(scenario.ticks));
    for (std::size_t h = 0; h < std::size(kOthers); ++h) {
        const History history = kOthers[h];
        const Trail other = run(scenario, history, configure);
        const Difference difference = firstDifference(natural, other);
        std::string where;
        if (difference.tick != 0) {
            const Trail a = run(scenario, History::Natural, configure, difference.tick);
            const Trail b = run(scenario, history, configure, difference.tick);
            where = " at tick " + std::to_string(difference.tick) + ": " + difference.what + "\n" + StateHash::DescribeDivergence(a.state, b.state);
        }
        CHECK_MSG(difference.tick == 0, label + ", " + scenario.name + ", history " + std::to_string(h + 1) + " differs" + where);
    }
}

void testEveryHistoryComputesTheSameTicksWithTheSwitches() {
    for (const Scenario& scenario : {yardScenario(), scriptScenario(), agentScenario()}) checkEveryHistoryAgrees(scenario, kOrdered, "switches on");
}

// ---- a slot and a checkpoint ---------------------------------------------------------------------------------------------------------------------
// The world made in `history`, written to a Gameplay slot before its first tick: the loader remakes it in the order of the file, which is the order
// of the pool it was written from.
Trail runFromAGameplaySlot(const Scenario& scenario, History history, const Configure& configure) {
    const std::filesystem::path folder = scratch("gameplay");
    restProcess();
    {
        SimulationHost host(headless());
        entt::registry& registry = host.Registry();
        if (scenario.setup) scenario.setup(registry);
        build(registry, scenario.world, history);
        linkJoints(registry);
        if (configure) configure(settingsOf(registry));
        writeSlot(registry, folder, sg::SnapshotMode::Gameplay);
    }
    return runFromSlot(scenario, folder, sg::SnapshotMode::Gameplay, scenario.ticks);
}

void testAGameplaySlotLoadComputesTheSameTicks() {
    for (const Scenario& scenario : {yardScenario(), scriptScenario()}) {
        const Trail loaded = runFromAGameplaySlot(scenario, History::Natural, kOrdered);
        const Difference asMade = firstDifference(run(scenario, History::Natural, kOrdered), loaded);
        CHECK_MSG(asMade.tick == 0, scenario.name + " loaded from its slot differs from the world it was made as at tick " + std::to_string(asMade.tick) +
                                        ": " + asMade.what);
        for (const History history : {History::Churned, History::ChurnedAgain}) {
            const Difference difference = firstDifference(loaded, runFromAGameplaySlot(scenario, history, kOrdered));
            CHECK_MSG(difference.tick == 0, scenario.name + " from a churned world's slot differs at tick " + std::to_string(difference.tick) + ": " + difference.what);
        }
        // The control: without the switches the slot of a churned world gives other ticks.
        CHECK(firstDifference(runFromAGameplaySlot(scenario, History::Natural, {}), runFromAGameplaySlot(scenario, History::Churned, {})).tick != 0);
    }
}

// A Runtime checkpoint half way, restored into a fresh host, continues as the run it was taken from. The layer of the services holds its state
// outside the registry, so this is the yard and the scripts (test_ai and test_orders hold the services' checkpoints).
void testACheckpointResumesTheSameTicks() {
    for (const Scenario& scenario : {yardScenario(), scriptScenario()}) {
        const int saveAt = scenario.ticks / 3;
        const std::filesystem::path folder = scratch("runtime");
        Trail original;
        restProcess();
        {
            SimulationHost host(headless());
            entt::registry& registry = host.Registry();
            if (scenario.setup) scenario.setup(registry);
            build(registry, scenario.world, History::Churned);
            linkJoints(registry);
            kOrdered(settingsOf(registry));
            host.PushLayer(std::make_unique<Watch>(scenario, original));
            host.RunFrames(saveAt);
            writeSlot(registry, folder, sg::SnapshotMode::Runtime);
            for (int i = saveAt; i < scenario.ticks; ++i) {
                host.RunFrames(1);
                original.hashes[clockOf(registry)] = host.Hash();
            }
        }
        restProcess();
        const Trail resumed = runFromSlot(scenario, folder, sg::SnapshotMode::Runtime, scenario.ticks - saveAt);
        CHECK_EQ(resumed.hashes.size(), original.hashes.size());
        const Difference difference = firstDifference(original, resumed, static_cast<uint64_t>(saveAt) + 1);
        CHECK_MSG(difference.tick == 0, scenario.name + " restored at tick " + std::to_string(saveAt) + " differs at tick " + std::to_string(difference.tick) + ": " + difference.what);
    }
}

// ---- each pass, one by one ------------------------------------------------------------------------------------------------------------------------
// The histories above say that something differs, not which pass. These cases put entities of one kind where their order shows, and read it: ids come
// out ascending with the switch on, in every history, whatever way the view holds them. A pass that walks its view again reverses the natural history.
enum class Kind { Box, Capsule, Sphere, Hull, Heightfield, Tiles, Mesh, Compound };
constexpr Kind kKinds[] = {Kind::Box, Kind::Capsule, Kind::Sphere, Kind::Hull, Kind::Heightfield, Kind::Tiles, Kind::Mesh, Kind::Compound};
constexpr const char* kKindNames[] = {"box", "capsule", "sphere", "hull", "heightfield", "tile map", "mesh", "compound"};
constexpr int kStatics = 5;

// A static collider of `kind` around the origin, its top at y = 0.5.
std::vector<Part> staticOf(Kind kind) {
    switch (kind) {
    case Kind::Box: return {place({0.0f, 0.0f, 0.0f}), boxed({2.0f, 1.0f, 2.0f})};
    case Kind::Capsule: return {place({0.0f, 0.0f, 0.0f}), capsuled(0.5f, 1.0f)};
    case Kind::Sphere: return {place({0.0f, 0.0f, 0.0f}), ball(0.5f)};
    case Kind::Hull: return {place({0.0f, 0.0f, 0.0f}, {2.0f, 1.0f, 2.0f}), hulled()};
    case Kind::Heightfield: {
        HeightfieldColliderComponent field;
        field.width = 8;
        field.depth = 8;
        field.heightScale = 0.0f;
        return {place({0.0f, 0.5f, 0.0f}), with(field)};
    }
    case Kind::Tiles: {
        TilemapComponent map;
        map.width = 2;
        map.height = 1;
        map.cells.assign(2, 0);
        return {place({-1.0f, 0.5f, 0.0f}), with(map), with(TilemapColliderComponent{})};
    }
    case Kind::Mesh: return {place({0.0f, 0.0f, 0.0f}, {2.0f, 1.0f, 2.0f}), meshed()};
    case Kind::Compound: return {place({0.0f, 0.25f, 0.0f}), compounded()};
    }
    return {};
}

std::vector<uint64_t> idsUpTo(int n) {
    std::vector<uint64_t> ids(static_cast<std::size_t>(n));
    std::iota(ids.begin(), ids.end(), uint64_t{1});
    return ids;
}

std::string listed(const std::vector<uint64_t>& ids) {
    std::string text;
    for (const uint64_t id : ids) text += std::to_string(id) + " ";
    return text;
}

// Five statics of one kind in one place and a ball touching them. What one tick's layer saw: the ball's contacts, and what the three queries list.
struct Seen {
    std::vector<uint64_t> contacts, overlap, cast, rayAll;
    uint64_t ray{0};
    uint64_t pick{0};   // the terrain a pick met first, where the statics are terrains
};

Seen probeKind(Kind kind, History history, const Configure& configure) {
    Scenario scenario;
    scenario.name = kKindNames[static_cast<std::size_t>(kind)];
    scenario.ticks = 1;
    for (int i = 0; i < kStatics; ++i) scenario.world.add(staticOf(kind));
    const EntityIds::Id ballId = scenario.world.add({place({0.0f, 0.9f, 0.0f}), body(1.0f), ball(0.5f)});
    auto seen = std::make_shared<Seen>();
    scenario.drive = [seen, ballId](entt::registry& registry, uint64_t, std::string&) {
        const entt::entity probe = EntityIds::Find(registry, ballId);
        if (auto* const* tracker = registry.ctx().find<ContactTracker*>(); tracker != nullptr) {
            if (const auto* events = (*tracker)->For(probe)) {
                for (const ContactTracker::Event& event : *events) seen->contacts.push_back(EntityIds::Of(registry, event.other));
            }
        }
        const glm::vec3 origin(0.2f, 5.0f, 0.0f);
        const glm::vec3 down(0.0f, -1.0f, 0.0f);
        const PhysicsSystem::RayHit nearest = PhysicsSystem::Raycast(registry, origin, down, 20.0f, probe);
        if (nearest.hit) seen->ray = EntityIds::Of(registry, nearest.entity);
        std::vector<PhysicsSystem::RayHit> all;
        QueryFilter filter;
        filter.ignore = probe;
        PhysicsSystem::RaycastAll(registry, origin, down, 20.0f, filter, all);
        for (const PhysicsSystem::RayHit& hit : all) seen->rayAll.push_back(EntityIds::Of(registry, hit.entity));
        std::vector<entt::entity> near;
        PhysicsSystem::OverlapSphere(registry, {0.0f, 0.7f, 0.0f}, 0.4f, near, probe);
        for (const entt::entity entity : near) seen->overlap.push_back(EntityIds::Of(registry, entity));
        std::vector<ShapeCastHit> swept;
        PhysicsSystem::ShapeCastAll(registry, PhysicsShape::MakeSphere({0.2f, 3.0f, 0.0f}, 0.1f), down * 10.0f, filter, ShapeCastOptions{}, swept);
        for (const ShapeCastHit& hit : swept) seen->cast.push_back(EntityIds::Of(registry, hit.entity));
        if (const std::optional<GroundHit> picked = TerrainPick::Raycast(registry, Ray{{0.2f, 5.0f, 0.0f}, down}, 20.0f)) {
            seen->pick = EntityIds::Of(registry, picked->terrain);
        }
    };
    run(scenario, history, configure);
    return *seen;
}

const Configure kQueriesOnly = [](PhysicsSettings& settings) { settings.canonicalOrder = true; };

void testEachColliderKindIsGatheredByStableId() {
    const std::vector<uint64_t> expected = idsUpTo(kStatics);
    for (const Kind kind : kKinds) {
        const std::string name = kKindNames[static_cast<std::size_t>(kind)];
        for (const History history : {History::Natural, History::Shuffled, History::Churned}) {
            const Seen seen = probeKind(kind, history, kQueriesOnly);
            CHECK_MSG(seen.contacts == expected, name + ": the ball's contacts came as " + listed(seen.contacts));
        }
    }
}

void testEachQueryWalkIsByStableId() {
    const std::vector<uint64_t> expected = idsUpTo(kStatics);
    for (const Kind kind : kKinds) {
        const std::string name = kKindNames[static_cast<std::size_t>(kind)];
        for (const History history : {History::Natural, History::Shuffled, History::Churned}) {
            const Seen seen = probeKind(kind, history, kQueriesOnly);
            CHECK_MSG(seen.overlap == expected, name + ": OverlapSphere listed " + listed(seen.overlap));
            CHECK_MSG(seen.rayAll == expected, name + ": RaycastAll listed " + listed(seen.rayAll));
            CHECK_MSG(seen.cast == expected, name + ": ShapeCastAll listed " + listed(seen.cast));
            CHECK_MSG(seen.ray == 1u, name + ": a tie went to " + std::to_string(seen.ray));
            if (kind == Kind::Heightfield) CHECK_MSG(seen.pick == 1u, "a terrain pick's tie went to " + std::to_string(seen.pick));
        }
    }
    // The control: with the switch off the walk is the view's, and the natural history lists the newest first.
    const Seen off = probeKind(Kind::Box, History::Natural, {});
    CHECK(off.overlap != expected);
    CHECK(off.ray != 1u);
    CHECK(probeKind(Kind::Heightfield, History::Natural, {}).pick != 1u);
}

// Joints of one solveOrder solve in the order they are walked. The same two joints solved in id order by solveOrder instead are the oracle.
std::vector<glm::vec3> hubRun(History history, bool canonical, bool ordered) {
    Scenario scenario;
    scenario.name = "joints";
    scenario.ticks = 4;
    World& w = scenario.world;
    const EntityIds::Id hub = 3;
    const auto tether = [&](float x, float distance, int order) {
        w.add({place({x, 5.0f, 0.0f}), body(1.0f), [=](entt::registry& registry, entt::entity entity) {
                   JointComponent made;
                   made.type = JointComponent::Type::Distance;
                   made.distance = distance;
                   made.solveOrder = ordered ? order : 0;
                   registry.emplace<JointComponent>(entity, made);
                   registry.emplace<TagComponent>(entity, "joint:" + std::to_string(hub));
               }});
    };
    tether(-1.0f, 0.5f, 0);
    tether(1.5f, 0.6f, 1);
    CHECK(w.add({place({0.0f, 5.0f, 0.0f}), body(1.0f)}) == hub);
    auto positions = std::make_shared<std::vector<glm::vec3>>();
    scenario.drive = [positions](entt::registry& registry, uint64_t, std::string&) {
        positions->clear();
        for (EntityIds::Id id = 1; id <= 3; ++id) positions->push_back(registry.get<TransformComponent>(EntityIds::Find(registry, id)).position);
    };
    run(scenario, history, [canonical](PhysicsSettings& settings) { settings.canonicalOrder = canonical; });
    return *positions;
}

void testJointsOfOneSolveOrderSolveByStableId() {
    const std::vector<glm::vec3> oracle = hubRun(History::Natural, false, true);
    for (const History history : {History::Natural, History::Shuffled, History::Churned}) CHECK(hubRun(history, true, false) == oracle);
    CHECK(hubRun(History::Natural, false, false) != oracle);   // the control: the pool's order, newest first
}

// A joint wakes a sleeper only when the walk has already woken what it hangs from, so the order of the walk decides how far a push travels in a tick.
bool farSleeperWoke(History history, bool canonical) {
    Scenario scenario;
    scenario.name = "waking";
    scenario.ticks = 1;
    World& w = scenario.world;
    const auto sleeper = [](const glm::vec3& at, const glm::vec3& velocity) {
        return [at, velocity](entt::registry& registry, entt::entity entity) {
            RigidBodyComponent rigid;
            rigid.useGravity = false;
            rigid.isSleeping = true;
            rigid.velocity = velocity;
            rigid.sleepPosition = at;   // the parts of a history come in any order, so the transform may not be there yet
            registry.emplace<RigidBodyComponent>(entity, rigid);
        };
    };
    const auto tied = [](EntityIds::Id to) {
        return [to](entt::registry& registry, entt::entity entity) {
            JointComponent made;
            made.type = JointComponent::Type::Distance;
            made.distance = 1.0f;
            registry.emplace<JointComponent>(entity, made);
            registry.emplace<TagComponent>(entity, "joint:" + std::to_string(to));
        };
    };
    // 1 moves; 2 sleeps with a velocity written from outside and hangs from 1; 3 sleeps still and hangs from 2.
    w.add({place({0.0f, 0.0f, 0.0f}), [](entt::registry& registry, entt::entity entity) {
               RigidBodyComponent rigid;
               rigid.useGravity = false;
               rigid.velocity = {3.0f, 0.0f, 0.0f};
               registry.emplace<RigidBodyComponent>(entity, rigid);
           }});
    w.add({place({1.0f, 0.0f, 0.0f}), sleeper({1.0f, 0.0f, 0.0f}, {3.0f, 0.0f, 0.0f}), tied(1)});
    w.add({place({2.0f, 0.0f, 0.0f}), sleeper({2.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}), tied(2)});
    auto awake = std::make_shared<bool>(false);
    scenario.drive = [awake](entt::registry& registry, uint64_t, std::string&) {
        *awake = !registry.get<RigidBodyComponent>(EntityIds::Find(registry, 3)).isSleeping;
    };
    run(scenario, history, [canonical](PhysicsSettings& settings) { settings.canonicalOrder = canonical; });
    return *awake;
}

void testTheWakingPassWalksByStableId() {
    for (const History history : {History::Natural, History::Shuffled, History::Churned}) CHECK(farSleeperWoke(history, true));
    CHECK(!farSleeperWoke(History::Natural, false));   // the control: the newest joint is looked at first, before its partner woke
}

// The Exits of a tick: the ball leaves five statics at once, or two of them are destroyed under it. The statics are in one place, so their bounds start at one x and
// the contacts come by id (testContactExitsFollowTheContacts holds the other case).
struct ExitScenario {
    Scenario scenario;
    std::shared_ptr<std::vector<uint64_t>> exits{std::make_shared<std::vector<uint64_t>>()};
};

ExitScenario exitScenario(bool destroyTwo) {
    ExitScenario made;
    Scenario& scenario = made.scenario;
    scenario.name = "exits";
    scenario.ticks = 4;
    for (int i = 0; i < kStatics; ++i) scenario.world.add(staticOf(Kind::Box));
    const EntityIds::Id ballId = scenario.world.add({place({0.0f, 0.9f, 0.0f}), body(1.0f), ball(0.5f)});
    auto ids = std::make_shared<std::map<entt::entity, uint64_t>>();
    scenario.drive = [ids, exits = made.exits, ballId, destroyTwo](entt::registry& registry, uint64_t tick, std::string&) {
        const entt::entity probe = EntityIds::Find(registry, ballId);
        for (const auto [entity, component] : registry.view<const IdComponent>().each()) ids->emplace(entity, component.value);
        if (auto* const* tracker = registry.ctx().find<ContactTracker*>(); tracker != nullptr) {
            if (const auto* events = (*tracker)->For(probe)) {
                for (const ContactTracker::Event& event : *events) {
                    if (event.phase == ContactTracker::Phase::Exit) exits->push_back(ids->at(event.other));
                }
            }
        }
        if (tick != 2) return;
        if (destroyTwo) {
            registry.destroy(EntityIds::Find(registry, 2));
            registry.destroy(EntityIds::Find(registry, 4));
        } else {
            registry.get<TransformComponent>(probe).position = {0.0f, 20.0f, 0.0f};
        }
    };
    return made;
}

std::vector<uint64_t> exitsOf(History history, const Configure& configure, bool destroyTwo) {
    const ExitScenario made = exitScenario(destroyTwo);
    run(made.scenario, history, configure);
    return *made.exits;
}

void testContactExitsComeByStableId() {
    const Configure sorted = [](PhysicsSettings& settings) {
        settings.canonicalOrder = true;
        settings.sortedContactExits = true;   // canonicalOrder wins: handle order is history too
    };
    for (const History history : {History::Natural, History::Shuffled, History::Churned}) {
        for (const Configure& configure : {kQueriesOnly, sorted}) {
            const std::vector<uint64_t> moved = exitsOf(history, configure, false);
            CHECK_MSG(moved == idsUpTo(kStatics), "exits came as " + listed(moved));
            const std::vector<uint64_t> destroyed = exitsOf(history, configure, true);
            CHECK_MSG((destroyed == std::vector<uint64_t>{2, 4}), "exits of the destroyed came as " + listed(destroyed));
        }
    }
    // The control: by handle, a world made in another order reports its exits in another.
    CHECK(exitsOf(History::Shuffled, [](PhysicsSettings& settings) { settings.sortedContactExits = true; }, false) != idsUpTo(kStatics));
}

// A checkpoint taken between a pair's last touch and its Exit carries the order the Exit comes in.
void testARestoredTrackerReportsItsExitsById() {
    const std::filesystem::path folder = scratch("exits");
    {
        const ExitScenario original = exitScenario(false);
        restProcess();
        Trail trail;
        SimulationHost host(headless());
        entt::registry& registry = host.Registry();
        build(registry, original.scenario.world, History::Churned);
        kQueriesOnly(settingsOf(registry));
        host.PushLayer(std::make_unique<Watch>(original.scenario, trail));
        host.RunFrames(2);   // the ball is moved away at the end of tick 2; the tracker still holds that tick's pairs
        writeSlot(registry, folder, sg::SnapshotMode::Runtime);
    }
    restProcess();
    const ExitScenario resumed = exitScenario(false);
    runFromSlot(resumed.scenario, folder, sg::SnapshotMode::Runtime, 1);
    CHECK_MSG(*resumed.exits == idsUpTo(kStatics), "restored exits came as " + listed(*resumed.exits));
}

// Exits come in the order their pairs' contacts came the tick before, which is the sweep's (along x, then gather order), not the ids': a floor and three crates on it at
// x = 4, 0 and -4 (ids 2, 3, 4), lifted off after tick 2, leave the floor in the order 4, 3, 2 in every history.
std::vector<uint64_t> floorExits(History history, const Configure& configure) {
    Scenario scenario;
    scenario.name = "floor exits";
    scenario.ticks = 4;
    scenario.world.add({place({0.0f, -0.5f, 0.0f}), boxed({20.0f, 1.0f, 2.0f})});
    for (const float x : {4.0f, 0.0f, -4.0f}) scenario.world.add({place({x, 0.45f, 0.0f}), body(1.0f), boxed({1.0f, 1.0f, 1.0f})});
    auto ids = std::make_shared<std::map<entt::entity, uint64_t>>();
    auto exits = std::make_shared<std::vector<uint64_t>>();
    scenario.drive = [ids, exits](entt::registry& registry, uint64_t tick, std::string&) {
        const entt::entity floor = EntityIds::Find(registry, 1);
        for (const auto [entity, component] : registry.view<const IdComponent>().each()) ids->emplace(entity, component.value);
        if (auto* const* tracker = registry.ctx().find<ContactTracker*>(); tracker != nullptr) {
            if (const auto* events = (*tracker)->For(floor)) {
                for (const ContactTracker::Event& event : *events) {
                    if (event.phase == ContactTracker::Phase::Exit) exits->push_back(ids->at(event.other));
                }
            }
        }
        if (tick != 2) return;
        for (const EntityIds::Id id : {2u, 3u, 4u}) registry.get<TransformComponent>(EntityIds::Find(registry, id)).position.y = 20.0f;
    };
    run(scenario, history, configure);
    return *exits;
}

void testContactExitsFollowTheContacts() {
    for (const History history : {History::Natural, History::Shuffled, History::Churned}) {
        const std::vector<uint64_t> exits = floorExits(history, kQueriesOnly);
        CHECK_MSG((exits == std::vector<uint64_t>{4, 3, 2}), "exits came as " + listed(exits));
    }
}

// Ties and lists of the queries go by kind first and by id within a kind (the kinds in the order the solver gathers them: a box before a sphere, whatever their ids).
void testQueriesListKindByKind() {
    for (const History history : {History::Natural, History::Shuffled, History::Churned}) {
        Scenario scenario;
        scenario.name = "mixed kinds";
        scenario.ticks = 1;
        for (const bool boxKind : {false, true, false, true}) {   // ids 1 to 4: sphere, box, sphere, box, all with their top at y = 0.5
            scenario.world.add({place({0.0f, 0.0f, 0.0f}), boxKind ? boxed({2.0f, 1.0f, 2.0f}) : ball(0.5f)});
        }
        auto overlap = std::make_shared<std::vector<uint64_t>>();
        auto rayAll = std::make_shared<std::vector<uint64_t>>();
        auto nearest = std::make_shared<uint64_t>(0);
        scenario.drive = [overlap, rayAll, nearest](entt::registry& registry, uint64_t, std::string&) {
            const glm::vec3 origin(0.0f, 5.0f, 0.0f);
            const glm::vec3 down(0.0f, -1.0f, 0.0f);
            const PhysicsSystem::RayHit hit = PhysicsSystem::Raycast(registry, origin, down, 20.0f);
            if (hit.hit) *nearest = EntityIds::Of(registry, hit.entity);
            std::vector<PhysicsSystem::RayHit> all;
            PhysicsSystem::RaycastAll(registry, origin, down, 20.0f, QueryFilter{}, all);
            for (const PhysicsSystem::RayHit& one : all) rayAll->push_back(EntityIds::Of(registry, one.entity));
            std::vector<entt::entity> near;
            PhysicsSystem::OverlapSphere(registry, {0.0f, 0.0f, 0.0f}, 0.4f, near);
            for (const entt::entity entity : near) overlap->push_back(EntityIds::Of(registry, entity));
        };
        run(scenario, history, kQueriesOnly);
        const std::vector<uint64_t> expected{2, 4, 1, 3};
        CHECK_MSG(*overlap == expected, "OverlapSphere listed " + listed(*overlap));
        CHECK_MSG(*rayAll == expected, "RaycastAll listed " + listed(*rayAll));
        CHECK_MSG(*nearest == 2u, "a tie went to " + std::to_string(*nearest));
    }
}

// What ran, in the order it ran.
std::vector<uint64_t>& ranOrder() {
    static std::vector<uint64_t> ran;
    return ran;
}

void recordScript(SupersonicScriptContext* ctx) { ranOrder().push_back(ctx->entityId); }

std::vector<uint64_t> scriptsRanIn(History history, const Configure& configure) {
    ScriptRegistry::Get().Register("Hs18Record", recordScript, ScriptRegistry::Origin::Plugin);
    Scenario scenario;
    scenario.name = "script order";
    scenario.ticks = 1;
    for (int i = 0; i < kStatics; ++i) scenario.world.add({place({static_cast<float>(i), 0.0f, 0.0f}), [](entt::registry& registry, entt::entity entity) {
                                                               ScriptComponent script;
                                                               script.scriptName = "Hs18Record";
                                                               registry.emplace<ScriptComponent>(entity, script);
                                                           }});
    ranOrder().clear();
    run(scenario, history, configure);
    return ranOrder();
}

void testScriptsRunByStableId() {
    const Configure scripts = [](PhysicsSettings& settings) { settings.canonicalScriptOrder = true; };
    for (const History history : {History::Natural, History::Shuffled, History::Churned}) {
        const std::vector<uint64_t> ran = scriptsRanIn(history, scripts);
        CHECK_EQ(ran.size(), static_cast<std::size_t>(kStatics));
        CHECK_MSG(std::is_sorted(ran.begin(), ran.end()), "the scripts ran out of order");
    }
    // The control: the solver's switch alone leaves the scripts in pool order.
    const std::vector<uint64_t> off = scriptsRanIn(History::Natural, kQueriesOnly);
    CHECK(!std::is_sorted(off.begin(), off.end()));
}

// A full event list drops what its walk reaches last: ten flipbooks of five hundred events each.
std::vector<std::size_t> eventsKept(History history, const Configure& configure) {
    constexpr int kSprites = 10;
    constexpr int kEach = 500;
    Scenario scenario;
    scenario.name = "sprite cap";
    scenario.ticks = 1;
    for (int i = 0; i < kSprites; ++i) {
        SpriteAnimationComponent flipbook;
        flipbook.columns = 4;
        flipbook.frameCount = 4;
        flipbook.framesPerSecond = 60.0f;
        SpriteEventsComponent events;
        for (int e = 0; e < kEach; ++e) events.events.push_back({1, "step"});
        scenario.world.add({place({static_cast<float>(i), 0.0f, 0.0f}), with(flipbook), with(events)});
    }
    auto counts = std::make_shared<std::vector<std::size_t>>(kSprites, 0);
    scenario.drive = [counts](entt::registry& registry, uint64_t, std::string&) {
        const auto* events = registry.ctx().find<const AnimationEvents>();
        if (events == nullptr) return;
        for (const AnimationEvent& event : events->sprite) ++counts->at(static_cast<std::size_t>(EntityIds::Of(registry, event.entity) - 1));
    };
    run(scenario, history, configure);
    return *counts;
}

void testAFullSpriteEventListDropsByStableId() {
    const std::vector<std::size_t> expected = {500, 500, 500, 500, 500, 500, 500, 500, 96, 0};
    for (const History history : {History::Natural, History::Shuffled, History::Churned}) CHECK(eventsKept(history, kQueriesOnly) == expected);
    CHECK(eventsKept(History::Natural, {}) != expected);   // the control: the newest flipbooks are kept
}

// Two cameras of one priority are a tie of the walk, which the camera rig's and a script's "the primary camera" go through (FindPrimaryCamera). The camera of id 9 is made
// first or second; `made` is what each camera is given. The id of the camera found, and of the camera a rig with no camera of its own drives.
std::pair<uint64_t, uint64_t> primaryOf(bool canonical, bool nineFirst, const CameraComponent& made, const CameraComponent* onNine = nullptr) {
    entt::registry registry;
    EntityIds::Attach(registry);
    settingsOf(registry).canonicalOrder = canonical;
    const entt::entity five = registry.create();
    const entt::entity nine = registry.create();
    CHECK(EntityIds::AssignExact(registry, five, 5));
    CHECK(EntityIds::AssignExact(registry, nine, 9));
    const CameraComponent& other = onNine != nullptr ? *onNine : made;
    if (nineFirst) {
        registry.emplace<CameraComponent>(nine, other);
        registry.emplace<CameraComponent>(five, made);
    } else {
        registry.emplace<CameraComponent>(five, made);
        registry.emplace<CameraComponent>(nine, other);
    }
    const entt::entity rig = registry.create();
    registry.emplace<CameraRig3DComponent>(rig);
    return {EntityIds::Of(registry, FindPrimaryCamera(registry)), EntityIds::Of(registry, CameraRig3DSystem::CameraOf(registry, rig))};
}

void testThePrimaryCameraTieIsTheLowestId() {
    const auto camera = [](bool primary, CameraClearMode mode, int priority) {
        CameraComponent made;
        made.isPrimary = primary;
        made.clearMode = mode;
        made.priority = priority;
        return made;
    };
    // The four ties FindPrimaryCamera has: two primary cameras that clear, two primary ones that draw over, and with no primary one the first that clears, or the first at all.
    const std::pair<const char*, CameraComponent> ties[] = {
        {"primary", camera(true, CameraClearMode::Colour, 0)},
        {"primary overlays", camera(true, CameraClearMode::DepthOnly, 0)},
        {"clearing", camera(false, CameraClearMode::Colour, 0)},
        {"any", camera(false, CameraClearMode::DepthOnly, 0)},
    };
    for (const auto& [name, made] : ties) {
        for (const bool nineFirst : {false, true}) {
            const auto [found, rigged] = primaryOf(true, nineFirst, made);
            CHECK_MSG(found == 5u, std::string(name) + ": the tie went to " + std::to_string(found));
            CHECK_MSG(rigged == 5u, std::string(name) + ": the rig drives " + std::to_string(rigged));
        }
        // The control: with the switch off the walk is the view's, so the answer follows the order the two were made in.
        CHECK_MSG(primaryOf(false, false, made).first != primaryOf(false, true, made).first, std::string(name) + ": the control sees no order");
    }
    // Priority still decides before the id does.
    const CameraComponent first = camera(true, CameraClearMode::Colour, 0);
    const CameraComponent higher = camera(true, CameraClearMode::Colour, 3);
    for (const bool nineFirst : {false, true}) CHECK_EQ(primaryOf(true, nineFirst, first, &higher).first, 9u);
}

} // namespace

static void runTests() {
    const ::test::OwnTempFolder ownTemp("orderindependence");
    testTheScenariosDoWhatTheyAreFor();
    testNoSwitchIsTheEngineAsItWas();
    testAHistoryIsSeenWithoutTheSwitches();
    testEveryHistoryComputesTheSameTicksWithTheSwitches();
    testAGameplaySlotLoadComputesTheSameTicks();
    testACheckpointResumesTheSameTicks();
    testEachColliderKindIsGatheredByStableId();
    testEachQueryWalkIsByStableId();
    testJointsOfOneSolveOrderSolveByStableId();
    testTheWakingPassWalksByStableId();
    testContactExitsComeByStableId();
    testContactExitsFollowTheContacts();
    testQueriesListKindByKind();
    testARestoredTrackerReportsItsExitsById();
    testScriptsRunByStableId();
    testAFullSpriteEventListDropsByStableId();
    testThePrimaryCameraTieIsTheLowestId();
}

TEST_MAIN("test_orderindependence", 690)
