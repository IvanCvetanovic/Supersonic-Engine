#include "renderer/MeshRegistry.hpp"

#include <unordered_map>
#include "core/AssetPrefetch.hpp"
#include "core/Log.hpp"

#include "core/ModelLoader.hpp"
#include "core/TerrainGenerator.hpp"
#include "core/GltfLoader.hpp"

#include <algorithm>
#include <filesystem>
#include <iostream>

namespace Supersonic {

MeshRegistry::MeshRegistry(VulkanDevice& device, vk::CommandPool commandPool)
    : m_deviceRef(device), m_commandPool(commandPool) {

    // The cube is the fallback for everything, so it must exist up front.
    MeshData cube;
    if (!ModelLoader::GenerateCube(1.0f, cube)) {
        throw std::runtime_error("MeshRegistry could not generate the fallback cube mesh!");
    }
    m_cubeMesh = Upload("primitive:Cube", cube);

    SUPERSONIC_LOG_INFO("MeshRegistry") << "Initialised with fallback cube mesh." << std::endl;
}

MeshRegistry::~MeshRegistry() {
    m_meshes.clear();
}

void MeshRegistry::BuildSections(const std::vector<GltfLoader::Submesh>& submeshes,
                                 int32_t mergeSkin,
                                 const std::string& sourcePath,
                                 MeshData& outData,
                                 std::vector<MeshSection>& outSections) {
    // GROUPED BY MATERIAL, not appended in file order.
    //
    // Every primitive still lands in one vertex buffer and one
    // index buffer - the merge is what makes a whole model one bind
    // - but primitives sharing a material are made contiguous, and
    // each run becomes a section the draw loop can issue on its
    // own. A soldier authored as seventeen primitives over three
    // materials is three draws, not seventeen.
    //
    // Grouped by NAME where there is one, because that is what the
    // file means by "the same surface" and what a game addresses it
    // by. A material with no name falls back to a key of its own,
    // so two anonymous surfaces are not silently welded together.
    std::vector<std::string> groupKeys;      // first-seen order
    std::unordered_map<std::string, std::vector<const GltfLoader::Submesh*>> groups;

    for (const auto& submesh : submeshes) {
        if (submesh.skinIndex != mergeSkin) {
            SUPERSONIC_LOG_ERROR("MeshRegistry") << "Skipping '" << submesh.name << "' in " << sourcePath
                      << ": it belongs to skin " << submesh.skinIndex
                      << " while the mesh is being built from skin " << mergeSkin << "."
                      << std::endl;
            continue;
        }

        // The prefix is a control character, which a glTF material
        // name cannot usefully contain - so a file cannot collide
        // with these by naming a material "none".
        std::string groupKey;
        if (!submesh.material.present) {
            groupKey = "\x01none";
        } else if (submesh.material.name.empty()) {
            groupKey = "\x01anon:" + std::to_string(groupKeys.size());
        } else {
            groupKey = submesh.material.name;
        }

        if (groups.find(groupKey) == groups.end()) groupKeys.push_back(groupKey);
        groups[groupKey].push_back(&submesh);
    }

    for (const std::string& groupKey : groupKeys) {
        MeshSection section;
        section.firstIndex = static_cast<uint32_t>(outData.indices.size());

        for (const GltfLoader::Submesh* submesh : groups[groupKey]) {
            if (submesh->material.present && !section.material.present) {
                section.material = submesh->material;
            }
            const auto vertexOffset = static_cast<uint32_t>(outData.vertices.size());
            outData.vertices.insert(outData.vertices.end(),
                                 submesh->mesh.vertices.begin(),
                                 submesh->mesh.vertices.end());
            for (const uint32_t index : submesh->mesh.indices) {
                outData.indices.push_back(index + vertexOffset);
            }
        }

        section.indexCount =
            static_cast<uint32_t>(outData.indices.size()) - section.firstIndex;
        if (section.indexCount > 0) outSections.push_back(std::move(section));
    }
}

uint32_t MeshRegistry::Upload(const std::string& key, const MeshData& data, MeshResidency residency) {
    if (auto it = m_lookup.find(key); it != m_lookup.end()) {
        return it->second;
    }

    if (data.empty()) {
        SUPERSONIC_LOG_ERROR("MeshRegistry") << "Refusing to upload empty mesh '" << key << "'." << std::endl;
        return m_cubeMesh;
    }

    GpuMesh mesh = createGpuMesh(key, data, residency);
    mesh.key = key;
    mesh.lastUse = ResourceLedger::NextUseStamp();

    const auto id = static_cast<uint32_t>(m_meshes.size());
    m_meshes.push_back(std::move(mesh));
    m_lookup.emplace(key, id);

    // The residency is named only when it is not the default, so the line every
    // existing upload writes is the line it always wrote.
    SUPERSONIC_LOG_INFO("MeshRegistry") << "Uploaded '" << key << "' (" << data.vertices.size()
              << " vertices, " << data.indices.size() / 3 << " triangles"
              << (residency == MeshResidency::HostVisible ? ", host-visible" : "") << ")." << std::endl;
    return id;
}

uint32_t MeshRegistry::Find(const std::string& key) const {
    const auto it = m_lookup.find(key);
    return it == m_lookup.end() ? kInvalidMesh : it->second;
}

GpuMesh MeshRegistry::createGpuMesh(const std::string& key, const MeshData& data, MeshResidency residency) {
    GpuMesh mesh;
    mesh.indexCount = static_cast<uint32_t>(data.indices.size());
    mesh.boundsMin = data.boundsMin;
    mesh.boundsMax = data.boundsMax;
    mesh.residency = residency;

    // EVERY mesh gets a section, here, at the one place geometry becomes a
    // GpuMesh. A procedural cube, an OBJ and a single-material glTF all end up
    // with exactly one covering every index, so the draw loop never has to ask
    // whether a mesh has sections - the empty case does not exist. Acquire
    // replaces this when a file actually described more than one surface.
    mesh.sections.push_back(MeshSection{0u, mesh.indexCount, MeshMaterial{}});

    if (residency == MeshResidency::HostVisible) {
        // Written where the GPU reads it: no staging buffer, no command buffer,
        // no submit and so no wait. UploadData flushes, which a mapping that is
        // not HOST_COHERENT needs (a phone's cached host-visible type can be
        // that), and the next queue submit makes flushed host writes visible to
        // the device without a barrier - the rule the per-frame uniform buffers
        // already rely on. The buffers are new ones nothing has recorded yet,
        // so no frame in flight can be reading what is written here.
        const vk::DeviceSize vertexBytes = sizeof(Vertex) * data.vertices.size();
        mesh.vertexBuffer = std::make_unique<VulkanBuffer>(
            m_deviceRef.GetAllocator(), vertexBytes, vk::BufferUsageFlagBits::eVertexBuffer,
            VMA_MEMORY_USAGE_CPU_TO_GPU, VMA_ALLOCATION_CREATE_MAPPED_BIT);
        mesh.vertexBuffer->UploadData(data.vertices.data(), vertexBytes);

        const vk::DeviceSize indexBytes = sizeof(uint32_t) * data.indices.size();
        mesh.indexBuffer = std::make_unique<VulkanBuffer>(
            m_deviceRef.GetAllocator(), indexBytes, vk::BufferUsageFlagBits::eIndexBuffer,
            VMA_MEMORY_USAGE_CPU_TO_GPU, VMA_ALLOCATION_CREATE_MAPPED_BIT);
        mesh.indexBuffer->UploadData(data.indices.data(), indexBytes);
        m_deviceRef.Name(mesh.vertexBuffer->GetBuffer(), key + " vertices");
        m_deviceRef.Name(mesh.indexBuffer->GetBuffer(), key + " indices");
        return mesh;
    }

    // Vertices: staged through a host-visible buffer into device-local memory.
    {
        const vk::DeviceSize size = sizeof(Vertex) * data.vertices.size();
        VulkanBuffer staging(m_deviceRef.GetAllocator(), size,
                             vk::BufferUsageFlagBits::eTransferSrc, VMA_MEMORY_USAGE_CPU_ONLY);
        staging.UploadData(data.vertices.data(), size);

        mesh.vertexBuffer = std::make_unique<VulkanBuffer>(
            m_deviceRef.GetAllocator(), size,
            vk::BufferUsageFlagBits::eTransferDst | vk::BufferUsageFlagBits::eVertexBuffer,
            VMA_MEMORY_USAGE_GPU_ONLY);

        VulkanBuffer::CopyBuffer(m_deviceRef, m_commandPool,
                                 staging.GetBuffer(), mesh.vertexBuffer->GetBuffer(), size);
    }

    // Indices: uint32_t throughout, so meshes past 65k vertices are correct.
    {
        const vk::DeviceSize size = sizeof(uint32_t) * data.indices.size();
        VulkanBuffer staging(m_deviceRef.GetAllocator(), size,
                             vk::BufferUsageFlagBits::eTransferSrc, VMA_MEMORY_USAGE_CPU_ONLY);
        staging.UploadData(data.indices.data(), size);

        mesh.indexBuffer = std::make_unique<VulkanBuffer>(
            m_deviceRef.GetAllocator(), size,
            vk::BufferUsageFlagBits::eTransferDst | vk::BufferUsageFlagBits::eIndexBuffer,
            VMA_MEMORY_USAGE_GPU_ONLY);

        VulkanBuffer::CopyBuffer(m_deviceRef, m_commandPool,
                                 staging.GetBuffer(), mesh.indexBuffer->GetBuffer(), size);
    }

    m_deviceRef.Name(mesh.vertexBuffer->GetBuffer(), key + " vertices");
    m_deviceRef.Name(mesh.indexBuffer->GetBuffer(), key + " indices");
    return mesh;
}

bool MeshRegistry::loadGeometry(const std::string& key, const std::string& primitiveType, const std::string& filePath, MeshData& data,
                                MeshMaterial& material, std::vector<MeshSection>& sections) {
    bool ok = false;

    if (!filePath.empty()) {
        std::string extension = std::filesystem::path(filePath).extension().string();
        std::transform(extension.begin(), extension.end(), extension.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

        if (extension == ".gltf" || extension == ".glb") {
            // Merge every primitive in the file into one mesh. The importer has
            // already baked each node's transform into its vertices, so they
            // share a coordinate system.
            // A model a worker parsed ahead of the request is taken (waited for if it is still running, so the file is never read twice and its embedded
            // images are never extracted by two threads); a failed or absent one is read here, and its error logged here, as it always was.
            GltfLoader::Scene scene;
            if (!AssetPrefetch::Get().TakeMesh(key, scene)) scene = GltfLoader::Load(filePath);
            if (scene.ok) {
                // Only primitives that share ONE skin are merged.
                //
                // Two skeletons welded into one mesh would have their joint
                // indices addressing the wrong palette slice, and an unskinned
                // primitive merged into a skinned draw carries default weights -
                // so it would either collapse onto the origin or rigidly follow
                // joint 0. Neither reports anything.
                int32_t mergeSkin = -1;
                for (const auto& submesh : scene.submeshes) {
                    if (submesh.skinIndex >= 0) { mergeSkin = submesh.skinIndex; break; }
                }

                MeshRegistry::BuildSections(scene.submeshes, mergeSkin, filePath,
                                            data, sections);

                // The first surviving material is still what the ENTITY is
                // offered on import, because a MaterialComponent is one
                // material. The difference is that the others now draw from
                // their own sections instead of being dropped.
                if (!sections.empty()) material = sections.front().material;

                data.computeBounds();
                ok = !data.empty();
            } else {
                SUPERSONIC_LOG_ERROR("MeshRegistry") << scene.error << std::endl;
            }
        } else {
            ok = ModelLoader::LoadOBJ(filePath, data);
        }
    } else if (primitiveType == "Cube") {
        ok = ModelLoader::GenerateCube(ModelLoader::kCubeSize, data);
    } else if (primitiveType == "Box") {
        ok = ModelLoader::GenerateBox(ModelLoader::kBoxSize, data);
    } else if (primitiveType == "Sphere") {
        ok = ModelLoader::GenerateSphere(ModelLoader::kSphereRadius, ModelLoader::kSphereRings,
                                         ModelLoader::kSphereSectors, data);
    } else if (primitiveType == "Quad") {
        ok = ModelLoader::GenerateQuad(ModelLoader::kQuadWidth, ModelLoader::kQuadHeight, data);
    } else if (primitiveType == "Plane") {
        ok = ModelLoader::GeneratePlane(ModelLoader::kPlaneWidth, ModelLoader::kPlaneHeight, data);
    } else if (primitiveType == "Terrain") {
        ok = TerrainGenerator::GenerateTerrainMesh(TerrainGenerator::kPrimitiveWidth,
                                                   TerrainGenerator::kPrimitiveDepth,
                                                   TerrainGenerator::kPrimitiveHeightScale,
                                                   data);
    } else {
        SUPERSONIC_LOG_ERROR("MeshRegistry") << "Unknown primitive '" << primitiveType
                  << "', falling back to cube." << std::endl;
    }
    return ok && !data.empty();
}

uint32_t MeshRegistry::Acquire(const std::string& primitiveType, const std::string& filePath) {
    const std::string key = filePath.empty() ? ("primitive:" + primitiveType)
                                             : ("file:" + filePath);

    if (auto it = m_lookup.find(key); it != m_lookup.end()) {
        const uint32_t id = it->second;
        if (id >= m_meshes.size() || !m_meshes[id].evicted) return id;
        // Let go by a trim (HU13): read back into the same id. A file that can no longer be read forgets the key, and is asked for afresh below, which
        // answers the cube as for any missing model.
        if (Restore(id)) return id;
    }

    MeshData data;
    MeshMaterial material;
    std::vector<MeshSection> sections;
    const bool ok = loadGeometry(key, primitiveType, filePath, data, material, sections);

    if (!ok) {
        // Cache the failure against the same key so a broken asset does not
        // retry generation on every single frame.
        m_lookup.emplace(key, m_cubeMesh);
        return m_cubeMesh;
    }

    const uint32_t id = Upload(key, data);
    if (!filePath.empty() && id < m_meshes.size() && id != m_cubeMesh) m_meshes[id].sourcePath = filePath;

    // After Upload, because Upload is also the entry point for procedural
    // geometry, which has no source file and therefore no material to carry.
    if (id < m_meshes.size()) {
        m_meshes[id].material = material;

        // ONE SECTION COVERING EVERYTHING is the answer for a procedural
        // primitive, for an OBJ, and for a glTF whose surfaces all share a
        // material. Upload already writes that, and it is what lets the draw
        // loop treat every mesh alike rather than asking whether this one has
        // sections. Only a file that really described several replaces it.
        if (!sections.empty()) m_meshes[id].sections = std::move(sections);
    }
    return id;
}

const GpuMesh* MeshRegistry::Get(uint32_t id) const {
    if (id >= m_meshes.size()) return nullptr;
    return &m_meshes[id];
}

GpuMesh* MeshRegistry::GetMutable(uint32_t id) {
    if (id >= m_meshes.size()) return nullptr;
    return &m_meshes[id];
}

const MeshMaterial* MeshRegistry::GetMaterial(uint32_t id) const {
    if (id >= m_meshes.size()) return nullptr;
    return &m_meshes[id].material;
}


bool MeshRegistry::Invalidate(const std::string& key) {
    AssetPrefetch::Get().Forget(PrefetchKind::Mesh, key);
    const auto it = m_lookup.find(key);
    if (it == m_lookup.end()) return false;

    const uint32_t id = it->second;

    // Never free the built-in cube. Acquire hands it out when a model fails to
    // load and caches the FILE key onto it, so several dead paths share one id
    // with "primitive:Cube" - and freeing it through any of them would take the
    // fallback away from everything still using it, for the rest of the
    // session, with the lookup still cheerfully returning the gutted id.
    //
    // TextureRegistry::Invalidate has had this guard since it was written; this
    // one did not. The key is still dropped, so the next request re-uploads
    // under it rather than resolving to the cube for ever.
    if (id == m_cubeMesh) {
        m_lookup.erase(it);
        ++m_generation;
        SUPERSONIC_LOG_INFO("MeshRegistry") << "Dropped '" << key
            << "', which was resolving to the built-in cube; the buffers stay."
            << std::endl;
        return true;
    }

    m_lookup.erase(it);

    if (id >= m_meshes.size()) return false;

    // One a trim had let go holds no buffers, and the next ask builds a new id: this one stays empty.
    if (m_meshes[id].evicted) --m_evictedCount;
    m_meshes[id].evicted = false;
    m_meshes[id].sourcePath.clear();

    // Ownership moves into the deleter, so the buffers outlive this call by
    // however long the device says a submitted command buffer might still name
    // them. Releasing here instead would free memory the GPU is reading.
    auto vertexBuffer = std::move(m_meshes[id].vertexBuffer);
    auto indexBuffer = std::move(m_meshes[id].indexBuffer);
    m_meshes[id].indexCount = 0;

    m_deviceRef.DeferDestroy(
        [vb = std::shared_ptr<VulkanBuffer>(std::move(vertexBuffer)),
         ib = std::shared_ptr<VulkanBuffer>(std::move(indexBuffer))]() mutable {
            vb.reset();
            ib.reset();
        });

    // Every cached path-to-id answer is now wrong: the next request for this
    // key builds a new id, and anything still holding the old one is pointing
    // at a slot with no buffers in it.
    ++m_generation;

    SUPERSONIC_LOG_INFO("MeshRegistry") << "Invalidated '" << key
        << "'; the next request will re-upload it." << std::endl;
    return true;
}

bool MeshRegistry::Replace(uint32_t id, const MeshData& data) {
    if (id >= m_meshes.size()) return false;
    if (data.vertices.empty() || data.indices.empty()) return false;

    // Never the built-in cube, for the reason Invalidate gives: every failed
    // load in the session resolves to it, and replacing it would redraw all
    // of them as whatever this caller had.
    if (id == m_cubeMesh) return false;

    // Build the new mesh in full first, then swap it in. Building in place
    // would leave the id pointing at half a mesh if the upload threw partway
    // through.
    //
    // This used to go through Upload under a scratch key and steal the
    // buffers back, which nothing had ever called and which was wrong twice:
    // the scratch slot stayed in the vector - one dead entry per call, and a
    // brush that replaces a tilemap every frame it is held down makes that a
    // leak - and the SECTIONS were never touched, so a mesh that grew kept a
    // section naming its old, smaller index count. That second one was latent
    // rather than reachable: with one section, the draw loop and the shadow
    // gather both read the mesh's own count, and the texture resolve reads a
    // section's material and not its range. But a section that lies about
    // its range is exactly the thing the next reader trusts.
    //
    // In the mesh's own residency: a mesh a game put in host-visible memory so
    // that rebuilding it waits for nothing keeps that for every rebuild after.
    GpuMesh fresh = createGpuMesh(m_meshes[id].key, data, m_meshes[id].residency);

    auto oldVertex = std::move(m_meshes[id].vertexBuffer);
    auto oldIndex = std::move(m_meshes[id].indexBuffer);

    m_meshes[id].vertexBuffer = std::move(fresh.vertexBuffer);
    m_meshes[id].indexBuffer = std::move(fresh.indexBuffer);
    m_meshes[id].indexCount = fresh.indexCount;
    m_meshes[id].boundsMin = fresh.boundsMin;
    m_meshes[id].boundsMax = fresh.boundsMax;
    m_meshes[id].residency = fresh.residency;

    // One section covering everything, as a fresh upload has. Replaced
    // geometry is procedural by construction - a file's surfaces come through
    // Acquire, which never replaces - so the one-section answer is the right
    // one, and the generation it was resolved against is reset so the section's
    // texture ids are resolved again rather than trusted from the geometry
    // they described.
    m_meshes[id].sections = std::move(fresh.sections);
    m_meshes[id].sectionTextureGeneration = 0;
    // Geometry the caller made has no file to come back from, so it is not let go (HU13).
    if (m_meshes[id].evicted) --m_evictedCount;
    m_meshes[id].evicted = false;
    m_meshes[id].sourcePath.clear();
    m_meshes[id].lastUse = ResourceLedger::NextUseStamp();

    m_deviceRef.DeferDestroy(
        [vb = std::shared_ptr<VulkanBuffer>(std::move(oldVertex)),
         ib = std::shared_ptr<VulkanBuffer>(std::move(oldIndex))]() mutable {
            vb.reset();
            ib.reset();
        });

    // The id is unchanged and the geometry behind it is not, which is the case
    // a cache keyed on the id alone cannot see. Its BOUNDS may have changed
    // too, and those are copied onto the renderable by SyncResources.
    ++m_generation;
    return true;
}

void MeshRegistry::ReportResources(std::vector<ResourceEntry>& out) const {
    for (uint32_t id = 0; id < m_meshes.size(); ++id) {
        const GpuMesh& mesh = m_meshes[id];
        if (!mesh.vertexBuffer || !mesh.indexBuffer) continue;
        ResourceEntry entry;
        entry.kind = ResourceKind::Mesh;
        entry.key = mesh.key;
        entry.path = mesh.sourcePath;
        entry.id = id;
        entry.bytes = mesh.vertexBuffer->GetAllocationBytes() + mesh.indexBuffer->GetAllocationBytes();
        entry.lastUse = mesh.lastUse;
        entry.evictable = !mesh.sourcePath.empty() && id != m_cubeMesh;
        // The pictures its surfaces are drawn with, once resolved: they are not let go while it is resident.
        if (mesh.sectionTextureGeneration != 0) {
            for (const MeshSection& section : mesh.sections) {
                entry.holdsTextures.insert(entry.holdsTextures.end(), {section.albedoTextureID, section.normalTextureID, section.ormTextureID});
            }
        }
        out.push_back(std::move(entry));
    }
}

bool MeshRegistry::EvictResource(const ResourceEntry& entry) {
    if (entry.id >= m_meshes.size() || entry.id == m_cubeMesh) return false;
    GpuMesh& mesh = m_meshes[entry.id];
    if (!mesh.vertexBuffer || mesh.sourcePath.empty() || mesh.key != entry.key) return false;
    m_deviceRef.DeferDestroy([vb = std::shared_ptr<VulkanBuffer>(std::move(mesh.vertexBuffer)),
                              ib = std::shared_ptr<VulkanBuffer>(std::move(mesh.indexBuffer))]() mutable {
        vb.reset();
        ib.reset();
    });
    // Nothing to draw until it is back; the bounds and the material stay, which is what components were given.
    mesh.indexCount = 0;
    mesh.sections.clear();
    mesh.sectionTextureGeneration = 0;
    mesh.evicted = true;
    ++m_evictedCount;
    ++m_evictions;
    return true;
}

void MeshRegistry::TouchResource(const ResourceEntry& entry) {
    if (entry.id < m_meshes.size()) m_meshes[entry.id].lastUse = ResourceLedger::NextUseStamp();
}

bool MeshRegistry::IsEvicted(uint32_t id) const { return id < m_meshes.size() && m_meshes[id].evicted; }

bool MeshRegistry::Restore(uint32_t id) {
    if (id >= m_meshes.size()) return false;
    if (!m_meshes[id].evicted) return m_meshes[id].vertexBuffer != nullptr;

    const std::string key = m_meshes[id].key;
    const std::string path = m_meshes[id].sourcePath;
    MeshData data;
    MeshMaterial material;
    std::vector<MeshSection> sections;
    if (!loadGeometry(key, "", path, data, material, sections)) {
        SUPERSONIC_LOG_ERROR("MeshRegistry") << "'" << path << "' was unloaded by a trim and cannot be read again; the cube stands in." << std::endl;
        m_meshes[id].evicted = false;
        m_meshes[id].sourcePath.clear();
        --m_evictedCount;
        if (const auto it = m_lookup.find(key); it != m_lookup.end() && it->second == id) m_lookup.erase(it);
        ++m_generation;   // what resolved to this id is wrong now, as after a reload
        return false;
    }

    GpuMesh fresh = createGpuMesh(m_meshes[id].key, data, m_meshes[id].residency);
    GpuMesh& mesh = m_meshes[id];
    mesh.vertexBuffer = std::move(fresh.vertexBuffer);
    mesh.indexBuffer = std::move(fresh.indexBuffer);
    mesh.indexCount = fresh.indexCount;
    mesh.boundsMin = fresh.boundsMin;
    mesh.boundsMax = fresh.boundsMax;
    mesh.sections = sections.empty() ? std::move(fresh.sections) : std::move(sections);
    mesh.sectionTextureGeneration = 0;
    mesh.material = material;
    mesh.evicted = false;
    mesh.lastUse = ResourceLedger::NextUseStamp();
    --m_evictedCount;
    return true;
}

} // namespace Supersonic
