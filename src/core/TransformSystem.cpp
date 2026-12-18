#include "core/TransformSystem.hpp"

#include <algorithm>
#include "core/DetMath.hpp"
#include "core/SimCounts.hpp"
#include "core/TransformMemo.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <cmath>
#include <unordered_set>
#include <utility>
#include <vector>

namespace Supersonic {

namespace {

// Same Euler convention getModelMatrix composes with (T * Rx * Ry * Rz * S).
// Decomposing with any other order silently reinterprets the rotation.
void decomposeToLocal(const glm::mat4& m, TransformComponent& out) {
    out.position = glm::vec3(m[3]);

    glm::vec3 scale(glm::length(glm::vec3(m[0])),
                    glm::length(glm::vec3(m[1])),
                    glm::length(glm::vec3(m[2])));

    if (glm::determinant(glm::mat3(m)) < 0.0f) {
        scale.x = -scale.x;
    }
    if (scale.x == 0.0f || scale.y == 0.0f || scale.z == 0.0f) {
        return; // degenerate; leave rotation and scale alone
    }
    out.scale = scale;

    // Copy-initialised: with parentheses GCC first tries to read this line as
    // a function declaration taking `glm::vec3 m[0]`, and -Wpedantic reports
    // the zero-size array it imagined on the way to rejecting that reading.
    const glm::mat3 rot = glm::mat3(glm::vec3(m[0]) / scale.x,
                                    glm::vec3(m[1]) / scale.y,
                                    glm::vec3(m[2]) / scale.z);

    const float sy = glm::clamp(rot[2][0], -1.0f, 1.0f);
    // DetMath rather than libm, so a reparented body lands on the same angles
    // on every platform (docs/planning/2026-09-10-cross-platform-determinism.md).
    const float b = DetMath::asin(sy);
    float a = 0.0f;
    float c = 0.0f;
    if (std::fabs(sy) < 0.99999f) {
        a = DetMath::atan2(-rot[2][1], rot[2][2]);
        c = DetMath::atan2(-rot[1][0], rot[0][0]);
    } else {
        a = DetMath::atan2(rot[1][2], rot[1][1]);
    }
    out.rotation = glm::vec3(a, b, c);
}

// The nine floats a local transform is composed from (card S17, TransformMemo.hpp): getModelMatrix reads these and nothing else.
void packLocal(const TransformComponent& transform, float (&out)[9]) {
    out[0] = transform.position.x; out[1] = transform.position.y; out[2] = transform.position.z;
    out[3] = transform.rotation.x; out[4] = transform.rotation.y; out[5] = transform.rotation.z;
    out[6] = transform.scale.x;    out[7] = transform.scale.y;    out[8] = transform.scale.z;
}

} // namespace

void TransformSystem::UpdateWorldTransforms(entt::registry& registry) {
    // One stamp per call, so "already composed" means "composed during THIS
    // call" and nothing else. Never zero, because that is what a component
    // freshly created below holds.
    static uint32_t s_call = 0;
    if (++s_call == 0) ++s_call;
    const uint32_t stamp = s_call;

    // Every entity with a transform gets a world matrix, so downstream systems
    // never have to ask whether one exists. Done first and alone, because
    // nothing after it may emplace: adding to a pool can move it, and the loops
    // below hold references into one.
    //
    // The memo (TransformMemo.hpp) is made here too, for the same reason: it is read by reference below.
    for (auto entity : registry.view<TransformComponent>()) {
        (void)registry.get_or_emplace<WorldTransformComponent>(entity);
        (void)registry.get_or_emplace<TransformMemoComponent>(entity);
    }

    // Matrices composed by this call, for SimCounts when somebody asked (a flow: this runs twice a frame). A matrix taken from the
    // memo is still one the call resolved, so it counts here: the speed gate holds this number exactly.
    uint32_t composed = 0;
    // What the memo answered and what it computed, for a TransformPassStats somebody put in the registry.
    uint32_t memoHits = 0;
    uint32_t memoMisses = 0;

    // Entities with no parent at all, which in nearly every scene is nearly
    // every entity. Their world matrix IS their local one - no chain to walk,
    // no ancestors to look up, one matrix each.
    //
    // This used to go through the general path below: a vector cleared and
    // pushed to, a hierarchy lookup, and a reverse iteration, all to compose a
    // chain of length one.
    for (auto entity : registry.view<TransformComponent>(entt::exclude<HierarchyComponent>)) {
        auto& world = registry.get<WorldTransformComponent>(entity);
        const auto& transform = registry.get<TransformComponent>(entity);
        auto& memo = registry.get<TransformMemoComponent>(entity);
        float local[9];
        packLocal(transform, local);
        // The memo answers only for the same nine floats, bit for bit; `matrix` is written either way, never trusted.
        if (memo.holds(TransformMemoComponent::Kind::Root, local, nullptr)) {
            world.matrix = memo.result;
            ++memoHits;
        } else {
            world.matrix = transform.getModelMatrix();
            memo.store(TransformMemoComponent::Kind::Root, local, nullptr, world.matrix);
            ++memoMisses;
        }
        world.resolvedStamp = stamp;
        ++composed;
    }

    // Everything that is parented to something. The walk climbs until it finds
    // an ancestor already composed this call and then composes back down,
    // which is what the comment here used to claim and did not do: nothing was
    // ever marked, so a chain of depth d re-derived every ancestor for each of
    // its d nodes, and ten siblings under one parent built that parent's matrix
    // ten times.
    std::vector<entt::entity> chain;
    for (auto entity : registry.view<TransformComponent, HierarchyComponent>()) {
        if (registry.get<WorldTransformComponent>(entity).resolvedStamp == stamp) continue;

        chain.clear();
        entt::entity current = entity;
        glm::mat4 base(1.0f);

        while (current != entt::null) {
            // The memoisation. An ancestor carrying this call's stamp is
            // finished; its matrix is the base to compose down from.
            const auto& cached = registry.get<WorldTransformComponent>(current);
            if (cached.resolvedStamp == stamp) {
                base = cached.matrix;
                break;
            }

            chain.push_back(current);

            const auto* hierarchy = registry.try_get<HierarchyComponent>(current);
            const entt::entity parent = hierarchy ? hierarchy->parent : entt::null;

            if (parent == entt::null || !registry.valid(parent) ||
                !registry.all_of<TransformComponent>(parent)) {
                break;
            }

            // Guard against a malformed cycle: if we come back to something
            // already in this chain, stop rather than looping forever.
            bool seen = false;
            for (const auto visited : chain) {
                if (visited == parent) { seen = true; break; }
            }
            if (seen) break;

            current = parent;
        }

        // Compose from the topmost ancestor down, marking EVERY node on the way
        // rather than only the one that was asked for. The partial composition
        // at each step is that node's world matrix, so storing it is free - and
        // it is what stops the next sibling climbing the same chain again.
        glm::mat4 world = base;
        for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
            const auto& transform = registry.get<TransformComponent>(*it);
            auto& memo = registry.get<TransformMemoComponent>(*it);
            float local[9];
            packLocal(transform, local);
            // The step is `world * getModelMatrix()`, a function of the nine floats and of the matrix it multiplies; the memo
            // answers only when both are the bits it computed from, the left operand included (the parent moved: a miss).
            if (memo.holds(TransformMemoComponent::Kind::Composed, local, &world)) {
                world = memo.result;
                ++memoHits;
            } else {
                const glm::mat4 left = world;
                world = left * transform.getModelMatrix();
                memo.store(TransformMemoComponent::Kind::Composed, local, &left, world);
                ++memoMisses;
            }
            auto& cache = registry.get<WorldTransformComponent>(*it);
            cache.matrix = world;
            cache.resolvedStamp = stamp;
            ++composed;
        }
    }

    if (SimCounts* const sim = registry.ctx().find<SimCounts>()) {
        ++sim->transformPasses;
        sim->transformsResolved += composed;
    }
    if (TransformPassStats* const stats = registry.ctx().find<TransformPassStats>()) {
        stats->memoHits += memoHits;
        stats->memoMisses += memoMisses;
    }
}

glm::mat4 TransformSystem::GetWorldMatrix(const entt::registry& registry, entt::entity entity) {
    if (entity == entt::null || !registry.valid(entity)) return glm::mat4(1.0f);

    if (const auto* world = registry.try_get<WorldTransformComponent>(entity)) {
        return world->matrix;
    }
    if (const auto* local = registry.try_get<TransformComponent>(entity)) {
        return local->getModelMatrix();
    }
    return glm::mat4(1.0f);
}

glm::mat4 TransformSystem::CurrentWorldMatrix(const entt::registry& registry, entt::entity entity) {
    const auto* local = registry.try_get<TransformComponent>(entity);
    if (!local) return GetWorldMatrix(registry, entity);
    if (!registry.all_of<HierarchyComponent>(entity)) return local->getModelMatrix();

    constexpr size_t kMaxChain = 256;
    std::vector<entt::entity> chain{entity};
    for (entt::entity current = entity; chain.size() < kMaxChain;) {
        const entt::entity parent = registry.get<HierarchyComponent>(current).parent;
        if (parent == entt::null || !registry.valid(parent) || !registry.all_of<TransformComponent>(parent)) break;
        if (std::find(chain.begin(), chain.end(), parent) != chain.end()) break;
        chain.push_back(parent);
        if (!registry.all_of<HierarchyComponent>(parent)) break;
        current = parent;
    }
    glm::mat4 world(1.0f);
    for (auto it = chain.rbegin(); it != chain.rend(); ++it) world = world * registry.get<TransformComponent>(*it).getModelMatrix();
    return world;
}

bool TransformSystem::IsDescendantOf(const entt::registry& registry, entt::entity candidate, entt::entity entity) {
    if (candidate == entt::null || entity == entt::null) return false;
    if (candidate == entity) return true;

    entt::entity current = candidate;
    int guard = 0;
    while (current != entt::null && guard++ < 4096) {
        const auto* hierarchy = registry.try_get<HierarchyComponent>(current);
        if (!hierarchy || hierarchy->parent == entt::null) return false;
        if (hierarchy->parent == entity) return true;
        current = hierarchy->parent;
    }
    return false;
}

bool TransformSystem::SetParent(entt::registry& registry, entt::entity child, entt::entity parent) {
    if (child == entt::null || !registry.valid(child)) return false;
    if (child == parent) return false;

    // Parenting to a descendant would create a cycle that the resolve loop
    // would have to break every frame.
    if (parent != entt::null && IsDescendantOf(registry, parent, child)) {
        return false;
    }

    // Preserve the current world placement, so attaching something in the
    // hierarchy does not teleport it.
    const glm::mat4 world = GetWorldMatrix(registry, child);

    if (parent == entt::null) {
        registry.remove<HierarchyComponent>(child);
    } else {
        if (!registry.valid(parent)) return false;
        registry.emplace_or_replace<HierarchyComponent>(child, parent);
    }

    SetWorldMatrix(registry, child, world);
    return true;
}

void TransformSystem::SetWorldMatrix(entt::registry& registry, entt::entity entity, const glm::mat4& world) {
    auto* local = registry.try_get<TransformComponent>(entity);
    if (!local) return;

    glm::mat4 target = world;

    if (const auto* hierarchy = registry.try_get<HierarchyComponent>(entity);
        hierarchy && hierarchy->parent != entt::null && registry.valid(hierarchy->parent)) {
        const glm::mat4 parentWorld = GetWorldMatrix(registry, hierarchy->parent);
        if (std::fabs(glm::determinant(parentWorld)) > 1e-12f) {
            target = glm::inverse(parentWorld) * world;
        }
    }

    decomposeToLocal(target, *local);
}

void TransformSystem::OnParentDestroyed(entt::registry& registry, entt::entity parent) {
    // Promote orphans to the root rather than leaving them pointing at a
    // released handle, which recycling would later turn into a wrong parent.
    for (auto entity : registry.view<HierarchyComponent>()) {
        auto& hierarchy = registry.get<HierarchyComponent>(entity);
        if (hierarchy.parent == parent) {
            const glm::mat4 world = GetWorldMatrix(registry, entity);
            hierarchy.parent = entt::null;
            SetWorldMatrix(registry, entity, world);
        }
    }
}

void TransformSystem::OnParentsDestroyed(entt::registry& registry,
                                         const std::vector<entt::entity>& parents) {
    if (parents.empty()) return;
    if (parents.size() == 1) {
        if (registry.valid(parents.front())) OnParentDestroyed(registry, parents.front());
        return;
    }

    // What GetWorldMatrix answers for a child does not change when a sibling,
    // or its own parent, is promoted: it reads the cached world matrix, or
    // failing that the child's own local one. So the walk can be one pass
    // asking "is this entity's parent among them" rather than one pass per
    // parent, and a child whose parent is itself a child of another parent
    // here is promoted on the same evidence either way.
    std::vector<entt::entity> going;
    going.reserve(parents.size());
    for (const entt::entity parent : parents) {
        if (parent != entt::null && registry.valid(parent)) going.push_back(parent);
    }
    if (going.empty()) return;
    std::sort(going.begin(), going.end());

    for (auto entity : registry.view<HierarchyComponent>()) {
        auto& hierarchy = registry.get<HierarchyComponent>(entity);
        if (hierarchy.parent == entt::null) continue;
        if (!std::binary_search(going.begin(), going.end(), hierarchy.parent)) continue;
        const glm::mat4 world = GetWorldMatrix(registry, entity);
        hierarchy.parent = entt::null;
        SetWorldMatrix(registry, entity, world);
    }
}

namespace {

// The parent -> children map of the whole hierarchy, built from ONE pass over the pool and used by every root
// of a call. Children of a parent are in the order view<HierarchyComponent> yields them, which is registry state
// (the pool's order) and nothing else: the pairs are sorted STABLY by parent and looked up by binary search, so
// no unordered container decides an order that the entity indices of a later spawn depend on (StateHash seeds an
// entity by its index when it has no stable id, and EnTT hands a freed index back to the next entity made).
class ChildIndex {
public:
    explicit ChildIndex(const entt::registry& registry) {
        const auto* pool = registry.storage<HierarchyComponent>();
        if (pool == nullptr) return;
        m_pairs.reserve(pool->size());
        for (const entt::entity child : registry.view<const HierarchyComponent>()) {
            const entt::entity parent = registry.get<const HierarchyComponent>(child).parent;
            if (parent == entt::null) continue;
            m_pairs.emplace_back(parent, child);
        }
        std::stable_sort(m_pairs.begin(), m_pairs.end(),
                         [](const auto& a, const auto& b) { return entt::to_integral(a.first) < entt::to_integral(b.first); });
    }

    // Appends `root` and then its descendants, parents before children, the children of a parent in pool order.
    // An entity that no longer exists (destroyed earlier in the same call) is neither listed nor descended into.
    //
    // NO DEPTH BOUND, and an entity is listed once however a malformed hierarchy loops: the `seen` set is what ends a ring, and the
    // walk is a loop over a stack, so a chain of any depth is listed to its tip. It had IsDescendantOf's 4096 and a legal chain
    // deeper than that (ValidateTree limits a tree prefab's COUNT, not its depth) was destroyed down to level 4096 and the rest left
    // alive, the first of them with a Parent that named a destroyed handle.
    void Collect(const entt::registry& registry, entt::entity root, std::vector<entt::entity>& out) const {
        if (root == entt::null || !registry.valid(root)) return;

        std::vector<entt::entity> stack;
        std::unordered_set<entt::entity> seen;   // membership only: never walked
        stack.push_back(root);
        seen.insert(root);
        while (!stack.empty()) {
            const entt::entity entity = stack.back();
            stack.pop_back();
            out.push_back(entity);

            const auto range = std::equal_range(
                m_pairs.begin(), m_pairs.end(), std::pair<entt::entity, entt::entity>{entity, entt::null},
                [](const auto& a, const auto& b) { return entt::to_integral(a.first) < entt::to_integral(b.first); });
            // Pushed back to front, so the first child is popped, and listed, first.
            for (auto it = range.second; it != range.first;) {
                --it;
                const entt::entity child = it->second;
                if (!registry.valid(child) || !seen.insert(child).second) continue;
                stack.push_back(child);
            }
        }
    }

private:
    std::vector<std::pair<entt::entity, entt::entity>> m_pairs;
};

bool hierarchyIsEmpty(const entt::registry& registry) {
    const auto* pool = registry.storage<HierarchyComponent>();
    return pool == nullptr || pool->empty();
}

} // namespace

void TransformSystem::DecomposeWorld(const glm::mat4& world, TransformComponent& out) {
    decomposeToLocal(world, out);
}

void TransformSystem::CollectSubtrees(const entt::registry& registry, const std::vector<entt::entity>& roots,
                                      std::vector<entt::entity>& out) {
    out.clear();
    // No roots: nothing to collect, and the child map of every parented entity is not built to say so. The script engine asks with
    // whatever destroys the tick queued, which is none on most ticks that queued anything (a spawn, a setPosition).
    if (roots.empty()) return;
    // Nothing is parented (both live games build no hierarchy at all): the answer is the roots, and nothing is
    // walked, so a tick that destroys fifty bullets costs what it did when it only destroyed them.
    if (hierarchyIsEmpty(registry)) {
        for (const entt::entity root : roots) {
            if (root != entt::null && registry.valid(root)) out.push_back(root);
        }
        return;
    }
    const ChildIndex index(registry);
    for (const entt::entity root : roots) index.Collect(registry, root, out);
}

void TransformSystem::CollectSubtree(const entt::registry& registry, entt::entity root, std::vector<entt::entity>& out) {
    CollectSubtrees(registry, std::vector<entt::entity>{root}, out);
}

std::size_t TransformSystem::DestroySubtrees(entt::registry& registry, const std::vector<entt::entity>& roots) {
    std::size_t destroyed = 0;
    if (roots.empty()) return destroyed;

    if (hierarchyIsEmpty(registry)) {
        for (const entt::entity root : roots) {
            if (root == entt::null || !registry.valid(root)) continue;
            registry.destroy(root);
            ++destroyed;
        }
        return destroyed;
    }

    // One map for every root of the call. It goes stale as entities are destroyed, which is why Collect skips an
    // entity that is no longer valid: a root queued after one of its ancestors finds its own subtree gone.
    const ChildIndex index(registry);
    std::vector<entt::entity> subtree;
    for (const entt::entity root : roots) {
        if (root == entt::null || !registry.valid(root)) continue;
        subtree.clear();
        index.Collect(registry, root, subtree);
        // Children first, the root last: nothing is left pointing at a released handle, and the root is the
        // index the next entity made is given.
        for (auto it = subtree.rbegin(); it != subtree.rend(); ++it) {
            registry.destroy(*it);
            ++destroyed;
        }
    }
    return destroyed;
}

std::size_t TransformSystem::DestroySubtree(entt::registry& registry, entt::entity root) {
    return DestroySubtrees(registry, std::vector<entt::entity>{root});
}

} // namespace Supersonic
