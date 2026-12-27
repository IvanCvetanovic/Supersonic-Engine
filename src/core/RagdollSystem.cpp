#include "core/RagdollSystem.hpp"
#include "core/AssetIO.hpp"

#include "core/Activation.hpp"
#include "core/AnimationLibrary.hpp"
#include "core/EntityIds.hpp"
#include "core/Joints.hpp"
#include "core/Log.hpp"
#include "core/PhysicsSystem.hpp"
#include "core/RootMotion.hpp"
#include "core/SimAnimator.hpp"
#include "core/Skeleton.hpp"
#include "core/SocketSystem.hpp"
#include "core/TransformSystem.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <numeric>
#include <sstream>
#include <utility>

#include <glm/gtc/quaternion.hpp>

namespace Supersonic {
namespace {

constexpr float kPi = 3.14159265358979323846f;
// How far past a spawn pose that already breaks a limit the limit is widened, radians.
constexpr float kLimitMargin = 0.02f;

// The registry context's note that a frame-clock animator's pose was not read, so that it is said once.
struct RagdollWarnings {
    bool frameAnimator{false};
    bool blendNeedsSimulated{false};
};

RagdollWarnings& warningsOf(entt::registry& registry) {
    if (auto* found = registry.ctx().find<RagdollWarnings>()) return *found;
    return registry.ctx().emplace<RagdollWarnings>();
}

AnimationLibrary* libraryOf(entt::registry& registry) {
    AnimationLibrary* const* published = registry.ctx().find<AnimationLibrary*>();
    return published != nullptr ? *published : nullptr;
}

glm::mat4 inverseOr(const glm::mat4& matrix) {
    const float determinant = glm::determinant(matrix);
    return std::fabs(determinant) > 1.0e-20f ? glm::inverse(matrix) : glm::mat4(1.0f);
}

float uniformScaleOf(const glm::mat4& matrix) {
    return (glm::length(glm::vec3(matrix[0])) + glm::length(glm::vec3(matrix[1])) + glm::length(glm::vec3(matrix[2]))) / 3.0f;
}

float wrapPi(float angle) {
    while (angle > kPi) angle -= 2.0f * kPi;
    while (angle <= -kPi) angle += 2.0f * kPi;
    return angle;
}

// The bone's direction in its body's frame: a capsule runs along +Y, a box points at its own centre from the joint.
glm::vec3 boneAxis(const RagdollBone& bone) {
    if (bone.shape == RagdollShape::Box && glm::length(bone.offset) > 1.0e-4f) {
        return glm::normalize(glm::transpose(glm::mat3_cast(bone.rotation)) * bone.offset);
    }
    return glm::vec3(0.0f, 1.0f, 0.0f);
}

// The joint between two body frames, as the solver builds it, for its swing and twist angles.
Joints::Constraint framesOf(const glm::mat3& child, const glm::mat3& parent, const glm::vec3& axis, const glm::vec3& connectedAxis) {
    Joints::Constraint constraint;
    constraint.axisA = glm::normalize(child * axis);
    constraint.axisB = glm::normalize(parent * connectedAxis);
    constraint.referenceA = glm::normalize(child * Joints::PerpendicularTo(axis));
    constraint.referenceB = glm::normalize(parent * Joints::PerpendicularTo(connectedAxis));
    return constraint;
}

void destroyBodies(entt::registry& registry, std::vector<entt::entity> bodies) {
    bodies.erase(std::remove_if(bodies.begin(), bodies.end(), [&](entt::entity body) { return !registry.valid(body); }), bodies.end());
    if (bodies.empty()) return;
    std::sort(bodies.begin(), bodies.end(), [&](entt::entity a, entt::entity b) { return EntityIds::Before(registry, a, b); });
    TransformSystem::DestroySubtrees(registry, bodies);
}

std::vector<entt::entity> bodiesOf(entt::registry& registry, entt::entity character) {
    std::vector<entt::entity> bodies;
    for (const auto [body, bone] : registry.view<RagdollBoneComponent>().each()) {
        if (bone.owner == character) bodies.push_back(body);
    }
    return bodies;
}

// Every joint as the animator alone has it; false without a simulated one.
bool animationOf(entt::registry& registry, entt::entity character, std::size_t count, std::vector<glm::mat4>& out) {
    std::vector<std::uint32_t> all(count);
    std::iota(all.begin(), all.end(), 0u);
    out.assign(count, glm::mat4(1.0f));
    return SimAnimationSystem::AnimatedModelMatrices(registry, character, all.data(), count, out.data()) == count;
}

// What a partial ragdoll's other joints follow and its anchors are moved to: the animation, else the pose it spawned in.
std::vector<glm::mat4> followedPose(entt::registry& registry, entt::entity character, const Skeleton& skeleton,
                                    const RagdollStateComponent& state) {
    std::vector<glm::mat4> pose;
    if (animationOf(registry, character, skeleton.joints.size(), pose)) return pose;
    for (std::size_t i = 0; i < skeleton.joints.size(); ++i) {
        const int parent = skeleton.joints[i].parent;
        pose[i] = parent >= 0 ? pose[static_cast<std::size_t>(parent)] * state.rest[i] : state.rest[i];
    }
    return pose;
}

// The pose of a whole ragdoll: a bone's joint follows its body, every other joint hangs from its parent as at the spawn.
std::vector<glm::mat4> limpPose(entt::registry& registry, const Skeleton& skeleton, const RagdollStateComponent& state,
                                const glm::mat4& toModel) {
    const std::size_t count = skeleton.joints.size();
    std::vector<glm::mat4> pose(count, glm::mat4(1.0f));
    std::vector<std::uint8_t> placed(count, 0);
    for (const RagdollLink& link : state.links) {
        if (link.joint >= count || !registry.valid(link.body)) continue;
        const auto* body = registry.try_get<TransformComponent>(link.body);
        if (body == nullptr) continue;
        pose[link.joint] = toModel * body->getModelMatrix() * link.bind;
        placed[link.joint] = 1;
    }
    // Above the first bone, rigid with it.
    if (!state.links.empty() && state.links.front().joint < count && placed[state.links.front().joint] != 0) {
        const std::uint32_t root = state.links.front().joint;
        for (int up = skeleton.joints[root].parent; up >= 0; up = skeleton.joints[static_cast<std::size_t>(up)].parent) {
            const std::size_t at = static_cast<std::size_t>(up);
            if (placed[at] != 0) continue;
            pose[at] = pose[root] * state.rest[at];
            placed[at] = 1;
        }
    }
    for (std::size_t i = 0; i < count; ++i) {
        if (placed[i] != 0) continue;
        const int parent = skeleton.joints[i].parent;
        pose[i] = parent >= 0 ? pose[static_cast<std::size_t>(parent)] * state.rest[i] : state.rest[i];
    }
    return pose;
}

// The pose of a partial one: the followed pose, with each simulated joint turned as its body is where the followed pose has it under its parent, and everything
// below carried along. So a limb never comes off what it hangs from, and a joint outside it is the followed pose's to the bit.
std::vector<glm::mat4> partlyLimpPose(entt::registry& registry, const Skeleton& skeleton, const RagdollStateComponent& state,
                                      const glm::mat4& toModel, const std::vector<glm::mat4>& followed) {
    const std::size_t count = skeleton.joints.size();
    std::vector<const RagdollLink*> linked(count, nullptr);
    for (const RagdollLink& link : state.links) {
        if (link.joint < count && registry.valid(link.body) && registry.all_of<TransformComponent>(link.body)) linked[link.joint] = &link;
    }
    std::vector<glm::mat4> pose = followed;
    std::vector<std::uint8_t> moved(count, 0);
    for (std::size_t i = 0; i < count; ++i) {
        const int parent = skeleton.joints[i].parent;
        const bool carried = parent >= 0 && moved[static_cast<std::size_t>(parent)] != 0;
        if (!carried && linked[i] == nullptr) continue;
        moved[i] = 1;
        glm::mat4 joint = followed[i];
        if (parent >= 0) {
            const std::size_t at = static_cast<std::size_t>(parent);
            joint = pose[at] * (inverseOr(followed[at]) * followed[i]);
        }
        if (linked[i] != nullptr) {
            const glm::mat3 turn = Ragdoll::RotationOf(toModel * registry.get<TransformComponent>(linked[i]->body).getModelMatrix() * linked[i]->bind);
            for (int c = 0; c < 3; ++c) joint[c] = glm::vec4(turn[c] * glm::length(glm::vec3(joint[c])), 0.0f);
        }
        pose[i] = joint;
    }
    return pose;
}

// The pose whose every joint, in its parent's frame, is `from`'s moved `weight` of the way to `to`'s. Turns go the shortest way as a normalised straight mix:
// the tick reads this, and it takes no libm.
std::vector<glm::mat4> mixedPose(const Skeleton& skeleton, const std::vector<glm::mat4>& from, const std::vector<glm::mat4>& to, float weight) {
    const auto scaleOf = [](const glm::mat4& m) {
        glm::vec3 scale(glm::length(glm::vec3(m[0])), glm::length(glm::vec3(m[1])), glm::length(glm::vec3(m[2])));
        if (glm::determinant(glm::mat3(m)) < 0.0f) scale.z = -scale.z;
        return scale;
    };
    std::vector<glm::mat4> pose(skeleton.joints.size(), glm::mat4(1.0f));
    for (std::size_t i = 0; i < pose.size(); ++i) {
        const int parent = skeleton.joints[i].parent;
        glm::mat4 a = from[i];
        glm::mat4 b = to[i];
        if (parent >= 0) {
            a = inverseOr(from[static_cast<std::size_t>(parent)]) * a;
            b = inverseOr(to[static_cast<std::size_t>(parent)]) * b;
        }
        const glm::quat first = glm::quat_cast(Ragdoll::RotationOf(a));
        glm::quat second = glm::quat_cast(Ragdoll::RotationOf(b));
        if (glm::dot(first, second) < 0.0f) second = -second;
        const glm::mat3 turn = glm::mat3_cast(glm::normalize(first * (1.0f - weight) + second * weight));
        const glm::vec3 scale = scaleOf(a) * (1.0f - weight) + scaleOf(b) * weight;
        glm::mat4 local(1.0f);
        for (int c = 0; c < 3; ++c) local[c] = glm::vec4(turn[c] * scale[c], 0.0f);
        local[3] = glm::vec4(glm::vec3(a[3]) * (1.0f - weight) + glm::vec3(b[3]) * weight, 1.0f);
        pose[i] = parent >= 0 ? pose[static_cast<std::size_t>(parent)] * local : local;
    }
    return pose;
}

// The animation with the joints a replaced partial ragdoll held put as it showed them, what hangs below them carried along. The rest is to the bit.
std::vector<glm::mat4> withShown(const Skeleton& skeleton, const std::vector<glm::mat4>& followed, const std::vector<RagdollBlendJoint>& from) {
    std::vector<glm::mat4> pose = followed;
    std::vector<const glm::mat4*> given(skeleton.joints.size(), nullptr);
    for (const RagdollBlendJoint& held : from) {
        if (held.joint < given.size()) given[held.joint] = &held.local;
    }
    std::vector<bool> moved(skeleton.joints.size(), false);
    for (std::size_t i = 0; i < pose.size(); ++i) {   // parents come before their children in a skeleton
        const int parent = skeleton.joints[i].parent;
        const bool carried = parent >= 0 && moved[static_cast<std::size_t>(parent)];
        if (given[i] == nullptr && !carried) continue;
        moved[i] = true;
        const glm::mat4 local = given[i] != nullptr ? *given[i]
                                                    : (parent >= 0 ? inverseOr(followed[static_cast<std::size_t>(parent)]) * followed[i] : followed[i]);
        pose[i] = parent >= 0 ? pose[static_cast<std::size_t>(parent)] * local : local;
    }
    return pose;
}

// A blend is over: the animator of a whole ragdoll stops, as it would have at once.
void endBlend(entt::registry& registry, entt::entity character, RagdollStateComponent& state) {
    if (state.anchors.empty()) {
        if (auto* animator = registry.try_get<AnimatorComponent>(character)) animator->playing = false;
    }
    state.blendSeconds = 0.0f;
    state.blendFor = 0.0f;
    state.blendFrom.clear();
}

bool hasCollider(const entt::registry& registry, entt::entity entity) {
    return registry.any_of<BoxColliderComponent, CapsuleColliderComponent, SphereColliderComponent, ConvexHullColliderComponent,
                           HeightfieldColliderComponent, TilemapColliderComponent, MeshColliderComponent, CompoundColliderComponent>(entity);
}

std::uint64_t fnv1a(const std::string& text) {
    std::uint64_t value = 1469598103934665603ull;
    for (const char c : text) {
        value ^= static_cast<unsigned char>(c);
        value *= 1099511628211ull;
    }
    return value;
}

} // namespace

// ---- the definitions -------------------------------------------------------------------------------------------------------------

RagdollLibrary& RagdollLibrary::For(entt::registry& registry) {
    if (auto* found = registry.ctx().find<RagdollLibrary>()) return *found;
    return registry.ctx().emplace<RagdollLibrary>();
}

void RagdollLibrary::apply(RagdollDefinition definition, Slot& slot) {
    slot.digest = fnv1a(Ragdoll::ToJson(definition));
    slot.definition = std::move(definition);
    slot.error.clear();
}

const RagdollDefinition* RagdollLibrary::Acquire(const std::string& path) {
    if (m_slots.find(path) == m_slots.end()) Reload(path);
    const Slot& slot = m_slots[path];
    return slot.definition ? &*slot.definition : nullptr;
}

void RagdollLibrary::Insert(const std::string& key, RagdollDefinition definition) { apply(std::move(definition), m_slots[key]); }

bool RagdollLibrary::Reload(const std::string& path) {
    Slot& slot = m_slots[path];
    const std::unique_ptr<std::istream> file = AssetIO::Open(path, std::ios::binary);
    std::string error = "the file cannot be read";
    if (file) {
        std::ostringstream text;
        text << file->rdbuf();
        RagdollDefinition definition;
        if (Ragdoll::Parse(text.str(), definition, error)) {
            apply(std::move(definition), slot);
            return true;
        }
    }
    slot.error = path + ": " + error;
    SUPERSONIC_LOG_ERROR("Ragdoll") << slot.error;
    return false;
}

bool RagdollLibrary::ReloadIfAsked(const std::string& path) { return m_slots.count(path) != 0 && Reload(path); }

std::uint64_t RagdollLibrary::ContentDigest(const entt::registry& registry, const std::string& path) {
    if (path.empty()) return 0;
    // The one const_cast, as AnimationGraphLibrary's: a cache is not state, and asking it loads what is not loaded.
    RagdollLibrary& library = For(const_cast<entt::registry&>(registry));
    library.Acquire(path);
    return library.DigestOf(path);
}

std::uint64_t RagdollLibrary::DigestOf(const std::string& path) const {
    const auto found = m_slots.find(path);
    return found != m_slots.end() && found->second.definition ? found->second.digest : 0;
}

std::string RagdollLibrary::ErrorOf(const std::string& path) const {
    const auto found = m_slots.find(path);
    return found != m_slots.end() ? found->second.error : std::string();
}

// ---- the ragdolls ----------------------------------------------------------------------------------------------------------------

bool RagdollSystem::Activate(entt::registry& registry, entt::entity character, const RagdollActivation& activation) {
    if (!registry.valid(character)) return false;
    // A partial ragdoll gives way to a whole one, which spawns in the pose it showed (the joints read below); anything else is one already.
    const bool replacing = IsPartial(registry, character) && activation.from.empty();
    if (registry.all_of<RagdollStateComponent>(character) && !replacing) return false;
    const auto* mesh = registry.try_get<MeshComponent>(character);
    AnimationLibrary* library = libraryOf(registry);
    if (!registry.all_of<TransformComponent>(character) || mesh == nullptr || library == nullptr) return false;
    const std::uint32_t rig = library->Acquire(mesh->filePath);
    const Skeleton* skeleton = library->GetSkeleton(rig);
    if (skeleton == nullptr || skeleton->empty()) return false;
    const std::size_t jointCount = skeleton->joints.size();

    const RagdollComponent authored =
        registry.all_of<RagdollComponent>(character) ? registry.get<RagdollComponent>(character) : RagdollComponent{};
    RagdollDefinition generated;
    const RagdollDefinition* definition = nullptr;
    if (authored.definitionPath.empty()) {
        generated = Ragdoll::Generate(*skeleton);
        definition = &generated;
    } else {
        definition = RagdollLibrary::For(registry).Acquire(authored.definitionPath);
    }
    if (definition == nullptr || definition->bones.empty()) {
        SUPERSONIC_LOG_WARN("Ragdoll") << "No ragdoll for " << mesh->filePath << ": there is no definition with a bone.";
        return false;
    }
    const std::size_t boneCount = definition->bones.size();

    std::vector<std::uint32_t> joints(boneCount, 0);
    std::vector<int> parents(boneCount, -1);
    const std::vector<std::string> keys = Ragdoll::JointKeys(*skeleton);
    for (std::size_t i = 0; i < boneCount; ++i) {
        const RagdollBone& bone = definition->bones[i];
        // By the key the definition was written with (Ragdoll::JointKeys), else by a plain name shared by several joints, which means the first.
        const auto keyed = std::find(keys.begin(), keys.end(), bone.joint);
        const int joint = keyed != keys.end() ? static_cast<int>(keyed - keys.begin()) : SocketSystem::FindJoint(*skeleton, bone.joint);
        if (joint < 0) {
            SUPERSONIC_LOG_WARN("Ragdoll") << "No ragdoll for " << mesh->filePath << ": it has no joint '" << bone.joint << "'.";
            return false;
        }
        joints[i] = static_cast<std::uint32_t>(joint);
        for (std::size_t p = 0; p < i; ++p) {
            if (definition->bones[p].joint == bone.parent) parents[i] = static_cast<int>(p);
        }
    }

    // What each bone is made: a simulated body, an anchor (a bone a simulated one hangs from and that is not simulated) or nothing.
    constexpr std::uint8_t kNone = 0, kSimulated = 1, kAnchor = 2;
    std::vector<std::uint8_t> made(boneCount, kSimulated);
    if (!activation.from.empty()) {
        const auto keyed = std::find(keys.begin(), keys.end(), activation.from);
        const int from = keyed != keys.end() ? static_cast<int>(keyed - keys.begin()) : SocketSystem::FindJoint(*skeleton, activation.from);
        if (from < 0) {
            SUPERSONIC_LOG_WARN("Ragdoll") << "No ragdoll for " << mesh->filePath << ": it has no joint '" << activation.from << "'.";
            return false;
        }
        bool any = false;
        for (std::size_t i = 0; i < boneCount; ++i) {
            int up = static_cast<int>(joints[i]);
            while (up >= 0 && up != from) up = skeleton->joints[static_cast<std::size_t>(up)].parent;
            made[i] = up == from ? kSimulated : kNone;
            any = any || up == from;
        }
        if (!any) {
            SUPERSONIC_LOG_WARN("Ragdoll") << "No ragdoll for " << mesh->filePath << ": no bone is at or below '" << activation.from << "'.";
            return false;
        }
        for (std::size_t i = 0; i < boneCount; ++i) {
            if (made[i] == kSimulated && parents[i] >= 0 && made[static_cast<std::size_t>(parents[i])] == kNone) {
                made[static_cast<std::size_t>(parents[i])] = kAnchor;
            }
        }
    }
    const bool partial = std::any_of(made.begin(), made.end(), [](std::uint8_t what) { return what != kSimulated; });
    const std::size_t bodyCount = boneCount - static_cast<std::size_t>(std::count(made.begin(), made.end(), kNone));

    const auto* playing = registry.try_get<AnimatorComponent>(character);
    const bool simulatedAnimator = playing != nullptr && playing->simulated;
    // AnimationSystem::SyncSkeletons gives a rig with clips a frame-clock animator (playing) in the windowed app and in no headless one, and both must answer the same: what follows reads the rig where there is no animator.
    const std::vector<AnimationClip>* clips = library->GetClips(rig);
    const bool rigHasClips = clips != nullptr && !clips->empty();
    if (partial && !simulatedAnimator && (playing != nullptr || rigHasClips)) {
        SUPERSONIC_LOG_WARN("Ragdoll") << "No partial ragdoll for " << mesh->filePath
                                       << ": the rest of it would follow a frame-clock animator, whose pose the tick does not read. Mark the animator simulated.";
        return false;
    }
    float blendSeconds = 0.0f;
    if (activation.blendSeconds > 0.0f && std::isfinite(activation.blendSeconds)) {
        if (simulatedAnimator) {
            blendSeconds = activation.blendSeconds;
        } else if (RagdollWarnings& warnings = warningsOf(registry); !warnings.blendNeedsSimulated) {
            warnings.blendNeedsSimulated = true;
            SUPERSONIC_LOG_WARN("Ragdoll") << "A ragdoll of " << mesh->filePath
                                           << " is not blended into: there is no simulated animator to leave. It switches at once.";
        }
    }

    const RagdollSettings* settings = registry.ctx().find<RagdollSettings>();
    const std::size_t cap = settings != nullptr ? settings->maxBodies : RagdollSettings{}.maxBodies;
    if (bodyCount > cap) {
        SUPERSONIC_LOG_WARN("Ragdoll") << "No ragdoll for " << mesh->filePath << ": " << bodyCount << " bodies are more than the cap of " << cap << ".";
        return false;
    }
    if (!activation.pose.empty() && activation.pose.size() != jointCount) {
        SUPERSONIC_LOG_WARN("Ragdoll") << "No ragdoll for " << mesh->filePath << ": the pose given has " << activation.pose.size()
                                       << " joints and the rig " << jointCount << ".";
        return false;
    }

    // The pose it spawns in: recorded, else the simulated animator's, else the rest pose. Never the frame clock's.
    const std::vector<glm::mat4> rest = Ragdoll::RestMatrices(*skeleton);
    std::vector<glm::mat4> pose = activation.pose;
    if (pose.empty()) {
        std::vector<std::uint32_t> all(jointCount);
        std::iota(all.begin(), all.end(), 0u);
        pose.resize(jointCount);
        if (SimAnimationSystem::JointModelMatrices(registry, character, all.data(), all.size(), pose.data()) != jointCount) {
            pose = rest;
            const auto* animator = registry.try_get<AnimatorComponent>(character);
            if (animator != nullptr && animator->playing) {
                RagdollWarnings& warnings = warningsOf(registry);
                if (!warnings.frameAnimator) {
                    warnings.frameAnimator = true;
                    SUPERSONIC_LOG_WARN("Ragdoll") << "A ragdoll of " << mesh->filePath
                                                   << " starts in the rest pose: a frame-clock animator's pose is not read. Mark the animator "
                                                      "simulated, or give the pose.";
                }
            }
        }
    }

    // A blend turns from what is shown. The animation is that, but for the limb a partial ragdoll holds: keep how its joints show, before it goes.
    std::vector<RagdollBlendJoint> shownLimb;
    if (replacing && blendSeconds > 0.0f) {
        std::vector<glm::mat4> shown;
        if (ModelPose(registry, character, *skeleton, shown)) {
            for (const RagdollLink& link : registry.get<RagdollStateComponent>(character).links) {
                const int parent = skeleton->joints[link.joint].parent;
                shownLimb.push_back({link.joint, parent >= 0 ? inverseOr(shown[static_cast<std::size_t>(parent)]) * shown[link.joint] : shown[link.joint]});
            }
        }
    }
    if (replacing) Deactivate(registry, character);

    // Room under the cap: the oldest are frozen first, a partial one let go.
    if (BodyCount(registry) + bodyCount > cap) {
        std::vector<std::pair<std::uint64_t, entt::entity>> live;
        for (const auto [entity, state] : registry.view<RagdollStateComponent>().each()) {
            if (!state.frozen) live.emplace_back(state.serial, entity);
        }
        std::sort(live.begin(), live.end(), [&](const auto& a, const auto& b) {
            return a.first != b.first ? a.first < b.first : EntityIds::Before(registry, a.second, b.second);
        });
        for (const auto& [serial, entity] : live) {
            if (BodyCount(registry) + bodyCount <= cap) break;
            if (IsPartial(registry, entity)) {
                Deactivate(registry, entity);
            } else {
                Freeze(registry, entity);
            }
        }
    }

    const glm::mat4 world = TransformSystem::CurrentWorldMatrix(registry, character);
    const float scale = uniformScaleOf(world);
    glm::vec3 velocity(0.0f);
    if (activation.velocity) {
        velocity = *activation.velocity;
    } else if (const auto* body = registry.try_get<RigidBodyComponent>(character)) {
        velocity = body->velocity;
    }
    const std::string name = registry.all_of<TagComponent>(character) ? registry.get<TagComponent>(character).tag : std::string("entity");

    std::vector<entt::entity> bodies(boneCount, entt::entity{entt::null});
    std::vector<glm::mat3> turns(boneCount, glm::mat3(1.0f));      // each body's rotation
    std::vector<glm::mat3> restTurns(boneCount, glm::mat3(1.0f));  // and what it is in the rest pose, in the model's space
    std::vector<glm::vec3> centres(boneCount, glm::vec3(0.0f));
    std::vector<glm::vec3> pivots(boneCount, glm::vec3(0.0f));
    // A character mirrored by its scale mirrors every joint's frame, which no rotation can hold: offsets go through the reflected frame, and each body turns by
    // the frame's mirror image across its shape's +Z, which a box and a capsule do not show. The rest frames are mirrored too (any reflection: the joints use
    // them against each other alone), and the twist range then runs the other way.
    const bool mirrored = glm::determinant(glm::mat3(world)) < 0.0f;
    const glm::mat3 acrossZ(glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.0f, 0.0f, -1.0f));
    const glm::mat3 acrossX(glm::vec3(-1.0f, 0.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.0f, 0.0f, 1.0f));
    for (std::size_t i = 0; i < boneCount; ++i) {
        if (made[i] == kNone) continue;
        const bool anchor = made[i] == kAnchor;
        const RagdollBone& bone = definition->bones[i];
        const glm::mat4 jointWorld = world * pose[joints[i]];
        const glm::mat3 shape = glm::mat3_cast(bone.rotation);
        glm::mat3 frame = Ragdoll::RotationOf(jointWorld);
        pivots[i] = glm::vec3(jointWorld[3]);
        if (mirrored) {
            frame = Ragdoll::RotationOf(world) * acrossZ * Ragdoll::RotationOf(pose[joints[i]]);
            turns[i] = frame * shape * acrossZ;
            restTurns[i] = acrossX * Ragdoll::RotationOf(rest[joints[i]]) * shape * acrossZ;
        } else {
            turns[i] = frame * shape;
            restTurns[i] = Ragdoll::RotationOf(rest[joints[i]]) * shape;
        }
        centres[i] = pivots[i] + frame * (bone.offset * scale);

        const entt::entity body = registry.create();
        bodies[i] = body;
        auto& transform = registry.emplace<TransformComponent>(body, centres[i]);
        transform.rotation = TransformComponent::EulerFromRotation(turns[i]);
        auto& rigid = registry.emplace<RigidBodyComponent>(body);
        rigid.mass = bone.mass;
        rigid.velocity = velocity;
        rigid.isKinematic = anchor;  // moved by Drive, where the animation has its joint; it has no collider
        rigid.linearDamping = 0.05f;
        rigid.angularDamping = 0.8f;
        rigid.integrateAfterSolve = true;  // moved by what the joints and contacts left it: the joints stay far closer together
        rigid.friction = 0.7f;
        rigid.restitution = 0.0f;
        if (anchor) {
        } else if (bone.shape == RagdollShape::Capsule) {
            auto& capsule = registry.emplace<CapsuleColliderComponent>(body);
            capsule.radius = bone.radius * scale;
            capsule.height = bone.height * scale;
            capsule.layer = authored.layer;
            capsule.collidesWith = authored.collidesWith;
        } else {
            auto& box = registry.emplace<BoxColliderComponent>(body);
            box.size = bone.size * scale;
            box.layer = authored.layer;
            box.collidesWith = authored.collidesWith;
        }
        // What a shot or a step meets on a bone is the character's (HP14). A rigid body's friction and restitution are its own, so the surface is all this says.
        if (const SurfaceId surface = PhysicsSystem::SurfaceOf(registry, character); !anchor && surface != kDefaultSurface) {
            registry.emplace<PhysicsMaterialComponent>(body).surface = surface;
        }
        registry.emplace<TagComponent>(body).tag = name + " ragdoll " + bone.joint;
        registry.emplace<RagdollBoneComponent>(body, character, joints[i]);
        EntityIds::AssignIfInUse(registry, body);
    }

    // The joints: the axes about the rest pose, so the limits are about it; the anchors from where the bodies are, so nothing snaps.
    std::vector<int> depth(boneCount, 0);
    for (std::size_t i = 0; i < boneCount; ++i) {
        const int p = parents[i];
        if (p < 0 || made[i] != kSimulated) continue;
        const std::size_t parent = static_cast<std::size_t>(p);
        depth[i] = depth[parent] + 1;
        const RagdollBone& bone = definition->bones[i];

        JointComponent joint;
        joint.type = JointComponent::Type::ConeTwist;
        joint.connectedBody = bodies[parent];
        joint.anchor = glm::transpose(turns[i]) * (pivots[i] - centres[i]);
        joint.connectedAnchor = glm::transpose(turns[parent]) * (pivots[i] - centres[parent]);
        joint.axis = mirrored ? acrossZ * boneAxis(bone) : boneAxis(bone);
        joint.connectedAxis = glm::normalize(glm::transpose(restTurns[parent]) * (restTurns[i] * joint.axis));
        joint.useLimit = true;
        joint.useSpring = authored.limitFrequency > 0.0f;
        joint.springFrequency = authored.limitFrequency;
        joint.springDamping = 1.0f;
        joint.solveOrder = depth[i];

        // A limit the spawn pose already breaks is widened to it, so the first step does not throw the limb back.
        const Joints::Constraint atRest = framesOf(restTurns[i], restTurns[parent], joint.axis, joint.connectedAxis);
        const Joints::Constraint atSpawn = framesOf(turns[i], turns[parent], joint.axis, joint.connectedAxis);
        const float zero = Joints::TwistAngle(atRest);
        const float turned = wrapPi(Joints::TwistAngle(atSpawn) - zero);
        float low = (mirrored ? -bone.twistMaxDegrees : bone.twistMinDegrees) * (kPi / 180.0f);
        float high = (mirrored ? -bone.twistMinDegrees : bone.twistMaxDegrees) * (kPi / 180.0f);
        if (turned < low) low = turned - kLimitMargin;
        if (turned > high) high = turned + kLimitMargin;
        joint.minAngle = zero + low;
        joint.maxAngle = zero + high;
        const float swung = Joints::SwingAngle(atSpawn);
        joint.swingLimit = bone.swingDegrees * (kPi / 180.0f);
        if (swung > joint.swingLimit) joint.swingLimit = swung + kLimitMargin;
        registry.emplace<JointComponent>(bodies[i], joint);
    }

    // Limbs do not collide with each other, nor any with the character. A partial one's character is still a living body: its limbs pass the capsule it hangs
    // in as well (OwnColliders).
    const std::vector<entt::entity> own = partial ? OwnColliders(registry, character) : std::vector<entt::entity>{character};
    for (std::size_t i = 0; i < boneCount; ++i) {
        if (made[i] != kSimulated) continue;
        if (!authored.selfCollide) {
            for (std::size_t j = i + 1; j < boneCount; ++j) {
                if (made[j] == kSimulated) PhysicsSystem::IgnoreCollision(registry, bodies[i], bodies[j]);
            }
        }
        for (const entt::entity part : own) PhysicsSystem::IgnoreCollision(registry, bodies[i], part);
    }

    // The first simulated bone, parents first: what an impulse with no point pushes.
    const std::size_t first = static_cast<std::size_t>(std::find(made.begin(), made.end(), kSimulated) - made.begin());

    if (glm::length(activation.impulse) > 0.0f) {
        if (activation.impulsePoint) {
            std::size_t nearest = first;
            float best = 0.0f;
            for (std::size_t i = first; i < boneCount; ++i) {
                if (made[i] != kSimulated) continue;
                const glm::vec3 away = centres[i] - *activation.impulsePoint;
                const float distance = glm::dot(away, away);
                if (i == first || distance < best) {
                    nearest = i;
                    best = distance;
                }
            }
            PhysicsSystem::AddImpulseAtPoint(registry, bodies[nearest], activation.impulse, *activation.impulsePoint);
        } else {
            PhysicsSystem::AddImpulse(registry, bodies[first], activation.impulse);
        }
    }

    RagdollStateComponent state;
    for (const auto [entity, other] : registry.view<RagdollStateComponent>().each()) state.serial = std::max(state.serial, other.serial);
    ++state.serial;
    state.blendSeconds = blendSeconds;
    state.blendFrom = std::move(shownLimb);
    // Hashed. With no animator, what the one SyncSkeletons adds to such a rig would say.
    state.wasPlaying = rigHasClips;
    if (auto* animator = registry.try_get<AnimatorComponent>(character)) {
        state.wasPlaying = animator->playing;
        if (!partial && !(blendSeconds > 0.0f)) animator->playing = false;
    }
    for (std::size_t i = 0; i < boneCount; ++i) {
        if (made[i] == kNone) continue;
        RagdollLink link;
        link.joint = joints[i];
        link.body = bodies[i];
        link.bind = inverseOr(registry.get<TransformComponent>(bodies[i]).getModelMatrix()) * world * pose[joints[i]];
        (made[i] == kAnchor ? state.anchors : state.links).push_back(link);
    }
    state.rest.resize(jointCount);
    for (std::size_t i = 0; i < jointCount; ++i) {
        const int parent = skeleton->joints[i].parent;
        state.rest[i] = parent >= 0 ? inverseOr(pose[static_cast<std::size_t>(parent)]) * pose[i] : pose[i];
    }
    // A whole one hangs what is above its first bone from that bone; a partial one has no body there to hang it from.
    for (int up = partial ? -1 : skeleton->joints[joints[0]].parent; up >= 0; up = skeleton->joints[static_cast<std::size_t>(up)].parent) {
        state.rest[static_cast<std::size_t>(up)] = inverseOr(pose[joints[0]]) * pose[static_cast<std::size_t>(up)];
    }
    registry.emplace<RagdollStateComponent>(character, std::move(state));
    return true;
}

bool RagdollSystem::ModelPose(entt::registry& registry, entt::entity character, std::vector<glm::mat4>& out) {
    if (!registry.valid(character)) return false;
    const auto* mesh = registry.try_get<MeshComponent>(character);
    AnimationLibrary* library = libraryOf(registry);
    if (mesh == nullptr || library == nullptr) return false;
    const Skeleton* skeleton = library->GetSkeleton(library->Acquire(mesh->filePath));
    return skeleton != nullptr && ModelPose(registry, character, *skeleton, out);
}

bool RagdollSystem::ModelPose(entt::registry& registry, entt::entity character, const Skeleton& skeleton, std::vector<glm::mat4>& out) {
    if (!registry.valid(character)) return false;
    const auto* state = registry.try_get<RagdollStateComponent>(character);
    if (state == nullptr || !registry.all_of<TransformComponent>(character) || skeleton.joints.size() != state->rest.size()) return false;
    if (state->frozen) {
        if (state->frozenPose.size() != skeleton.joints.size()) return false;
        out = state->frozenPose;
        return true;
    }

    const glm::mat4 toModel = inverseOr(TransformSystem::CurrentWorldMatrix(registry, character));
    const bool partial = !state->anchors.empty();
    const bool blending = state->blendSeconds > 0.0f;
    std::vector<glm::mat4> followed;
    if (partial) followed = followedPose(registry, character, skeleton, *state);
    std::vector<glm::mat4> pose = partial ? partlyLimpPose(registry, skeleton, *state, toModel, followed) : limpPose(registry, skeleton, *state, toModel);
    if (blending) {
        // The animation turning into that. One that has lost its animator has nothing to turn from.
        if (partial || animationOf(registry, character, skeleton.joints.size(), followed)) {
            if (!state->blendFrom.empty()) followed = withShown(skeleton, followed, state->blendFrom);
            pose = mixedPose(skeleton, followed, pose, std::min(1.0f, state->blendFor / state->blendSeconds));
        }
    }
    out = std::move(pose);
    return true;
}

bool RagdollSystem::Deactivate(entt::registry& registry, entt::entity character) {
    if (!registry.valid(character) || !registry.all_of<RagdollStateComponent>(character)) return false;
    // Only an animator the ragdoll stopped is given back: a partial or a blending one played on, and is the game's.
    const RagdollStateComponent& state = registry.get<RagdollStateComponent>(character);
    const bool stopped = state.anchors.empty() && !(state.blendSeconds > 0.0f);
    const bool wasPlaying = state.wasPlaying;
    destroyBodies(registry, bodiesOf(registry, character));
    registry.remove<RagdollStateComponent>(character);
    if (auto* animator = registry.try_get<AnimatorComponent>(character); animator != nullptr && stopped) animator->playing = wasPlaying;
    return true;
}

bool RagdollSystem::Freeze(entt::registry& registry, entt::entity character) {
    if (!registry.valid(character)) return false;
    auto* state = registry.try_get<RagdollStateComponent>(character);
    if (state == nullptr || state->frozen || !state->anchors.empty()) return false;
    std::vector<glm::mat4> pose;
    // A rig that has changed under it has no pose to keep: the bind pose, as an identity palette shows it.
    if (!ModelPose(registry, character, pose)) pose.clear();
    if (state->blendSeconds > 0.0f) endBlend(registry, character, *state);
    state->frozenPose = std::move(pose);
    state->frozen = true;
    state->asleepFor = 0.0f;
    state->links.clear();
    destroyBodies(registry, bodiesOf(registry, character));
    return true;
}

bool RagdollSystem::IsRagdoll(const entt::registry& registry, entt::entity entity) {
    return registry.valid(entity) && registry.all_of<RagdollStateComponent>(entity);
}

bool RagdollSystem::IsPartial(const entt::registry& registry, entt::entity entity) {
    const auto* state = registry.valid(entity) ? registry.try_get<RagdollStateComponent>(entity) : nullptr;
    return state != nullptr && !state->anchors.empty();
}

bool RagdollSystem::IsPartialLimbOf(const entt::registry& registry, entt::entity body, entt::entity whole) {
    const auto* bone = registry.try_get<RagdollBoneComponent>(body);
    return bone != nullptr && IsPartial(registry, bone->owner) && TransformSystem::IsDescendantOf(registry, bone->owner, whole);
}

void RagdollSystem::Drive(entt::registry& registry, float tickSeconds) {
    const auto* states = std::as_const(registry).storage<RagdollStateComponent>();
    if (states == nullptr || states->empty()) return;
    AnimationLibrary* library = libraryOf(registry);
    if (library == nullptr) return;
    for (const auto [character, state] : registry.view<RagdollStateComponent>().each()) {
        if (state.frozen || state.anchors.empty() || !Activation::IsActive(registry, character)) continue;
        const auto* mesh = registry.try_get<MeshComponent>(character);
        const Skeleton* skeleton = mesh != nullptr ? library->GetSkeleton(library->Acquire(mesh->filePath)) : nullptr;
        if (skeleton == nullptr || skeleton->joints.size() != state.rest.size() || !registry.all_of<TransformComponent>(character)) continue;
        const std::vector<glm::mat4> pose = followedPose(registry, character, *skeleton, state);
        const glm::mat4 world = TransformSystem::CurrentWorldMatrix(registry, character);
        for (const RagdollLink& link : state.anchors) {
            if (link.joint >= pose.size() || !registry.valid(link.body)) continue;
            auto* transform = registry.try_get<TransformComponent>(link.body);
            if (transform == nullptr) continue;
            const glm::mat4 target = world * pose[link.joint] * inverseOr(link.bind);
            const glm::mat3 turn = Ragdoll::RotationOf(target);
            // The turn as a velocity for the joints' solve: twice the vector part of the step's quaternion, which is the angle for a small step.
            glm::quat step = glm::quat_cast(turn) * glm::conjugate(glm::quat_cast(Ragdoll::RotationOf(transform->getModelMatrix())));
            if (step.w < 0.0f) step = -step;
            if (!PhysicsSystem::MoveKinematic(registry, link.body, glm::vec3(target[3]), tickSeconds)) continue;
            transform->rotation = TransformComponent::EulerFromRotation(turn);
            registry.get<RigidBodyComponent>(link.body).angularVelocity =
                tickSeconds > 0.0f ? glm::vec3(step.x, step.y, step.z) * (2.0f / tickSeconds) : glm::vec3(0.0f);
        }
    }
}

std::vector<entt::entity> RagdollSystem::OwnColliders(const entt::registry& registry, entt::entity character) {
    std::vector<entt::entity> own{character};
    const auto add = [&](entt::entity entity) {
        if (hasCollider(registry, entity) && std::find(own.begin(), own.end(), entity) == own.end()) own.push_back(entity);
    };
    // Up to the first that has a body of its own: what that is carried on (a lift, a ship) is the world to the limbs.
    entt::entity at = character;
    for (int guard = 0; guard < 4096 && !registry.any_of<RigidBodyComponent, CharacterControllerComponent>(at); ++guard) {
        const auto* hierarchy = registry.try_get<HierarchyComponent>(at);
        if (hierarchy == nullptr || hierarchy->parent == entt::null || !registry.valid(hierarchy->parent)) break;
        at = hierarchy->parent;
        add(at);
    }
    if (const auto* motion = registry.try_get<RootMotionComponent>(character); motion != nullptr && motion->body.id != EntityIds::kNone) {
        if (const entt::entity moved = motion->body.Resolve(registry); moved != entt::null) add(moved);
    }
    return own;
}

std::size_t RagdollSystem::BodyCount(const entt::registry& registry) {
    const auto* bones = registry.storage<RagdollBoneComponent>();
    return bones != nullptr ? bones->size() : 0;
}

namespace {

// How long a ragdoll must hold still before it is put to sleep, seconds.
constexpr float kRestWindow = 1.0f;

// Puts a ragdoll that has held still to sleep, and starts the count again when something wakes one it put to sleep.
void rest(entt::registry& registry, RagdollStateComponent& state, float restDistance, float tickSeconds) {
    if (!(restDistance > 0.0f)) return;
    std::vector<glm::vec3> at;
    at.reserve(state.links.size());
    bool woken = false;
    for (const RagdollLink& link : state.links) {
        const auto* transform = registry.valid(link.body) ? registry.try_get<TransformComponent>(link.body) : nullptr;
        const auto* rigid = registry.valid(link.body) ? registry.try_get<RigidBodyComponent>(link.body) : nullptr;
        at.push_back(transform != nullptr ? transform->position : glm::vec3(0.0f));
        if (state.resting && rigid != nullptr && !rigid->isSleeping) woken = true;
    }
    bool moved = woken || state.stillAt.size() != at.size();
    for (std::size_t i = 0; !moved && i < at.size(); ++i) {
        moved = glm::distance(at[i], state.stillAt[i]) > restDistance;
    }
    if (moved) {
        state.stillAt = std::move(at);
        state.stillFor = 0.0f;
        state.resting = false;
        return;
    }
    state.stillFor += tickSeconds;
    if (state.resting || state.stillFor < kRestWindow) return;
    for (const RagdollLink& link : state.links) {
        auto* rigid = registry.valid(link.body) ? registry.try_get<RigidBodyComponent>(link.body) : nullptr;
        const auto* transform = registry.valid(link.body) ? registry.try_get<TransformComponent>(link.body) : nullptr;
        if (rigid == nullptr || transform == nullptr) continue;
        rigid->isSleeping = true;
        rigid->velocity = glm::vec3(0.0f);
        rigid->angularVelocity = glm::vec3(0.0f);
        rigid->sleepPosition = transform->position;
    }
    state.resting = true;
}

} // namespace

void RagdollSystem::Tick(entt::registry& registry, float tickSeconds) {
    const auto* bones = std::as_const(registry).storage<RagdollBoneComponent>();
    const auto* states = std::as_const(registry).storage<RagdollStateComponent>();
    if ((bones == nullptr || bones->empty()) && (states == nullptr || states->empty())) return;

    std::vector<entt::entity> gone;
    for (const auto [body, bone] : registry.view<RagdollBoneComponent>().each()) {
        if (!registry.valid(bone.owner) || !registry.all_of<RagdollStateComponent>(bone.owner)) gone.push_back(body);
    }
    destroyBodies(registry, std::move(gone));

    std::vector<entt::entity> due;
    std::vector<entt::entity> letGo;  // partial ones, which are not frozen
    for (const auto [character, state] : registry.view<RagdollStateComponent>().each()) {
        if (state.frozen) continue;
        if (!Activation::IsActive(registry, character)) {  // its bodies would go on falling and colliding unseen
            (state.anchors.empty() ? due : letGo).push_back(character);
            continue;
        }
        if (state.blendSeconds > 0.0f) {
            state.blendFor += tickSeconds;
            // Half a tick of slack, so that adding ticks up does not leave a blend one tick short of its length.
            if (state.blendFor + 0.5f * tickSeconds >= state.blendSeconds) endBlend(registry, character, state);
        }
        if (!state.anchors.empty()) continue;  // neither put to sleep nor frozen
        const auto* authored = registry.try_get<RagdollComponent>(character);
        const RagdollComponent settings = authored != nullptr ? *authored : RagdollComponent{};
        rest(registry, state, settings.restDistance, tickSeconds);
        bool asleep = true;
        for (const RagdollLink& link : state.links) {
            const auto* rigid = registry.valid(link.body) ? registry.try_get<RigidBodyComponent>(link.body) : nullptr;
            if (rigid != nullptr && !rigid->isSleeping) asleep = false;
        }
        state.asleepFor = asleep ? state.asleepFor + tickSeconds : 0.0f;
        const float after = settings.freezeAfter;
        if (after > 0.0f && state.asleepFor >= after) due.push_back(character);
    }
    std::sort(due.begin(), due.end(), [&](entt::entity a, entt::entity b) { return EntityIds::Before(registry, a, b); });
    for (const entt::entity character : due) Freeze(registry, character);
    std::sort(letGo.begin(), letGo.end(), [&](entt::entity a, entt::entity b) { return EntityIds::Before(registry, a, b); });
    for (const entt::entity character : letGo) Deactivate(registry, character);
}

} // namespace Supersonic
