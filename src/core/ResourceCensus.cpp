#include "core/ResourceCensus.hpp"

#include <string>

#include "core/AssetDatabase.hpp"
#include "core/AssetRefs.hpp"
#include "core/Beam.hpp"
#include "core/Components.hpp"
#include "core/Decals.hpp"
#include "core/EffectsWorld.hpp"
#include "core/ScreenOverlay.hpp"

namespace Supersonic {

namespace {

void name(std::unordered_map<std::string, std::uint32_t>& map, const std::string& path) {
    if (!path.empty()) ++map[AssetDatabase::NormalisePath(path)];
}

// Every holder in one registry: the live one, and the effects world's.
void collectFrom(entt::registry& registry, ResourceReferences& out) {
    AssetRefOptions options;
    options.bulk = true;
    options.derived = true;
    AssetRefs::ForEach(registry, [&](const AssetRef& ref) {
        switch (ref.row.kind) {
            case AssetKind::Texture: name(out.texturePaths, ref.path); break;
            case AssetKind::Mesh: name(out.meshPaths, ref.path); break;
            case AssetKind::UIImage: name(out.imagePaths, ref.path); break;
            case AssetKind::Audio: name(out.clipPaths, ref.path); break;
            default: break;   // nothing the ledger holds: a hull, a heightmap, a material, a cue, a shader, a graph
        }
    }, options);

    for (auto [entity, renderable] : registry.view<RenderableComponent>().each()) {
        for (const std::uint32_t id : {renderable.albedoTextureID, renderable.normalTextureID, renderable.ormTextureID, renderable.overlayTextureID,
                                       renderable.glossTextureID}) {
            ++out.textureIds[id];
        }
        ++out.meshIds[renderable.meshID];
    }
    for (auto [entity, lod] : registry.view<LodStateComponent>().each()) {
        for (const LodStateComponent::Level& level : lod.levels) ++out.meshIds[level.meshID];
    }
    for (auto [entity, emitter] : registry.view<ParticleEmitterComponent>().each()) {
        ++out.textureIds[emitter.textureID];
        ++out.meshIds[emitter.quadMeshID];
    }
    for (auto [entity, beam] : registry.view<BeamComponent>().each()) {
        ++out.textureIds[beam.textureID];
        ++out.meshIds[beam.quadMeshID];
    }
    if (DecalPool* decals = DecalPool::Find(registry)) {
        ++out.meshIds[decals->quadMeshID];
        for (const DecalLook& look : decals->Looks()) {
            for (const std::uint32_t id : {look.albedoTextureID, look.normalTextureID, look.ormTextureID, look.overlayTextureID, look.glossTextureID}) {
                ++out.textureIds[id];
            }
        }
    }
}

} // namespace

namespace ResourceCensus {

ResourceReferences Collect(entt::registry& registry) {
    ResourceReferences out;
    collectFrom(registry, out);
    if (EffectsWorld* effects = EffectsWorld::Find(registry)) collectFrom(effects->Registry(), out);
    if (ScreenOverlay* const* overlay = registry.ctx().find<ScreenOverlay*>()) {
        for (const ScreenOverlay::Quad& quad : (*overlay)->Quads()) name(out.texturePaths, quad.texture);
    }
    return out;
}

} // namespace ResourceCensus

} // namespace Supersonic
