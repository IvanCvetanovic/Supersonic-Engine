#include "core/RagdollSystem.hpp"
#include "core/AssetIO.hpp"

#include "core/Activation.hpp"
#include "core/AnimationLibrary.hpp"
#include "core/EntityIds.hpp"
#include "core/Joints.hpp"
#include "core/Log.hpp"
#include "core/PhysicsSystem.hpp"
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
};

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
    if (!registry.valid(character) || registry.all_of<RagdollStateComponent>(character)) return false;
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

    const RagdollSettings* settings = registry.ctx().find<RagdollSettings>();
    const std::size_t cap = settings != nullptr ? settings->maxBodies : RagdollSettings{}.maxBodies;
    if (boneCount > cap) {
        SUPERSONIC_LOG_WARN("Ragdoll") << "No ragdoll for " << mesh->filePath << ": " << boneCount << " bodies are more than the cap of " << cap << ".";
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
                RagdollWarnings* warnings = registry.ctx().find<RagdollWarnings>();
                if (warnings == nullptr) warnings = &registry.ctx().emplace<RagdollWarnings>();
                if (!warnings->frameAnimator) {
                    warnings->frameAnimator = true;
                    SUPERSONIC_LOG_WARN("Ragdoll") << "A ragdoll of " << mesh->filePath
                                                   << " starts in the rest pose: a frame-clock animator's pose is not read. Mark the animator "
                                                      "simulated, or give the pose.";
                }
            }
        }
    }

    // Room under the cap: the oldest are frozen first.
    if (BodyCount(registry) + boneCount > cap) {
        std::vector<std::pair<std::uint64_t, entt::entity>> live;
        for (const auto [entity, state] : registry.view<RagdollStateComponent>().each()) {
            if (!state.frozen) live.emplace_back(state.serial, entity);
        }
        std::sort(live.begin(), live.end(), [&](const auto& a, const auto& b) {
            return a.first != b.first ? a.first < b.first : EntityIds::Before(registry, a.second, b.second);
        });
        for (const auto& [serial, entity] : live) {
            if (BodyCount(registry) + boneCount <= cap) break;
            Freeze(registry, entity);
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
        rigid.linearDamping = 0.05f;
        rigid.angularDamping = 0.8f;
        rigid.integrateAfterSolve = true;  // moved by what the joints and contacts left it: the joints stay far closer together
        rigid.friction = 0.7f;
        rigid.restitution = 0.0f;
        if (bone.shape == RagdollShape::Capsule) {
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
        if (const SurfaceId surface = PhysicsSystem::SurfaceOf(registry, character); surface != kDefaultSurface) {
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
        if (p < 0) continue;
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

    // Limbs do not collide with each other, nor any with the character.
    for (std::size_t i = 0; i < boneCount; ++i) {
        if (!authored.selfCollide) {
            for (std::size_t j = i + 1; j < boneCount; ++j) PhysicsSystem::IgnoreCollision(registry, bodies[i], bodies[j]);
        }
        PhysicsSystem::IgnoreCollision(registry, bodies[i], character);
    }

    if (glm::length(activation.impulse) > 0.0f) {
        if (activation.impulsePoint) {
            std::size_t nearest = 0;
            float best = 0.0f;
            for (std::size_t i = 0; i < boneCount; ++i) {
                const glm::vec3 away = centres[i] - *activation.impulsePoint;
                const float distance = glm::dot(away, away);
                if (i == 0 || distance < best) {
                    nearest = i;
                    best = distance;
                }
            }
            PhysicsSystem::AddImpulseAtPoint(registry, bodies[nearest], activation.impulse, *activation.impulsePoint);
        } else {
            PhysicsSystem::AddImpulse(registry, bodies[0], activation.impulse);
        }
    }

    RagdollStateComponent state;
    for (const auto [entity, other] : registry.view<RagdollStateComponent>().each()) state.serial = std::max(state.serial, other.serial);
    ++state.serial;
    if (auto* animator = registry.try_get<AnimatorComponent>(character)) {
        state.wasPlaying = animator->playing;
        animator->playing = false;
    }
    state.links.resize(boneCount);
    for (std::size_t i = 0; i < boneCount; ++i) {
        state.links[i].joint = joints[i];
        state.links[i].body = bodies[i];
        state.links[i].bind = inverseOr(registry.get<TransformComponent>(bodies[i]).getModelMatrix()) * world * pose[joints[i]];
    }
    state.rest.resize(jointCount);
    for (std::size_t i = 0; i < jointCount; ++i) {
        const int parent = skeleton->joints[i].parent;
        state.rest[i] = parent >= 0 ? inverseOr(pose[static_cast<std::size_t>(parent)]) * pose[i] : pose[i];
    }
    for (int up = skeleton->joints[joints[0]].parent; up >= 0; up = skeleton->joints[static_cast<std::size_t>(up)].parent) {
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

    const std::size_t count = skeleton.joints.size();
    const glm::mat4 toModel = inverseOr(TransformSystem::CurrentWorldMatrix(registry, character));
    std::vector<glm::mat4> pose(count, glm::mat4(1.0f));
    std::vector<std::uint8_t> placed(count, 0);
    for (const RagdollLink& link : state->links) {
        if (link.joint >= count || !registry.valid(link.body)) continue;
        const auto* body = registry.try_get<TransformComponent>(link.body);
        if (body == nullptr) continue;
        pose[link.joint] = toModel * body->getModelMatrix() * link.bind;
        placed[link.joint] = 1;
    }
    // Above the first bone, rigid with it.
    if (!state->links.empty() && state->links.front().joint < count && placed[state->links.front().joint] != 0) {
        const std::uint32_t root = state->links.front().joint;
        for (int up = skeleton.joints[root].parent; up >= 0; up = skeleton.joints[static_cast<std::size_t>(up)].parent) {
            const std::size_t at = static_cast<std::size_t>(up);
            if (placed[at] != 0) continue;
            pose[at] = pose[root] * state->rest[at];
            placed[at] = 1;
        }
    }
    for (std::size_t i = 0; i < count; ++i) {
        if (placed[i] != 0) continue;
        const int parent = skeleton.joints[i].parent;
        pose[i] = parent >= 0 ? pose[static_cast<std::size_t>(parent)] * state->rest[i] : state->rest[i];
    }
    out = std::move(pose);
    return true;
}

bool RagdollSystem::Deactivate(entt::registry& registry, entt::entity character) {
    if (!registry.valid(character) || !registry.all_of<RagdollStateComponent>(character)) return false;
    const bool wasPlaying = registry.get<RagdollStateComponent>(character).wasPlaying;
    destroyBodies(registry, bodiesOf(registry, character));
    registry.remove<RagdollStateComponent>(character);
    if (auto* animator = registry.try_get<AnimatorComponent>(character)) animator->playing = wasPlaying;
    return true;
}

bool RagdollSystem::Freeze(entt::registry& registry, entt::entity character) {
    if (!registry.valid(character)) return false;
    auto* state = registry.try_get<RagdollStateComponent>(character);
    if (state == nullptr || state->frozen) return false;
    std::vector<glm::mat4> pose;
    // A rig that has changed under it has no pose to keep: the bind pose, as an identity palette shows it.
    if (!ModelPose(registry, character, pose)) pose.clear();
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
    for (const auto [character, state] : registry.view<RagdollStateComponent>().each()) {
        if (state.frozen) continue;
        if (!Activation::IsActive(registry, character)) {  // its bodies would go on falling and colliding unseen
            due.push_back(character);
            continue;
        }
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
}

} // namespace Supersonic
