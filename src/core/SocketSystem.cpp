#include "core/SocketSystem.hpp"

#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <unordered_set>

#include "core/Activation.hpp"
#include "core/AnimationSystem.hpp"
#include "core/Components.hpp"
#include "core/Log.hpp"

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

        entt::entity target = entt::null;
        if (attach.skinned.id != EntityIds::kNone) {
            target = attach.skinned.Resolve(registry);
        } else if (const auto* hierarchy = registry.try_get<HierarchyComponent>(entity)) {
            target = hierarchy->parent;
        }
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
