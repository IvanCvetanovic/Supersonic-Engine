// The transform pass as it was before the memo (card S17, step 2): the oracle the memo is held to bit for bit, and the
// "old" side of tools/bench/transform_bench.cpp.
//
// A VERBATIM transcription of TransformSystem::UpdateWorldTransforms at a07d68b (the S17 base), with exactly two differences:
//
//   * its call stamp is its own counter, and lives in the upper half of the 32-bit range (the top bit set), so that a stamp it
//     leaves in WorldTransformComponent::resolvedStamp can never equal the one the shipped pass is about to use (that one
//     counts up from 1 and would need two billion calls to get there), and the two can be run one after the other on ONE
//     registry, which is how the tests and the bench compare them;
//   * it returns the number of matrices it composed (what the shipped pass adds to SimCounts::transformsResolved), which is
//     also the number of getModelMatrix calls it made, one for each.
//
// It must not be "improved": a change here changes what the memo is compared with. The statements below are the old ones, in
// the old order, with the old comments left out.

#pragma once

#include "core/Components.hpp"

#include <cstdint>
#include <vector>

namespace legacy_transform {

inline uint32_t UpdateWorldTransforms(entt::registry& registry) {
    using namespace Supersonic;

    static uint32_t s_call = 0x80000000u;
    if (++s_call == 0) s_call = 0x80000001u;
    const uint32_t stamp = s_call;

    for (auto entity : registry.view<TransformComponent>()) {
        (void)registry.get_or_emplace<WorldTransformComponent>(entity);
    }

    uint32_t composed = 0;

    for (auto entity : registry.view<TransformComponent>(entt::exclude<HierarchyComponent>)) {
        auto& world = registry.get<WorldTransformComponent>(entity);
        world.matrix = registry.get<TransformComponent>(entity).getModelMatrix();
        world.resolvedStamp = stamp;
        ++composed;
    }

    std::vector<entt::entity> chain;
    for (auto entity : registry.view<TransformComponent, HierarchyComponent>()) {
        if (registry.get<WorldTransformComponent>(entity).resolvedStamp == stamp) continue;

        chain.clear();
        entt::entity current = entity;
        glm::mat4 base(1.0f);

        while (current != entt::null) {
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

            bool seen = false;
            for (const auto visited : chain) {
                if (visited == parent) { seen = true; break; }
            }
            if (seen) break;

            current = parent;
        }

        glm::mat4 world = base;
        for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
            world = world * registry.get<TransformComponent>(*it).getModelMatrix();
            auto& cache = registry.get<WorldTransformComponent>(*it);
            cache.matrix = world;
            cache.resolvedStamp = stamp;
            ++composed;
        }
    }

    return composed;
}

} // namespace legacy_transform
