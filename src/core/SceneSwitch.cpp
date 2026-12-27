#include "core/SceneSwitch.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <unordered_set>
#include <vector>

#include "core/CameraFollow.hpp"
#include "core/CameraRig3D.hpp"
#include "core/Components.hpp"
#include "core/UINavigationNeighbours.hpp"
#include "core/InterpolationSystem.hpp"
#include "core/Log.hpp"
#include "core/PersistOnLoad.hpp"
#include "core/PhysicsSystem.hpp"
#include "core/RagdollSystem.hpp"
#include "core/ProjectileSystem.hpp"
#include "core/SocketSystem.hpp"
#include "core/SplineComponents.hpp"
#include "core/TransformSystem.hpp"
#include "core/InverseKinematics.hpp"
#include "core/RootMotion.hpp"

namespace Supersonic::SceneSwitch {

namespace {

// How an entity is named in a log line: its tag when it has one, else its stable id, else its slot.
std::string nameOf(const entt::registry& registry, entt::entity entity) {
    if (const auto* tag = registry.valid(entity) ? registry.try_get<TagComponent>(entity) : nullptr; tag != nullptr && !tag->tag.empty()) {
        return "'" + tag->tag + "'";
    }
    if (const EntityIds::Id id = EntityIds::Of(registry, entity); id != EntityIds::kNone) return "the entity with id " + std::to_string(id);
    return "entity #" + std::to_string(static_cast<uint32_t>(entt::to_entity(entity)));
}

// A FieldVisitor that hands every EntityRef to a callback and ignores the other kinds of field.
class ReferenceVisitor final : public FieldVisitor {
public:
    explicit ReferenceVisitor(const std::function<void(EntityRef&)>& visit) : m_visit(visit) {}
    void Bool(const char*, bool&) override {}
    void Int(const char*, int&) override {}
    void Float(const char*, float&) override {}
    void String(const char*, std::string&) override {}
    void Vec2(const char*, glm::vec2&) override {}
    void Vec3(const char*, glm::vec3&) override {}
    void Vec4(const char*, glm::vec4&) override {}
    void Entity(const char*, EntityRef& value) override { m_visit(value); }

private:
    const std::function<void(EntityRef&)>& m_visit;
};

// The entities that stay: everything that carries the tag, and every entity with such an ancestor. A walk up the parent chain from each parented
// entity, so the cost is the number of parented entities times the depth; a chain that loops (a hand-edited scene can hold a Parent ring) stops at
// the first entity it has already seen.
std::unordered_set<entt::entity> collectKept(entt::registry& registry) {
    std::unordered_set<entt::entity> kept;
    for (const entt::entity entity : registry.view<PersistOnLoadComponent>()) kept.insert(entity);
    if (kept.empty()) return kept;

    std::unordered_set<entt::entity> rejected;   // entities whose chain was walked and met no kept entity
    for (const entt::entity start : registry.view<HierarchyComponent>()) {
        if (kept.count(start) != 0 || rejected.count(start) != 0) continue;

        std::vector<entt::entity> chain;
        std::unordered_set<entt::entity> onChain;
        entt::entity cursor = start;
        bool anchored = false;
        while (cursor != entt::null && registry.valid(cursor) && onChain.insert(cursor).second) {
            if (kept.count(cursor) != 0) {
                anchored = true;
                break;
            }
            if (rejected.count(cursor) != 0) break;
            chain.push_back(cursor);
            const auto* hierarchy = registry.try_get<HierarchyComponent>(cursor);
            if (hierarchy == nullptr) break;
            cursor = hierarchy->parent;
        }
        for (const entt::entity member : chain) {
            if (anchored) kept.insert(member); else rejected.insert(member);
        }
    }
    // A ragdoll's bodies are entities of their own, not children of the character, and they go where it goes (HP8).
    for (const auto [body, bone] : registry.view<RagdollBoneComponent>().each()) {
        if (kept.count(bone.owner) != 0) kept.insert(body);
    }
    return kept;
}

// How far the 3x3 of a re-rooted entity's new transform may differ from the world placement it had, relative to the largest of that placement's terms (and 1), before the shear
// it could not keep is reported. Float error of a decomposition into Euler angles is a few parts in a million; a shear is a term of the matrix.
constexpr float kShearTolerance = 1e-3f;

// The world's pose of an entity and of every ancestor of it, written into their TransformComponents (InterpolationSystem::PutWorldPoseBack): a Switch is applied after the
// frame drew the interpolated bodies at its own alpha, and the world placement a re-root keeps is computed from those transforms. The walk is CurrentWorldMatrix's (the same
// bound, an entity met twice ends it), so what it restores is what that reads.
void putTheWorldsPoseBackAlongTheChain(entt::registry& registry, entt::entity entity) {
    constexpr size_t kMaxChain = 256;
    std::unordered_set<entt::entity> seen;
    for (entt::entity current = entity; current != entt::null && registry.valid(current) && seen.size() < kMaxChain && seen.insert(current).second;) {
        InterpolationSystem::PutWorldPoseBack(registry, current);
        const auto* hierarchy = registry.try_get<HierarchyComponent>(current);
        if (hierarchy == nullptr) break;
        current = hierarchy->parent;
    }
}

} // namespace

void ForEachReference(entt::registry& registry, entt::entity entity, const std::function<void(EntityRef&)>& visit) {
    if (auto* follow = registry.try_get<CameraFollowComponent>(entity)) visit(follow->target);
    if (auto* attach = registry.try_get<BoneAttachComponent>(entity)) visit(attach->skinned);
    if (auto* named = registry.try_get<UINavigationNeighboursComponent>(entity)) {
        visit(named->up);
        visit(named->down);
        visit(named->left);
        visit(named->right);
    }
    if (auto* projectile = registry.try_get<ProjectileComponent>(entity)) visit(projectile->owner);
    if (auto* follower = registry.try_get<PathFollowerComponent>(entity)) visit(follower->spline);
    if (auto* rig = registry.try_get<CameraRig3DComponent>(entity)) {
        visit(rig->camera);
        visit(rig->target);
        visit(rig->rail);
    }
    if (auto* motion = registry.try_get<RootMotionComponent>(entity)) visit(motion->body);
    if (auto* ik = registry.try_get<IKComponent>(entity)) {
        for (IKChain& chain : ik->chains) visit(chain.target);
    }

    ReferenceVisitor visitor(visit);
    for (const ComponentFields::Described& described : ComponentFields::All()) {
        if (described.has(registry, entity)) described.visit(registry, entity, visitor);
    }
}

Plan MakePlan(entt::registry& registry) {
    Plan plan;
    plan.kept = collectKept(registry);
    for (const entt::entity entity : plan.kept) {
        if (const EntityIds::Id id = EntityIds::Of(registry, entity); id != EntityIds::kNone) plan.reserved.insert(id);
        ForEachReference(registry, entity, [&plan](EntityRef& reference) {
            if (reference.id != EntityIds::kNone) plan.reserved.insert(reference.id);
        });
    }
    return plan;
}

void MakeRoom(entt::registry& registry, const Plan& plan) {
    // A kept entity whose parent goes becomes a root where it stands. In the registry's own order, so the log lines come in one order.
    for (const entt::entity entity : registry.view<HierarchyComponent>()) {
        if (plan.kept.count(entity) == 0) continue;
        HierarchyComponent& hierarchy = registry.get<HierarchyComponent>(entity);
        const entt::entity parent = hierarchy.parent;
        if (parent == entt::null) continue;
        if (registry.valid(parent) && plan.kept.count(parent) != 0) continue;

        // The placement it keeps is the SIMULATION's, never the picture's (review pass): the frame being loaded in has drawn every interpolated body at its alpha, and a number that
        // depends on how the frame boundary fell would be a function of the frame rate in the hashed world. What is written is then the pose the simulation continues from.
        putTheWorldsPoseBackAlongTheChain(registry, entity);
        const glm::mat4 world = TransformSystem::CurrentWorldMatrix(registry, entity);
        hierarchy.parent = entt::null;
        TransformSystem::SetWorldMatrix(registry, entity, world);
        InterpolationSystem::AdoptPose(registry, entity);
        SUPERSONIC_LOG_INFO("SceneSwitch") << nameOf(registry, entity) << " is kept and its parent is not: it is a root now, at the world placement it had." << std::endl;

        // WHAT A TRANSFORM CANNOT HOLD (review pass). A rotated child under a parent of uneven scale has a world matrix that is sheared, and a TransformComponent is a position, a
        // rotation and a scale and nothing else, so the re-root keeps the nearest one: the same rule as TransformSystem::OnParentDestroyed for any parent that is destroyed. The
        // translation is exact either way; the 3x3 is what can differ. It is said once, by name, as a warning, because the entity now looks different and the log is where a game
        // will look. Only the log: the world is the same whether or not it is written. A term that is not a number is passed over by std::max, so a world that is already NaN is not reported here (that is another bug, and not this one's to say).
        if (const auto* local = registry.try_get<TransformComponent>(entity)) {
            const glm::mat4 kept = local->getModelMatrix();
            float difference = 0.0f;
            float magnitude = 1.0f;
            for (int column = 0; column < 3; ++column) {
                for (int row = 0; row < 3; ++row) {
                    difference = std::max(difference, std::fabs(kept[column][row] - world[column][row]));
                    magnitude = std::max(magnitude, std::fabs(world[column][row]));
                }
            }
            if (!(difference <= kShearTolerance * magnitude)) {
                SUPERSONIC_LOG_WARN("SceneSwitch") << nameOf(registry, entity) << " was sheared (a rotated child of a parent that is scaled unevenly) and a transform holds no shear: it keeps the nearest position, rotation and scale,"
                                                   << " which differs from the placement it had by " << difference << " in a rotation or scale term." << std::endl;
            }
        }
    }

    // A kept joint whose other end goes lets go of it and hangs from the world anchor, as a joint with no other end does.
    for (const entt::entity entity : registry.view<JointComponent>()) {
        if (plan.kept.count(entity) == 0) continue;
        JointComponent& joint = registry.get<JointComponent>(entity);
        if (joint.connectedBody == entt::null) continue;
        if (registry.valid(joint.connectedBody) && plan.kept.count(joint.connectedBody) != 0) continue;
        SUPERSONIC_LOG_INFO("SceneSwitch") << nameOf(registry, entity) << " is kept and the body its joint was connected to is not: the joint hangs from the world anchor now."
                                           << std::endl;
        joint.connectedBody = entt::null;
    }

    // Everything else goes, one entity at a time, in the registry's own view order (collected first: a view is not walked while it is destroyed from).
    std::vector<entt::entity> doomed;
    for (const entt::entity entity : registry.view<entt::entity>()) {
        if (plan.kept.count(entity) == 0) doomed.push_back(entity);
    }
    for (const entt::entity entity : doomed) registry.destroy(entity);
}

void RewriteReferences(entt::registry& registry, const std::vector<entt::entity>& incoming,
                       const std::unordered_map<EntityIds::Id, EntityIds::Id>& renumbered) {
    if (renumbered.empty()) return;
    const std::function<void(EntityRef&)> rewrite = [&renumbered](EntityRef& reference) {
        if (const auto found = renumbered.find(reference.id); found != renumbered.end()) reference.id = found->second;
    };
    for (const entt::entity entity : incoming) ForEachReference(registry, entity, rewrite);
}

void WarnAboutCopies(const entt::registry& registry, const Plan& plan, const std::vector<entt::entity>& incoming) {
    if (plan.kept.empty()) return;
    std::unordered_set<std::string> keptNames;   // membership only
    for (const entt::entity entity : plan.kept) {
        if (const auto* tag = registry.try_get<TagComponent>(entity); tag != nullptr && !tag->tag.empty()) keptNames.insert(tag->tag);
    }
    size_t copies = 0;
    std::string first;
    for (const entt::entity entity : incoming) {
        const auto* tag = registry.try_get<TagComponent>(entity);
        if (tag == nullptr || keptNames.count(tag->tag) == 0) continue;
        if (copies++ == 0) first = tag->tag;
    }
    if (copies == 0) return;
    SUPERSONIC_LOG_WARN("SceneSwitch") << copies << (copies == 1 ? " entity of the scene carries" : " entities of the scene carry") << " the name of an entity that is kept ('" << first
                                       << "' is the first): both stay, a Switch does not de-duplicate. Destroy one, or leave it out of the scene." << std::endl;
}

std::vector<std::pair<entt::entity, entt::entity>> RagdollExclusions(const entt::registry& registry) {
    std::vector<std::pair<entt::entity, entt::entity>> pairs;
    const auto* bones = registry.storage<RagdollBoneComponent>();
    if (bones == nullptr || bones->empty()) return pairs;

    // By owner, so that a pair is asked about only within one ragdoll.
    std::unordered_map<entt::entity, std::vector<entt::entity>> ragdolls;
    for (const auto [body, bone] : registry.view<const RagdollBoneComponent>().each()) ragdolls[bone.owner].push_back(body);
    const auto hold = [&](entt::entity a, entt::entity b) {
        if (PhysicsSystem::IsCollisionIgnored(registry, a, b)) pairs.emplace_back(a, b);
    };
    for (const auto& [owner, bodies] : ragdolls) {   // the order of the walk reaches nothing: IgnoreCollision keeps the list sorted
        const std::vector<entt::entity> own = registry.valid(owner) && RagdollSystem::IsPartial(registry, owner)
                                                  ? RagdollSystem::OwnColliders(registry, owner)
                                                  : std::vector<entt::entity>{owner};
        for (std::size_t i = 0; i < bodies.size(); ++i) {
            for (std::size_t j = i + 1; j < bodies.size(); ++j) hold(bodies[i], bodies[j]);
            for (const entt::entity part : own) hold(bodies[i], part);
        }
    }
    return pairs;
}

void RestoreExclusions(entt::registry& registry, const std::vector<std::pair<entt::entity, entt::entity>>& pairs) {
    for (const auto& [a, b] : pairs) {
        if (registry.valid(a) && registry.valid(b)) PhysicsSystem::IgnoreCollision(registry, a, b);
    }
}

void CutKept(entt::registry& registry, const Plan& plan) {
    for (const entt::entity entity : plan.kept) InterpolationSystem::Snap(registry, entity);
}

} // namespace Supersonic::SceneSwitch
