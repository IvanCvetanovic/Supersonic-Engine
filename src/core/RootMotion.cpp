#include "core/RootMotion.hpp"

#include "core/Activation.hpp"
#include "core/AnimationGraphSystem.hpp"
#include "core/AnimationLibrary.hpp"
#include "core/CharacterController.hpp"
#include "core/Components.hpp"
#include "core/DetMath.hpp"
#include "core/EntityIds.hpp"
#include "core/Log.hpp"
#include "core/NavAgentSystem.hpp"
#include "core/PathFollowerSystem.hpp"
#include "core/PhysicsSettings.hpp"
#include "core/PhysicsSystem.hpp"
#include "core/RagdollSystem.hpp"
#include "core/SimAnimator.hpp"
#include "core/SocketSystem.hpp"
#include "core/TransformSystem.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <iostream>
#include <map>
#include <optional>
#include <tuple>
#include <utility>

namespace Supersonic {
namespace {

bool finite(const glm::vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

} // namespace

namespace RootMotion {

namespace {

constexpr float kTwoPi = 6.2831853071795864f;

// The model matrix of the root joint in a pose: its parents' chain, each with its pre-transform, as ComposePose multiplies them.
glm::mat4 modelOf(const Skeleton& skeleton, const std::vector<JointPose>& pose, int joint) {
    if (joint < 0) return glm::mat4(1.0f);
    const Joint& at = skeleton.joints[static_cast<std::size_t>(joint)];
    return modelOf(skeleton, pose, at.parent) * at.preTransform * AnimationSystem::LocalFromPose(pose[static_cast<std::size_t>(joint)]);
}

// The rotation part of a matrix with its scale taken off: columns of length one. A mirrored matrix keeps its mirroring, which cancels
// between two of the same rig.
glm::mat3 basisOf(const glm::mat4& m) {
    glm::mat3 out(m);
    for (int c = 0; c < 3; ++c) {
        const float length = std::sqrt(glm::dot(out[c], out[c]));
        if (length > 1.0e-12f) out[c] /= length;
    }
    return out;
}

// The turn about +Y that a rotation makes (its twist about Y), in (-pi, pi].
float yawOf(const glm::mat3& rotation) {
    glm::quat q = glm::quat_cast(rotation);
    if (q.w < 0.0f) q = -q;
    return 2.0f * DetMath::atan2(q.y, q.w);
}

// `angle`, moved by whole turns to the branch nearest `near`.
float nearestTurn(float angle, float near) { return angle + kTwoPi * std::round((near - angle) / kTwoPi); }

// The root's position and orientation at one time of the clip.
struct Root {
    glm::vec3 position{0.0f};
    glm::mat3 basis{1.0f};
};

Root rootAt(const Skeleton& skeleton, const AnimationClip& clip, const Track& track, float time) {
    std::vector<JointPose> pose;
    AnimationSystem::SamplePoseDet(skeleton, clip, time, pose, &track.needed);
    const glm::mat4 model = modelOf(skeleton, pose, static_cast<int>(track.joint));
    return Root{glm::vec3(model[3]), basisOf(model)};
}

float rawYaw(const Track& track, const glm::mat3& basis) { return yawOf(basis * glm::transpose(track.startBasis)); }

// A heading means something while the root stands within 60 degrees of how it started. Past that (a roll, a somersault, about an axis a
// little off level) the swing-twist turns all the way round in a tenth of a second, so the heading is held where it was.
constexpr float kUprightEnough = 0.5f;

bool upright(const Track& track, const glm::mat3& basis) {
    const glm::mat3 turned = basis * glm::transpose(track.startBasis);
    return turned[1][1] >= kUprightEnough;
}

} // namespace

glm::vec3 Turned(float yaw, const glm::vec3& v) {
    float s = 0.0f, c = 1.0f;
    DetMath::sincos(yaw, s, c);
    return glm::vec3(c * v.x + s * v.z, v.y, c * v.z - s * v.x);
}

glm::vec3 Apply(const Motion& motion, const glm::vec3& point) { return Turned(motion.yaw, point) + motion.offset; }

Motion Compose(const Motion& outer, const Motion& inner) {
    return Motion{outer.yaw + inner.yaw, Turned(outer.yaw, inner.offset) + outer.offset};
}

Motion Inverse(const Motion& motion) { return Motion{-motion.yaw, -Turned(-motion.yaw, motion.offset)}; }

int RootJoint(const Skeleton& skeleton, const std::string& name) {
    if (!name.empty()) return SocketSystem::FindJoint(skeleton, name);
    for (std::size_t i = 0; i < skeleton.joints.size(); ++i) {
        if (skeleton.joints[i].parent < 0) return static_cast<int>(i);
    }
    return -1;
}

Track Bake(const Skeleton& skeleton, const AnimationClip& clip, std::uint32_t joint, bool vertical, bool turn) {
    Track track;
    if (joint >= skeleton.joints.size() || !(clip.duration > 0.0f) || !std::isfinite(clip.duration)) return track;
    track.duration = clip.duration;
    track.joint = joint;
    track.vertical = vertical;
    track.turn = turn;
    track.needed.assign(skeleton.joints.size(), 0);
    for (int i = static_cast<int>(joint); i >= 0; i = skeleton.joints[static_cast<std::size_t>(i)].parent) {
        track.needed[static_cast<std::size_t>(i)] = 1;
    }

    const Root first = rootAt(skeleton, clip, track, 0.0f);
    track.start = first.position;
    track.startBasis = first.basis;

    if (turn) {
        const double wanted = std::ceil(static_cast<double>(clip.duration) * kYawSamplesPerSecond) + 1.0;
        const int count = static_cast<int>(std::clamp(wanted, static_cast<double>(kMinYawSamples), static_cast<double>(kMaxYawSamples)));
        track.yaw.resize(static_cast<std::size_t>(count));
        float previous = 0.0f;
        for (int i = 0; i < count; ++i) {
            // The last sample is the clip's end itself, which the division could miss by a bit.
            const float time = i + 1 == count ? clip.duration : clip.duration * static_cast<float>(i) / static_cast<float>(count - 1);
            if (i > 0) {
                const glm::mat3 basis = rootAt(skeleton, clip, track, time).basis;
                if (upright(track, basis)) previous = nearestTurn(rawYaw(track, basis), previous);
            }
            track.yaw[static_cast<std::size_t>(i)] = previous;
        }
    }
    track.valid = true;
    track.lap = At(skeleton, clip, track, clip.duration);
    return track;
}

Motion At(const Skeleton& skeleton, const AnimationClip& clip, const Track& track, float time) {
    Motion motion;
    if (!track.valid) return motion;
    const float within = std::clamp(time, 0.0f, track.duration);
    const Root root = rootAt(skeleton, clip, track, within);
    if (track.turn && !track.yaw.empty()) {
        const float along = within / track.duration * static_cast<float>(track.yaw.size() - 1);
        const std::size_t sample = std::min(track.yaw.size() - 1, static_cast<std::size_t>(std::max(0.0f, along)));
        motion.yaw = upright(track, root.basis) ? nearestTurn(rawYaw(track, root.basis), track.yaw[sample]) : track.yaw[sample];
    }
    // Where the start of the root has gone once turned about the origin, and what is left to get it to where the root is now.
    glm::vec3 target = root.position;
    if (!track.vertical) target.y = track.start.y;
    motion.offset = target - Turned(motion.yaw, track.start);
    return motion;
}

Motion Between(const Skeleton& skeleton, const AnimationClip& clip, const Track& track, double from, double to, bool loop) {
    Motion motion;
    if (!track.valid || !std::isfinite(from) || !std::isfinite(to)) return motion;
    const double d = static_cast<double>(track.duration);
    double lapFrom = 0.0;
    double lapTo = 0.0;
    double t0 = std::clamp(from, 0.0, d);
    double t1 = std::clamp(to, 0.0, d);
    if (loop) {
        lapFrom = std::floor(from / d);
        lapTo = std::floor(to / d);
        t0 = from - lapFrom * d;
        t1 = to - lapTo * d;
    }
    const Motion first = At(skeleton, clip, track, static_cast<float>(t0));
    const Motion second = At(skeleton, clip, track, static_cast<float>(t1));

    Motion laps;
    const double whole = std::clamp(lapTo - lapFrom, -static_cast<double>(kMaxLapsPerStretch), static_cast<double>(kMaxLapsPerStretch));
    const Motion one = whole < 0.0 ? Inverse(track.lap) : track.lap;
    for (long long i = 0; i < static_cast<long long>(std::fabs(whole)); ++i) laps = Compose(laps, one);
    return Compose(Inverse(first), Compose(laps, second));
}

void Strip(const Skeleton& skeleton, const Track& track, const Motion& motion, std::vector<JointPose>& pose) {
    if (!track.valid || track.joint >= pose.size() || track.joint >= skeleton.joints.size()) return;
    // A motion of nothing leaves the pose's bits.
    if (motion.yaw == 0.0f && motion.offset == glm::vec3(0.0f)) return;
    const Joint& joint = skeleton.joints[track.joint];
    const glm::mat4 parent = modelOf(skeleton, pose, joint.parent) * joint.preTransform;
    const Motion back = Inverse(motion);
    glm::mat4 turned = glm::mat4_cast(DetMath::angleAxis(back.yaw, glm::vec3(0.0f, 1.0f, 0.0f)));
    turned[3] = glm::vec4(back.offset, 1.0f);
    const glm::mat4 change = glm::inverse(parent) * turned * parent;
    // An armature scaled to nothing has no inverse: the pose is left as it was rather than filled with NaN.
    for (int c = 0; c < 4; ++c) {
        if (!finite(glm::vec3(change[c]))) return;
    }

    JointPose& root = pose[track.joint];
    root.translation = glm::vec3(change * glm::vec4(root.translation, 1.0f));
    root.rotation = glm::normalize(glm::quat_cast(basisOf(change)) * root.rotation);
}

} // namespace RootMotion
// ---- the system -------------------------------------------------------------------------------------------------------------------

namespace {

// The baked clips of this registry, made when first asked. They depend on the rig alone, so a cache changes nothing a run computes.
struct TrackCache {
    const AnimationLibrary* library{nullptr};
    std::map<std::tuple<std::uint32_t, std::uint32_t, std::string, std::uint32_t, bool, bool>, RootMotion::Track> tracks;
};

const RootMotion::Track& trackOf(entt::registry& registry, const AnimationLibrary& library, std::uint32_t skeletonID, const Skeleton& skeleton,
                                 const AnimationClip& clip, std::uint32_t joint, const RootMotionComponent& component) {
    TrackCache* cache = registry.ctx().find<TrackCache>();
    if (cache == nullptr) cache = &registry.ctx().emplace<TrackCache>();
    if (cache->library != &library) {
        cache->tracks.clear();
        cache->library = &library;
    }
    const auto key = std::make_tuple(skeletonID, library.GenerationOf(skeletonID), clip.name, joint, component.vertical, component.turn);
    auto found = cache->tracks.find(key);
    if (found == cache->tracks.end()) {
        found = cache->tracks.emplace(key, RootMotion::Bake(skeleton, clip, joint, component.vertical, component.turn)).first;
    }
    return found->second;
}

bool graphDriven(const entt::registry& registry, entt::entity entity) {
    const auto* graph = registry.try_get<AnimationGraphComponent>(entity);
    return graph != nullptr && !graph->graphPath.empty();
}

// The component of an entity whose pose root motion takes its root out of: a simulated animator posed by its clip, or by its graph when
// the component reads the graph.
const RootMotionComponent* drives(const entt::registry& registry, entt::entity entity) {
    const auto* component = registry.try_get<RootMotionComponent>(entity);
    if (component == nullptr) return nullptr;
    const auto* animator = registry.try_get<AnimatorComponent>(entity);
    return animator != nullptr && animator->simulated && (component->fromGraph || !graphDriven(registry, entity)) ? component : nullptr;
}

void warnOnce(RootMotionComponent& component, const char* text) {
    if (component.warned) return;
    component.warned = true;
    SUPERSONIC_LOG_WARN("RootMotion") << text << std::endl;
}

entt::entity bodyOf(const entt::registry& registry, entt::entity entity, const RootMotionComponent& component) {
    if (component.body.id != EntityIds::kNone) return component.body.Resolve(registry);
    const auto* hierarchy = registry.try_get<HierarchyComponent>(entity);
    if (hierarchy != nullptr && hierarchy->parent != entt::null && registry.valid(hierarchy->parent)) return hierarchy->parent;
    return entity;
}

// The motion the graph's last step made (HP13): every clip it sampled over the stretch of its clock, mixed as the pose is. A graph that
// cannot be read, and a step that did not happen (paused, switched off), move nothing.
RootMotion::Motion graphMotionOf(entt::registry& registry, const AnimationLibrary& library, std::uint32_t skeletonID, const Skeleton& skeleton,
                                 const AnimationGraphComponent& driven, std::uint32_t joint, const RootMotionComponent& component) {
    RootMotion::Motion motion;
    const AnimationGraph* graph = AnimationGraphLibrary::For(registry).Acquire(driven.graphPath);
    const std::vector<AnimationClip>* clips = library.GetClips(skeletonID);
    if (graph == nullptr || clips == nullptr || driven.moved.empty()) return motion;
    const AnimationGraphSystem::ClipTravel travel = [&](const AnimationClip& clip, double from, double to, bool loop, float& yaw,
                                                        glm::vec3& offset) {
        if (!(clip.duration > 0.0f)) return;
        const RootMotion::Track& track = trackOf(registry, library, skeletonID, skeleton, clip, joint, component);
        const RootMotion::Motion made = RootMotion::Between(skeleton, clip, track, from, to, loop);
        yaw = made.yaw;
        offset = made.offset;
    };
    AnimationGraphSystem::Travel(*graph, skeleton, *clips, driven, joint, travel, motion.yaw, motion.offset);
    return motion;
}

// The motion of the clip over what the last tick moved its clock, in the model's space: a motion of nothing when it did not move, and
// no motion at all for an animator root motion does not read (none, on the frame clock, driven by a graph the component does not read,
// a rig or joint that is not there) - that one's body is the game's, and is not moved, fallen or written.
std::optional<RootMotion::Motion> motionOf(entt::registry& registry, AnimationLibrary* library, entt::entity entity,
                                           RootMotionComponent& component) {
    const RootMotion::Motion nothing;
    const auto* animator = registry.try_get<AnimatorComponent>(entity);
    if (animator == nullptr || !animator->simulated) {
        warnOnce(component, "Root motion needs a simulated animator (AnimatorComponent::simulated); this entity has none.");
        return std::nullopt;
    }
    const bool fromGraph = graphDriven(registry, entity);
    if (fromGraph && !component.fromGraph) {
        warnOnce(component, "An animator a graph drives gives no root motion unless the component reads the graph (FromGraph).");
        return std::nullopt;
    }
    // A character blending into a whole ragdoll plays on, and is not walked: its body is the ragdoll's, as with the animator stopped.
    if (const auto* ragdoll = registry.try_get<RagdollStateComponent>(entity);
        ragdoll != nullptr && ragdoll->blendSeconds > 0.0f && ragdoll->anchors.empty()) {
        return nothing;
    }
    const auto* mesh = registry.try_get<MeshComponent>(entity);
    if (mesh == nullptr || library == nullptr) return std::nullopt;
    const std::uint32_t id = library->Acquire(mesh->filePath);
    const Skeleton* skeleton = library->GetSkeleton(id);
    if (skeleton == nullptr || skeleton->empty()) return std::nullopt;
    const int joint = RootMotion::RootJoint(*skeleton, component.joint);
    if (joint < 0) {
        warnOnce(component, "Root motion names a joint the rig does not have.");
        return std::nullopt;
    }
    if (fromGraph) {
        return graphMotionOf(registry, *library, id, *skeleton, registry.get<AnimationGraphComponent>(entity),
                             static_cast<std::uint32_t>(joint), component);
    }
    const auto* state = registry.try_get<SimAnimatorComponent>(entity);
    if (state == nullptr || state->stepSeconds == 0.0f) return nothing;
    const AnimationClip* clip = library->FindClip(id, animator->activeClip);
    if (clip == nullptr || !(clip->duration > 0.0f)) return nothing;
    const AnimationClip* outgoing = nullptr;
    if (animator->blendRemaining > 0.0f && animator->blendTotal > 0.0f) outgoing = library->FindClip(id, animator->blendFromClip);
    const float outgoingDuration = outgoing != nullptr ? outgoing->duration : 0.0f;
    const SimAnimationSystem::TickSpan span = SimAnimationSystem::LastSpan(*state, clip->duration, outgoingDuration, animator->loop);

    const RootMotion::Track& track =
        trackOf(registry, *library, id, *skeleton, *clip, static_cast<std::uint32_t>(joint), component);
    RootMotion::Motion motion = RootMotion::Between(*skeleton, *clip, track, span.from, span.to, animator->loop);
    if (outgoing != nullptr && outgoing->duration > 0.0f) {
        // The cross-fade's weight, the one the pose is blended by.
        const float weight = std::clamp(1.0f - (animator->blendRemaining / animator->blendTotal), 0.0f, 1.0f);
        const RootMotion::Track& old =
            trackOf(registry, *library, id, *skeleton, *outgoing, static_cast<std::uint32_t>(joint), component);
        const RootMotion::Motion fading =
            RootMotion::Between(*skeleton, *outgoing, old, span.outgoingFrom, span.outgoingTo, animator->loop);
        motion.yaw = fading.yaw + (motion.yaw - fading.yaw) * weight;
        motion.offset = fading.offset + (motion.offset - fading.offset) * weight;
    }
    return motion;
}

// The body's heading turned by `turn` about +Y, the way the clip turned whichever way its Euler angles write it. A rotation with no
// pitch is turned by adding to its yaw, which is exact. One with a pitch is composed as matrices: TransformComponent::EulerFromRotation
// (physics, the gizmo) writes a yaw past a right angle as a pitch and a roll of pi, and adding to the middle angle of that turns the
// body the other way. A body that stands level is written as a heading alone, which stays exact near a right angle.
void turnBody(TransformComponent& transform, float turn) {
    if (turn == 0.0f) return;
    if (transform.rotation.x == 0.0f) {
        transform.rotation.y += turn;
        return;
    }
    float s = 0.0f, c = 1.0f;
    DetMath::sincos(turn, s, c);
    const glm::mat3 about(glm::vec3(c, 0.0f, -s), glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(s, 0.0f, c));
    const glm::mat3 turned = about * transform.getRotationMatrix();
    constexpr float kLevel = 1.0e-5f;
    if (turned[1][1] > 0.0f && std::fabs(turned[1][0]) < kLevel && std::fabs(turned[1][2]) < kLevel) {
        transform.rotation = glm::vec3(0.0f, DetMath::atan2(turned[2][0], turned[2][2]), 0.0f);
        return;
    }
    transform.rotation = TransformComponent::EulerFromRotation(turned);
}

// Who places `body` instead of root motion. THE PRECEDENCE IS PathFollower, then NavAgent, then root motion: a follower (HU8) with a
// path writes the position every tick, a finished or a still one too (the test PathFollowerSystem makes for itself), and an agent's (HS5)
// unit is the agent's with an order or without.
enum class Holder { None, Follower, Agent };

Holder holderOf(const entt::registry& registry, entt::entity body) {
    if (registry.all_of<PathFollowerComponent>(body) && !PathFollowerSystem::PathOf(registry, body).Empty()) return Holder::Follower;
    return registry.all_of<NavAgentComponent>(body) ? Holder::Agent : Holder::None;
}

// Takes back the velocity root motion gave `body`, once it moves it no further. Another writer's velocity is not touched.
void release(entt::registry& registry, entt::entity body, RootMotionComponent& component) {
    if (component.givenVelocity == glm::vec3(0.0f)) return;
    if (body != entt::null) {
        auto* rigid = registry.try_get<RigidBodyComponent>(body);
        if (rigid != nullptr && rigid->isKinematic && rigid->velocity == component.givenVelocity) rigid->velocity = glm::vec3(0.0f);
    }
    component.givenVelocity = glm::vec3(0.0f);
}

// Moves the body by the tick's motion. True when it wrote the body's velocity, which is then remembered to be taken back.
bool moveBody(entt::registry& registry, entt::entity body, RootMotionComponent& component, const glm::vec3& delta, float turn,
              float tickSeconds) {
    const auto remember = [&registry, body, &component] {
        const auto* rigid = registry.try_get<RigidBodyComponent>(body);
        component.givenVelocity = rigid != nullptr ? rigid->velocity : glm::vec3(0.0f);
        return true;
    };
    if (const auto* controller = registry.try_get<CharacterControllerComponent>(body)) {
        const float length = glm::length(controller->up);
        const glm::vec3 up = std::isfinite(length) && length > 1.0e-6f ? controller->up / length : glm::vec3(0.0f, 1.0f, 0.0f);
        const float before = component.verticalSpeed;
        if (component.useGravity) {
            const auto* physics = registry.ctx().find<PhysicsSettings>();
            const glm::vec3 gravity = physics != nullptr ? physics->gravity : PhysicsSettings{}.gravity;
            const auto* rigid = registry.try_get<RigidBodyComponent>(body);
            component.verticalSpeed += glm::dot(gravity, up) * (rigid != nullptr ? rigid->gravityScale : 1.0f) * tickSeconds;
        }
        const glm::vec3 velocity = delta / tickSeconds + up * component.verticalSpeed;
        const CharacterMoveResult result = CharacterController::Move(registry, body, velocity, tickSeconds);
        if (result.refused) {
            component.verticalSpeed = before;
            return false;
        }
        const CharacterControllerComponent::State& state = registry.get<CharacterControllerComponent>(body).state;
        if (component.useGravity && ((state.grounded && component.verticalSpeed <= 0.0f) || (state.onCeiling && component.verticalSpeed > 0.0f))) {
            component.verticalSpeed = 0.0f;
        }
        if (auto* transform = registry.try_get<TransformComponent>(body)) turnBody(*transform, turn);
        return remember();
    }

    if (delta == glm::vec3(0.0f) && turn == 0.0f) return false;
    auto* transform = registry.try_get<TransformComponent>(body);
    if (transform == nullptr) return false;
    const auto* hierarchy = registry.try_get<HierarchyComponent>(body);
    const bool parented = hierarchy != nullptr && hierarchy->parent != entt::null && registry.valid(hierarchy->parent);
    // The world's displacement in the parent's frame, by the parent's own matrix: the matrix the last transform pass left is a tick or a
    // frame old, or not there yet, and PhysicsSystem::MoveKinematic reads that one.
    const auto inParent = [&registry, hierarchy, parented](const glm::vec3& world) {
        if (!parented) return world;
        const glm::mat3 parent(TransformSystem::CurrentWorldMatrix(registry, hierarchy->parent));
        const glm::vec3 local = glm::inverse(parent) * world;
        return finite(local) ? local : glm::vec3(0.0f);   // a parent scaled to nothing has no frame
    };
    bool written = false;
    if (auto* rigid = registry.try_get<RigidBodyComponent>(body)) {
        if (!rigid->isKinematic) {
            warnOnce(component, "Root motion does not move a dynamic body; make it kinematic or give it a character controller.");
            return false;
        }
        // Moved as MoveKinematic moves one, so that what stands on it is carried.
        if (parented) {
            transform->position += inParent(delta);
            rigid->velocity = delta / tickSeconds;
            written = true;
        } else {
            const glm::vec3 at = glm::vec3(TransformSystem::CurrentWorldMatrix(registry, body)[3]);
            written = PhysicsSystem::MoveKinematic(registry, body, at + delta, tickSeconds);
        }
    } else {
        transform->position += inParent(delta);
    }
    turnBody(registry.get<TransformComponent>(body), turn);
    return written ? remember() : false;
}

} // namespace

void RootMotionSystem::Tick(entt::registry& registry, float tickSeconds) {
    // A registry with no root motion is not touched, not even by the storage a view would make.
    const auto* storage = std::as_const(registry).storage<RootMotionComponent>();
    if (storage == nullptr || storage->empty() || !(tickSeconds > 0.0f)) return;

    std::vector<entt::entity> order;
    for (const entt::entity entity : registry.view<RootMotionComponent>()) order.push_back(entity);
    std::sort(order.begin(), order.end(),
              [&registry](entt::entity a, entt::entity b) { return EntityIds::Before(registry, a, b); });

    AnimationLibrary* const* published = registry.ctx().find<AnimationLibrary*>();
    AnimationLibrary* library = published != nullptr ? *published : nullptr;
    const bool anyInactive = Activation::Any(registry);

    for (const entt::entity entity : order) {
        RootMotionComponent& component = registry.get<RootMotionComponent>(entity);
        component.motion = glm::vec3(0.0f);
        component.turned = 0.0f;
        const entt::entity body = bodyOf(registry, entity, component);
        if (anyInactive && !Activation::IsActive(registry, entity)) {
            release(registry, body, component);
            continue;
        }

        const std::optional<RootMotion::Motion> read = motionOf(registry, library, entity, component);
        if (body == entt::null) {
            warnOnce(component, "Root motion names a body that is not there.");
            release(registry, body, component);
            continue;
        }
        if (!read) {
            release(registry, body, component);
            continue;
        }
        const RootMotion::Motion& motion = *read;

        glm::vec3 delta(0.0f);
        float turn = 0.0f;
        // A model scaled to nothing on an axis has no frame to read the motion in: nothing is moved.
        const bool moving = motion.yaw != 0.0f || motion.offset != glm::vec3(0.0f);
        if (moving && std::fabs(glm::determinant(glm::mat3(TransformSystem::CurrentWorldMatrix(registry, entity)))) > 1.0e-12f) {
            // The motion is one of the model's space; the body goes to where it is once the model has made it.
            const glm::mat4 world = TransformSystem::CurrentWorldMatrix(registry, entity);
            const glm::vec3 at = glm::vec3(TransformSystem::CurrentWorldMatrix(registry, body)[3]);
            const glm::vec3 local = glm::vec3(glm::inverse(world) * glm::vec4(at, 1.0f));
            const glm::mat3 basis(world);
            delta = basis * (RootMotion::Apply(motion, local) - local);
            turn = glm::determinant(basis) < 0.0f ? -motion.yaw : motion.yaw;
        }
        component.motion = delta;
        component.turned = turn;
        const Holder holder = holderOf(registry, body);
        if (holder != Holder::None) {
            // The clip is posed in place and the body is the other system's: nothing is written to it, and no fall gathers meanwhile. A
            // follower has written the velocity itself already this tick, so ours is only forgotten; an agent writes none, so ours is
            // taken back.
            component.verticalSpeed = 0.0f;
            if (holder == Holder::Follower) component.givenVelocity = glm::vec3(0.0f);
            release(registry, body, component);
            continue;
        }
        if (!component.apply || !moveBody(registry, body, component, delta, turn, tickSeconds)) release(registry, body, component);
    }
}

void RootMotionSystem::Hold(entt::registry& registry) {
    const auto* storage = std::as_const(registry).storage<RootMotionComponent>();
    if (storage == nullptr || storage->empty()) return;
    for (auto [entity, component] : registry.view<RootMotionComponent>().each()) {
        component.motion = glm::vec3(0.0f);
        component.turned = 0.0f;
    }
}

void RootMotionSystem::PoseInPlace(entt::registry& registry, const AnimationLibrary& library, entt::entity entity, std::uint32_t skeletonID,
                                   const AnimationClip& clip, float time, std::vector<JointPose>& pose) {
    const RootMotionComponent* component = drives(registry, entity);
    if (component == nullptr) return;
    const Skeleton* skeleton = library.GetSkeleton(skeletonID);
    if (skeleton == nullptr) return;
    const int joint = RootMotion::RootJoint(*skeleton, component->joint);
    if (joint < 0) return;
    const RootMotion::Track& track =
        trackOf(registry, library, skeletonID, *skeleton, clip, static_cast<std::uint32_t>(joint), *component);
    RootMotion::Strip(*skeleton, track, RootMotion::At(*skeleton, clip, track, time), pose);
}

} // namespace Supersonic
