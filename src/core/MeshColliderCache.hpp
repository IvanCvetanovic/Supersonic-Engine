#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <string_view>

#include <entt/entt.hpp>

#include "core/TriangleMesh.hpp"

namespace Supersonic {

struct MeshColliderComponent;

// The triangle meshes of the static mesh colliders (HP11), kept per registry and keyed by the asset, built once per distinct source and not once per step.
// The same shape as ConvexHullCache, and for the same reasons: the CPU-side vertices are gone by the time physics wants them, and building a tree is
// work a step must not repeat. It holds a mesh in its own space; an entity's transform is applied where it is collided or asked about.
class MeshColliderCache {
public:
    // Null when the source cannot be read or has nothing with area (and past TriangleMesh::kMaxTriangles). The failure is cached and said once in the
    // log, so a broken reference costs one load. The pointer stays valid until the next Trim or Invalidate.
    const TriangleMesh* Get(const std::string& primitive, const std::string& path);

    // Against the entity's own MeshComponent when the collider names no source, which is the mesh that is seen.
    const TriangleMesh* Get(entt::registry& registry, entt::entity entity, const MeshColliderComponent& collider);

    // What the state hash folds for a mesh collider: whether there is a mesh and the hash of its welded content. Not the path, which is authored, and
    // not whether it happens to be cached, which is not state.
    struct Digest {
        bool ok{false};
        uint64_t contentHash{0};
    };
    static Digest DigestOf(const entt::registry& registry, entt::entity entity, const MeshColliderComponent& collider);

    // Drops every mesh built from one file, so the next step builds it again. Returns how many went.
    size_t Invalidate(const std::string& path);

    // Past kMaxMeshes, drops what the last generation did not ask for. Called at the top of a step, before any pointer is handed out.
    void Trim();

    static MeshColliderCache& For(entt::registry& registry);

    static constexpr size_t kMaxMeshes = 32;

    // What the last physics step did with the static meshes: how many triangles the meshes it gathered hold, and what its narrowphase walked. Diagnostic only
    // (the guardrail against a level that is tested whole): no part of the state hash, a save or a replay. A query is not counted.
    struct Stats {
        uint64_t trianglesGathered{0};
        uint64_t nodesVisited{0};
        uint64_t trianglesTested{0};
    };
    Stats lastStep;

    size_t size() const { return m_meshes.size(); }
    void Clear() { m_meshes.clear(); }

private:
    struct Key {
        std::string primitive;
        std::string path;
    };
    struct KeyView {
        std::string_view primitive;
        std::string_view path;
    };
    struct KeyLess {
        using is_transparent = void;
        static KeyView view(const Key& key) { return KeyView{key.primitive, key.path}; }
        static KeyView view(const KeyView& key) { return key; }
        template <typename L, typename R>
        bool operator()(const L& lhs, const R& rhs) const {
            const KeyView l = view(lhs);
            const KeyView r = view(rhs);
            if (l.primitive != r.primitive) return l.primitive < r.primitive;
            return l.path < r.path;
        }
    };
    struct Entry {
        TriangleMesh mesh;   // invalid for a source that failed
        uint64_t lastUsed{0};
    };

    std::map<Key, Entry, KeyLess> m_meshes;
    uint64_t m_generation{0};
};

} // namespace Supersonic
