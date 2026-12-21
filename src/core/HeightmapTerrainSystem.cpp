#include "core/HeightmapTerrainSystem.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <sstream>

#include "core/Heightfield.hpp"

namespace Supersonic {

bool HeightmapTerrainSystem::Owns(const MeshComponent* mesh) {
    return mesh != nullptr && mesh->primitiveType == kPrimitive;
}

bool HeightmapTerrainSystem::Bake(const Heightfield& field, MeshData& out, uint32_t maxVertices, BakeReport* report) {
    out.clear();
    if (report != nullptr) *report = BakeReport{};
    if (!field.valid()) return false;

    const uint32_t width = field.width();
    const uint32_t depth = field.depth();
    const uint64_t vertexCount = static_cast<uint64_t>(width) * depth;
    if (vertexCount > maxVertices) {
        if (report != nullptr) {
            report->tooLarge = true;
            std::ostringstream why;
            why << "a heightmap terrain of " << width << " x " << depth << " (" << vertexCount << " vertices) is larger than the " << maxVertices
                << " vertices one mesh may have (1025 x 1025 is 1,050,625); it is not drawn. Use a smaller map, or raise HeightmapMeshSettings::maxVertices on purpose.";
            report->why = why.str();
        }
        return false;
    }

    const std::vector<float>& heights = field.heights();
    const auto heightAt = [&](uint32_t x, uint32_t z) { return heights[static_cast<size_t>(z) * width + x]; };

    out.vertices.resize(static_cast<size_t>(vertexCount));
    for (uint32_t z = 0; z < depth; ++z) {
        const uint32_t z0 = z > 0 ? z - 1 : 0;
        const uint32_t z1 = z + 1 < depth ? z + 1 : depth - 1;
        for (uint32_t x = 0; x < width; ++x) {
            const uint32_t x0 = x > 0 ? x - 1 : 0;
            const uint32_t x1 = x + 1 < width ? x + 1 : width - 1;

            // The slope along each axis over the span the neighbours cover (one cell on an edge, two inside), and the normal that slope gives:
            // (-dh/dx, 1, -dh/dz), a cell being one local unit.
            const float dx = (heightAt(x1, z) - heightAt(x0, z)) / static_cast<float>(x1 - x0);
            const float dz = (heightAt(x, z1) - heightAt(x, z0)) / static_cast<float>(z1 - z0);

            Vertex vertex{};
            vertex.pos = field.VertexAt(x, z);
            vertex.normal = glm::normalize(glm::vec3(-dx, 1.0f, -dz));
            vertex.color = glm::vec3(1.0f);
            vertex.texCoord = glm::vec2(static_cast<float>(x) / static_cast<float>(width - 1), static_cast<float>(z) / static_cast<float>(depth - 1));
            out.vertices[static_cast<size_t>(z) * width + x] = vertex;
        }
    }

    const uint32_t quadsX = width - 1;
    const uint32_t quadsZ = depth - 1;
    out.indices.resize(static_cast<size_t>(quadsX) * quadsZ * 6);
    size_t at = 0;
    for (uint32_t z = 0; z < quadsZ; ++z) {
        for (uint32_t x = 0; x < quadsX; ++x) {
            const uint32_t topLeft = z * width + x;
            const uint32_t topRight = z * width + (x + 1);
            const uint32_t bottomLeft = (z + 1) * width + x;
            const uint32_t bottomRight = (z + 1) * width + (x + 1);
            // GenerateTerrainMesh's winding, so a heightmap terrain faces the way the procedural one does.
            out.indices[at++] = topLeft;
            out.indices[at++] = bottomLeft;
            out.indices[at++] = topRight;
            out.indices[at++] = topRight;
            out.indices[at++] = bottomLeft;
            out.indices[at++] = bottomRight;
        }
    }

    out.computeTangents();
    out.computeBounds();
    if (report != nullptr) {
        report->vertices = static_cast<uint32_t>(vertexCount);
        report->triangles = static_cast<uint32_t>(out.indices.size() / 3);
    }
    return true;
}

uint64_t HeightmapTerrainSystem::ChangeKey(const entt::registry& registry, const HeightfieldColliderComponent& collider, uint32_t maxVertices) {
    uint64_t hash = 1469598103934665603ull;
    const auto mix = [&hash](const void* bytes, size_t size) {
        const auto* p = static_cast<const unsigned char*>(bytes);
        for (size_t i = 0; i < size; ++i) { hash ^= p[i]; hash *= 1099511628211ull; }
    };
    mix(collider.sourcePath.data(), collider.sourcePath.size());
    // What the grid's size comes from: the collider's numbers for the procedural field and a raw file, the picture's own for a PNG (the digest holds it, and
    // the collider's, which a PNG ignores, must not rebake a mesh that did not change: the cache keys the grid the same way).
    if (collider.sourcePath.empty() || Heightmap::FormatOfPath(collider.sourcePath) == Heightmap::Format::Raw16) {
        mix(&collider.width, sizeof(collider.width));
        mix(&collider.depth, sizeof(collider.depth));
    }
    mix(&collider.heightScale, sizeof(collider.heightScale));
    mix(&maxVertices, sizeof(maxVertices));
    if (!collider.sourcePath.empty()) {
        const HeightfieldCache::SourceDigest digest = HeightfieldCache::DigestOf(registry, collider);
        const unsigned char ok = digest.ok ? 1 : 0;
        mix(&ok, 1);
        mix(&digest.contentHash, sizeof(digest.contentHash));
    }
    return hash == 0 ? 1 : hash;
}

std::string HeightmapTerrainSystem::MeshKey(entt::entity entity) {
    return "heightmap:" + std::to_string(static_cast<uint32_t>(entt::to_entity(entity)));
}

std::string HeightmapTerrainSystem::NonUniformScaleWarning(const glm::vec3& scale) {
    const float x = std::abs(scale.x), y = std::abs(scale.y), z = std::abs(scale.z);
    const float largest = std::max({x, y, z});
    const float smallest = std::min({x, y, z});
    if (!(largest > 0.0f) || !std::isfinite(largest) || !std::isfinite(smallest)) return {};
    if ((largest - smallest) <= largest * 1e-3f) return {};
    std::ostringstream text;
    text << "the scale (" << scale.x << ", " << scale.y << ", " << scale.z << ") is not the same on every axis. The terrain is drawn with all three, but the solver collides with the largest ("
         << largest << ") on all of them, so what you see and what bodies rest on will not agree. Scale a heightmap terrain by the same amount on every axis.";
    return text.str();
}

} // namespace Supersonic
