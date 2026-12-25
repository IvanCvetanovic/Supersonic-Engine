#include "core/SocketSystem.hpp"

#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <unordered_set>

#include "core/Activation.hpp"
#include "core/AnimationSystem.hpp"
#include "core/Components.hpp"
#include "core/InverseKinematics.hpp"
#include "core/Log.hpp"
#include "core/TransformSystem.hpp"

namespace Supersonic {
namespace {

// What a pass keeps between frames, in the registry's context (made by the first pass that has a socket to place).
struct SocketState {
    struct Saved {
        entt::entity entity;
        glm::mat4 matrix;
    };
    // The world matrices the last Apply replaced, as they were.
    std::vector<Saved> saved;

    // A joint name's index in its skeleton, per attached entity, valid for one (skeleton, generation, name).
    struct JointCache {
        uint32_t skeleton{0};
        uint32_t generation{0};
        std::string joint;
        int index{-1};
    };
    std::unordered_map<entt::entity, JointCache> joints;

    // Attached entities whose failure has been logged, so a socket that cannot be placed says so once and not sixty times a second.
    std::unordered_set<entt::entity> reported;

    // The joints a query asked for that a rig does not have, "<skeleton id>/<name>", so a mistyped one is named once (HK2).
    std::unordered_set<std::string> missingJoints;
};

// The longest chain of attachments that depend on one another that one pass follows (a prop on a prop on a prop ...). A longer
// one is treated as a cycle: nothing real is deeper, and the bound keeps the recursion shallow.
constexpr size_t kMaxChain = 64;

bool finite(const glm::mat4& m) {
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r)
            if (!std::isfinite(m[c][r])) return false;
    return true;
}

struct Item {
    entt::entity entity{entt::null};
    entt::entity target{entt::null};
    glm::mat4 joint{1.0f};
    glm::mat4 offset{1.0f};
    int dependsOn{-1};   // the item that places the target (or an ancestor of it), or -1
    uint8_t state{0};    // 0 not visited, 1 on the path, 2 ordered, 3 failed
};

// The entity an attachment follows: the one it names by id, else its hierarchy parent, else null. Apply and the queries of HK2 agree on it.
entt::entity targetOf(const entt::registry& registry, entt::entity entity, const BoneAttachComponent& attach) {
    if (attach.skinned.id != EntityIds::kNone) return attach.skinned.Resolve(registry);
    if (const auto* hierarchy = registry.try_get<HierarchyComponent>(entity)) return hierarchy->parent;
    return entt::null;
}

// The world matrix `entity` will have once the sockets above it are placed with the last evaluated pose, or nothing when neither it nor what
// it hangs under rides a socket that can be placed (HK2). The nearest placeable socket wins and what hangs between it and `entity` is composed
// onto it as Apply composes it; an attachment that cannot be placed is an ordinary child. `path` holds the sockets being placed, so a cycle of
// them (or a chain past the bound) sets `cycle` and answers nothing.
std::optional<glm::mat4> socketedWorld(const entt::registry& registry, const AnimationLibrary& library, entt::entity entity, bool anyInactive,
                                       std::vector<entt::entity>& path, bool& cycle, const SocketSystem::LivePose* live);

// The matrix the socket of `prop` places it at, or nothing when it cannot be placed.
std::optional<glm::mat4> placedSocket(const entt::registry& registry, const AnimationLibrary& library, entt::entity prop,
                                      const BoneAttachComponent& attach, bool anyInactive, std::vector<entt::entity>& path, bool& cycle,
                                      const SocketSystem::LivePose* live) {
    if (std::find(path.begin(), path.end(), prop) != path.end() || path.size() >= kMaxChain) {
        cycle = true;
        return std::nullopt;
    }
    if (anyInactive && !Activation::IsActive(registry, prop)) return std::nullopt;
    const entt::entity target = targetOf(registry, prop, attach);
    if (target == entt::null || !registry.valid(target)) return std::nullopt;
    if (anyInactive && !Activation::IsActive(registry, target)) return std::nullopt;
    const bool beingPosed = live != nullptr && live->entity == target && live->skeleton != nullptr && live->pose != nullptr;
    const auto* skin = registry.try_get<SkinnedMeshComponent>(target);
    if (skin == nullptr) return std::nullopt;
    const Skeleton* skeleton = beingPosed ? live->skeleton : library.GetSkeleton(skin->skeletonID);
    if (skeleton == nullptr || (!beingPosed && skin->jointMatrices.size() != skeleton->joints.size())) return std::nullopt;
    // The prop needs only a transform: one a tick made this frame has no world matrix yet, and its place is the joint's, not its own. The
    // entity it follows has a pose, so it has been through the transform pass.
    if (!registry.all_of<TransformComponent>(prop) || !registry.all_of<WorldTransformComponent>(target)) return std::nullopt;
    const int joint = SocketSystem::FindJoint(*skeleton, attach.joint);
    if (joint < 0) return std::nullopt;

    path.push_back(prop);
    const std::optional<glm::mat4> ridden = socketedWorld(registry, library, target, anyInactive, path, cycle, live);
    path.pop_back();
    if (cycle) return std::nullopt;
    const glm::mat4 base = ridden ? *ridden : registry.get<WorldTransformComponent>(target).matrix;
    const glm::mat4 jointModel = beingPosed ? InverseKinematics::ModelOf(*skeleton, *live->pose, joint)
                                            : AnimationSystem::JointModelMatrix(*skeleton, skin->jointMatrices, static_cast<size_t>(joint));
    const glm::mat4 placed = base * jointModel * SocketSystem::OffsetMatrix(attach);
    if (!finite(placed)) return std::nullopt;
    return placed;
}

std::optional<glm::mat4> socketedWorld(const entt::registry& registry, const AnimationLibrary& library, entt::entity entity, bool anyInactive,
                                       std::vector<entt::entity>& path, bool& cycle, const SocketSystem::LivePose* live) {
    std::vector<entt::entity> below;   // what hangs between `entity` (included) and the socket, nearest the socket last
    entt::entity current = entity;
    for (size_t depth = 0; depth <= kMaxChain && current != entt::null && registry.valid(current); ++depth) {
        if (const auto* attach = registry.try_get<BoneAttachComponent>(current)) {
            std::optional<glm::mat4> placed = placedSocket(registry, library, current, *attach, anyInactive, path, cycle, live);
            if (cycle) return std::nullopt;
            if (placed) {
                glm::mat4 world = *placed;
                for (auto it = below.rbegin(); it != below.rend(); ++it) world = world * registry.get<TransformComponent>(*it).getModelMatrix();
                return world;
            }
        }
        const auto* hierarchy = registry.try_get<HierarchyComponent>(current);
        // By its transform and not its world matrix, which what a tick made this frame does not have yet.
        if (hierarchy == nullptr || hierarchy->parent == entt::null || !registry.all_of<TransformComponent>(current)) break;
        below.push_back(current);
        current = hierarchy->parent;
    }
    return std::nullopt;
}

// The joint index of a query, or -1 after naming what is not there once (`what` is the name or the number asked for).
void reportMissingJoint(entt::registry& registry, uint32_t skeletonID, const std::string& what) {
    SocketState* state = registry.ctx().find<SocketState>();
    if (state == nullptr) state = &registry.ctx().emplace<SocketState>();
    if (!state->missingJoints.insert(std::to_string(skeletonID) + "/" + what).second) return;
    SUPERSONIC_LOG_WARN("SocketSystem") << "No joint " << what << " in the skeleton asked for; the query answers nothing." << std::endl;
}

// A query's rig: the skinned entity, its pose and its skeleton, or null when there is none to read.
struct QueriedRig {
    const SkinnedMeshComponent* skin{nullptr};
    const Skeleton* skeleton{nullptr};
};

QueriedRig queriedRig(const entt::registry& registry, const AnimationLibrary& library, entt::entity entity) {
    QueriedRig rig;
    if (entity == entt::null || !registry.valid(entity)) return rig;
    if (Activation::Any(registry) && !Activation::IsActive(registry, entity)) return rig;
    rig.skin = registry.try_get<SkinnedMeshComponent>(entity);
    if (rig.skin == nullptr) return rig;
    rig.skeleton = library.GetSkeleton(rig.skin->skeletonID);
    if (rig.skeleton != nullptr && rig.skin->jointMatrices.size() != rig.skeleton->joints.size()) rig.skeleton = nullptr;   // no pose yet
    return rig;
}

// The world matrix of a query's joint, which is in range.
std::optional<glm::mat4> jointWorldOf(const entt::registry& registry, const AnimationLibrary& library, entt::entity entity,
                                      const QueriedRig& rig, size_t joint, const glm::mat4& offset) {
    std::vector<entt::entity> path;
    bool cycle = false;
    const std::optional<glm::mat4> ridden = socketedWorld(registry, library, entity, Activation::Any(registry), path, cycle, nullptr);
    const glm::mat4 base = ridden ? *ridden : TransformSystem::GetWorldMatrix(registry, entity);
    const glm::mat4 world = base * AnimationSystem::JointModelMatrix(*rig.skeleton, rig.skin->jointMatrices, joint) * offset;
    if (!finite(world)) return std::nullopt;
    return world;
}

// The rigs the app published for its layers (const AnimationLibrary* in the registry's context), or none.
const AnimationLibrary* publishedRigs(const entt::registry& registry) {
    const AnimationLibrary* const* library = registry.ctx().find<const AnimationLibrary*>();
    return library != nullptr ? *library : nullptr;
}

} // namespace

glm::mat4 SocketSystem::OffsetMatrix(const BoneAttachComponent& attach) {
    TransformComponent offset;
    offset.position = attach.offsetPosition;
    offset.rotation = attach.offsetRotation;
    offset.scale = attach.offsetScale;
    return offset.getModelMatrix();
}

int SocketSystem::FindJoint(const Skeleton& skeleton, const std::string& name) {
    if (name.empty()) return -1;
    for (size_t i = 0; i < skeleton.joints.size(); ++i) {
        if (skeleton.joints[i].name == name) return static_cast<int>(i);
    }
    return -1;
}

SocketSystem::JointChoice SocketSystem::DescribeJoint(const Skeleton& skeleton, size_t index) {
    JointChoice choice;
    if (index >= skeleton.joints.size()) {
        choice.label = "(no joint " + std::to_string(index) + ")";
        return choice;
    }
    const std::string& name = skeleton.joints[index].name;
    const int first = FindJoint(skeleton, name);
    if (name.empty()) {
        choice.label = "(unnamed joint " + std::to_string(index) + ")";
    } else if (first == static_cast<int>(index)) {
        choice.label = name;
        choice.targetable = true;
    } else {
        // `first` is not -1 here: a non-empty name finds the joint it was read from, at the latest.
        choice.label = name + " (joint " + std::to_string(index) + ", the same name as joint " + std::to_string(first) + ")";
    }
    return choice;
}

SocketResult SocketSystem::Apply(entt::registry& registry, const AnimationLibrary& library) {
    SocketResult result;

    SocketState* state = registry.ctx().find<SocketState>();
    // Whatever the last pass saved is of no use now: the frame's transform passes have rewritten every matrix since (and Restore
    // put back what the tick needed to read). Dropped, not applied: applying it would write last frame's matrices over this one's.
    if (state != nullptr) state->saved.clear();

    auto attachments = registry.view<BoneAttachComponent>();
    if (attachments.begin() == attachments.end()) return result;
    if (state == nullptr) state = &registry.ctx().emplace<SocketState>();

    // Entries for entities that are gone, or no longer attached, are forgotten.
    for (auto it = state->joints.begin(); it != state->joints.end();) {
        it = (!registry.valid(it->first) || !registry.all_of<BoneAttachComponent>(it->first)) ? state->joints.erase(it) : std::next(it);
    }
    for (auto it = state->reported.begin(); it != state->reported.end();) {
        it = (!registry.valid(*it) || !registry.all_of<BoneAttachComponent>(*it)) ? state->reported.erase(it) : std::next(it);
    }

    const bool anyInactive = Activation::Any(registry);

    const auto unresolved = [&](entt::entity entity, const std::string& why) {
        ++result.unresolved;
        if (state->reported.insert(entity).second) {
            const auto* tag = registry.try_get<TagComponent>(entity);
            SUPERSONIC_LOG_WARN("SocketSystem") << "'" << (tag ? tag->tag : std::string("(unnamed)")) << "' cannot be attached: " << why
                                                << "; it stays where its transform puts it." << std::endl;
        }
    };

    // 1. Who can be placed, and where their joints are.
    std::vector<Item> items;
    for (const entt::entity entity : attachments) {
        if (anyInactive && !Activation::IsActive(registry, entity)) continue; // nothing is drawn from it
        const BoneAttachComponent& attach = attachments.get<BoneAttachComponent>(entity);

        const entt::entity target = targetOf(registry, entity, attach);
        if (target == entt::null || !registry.valid(target)) { unresolved(entity, "it has no skinned entity to follow"); continue; }
        if (anyInactive && !Activation::IsActive(registry, target)) { unresolved(entity, "the entity it follows is switched off"); continue; }
        const auto* skin = registry.try_get<SkinnedMeshComponent>(target);
        if (skin == nullptr) { unresolved(entity, "the entity it follows has no skeleton"); continue; }
        const Skeleton* skeleton = library.GetSkeleton(skin->skeletonID);
        if (skeleton == nullptr || skin->jointMatrices.size() != skeleton->joints.size()) { unresolved(entity, "the entity it follows has no pose yet"); continue; }
        if (!registry.all_of<WorldTransformComponent>(entity) || !registry.all_of<WorldTransformComponent>(target)) { unresolved(entity, "it or the entity it follows has no transform"); continue; }

        const uint32_t generation = library.GenerationOf(skin->skeletonID);
        SocketState::JointCache& cache = state->joints[entity];
        if (cache.skeleton != skin->skeletonID || cache.generation != generation || cache.joint != attach.joint) {
            cache.skeleton = skin->skeletonID;
            cache.generation = generation;
            cache.joint = attach.joint;
            cache.index = FindJoint(*skeleton, attach.joint);
        }
        if (cache.index < 0) { unresolved(entity, "the skeleton has no joint named '" + attach.joint + "'"); continue; }

        Item item;
        item.entity = entity;
        item.target = target;
        item.joint = AnimationSystem::JointModelMatrix(*skeleton, skin->jointMatrices, static_cast<size_t>(cache.index));
        item.offset = OffsetMatrix(attach);
        if (!finite(item.joint) || !finite(item.offset)) { unresolved(entity, "its joint or its offset makes no matrix"); continue; }
        state->reported.erase(entity);
        items.push_back(item);
    }
    if (items.empty()) return result;

    // 2. Who must be placed before whom: an item is placed after the item that places its target or an ancestor of it.
    std::unordered_map<entt::entity, int> indexOf;
    for (size_t i = 0; i < items.size(); ++i) indexOf.emplace(items[i].entity, static_cast<int>(i));
    for (size_t i = 0; i < items.size(); ++i) {
        entt::entity at = items[i].target;
        for (size_t depth = 0; depth <= kMaxChain && at != entt::null && registry.valid(at); ++depth) {
            if (const auto found = indexOf.find(at); found != indexOf.end()) {
                items[i].dependsOn = found->second;
                break;
            }
            const auto* hierarchy = registry.try_get<HierarchyComponent>(at);
            at = hierarchy ? hierarchy->parent : entt::null;
        }
    }

    // Depth first, dependencies before the items that need them; a cycle (including an item that follows its own descendant)
    // fails every item on it, and an item that depends on a failed one is still placed against the matrix it was left with.
    std::vector<int> order;
    std::vector<int> path;
    const auto visit = [&](auto&& self, int i) -> void {
        if (items[static_cast<size_t>(i)].state != 0) return;
        items[static_cast<size_t>(i)].state = 1;
        path.push_back(i);
        const int dependency = items[static_cast<size_t>(i)].dependsOn;
        if (dependency >= 0) {
            if (items[static_cast<size_t>(dependency)].state == 1) {
                for (size_t k = static_cast<size_t>(std::find(path.begin(), path.end(), dependency) - path.begin()); k < path.size(); ++k) {
                    items[static_cast<size_t>(path[k])].state = 3;
                }
            } else if (path.size() >= kMaxChain) {
                items[static_cast<size_t>(i)].state = 3;
            } else {
                self(self, dependency);
            }
        }
        if (items[static_cast<size_t>(i)].state == 1) {
            items[static_cast<size_t>(i)].state = 2;
            order.push_back(i);
        }
        path.pop_back();
    };
    for (size_t i = 0; i < items.size(); ++i) visit(visit, static_cast<int>(i));
    for (const Item& item : items) {
        if (item.state == 3) unresolved(item.entity, "it is part of a cycle of sockets, or a chain of them too long to follow");
    }

    // 3. Place them, each with what hangs under it.
    std::unordered_map<entt::entity, std::vector<entt::entity>> children;
    bool childrenBuilt = false;
    std::vector<entt::entity> stack;
    for (const int i : order) {
        const Item& item = items[static_cast<size_t>(i)];
        auto& world = registry.get<WorldTransformComponent>(item.entity);
        const glm::mat4 placed = registry.get<WorldTransformComponent>(item.target).matrix * item.joint * item.offset;
        if (!finite(placed)) { unresolved(item.entity, "the matrix it would have is not a number"); continue; }
        state->saved.push_back({item.entity, world.matrix});
        world.matrix = placed;
        ++result.attached;

        if (!childrenBuilt) {
            for (const entt::entity entity : registry.view<HierarchyComponent>()) {
                const entt::entity parent = registry.get<HierarchyComponent>(entity).parent;
                if (parent != entt::null) children[parent].push_back(entity);
            }
            childrenBuilt = true;
        }
        // What hangs under it follows, as the transform pass would have placed it under the new matrix. A child with a socket of
        // its own that can be placed is left to that socket (and its subtree with it); everything else, an attachment that failed
        // included, is an ordinary child.
        stack.assign(1, item.entity);
        while (!stack.empty()) {
            const entt::entity parent = stack.back();
            stack.pop_back();
            const auto found = children.find(parent);
            if (found == children.end()) continue;
            for (const entt::entity child : found->second) {
                if (const auto own = indexOf.find(child); own != indexOf.end() && items[static_cast<size_t>(own->second)].state != 3) continue;
                if (!registry.all_of<TransformComponent, WorldTransformComponent>(child)) continue;
                auto& childWorld = registry.get<WorldTransformComponent>(child);
                state->saved.push_back({child, childWorld.matrix});
                childWorld.matrix = registry.get<WorldTransformComponent>(parent).matrix * registry.get<TransformComponent>(child).getModelMatrix();
                stack.push_back(child);
            }
        }
    }
    return result;
}

std::optional<glm::mat4> SocketSystem::JointWorld(entt::registry& registry, entt::entity entity, const std::string& joint,
                                                  const glm::mat4& offset) {
    const AnimationLibrary* const library = publishedRigs(registry);
    return library != nullptr ? JointWorld(registry, *library, entity, joint, offset) : std::nullopt;
}

std::optional<glm::mat4> SocketSystem::JointWorld(entt::registry& registry, entt::entity entity, int joint, const glm::mat4& offset) {
    const AnimationLibrary* const library = publishedRigs(registry);
    return library != nullptr ? JointWorld(registry, *library, entity, joint, offset) : std::nullopt;
}

std::optional<glm::mat4> SocketSystem::JointWorld(entt::registry& registry, const AnimationLibrary& library, entt::entity entity,
                                                  const std::string& joint, const glm::mat4& offset) {
    const QueriedRig rig = queriedRig(registry, library, entity);
    if (rig.skeleton == nullptr) return std::nullopt;
    const int index = FindJoint(*rig.skeleton, joint);
    if (index < 0) {
        reportMissingJoint(registry, rig.skin->skeletonID, "named '" + joint + "'");
        return std::nullopt;
    }
    return jointWorldOf(registry, library, entity, rig, static_cast<size_t>(index), offset);
}

std::optional<glm::mat4> SocketSystem::JointWorld(entt::registry& registry, const AnimationLibrary& library, entt::entity entity,
                                                  int joint, const glm::mat4& offset) {
    const QueriedRig rig = queriedRig(registry, library, entity);
    if (rig.skeleton == nullptr) return std::nullopt;
    if (joint < 0 || static_cast<size_t>(joint) >= rig.skeleton->joints.size()) {
        reportMissingJoint(registry, rig.skin->skeletonID, "number " + std::to_string(joint));
        return std::nullopt;
    }
    return jointWorldOf(registry, library, entity, rig, static_cast<size_t>(joint), offset);
}

std::optional<glm::mat4> SocketSystem::SocketedWorld(const entt::registry& registry, const AnimationLibrary& library, entt::entity entity,
                                                     const LivePose* live) {
    if (entity == entt::null || !registry.valid(entity)) return std::nullopt;
    const auto* attachments = registry.storage<BoneAttachComponent>();
    if (attachments == nullptr || attachments->empty()) return std::nullopt;   // the common world: one look and done
    std::vector<entt::entity> path;
    bool cycle = false;
    return socketedWorld(registry, library, entity, Activation::Any(registry), path, cycle, live);
}

void SocketSystem::Restore(entt::registry& registry) {
    SocketState* state = registry.ctx().find<SocketState>();
    if (state == nullptr) return;
    // Backwards, so an entity saved twice (it cannot be today) ends as the first save had it.
    for (auto it = state->saved.rbegin(); it != state->saved.rend(); ++it) {
        if (!registry.valid(it->entity)) continue;
        if (auto* world = registry.try_get<WorldTransformComponent>(it->entity)) world->matrix = it->matrix;
    }
    state->saved.clear();
}

} // namespace Supersonic
