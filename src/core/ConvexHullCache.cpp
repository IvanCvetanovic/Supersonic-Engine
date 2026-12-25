#include "core/ConvexHullCache.hpp"

#include <algorithm>

#include "core/Components.hpp"
#include "core/CollisionSource.hpp"
#include "core/Log.hpp"

namespace Supersonic {

const ConvexDecomposition* ConvexHullCache::Get(const std::string& primitive,
                                                const std::string& path) {
    const auto existing = m_hulls.find(KeyView{primitive, path});
    if (existing != m_hulls.end()) {
        existing->second.lastUsed = m_generation;
        // An entry that failed to build is left INVALID rather than removed, so
        // a broken reference costs one load instead of one per step forever.
        return existing->second.hull.valid() ? &existing->second.hull : nullptr;
    }

    Entry& entry = m_hulls[Key{primitive, path}];
    entry.lastUsed = m_generation;
    ConvexDecomposition& decomposition = entry.hull;

    std::vector<glm::vec3> points;
    std::vector<uint32_t> indices;
    if (!LoadCollisionPoints("ConvexHullCache", primitive, path, points, indices)) return nullptr;

    if (!decomposition.Build(points, indices)) {
        SUPERSONIC_LOG_ERROR("ConvexHullCache")
            << (path.empty() ? primitive : path)
            << " does not describe a solid: a hull needs four points that are not all in "
            << "one plane." << std::endl;
        return nullptr;
    }

    size_t vertices = 0;
    float residual = 0.0f;
    for (const ConvexHull& piece : decomposition.pieces()) {
        vertices += piece.vertices().size();
        residual += piece.residual();
    }

    SUPERSONIC_LOG_INFO("ConvexHullCache")
        << "Collider for " << (path.empty() ? primitive : path) << ": "
        << decomposition.pieces().size() << " hull(s), " << vertices << " vertices"
        // The number worth showing: how much SOLID the collider has that the
        // mesh does not. It is exactly what an object will catch on that the
        // model would have let through, and it is zero for a convex shape.
        << ", " << decomposition.invented() << " invented volume"
        << (residual > 0.0f ? ", " + std::to_string(residual) + " outside the vertex cap"
                            : std::string())
        << "." << std::endl;

    return &decomposition;
}

const ConvexDecomposition* ConvexHullCache::Get(entt::registry& registry, entt::entity entity,
                                                const ConvexHullColliderComponent& collider) {
    if (!collider.sourcePath.empty() || !collider.sourcePrimitive.empty()) {
        return Get(collider.sourcePrimitive, collider.sourcePath);
    }

    // Nothing named, so the collider is whatever the entity is drawn as. An
    // entity with no mesh has nothing to be the hull of.
    const auto* mesh = registry.try_get<MeshComponent>(entity);
    if (!mesh) return nullptr;
    return Get(mesh->primitiveType, mesh->filePath);
}

size_t ConvexHullCache::Invalidate(const std::string& path) {
    if (path.empty()) return 0;

    size_t dropped = 0;
    for (auto it = m_hulls.begin(); it != m_hulls.end();) {
        if (it->first.path == path) {
            it = m_hulls.erase(it);
            ++dropped;
        } else {
            ++it;
        }
    }
    return dropped;
}

void ConvexHullCache::Trim() {
    ++m_generation;
    if (m_hulls.size() < kMaxHulls) return;

    // Past the cap: keep what the previous generation asked for, drop the rest.
    // Every entry the last step gathered carries the generation just ended, so
    // a scene that references more hulls than the cap keeps all of them, and
    // what goes is what nothing has asked for since the last trim.
    for (auto it = m_hulls.begin(); it != m_hulls.end();) {
        if (it->second.lastUsed + 1 < m_generation) {
            it = m_hulls.erase(it);
        } else {
            ++it;
        }
    }
}

ConvexHullCache& ConvexHullCache::For(entt::registry& registry) {
    if (auto* existing = registry.ctx().find<ConvexHullCache>()) return *existing;
    return registry.ctx().emplace<ConvexHullCache>();
}

} // namespace Supersonic
