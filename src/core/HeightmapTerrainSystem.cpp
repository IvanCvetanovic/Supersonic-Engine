#include "core/HeightmapTerrainSystem.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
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

HeightmapTerrainSystem::SourceAdoption HeightmapTerrainSystem::AdoptSource(HeightfieldColliderComponent& collider, const std::string& path, uint64_t fileBytes) {
    SourceAdoption adoption;
    const Heightmap::Format format = Heightmap::FormatOfPath(path);
    if (format == Heightmap::Format::Unknown) {
        adoption.note = (path.empty() ? std::string("That is not a file") : "'" + path + "' is not a heightmap") +
                        ": a heightmap is a .png (16-bit or 8-bit grayscale) or a raw little-endian 16-bit file (.r16 or .raw).";
        return adoption;
    }
    adoption.accepted = true;
    collider.sourcePath = path;

    if (format == Heightmap::Format::Png) {
        adoption.note = "A PNG says its own size, so Width and Depth are not used for it.";
        return adoption;
    }

    if (const uint32_t side = Heightmap::InferSquareSide(fileBytes); side != 0) {
        collider.width = side;
        collider.depth = side;
        adoption.inferred = true;
        adoption.note = "Width and Depth are set to " + std::to_string(side) + " x " + std::to_string(side) + ", from the file's length (2 x " + std::to_string(side) + " x " +
                        std::to_string(side) + " bytes). Change them if the file is not that square.";
    } else if (fileBytes != 0) {
        adoption.note = "The file is " + std::to_string(fileBytes) + " bytes, which is not 2 x N x N for a square N: set Width and Depth to its size (it is read at 2 x Width x Depth bytes, and refused otherwise).";
    } else {
        adoption.note = "The file's length could not be read, so its size is not known: set Width and Depth to it (it is read at 2 x Width x Depth bytes, and refused otherwise).";
    }
    return adoption;
}

HeightmapTerrainSystem::SourceSummary HeightmapTerrainSystem::Summarize(entt::registry& registry, const HeightfieldColliderComponent& collider) {
    SourceSummary summary;
    if (collider.sourcePath.empty()) {
        summary.state = SourceSummary::State::Procedural;
        summary.width = collider.width;
        summary.depth = collider.depth;
        return summary;
    }
    // The picture and no grid: what the summary says is the picture's size and hash, and it is asked on every frame the inspector is drawn, in edit mode, where nothing
    // Trims the cache (the review pass: a grid per distinct Height Scale a slider passed through stayed). A scale or thickness that is not a number is the same
    // failure the solver reads, said by the same sentence, once.
    if (!HeightfieldCache::For(registry).CheckNumbers(collider)) {
        summary.state = SourceSummary::State::Failed;
        return summary;
    }
    const HeightfieldCache::SourceDigest digest = HeightfieldCache::DigestOf(registry, collider);
    if (!digest.ok) {
        summary.state = SourceSummary::State::Failed;
        return summary;
    }
    summary.state = SourceSummary::State::Decoded;
    summary.width = digest.width;
    summary.depth = digest.depth;
    summary.contentHash = digest.contentHash;
    return summary;
}

std::string HeightmapTerrainSystem::SourceSummary::text() const {
    switch (state) {
    case State::Procedural:
        return "the procedural field, " + std::to_string(width) + " x " + std::to_string(depth) + " samples";
    case State::Decoded: {
        char hash[32];
        std::snprintf(hash, sizeof(hash), "%016llx", static_cast<unsigned long long>(contentHash));
        return std::to_string(width) + " x " + std::to_string(depth) + " samples, content hash " + hash;
    }
    case State::Failed:
        break;
    }
    return "the file could not be read: the Console says why, and the collider has no surface until it can be.";
}

} // namespace Supersonic
