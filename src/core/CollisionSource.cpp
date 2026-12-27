#include "core/CollisionSource.hpp"

#include <algorithm>
#include <cctype>
#include <utility>

#include "core/GltfLoader.hpp"
#include "core/Log.hpp"
#include "core/MeshData.hpp"
#include "core/ModelLoader.hpp"

namespace Supersonic {

namespace {

bool endsWith(const std::string& text, const std::string& suffix) {
    if (text.size() < suffix.size()) return false;
    return std::equal(suffix.rbegin(), suffix.rend(), text.rbegin(),
                      [](char a, char b) { return std::tolower(a) == std::tolower(b); });
}

} // namespace

// Positions only: normals, texture coordinates and skin weights say nothing about where the surface is. A glTF's submeshes are all merged, because one
// asset is one collider - a rock with two materials is still one rock - and each submesh's indices are shifted by the positions already taken, so the
// merged mesh is one index space.
bool LoadCollisionPoints(const char* who, const std::string& primitive, const std::string& path, std::vector<glm::vec3>& out,
                         std::vector<uint32_t>& outIndices, bool keepFronts, CollisionMaterials* materials) {
    out.clear();
    outIndices.clear();
    if (materials != nullptr) *materials = CollisionMaterials{{""}, {}};
    // The next `count` triangles are of `name`.
    const auto of = [materials](const std::string& name, size_t count) {
        if (materials == nullptr) return;
        size_t at = static_cast<size_t>(std::find(materials->names.begin(), materials->names.end(), name) - materials->names.begin());
        if (at == materials->names.size()) materials->names.push_back(name);
        materials->triangles.insert(materials->triangles.end(), count, static_cast<uint32_t>(at));
    };
    // A file that named nothing says nothing.
    const auto settle = [materials] {
        if (materials != nullptr && materials->names.size() <= 1) *materials = CollisionMaterials{};
    };

    const auto take = [&out, &outIndices](const MeshData& mesh) {
        const auto base = static_cast<uint32_t>(out.size());
        out.reserve(out.size() + mesh.vertices.size());
        for (const Vertex& vertex : mesh.vertices) out.push_back(vertex.pos);
        outIndices.reserve(outIndices.size() + mesh.indices.size());
        for (uint32_t index : mesh.indices) outIndices.push_back(base + index);
    };

    if (!path.empty()) {
        if (endsWith(path, ".gltf") || endsWith(path, ".glb")) {
            const GltfLoader::Scene scene = GltfLoader::Load(path);
            if (!scene.ok) {
                SUPERSONIC_LOG_ERROR(who) << scene.error << std::endl;
                return false;
            }
            for (const auto& submesh : scene.submeshes) {
                const size_t first = outIndices.size();
                take(submesh.mesh);
                of(submesh.material.present ? submesh.material.name : std::string(), (outIndices.size() - first) / 3);
                if (!keepFronts || !submesh.mirrored) continue;
                for (size_t i = first; i + 2 < outIndices.size(); i += 3) std::swap(outIndices[i + 1], outIndices[i + 2]);
            }
            settle();
            return !out.empty();
        }

        MeshData mesh;
        std::vector<std::string> triangleMaterials;
        if (!ModelLoader::LoadOBJ(path, mesh, materials != nullptr ? &triangleMaterials : nullptr)) return false;
        take(mesh);
        for (const std::string& name : triangleMaterials) of(name, 1);
        settle();
        return !out.empty();
    }

    // The same numbers MeshRegistry generates the visible mesh from, named in
    // ModelLoader so the collider and the mesh cannot drift apart.
    MeshData mesh;
    bool ok = false;
    if (primitive == "Cube") {
        ok = ModelLoader::GenerateCube(ModelLoader::kCubeSize, mesh);
    } else if (primitive == "Box") {
        ok = ModelLoader::GenerateBox(ModelLoader::kBoxSize, mesh);
    } else if (primitive == "Sphere") {
        ok = ModelLoader::GenerateSphere(ModelLoader::kSphereRadius, ModelLoader::kSphereRings,
                                         ModelLoader::kSphereSectors, mesh);
    } else if (primitive == "Plane") {
        // A plane is flat: a triangle mesh takes it as a floor, and a hull's Build says it is not a solid, which is the one place that answer is given.
        ok = ModelLoader::GeneratePlane(ModelLoader::kPlaneWidth, ModelLoader::kPlaneHeight, mesh);
    } else {
        SUPERSONIC_LOG_ERROR(who)
            << "No collision source: '" << primitive << "' is not a primitive this can build."
            << std::endl;
        return false;
    }

    if (!ok) return false;
    take(mesh);
    settle();
    return !out.empty();
}

} // namespace Supersonic
