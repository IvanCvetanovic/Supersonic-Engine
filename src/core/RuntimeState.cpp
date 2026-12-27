#include "core/RuntimeState.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <map>
#include <set>
#include <unordered_map>
#include <unordered_set>

#include "core/AnimationGraphSystem.hpp"
#include "core/AudioLedger.hpp"
#include "core/Beam.hpp"
#include "core/Decals.hpp"
#include "core/CameraFollow.hpp"
#include "core/CameraRig3D.hpp"
#include "core/CameraRig3DSystem.hpp"
#include "core/ComponentCodec.hpp"
#include "core/Components.hpp"
#include "core/UINavigationNeighbours.hpp"
#include "core/EffectsWorld.hpp"
#include "core/WeaponEffects.hpp"
#include "core/EventQueue.hpp"
#include "core/JsonWriter.hpp"
#include "core/Light2D.hpp"
#include "core/Log.hpp"
#include "core/NineSliceSystem.hpp"
#include "core/PersistOnLoad.hpp"
#include "core/PhysicsSettings.hpp"
#include "core/CameraFeel.hpp"
#include "core/PlayerAim.hpp"
#include "core/ViewSway.hpp"
#include "core/ProjectileSystem.hpp"
#include "core/RagdollSystem.hpp"
#include "core/NavAgentSystem.hpp"
#include "core/VisionSystem.hpp"
#include "core/InverseKinematics.hpp"
#include "core/RootMotion.hpp"
#include "core/OrderSystem.hpp"
#include "core/SimAnimator.hpp"
#include "core/HitboxSystem.hpp"
#include "core/RandomService.hpp"
#include "core/SceneManager.hpp"
#include "core/SceneMembership.hpp"
#include "core/ScriptEngine.hpp"
#include "core/SimulationClock.hpp"
#include "core/SocketSystem.hpp"
#include "core/SplineComponents.hpp"
#include "core/SpriteEvents.hpp"
#include "core/StateHash.hpp"
#include "core/TimeControl.hpp"
#include "core/TransformMemo.hpp"
#include "core/TouchControls.hpp"
#include "core/TweenComponent.hpp"

namespace Supersonic::RuntimeState {

namespace {

// The most entities a block names: one more would not have a number in EnTT's 20-bit index.
constexpr std::size_t kMaxEntities = std::size_t{1} << 20;
constexpr std::uint64_t kMaxBuckets = std::uint64_t{1} << 24;

struct Contributor {
    std::string name;
    SaveContributor save;
    LoadContributor load;
};

std::vector<Contributor>& contributors() {
    static std::vector<Contributor> registered;
    return registered;
}

std::map<entt::id_type, std::string>& gameStorages() {
    static std::map<entt::id_type, std::string> registered;
    return registered;
}

const Contributor* findContributor(const std::string& name) {
    for (const Contributor& contributor : contributors()) {
        if (contributor.name == name) return &contributor;
    }
    return nullptr;
}

const StorageRule* findRule(entt::id_type id) {
    for (const StorageRule& rule : EngineStorages()) {
        if (rule.id == id) return &rule;
    }
    return nullptr;
}

std::uint32_t number(entt::entity entity) { return static_cast<std::uint32_t>(entt::to_integral(entity)); }

// ---- floats as their bit patterns ------------------------------------------------------------------------------------------------------

std::string hexOf(std::uint64_t value, int digits) {
    char text[24];
    std::snprintf(text, sizeof text, "%0*llx", digits, static_cast<unsigned long long>(value));
    return text;
}

bool parseHex(const std::string& text, std::size_t digits, std::uint64_t& out) {
    if (text.size() != digits) return false;
    out = 0;
    for (const char c : text) {
        int digit = -1;
        if (c >= '0' && c <= '9') digit = c - '0';
        else if (c >= 'a' && c <= 'f') digit = c - 'a' + 10;
        if (digit < 0) return false;
        out = (out << 4) | static_cast<std::uint64_t>(digit);
    }
    return true;
}

std::string bytesToHex(const std::string& bytes) {
    static constexpr char kDigits[] = "0123456789abcdef";
    std::string out;
    out.reserve(bytes.size() * 2);
    for (const char c : bytes) {
        const auto b = static_cast<unsigned char>(c);
        out += kDigits[b >> 4];
        out += kDigits[b & 0x0F];
    }
    return out;
}

bool hexToBytes(const std::string& text, std::string& out) {
    if (text.size() % 2 != 0) return false;
    out.clear();
    out.reserve(text.size() / 2);
    for (std::size_t i = 0; i < text.size(); i += 2) {
        std::uint64_t byte = 0;
        if (!parseHex(text.substr(i, 2), 2, byte)) return false;
        out += static_cast<char>(byte);
    }
    return true;
}

// ---- the writer of a block -------------------------------------------------------------------------------------------------------------

// A Json::Writer with the block's spellings, which remembers the first value that was not finite and where.
struct Out {
    Json::Writer w{false};
    std::string where;          // what is being written, for the refusal
    std::string bad;            // the first non-finite value's sentence

    Out& begin(const std::string& key) {
        w.Key(key).BeginArray();
        return *this;
    }
    void end() { w.EndArray(); }
    void open() { w.BeginArray(Json::Writer::Layout::Inline); }
    void close() { w.EndArray(); }
    void entity(entt::entity e) { w.Int(number(e)); }
    void boolean(bool value) { w.Bool(value); }
    void integer(long long value) { w.Int(value); }
    void u64(std::uint64_t value) { w.String(std::to_string(value)); }
    void text(const std::string& value) { w.String(value); }
    void note(bool finite) {
        if (!finite && bad.empty()) bad = where + " holds a value that is not a finite number";
    }
    void f(float value) {
        note(std::isfinite(value));
        std::uint32_t bits = 0;
        std::memcpy(&bits, &value, sizeof bits);
        w.String(hexOf(bits, 8));
    }
    void d(double value) {
        note(std::isfinite(value));
        std::uint64_t bits = 0;
        std::memcpy(&bits, &value, sizeof bits);
        w.String(hexOf(bits, 16));
    }
    void v2(const glm::vec2& v) { f(v.x); f(v.y); }
    void v3(const glm::vec3& v) { f(v.x); f(v.y); f(v.z); }
    void m4(const glm::mat4& m) {
        for (int column = 0; column < 4; ++column) {
            for (int row = 0; row < 4; ++row) f(m[column][row]);
        }
    }
};

// ---- the reader of a block -------------------------------------------------------------------------------------------------------------

// One record (an array), read field by field. The first thing wrong is remembered and every later read answers nothing.
struct In {
    const Json::Array* items{nullptr};
    std::size_t at{0};
    std::string& why;
    const char* what;

    bool fail(const std::string& reason) {
        if (why.empty()) why = std::string(what) + ": " + reason;
        return false;
    }
    bool ok() const { return why.empty(); }
    const Json::Value& next() {
        static const Json::Value kNone;
        if (!why.empty() || items == nullptr || at >= items->size()) {
            fail("a record is shorter than it must be");
            return kNone;
        }
        return (*items)[at++];
    }
    void done() {
        if (why.empty() && (items == nullptr || at != items->size())) fail("a record is longer than it must be");
    }
    // A whole number from 0 to `max`, exactly.
    std::uint64_t whole(std::uint64_t max) {
        const Json::Value& value = next();
        if (!why.empty()) return 0;
        const double n = value.IsNumber() ? value.AsNumber() : -1.0;
        if (!(n >= 0.0 && n <= static_cast<double>(max) && std::floor(n) == n)) {
            fail("a number out of range");
            return 0;
        }
        return static_cast<std::uint64_t>(n);
    }
    std::uint32_t u32() { return static_cast<std::uint32_t>(whole(0xFFFFFFFFu)); }
    int i32() {
        const Json::Value& value = next();
        if (!why.empty()) return 0;
        const double n = value.IsNumber() ? value.AsNumber() : 1e300;
        if (!(n >= -2147483648.0 && n <= 2147483647.0 && std::floor(n) == n)) {
            fail("a number out of range");
            return 0;
        }
        return static_cast<int>(n);
    }
    entt::entity entity() { return static_cast<entt::entity>(u32()); }
    bool boolean() {
        const Json::Value& value = next();
        if (why.empty() && !value.IsBool()) fail("a true or false was expected");
        return why.empty() && value.AsBool();
    }
    std::string text() {
        const Json::Value& value = next();
        if (why.empty() && !value.IsString()) fail("a string was expected");
        return why.empty() ? value.AsString() : std::string();
    }
    std::uint64_t u64() {
        const std::string digits = text();
        if (!why.empty()) return 0;
        if (digits.empty() || digits.size() > 20) return fail("a 64-bit number was expected"), 0;
        std::uint64_t value = 0;
        for (const char c : digits) {
            if (c < '0' || c > '9') return fail("a 64-bit number was expected"), 0;
            const std::uint64_t digit = static_cast<std::uint64_t>(c - '0');
            if (value > (std::numeric_limits<std::uint64_t>::max() - digit) / 10) return fail("a 64-bit number was expected"), 0;
            value = value * 10 + digit;
        }
        return value;
    }
    float f() {
        std::uint64_t bits = 0;
        if (!parseHex(text(), 8, bits)) return fail("eight hex digits of a float were expected"), 0.0f;
        const auto narrow = static_cast<std::uint32_t>(bits);
        float value = 0.0f;
        std::memcpy(&value, &narrow, sizeof value);
        if (!std::isfinite(value)) return fail("a value that is not a finite number"), 0.0f;
        return value;
    }
    double d() {
        std::uint64_t bits = 0;
        if (!parseHex(text(), 16, bits)) return fail("sixteen hex digits of a double were expected"), 0.0;
        double value = 0.0;
        std::memcpy(&value, &bits, sizeof value);
        if (!std::isfinite(value)) return fail("a value that is not a finite number"), 0.0;
        return value;
    }
    glm::vec2 v2() {
        const float x = f();
        const float y = f();
        return {x, y};
    }
    glm::mat4 m4() {
        glm::mat4 m(1.0f);
        for (int column = 0; column < 4; ++column) {
            for (int row = 0; row < 4; ++row) m[column][row] = f();
        }
        return m;
    }
    glm::vec3 v3() {
        const float x = f();
        const float y = f();
        const float z = f();
        return {x, y, z};
    }
    // A nested list.
    const Json::Array* list() {
        const Json::Value& value = next();
        if (why.empty() && !value.IsArray()) fail("a list was expected");
        return why.empty() ? &value.AsArray() : nullptr;
    }
};

// The array `key` of `object`, or null with `why` set.
const Json::Array* arrayOf(const Json::Value& object, const char* key, std::string& why) {
    if (!object[key].IsArray()) {
        if (why.empty()) why = std::string("the Runtime block has no ") + key + " list";
        return nullptr;
    }
    return &object[key].AsArray();
}

// Every record of the list `key`, each read by `read`, which is handed its cursor.
template <typename Read>
bool records(const Json::Value& block, const char* key, std::string& why, Read&& read) {
    const Json::Array* list = arrayOf(block, key, why);
    if (list == nullptr) return false;
    for (const Json::Value& item : *list) {
        if (!item.IsArray()) {
            why = std::string(key) + ": a record that is not a list";
            return false;
        }
        In in{&item.AsArray(), 0, why, key};
        read(in);
        in.done();
        if (!why.empty()) return false;
    }
    return true;
}

// ---- what a block holds ----------------------------------------------------------------------------------------------------------------

struct Body {
    bool sleeping{false};
    float timer{0.0f};
    glm::vec3 sleepPosition{0.0f};
    bool stirring{false};
};

struct Projectile {
    std::uint32_t ticksAlive{0};
    std::uint32_t pierced{0};
    std::uint32_t bounced{0};
    bool stopped{false};
    std::vector<ProjectileComponent::Passed> passed;
};

struct Recoil {
    float pitch{0.0f};
    float yaw{0.0f};
    float pitchVelocity{0.0f};
    float yawVelocity{0.0f};
    std::uint32_t shots{0};
    std::uint32_t quietTicks{0};
};

// A simulated animator (HP5): its tick count, and the clip and cross-fade state no scene file holds.
struct SimAnimator {
    SimAnimatorComponent clock;
    std::string activeClip;
    std::string blendFromClip;
    float blendFromTime{0.0f};
    float blendRemaining{0.0f};
    float blendTotal{0.0f};
    bool finished{false};
};

struct Platform {
    std::uint32_t segment{0};
    float along{0.0f};
    int pauseLeft{0};
};

struct Rig {
    bool initialised{false};
    bool zoomInitialised{false};
    bool hasLastTarget{false};
    glm::vec2 position{0.0f};
    glm::vec2 velocity{0.0f};
    glm::vec2 lookAheadValue{0.0f};
    glm::vec2 lastTarget{0.0f};
    float zoom{0.0f};
    float zoomVelocity{0.0f};
    float trauma{0.0f};
};

// A camera a 3D rig drives (HU18): its component, and the lens the camera itself had.
struct Lens {
    RiggedCameraComponent component;
    float fov{45.0f};
    float orthoHeight{10.0f};
};

struct Script {
    float elapsed{0.0f};
    float clockOrigin{0.0f};
    bool clockStarted{false};
    glm::vec3 baseline{0.0f};
    float baseIntensity{0.0f};
    bool baselineCaptured{false};
    std::vector<std::pair<std::string, float>> state;
};

struct Joint {
    bool broken{false};
    bool collideConnected{false};
};

// An order queue's running state (HS10).
struct Handed {
    bool issued{false};
    glm::vec3 target{0.0f};
};

template <typename T>
using Records = std::vector<std::pair<entt::entity, T>>;

} // namespace

// A root motion's running numbers (HP6).
struct RootMotionRun {
    float fall{0.0f};
    glm::vec3 givenVelocity{0.0f};
};

// What a partial or blending ragdoll (HP8) holds beyond a whole one.
struct RagdollMix {
    float blendSeconds{0.0f};
    float blendFor{0.0f};
    std::vector<RagdollLink> anchors;
    std::vector<RagdollBlendJoint> blendFrom;
};

struct Block {
    std::vector<entt::entity> packed;
    std::uint32_t alive{0};
    std::vector<entt::entity> order;   // the file's i-th entity
    std::vector<std::pair<std::string, std::vector<entt::entity>>> pools;

    Records<Body> bodies;
    Records<CharacterControllerComponent::State> controllers;
    Records<Platform> platforms;
    Records<Projectile> projectiles;
    Records<Recoil> recoils;
    Records<SimAnimator> simAnimators;
    Records<NavAgentComponent::State> agents;
    Records<std::vector<AnimationGraphLayerState>> animationGraphs;
    Records<Handed> orderQueues;
    Records<Rig> rigs;
    Records<CameraRigState> rigs3d;
    Records<Lens> riggedCameras;
    Records<Script> scripts;
    Records<Joint> joints;
    Records<InterpolatedTransformComponent> interpolated;
    Records<InterpolatedCameraComponent> cameras;
    Records<TweenComponent> tweens;
    Records<SceneId> members;
    Records<RootMotionRun> rootMotions;
    Records<RagdollStateComponent> ragdolls;
    Records<RagdollBoneComponent> ragdollBones;
    Records<RagdollMix> ragdollMixes;

    std::uint64_t tick{0};
    std::uint64_t heldTicks{0};
    float fixedDelta{1.0f / 60.0f};
    float alpha{0.0f};
    bool worldHeld{false};
    std::uint32_t holdTicks{0};
    std::vector<EventQueue::Event> events;
    bool sceneLoadedOwed{false};
    bool hasRandom{false};
    std::string random;
    bool hasVision{false};
    std::string vision;   // HS12: VisionState::ToBytes
    bool hasAudio{false};
    AudioHandle audioNext{1};
    std::vector<AudioLedger::Entry> audio;
    float groupTargets[AudioGroups::kSlots]{};
    float groupFades[AudioGroups::kSlots]{};
    std::vector<std::uint64_t> exceptions;
    bool hasScenes{false};
    LoadedScenes scenes;

    DriverState driver;
    std::vector<std::pair<std::string, std::string>> contributors;
};

void RegisterContributor(std::string name, SaveContributor save, LoadContributor load) {
    for (Contributor& existing : contributors()) {
        if (existing.name == name) {
            existing.save = std::move(save);
            existing.load = std::move(load);
            return;
        }
    }
    contributors().push_back({std::move(name), std::move(save), std::move(load)});
}

void ClearContributors() { contributors().clear(); }

void RegisterStorage(std::string name, entt::id_type type) { gameStorages()[type] = std::move(name); }

void ClearStorages() { gameStorages().clear(); }

// ---- the table -------------------------------------------------------------------------------------------------------------------------

#define SS_STORAGE(TYPE, NAME, CARRY, WHY) StorageRule{NAME, #TYPE, entt::type_hash<TYPE>::value(), CARRY, WHY}

const std::vector<StorageRule>& EngineStorages() {
    static const std::vector<StorageRule> rules = {
        SS_STORAGE(TagComponent, "Tag", Carry::Scene, ""),
        SS_STORAGE(InactiveComponent, "Inactive", Carry::Scene, ""),
        SS_STORAGE(PersistOnLoadComponent, "PersistOnLoad", Carry::Scene, ""),
        SS_STORAGE(GroupsComponent, "Groups", Carry::Scene, ""),
        SS_STORAGE(TransformComponent, "Transform", Carry::Scene, ""),
        SS_STORAGE(HierarchyComponent, "Hierarchy", Carry::Scene, ""),
        SS_STORAGE(IdComponent, "Id", Carry::Scene, ""),
        SS_STORAGE(MeshComponent, "Mesh", Carry::Scene, ""),
        SS_STORAGE(RenderableComponent, "Renderable", Carry::Scene, ""),
        SS_STORAGE(LodComponent, "Lod", Carry::Scene, ""),
        SS_STORAGE(LodStateComponent, "LodState", Carry::Presentation, "which level is drawn, chosen from the camera every frame"),
        SS_STORAGE(MaterialComponent, "Material", Carry::Scene, ""),
        SS_STORAGE(SurfaceOverridesComponent, "SurfaceOverrides", Carry::Scene, ""),
        SS_STORAGE(LightComponent, "Light", Carry::Scene, ""),
        SS_STORAGE(Light2DComponent, "Light2D", Carry::Scene, ""),
        SS_STORAGE(CameraComponent, "Camera", Carry::Scene, ""),
        SS_STORAGE(ReflectionProbeComponent, "ReflectionProbe", Carry::Scene, ""),
        SS_STORAGE(RigidBodyComponent, "RigidBody", Carry::Scene, ""),
        SS_STORAGE(CharacterControllerComponent, "CharacterController", Carry::Scene, ""),
        SS_STORAGE(PhysicsMaterialComponent, "PhysicsMaterial", Carry::Scene, ""),
        SS_STORAGE(BoxColliderComponent, "BoxCollider", Carry::Scene, ""),
        SS_STORAGE(SphereColliderComponent, "SphereCollider", Carry::Scene, ""),
        SS_STORAGE(CapsuleColliderComponent, "CapsuleCollider", Carry::Scene, ""),
        SS_STORAGE(ConvexHullColliderComponent, "ConvexHullCollider", Carry::Scene, ""),
        SS_STORAGE(HeightfieldColliderComponent, "HeightfieldCollider", Carry::Scene, ""),
        SS_STORAGE(MeshColliderComponent, "MeshCollider", Carry::Scene, ""),
        SS_STORAGE(JointComponent, "Joint", Carry::Scene, ""),
        SS_STORAGE(TilemapComponent, "Tilemap", Carry::Scene, ""),
        SS_STORAGE(TilemapColliderComponent, "TilemapCollider", Carry::Scene, ""),
        SS_STORAGE(OneWayPlatformComponent, "OneWayPlatform", Carry::Scene, ""),
        SS_STORAGE(MovingPlatformComponent, "MovingPlatform", Carry::Scene, ""),
        SS_STORAGE(ProjectileComponent, "Projectile", Carry::Scene, ""),
        SS_STORAGE(PlayerAimComponent, "PlayerAim", Carry::Scene, ""),
        SS_STORAGE(RecoilComponent, "Recoil", Carry::Scene, ""),
        SS_STORAGE(CameraFeelComponent, "CameraFeel", Carry::Scene, ""),
        SS_STORAGE(ViewSwayComponent, "ViewSway", Carry::Scene, ""),
        SS_STORAGE(HitboxSetComponent, "HitboxSet", Carry::Scene, ""),
        SS_STORAGE(SpriteAnimationComponent, "SpriteAnimation", Carry::Scene, ""),
        SS_STORAGE(SpriteEventsComponent, "SpriteEvents", Carry::Scene, ""),
        SS_STORAGE(NineSliceComponent, "NineSlice", Carry::Scene, ""),
        SS_STORAGE(AnimatorComponent, "Animator", Carry::Scene, ""),
        SS_STORAGE(AnimationGraphComponent, "AnimationGraph", Carry::Scene, ""),
        SS_STORAGE(SimAnimatorComponent, "SimAnimator", Carry::Block, ""),
        SS_STORAGE(NavAgentComponent, "NavAgent", Carry::Scene, ""),
        SS_STORAGE(OwnerComponent, "Owner", Carry::Scene, ""),
        SS_STORAGE(OrderQueueComponent, "OrderQueue", Carry::Scene, ""),
        SS_STORAGE(VisionComponent, "Vision", Carry::Scene, ""),
        SS_STORAGE(VisionBlockerComponent, "VisionBlocker", Carry::Scene, ""),
        SS_STORAGE(BoneAttachComponent, "BoneAttach", Carry::Scene, ""),
        SS_STORAGE(UINavigationNeighboursComponent, "UINavigationNeighbours", Carry::Scene, ""),
        SS_STORAGE(CameraFollowComponent, "CameraFollow", Carry::Scene, ""),
        SS_STORAGE(ParallaxComponent, "Parallax", Carry::Scene, ""),
        SS_STORAGE(ScriptComponent, "Script", Carry::Scene, ""),
        SS_STORAGE(ParticleEmitterComponent, "ParticleEmitter", Carry::Scene, ""),
        SS_STORAGE(AudioSourceComponent, "AudioSource", Carry::Scene, ""),
        SS_STORAGE(AudioListenerComponent, "AudioListener", Carry::Scene, ""),
        SS_STORAGE(UIShapeComponent, "UIShape", Carry::Scene, ""),
        SS_STORAGE(UIStackComponent, "UIStack", Carry::Scene, ""),
        SS_STORAGE(UIOrderComponent, "UIOrder", Carry::Scene, ""),
        SS_STORAGE(UITextComponent, "UIText", Carry::Scene, ""),
        SS_STORAGE(UIImageComponent, "UIImage", Carry::Scene, ""),
        SS_STORAGE(UIPanelComponent, "UIPanel", Carry::Scene, ""),
        SS_STORAGE(UIButtonComponent, "UIButton", Carry::Scene, ""),
        SS_STORAGE(UITextFieldComponent, "UITextField", Carry::Scene, ""),
        SS_STORAGE(UIToggleComponent, "UIToggle", Carry::Scene, ""),
        SS_STORAGE(UISliderComponent, "UISlider", Carry::Scene, ""),
        SS_STORAGE(UIVirtualStickComponent, "UIVirtualStick", Carry::Scene, ""),
        SS_STORAGE(UITouchButtonComponent, "UITouchButton", Carry::Scene, ""),
        SS_STORAGE(InterpolatedTransformComponent, "InterpolatedTransform", Carry::Block, ""),
        SS_STORAGE(InterpolatedCameraComponent, "InterpolatedCamera", Carry::Block, ""),
        SS_STORAGE(TweenComponent, "Tween", Carry::Block, ""),
        SS_STORAGE(SceneMember, "SceneMember", Carry::Block, ""),
        SS_STORAGE(WorldTransformComponent, "WorldTransform", Carry::Derived, "resolved from the transforms every frame"),
        SS_STORAGE(TransformMemoComponent, "TransformMemo", Carry::Derived, "a memo of that resolve, bit-identical with or without it"),
        SS_STORAGE(SkinnedMeshComponent, "SkinnedMesh", Carry::Presentation, "the pose a skinned mesh is drawn in, made on the frame clock"),
        SS_STORAGE(Light2DShadowsComponent, "Light2DShadows", Carry::Presentation, "a game sets it every frame and nothing saves it"),
        SS_STORAGE(JointOverrideComponent, "JointOverride", Carry::Presentation, "a layer writes it every frame and only the pose pass reads it"),
        SS_STORAGE(HighlightComponent, "Highlight", Carry::Presentation, "how a selected or hovered unit is drawn, set from the frame by the game"),
        SS_STORAGE(FogOwnerComponent, "FogOwner", Carry::Presentation, "whose unit an effect is, for the fog of war; no tick reads it and a restore loses it"),
        SS_STORAGE(SplineComponent, "Spline", Carry::Scene, ""),
        SS_STORAGE(PathFollowerComponent, "PathFollower", Carry::Scene, ""),
        SS_STORAGE(CameraRig3DComponent, "CameraRig3D", Carry::Scene, ""),
        SS_STORAGE(RiggedCameraComponent, "RiggedCamera", Carry::Block, ""),
        SS_STORAGE(RootMotionComponent, "RootMotion", Carry::Scene, ""),
        SS_STORAGE(IKComponent, "IK", Carry::Scene, ""),
        SS_STORAGE(FootIKComponent, "FootIK", Carry::Scene, ""),
        SS_STORAGE(BeamComponent, "Beam", Carry::Scene, ""),
        SS_STORAGE(LightPulseComponent, "LightPulse", Carry::Scene, ""),
        SS_STORAGE(WeaponFeedbackComponent, "WeaponFeedback", Carry::Scene, ""),
        SS_STORAGE(DecalComponent, "Decal", Carry::Scene, ""),
        SS_STORAGE(CompoundColliderComponent, "CompoundCollider", Carry::Scene, ""),
        SS_STORAGE(RagdollComponent, "Ragdoll", Carry::Scene, ""),
        SS_STORAGE(RagdollStateComponent, "RagdollState", Carry::Block, ""),
        SS_STORAGE(RagdollBoneComponent, "RagdollBone", Carry::Block, ""),
    };
    return rules;
}

#undef SS_STORAGE

// ---- write -------------------------------------------------------------------------------------------------------------------------------

namespace {

bool refused(const entt::registry& registry, std::string& why) {
    if (EventQueue::InTick(registry)) {
        why = "a Runtime checkpoint is taken between ticks, and this was called inside one (a script or a layer's OnFixedUpdate: ask for the save and write it from OnUpdate)";
        return true;
    }
    if (const auto* commands = registry.ctx().find<const ScriptEngine::PendingCommands>(); commands != nullptr && !commands->Empty()) {
        why = "script commands (spawns, destroys or moves) are waiting to be applied, so the world is between two states";
        return true;
    }
    if (SceneManager* const* manager = registry.ctx().find<SceneManager*>(); manager != nullptr && *manager != nullptr && (*manager)->HasPending()) {
        why = "a scene load or operation is waiting to be applied, so the world that would be saved is about to be left";
        return true;
    }
    const auto* hooks = registry.ctx().find<const DriverHooks>();
    if (hooks == nullptr || !hooks->capture) {
        why = "this registry has no simulation driver, which holds part of what a Runtime checkpoint carries (SupersonicApp and SimulationHost have one)";
        return true;
    }
    if (hooks->restoring && hooks->restoring()) {
        why = "a restored checkpoint is still being applied: save again after the next frame";
        return true;
    }
    for (const std::string& name : StateHash::ContributorNames()) {
        if (name == "SupersonicExtended") continue;   // the engine's own, and what it reads is carried
        if (findContributor(name) == nullptr) {
            why = "the state hash has a contributor \"" + name + "\" and no runtime one of that name, so a restore could not bring back what it hashes (RuntimeState::RegisterContributor)";
            return true;
        }
    }
    return false;
}

// The simulation values that travel in the snapshot's text, which writes a non-finite one as 0 or as the largest float: a checkpoint that did would not be the world.
bool finiteWorld(const entt::registry& registry, std::string& why) {
    const auto bad = [&](entt::entity entity, const char* what) {
        why = std::string(what) + " of entity " + std::to_string(number(entity)) + " holds a value that is not a finite number";
        return false;
    };
    const auto finite = [](const glm::vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); };
    for (auto [entity, transform] : registry.view<const TransformComponent>().each()) {
        if (!finite(transform.position) || !finite(transform.rotation) || !finite(transform.scale)) return bad(entity, "the transform");
    }
    for (auto [entity, body] : registry.view<const RigidBodyComponent>().each()) {
        if (!finite(body.velocity) || !finite(body.angularVelocity) || !std::isfinite(body.mass) || !std::isfinite(body.gravityScale)) return bad(entity, "the rigid body");
    }
    for (auto [entity, aim] : registry.view<const PlayerAimComponent>().each()) {
        if (!std::isfinite(aim.yaw) || !std::isfinite(aim.pitch)) return bad(entity, "the aim");
    }
    for (auto [entity, recoil] : registry.view<const RecoilComponent>().each()) {
        if (!std::isfinite(recoil.pitch) || !std::isfinite(recoil.yaw) || !std::isfinite(recoil.pitchVelocity) || !std::isfinite(recoil.yawVelocity)) return bad(entity, "the recoil");
    }
    for (auto [entity, rig] : registry.view<const CameraRig3DComponent>().each()) {
        const CameraRigState& s = rig.state;
        const auto pose = [&](const CameraRigPose& p) {
            return finite(p.position) && std::isfinite(p.yaw) && std::isfinite(p.pitch) && std::isfinite(p.fov) && std::isfinite(p.orthoHeight);
        };
        if (!pose(s.blendFrom) || !pose(s.pose) || !finite(s.pivot) || !finite(s.pivotVelocity) || !std::isfinite(s.yaw) || !std::isfinite(s.pitch) || !std::isfinite(s.distance) ||
            !std::isfinite(s.boom) || !std::isfinite(s.railDistance) || !std::isfinite(s.trauma) || !std::isfinite(s.blendTurn)) {
            return bad(entity, "the camera rig");
        }
    }
    for (auto [entity, camera] : registry.view<const RiggedCameraComponent>().each()) {
        if (!std::isfinite(camera.fov) || !std::isfinite(camera.orthoHeight) || !std::isfinite(camera.drivenFov) || !std::isfinite(camera.drivenOrthoHeight)) {
            return bad(entity, "the rigged camera");
        }
        if (const auto* component = registry.try_get<CameraComponent>(entity); component != nullptr && (!std::isfinite(component->fov) || !std::isfinite(component->orthoHeight))) {
            return bad(entity, "the rigged camera");
        }
    }
    for (auto [entity, script] : registry.view<const ScriptComponent>().each()) {
        for (const auto& [name, value] : script.parameters) {
            if (!std::isfinite(value)) return bad(entity, "a script parameter");
        }
    }
    return true;
}

// The lists the snapshot writes whole and the reader cuts short: a checkpoint of one would not come back as the world it was taken from.
bool readerKeepsWorld(const entt::registry& registry, std::string& why) {
    for (auto [entity, spline] : registry.view<const SplineComponent>().each()) {
        if (spline.points.size() > kMaxSplinePoints) {
            why = "the spline of entity " + std::to_string(number(entity)) + " has " + std::to_string(spline.points.size()) + " points and a restore keeps the first " + std::to_string(kMaxSplinePoints);
            return false;
        }
    }
    for (auto [entity, follower] : registry.view<const PathFollowerComponent>().each()) {
        if (follower.route.size() > kMaxSplinePoints) {
            why = "the route of entity " + std::to_string(number(entity)) + " has " + std::to_string(follower.route.size()) + " points and a restore keeps the first " +
                  std::to_string(kMaxSplinePoints);
            return false;
        }
    }
    for (auto [entity, platform] : registry.view<const MovingPlatformComponent>().each()) {
        if (platform.waypoints.size() > ComponentCodec::kMaxPlatformWaypoints) {
            why = "the moving platform of entity " + std::to_string(number(entity)) + " has " + std::to_string(platform.waypoints.size()) + " waypoints and a restore keeps the first " +
                  std::to_string(ComponentCodec::kMaxPlatformWaypoints);
            return false;
        }
    }
    return true;
}

bool writePools(entt::registry& registry, Out& out, std::string& why) {
    std::map<std::string, std::vector<entt::entity>> pools;
    for (auto&& [id, storage] : registry.storage()) {
        if (storage.type() == entt::type_id<entt::entity>() || storage.empty()) continue;
        std::string name;
        if (const StorageRule* rule = findRule(id)) {
            if (rule->carry == Carry::Derived || rule->carry == Carry::Presentation) continue;
            name = rule->name;
        } else if (const auto game = gameStorages().find(id); game != gameStorages().end()) {
            name = game->second;
        } else {
            why = "the component storage " + std::string(storage.type().name()) +
                  " has entries and nothing says what a checkpoint does with it: register its order with RuntimeState::RegisterStorage (its values travel through ComponentCodec::RegisterComponent or a contributor)";
            return false;
        }
        if (storage.policy() == entt::deletion_policy::in_place) {
            why = "the component storage " + name + " is pointer-stable (in_place_delete), whose order a restore cannot put back";
            return false;
        }
        if (!pools.emplace(name, std::vector<entt::entity>(storage.begin(), storage.end())).second) {
            why = "two component storages are registered under the name " + name;
            return false;
        }
    }
    out.w.Key("Pools").BeginArray();
    for (const auto& [name, order] : pools) {
        out.w.BeginArray();
        out.text(name);
        out.open();
        for (const entt::entity e : order) out.entity(e);
        out.close();
        out.w.EndArray();
    }
    out.w.EndArray();
    return true;
}

void writeComponents(const entt::registry& registry, Out& out) {
    out.begin("Bodies");
    for (auto [e, body] : registry.view<const RigidBodyComponent>().each()) {
        out.where = "a rigid body";
        out.open();
        out.entity(e);
        out.boolean(body.isSleeping);
        out.f(body.sleepTimer);
        out.v3(body.sleepPosition);
        out.boolean(body.stirringAtStepStart);
        out.close();
    }
    out.end();

    out.begin("Controllers");
    for (auto [e, controller] : registry.view<const CharacterControllerComponent>().each()) {
        const CharacterControllerComponent::State& s = controller.state;
        out.where = "a character controller";
        out.open();
        out.entity(e);
        out.boolean(s.grounded);
        out.boolean(s.onWall);
        out.boolean(s.onCeiling);
        out.v3(s.floorNormal);
        out.v3(s.wallNormal);
        out.v3(s.floorVelocity);
        out.entity(s.floorEntity);
        out.v3(s.floorLocalPoint);
        out.v3(s.floorPosition);
        out.v3(s.floorRotation);
        out.v3(s.floorScale);
        out.v3(s.lastPosition);
        out.integer(s.ticksSinceGrounded);
        out.close();
    }
    out.end();

    out.begin("Platforms");
    for (auto [e, platform] : registry.view<const MovingPlatformComponent>().each()) {
        out.where = "a moving platform";
        out.open();
        out.entity(e);
        out.integer(platform.segment);
        out.f(platform.along);
        out.integer(platform.pauseLeft);
        out.close();
    }
    out.end();

    // Written only when there is a projectile (HP1), so that a checkpoint of a world with none is byte for byte what it was before there were any. Read as optional for the same reason.
    if (const auto view = registry.view<const ProjectileComponent>(); view.size() != 0) {
        out.begin("Projectiles");
        for (auto [e, projectile] : view.each()) {
            out.where = "a projectile";
            out.open();
            out.entity(e);
            out.integer(projectile.ticksAlive);
            out.integer(projectile.pierced);
            out.integer(projectile.bounced);
            out.boolean(projectile.stopped);
            out.integer(static_cast<long long>(projectile.passed.size()));
            for (const ProjectileComponent::Passed& past : projectile.passed) {
                out.entity(past.entity);
                out.integer(past.part);
            }
            out.close();
        }
        out.end();
    }

    // Written only when there is a recoil (HP10), for the reason a projectile's list is: every other checkpoint keeps its bytes.
    if (const auto view = registry.view<const RecoilComponent>(); view.size() != 0) {
        out.begin("Recoils");
        for (auto [e, recoil] : view.each()) {
            out.where = "a recoil";
            out.open();
            out.entity(e);
            out.f(recoil.pitch);
            out.f(recoil.yaw);
            out.f(recoil.pitchVelocity);
            out.f(recoil.yawVelocity);
            out.integer(recoil.shots);
            out.integer(recoil.quietTicks);
            out.close();
        }
        out.end();
    }

    // Written only when there is a root motion (HP6): the fall's speed, which a scene file does not hold.
    if (const auto view = registry.view<const RootMotionComponent>(); view.size() != 0) {
        out.begin("RootMotions");
        for (auto [e, motion] : view.each()) {
            out.where = "a root motion";
            out.open();
            out.entity(e);
            out.f(motion.verticalSpeed);
            out.v3(motion.givenVelocity);
            out.close();
        }
        out.end();
    }

    // Written only when there is a ragdoll (HP8): the character's running state, and whose each body is.
    if (const auto view = registry.view<const RagdollStateComponent>(); view.size() != 0) {
        out.begin("Ragdolls");
        for (auto [e, state] : view.each()) {
            out.where = "a ragdoll";
            out.open();
            out.entity(e);
            out.u64(state.serial);
            out.boolean(state.frozen);
            out.boolean(state.resting);
            out.boolean(state.wasPlaying);
            out.f(state.asleepFor);
            out.f(state.stillFor);
            out.integer(static_cast<long long>(state.stillAt.size()));
            for (const glm::vec3& at : state.stillAt) out.v3(at);
            out.integer(static_cast<long long>(state.links.size()));
            for (const RagdollLink& link : state.links) {
                out.integer(link.joint);
                out.entity(link.body);
                out.m4(link.bind);
            }
            out.integer(static_cast<long long>(state.rest.size()));
            for (const glm::mat4& m : state.rest) out.m4(m);
            out.integer(static_cast<long long>(state.frozenPose.size()));
            for (const glm::mat4& m : state.frozenPose) out.m4(m);
            out.close();
        }
        out.end();
    }
    // Written only when a ragdoll is partial or blending, so that a checkpoint of whole ones is the text it was.
    {
        const auto view = registry.view<const RagdollStateComponent>();
        const auto mixed = [](const RagdollStateComponent& state) { return !state.anchors.empty() || state.blendSeconds > 0.0f; };
        if (std::any_of(view.begin(), view.end(), [&](entt::entity e) { return mixed(view.get<const RagdollStateComponent>(e)); })) {
            out.begin("RagdollMixes");
            for (auto [e, state] : view.each()) {
                if (!mixed(state)) continue;
                out.where = "a ragdoll";
                out.open();
                out.entity(e);
                out.f(state.blendSeconds);
                out.f(state.blendFor);
                out.integer(static_cast<long long>(state.anchors.size()));
                for (const RagdollLink& link : state.anchors) {
                    out.integer(link.joint);
                    out.entity(link.body);
                    out.m4(link.bind);
                }
                out.integer(static_cast<long long>(state.blendFrom.size()));
                for (const RagdollBlendJoint& held : state.blendFrom) {
                    out.integer(held.joint);
                    out.m4(held.local);
                }
                out.close();
            }
            out.end();
        }
    }

    if (const auto view = registry.view<const RagdollBoneComponent>(); view.size() != 0) {
        out.begin("RagdollBones");
        for (auto [e, bone] : view.each()) {
            out.where = "a ragdoll body";
            out.open();
            out.entity(e);
            out.entity(bone.owner);
            out.integer(bone.joint);
            out.close();
        }
        out.end();
    }

    // Written only when there is a simulated animator (HP5), as the projectiles are, and read as optional.
    if (const auto view = registry.view<const SimAnimatorComponent>(); view.size() != 0) {
        out.begin("SimAnimators");
        for (auto [e, clock] : view.each()) {
            static const AnimatorComponent kNone;
            const AnimatorComponent* found = registry.try_get<AnimatorComponent>(e);
            const AnimatorComponent& animator = found != nullptr ? *found : kNone;
            out.where = "a simulated animator";
            out.open();
            out.entity(e);
            out.text(animator.activeClip);
            out.text(animator.blendFromClip);
            out.f(animator.blendFromTime);
            out.f(animator.blendRemaining);
            out.f(animator.blendTotal);
            out.boolean(animator.finished);
            out.u64(clock.ticks);
            out.f(clock.anchorTime);
            out.f(clock.anchorFromTime);
            out.f(clock.anchorRemaining);
            out.f(clock.anchorSpeed);
            out.f(clock.anchorDelta);
            out.boolean(clock.anchorLoop);
            out.f(clock.lastTime);
            out.f(clock.lastFromTime);
            out.f(clock.lastRemaining);
            out.close();
        }
        out.end();
    }

    // Written only when there is a movement agent (HS5), as the projectiles are, and read as optional.
    if (const auto view = registry.view<const NavAgentComponent>(); view.size() != 0) {
        out.begin("NavAgents");
        for (auto [e, agent] : view.each()) {
            const NavAgentComponent::State& s = agent.state;
            out.where = "a movement agent";
            out.open();
            out.entity(e);
            out.f(s.velocity.x);
            out.f(s.velocity.y);
            out.f(s.heading.x);
            out.f(s.heading.y);
            out.integer(static_cast<long long>(s.goal));
            out.integer(static_cast<long long>(s.status));
            out.v3(s.target);
            out.integer(s.cursor);
            out.integer(s.windowTicks);
            out.f(s.windowStart.x);
            out.f(s.windowStart.y);
            out.f(s.windowRemaining);
            out.integer(s.repaths);
            out.integer(static_cast<long long>(s.path.size()));
            for (const glm::vec3& point : s.path) out.v3(point);
            out.close();
        }
        out.end();
    }

    // What an order queue last handed to its unit's agent (HS10): the orders themselves are scene data. Written only when there is a queue, and read as optional.
    if (const auto view = registry.view<const OrderQueueComponent>(); view.size() != 0) {
        out.begin("OrderQueues");
        for (auto [e, queue] : view.each()) {
            out.where = "an order queue";
            out.open();
            out.entity(e);
            out.boolean(queue.issued);
            out.v3(queue.issuedTarget);
            out.close();
        }
        out.end();
    }

    out.begin("Rigs");
    for (auto [e, rig] : registry.view<const CameraFollowComponent>().each()) {
        out.where = "a camera follow";
        out.open();
        out.entity(e);
        out.boolean(rig.initialised);
        out.boolean(rig.zoomInitialised);
        out.boolean(rig.hasLastTarget);
        out.v2(rig.position);
        out.v2(rig.velocity);
        out.v2(rig.lookAheadValue);
        out.v2(rig.lastTarget);
        out.f(rig.zoom);
        out.f(rig.zoomVelocity);
        out.f(rig.trauma);
        out.close();
    }
    out.end();

    // Written only when there is a 3D camera rig (HU18), as the projectiles are, so that a checkpoint of a world with none is byte for byte what it was before there were any.
    if (const auto view = registry.view<const CameraRig3DComponent>(); view.size() != 0) {
        out.begin("Rigs3D");
        for (auto [e, rig] : view.each()) {
            const CameraRigState& s = rig.state;
            out.where = "a camera rig";
            out.open();
            out.entity(e);
            out.boolean(s.live);
            out.boolean(s.initialised);
            out.boolean(s.anglesSet);
            out.integer(s.blendTick);
            out.integer(s.blendTicks);
            for (const CameraRigPose* pose : {&s.blendFrom, &s.pose}) {
                out.v3(pose->position);
                out.f(pose->yaw);
                out.f(pose->pitch);
                out.f(pose->fov);
                out.f(pose->orthoHeight);
            }
            out.v3(s.pivot);
            out.v3(s.pivotVelocity);
            out.f(s.yaw);
            out.f(s.pitch);
            out.f(s.distance);
            out.f(s.boom);
            out.f(s.railDistance);
            out.f(s.trauma);
            out.f(s.blendTurn);
            out.close();
        }
        out.end();
    }
    if (const auto view = registry.view<const RiggedCameraComponent>(); view.size() != 0) {
        out.begin("RiggedCameras");
        for (auto [e, camera] : view.each()) {
            out.where = "a rigged camera";
            out.open();
            out.entity(e);
            out.f(camera.fov);
            out.f(camera.orthoHeight);
            out.boolean(camera.aimAngles);
            out.f(camera.drivenFov);
            out.f(camera.drivenOrthoHeight);
            out.boolean(camera.cutNext);
            // What the camera itself has now: the scene text writes the authored lens (ComponentCodec), and a released rig no longer writes the driven one.
            const auto* component = registry.try_get<CameraComponent>(e);
            out.f(component != nullptr ? component->fov : camera.fov);
            out.f(component != nullptr ? component->orthoHeight : camera.orthoHeight);
            out.close();
        }
        out.end();
    }

    out.begin("Scripts");
    for (auto [e, script] : registry.view<const ScriptComponent>().each()) {
        out.where = "a script";
        out.w.BeginArray();
        out.entity(e);
        out.f(script.elapsed);
        out.f(script.clockOrigin);
        out.boolean(script.clockStarted);
        out.v3(script.baseline);
        out.f(script.baseIntensity);
        out.boolean(script.baselineCaptured);
        out.w.BeginArray();
        for (const auto& [name, value] : script.state) {
            out.open();
            out.text(name);
            out.f(value);
            out.close();
        }
        out.w.EndArray();
        out.w.EndArray();
    }
    out.end();

    // HP13: where the layers of the graphs on the tick are (the graph and its parameters are the scene codec's).
    {
        std::vector<entt::entity> driven;
        for (auto [e, graph, animator] : registry.view<const AnimationGraphComponent, const AnimatorComponent>().each()) {
            if (animator.simulated && !graph.layers.empty()) driven.push_back(e);
        }
        if (!driven.empty()) {
            out.begin("AnimationGraphs");
            for (const entt::entity e : driven) {
                out.where = "an animation graph";
                out.w.BeginArray();
                out.entity(e);
                out.w.BeginArray();
                for (const AnimationGraphLayerState& layer : registry.get<AnimationGraphComponent>(e).layers) {
                    out.open();
                    out.text(layer.state);
                    out.text(layer.from);
                    out.d(layer.phase);
                    out.d(layer.fromPhase);
                    out.d(layer.elapsed);
                    out.d(layer.duration);
                    out.d(layer.entered);
                    out.close();
                }
                out.w.EndArray();
                out.w.EndArray();
            }
            out.end();
        }
    }

    out.begin("Joints");
    for (auto [e, joint] : registry.view<const JointComponent>().each()) {
        out.open();
        out.entity(e);
        out.boolean(joint.broken);
        out.boolean(joint.collideConnected);
        out.close();
    }
    out.end();

    out.begin("Interpolated");
    for (auto [e, i] : registry.view<const InterpolatedTransformComponent>().each()) {
        out.where = "an interpolated transform";
        out.open();
        out.entity(e);
        out.boolean(i.automatic);
        out.boolean(i.captured);
        out.boolean(i.snapPending);
        out.boolean(i.drawn);
        out.f(i.teleportDistance);
        out.v3(i.previousPosition);
        out.v3(i.previousRotation);
        out.v3(i.previousScale);
        out.v3(i.currentPosition);
        out.v3(i.currentRotation);
        out.v3(i.currentScale);
        out.v3(i.drawnPosition);
        out.v3(i.drawnRotation);
        out.v3(i.drawnScale);
        out.close();
    }
    out.end();

    out.begin("Cameras");
    for (auto [e, c] : registry.view<const InterpolatedCameraComponent>().each()) {
        out.where = "an interpolated camera";
        out.open();
        out.entity(e);
        out.boolean(c.captured);
        out.boolean(c.snapPending);
        out.f(c.teleportDistance);
        for (const InterpolatedCameraComponent::Pose* pose : {&c.previous, &c.current}) {
            out.v3(pose->position);
            out.f(pose->yaw);
            out.f(pose->pitch);
            out.f(pose->fov);
            out.f(pose->orthoHeight);
        }
        out.close();
    }
    out.end();

    out.begin("Tweens");
    for (auto [e, tweens] : registry.view<const TweenComponent>().each()) {
        out.where = "a tween";
        out.w.BeginArray();
        out.entity(e);
        out.integer(tweens.nextId);
        out.w.BeginArray();
        for (const Tween& t : tweens.tweens) {
            out.open();
            out.integer(t.id);
            out.integer(static_cast<long long>(t.target));
            out.integer(t.easing);
            out.integer(static_cast<long long>(t.loop));
            for (int k = 0; k < 4; ++k) out.f(t.from[k]);
            for (int k = 0; k < 4; ++k) out.f(t.to[k]);
            out.f(t.duration);
            out.f(t.elapsed);
            out.boolean(t.finished);
            out.text(t.name);
            out.close();
        }
        out.w.EndArray();
        out.w.EndArray();
    }
    out.end();

    out.begin("Members");
    for (auto [e, member] : registry.view<const SceneMember>().each()) {
        out.open();
        out.entity(e);
        out.integer(member.id);
        out.close();
    }
    out.end();
}

void writeEntry(Out& out, const AudioLedger::Entry& a) {
    out.open();
    out.integer(a.handle);
    out.u64(a.frames);
    out.integer(a.sampleRate);
    out.boolean(a.loop);
    out.d(a.loopStart);
    out.d(a.loopEnd);
    out.f(a.pitch);
    out.boolean(a.paused);
    out.d(a.elapsed);
    out.d(a.delayLeft);
    out.f(a.volume);
    out.boolean(a.fadeActive);
    out.f(a.fadeFrom);
    out.f(a.fadeTo);
    out.d(a.fadeLength);
    out.d(a.fadePos);
    out.boolean(a.stopping);
    out.d(a.stopLength);
    out.d(a.stopPos);
    out.boolean(a.stopNow);
    out.integer(a.group);
    out.boolean(a.positional);
    out.v3(a.position);
    out.boolean(a.finished);
    out.close();
}

void writeWorld(entt::registry& registry, Out& out) {
    out.w.Key("World").BeginObject();
    const entt::registry& world = registry;

    const SimulationClock* clock = world.ctx().find<const SimulationClock>();
    const SimulationClock fresh;
    if (clock == nullptr) clock = &fresh;
    out.where = "the simulation clock";
    out.w.Key("Tick");
    out.u64(clock->tick);
    out.w.Key("HeldTicks");
    out.u64(clock->heldTicks);
    out.w.Key("FixedDelta");
    out.f(clock->fixedDelta);
    out.w.Key("Alpha");
    out.f(clock->alpha);

    const TimeControl* dial = TimeControl::Find(world);
    out.w.Key("WorldHeld").Bool(dial != nullptr && dial->worldHeld);
    out.w.Key("HoldTicks").Int(dial != nullptr ? dial->holdTicksRemaining : 0);

    out.where = "a pending event";
    out.w.Key("Events").BeginArray();
    for (const EventQueue::Event& event : EventQueue::Pending(world)) {
        out.open();
        out.integer(event.kind);
        out.integer(event.name);
        out.u64(event.source);
        out.u64(event.target);
        // An event's numbers are the game's and may be anything: their bits travel, and are not asked to be finite.
        for (const float value : event.value) {
            std::uint32_t bits = 0;
            std::memcpy(&bits, &value, sizeof bits);
            out.text(hexOf(bits, 8));
        }
        out.close();
    }
    out.w.EndArray();
    out.w.Key("SceneLoadedOwed").Bool(EventQueue::SceneLoadedOwed(world));

    const RandomService* random = RandomService::Find(world);
    out.w.Key("Random");
    if (random != nullptr) out.text(bytesToHex(random->ToBytes()));
    else out.w.Null();

    // Who sees what (HS12): written only while a game has a vision store, so a block of a world without one reads as before.
    if (const VisionState* vision = VisionSystem::Find(world); vision != nullptr) {
        out.w.Key("Vision");
        out.text(bytesToHex(vision->ToBytes()));
    }

    const AudioLedger* ledger = world.ctx().find<const AudioLedger>();
    out.w.Key("Audio");
    if (ledger != nullptr && (ledger->Active() || ledger->EntryCount() > 0)) {
        AudioLedger& entries = registry.ctx().get<AudioLedger>();   // Entries() is the mutable door; nothing is changed
        out.where = "the audio ledger";
        out.w.BeginObject();
        out.w.Key("Next").Int(ledger->NextHandle());
        out.w.Key("Groups").BeginArray();
        for (std::uint8_t g = 0; g < AudioGroups::kSlots; ++g) {
            out.open();
            out.f(ledger->GroupTarget(g));
            out.f(ledger->GroupFade(g));
            out.close();
        }
        out.w.EndArray();
        out.w.Key("Entries").BeginArray();
        for (const AudioLedger::Entry& entry : entries.Entries()) writeEntry(out, entry);
        out.w.EndArray();
        out.w.EndObject();
    } else {
        out.w.Null();
    }

    out.w.Key("CollisionExceptions").BeginArray();
    if (const auto* exceptions = world.ctx().find<const CollisionExceptions>()) {
        for (const std::uint64_t pair : exceptions->pairs) out.u64(pair);
    }
    out.w.EndArray();

    const LoadedScenes* scenes = SceneMembership::Find(world);
    out.w.Key("Scenes");
    if (scenes != nullptr && (!scenes->scenes.empty() || scenes->operations != 0)) {
        out.w.BeginObject();
        out.w.Key("Loaded").BeginArray();
        for (const AdditiveScene& scene : scenes->scenes) {
            out.open();
            out.integer(scene.id);
            out.text(scene.path);
            out.integer(scene.entities);
            out.close();
        }
        out.w.EndArray();
        out.w.Key("Last").BeginArray(Json::Writer::Layout::Inline);
        out.integer(static_cast<long long>(scenes->last.kind));
        out.integer(scenes->last.id);
        out.text(scenes->last.path);
        out.integer(scenes->last.entities);
        out.w.EndArray();
        out.w.Key("Operations");
        out.u64(scenes->operations);
        out.w.EndObject();
    } else {
        out.w.Null();
    }
    out.w.EndObject();
}

void writeDriver(const DriverState& driver, Out& out) {
    out.where = "the driver's state";
    out.w.Key("Driver").BeginObject();
    out.w.Key("Accumulator");
    out.f(driver.accumulator);
    out.w.Key("Contacts").BeginArray();
    for (const ContactTracker::SavedState::Entry& entry : driver.contacts.events) {
        out.w.BeginArray();
        out.entity(entry.self);
        out.w.BeginArray();
        for (const ContactTracker::Event& event : entry.events) {
            out.open();
            out.entity(event.other);
            out.v3(event.normal);
            out.boolean(event.isTrigger);
            out.integer(static_cast<long long>(event.phase));
            out.v3(event.point);
            out.f(event.impulse);
            out.f(event.approachSpeed);
            // Only when there is one (HP14), so a world with no surface writes the block it always wrote; the parts (HP12) only for a compound, after the surface.
            const bool parts = event.part != kNoPart || event.selfPart != kNoPart;
            if (event.surface != kDefaultSurface || parts) out.integer(static_cast<long long>(event.surface));
            if (parts) {
                out.integer(static_cast<long long>(event.part));
                out.integer(static_cast<long long>(event.selfPart));
            }
            out.close();
        }
        out.w.EndArray();
        out.w.EndArray();
    }
    out.w.EndArray();
    out.w.Key("Previous").BeginArray(Json::Writer::Layout::Inline);
    for (const std::uint64_t pair : driver.contacts.previous) out.u64(pair);
    out.w.EndArray();
    out.w.Key("PreviousTriggers").BeginArray(Json::Writer::Layout::Inline);
    for (const std::uint64_t pair : driver.contacts.previousTriggers) out.u64(pair);
    out.w.EndArray();
    out.w.Key("Pending").BeginArray();
    for (const ContactTracker::SavedState::Pending& pending : driver.contacts.pending) {
        out.open();
        out.u64(pending.pair);
        out.f(pending.speed);
        out.integer(pending.silentTicks);
        out.close();
    }
    out.w.EndArray();
    out.w.Key("PreviousBuckets");
    out.u64(driver.contacts.previousBuckets);
    out.w.Key("CurrentBuckets");
    out.u64(driver.contacts.currentBuckets);
    out.w.EndObject();
}

} // namespace

std::string Capture(entt::registry& registry, std::string& why) {
    why.clear();
    if (refused(registry, why) || !finiteWorld(registry, why) || !readerKeepsWorld(registry, why)) return {};

    Out out;
    out.w.BeginObject();
    out.w.Key("RuntimeVersion").Int(kRuntimeVersion);

    // The entity storage whole: its packed array (every index ever made, the live ones first) and how many are live, so the next entity created is the one the saved run's would be.
    auto& entities = registry.storage<entt::entity>();
    out.w.Key("Packed").BeginArray(Json::Writer::Layout::Inline);
    for (std::size_t i = 0; i < entities.size(); ++i) out.entity(entities.data()[i]);
    out.w.EndArray();
    out.w.Key("Alive").Int(static_cast<long long>(entities.free_list()));

    if (!writePools(registry, out, why)) return {};
    writeComponents(registry, out);
    writeWorld(registry, out);
    writeDriver(registry.ctx().get<DriverHooks>().capture(), out);

    out.w.Key("Contributors").BeginObject();
    std::vector<const Contributor*> sorted;
    for (const Contributor& contributor : contributors()) sorted.push_back(&contributor);
    std::sort(sorted.begin(), sorted.end(), [](const Contributor* a, const Contributor* b) { return a->name < b->name; });
    for (const Contributor* contributor : sorted) {
        out.w.Key(contributor->name);
        out.text(bytesToHex(contributor->save(registry)));
    }
    out.w.EndObject();
    out.w.EndObject();

    if (!out.bad.empty()) {
        why = out.bad;
        return {};
    }
    std::string text = out.w.Take();
    if (text.empty()) why = "the block could not be written: " + out.w.Error();
    return text;
}

// ---- read --------------------------------------------------------------------------------------------------------------------------------

namespace {

bool parseEntities(const Json::Value& block, const Json::Value& snapshot, Block& out, std::unordered_set<entt::entity>& alive, std::string& why) {
    const Json::Array* packed = arrayOf(block, "Packed", why);
    if (packed == nullptr) return false;
    if (packed->size() > kMaxEntities) return why = "it names more entities than a registry can number", false;
    std::vector<bool> used(packed->size(), false);
    for (const Json::Value& value : *packed) {
        const double n = value.IsNumber() ? value.AsNumber() : -1.0;
        if (!(n >= 0.0 && n <= 4294967295.0 && std::floor(n) == n)) return why = "an entity handle that is not one", false;
        const auto e = static_cast<entt::entity>(static_cast<std::uint32_t>(n));
        const auto index = static_cast<std::size_t>(entt::to_entity(e));
        if (index >= used.size() || used[index] || e == entt::tombstone || e == entt::null) return why = "the entity handles are not one of each index", false;
        used[index] = true;
        out.packed.push_back(e);
    }
    const double live = block["Alive"].IsNumber() ? block["Alive"].AsNumber() : -1.0;
    if (!(live >= 0.0 && live <= static_cast<double>(out.packed.size()) && std::floor(live) == live)) return why = "it says an impossible number of live entities", false;
    out.alive = static_cast<std::uint32_t>(live);
    for (std::size_t i = 0; i < out.alive; ++i) alive.insert(out.packed[i]);

    std::size_t objects = 0;
    for (const Json::Value& node : snapshot["Entities"].AsArray()) objects += node.IsObject() ? 1 : 0;
    if (objects != out.alive) return why = "it names " + std::to_string(out.alive) + " live entities and its scene holds " + std::to_string(objects), false;
    // The scene is written from the live entities in the storage's own order (SceneSerializer), which is the handle of each of the file's.
    out.order.assign(out.packed.begin(), out.packed.begin() + out.alive);
    return true;
}

bool parsePools(const Json::Value& block, const std::unordered_set<entt::entity>& alive, Block& out, std::string& why) {
    std::set<std::string> names;
    return records(block, "Pools", why, [&](In& in) {
        const std::string name = in.text();
        const Json::Array* order = in.list();
        if (order == nullptr) return;
        if (name.empty() || !names.insert(name).second) {
            in.fail("a pool named twice or not at all");
            return;
        }
        std::vector<entt::entity> entities;
        std::unordered_set<entt::entity> seen;
        In items{order, 0, in.why, "a pool"};
        while (items.ok() && items.at < order->size()) {
            const entt::entity e = items.entity();
            if (!items.ok()) break;
            if (alive.count(e) == 0 || !seen.insert(e).second) {
                items.fail("an entity that is not live, or is there twice");
                break;
            }
            entities.push_back(e);
        }
        out.pools.emplace_back(name, std::move(entities));
    });
}

bool parseComponents(const Json::Value& block, const std::unordered_set<entt::entity>& alive, Block& out, std::string& why) {
    // Every record's first field is a live entity, and no list names one twice.
    const auto owner = [&](In& in, std::unordered_set<entt::entity>& seen) {
        const entt::entity e = in.entity();
        if (in.ok() && (alive.count(e) == 0 || !seen.insert(e).second)) in.fail("an entity that is not live, or is there twice");
        return e;
    };
    const auto each = [&](const char* key, auto&& read) {
        std::unordered_set<entt::entity> seen;
        return records(block, key, why, [&](In& in) {
            const entt::entity e = owner(in, seen);
            if (in.ok()) read(in, e);
        });
    };

    return each("Bodies",
                [&](In& in, entt::entity e) {
                    Body b;
                    b.sleeping = in.boolean();
                    b.timer = in.f();
                    b.sleepPosition = in.v3();
                    b.stirring = in.boolean();
                    out.bodies.emplace_back(e, b);
                }) &&
           each("Controllers",
                [&](In& in, entt::entity e) {
                    CharacterControllerComponent::State s;
                    s.grounded = in.boolean();
                    s.onWall = in.boolean();
                    s.onCeiling = in.boolean();
                    s.floorNormal = in.v3();
                    s.wallNormal = in.v3();
                    s.floorVelocity = in.v3();
                    s.floorEntity = in.entity();
                    s.floorLocalPoint = in.v3();
                    s.floorPosition = in.v3();
                    s.floorRotation = in.v3();
                    s.floorScale = in.v3();
                    s.lastPosition = in.v3();
                    s.ticksSinceGrounded = in.u32();
                    out.controllers.emplace_back(e, s);
                }) &&
           each("Platforms",
                [&](In& in, entt::entity e) {
                    Platform p;
                    p.segment = in.u32();
                    p.along = in.f();
                    p.pauseLeft = in.i32();
                    out.platforms.emplace_back(e, p);
                }) &&
           (!block.Has("Projectiles") ||
            each("Projectiles",
                 [&](In& in, entt::entity e) {
                     Projectile p;
                     p.ticksAlive = in.u32();
                     p.pierced = in.u32();
                     p.bounced = in.u32();
                     p.stopped = in.boolean();
                     const std::uint32_t passed = in.u32();
                     for (std::uint32_t i = 0; i < passed && in.ok(); ++i) {
                         ProjectileComponent::Passed past;
                         past.entity = in.entity();
                         past.part = in.u32();
                         p.passed.push_back(past);
                     }
                     out.projectiles.emplace_back(e, std::move(p));
                 })) &&
           (!block.Has("Recoils") ||
            each("Recoils",
                 [&](In& in, entt::entity e) {
                     Recoil r;
                     r.pitch = in.f();
                     r.yaw = in.f();
                     r.pitchVelocity = in.f();
                     r.yawVelocity = in.f();
                     r.shots = in.u32();
                     r.quietTicks = in.u32();
                     out.recoils.emplace_back(e, r);
                 })) &&
           (!block.Has("Ragdolls") ||
            each("Ragdolls",
                 [&](In& in, entt::entity e) {
                     RagdollStateComponent s;
                     s.serial = in.u64();
                     s.frozen = in.boolean();
                     s.resting = in.boolean();
                     s.wasPlaying = in.boolean();
                     s.asleepFor = in.f();
                     s.stillFor = in.f();
                     const std::uint32_t still = in.u32();
                     for (std::uint32_t i = 0; i < still && in.ok(); ++i) s.stillAt.push_back(in.v3());
                     const std::uint32_t links = in.u32();
                     for (std::uint32_t i = 0; i < links && in.ok(); ++i) {
                         RagdollLink link;
                         link.joint = in.u32();
                         link.body = in.entity();
                         link.bind = in.m4();
                         s.links.push_back(link);
                     }
                     const std::uint32_t rest = in.u32();
                     for (std::uint32_t i = 0; i < rest && in.ok(); ++i) s.rest.push_back(in.m4());
                     const std::uint32_t frozen = in.u32();
                     for (std::uint32_t i = 0; i < frozen && in.ok(); ++i) s.frozenPose.push_back(in.m4());
                     out.ragdolls.emplace_back(e, std::move(s));
                 })) &&
           (!block.Has("RagdollBones") ||
            each("RagdollBones",
                 [&](In& in, entt::entity e) {
                     RagdollBoneComponent bone;
                     bone.owner = in.entity();
                     bone.joint = in.u32();
                     out.ragdollBones.emplace_back(e, bone);
                 })) &&
           (!block.Has("RagdollMixes") ||
            each("RagdollMixes",
                 [&](In& in, entt::entity e) {
                     RagdollMix mix;
                     mix.blendSeconds = in.f();
                     mix.blendFor = in.f();
                     const std::uint32_t anchors = in.u32();
                     for (std::uint32_t i = 0; i < anchors && in.ok(); ++i) {
                         RagdollLink link;
                         link.joint = in.u32();
                         link.body = in.entity();
                         link.bind = in.m4();
                         mix.anchors.push_back(link);
                     }
                     const std::uint32_t blendJoints = in.u32();
                     for (std::uint32_t i = 0; i < blendJoints && in.ok(); ++i) {
                         RagdollBlendJoint held;
                         held.joint = in.u32();
                         held.local = in.m4();
                         mix.blendFrom.push_back(held);
                     }
                     out.ragdollMixes.emplace_back(e, std::move(mix));
                 })) &&
           (!block.Has("RootMotions") || each("RootMotions",
                                              [&](In& in, entt::entity e) {
                                                  RootMotionRun run;
                                                  run.fall = in.f();
                                                  run.givenVelocity = in.v3();
                                                  out.rootMotions.emplace_back(e, run);
                                              })) &&
           (!block.Has("SimAnimators") ||
            each("SimAnimators",
                 [&](In& in, entt::entity e) {
                     SimAnimator s;
                     s.activeClip = in.text();
                     s.blendFromClip = in.text();
                     s.blendFromTime = in.f();
                     s.blendRemaining = in.f();
                     s.blendTotal = in.f();
                     s.finished = in.boolean();
                     s.clock.ticks = in.u64();
                     s.clock.anchorTime = in.f();
                     s.clock.anchorFromTime = in.f();
                     s.clock.anchorRemaining = in.f();
                     s.clock.anchorSpeed = in.f();
                     s.clock.anchorDelta = in.f();
                     s.clock.anchorLoop = in.boolean();
                     s.clock.lastTime = in.f();
                     s.clock.lastFromTime = in.f();
                     s.clock.lastRemaining = in.f();
                     out.simAnimators.emplace_back(e, std::move(s));
                 })) &&
           (!block.Has("NavAgents") ||
            each("NavAgents",
                 [&](In& in, entt::entity e) {
                     NavAgentComponent::State s;
                     s.velocity = in.v2();
                     s.heading = in.v2();
                     s.goal = static_cast<NavAgentComponent::Goal>(in.whole(static_cast<std::uint64_t>(NavAgentComponent::Goal::Flow)));
                     s.status = static_cast<NavAgentComponent::Status>(in.whole(static_cast<std::uint64_t>(NavAgentComponent::Status::Stuck)));
                     s.target = in.v3();
                     s.cursor = in.u32();
                     s.windowTicks = in.u32();
                     s.windowStart = in.v2();
                     s.windowRemaining = in.f();
                     s.repaths = in.u32();
                     const std::uint32_t points = in.u32();
                     for (std::uint32_t i = 0; i < points && in.ok(); ++i) s.path.push_back(in.v3());
                     out.agents.emplace_back(e, std::move(s));
                 })) &&
           (!block.Has("OrderQueues") ||
            each("OrderQueues",
                 [&](In& in, entt::entity e) {
                     Handed h;
                     h.issued = in.boolean();
                     h.target = in.v3();
                     out.orderQueues.emplace_back(e, h);
                 })) &&
           each("Rigs",
                [&](In& in, entt::entity e) {
                    Rig r;
                    r.initialised = in.boolean();
                    r.zoomInitialised = in.boolean();
                    r.hasLastTarget = in.boolean();
                    r.position = in.v2();
                    r.velocity = in.v2();
                    r.lookAheadValue = in.v2();
                    r.lastTarget = in.v2();
                    r.zoom = in.f();
                    r.zoomVelocity = in.f();
                    r.trauma = in.f();
                    out.rigs.emplace_back(e, r);
                }) &&
           (!block.Has("Rigs3D") ||
            each("Rigs3D",
                 [&](In& in, entt::entity e) {
                     CameraRigState s;
                     s.live = in.boolean();
                     s.initialised = in.boolean();
                     s.anglesSet = in.boolean();
                     s.blendTick = in.u32();
                     s.blendTicks = in.u32();
                     for (CameraRigPose* pose : {&s.blendFrom, &s.pose}) {
                         pose->position = in.v3();
                         pose->yaw = in.f();
                         pose->pitch = in.f();
                         pose->fov = in.f();
                         pose->orthoHeight = in.f();
                     }
                     s.pivot = in.v3();
                     s.pivotVelocity = in.v3();
                     s.yaw = in.f();
                     s.pitch = in.f();
                     s.distance = in.f();
                     s.boom = in.f();
                     s.railDistance = in.f();
                     s.trauma = in.f();
                     s.blendTurn = in.f();
                     out.rigs3d.emplace_back(e, s);
                 })) &&
           (!block.Has("RiggedCameras") ||
            each("RiggedCameras",
                 [&](In& in, entt::entity e) {
                     Lens lens;
                     lens.component.fov = in.f();
                     lens.component.orthoHeight = in.f();
                     lens.component.aimAngles = in.boolean();
                     lens.component.drivenFov = in.f();
                     lens.component.drivenOrthoHeight = in.f();
                     lens.component.cutNext = in.boolean();
                     lens.fov = in.f();
                     lens.orthoHeight = in.f();
                     out.riggedCameras.emplace_back(e, lens);
                 })) &&
           each("Scripts",
                [&](In& in, entt::entity e) {
                    Script s;
                    s.elapsed = in.f();
                    s.clockOrigin = in.f();
                    s.clockStarted = in.boolean();
                    s.baseline = in.v3();
                    s.baseIntensity = in.f();
                    s.baselineCaptured = in.boolean();
                    if (const Json::Array* state = in.list()) {
                        for (const Json::Value& item : *state) {
                            In pair{item.IsArray() ? &item.AsArray() : nullptr, 0, in.why, "a script's state"};
                            const std::string name = pair.text();
                            const float value = pair.f();
                            pair.done();
                            s.state.emplace_back(name, value);
                        }
                    }
                    out.scripts.emplace_back(e, std::move(s));
                }) &&
           (!block.Has("AnimationGraphs") ||
            each("AnimationGraphs",
                 [&](In& in, entt::entity e) {
                     std::vector<AnimationGraphLayerState> layers;
                     if (const Json::Array* list = in.list()) {
                         for (const Json::Value& item : *list) {
                             In fields{item.IsArray() ? &item.AsArray() : nullptr, 0, in.why, "a layer of an animation graph"};
                             AnimationGraphLayerState layer;
                             layer.state = fields.text();
                             layer.from = fields.text();
                             layer.phase = fields.d();
                             layer.fromPhase = fields.d();
                             layer.elapsed = fields.d();
                             layer.duration = fields.d();
                             layer.entered = fields.d();
                             fields.done();
                             layers.push_back(std::move(layer));
                         }
                     }
                     out.animationGraphs.emplace_back(e, std::move(layers));
                 })) &&
           each("Joints",
                [&](In& in, entt::entity e) {
                    Joint j;
                    j.broken = in.boolean();
                    j.collideConnected = in.boolean();
                    out.joints.emplace_back(e, j);
                }) &&
           each("Interpolated",
                [&](In& in, entt::entity e) {
                    InterpolatedTransformComponent i;
                    i.automatic = in.boolean();
                    i.captured = in.boolean();
                    i.snapPending = in.boolean();
                    i.drawn = in.boolean();
                    i.teleportDistance = in.f();
                    i.previousPosition = in.v3();
                    i.previousRotation = in.v3();
                    i.previousScale = in.v3();
                    i.currentPosition = in.v3();
                    i.currentRotation = in.v3();
                    i.currentScale = in.v3();
                    i.drawnPosition = in.v3();
                    i.drawnRotation = in.v3();
                    i.drawnScale = in.v3();
                    out.interpolated.emplace_back(e, i);
                }) &&
           each("Cameras",
                [&](In& in, entt::entity e) {
                    InterpolatedCameraComponent c;
                    c.captured = in.boolean();
                    c.snapPending = in.boolean();
                    c.teleportDistance = in.f();
                    for (InterpolatedCameraComponent::Pose* pose : {&c.previous, &c.current}) {
                        pose->position = in.v3();
                        pose->yaw = in.f();
                        pose->pitch = in.f();
                        pose->fov = in.f();
                        pose->orthoHeight = in.f();
                    }
                    out.cameras.emplace_back(e, c);
                }) &&
           each("Tweens",
                [&](In& in, entt::entity e) {
                    TweenComponent tweens;
                    tweens.nextId = in.u32();
                    if (const Json::Array* list = in.list()) {
                        if (list->size() > kMaxTweensPerEntity) in.fail("more tweens on one entity than there can be");
                        for (const Json::Value& item : *list) {
                            if (!in.ok()) break;
                            In r{item.IsArray() ? &item.AsArray() : nullptr, 0, in.why, "a tween"};
                            Tween t;
                            t.id = r.u32();
                            t.target = static_cast<TweenTarget>(r.whole(kTweenTargetCount - 1));
                            t.easing = r.u32();
                            t.loop = static_cast<TweenLoop>(r.whole(kTweenLoopCount - 1));
                            for (float& value : t.from) value = r.f();
                            for (float& value : t.to) value = r.f();
                            t.duration = r.f();
                            t.elapsed = r.f();
                            t.finished = r.boolean();
                            t.name = r.text();
                            r.done();
                            tweens.tweens.push_back(std::move(t));
                        }
                    }
                    out.tweens.emplace_back(e, std::move(tweens));
                }) &&
           each("Members", [&](In& in, entt::entity e) { out.members.emplace_back(e, in.u32()); });
}

// The members of an object, read by the same cursor: a one-field record over each.
struct Field {
    Json::Array one;
    std::string& why;
    const char* what;
    In in;
    Field(const Json::Value& object, const char* key, std::string& why_)
        : one{object[key]}, why(why_), what(key), in{&one, 0, why_, key} {}
};

bool parseWorld(const Json::Value& world, Block& out, std::string& why) {
    if (!world.IsObject()) return why = "it has no World object", false;
    out.tick = Field(world, "Tick", why).in.u64();
    out.heldTicks = Field(world, "HeldTicks", why).in.u64();
    out.fixedDelta = Field(world, "FixedDelta", why).in.f();
    out.alpha = Field(world, "Alpha", why).in.f();
    out.worldHeld = Field(world, "WorldHeld", why).in.boolean();
    out.holdTicks = Field(world, "HoldTicks", why).in.u32();
    out.sceneLoadedOwed = Field(world, "SceneLoadedOwed", why).in.boolean();
    if (!why.empty()) return false;
    if (!(out.fixedDelta > 0.0f)) return why = "its tick step is not above 0", false;

    if (!records(world, "Events", why, [&](In& in) {
            EventQueue::Event event;
            event.kind = in.u32();
            event.name = in.u32();
            event.source = in.u64();
            event.target = in.u64();
            for (float& value : event.value) {
                std::uint64_t bits = 0;
                if (!parseHex(in.text(), 8, bits)) {
                    in.fail("eight hex digits of a float were expected");
                    return;
                }
                const auto narrow = static_cast<std::uint32_t>(bits);
                std::memcpy(&value, &narrow, sizeof value);
            }
            out.events.push_back(event);
        })) {
        return false;
    }
    if (out.events.size() > EventQueue::kMaxPerTick) return why = "more pending events than a tick can hold", false;

    if (world["Random"].GetType() != Json::Type::Null) {
        RandomService probe;
        if (!world["Random"].IsString() || !hexToBytes(world["Random"].AsString(), out.random) || !probe.FromBytes(out.random)) return why = "its random streams do not read", false;
        out.hasRandom = true;
    }

    if (world["Vision"].GetType() != Json::Type::Null) {
        VisionState probe;
        if (!world["Vision"].IsString() || !hexToBytes(world["Vision"].AsString(), out.vision) || !probe.FromBytes(out.vision)) return why = "its vision store does not read", false;
        out.hasVision = true;
    }

    const Json::Value& audio = world["Audio"];
    if (audio.GetType() != Json::Type::Null) {
        if (!audio.IsObject()) return why = "its Audio is not an object", false;
        out.hasAudio = true;
        out.audioNext = Field(audio, "Next", why).in.u32();
        std::size_t group = 0;
        if (!records(audio, "Groups", why, [&](In& in) {
                if (group >= AudioGroups::kSlots) {
                    in.fail("more audio groups than there are");
                    return;
                }
                out.groupTargets[group] = in.f();
                out.groupFades[group] = in.f();
                ++group;
            })) {
            return false;
        }
        if (group != AudioGroups::kSlots) return why = "fewer audio groups than there are", false;
        if (!records(audio, "Entries", why, [&](In& in) {
                AudioLedger::Entry a;
                a.handle = in.u32();
                a.frames = in.u64();
                a.sampleRate = in.u32();
                a.loop = in.boolean();
                a.loopStart = in.d();
                a.loopEnd = in.d();
                a.pitch = in.f();
                a.paused = in.boolean();
                a.elapsed = in.d();
                a.delayLeft = in.d();
                a.volume = in.f();
                a.fadeActive = in.boolean();
                a.fadeFrom = in.f();
                a.fadeTo = in.f();
                a.fadeLength = in.d();
                a.fadePos = in.d();
                a.stopping = in.boolean();
                a.stopLength = in.d();
                a.stopPos = in.d();
                a.stopNow = in.boolean();
                a.group = static_cast<std::uint8_t>(in.whole(AudioGroups::kSlots - 1));
                a.positional = in.boolean();
                a.position = in.v3();
                a.finished = in.boolean();
                if (in.ok() && (a.handle == 0 || a.handle >= out.audioNext || (!out.audio.empty() && a.handle <= out.audio.back().handle))) in.fail("its sound handles are not in order");
                out.audio.push_back(a);
            })) {
            return false;
        }
        if (out.audio.size() > AudioLedger::kMaxEntries) return why = "more sounds than a ledger holds", false;
    }

    const Json::Array* exceptions = arrayOf(world, "CollisionExceptions", why);
    if (exceptions == nullptr) return false;
    In pairs{exceptions, 0, why, "CollisionExceptions"};
    while (pairs.ok() && pairs.at < exceptions->size()) out.exceptions.push_back(pairs.u64());

    const Json::Value& scenes = world["Scenes"];
    if (scenes.GetType() != Json::Type::Null) {
        if (!scenes.IsObject()) return why = "its Scenes is not an object", false;
        out.hasScenes = true;
        if (!records(scenes, "Loaded", why, [&](In& in) {
                AdditiveScene scene;
                scene.id = in.u32();
                scene.path = in.text();
                scene.entities = in.u32();
                out.scenes.scenes.push_back(std::move(scene));
            })) {
            return false;
        }
        Field last(scenes, "Last", why);
        if (const Json::Array* fields = last.in.list()) {
            In in{fields, 0, why, "Scenes.Last"};
            out.scenes.last.kind = static_cast<SceneOperation::Kind>(in.whole(static_cast<std::uint64_t>(SceneOperation::Kind::Unload)));
            out.scenes.last.id = in.u32();
            out.scenes.last.path = in.text();
            out.scenes.last.entities = in.u32();
            in.done();
        }
        out.scenes.operations = Field(scenes, "Operations", why).in.u64();
    }
    return why.empty();
}

bool parseDriver(const Json::Value& driver, Block& out, std::string& why) {
    if (!driver.IsObject()) return why = "it has no Driver object", false;
    out.driver.accumulator = Field(driver, "Accumulator", why).in.f();
    ContactTracker::SavedState& contacts = out.driver.contacts;
    contacts.previousBuckets = Field(driver, "PreviousBuckets", why).in.u64();
    contacts.currentBuckets = Field(driver, "CurrentBuckets", why).in.u64();
    if (!why.empty()) return false;
    if (contacts.previousBuckets > kMaxBuckets || contacts.currentBuckets > kMaxBuckets) return why = "its contact sets are larger than any could be", false;

    if (!records(driver, "Contacts", why, [&](In& in) {
            ContactTracker::SavedState::Entry entry;
            entry.self = in.entity();
            if (const Json::Array* list = in.list()) {
                for (const Json::Value& item : *list) {
                    In r{item.IsArray() ? &item.AsArray() : nullptr, 0, in.why, "a contact"};
                    ContactTracker::Event event;
                    event.other = r.entity();
                    event.normal = r.v3();
                    event.isTrigger = r.boolean();
                    event.phase = static_cast<ContactTracker::Phase>(r.whole(2));
                    event.point = r.v3();
                    event.impulse = r.f();
                    event.approachSpeed = r.f();
                    if (r.ok() && r.items != nullptr && r.at < r.items->size()) event.surface = static_cast<SurfaceId>(r.whole(std::numeric_limits<SurfaceId>::max()));
                    if (r.ok() && r.items != nullptr && r.at < r.items->size()) {
                        event.part = r.u32();
                        event.selfPart = r.u32();
                    }
                    r.done();
                    entry.events.push_back(event);
                }
            }
            contacts.events.push_back(std::move(entry));
        })) {
        return false;
    }
    for (const auto& [key, list] : {std::pair<const char*, std::vector<std::uint64_t>*>{"Previous", &contacts.previous},
                                    std::pair<const char*, std::vector<std::uint64_t>*>{"PreviousTriggers", &contacts.previousTriggers}}) {
        const Json::Array* pairs = arrayOf(driver, key, why);
        if (pairs == nullptr) return false;
        In in{pairs, 0, why, key};
        std::unordered_set<std::uint64_t> seen;
        while (in.ok() && in.at < pairs->size()) {
            const std::uint64_t pair = in.u64();
            if (in.ok() && !seen.insert(pair).second) in.fail("a pair twice");
            list->push_back(pair);
        }
    }
    records(driver, "Pending", why, [&](In& in) {
        ContactTracker::SavedState::Pending pending;
        pending.pair = in.u64();
        pending.speed = in.f();
        pending.silentTicks = in.i32();
        contacts.pending.push_back(pending);
    });
    return why.empty();
}

} // namespace

std::shared_ptr<const Block> Parse(const Json::Value& block, const Json::Value& snapshot, std::string& why) {
    why.clear();
    if (!block.IsObject()) {
        why = "its Runtime block is not an object";
        return nullptr;
    }
    const double version = block["RuntimeVersion"].IsNumber() ? block["RuntimeVersion"].AsNumber() : 0.0;
    if (version > static_cast<double>(kRuntimeVersion)) {
        why = "its Runtime block was written by a newer build (version " + std::to_string(static_cast<long long>(std::min(version, 1e15))) + "; this build reads " +
              std::to_string(kRuntimeVersion) + "); restore it with SnapshotMode::Gameplay";
        return nullptr;
    }
    if (version != static_cast<double>(kRuntimeVersion)) {
        why = "its Runtime block has no version";
        return nullptr;
    }
    if (!snapshot["Entities"].IsArray()) {
        why = "its snapshot has no Entities array";
        return nullptr;
    }
    auto out = std::make_shared<Block>();
    std::unordered_set<entt::entity> alive;
    if (!parseEntities(block, snapshot, *out, alive, why) || !parsePools(block, alive, *out, why) || !parseComponents(block, alive, *out, why) || !parseWorld(block["World"], *out, why) ||
        !parseDriver(block["Driver"], *out, why)) {
        why = "its Runtime block is not whole: " + why;
        return nullptr;
    }
    const Json::Value& named = block["Contributors"];
    if (!named.IsObject()) {
        why = "its Runtime block is not whole: it has no Contributors object";
        return nullptr;
    }
    for (const auto& [name, value] : named.AsObject()) {
        std::string bytes;
        if (!value.IsString() || !hexToBytes(value.AsString(), bytes)) {
            why = "its Runtime block is not whole: the contributor " + name + " does not read";
            return nullptr;
        }
        out->contributors.emplace_back(name, std::move(bytes));
    }
    return out;
}

bool CanApply(const entt::registry& registry, const Block& block, std::string& why) {
    const auto* hooks = registry.ctx().find<const DriverHooks>();
    if (hooks == nullptr || !hooks->capture) {
        why = "this registry has no simulation driver, which a Runtime restore needs (SupersonicApp and SimulationHost have one)";
        return false;
    }
    for (const auto& [name, bytes] : block.contributors) {
        if (findContributor(name) == nullptr) {
            why = "the slot was written with a contributor \"" + name + "\" that this run has not registered (RuntimeState::RegisterContributor)";
            return false;
        }
    }
    return true;
}

// ---- apply -------------------------------------------------------------------------------------------------------------------------------

void ResetEntities(entt::registry& registry, const Block& block) {
    auto& entities = registry.storage<entt::entity>();
    // Every live entity is gone (registry.clear()), and the released ones go too, so that the storage is the saved one and not a mix of the two.
    entities.clear();
    for (const entt::entity e : block.packed) {
        const entt::entity made = entities.emplace(e);
        if (made != e) SUPERSONIC_LOG_ERROR("RuntimeState") << "entity " << number(e) << " came back as " << number(made) << "." << std::endl;
    }
    entities.free_list(block.alive);
}

entt::entity EntityFor(const Block& block, std::size_t index) { return index < block.order.size() ? block.order[index] : entt::entity{entt::null}; }

namespace {

// The order each carried pool was walked in. A pool that does not hold what the saved one did is said so: the run is not the saved one from here.
void restoreOrder(entt::registry& registry, const Block& block, bool gameOnly) {
    std::unordered_map<std::string, entt::id_type> ids;
    if (!gameOnly) {
        for (const StorageRule& rule : EngineStorages()) ids.emplace(rule.name, rule.id);
    }
    for (const auto& [type, name] : gameStorages()) ids.emplace(name, type);
    for (const auto& [name, order] : block.pools) {
        const auto id = ids.find(name);
        if (id == ids.end()) {
            if (!gameOnly && !order.empty()) SUPERSONIC_LOG_WARN("RuntimeState") << "the pool " << name << " of the checkpoint is not registered here; its order is not restored." << std::endl;
            continue;
        }
        auto* storage = registry.storage(id->second);
        std::size_t missing = 0;
        for (const entt::entity e : order) missing += storage == nullptr || !storage->contains(e) ? 1 : 0;
        if (missing > 0) {
            SUPERSONIC_LOG_WARN("RuntimeState") << missing << " component(s) of " << name << " were not brought back (a game's component travels through ComponentCodec::RegisterComponent or a contributor)."
                                                << std::endl;
        }
        if (storage != nullptr) storage->sort_as(order.begin(), order.end());
    }
}

} // namespace

void ApplyRegistry(entt::registry& registry, const Block& block) {
    for (const auto& [e, b] : block.bodies) {
        if (auto* body = registry.try_get<RigidBodyComponent>(e)) {
            body->isSleeping = b.sleeping;
            body->sleepTimer = b.timer;
            body->sleepPosition = b.sleepPosition;
            body->stirringAtStepStart = b.stirring;
        }
    }
    for (const auto& [e, state] : block.controllers) {
        if (auto* controller = registry.try_get<CharacterControllerComponent>(e)) controller->state = state;
    }
    for (const auto& [e, p] : block.platforms) {
        if (auto* platform = registry.try_get<MovingPlatformComponent>(e)) {
            platform->segment = p.segment;
            platform->along = p.along;
            platform->pauseLeft = p.pauseLeft;
        }
    }
    for (const auto& [e, p] : block.projectiles) {
        if (auto* projectile = registry.try_get<ProjectileComponent>(e)) {
            projectile->ticksAlive = p.ticksAlive;
            projectile->pierced = p.pierced;
            projectile->bounced = p.bounced;
            projectile->stopped = p.stopped;
            projectile->passed = p.passed;
        }
    }
    for (const auto& [e, r] : block.recoils) {
        if (auto* recoil = registry.try_get<RecoilComponent>(e)) {
            recoil->pitch = r.pitch;
            recoil->yaw = r.yaw;
            recoil->pitchVelocity = r.pitchVelocity;
            recoil->yawVelocity = r.yawVelocity;
            recoil->shots = r.shots;
            recoil->quietTicks = r.quietTicks;
        }
    }
    for (const auto& [e, state] : block.ragdolls) registry.emplace_or_replace<RagdollStateComponent>(e, state);
    for (const auto& [e, mix] : block.ragdollMixes) {
        if (auto* state = registry.try_get<RagdollStateComponent>(e)) {
            state->blendSeconds = mix.blendSeconds;
            state->blendFor = mix.blendFor;
            state->anchors = mix.anchors;
            state->blendFrom = mix.blendFrom;
        }
    }
    for (const auto& [e, bone] : block.ragdollBones) registry.emplace_or_replace<RagdollBoneComponent>(e, bone);
    for (const auto& [e, run] : block.rootMotions) {
        if (auto* motion = registry.try_get<RootMotionComponent>(e)) {
            motion->verticalSpeed = run.fall;
            motion->givenVelocity = run.givenVelocity;
        }
    }
    // After the recoil, which is part of where an aimed camera looks (PlayerAimSystem::RestoreCamera).
    for (auto [entity, aim, camera] : registry.view<const PlayerAimComponent, const CameraComponent>().each()) PlayerAimSystem::RestoreCamera(registry, entity);
    for (const auto& [e, state] : block.agents) {
        if (auto* agent = registry.try_get<NavAgentComponent>(e)) agent->state = state;
    }
    for (const auto& [e, layers] : block.animationGraphs) {
        if (auto* graph = registry.try_get<AnimationGraphComponent>(e)) {
            graph->layers = layers;
            graph->previous = layers;
        }
    }
    for (const auto& [e, handed] : block.orderQueues) {
        if (auto* queue = registry.try_get<OrderQueueComponent>(e)) {
            queue->issued = handed.issued;
            queue->issuedTarget = handed.target;
        }
    }
    for (const auto& [e, s] : block.simAnimators) {
        registry.emplace_or_replace<SimAnimatorComponent>(e, s.clock);
        if (auto* animator = registry.try_get<AnimatorComponent>(e)) {
            animator->activeClip = s.activeClip;
            animator->blendFromClip = s.blendFromClip;
            animator->blendFromTime = s.blendFromTime;
            animator->blendRemaining = s.blendRemaining;
            animator->blendTotal = s.blendTotal;
            animator->finished = s.finished;
        }
    }
    for (const auto& [e, r] : block.rigs) {
        if (auto* rig = registry.try_get<CameraFollowComponent>(e)) {
            rig->initialised = r.initialised;
            rig->zoomInitialised = r.zoomInitialised;
            rig->hasLastTarget = r.hasLastTarget;
            rig->position = r.position;
            rig->velocity = r.velocity;
            rig->lookAheadValue = r.lookAheadValue;
            rig->lastTarget = r.lastTarget;
            rig->zoom = r.zoom;
            rig->zoomVelocity = r.zoomVelocity;
            rig->trauma = r.trauma;
        }
    }
    for (const auto& [e, s] : block.rigs3d) {
        if (auto* rig = registry.try_get<CameraRig3DComponent>(e)) rig->state = s;
    }
    for (const auto& [e, lens] : block.riggedCameras) {
        if (auto* camera = registry.try_get<CameraComponent>(e)) {
            registry.emplace_or_replace<RiggedCameraComponent>(e, lens.component);
            camera->fov = lens.fov;
            camera->orthoHeight = lens.orthoHeight;
        }
    }
    // A camera a 3D rig drives (HU18): the codec rebuilt its basis with libm, the rig built it with DetMath. After the aim's, which builds the same from the same angles.
    CameraRig3DSystem::RestoreCameras(registry);
    for (const auto& [e, s] : block.scripts) {
        if (auto* script = registry.try_get<ScriptComponent>(e)) {
            script->elapsed = s.elapsed;
            script->clockOrigin = s.clockOrigin;
            script->clockStarted = s.clockStarted;
            script->baseline = s.baseline;
            script->baseIntensity = s.baseIntensity;
            script->baselineCaptured = s.baselineCaptured;
            script->state = s.state;
        }
    }
    for (const auto& [e, j] : block.joints) {
        if (auto* joint = registry.try_get<JointComponent>(e)) {
            joint->broken = j.broken;
            joint->collideConnected = j.collideConnected;
        }
    }
    for (const auto& [e, i] : block.interpolated) registry.emplace_or_replace<InterpolatedTransformComponent>(e, i);
    for (const auto& [e, c] : block.cameras) registry.emplace_or_replace<InterpolatedCameraComponent>(e, c);
    for (const auto& [e, t] : block.tweens) registry.emplace_or_replace<TweenComponent>(e, t);
    for (const auto& [e, id] : block.members) registry.emplace_or_replace<SceneMember>(e, SceneMember{id});

    // Pools last of the components, after everything that adds one.
    restoreOrder(registry, block, false);

    auto* clock = registry.ctx().find<SimulationClock>();
    if (clock == nullptr) clock = &registry.ctx().emplace<SimulationClock>();
    clock->tick = block.tick;
    clock->heldTicks = block.heldTicks;
    clock->fixedDelta = block.fixedDelta;
    clock->alpha = block.alpha;

    if (block.worldHeld || block.holdTicks != 0 || TimeControl::Find(registry) != nullptr) {
        TimeControl& dial = TimeControl::Get(registry);
        dial.worldHeld = block.worldHeld;
        dial.holdTicksRemaining = block.holdTicks;
    }

    EventQueue::Restore(registry, block.events, block.sceneLoadedOwed);
    if (block.hasRandom) RandomService::Get(registry).FromBytes(block.random);
    if (block.hasVision) {
        if (VisionState read; read.FromBytes(block.vision)) registry.ctx().insert_or_assign<VisionState>(std::move(read));
    }
    if (block.hasAudio) AudioLedger::For(registry).Load(block.audio, block.audioNext, block.groupTargets, block.groupFades);
    registry.ctx().insert_or_assign<CollisionExceptions>(CollisionExceptions{block.exceptions});
    if (block.hasScenes) registry.ctx().insert_or_assign<LoadedScenes>(LoadedScenes{block.scenes});
}

void ApplyContributors(entt::registry& registry, const Block& block) {
    for (const auto& [name, bytes] : block.contributors) {
        const Contributor* contributor = findContributor(name);
        if (contributor == nullptr || !contributor->load(registry, bytes)) {
            SUPERSONIC_LOG_ERROR("RuntimeState") << "the contributor " << name << " could not load what the checkpoint holds for it." << std::endl;
        }
    }
    if (!block.contributors.empty()) restoreOrder(registry, block, true);
}

const DriverState& Driver(const Block& block) { return block.driver; }

float Alpha(const Block& block) { return block.alpha; }

} // namespace Supersonic::RuntimeState
