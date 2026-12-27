#include "core/MeshColliderCache.hpp"

#include <utility>
#include <vector>

#include "core/CollisionSource.hpp"
#include "core/Components.hpp"
#include "core/Log.hpp"

namespace Supersonic {

const TriangleMesh* MeshColliderCache::Get(const std::string& primitive, const std::string& path) {
    const auto existing = m_meshes.find(KeyView{primitive, path});
    if (existing != m_meshes.end()) {
        existing->second.lastUsed = m_generation;
        return existing->second.mesh.valid() ? &existing->second.mesh : nullptr;
    }

    Entry& entry = m_meshes[Key{primitive, path}];
    entry.lastUsed = m_generation;

    std::vector<glm::vec3> points;
    std::vector<uint32_t> indices;
    CollisionMaterials materials;
    if (!LoadCollisionPoints("MeshColliderCache", primitive, path, points, indices, true, &materials)) return nullptr;

    const std::string refused = entry.mesh.Build(points, indices);
    if (!refused.empty()) {
        SUPERSONIC_LOG_ERROR("MeshColliderCache") << (path.empty() ? primitive : path) << ": " << refused << std::endl;
        return nullptr;
    }
    entry.mesh.SetMaterials(std::move(materials.names), std::move(materials.triangles));
    SUPERSONIC_LOG_INFO("MeshColliderCache") << "Collider for " << (path.empty() ? primitive : path) << ": " << entry.mesh.triangles().size()
                                             << " triangles, " << entry.mesh.vertices().size() << " vertices, " << entry.mesh.nodes().size()
                                             << " tree nodes." << std::endl;
    return &entry.mesh;
}

const TriangleMesh* MeshColliderCache::Get(entt::registry& registry, entt::entity entity, const MeshColliderComponent& collider) {
    if (!collider.sourcePath.empty() || !collider.sourcePrimitive.empty()) return Get(collider.sourcePrimitive, collider.sourcePath);
    const auto* drawn = registry.try_get<MeshComponent>(entity);
    if (!drawn) return nullptr;
    return Get(drawn->primitiveType, drawn->filePath);
}

MeshColliderCache::Digest MeshColliderCache::DigestOf(const entt::registry& registry, entt::entity entity, const MeshColliderComponent& collider) {
    // The one const_cast, for a cache that is not state: asking it loads what is not loaded, and the answer is the same cold or warm.
    auto& mutableRegistry = const_cast<entt::registry&>(registry);
    const TriangleMesh* mesh = For(mutableRegistry).Get(mutableRegistry, entity, collider);
    Digest digest;
    if (mesh) {
        digest.ok = true;
        digest.contentHash = mesh->contentHash();
    }
    return digest;
}

size_t MeshColliderCache::Invalidate(const std::string& path) {
    if (path.empty()) return 0;
    size_t dropped = 0;
    for (auto it = m_meshes.begin(); it != m_meshes.end();) {
        if (it->first.path == path) {
            it = m_meshes.erase(it);
            ++dropped;
        } else {
            ++it;
        }
    }
    return dropped;
}

void MeshColliderCache::Trim() {
    ++m_generation;
    if (m_meshes.size() <= kMaxMeshes) return;
    for (auto it = m_meshes.begin(); it != m_meshes.end();) {
        if (it->second.lastUsed + 1 < m_generation) {
            it = m_meshes.erase(it);
        } else {
            ++it;
        }
    }
}

MeshColliderCache& MeshColliderCache::For(entt::registry& registry) {
    if (auto* existing = registry.ctx().find<MeshColliderCache>()) return *existing;
    return registry.ctx().emplace<MeshColliderCache>();
}

} // namespace Supersonic
