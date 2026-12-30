#include "core/Activation.hpp"
#include "core/Log.hpp"
#include "core/FloatOrdering.hpp"
#include "core/AnimationLibrary.hpp"
#include "core/Beam.hpp"
#include "core/EffectsWorld.hpp"
#include "core/HeightmapTerrainSystem.hpp"
#include "core/Lod.hpp"
#include "core/NineSliceSystem.hpp"
#include "core/RenderSystem.hpp"
#include "core/CameraViews.hpp"
#include "core/Decals.hpp"
#include "core/SoilBlend.hpp"
#include "core/SpriteAnimationSystem.hpp"

#include <algorithm>
#include <utility>
#include <bit>
#include <cstring>
#include <limits>
#include <set>
#include <string>
#include "core/TransformSystem.hpp"
#include "core/VisionPresentation.hpp"
#include "core/MaterialSystem.hpp"
#include "core/RenderSettings.hpp"
#include "core/ShaderNumbers.hpp"
#include "core/TilemapSystem.hpp"
#include "renderer/VulkanHandle.hpp"

#include <glm/gtc/matrix_transform.hpp>

namespace Supersonic {

namespace {

// A Vulkan handle, or a mesh pointer, as the plain number the batcher compares.
//
// PlanPass asks only equality of its keys, and it takes numbers rather than
// handles so a suite with no device can build one. Through HandleToU64 rather
// than a cast, because a non-dispatchable handle is a pointer on a 64-bit
// build and an integer on a 32-bit one, and a reinterpret_cast is ill-formed
// for one of those two; a pointer on a 32-bit build is half the key's width
// and comes back zero-extended.
template <class Handle>
uint64_t HandleKey(Handle handle) {
    return HandleToU64(handle);
}

// What the active entities of a registry hold of what a trim let go (HU13): the mesh and the maps of each renderable, the meshes of its levels of detail, and
// the maps the decals were read with. Nothing is written to a component: the registries put each back into the id it had.
void restoreHeld(entt::registry& registry, MeshRegistry& meshes, TextureRegistry& textures) {
    const bool anyInactive = Activation::Any(registry);
    const auto mesh = [&](uint32_t id) {
        if (meshes.IsEvicted(id)) meshes.Restore(id);
    };
    const auto texture = [&](uint32_t id) {
        if (textures.IsEvicted(id)) textures.Restore(id);
    };
    for (auto [entity, renderable] : registry.view<RenderableComponent>().each()) {
        if (anyInactive && !Activation::IsActive(registry, entity)) continue;
        mesh(renderable.meshID);
        for (const uint32_t id : {renderable.albedoTextureID, renderable.normalTextureID, renderable.ormTextureID, renderable.overlayTextureID,
                                  renderable.glossTextureID}) {
            texture(id);
        }
    }
    for (auto [entity, lod] : registry.view<LodStateComponent>().each()) {
        if (anyInactive && !Activation::IsActive(registry, entity)) continue;
        for (const LodStateComponent::Level& level : lod.levels) mesh(level.meshID);
    }
    if (DecalPool* decals = DecalPool::Find(registry); decals != nullptr && DecalPool::Any(registry)) {
        for (const DecalLook& look : decals->Looks()) {
            for (const uint32_t id : {look.albedoTextureID, look.normalTextureID, look.ormTextureID, look.overlayTextureID, look.glossTextureID}) texture(id);
        }
    }
}

// Every SURFACE of a mesh, its textures resolved once per mesh (see the call in SyncResources).
void resolveSectionTextures(MeshRegistry& meshes, TextureRegistry& textures, uint32_t meshID, uint64_t textureGeneration,
                            bool decodeColour) {
    GpuMesh* gpuMesh = meshes.GetMutable(meshID);
    if (!gpuMesh || (gpuMesh->sectionTextureGeneration == textureGeneration && gpuMesh->sectionDecodesColour == decodeColour)) return;

    gpuMesh->sectionTextureGeneration = textureGeneration;
    gpuMesh->sectionDecodesColour = decodeColour;

    for (MeshSection& section : gpuMesh->sections) {
        const MeshMaterial& surface = section.material;

        // The same three fallbacks the entity path uses, and the same
        // reasons: white multiplies to nothing, a flat normal points
        // straight out, and a neutral ORM is 1 in every channel.
        section.albedoTextureID = surface.albedoTexturePath.empty()
                                ? textures.GetWhiteTexture()
                                : textures.Acquire(surface.albedoTexturePath, decodeColour,
                                                   textures.GetCheckerTexture());
        section.normalTextureID = surface.normalTexturePath.empty()
                                ? textures.GetFlatNormalTexture()
                                : textures.Acquire(surface.normalTexturePath, false,
                                                   textures.GetFlatNormalTexture());
        section.ormTextureID = surface.ormTexturePath.empty()
                             ? textures.GetNeutralOrmTexture()
                             : textures.Acquire(surface.ormTexturePath, false,
                                                textures.GetNeutralOrmTexture());
    }
}

// The files a level of detail has been refused for, so that a crowd of units sharing one says so once.
struct LodRefusals {
    std::set<std::string> said;
};

void refuseLevel(entt::registry& registry, const std::string& path, const char* why) {
    LodRefusals* refusals = registry.ctx().find<LodRefusals>();
    if (refusals == nullptr) refusals = &registry.ctx().emplace<LodRefusals>();
    if (refusals->said.insert(path + why).second) {
        SUPERSONIC_LOG_WARN("RenderSystem") << "Level of detail " << path << " is not used: " << why << "." << std::endl;
    }
}

// What a drawn entity adds to the level of detail counts, in a scene that has levels.
void countLevel(const entt::registry& registry, entt::entity entity, const GpuMesh& mesh, RenderSystem::Stats& stats) {
    stats.lodTriangles += mesh.indexCount / 3;
    const auto* state = registry.try_get<LodStateComponent>(entity);
    if (state == nullptr || state->levels.empty()) return;
    const uint32_t level = state->Current() != nullptr ? state->level : 0u;
    uint32_t& counter = level == 0 ? stats.lodDrawn0 : level == 1 ? stats.lodDrawn1 : level == 2 ? stats.lodDrawn2 : stats.lodDrawnFar;
    ++counter;
}

// The mesh an entity is drawn with this frame: its level of detail's, when Lod::Update chose one (HK3), else its own.
uint32_t drawnMesh(const entt::registry& registry, entt::entity entity, const RenderableComponent& renderable, bool anyLevels) {
    if (anyLevels) {
        if (const auto* state = registry.try_get<LodStateComponent>(entity)) {
            if (const LodStateComponent::Level* level = state->Current()) return level->meshID;
        }
    }
    return renderable.meshID;
}

} // namespace

float RenderSystem::YRankFor(bool ySort, float worldY, float offset) {
    return ySort ? worldY + offset : kNoYRank;
}

float RenderSystem::YRankOf(const RenderableComponent& renderable, const glm::mat4& world) {
    return YRankFor(renderable.ySort, world[3].y, renderable.ySortOffset);
}

void RenderSystem::SortTransparentDraws(std::vector<TransparentDraw>& draws) {
    std::sort(draws.begin(), draws.end(),
              [](const TransparentDraw& lhs, const TransparentDraw& rhs) {
                  // The sorting layer (S15) is the FIRST key and overrules the
                  // depth below: a blended draw writes no depth, so its draw order
                  // IS the picture, and a layer is how a 2D scene says "this strip
                  // is in front of that one" whatever the camera's angle makes of
                  // their distances. Layer 0 for every draw is today's order.
                  if (lhs.sortLayer != rhs.sortLayer) return lhs.sortLayer < rhs.sortLayer;

                  // Back to front: the farthest along the view direction is
                  // drawn first, so nearer surfaces composite over it.
                  //
                  // NaN last (FloatOrdering.hpp): an entity at NaN is culled as
                  // visible, and a comparator that is false both ways against NaN is
                  // not a strict weak ordering, so the draws around it came out of
                  // order. For real depths this is the plain comparison.
                  if (DescendingNaNLast(lhs.viewDepth, rhs.viewDepth)) return true;
                  if (DescendingNaNLast(rhs.viewDepth, lhs.viewDepth)) return false;

                  // Ascending: a HIGHER sort key is drawn later, which is to say
                  // on top - matching what the opaque pass means by it and what
                  // a person authoring a HUD expects.
                  if (lhs.sortKey != rhs.sortKey) return lhs.sortKey < rhs.sortKey;

                  // The y rank (S15): a LOWER world y is drawn later, on top. Descending,
                  // so the highest rank is first, a draw without ySort (+infinity) is the
                  // farthest of its group, and a NaN is last (FloatOrdering.hpp, for the
                  // reason the depth above has it). After the key, so an authored key
                  // keeps its meaning and y orders only the draws that share one.
                  if (DescendingNaNLast(lhs.yRank, rhs.yRank)) return true;
                  if (DescendingNaNLast(rhs.yRank, lhs.yRank)) return false;

                  // Gather order, which makes this a TOTAL order. Without it
                  // two draws agreeing on both keys are left to std::sort, and
                  // introsort is free to order equal elements however it
                  // pleases - a flicker whose cause is the standard library.
                  return lhs.gathered < rhs.gathered;
              });
}

std::vector<RenderSystem::BlendRun> RenderSystem::BlendRuns(const std::vector<TransparentDraw>& sorted) {
    std::vector<BlendRun> runs;
    for (uint32_t i = 0; i < static_cast<uint32_t>(sorted.size()); ++i) {
        if (runs.empty() || runs.back().blend != sorted[i].blend || runs.back().biased != sorted[i].biased ||
            runs.back().surfaceShader != sorted[i].surfaceShader) {
            runs.push_back(BlendRun{i, 0, sorted[i].blend, sorted[i].biased, sorted[i].surfaceShader});
        }
        ++runs.back().count;
    }
    return runs;
}

BlendEquation RenderSystem::EquationFor(MaterialComponent::BlendMode blend) {
    switch (blend) {
    case MaterialComponent::BlendMode::Additive: return BlendEquation::Add;
    case MaterialComponent::BlendMode::Premultiplied: return BlendEquation::Premultiplied;
    case MaterialComponent::BlendMode::Alpha:
    default: return BlendEquation::Mix;
    }
}

// `surface` is the mesh section being drawn, or nullptr for a mesh that has
// only one - in which case the entity's own material describes it, exactly as
// it did before sections existed.
//
// WHAT A SURFACE OVERRIDES AND WHAT IT DOES NOT is the whole question here, and
// it is decided per field rather than wholesale:
//
//   albedo    MULTIPLIED by the entity's, because the entity's default is white
//             and white is the identity. That is what keeps a script tinting a
//             unit red, or flashing it past white on a hit, working across a
//             model with eight surfaces - it dims or brightens all of them
//             instead of replacing one.
//   roughness,
//   metallic  REPLACED, because the entity's defaults are 0.4 and 0.1 and
//             neither is an identity for a multiply. Multiplying would make
//             every surface of every imported model rougher and less metallic
//             than the file said, which reads as the lighting being wrong.
//   emissive  REPLACED, so a surface a file marked as glowing glows and its
//             neighbours do not.
//   cutoff    the SURFACE's when it names one, the entity's otherwise. It was
//             the entity's always, and the entity's is copied from the first
//             surface on import - so a MASK leaf packed behind an opaque
//             surface was cut at zero and drew as a solid rectangle. A widening
//             rather than a replacement, so the inspector's Alpha Cutoff slider
//             still reaches a surface that says nothing about alpha.
PushConstantData RenderSystem::BuildRecord(const entt::registry& registry, entt::entity entity,
                                           const glm::mat4& model, const MeshMaterial* surface, uint32_t surfaceShader) {
    PushConstantData push{};
    push.model = model;

    // Which environment lights this draw. Resolved once per frame by the
    // renderer; zero - the scene-wide environment - when nothing resolved it,
    // which is also what PushConstantData defaults to.
    if (const auto* renderable = registry.try_get<RenderableComponent>(entity)) {
        push.probeIndex = renderable->probeSlot;
    }

    if (const auto* material = registry.try_get<MaterialComponent>(entity)) {
        if (material->unlit) push.flags |= PushConstantData::kUnlit;
        push.albedoColor = material->albedoColor;
        // w is the alpha cutoff. Zero is no cutout, which is also what every
        // caller that builds a push constant by hand leaves it at.
        push.material = glm::vec4(material->roughness, material->metallic, ShaderNumbers::Finite(material->ao, 1.0f),
                                  material->alphaCutoff);
        push.emissive = glm::vec4(ShaderNumbers::Colour(material->emissiveColor, material->emissiveStrength),
                                  ShaderNumbers::Finite(material->occlusionStrength, 1.0f));

        // Which texture coordinate transform this draw samples through.
        // Resolved once per frame by MaterialSystem::GatherUvTransforms, and
        // zero - the identity slot - when nothing resolved it, which is also
        // what an ungathered material and a hand-built push constant both
        // leave it at.
        push.SetUvSlot(material->uvSlot);
    } else {
        push.albedoColor = glm::vec4(1.0f);
        push.material = glm::vec4(0.4f, 0.1f, 1.0f, 0.0f);
        // No material means no map either, and the neutral map's red is 1 -
        // so a strength of 1 over it still resolves to no occlusion at all.
        push.emissive = glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
    }

    // AFTER both branches, deliberately. An entity that has never been given a
    // MaterialComponent is exactly the case a freshly imported multi-surface
    // model is in, and folding this into the branch above would leave those
    // drawing every surface in the same default grey - which is the bug this
    // whole change exists to fix, reintroduced one level down.
    if (surface != nullptr && surface->present) {
        // Re-materialised first, if the entity named this surface. HUSK tells
        // its teams apart exactly this way: one model, BODY and DARK swapped
        // for a teal set or a rust set depending on who owns the unit.
        const MeshMaterial resolved =
            RenderSystem::ResolveSurface(*surface,
                                         registry.try_get<SurfaceOverridesComponent>(entity));

        // MULTIPLIED, not replaced, and this is the line that keeps a hit flash
        // working: the entity's albedo defaults to white, so an un-tinted unit
        // shows its team colour exactly, and one flashed past white blooms in
        // its team colour rather than losing it.
        push.albedoColor *= resolved.baseColor;
        push.material.x = resolved.roughness;
        push.material.y = resolved.metallic;
        push.emissive = glm::vec4(ShaderNumbers::Colour(resolved.emissiveColor, resolved.emissiveStrength),
                                  ShaderNumbers::Finite(resolved.occlusionStrength, 1.0f));

        // The cutoff, WHEN THIS SURFACE NAMES ONE. It used to be the entity's
        // always, and the entity's is copied from the FIRST surface on import -
        // so a leaf card packed as the fourth surface of a model whose first is
        // opaque was cut at zero, which is not cut at all. A fence, a grate or a
        // leaf behind any opaque surface drew as a solid rectangle, and there
        // was no authoring mistake to find: the file said MASK and the engine
        // read it and dropped it one surface later.
        //
        // Only when it names one, so this is a widening rather than a
        // replacement. A surface that says nothing about alpha leaves the
        // entity's cutoff standing, which is what keeps the inspector's Alpha
        // Cutoff slider working on an imported model - a straight replacement
        // would make that control silently inert on everything multi-material.
        if (resolved.alphaCutoff > 0.0f) {
            push.material.w = resolved.alphaCutoff;
        }
    }

    // The emissive map (HK12), where the sync put it in the overlay slot. Not for a surface of a mesh with several, which draws the file's own maps with
    // a black overlay: the switch there would multiply the section's glow by nothing. Nor for a surface shader's draw, which the sync gave no map.
    if (surface == nullptr && surfaceShader == 0) {
        const auto* renderable = registry.try_get<RenderableComponent>(entity);
        if (renderable && renderable->emissiveMapped) push.flags |= PushConstantData::kEmissiveMap;

        // The soil blend (HK11), likewise where the sync put it in the five slots. The entity's UV transform does not apply (the shader reads the mesh's
        // own UV and scales it for the soils), a blended ground is not cut out, and the scale rides where a joint count would: it is not skinned.
        const auto* material = registry.try_get<MaterialComponent>(entity);
        if (renderable && renderable->soilBlended && material) {
            push.flags |= PushConstantData::kSoilBlend;
            push.SetUvSlot(0);
            push.material.w = 0.0f;
            push.skinJointCount = std::bit_cast<int32_t>(SoilBlendMath::Scale(material->soilBlend.scale));
        }
    }

    // LAST of the material's say, after the surface branch too: a 2D sprite
    // repurposes albedoColor, material and emissive, and either branch above
    // writing one of them afterwards would undo its packing. A sprite is a
    // single-surface quad, so today the surface branch never runs for one; the
    // order is what keeps that from mattering.
    if (const auto* material = registry.try_get<MaterialComponent>(entity)) {
        RenderSystem::ApplySprite2D(*material, push);
    }

    // A draw made with a game's surface shader carries the material's twelve numbers where the lit values were, over
    // everything above (HK9). Only when the draw is made with it: one whose shader could not be used is the stock draw.
    if (surfaceShader != 0) {
        if (const auto* material = registry.try_get<MaterialComponent>(entity)) {
            push.albedoColor = material->surfaceParams[0];
            push.material = material->surfaceParams[1];
            push.emissive = material->surfaceParams[2];
        }
    }

    // A highlight (HS20) over everything above, so that whatever the material, the surface or the sprite said stays what it was underneath. A surface shader's record
    // is the game's twelve numbers, which a highlight does not claim. Nothing authored is written; an entity with none writes the bytes it always wrote.
    if (surfaceShader == 0) {
        if (const auto* highlight = registry.try_get<HighlightComponent>(entity)) RenderSystem::ApplyHighlight(*highlight, push);
    }

    // Both passes go through this one function, so the shadow pass skins with
    // no further change. The -1 default stands for everything else.
    if (const auto* skin = registry.try_get<SkinnedMeshComponent>(entity)) {
        push.skinPaletteBase = skin->paletteBase;
        push.skinJointCount = static_cast<int32_t>(skin->jointMatrices.size());
    }
    return push;
}

bool RenderSystem::UsesEmissiveMap(const MaterialComponent& material, uint32_t surfaceShader) {
    return !material.unlit && surfaceShader == 0 && !material.emissiveTexturePath.empty();
}

bool RenderSystem::UsesSoilBlend(const MaterialComponent& material, uint32_t surfaceShader, bool skinned) {
    return material.soilBlend.enabled && !material.soilBlend.weightMapPath.empty() && !material.unlit && surfaceShader == 0 && !skinned;
}

void RenderSystem::ApplyHighlight(const HighlightComponent& highlight, PushConstantData& push) {
    const glm::vec3 colour = glm::vec3(push.albedoColor) * highlight.tint;
    const float alpha = push.albedoColor.a;
    const glm::vec3 glow = ShaderNumbers::Change(highlight.glow);
    if ((push.flags & PushConstantData::kSprite2D) != 0) {
        // The base is albedoColor and the lights' tint is emissive.rgb (ApplySprite2D); emissive.w is the lighting height.
        push.albedoColor = glm::vec4(colour + glow, alpha);
        push.emissive = glm::vec4(glm::vec3(push.emissive) * highlight.tint, push.emissive.w);
    } else if ((push.flags & PushConstantData::kUnlit) != 0) {
        push.albedoColor = glm::vec4(colour + glow, alpha);   // the unlit exit of shader.frag reads no emission
    } else {
        push.albedoColor = glm::vec4(colour, alpha);
        push.emissive += glm::vec4(glow, 0.0f);                         // w is the occlusion strength
    }
}

void RenderSystem::ApplySprite2D(const MaterialComponent& material, PushConstantData& push) {
    if (material.unlit && material.sprite2D.enabled) {
        const MaterialComponent::Sprite2DLight& sprite = material.sprite2D;
        const glm::vec3 tint(material.albedoColor);

        push.flags |= PushConstantData::kSprite2D;
        if (sprite.normalYDown) push.flags |= PushConstantData::kNormalYDown;
        push.flags = PackLightMask(push.flags, sprite.lightMask);

        // The ambient multiplies here, on the CPU, so the shader's base is the
        // same one multiply the plain unlit path already does.
        push.albedoColor = glm::vec4(tint * sprite.ambient, material.albedoColor.a);

        // The tint again WITHOUT the ambient, for the light term: a lamp is
        // not dimmed by the room it shines in. And the lighting height, which
        // is not the transform's z - in a 2D scene that is draw order.
        push.emissive = glm::vec4(tint, sprite.height);

        // x is the overlay's strength; w stays the cutoff, which the discard
        // above every exit of shader.frag reads for every path alike.
        push.material = glm::vec4(sprite.overlayStrength, 0.0f, 0.0f, material.alphaCutoff);

        // Standing up: the switch, and the base line in y, which the flat
        // sprite left at zero. Without the switch y stays zero, so a sprite
        // that never asked writes the bytes it always wrote.
        if (sprite.vertical) {
            push.flags |= PushConstantData::kVertical2D;
            push.material.y = sprite.verticalBaseY;
        }

        // The highlight: its strength in z, where zero is the off switch the
        // shader tests, and its power in probeIndex - an int only the PBR exit
        // reads, which a sprite never reaches - as the float's own bits, so
        // nothing is rounded. Only when it is on, so probeIndex is otherwise
        // what the gather put there.
        if (sprite.specularStrength > 0.0f) {
            push.material.z = sprite.specularStrength;
            push.probeIndex = std::bit_cast<int32_t>(sprite.specularPower);

            // A baked light's eye: the switch, and the eye's y in
            // skinJointCount - which only the skinned vertex path reads, and
            // only while skinPaletteBase is not -1. A skinned draw has both
            // overwritten by the skin block after this, and the shader takes
            // the switch only from a draw whose skinPaletteBase is still -1, so
            // it keeps its joints and goes without. Only with a highlight, the
            // one thing the eye enters.
            if (sprite.bakedEye) {
                push.flags |= PushConstantData::kBakedEye2D;
                push.skinJointCount = std::bit_cast<int32_t>(sprite.bakedEyeY);
            }
        }

        // The light pass's alpha test: a switch alone; the intensity it needs
        // is the frame's (Light2DAlphaTest, the 2D light header).
        if (sprite.lightAlphaTest) push.flags |= PushConstantData::kLightAlphaTest2D;

        // A light's own shadows: a switch alone; the strips are the frame's
        // (scene binding 13).
        if (sprite.lightShadows) push.flags |= PushConstantData::kLightShadows2D;
    }

    // Any path, not only a sprite's: every exit of shader.frag honours it. And
    // only on a blended material, because a premultiplied colour composited by
    // an opaque pipeline would simply be a darker colour.
    if (material.transparent && material.blend == MaterialComponent::BlendMode::Premultiplied) {
        push.flags |= PushConstantData::kPremultiplied;
    }
}

namespace {

// Whether `entity` is in `skip`, ascending by handle: what the fog of war hides of an effects world (EffectsWorld::HiddenByFog). Null skips nothing.
bool isSkipped(const std::vector<entt::entity>* skip, entt::entity entity) {
    return skip != nullptr && std::binary_search(skip->begin(), skip->end(), entity,
                                                 [](entt::entity a, entt::entity b) { return entt::to_integral(a) < entt::to_integral(b); });
}

} // namespace

void RenderSystem::GatherParticleDraws(const entt::registry& registry, const glm::vec3& viewPosition,
                                        const glm::vec3& viewDirection, std::vector<ParticleDraw>& particles) {
    particles.clear();
    AppendParticleDraws(registry, viewPosition, viewDirection, particles);
}

void RenderSystem::AppendParticleDraws(const entt::registry& registry, const glm::vec3& viewPosition,
                                       const glm::vec3& viewDirection, std::vector<ParticleDraw>& particles,
                                       const std::vector<entt::entity>* skip) {
    // Reserved against every emitter's POOL, not against the live count. A pool
    // is what the emitter has already paid for, so the upper bound is free to
    // read and the alternative is a second pass over the same memory. Twenty
    // thousand of these is 640 KB that would otherwise be reallocated and
    // recopied about fifteen times on the way up.
    {
        size_t pooled = 0;
        for (auto entity : registry.view<ParticleEmitterComponent>()) {
            pooled += registry.get<ParticleEmitterComponent>(entity).particles.size();
        }
        particles.reserve(particles.size() + pooled);
    }

    const bool anyInactive = Activation::Any(registry);
    const bool fogged = FogAsks(registry, &FogExtras::particles);
    for (auto entity : registry.view<ParticleEmitterComponent>()) {
        // A switched-off emitter draws nothing: its particles are frozen, not shown.
        if (anyInactive && !Activation::IsActive(registry, entity)) continue;
        if (isSkipped(skip, entity) || (fogged && FogHides(registry, entity))) continue;
        const auto& emitter = registry.get<ParticleEmitterComponent>(entity);

        ParticleKey key;
        key.blend = EquationFor(emitter.blend);
        key.unlit = emitter.unlit;
        if (!emitter.texturePath.empty()) {
            key.textured = true;
            key.textureID = emitter.textureID;
            key.meshID = emitter.quadMeshID;
        }

        for (const auto& particle : emitter.particles) {
            if (!particle.active) continue;

            const float age = particle.maxLifetime > 0.0f ? particle.lifetime / particle.maxLifetime : 0.0f;

            // The atlas cell the particle shows (GatherParticleUvTransforms): the first, or floor(lived x cells), the last at the very end. A cell past the
            // block is the identity. `age` above is the part of the life still to come.
            int32_t uvSlot = 0;
            if (emitter.uvSlotCount > 0) {
                uint64_t cell = 0;
                if (emitter.frameOverLife) {
                    const uint64_t cells = std::min<uint64_t>(static_cast<uint64_t>(emitter.atlasColumns) * emitter.atlasRows, uint64_t{1} << 32);
                    const double lived = particle.maxLifetime > 0.0f ? glm::clamp(1.0 - static_cast<double>(age), 0.0, 1.0) : 0.0;
                    cell = std::min(static_cast<uint64_t>(lived * static_cast<double>(cells)), cells - 1);
                }
                if (cell < emitter.uvSlotCount) uvSlot = emitter.uvSlotBase + static_cast<int32_t>(cell);
            }

            particles.push_back(ParticleDraw{
                particle.position,
                particle.color,
                emitter.particleSize * glm::clamp(age, 0.15f, 1.0f),
                glm::dot(particle.position - viewPosition, viewDirection),
                static_cast<uint32_t>(particles.size()),
                key,
                uvSlot});
        }
    }
}

void RenderSystem::GatherEffectDraws(const entt::registry& registry, const Frustum& frustum, const glm::vec3& viewPosition,
                                     std::vector<ParticleDraw>& draws, std::vector<glm::mat4>& models, const entt::registry* effects) {
    models.clear();
    const glm::vec3 viewDirection = frustum.ViewDirection();
    // What the fog of war hides of the effects world, when `effects` is the one `registry` holds: the effects of a unit it hides (core/FogExtras.hpp).
    std::vector<entt::entity> hiddenParticles;   // no allocation unless the fog hides some
    std::vector<entt::entity> hiddenBeams;
    const EffectsWorld* world = effects != nullptr ? EffectsWorld::Find(registry) : nullptr;
    if (world != nullptr && &world->Registry() == effects) {
        hiddenParticles = world->HiddenByFog(registry, &FogExtras::particles);
        hiddenBeams = world->HiddenByFog(registry, &FogExtras::beams);
    }
    GatherParticleDraws(registry, viewPosition, viewDirection, draws);
    if (effects != nullptr) AppendParticleDraws(*effects, viewPosition, viewDirection, draws, &hiddenParticles);
    AppendBeamDraws(registry, frustum, viewPosition, draws, models);
    if (effects != nullptr) AppendBeamDraws(*effects, frustum, viewPosition, draws, models, &hiddenBeams);
}

void RenderSystem::AppendBeamDraws(const entt::registry& registry, const Frustum& frustum, const glm::vec3& viewPosition,
                                   std::vector<ParticleDraw>& draws, std::vector<glm::mat4>& models, const std::vector<entt::entity>* skip) {
    const glm::vec3 viewDirection = frustum.ViewDirection();
    const bool anyInactive = Activation::Any(registry);
    const bool fogged = FogAsks(registry, &FogExtras::beams);
    for (auto entity : registry.view<BeamComponent>()) {
        if (anyInactive && !Activation::IsActive(registry, entity)) continue;
        if (isSkipped(skip, entity) || (fogged && FogHides(registry, entity))) continue;
        const auto& beam = registry.get<BeamComponent>(entity);
        const std::optional<Beams::Segment> segment = Beams::SegmentOf(registry, entity);
        if (!segment) continue;
        const glm::vec3 middle = 0.5f * (segment->tail + segment->head);
        const std::optional<glm::mat4> model =
            Beams::Model(segment->tail, segment->head, beam.width, Beams::ToEye(frustum, viewPosition, middle));
        if (!model) continue;

        ParticleKey key;
        key.textured = true;
        key.textureID = beam.textureID;
        key.meshID = beam.quadMeshID;
        key.blend = EquationFor(beam.blend);
        key.unlit = beam.unlit;
        ParticleDraw draw{middle, beam.color, 0.0f, glm::dot(middle - viewPosition, viewDirection), static_cast<uint32_t>(draws.size()), key, 0};
        draw.model = static_cast<int32_t>(models.size());
        models.push_back(*model);
        draws.push_back(draw);
    }
}

void RenderSystem::SortParticleDraws(std::vector<ParticleDraw>& draws) {
    std::sort(draws.begin(), draws.end(),
              [](const ParticleDraw& lhs, const ParticleDraw& rhs) {
                  // Back to front, exactly as the blended pass above - NaN last, for
                  // the same reason.
                  if (DescendingNaNLast(lhs.viewDepth, rhs.viewDepth)) return true;
                  if (DescendingNaNLast(rhs.viewDepth, lhs.viewDepth)) return false;

                  // And gather order, which is what makes it total. See
                  // ParticleDraw::gathered: a burst of particles shares one
                  // spawn position, so equal depths here are the rule.
                  return lhs.gathered < rhs.gathered;
              });
}

uint32_t RenderSystem::GatherParticleUvTransforms(entt::registry& registry, std::vector<UvTransform>& table, uint32_t capacity) {
    // One block per grid, found by the grid: few emitters share a frame, so a linear search, which allocates nothing after the first frame.
    struct Grid {
        uint32_t columns;
        uint32_t rows;
        bool flips;
        int32_t base;
        uint32_t count;
    };
    static thread_local std::vector<Grid> grids;
    static thread_local std::vector<ParticleEmitterComponent*> takers;
    grids.clear();
    takers.clear();
    const auto gridOf = [](const ParticleEmitterComponent& emitter) {
        size_t i = 0;
        while (i < grids.size() && (grids[i].columns != emitter.atlasColumns || grids[i].rows != emitter.atlasRows)) ++i;
        return i;
    };

    const bool anyInactive = Activation::Any(registry);
    for (auto entity : registry.view<ParticleEmitterComponent>()) {
        ParticleEmitterComponent& emitter = registry.get<ParticleEmitterComponent>(entity);
        emitter.uvSlotBase = 0;
        emitter.uvSlotCount = 0;
        // A picture cut into more than one cell, on an emitter that is drawn.
        if (emitter.texturePath.empty() || static_cast<uint64_t>(emitter.atlasColumns) * emitter.atlasRows <= 1) continue;
        if (anyInactive && !Activation::IsActive(registry, entity)) continue;
        if (std::none_of(emitter.particles.begin(), emitter.particles.end(), [](const Particle& p) { return p.active; })) continue;

        const size_t grid = gridOf(emitter);
        if (grid == grids.size()) grids.push_back(Grid{emitter.atlasColumns, emitter.atlasRows, false, 0, 0});
        grids[grid].flips = grids[grid].flips || emitter.frameOverLife;
        takers.push_back(&emitter);
    }

    uint64_t dropped = 0;
    for (Grid& grid : grids) {
        // Every cell where one of the grid's emitters flips through them, else the first.
        const uint64_t cells = grid.flips ? static_cast<uint64_t>(grid.columns) * grid.rows : 1;
        const uint64_t room = table.size() < capacity ? capacity - table.size() : 0;
        grid.base = static_cast<int32_t>(table.size());
        grid.count = static_cast<uint32_t>(std::min(cells, room));
        dropped += cells - grid.count;
        for (uint32_t cell = 0; cell < grid.count; ++cell) {
            glm::vec2 scale(1.0f);
            glm::vec2 offset(0.0f);
            SpriteAnimationSystem::CellTransform(grid.columns, grid.rows, cell, scale, offset);
            table.push_back(MakeUvTransform(scale, 0.0f, offset));
        }
    }

    for (ParticleEmitterComponent* emitter : takers) {
        const Grid& grid = grids[gridOf(*emitter)];
        emitter->uvSlotBase = grid.base;
        emitter->uvSlotCount = grid.count;
    }
    return static_cast<uint32_t>(std::min<uint64_t>(dropped, std::numeric_limits<uint32_t>::max()));
}

glm::mat4 RenderSystem::BillboardModel(const glm::vec3& position, float size, const glm::vec3& right, const glm::vec3& up) {
    // right x up points from the quad back at the eye, so the basis keeps the quad's winding.
    return glm::mat4(glm::vec4(right * size, 0.0f), glm::vec4(up * size, 0.0f), glm::vec4(glm::cross(right, up) * size, 0.0f),
                     glm::vec4(position, 1.0f));
}

void RenderSystem::PlanParticleRuns(const std::vector<ParticleDraw>& sorted, std::vector<ParticleRun>& out) {
    out.clear();
    for (size_t i = 0; i < sorted.size(); ++i) {
        if (out.empty() || !(out.back().key == sorted[i].key)) {
            out.push_back(ParticleRun{static_cast<uint32_t>(i), 1, sorted[i].key});
        } else {
            ++out.back().count;
        }
    }
}

uint64_t RenderSystem::ResourceSignature(const MeshComponent* mesh,
                                         const MaterialComponent* material,
                                         uint64_t meshGeneration,
                                         uint64_t textureGeneration,
                                         bool decodesColourTextures,
                                         bool skinned) {
    uint64_t signature = MixSignature(1469598103934665603ull, &meshGeneration,
                                      sizeof(meshGeneration));
    signature = MixSignature(signature, &textureGeneration, sizeof(textureGeneration));

    // The colour space the albedo is uploaded in. As a byte of its own, not
    // folded into a generation, so a mode switch and a reload cannot cancel.
    const unsigned char colourSpace = decodesColourTextures ? 1 : 0;
    signature = MixSignature(signature, &colourSpace, 1);

    // A marker per field, so "no MeshComponent" cannot hash the same as one
    // holding empty strings - they resolve to different meshes.
    const unsigned char present = 1;
    const unsigned char absent = 0;

    if (mesh) {
        signature = MixSignature(signature, &present, 1);
        signature = MixSignature(signature, mesh->primitiveType.data(),
                                 mesh->primitiveType.size());
        signature = MixSignature(signature, &present, 1);
        signature = MixSignature(signature, mesh->filePath.data(), mesh->filePath.size());
        // The game's own geometry selects a mesh as surely as a path does, so
        // it belongs here: without it, a component switched from one uploaded
        // key to another would keep drawing the first one for ever, because
        // nothing else about the entity changed.
        signature = MixSignature(signature, &present, 1);
        signature = MixSignature(signature, mesh->meshKey.data(), mesh->meshKey.size());
    } else {
        signature = MixSignature(signature, &absent, 1);
    }

    if (material) {
        signature = MixSignature(signature, &present, 1);
        signature = MixSignature(signature, material->albedoTexturePath.data(),
                                 material->albedoTexturePath.size());
        signature = MixSignature(signature, &present, 1);
        signature = MixSignature(signature, material->normalTexturePath.data(),
                                 material->normalTexturePath.size());
        signature = MixSignature(signature, &present, 1);
        signature = MixSignature(signature, material->ormTexturePath.data(),
                                 material->ormTexturePath.size());
        // The overlay selects a texture as surely as the other three. Its colour
        // space is the albedo's, already mixed above.
        signature = MixSignature(signature, &present, 1);
        signature = MixSignature(signature, material->overlayTexturePath.data(),
                                 material->overlayTexturePath.size());
        // And the gloss map, for the same reason: it is a fifth binding.
        signature = MixSignature(signature, &present, 1);
        signature = MixSignature(signature, material->glossTexturePath.data(),
                                 material->glossTexturePath.size());
        // And the emissive map (HK12), which takes the overlay slot of a LIT surface: the path selects a texture, and the unlit switch decides whether
        // it is used. Mixed only when one is named, so a surface without one signs as it always did.
        if (!material->emissiveTexturePath.empty()) {
            const unsigned char unlit = material->unlit ? 1 : 0;
            signature = MixSignature(signature, &present, 1);
            signature = MixSignature(signature, material->emissiveTexturePath.data(), material->emissiveTexturePath.size());
            signature = MixSignature(signature, &unlit, 1);
        }
        // And the soil blend (HK11), which takes all five slots: its five paths, and what decides whether they are used (lit, and not skinned, which
        // another component says). Mixed only when the block is on, so a surface without one signs as it always did.
        if (material->soilBlend.enabled) {
            const MaterialComponent::SoilBlend& soil = material->soilBlend;
            for (const std::string* path : {&soil.weightMapPath, &soil.soilAPath, &soil.soilBPath, &soil.soilCPath, &soil.soilDPath}) {
                signature = MixSignature(signature, &present, 1);
                signature = MixSignature(signature, path->data(), path->size());
            }
            const unsigned char how[] = {static_cast<unsigned char>(material->unlit ? 1 : 0), static_cast<unsigned char>(skinned ? 1 : 0)};
            signature = MixSignature(signature, how, sizeof(how));
        }
        // A surface shader is a pipeline the sync resolves for the surface's blend (HK9). Mixed only when one is named, so a
        // surface without one signs as it always did.
        if (!material->surfaceShaderPath.empty()) {
            const unsigned char state[] = {static_cast<unsigned char>(material->transparent ? 1 : 0),
                                           static_cast<unsigned char>(material->groundBias ? 1 : 0),
                                           static_cast<unsigned char>(material->blend)};
            signature = MixSignature(signature, &present, 1);
            signature = MixSignature(signature, material->surfaceShaderPath.data(), material->surfaceShaderPath.size());
            signature = MixSignature(signature, state, sizeof(state));
        }
    } else {
        signature = MixSignature(signature, &absent, 1);
    }

    // Zero is what "never resolved" means on the component, so it must not be
    // an answer. Folding it onto one rather than reserving a bit: the collision
    // this introduces is between two inputs one of which hashes to zero, and
    // costs a redundant re-resolve rather than a stale one.
    return signature == 0 ? 1ull : signature;
}

MeshMaterial RenderSystem::ResolveSurface(const MeshMaterial& fromFile,
                                          const SurfaceOverridesComponent* overrides) {
    if (overrides == nullptr || !fromFile.present) return fromFile;

    const SurfaceOverride* entry = overrides->Find(fromFile.name);
    if (entry == nullptr) return fromFile;

    // The MAPS are kept, the numbers are replaced. An override says what colour
    // a surface is, not what shape it is - so a model whose BODY has a normal
    // map keeps that map when the team colour lands on it, and only the values
    // that were being replaced are replaced.
    MeshMaterial out = fromFile;
    out.baseColor = entry->albedoColor;
    out.roughness = entry->roughness;
    out.metallic = entry->metallic;
    out.emissiveColor = entry->emissiveColor;
    out.emissiveStrength = entry->emissiveStrength;
    return out;
}

// The levels of detail (HK3): each level's file resolved to a mesh id once, cached on LodStateComponent until the files or the levels change.
void RenderSystem::ResolveLevels(entt::registry& registry, MeshRegistry& meshes, TextureRegistry& textures, AnimationLibrary* rigs,
                                 bool decodeColour) {
    // A component taken away, or left with no levels, takes its state with it: the entity draws its own mesh again.
    std::vector<entt::entity> stale;
    for (const entt::entity entity : registry.view<LodStateComponent>()) {
        const auto* lod = registry.try_get<LodComponent>(entity);
        if (lod == nullptr || lod->levels.empty()) stale.push_back(entity);
    }
    registry.remove<LodStateComponent>(stale.begin(), stale.end());

    const uint64_t meshGeneration = meshes.Generation();
    const uint64_t textureGeneration = textures.Generation();
    const bool anyInactive = Activation::Any(registry);

    for (auto entity : registry.view<LodComponent, RenderableComponent>()) {
        const LodComponent& lod = registry.get<LodComponent>(entity);
        if (lod.levels.empty() || (anyInactive && !Activation::IsActive(registry, entity))) continue;

        const auto* mesh = registry.try_get<MeshComponent>(entity);
        const bool skinned = registry.all_of<SkinnedMeshComponent>(entity);

        uint64_t signature = MixSignature(1469598103934665603ull, &meshGeneration, sizeof(meshGeneration));
        const unsigned char how[2] = {rigs != nullptr, rigs == nullptr && skinned};
        signature = MixSignature(signature, how, sizeof(how));
        if (mesh) signature = MixSignature(signature, mesh->filePath.data(), mesh->filePath.size());
        for (const LodLevel& level : lod.levels) {
            const size_t length = level.filePath.size();
            signature = MixSignature(signature, &length, sizeof(length));
            signature = MixSignature(signature, level.filePath.data(), length);
            signature = MixSignature(signature, &level.distance, sizeof(level.distance));
            signature = MixSignature(signature, &level.unskinned, sizeof(level.unskinned));
        }
        if (signature == 0) signature = 1;

        auto& state = registry.get_or_emplace<LodStateComponent>(entity);
        if (signature != state.signature) {
            state.signature = signature;
            state.levels.clear();

            // Acquired before any level's, because an Acquire may move the library's entries.
            uint32_t unitRig = AnimationLibrary::kInvalidSkeleton;
            if (rigs != nullptr && mesh != nullptr && !mesh->filePath.empty()) unitRig = rigs->Acquire(mesh->filePath);
            const bool rigged = rigs != nullptr ? unitRig != AnimationLibrary::kInvalidSkeleton : skinned;

            for (const LodLevel& level : lod.levels) {
                if (level.filePath.empty()) continue;
                const uint32_t meshID = meshes.Acquire("", level.filePath);
                if (meshID == meshes.GetCubeMesh()) {
                    refuseLevel(registry, level.filePath, "it does not load");
                    continue;
                }
                if (rigged && !level.unskinned) {
                    bool same = false;
                    if (rigs != nullptr) {
                        const uint32_t levelRig = rigs->Acquire(level.filePath);
                        const Skeleton* ours = rigs->GetSkeleton(unitRig);
                        const Skeleton* theirs = rigs->GetSkeleton(levelRig);
                        same = ours != nullptr && theirs != nullptr && Lod::RigMatches(*ours, *theirs);
                    }
                    if (!same) {
                        refuseLevel(registry, level.filePath, rigs != nullptr ? "its rig is not the unit's (mark it unskinned to draw it rigid)"
                                                                     : "there is no rig library to compare its rig in (mark it unskinned to draw it rigid)");
                        continue;
                    }
                }
                state.levels.push_back({level.distance, meshID, level.unskinned});
            }
            std::stable_sort(state.levels.begin(), state.levels.end(),
                             [](const LodStateComponent::Level& a, const LodStateComponent::Level& b) { return a.distance < b.distance; });
        }

        // Every level's surfaces, as the entity's own mesh's are: guarded by the mesh, so a level a crowd shares is resolved once.
        for (const LodStateComponent::Level& level : state.levels) {
            resolveSectionTextures(meshes, textures, level.meshID, textureGeneration, decodeColour);
        }
    }
}

void RenderSystem::SyncResources(entt::registry& registry, MeshRegistry& meshes, TextureRegistry& textures,
                                 AnimationLibrary* rigs, SurfaceShaders* surfaces) {
    // Uploads happen here, before recording starts, because both registries
    // submit transfer command buffers of their own.
    // Tilemaps first, because a map's mesh is written onto its renderable here
    // and the loop below reads it. Before the generation is sampled, too: a
    // map that was replaced this frame has bumped it, and sampling afterwards
    // is what makes every other entity re-resolve against the new value now
    // rather than one frame late.
    TilemapSystem::Sync(registry, meshes);
    // And the heightmap terrains (S25), for the same reason: the mesh behind a MeshComponent whose primitive is "Heightmap" is baked from the entity's
    // HeightfieldCollider, written onto its renderable here, and the loop below must neither resolve nor overwrite it. A Replace bumps the generation, so
    // it is before the sampling too.
    HeightmapTerrainSystem::Sync(registry, meshes);

    // What a trim let go (HU13) that something here still holds is read back first, under the same ids: a component whose signature has not moved is not
    // resolved again, and these uploads belong before the frame is recorded like every other in this function.
    if (meshes.EvictedCount() > 0 || textures.EvictedCount() > 0) restoreHeld(registry, meshes, textures);

    const uint64_t meshGeneration = meshes.Generation();
    const uint64_t textureGeneration = textures.Generation();

    // Whether a colour texture is decoded from sRGB on read, for the whole
    // scene (RenderSettings::SceneEncoding). A scene that never said is linear,
    // which decodes, as every scene always has. Normal and ORM maps are data
    // in every mode and never ask.
    const RenderSettings* renderSettings = registry.ctx().find<RenderSettings>();
    const bool decodeColour = renderSettings == nullptr || renderSettings->decodesColourTextures();

    // A switched-off entity resolves nothing (core/Activation.hpp): it is not drawn, so its mesh and textures are not
    // uploaded, and the first frame it is drawn pays for them - which is also the frame it is resolved in, because this
    // runs before the draw gather.
    const bool anyInactive = Activation::Any(registry);

    // Textured emitters (HK14): their picture, acquired like a material's albedo, and the unit quad their particles are drawn as. Here because both may upload.
    // Beams (HP9): their picture (white without one) and the same quad. Of the simulation registry and of the effects world's.
    const auto resolveEffects = [&](entt::registry& source, bool sourceHasInactive) {
        for (auto entity : source.view<ParticleEmitterComponent>()) {
            ParticleEmitterComponent& emitter = source.get<ParticleEmitterComponent>(entity);
            if (emitter.texturePath.empty() || (sourceHasInactive && !Activation::IsActive(source, entity))) continue;
            emitter.textureID = textures.Acquire(emitter.texturePath, decodeColour, textures.GetCheckerTexture());
            emitter.quadMeshID = meshes.Acquire("Quad", "");
        }
        for (auto entity : source.view<BeamComponent>()) {
            BeamComponent& beam = source.get<BeamComponent>(entity);
            if (sourceHasInactive && !Activation::IsActive(source, entity)) continue;
            beam.textureID = beam.texturePath.empty() ? textures.GetWhiteTexture()
                                                      : textures.Acquire(beam.texturePath, decodeColour, textures.GetCheckerTexture());
            beam.quadMeshID = meshes.Acquire("Quad", "");
        }
    };
    resolveEffects(registry, anyInactive);
    if (EffectsWorld* effects = EffectsWorld::Find(registry)) resolveEffects(effects->Registry(), Activation::Any(effects->Registry()));

    // Decals (HP4): their materials' maps, decoded as a surface's are, and the unit quad they are drawn as. The DecalComponents' materials are read by the pool's housekeeping.
    if (DecalPool::Any(registry)) {
        DecalPool* decals = &DecalPool::For(registry);
        decals->Prune(registry);
        decals->quadMeshID = meshes.Acquire("Quad", "");
        for (DecalLook& look : decals->Looks()) {
            if (look.resolved && look.textureGeneration == textureGeneration && look.decodedColour == decodeColour) continue;
            const MaterialAsset& asset = look.asset;
            look.albedoTextureID = asset.albedoTexturePath.empty() ? textures.GetWhiteTexture()
                                                                   : textures.Acquire(asset.albedoTexturePath, decodeColour, textures.GetCheckerTexture());
            look.normalTextureID = asset.normalTexturePath.empty() ? textures.GetFlatNormalTexture()
                                                                   : textures.Acquire(asset.normalTexturePath, false, textures.GetFlatNormalTexture());
            look.ormTextureID = asset.ormTexturePath.empty() ? textures.GetNeutralOrmTexture()
                                                             : textures.Acquire(asset.ormTexturePath, false, textures.GetNeutralOrmTexture());
            look.overlayTextureID = textures.GetBlackTexture();
            look.glossTextureID = textures.GetWhiteTexture();
            look.textureGeneration = textureGeneration;
            look.decodedColour = decodeColour;
            look.resolved = true;
        }
    }

    auto view = registry.view<RenderableComponent>();
    for (auto entity : view) {
        auto& renderable = view.get<RenderableComponent>(entity);
        if (anyInactive && !Activation::IsActive(registry, entity)) continue;

        auto* meshComponent = registry.try_get<MeshComponent>(entity);
        const auto* materialComponent = registry.try_get<MaterialComponent>(entity);

        // Nothing that decides these ids has changed, so neither have they.
        // Only the RESOLUTION is skipped - three hash-map lookups, each building
        // its key by concatenating strings.
        const bool skinned = materialComponent && materialComponent->soilBlend.enabled && registry.all_of<SkinnedMeshComponent>(entity);
        uint64_t signature = ResourceSignature(meshComponent, materialComponent,
                                               meshGeneration, textureGeneration, decodeColour, skinned);
        // What a game's key names now. A key is often uploaded after the entity was first seen (a fog overlay, a generated string), and uploading a NEW key moves
        // nothing else: without this the entity would never be resolved again.
        if (meshComponent != nullptr && !meshComponent->meshKey.empty()) {
            const uint32_t named = meshes.Find(meshComponent->meshKey);
            signature = MixSignature(signature, &named, sizeof(named));
        }
        const bool resolve = signature != renderable.resourceSignature;
        const bool neverResolved = renderable.resourceSignature == 0;

        if (resolve) {
            renderable.resourceSignature = signature;

            // A tilemap's mesh is the sync above's to decide, and BOTH halves
            // of this are skipped for one. The second half is the one that
            // would bite: an empty map is handed kInvalidMesh so that it draws
            // nothing, and the fallback below would hand it the cube instead.
            if (registry.all_of<TilemapComponent>(entity)) {
                // Owned above.
            } else if (registry.all_of<NineSliceComponent>(entity)) {
                // A world nine-slice's mesh is the sync below the loop's to decide (S15), for the same reason a map's is: a box that bakes to
                // nothing is handed the invalid id so that it draws nothing, and the fallback below would hand it the cube. It ignores a
                // MeshComponent on the same entity, as a tilemap does.
            } else if (HeightmapTerrainSystem::Owns(meshComponent)) {
                // A heightmap terrain's mesh is the sync above the loop's to decide (S25): MeshRegistry::Acquire has never heard of the primitive, and would answer
                // the cube. One that bakes to nothing (no collider, a file that is not there, a grid over the cap) is the invalid id, and draws nothing.
            } else if (meshComponent != nullptr && !meshComponent->meshKey.empty()) {
                // GEOMETRY THE GAME BUILT. Found, never acquired: it exists
                // because something uploaded it, and there is no file or
                // primitive to build it from if it does not.
                //
                // A key that names nothing yet: an entity never resolved draws
                // nothing (its id starts at 0, which is the built-in cube, and a
                // cube nobody asked for is wrong for a game that may not own
                // one); one that drew something keeps it until the new geometry
                // is there. The key's id is in the signature above, so the first
                // sync after the upload comes back here. test_device holds all
                // three.
                const uint32_t found = meshes.Find(meshComponent->meshKey);
                if (found != MeshRegistry::kInvalidMesh) renderable.meshID = found;
                else if (neverResolved) renderable.meshID = MeshRegistry::kInvalidMesh;
            } else if (const auto* mesh = meshComponent) {
                renderable.meshID = meshes.Acquire(mesh->primitiveType, mesh->filePath);
            } else if (renderable.meshID == MeshRegistry::kInvalidMesh) {
                renderable.meshID = meshes.GetCubeMesh();
            }
        }

        // A model was assigned in the inspector and the file has now been
        // parsed, so what it says about its own surface can be copied onto the
        // entity. Exactly once, and only ever because someone asked: see the
        // comment on the flag for why this is not a standing rule.
        //
        // Folded into this loop rather than given a walk of its own - a second
        // pass over every entity every frame to service a flag set by a drag
        // would cost more than the feature is worth.
        if (meshComponent && meshComponent->importMaterialOnResolve) {
            meshComponent->importMaterialOnResolve = false;

            if (const MeshMaterial* imported = meshes.GetMaterial(renderable.meshID);
                imported && imported->present) {
                if (auto* material = registry.try_get<MaterialComponent>(entity)) {
                    MaterialSystem::ApplyImportedMaterial(*imported, *material);

                    // The ids above were resolved from the material this just
                    // replaced. Zero is what "never resolved" means, so the
                    // next frame re-reads the textures the file named.
                    renderable.resourceSignature = 0;
                }
            }
        }

        // NOT gated, and the comment on SkinnedMeshComponent::bindBoundsMin is
        // why: the pose bounds are a union against the bind box, and they are
        // only safe from feeding back into themselves because this line resets
        // them from the static mesh every frame. That comment says in as many
        // words that the coupling "would break silently the moment that refresh
        // was gated on anything". The first draft of this change gated it.
        //
        // It costs nothing to leave out of the skip. Get is a bounds check and
        // an index into a vector; it is Acquire above that builds strings.
        if (const GpuMesh* gpuMesh = meshes.Get(renderable.meshID)) {
            renderable.localBoundsMin = gpuMesh->boundsMin;
            renderable.localBoundsMax = gpuMesh->boundsMax;
        }

        // Every SURFACE of the mesh, resolved once per mesh rather than once per
        // entity. A model is authored as several named surfaces and they used
        // to be merged down to one material, first wins - a monument of stone
        // and gold arrived entirely stone, and 48 of HUSK's 58 models arrived
        // in a single flat colour for the same reason.
        //
        // Guarded on the texture generation and not on `resolve`, because the
        // answer belongs to the MESH: eighty units sharing one model resolve it
        // once between them, and a reloaded texture bumps the generation so
        // nothing is left pointing at the image it replaced.
        //
        // And on the colour space, for the reason the entity signature mixes
        // it: a scene switching its encoding moves no generation, and without
        // this every model would keep the albedo upload of the mode before.
        resolveSectionTextures(meshes, textures, renderable.meshID, textureGeneration, decodeColour);

        if (!resolve) continue;

        // The material's own shader (HK9), built here so that the first frame it draws never waits for it. 0 when the
        // material names none or the shader cannot be built, and the draw is then the stock one.
        renderable.surfaceShaderID = 0;
        if (surfaces && materialComponent && !materialComponent->surfaceShaderPath.empty()) {
            const SurfaceVariant variant{materialComponent->transparent, EquationFor(materialComponent->blend),
                                         materialComponent->transparent && materialComponent->groundBias};
            renderable.surfaceShaderID = surfaces->Resolve(materialComponent->surfaceShaderPath, variant);
        }

        // A soil blend (HK11) takes all five slots, so it is resolved in place of the material's own maps. Not on a mesh of several surfaces, each of which
        // draws its file's own maps: there the block leaves the slots, and so the sampler and the cut-out shadow, as they are without it.
        const GpuMesh* ownMesh = meshes.Get(renderable.meshID);
        const bool severalSurfaces = ownMesh != nullptr && ownMesh->sections.size() > 1;
        renderable.soilBlended = materialComponent && !severalSurfaces && UsesSoilBlend(*materialComponent, renderable.surfaceShaderID, skinned);

        // Both texture paths used to be fields nothing read.
        if (const auto* material = materialComponent; material && renderable.soilBlended) {
            const MaterialComponent::SoilBlend& soil = material->soilBlend;
            // The weights are DATA, like a normal map. An unnamed soil is white (its slot's neutral), a file that cannot be read the checkerboard;
            // a weight map that cannot be read is white, an even mix of the four.
            const auto colour = [&](const std::string& path) {
                return path.empty() ? textures.GetWhiteTexture() : textures.Acquire(path, decodeColour, textures.GetCheckerTexture());
            };
            renderable.albedoTextureID = textures.Acquire(soil.weightMapPath, false, textures.GetWhiteTexture());
            renderable.normalTextureID = colour(soil.soilAPath);
            renderable.ormTextureID = colour(soil.soilBPath);
            renderable.overlayTextureID = colour(soil.soilCPath);
            renderable.glossTextureID = colour(soil.soilDPath);
            renderable.emissiveMapped = false;
            static bool warnedEmissiveLost = false;
            if (!material->emissiveTexturePath.empty() && !warnedEmissiveLost) {
                warnedEmissiveLost = true;
                SUPERSONIC_LOG_WARN("RenderSystem") << "a material has a soil blend, which takes every map slot; its emissive map (" << material->emissiveTexturePath
                                                       << ") is not used." << std::endl;
            }
        } else if (material) {
            renderable.albedoTextureID = material->albedoTexturePath.empty()
                                       ? textures.GetWhiteTexture()
                                       : textures.Acquire(material->albedoTexturePath, decodeColour,
                                                          textures.GetCheckerTexture());
            // srgb=false: a normal map holds directions, not colour, so it must
            // not be gamma-decoded on read.
            renderable.normalTextureID = material->normalTexturePath.empty()
                                       ? textures.GetFlatNormalTexture()
                                       : textures.Acquire(material->normalTexturePath, false,
                                                          textures.GetFlatNormalTexture());
            // srgb=false for the same reason as the normal map, and it matters
            // more here: these are three numbers per texel the shader
            // multiplies straight into roughness, metallic and occlusion, so a
            // transfer function applied on read bends all three at once.
            renderable.ormTextureID = material->ormTexturePath.empty()
                                    ? textures.GetNeutralOrmTexture()
                                    : textures.Acquire(material->ormTexturePath, false,
                                                       textures.GetNeutralOrmTexture());
            // COLOUR, like the albedo, and decoded exactly when the albedo is:
            // a baked light term is authored in the same space as the picture
            // it lights. Black when unnamed or unreadable, which adds nothing -
            // a checkerboard added over a sprite would be a worse way to say a
            // file is missing than the sprite simply unlit.
            renderable.overlayTextureID = material->overlayTexturePath.empty()
                                        ? textures.GetBlackTexture()
                                        : textures.Acquire(material->overlayTexturePath, decodeColour,
                                                           textures.GetBlackTexture());
            // An emissive map (HK12) takes that slot on a lit surface, over whatever overlay it names (which a lit surface never read). Colour, and
            // black when unreadable, so that a missing file adds no glow it never had.
            renderable.emissiveMapped = UsesEmissiveMap(*material, renderable.surfaceShaderID);
            if (renderable.emissiveMapped) {
                static bool warnedOverlayLost = false;
                if (!material->overlayTexturePath.empty() && !warnedOverlayLost) {
                    warnedOverlayLost = true;
                    SUPERSONIC_LOG_WARN("RenderSystem") << "a lit material names both an emissive map and an overlay map; the emissive map takes the slot and the overlay ("
                                                           << material->overlayTexturePath << ") is not used." << std::endl;
                }
                renderable.overlayTextureID = textures.Acquire(material->emissiveTexturePath, decodeColour, textures.GetBlackTexture());
            }
            // DATA, like the ORM map: a gloss is a multiplier, and a transfer
            // function applied on read would bend it. White when unnamed, so a
            // strength alone is a uniform gloss; black when named and
            // unreadable, so a missing file adds no highlight it never had,
            // rather than a full one.
            renderable.glossTextureID = material->glossTexturePath.empty()
                                      ? textures.GetWhiteTexture()
                                      : textures.Acquire(material->glossTexturePath, false,
                                                         textures.GetBlackTexture());
        } else {
            renderable.albedoTextureID = textures.GetWhiteTexture();
            renderable.normalTextureID = textures.GetFlatNormalTexture();
            renderable.ormTextureID = textures.GetNeutralOrmTexture();
            renderable.overlayTextureID = textures.GetBlackTexture();
            renderable.glossTextureID = textures.GetWhiteTexture();
            renderable.emissiveMapped = false;
        }
    }

    // The world nine-slices (S15), AFTER the loop and not with the tilemaps before it: a slice's bake reads the size of the picture its
    // renderable names, and that id is what the loop above has just resolved (before it, a slice's first frame would be baked against the
    // white texture's 1x1, and a re-imported picture against the id it had before). It writes the renderable's mesh id and bounds itself,
    // for the same reason: the loop's own refresh of them has already passed. A replace here bumps the mesh generation, so every entity
    // re-resolves next frame, as a tilemap's does.
    NineSliceSystem::Sync(registry, meshes, textures);

    // The levels of detail last: a level's mesh replaces only what is DRAWN, so nothing above reads it.
    ResolveLevels(registry, meshes, textures, rigs, decodeColour);
}

RenderSystem::ShadowAlpha RenderSystem::ShadowAlphaFor(const MaterialComponent* material) {
    ShadowAlpha alpha{};
    if (!material) return alpha;

    // A cutoff decides, whether or not the surface is also blended. The two are
    // documented as meaning something together - blend what survives the cut -
    // and what survives the cut is exactly what should cast. Reading
    // `transparent` first would quietly overrule an authored cutoff.
    if (material->alphaCutoff > 0.0f) {
        alpha.cutoff = material->alphaCutoff;
        alpha.baseAlpha = material->albedoColor.a;
        return alpha;
    }

    // Blended, and with nothing said about where it stops. It does not cast.
    //
    // `transparent` has exactly one meaning in this renderer - the blended
    // pipeline, which turns depth writes OFF - and a surface that declines to
    // occlude in the camera's depth buffer has no business occluding in the
    // light's. It cannot cast a partial shadow either: a shadow map records
    // "blocked" or "not blocked" and has no third answer, so the choice is
    // between nothing and a solid black rectangle, and the rectangle is the one
    // that is definitely wrong.
    //
    // Not silently final: a pane that should cast where it is solid says so
    // with a cutoff, which is the line above.
    alpha.casts = !material->transparent;
    return alpha;
}

void RenderSystem::GatherShadowCasters(entt::registry& registry, MeshRegistry& meshes,
                                       TextureRegistry& textures,
                                       std::vector<ShadowCaster>& out) {
    out.clear();

    const bool anyInactive = Activation::Any(registry);
    const bool anyLevels = !registry.view<LodStateComponent>().empty();

    auto view = registry.view<WorldTransformComponent, RenderableComponent>();
    for (auto entity : view) {
        const auto& world = view.get<WorldTransformComponent>(entity);
        const auto& renderable = view.get<RenderableComponent>(entity);

        if (!renderable.isVisible || !renderable.castsShadow) continue;
        if (anyInactive && !Activation::IsActive(registry, entity)) continue;

        // Before the mesh lookup and the eight-corner transform, so a pane of
        // glass costs one try_get rather than the whole caster.
        const auto* material = registry.try_get<MaterialComponent>(entity);
        ShadowAlpha alpha = ShadowAlphaFor(material);
        if (!alpha.casts) continue;

        // The level the CAMERA chose: a unit casts the shadow of the mesh it is drawn with (HK3).
        const uint32_t meshID = drawnMesh(registry, entity, renderable, anyLevels);
        const GpuMesh* mesh = meshes.Get(meshID);
        if (!mesh || mesh->indexCount == 0) continue;

        ShadowCaster caster;
        caster.model = world.matrix;
        caster.vertexBuffer = mesh->vertexBuffer->GetBuffer();
        caster.indexBuffer = mesh->indexBuffer->GetBuffer();
        caster.indexCount = mesh->indexCount;
        caster.meshID = meshID;

        // The eight-corner transform, done once for the frame instead of once
        // per pass. The bounds do not depend on which light is looking.
        Frustum::TransformAABB(world.matrix, renderable.localBoundsMin,
                               renderable.localBoundsMax, caster.worldMin, caster.worldMax);

        if (const auto* skin = registry.try_get<SkinnedMeshComponent>(entity)) {
            caster.skinPaletteBase = skin->paletteBase;
            caster.skinJointCount = static_cast<int32_t>(skin->jointMatrices.size());
        }

        // A blended ground (HK11) is solid: binding 0 is its weight map, whose alpha is a share of soil D and not a hole.
        if (renderable.soilBlended) alpha.cutoff = 0.0f;

        if (alpha.cutoff > 0.0f) {
            // Resolved HERE rather than in the depth pass, and that is not a
            // convenience. AcquireMaterialSet allocates, updates and can throw;
            // the depth pass runs eighteen times a frame with a render pass
            // open, and throwing out of the middle of one is not a failure this
            // engine could report. Once per frame, outside every render pass,
            // it is an ordinary call.
            //
            // A null set means the registry's pool is exhausted, which it has
            // already logged. Leaving the cutoff at zero degrades to the solid
            // rectangle this commit replaces, which beats a draw with nothing
            // bound at set 1 - and it makes "a positive cutoff has a set" true
            // by construction, so the depth pass needs no second check.
            if (const vk::DescriptorSet set =
                    textures.AcquireMaterialSet(renderable.albedoTextureID,
                                                renderable.normalTextureID,
                                                renderable.ormTextureID,
                                                renderable.overlayTextureID,
                                                renderable.glossTextureID,
                                                material && material->clampToEdge)) {
                caster.alphaCutoff = alpha.cutoff;
                caster.baseAlpha = alpha.baseAlpha;
                caster.materialSet = set;
                caster.contentStamp = textures.ContentStamp(renderable.albedoTextureID);

                // Only on this branch. An opaque caster never samples its
                // albedo, so gathering a transform for one would be work that
                // reaches nothing - and it would put a number into the pass
                // signature that cannot change what the pass draws.
                if (material) {
                    caster.uvTransform = MakeUvTransform(material->uvScale,
                                                         material->uvRotation,
                                                         material->uvOffset);
                }
            }
        }

        // ONE CASTER PER CUT-OUT SURFACE, and one for the whole mesh otherwise.
        //
        // Everything above resolved a single material set from the ENTITY's
        // texture ids, which are the first surface's. That is right for a
        // single-material model and wrong for every other kind: a model whose
        // holes are on its fourth surface cast the silhouette of its first, and
        // a model whose FIRST surface is the cut-out one cut every other
        // surface against that surface's albedo at its own UVs - a chassis with
        // leaf-shaped holes in it, in all eighteen depth passes, cached by the
        // shadow cache so it looked stable and deliberate.
        //
        // Split only where a surface actually names a cutoff. A mesh whose
        // surfaces all cut at zero keeps the single whole-mesh caster it always
        // had, so the common case - and every one of HUSK's 166 materials,
        // which are all OPAQUE - does exactly the work it did before.
        const bool anySurfaceCuts =
            std::any_of(mesh->sections.begin(), mesh->sections.end(),
                        [](const MeshSection& section) {
                            return section.material.present && section.material.alphaCutoff > 0.0f;
                        });

        if (!anySurfaceCuts || mesh->sections.size() < 2) {
            out.push_back(caster);
            continue;
        }

        for (const MeshSection& section : mesh->sections) {
            if (section.indexCount == 0) continue;

            ShadowCaster surfaceCaster = caster;
            surfaceCaster.firstIndex = section.firstIndex;
            surfaceCaster.indexCount = section.indexCount;

            const MeshMaterial resolved =
                ResolveSurface(section.material,
                               registry.try_get<SurfaceOverridesComponent>(entity));

            if (resolved.alphaCutoff > 0.0f) {
                // This surface's own texture, so the holes are the ones this
                // surface has. Resolved here for the same reason the entity's
                // was: the depth pass runs with a render pass open and cannot
                // afford a call that allocates.
                if (const vk::DescriptorSet set =
                        textures.AcquireMaterialSet(section.albedoTextureID,
                                                    section.normalTextureID,
                                                    section.ormTextureID,
                                                    textures.GetBlackTexture(),
                                                    textures.GetWhiteTexture(),
                                                    material && material->clampToEdge)) {
                    surfaceCaster.alphaCutoff = resolved.alphaCutoff;
                    surfaceCaster.baseAlpha = alpha.baseAlpha * resolved.baseColor.a;
                    surfaceCaster.materialSet = set;
                    surfaceCaster.contentStamp = textures.ContentStamp(section.albedoTextureID);
                }
            } else {
                // An opaque surface of a model that has a cut-out one somewhere
                // else. It occludes everywhere and must not inherit the
                // entity-level cut resolved above, or a solid chassis would
                // develop the holes of the leaf beside it.
                surfaceCaster.alphaCutoff = 0.0f;
                surfaceCaster.baseAlpha = 1.0f;
                surfaceCaster.materialSet = vk::DescriptorSet{};
                surfaceCaster.contentStamp = 0;
                surfaceCaster.uvTransform = UvTransform{};
            }

            out.push_back(surfaceCaster);
        }
    }

    // Solid casters first. The depth pass then changes pipeline once instead of
    // once per run of casters, and never at all in a scene with no cut-out
    // surface in it. Not stable: the order within each half reaches nothing but
    // the mesh-rebind batching and the pass signature, and both only need it to
    // be the SAME order every frame, which it is for a given input.
    std::partition(out.begin(), out.end(), [](const ShadowCaster& caster) {
        return caster.alphaCutoff <= 0.0f;
    });
}

uint64_t RenderSystem::MixSignature(uint64_t signature, const void* data, size_t bytes) {
    const auto* bytesIn = static_cast<const unsigned char*>(data);
    for (size_t i = 0; i < bytes; ++i) {
        signature ^= bytesIn[i];
        signature *= 1099511628211ull;
    }
    return signature;
}

uint64_t RenderSystem::DigestPalette(uint64_t signature, const glm::mat4* matrices, size_t count) {
    // Odd multipliers and rotations, each step one-to-one, so one changed word always changes the answer.
    constexpr uint64_t kPrimeA = 0x9E3779B185EBCA87ull;
    constexpr uint64_t kPrimeB = 0xC2B2AE3D27D4EB4Full;
    static_assert(sizeof(glm::mat4) % sizeof(uint64_t) == 0, "the palette is read in whole words");

    uint64_t hash = (signature ^ static_cast<uint64_t>(count)) * kPrimeA;
    const auto* bytes = reinterpret_cast<const unsigned char*>(matrices);
    for (size_t i = 0; i < count * sizeof(glm::mat4); i += sizeof(uint64_t)) {
        uint64_t word = 0;
        std::memcpy(&word, bytes + i, sizeof(word));
        hash ^= std::rotl(word * kPrimeB, 31) * kPrimeA;
        hash = std::rotl(hash, 27) * kPrimeA + kPrimeB;
    }
    hash ^= hash >> 33;
    hash *= kPrimeB;
    return hash ^ (hash >> 29);
}

uint64_t RenderSystem::ShadowPassSignature(const std::vector<ShadowCaster>& casters,
                                           const glm::mat4& lightViewProj,
                                           const Frustum& lightFrustum,
                                           uint64_t seed) {
    // ONE walk over the casters, with the light matrix mixed in ahead of the
    // first visible one. It used to be two walks - a count, then the mixing -
    // which was every caster frustum-tested twice per pass, for up to eighteen
    // passes a frame; the same tests in the same order fold the same bytes in
    // the same sequence, so the signature is bit for bit what it was, and a
    // cache keyed on it keeps every entry it had.
    //
    // The count is mixed in even when nothing is visible, so an empty pass and
    // a pass whose casters all left are not confused with a pass that has not
    // run.
    //
    // A pass nothing is visible in is a clear to the far depth, whatever the light
    // matrix is: the matrix decides where a caster would land, and there is none.
    // Mixing it anyway re-recorded a camera-following cascade (four 2048x2048
    // depth targets, cleared and stored, drawing nothing) on every frame a
    // scrolling camera moved by a shadow texel - 64 MB of writes a frame in a
    // game that has no shadow casters at all, which a slow memory bus pays for.
    // The first frame still records (a new signature), and so does the frame a
    // last caster leaves (it differs from the one with the caster in it).
    uint32_t visible = 0;
    uint64_t signature = seed;

    for (const ShadowCaster& caster : casters) {
        if (!lightFrustum.IntersectsAABB(caster.worldMin, caster.worldMax)) continue;

        if (visible == 0) signature = MixSignature(seed, &lightViewProj, sizeof(lightViewProj));
        ++visible;

        signature = MixSignature(signature, &caster.model, sizeof(caster.model));
        signature = MixSignature(signature, &caster.worldMin, sizeof(caster.worldMin));
        signature = MixSignature(signature, &caster.worldMax, sizeof(caster.worldMax));
        signature = MixSignature(signature, &caster.meshID, sizeof(caster.meshID));
        signature = MixSignature(signature, &caster.skinPaletteBase, sizeof(caster.skinPaletteBase));
        signature = MixSignature(signature, &caster.skinJointCount, sizeof(caster.skinJointCount));

        // The buffer HANDLE, not only the id. MeshRegistry::Replace moves new
        // buffers over an existing id, so a reloaded asset keeps its id and
        // would otherwise leave a shadow of the geometry it replaced.
        const VkBuffer buffer = static_cast<VkBuffer>(caster.vertexBuffer);
        signature = MixSignature(signature, &buffer, sizeof(buffer));
        signature = MixSignature(signature, &caster.indexCount, sizeof(caster.indexCount));

        // WHICH run of indices, not only how many. Two surfaces of one mesh can
        // have the same index count - a cube of six quads is the ordinary case -
        // so without this the cache cannot tell "the leaf casts" from "the panel
        // beside it casts", and a change that swapped which surface cuts would
        // serve the shadow map recorded before it.
        signature = MixSignature(signature, &caster.firstIndex, sizeof(caster.firstIndex));

        // What the cut is made against. Miss any of these three and the cache
        // serves a shadow map recorded before the material changed: edit a
        // leaf's cutoff and up to eighteen passes keep the silhouette it used
        // to have, looking entirely plausible. Nothing diagnoses that.
        //
        // The descriptor SET, for the same reason the vertex buffer handle is
        // here rather than the mesh id: ReplaceRGBA swaps an image under a
        // stable texture id and rebuilds the set, so the id alone is not a
        // statement about the pixels.
        signature = MixSignature(signature, &caster.alphaCutoff, sizeof(caster.alphaCutoff));
        signature = MixSignature(signature, &caster.baseAlpha, sizeof(caster.baseAlpha));

        // A scrolling cut-out is the fourth way the silhouette changes while
        // the gather sees nothing move: same entity, same transform, same
        // mesh, same texture, different holes. Miss it and a flipbooked or
        // scrolled caster keeps the shadow of whichever frame was cached.
        signature = MixSignature(signature, &caster.uvTransform, sizeof(caster.uvTransform));
        const VkDescriptorSet materialSet = static_cast<VkDescriptorSet>(caster.materialSet);
        signature = MixSignature(signature, &materialSet, sizeof(materialSet));
        if (caster.contentStamp != 0) signature = MixSignature(signature, &caster.contentStamp, sizeof(caster.contentStamp));
    }

    if (visible == 0) return MixSignature(seed, &visible, sizeof(visible));
    return MixSignature(signature, &visible, sizeof(visible));
}

void RenderSystem::RenderDepthOnly(
    const std::vector<ShadowCaster>& casters,
    VulkanPipeline& pipeline,
    VulkanPipeline& cutoutPipeline,
    vk::CommandBuffer commandBuffer,
    vk::DescriptorSet sceneSet,
    const glm::mat4& lightViewProj,
    const Frustum& lightFrustum,
    Stats& stats) {

    commandBuffer.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline.GetPipeline());
    // Bound for the joint palette at binding 2. The depth pass reads nothing
    // else from set 0 - the light's transform arrives premultiplied in the push
    // constant - but a skinned draw cannot skin without it.
    commandBuffer.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, pipeline.GetLayout(),
                                     VulkanPipeline::kSceneSet, 1, &sceneSet, 0, nullptr);

    uint32_t boundMesh = MeshRegistry::kInvalidMesh;

    // The casters arrive partitioned - solid first - so this flips at most once
    // per pass, and stays false entirely in a scene with no cut-out surfaces.
    bool onCutoutPipeline = false;
    vk::DescriptorSet boundMaterialSet{};

    for (const ShadowCaster& caster : casters) {
        // Cull against the LIGHT's frustum here, not the camera's: an object
        // behind the viewer can still cast a shadow into view. This is the only
        // work in the loop that depends on which pass is running, which is why
        // everything else was worth hoisting out of it.
        if (!lightFrustum.IntersectsAABB(caster.worldMin, caster.worldMax)) {
            ++stats.shadowCulled;
            continue;
        }
        ++stats.shadowDrawn;

        // Crossing from the solid run into the cut-out one. The two pipeline
        // layouts are identically defined - same set layouts, same push range -
        // so set 0 survives the switch and is not rebound.
        VulkanPipeline& active = caster.alphaCutoff > 0.0f ? cutoutPipeline : pipeline;
        if ((caster.alphaCutoff > 0.0f) != onCutoutPipeline) {
            onCutoutPipeline = caster.alphaCutoff > 0.0f;
            commandBuffer.bindPipeline(vk::PipelineBindPoint::eGraphics, active.GetPipeline());
        }

        if (caster.meshID != boundMesh) {
            const vk::Buffer buffers[] = { caster.vertexBuffer };
            const vk::DeviceSize offsets[] = { 0 };
            commandBuffer.bindVertexBuffers(0, 1, buffers, offsets);
            commandBuffer.bindIndexBuffer(caster.indexBuffer, 0, vk::IndexType::eUint32);
            boundMesh = caster.meshID;
        }

        // Tracked separately from the mesh: two entities can share one mesh and
        // cut against different textures, and keying this off meshID would give
        // the second one the first one's holes.
        if (caster.materialSet && caster.materialSet != boundMaterialSet) {
            commandBuffer.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, active.GetLayout(),
                                             VulkanPipeline::kMaterialSet, 1,
                                             &caster.materialSet, 0, nullptr);
            boundMaterialSet = caster.materialSet;
        }

        // World matrix so a child follows its parent, plus this light's
        // transform - the depth pass has no other use for the scene UBO.
        // Premultiplied on the CPU: two matrices would be the whole 128-byte
        // push constant budget, leaving nothing for the skinning indices. The
        // per-vertex skin matrix still composes correctly on the right.
        ShadowPushConstantData push{};
        push.viewProjModel = lightViewProj * caster.model;
        push.skinPaletteBase = caster.skinPaletteBase;
        push.skinJointCount = caster.skinJointCount;
        push.alphaCutoff = caster.alphaCutoff;
        push.baseAlpha = caster.baseAlpha;
        push.uvTransform = caster.uvTransform;
        // Both stages, because the range declares both, and vkCmdPushConstants
        // requires the mask given here to name every stage the range does.
        // Pushing a vertex-only range against a layout claiming two is a
        // validation error on every shadow draw - the comment beside
        // pushConstantStages in the renderer records that being learned once.
        commandBuffer.pushConstants(
            active.GetLayout(),
            vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment,
            0, sizeof(ShadowPushConstantData), &push);

        // firstIndex, not zero. A caster is one run of indices now rather than
        // always a whole mesh, which is what lets a cut-out surface be cut
        // against its OWN texture instead of the first surface's.
        commandBuffer.drawIndexed(caster.indexCount, 1, caster.firstIndex, 0, 0);
    }
}

void RenderSystem::GatherDepthPrepassDraws(entt::registry& registry, MeshRegistry& meshes, std::vector<ShadowCaster>& out, uint32_t layerMask) {
    out.clear();

    const bool anyInactive = Activation::Any(registry);
    const bool anyLevels = !registry.view<LodStateComponent>().empty();
    const auto cuts = [](const MeshSection& section) { return section.material.present && section.material.alphaCutoff > 0.0f; };

    auto view = registry.view<WorldTransformComponent, RenderableComponent>();
    for (auto entity : view) {
        const auto& world = view.get<WorldTransformComponent>(entity);
        const auto& renderable = view.get<RenderableComponent>(entity);

        if (!renderable.isVisible) continue;
        if (anyInactive && !Activation::IsActive(registry, entity)) continue;
        if (!CameraViews::Draws(renderable.renderLayers, layerMask)) continue;

        // The level of detail's mesh, as the scene and shadow passes draw it (HK3).
        const uint32_t meshID = drawnMesh(registry, entity, renderable, anyLevels);
        const GpuMesh* mesh = meshes.Get(meshID);
        if (!mesh || mesh->indexCount == 0) continue;

        // The scene pass's own two questions about the material (GatherDraws, and the discard in shader.frag). A soil-blended ground of one surface is
        // not cut out (BuildRecord zeroes its cutoff, since binding 0 is its weight map: HK11); the sections of a mesh with several keep theirs.
        const auto* material = registry.try_get<MaterialComponent>(entity);
        const bool solidGround = renderable.soilBlended && mesh->sections.size() < 2;
        if (material != nullptr && (material->transparent || (material->alphaCutoff > 0.0f && !solidGround))) continue;

        ShadowCaster draw;
        draw.model = world.matrix;
        draw.vertexBuffer = mesh->vertexBuffer->GetBuffer();
        draw.indexBuffer = mesh->indexBuffer->GetBuffer();
        draw.indexCount = mesh->indexCount;
        draw.meshID = meshID;
        Frustum::TransformAABB(world.matrix, renderable.localBoundsMin, renderable.localBoundsMax, draw.worldMin, draw.worldMax);
        if (const auto* skin = registry.try_get<SkinnedMeshComponent>(entity)) {
            draw.skinPaletteBase = skin->paletteBase;
            draw.skinJointCount = static_cast<int32_t>(skin->jointMatrices.size());
        }

        // One surface takes the entity's material, which was asked above (the scene pass does the same).
        if (mesh->sections.size() < 2 || std::none_of(mesh->sections.begin(), mesh->sections.end(), cuts)) {
            out.push_back(draw);
            continue;
        }
        for (const MeshSection& section : mesh->sections) {
            if (section.indexCount == 0 || cuts(section)) continue;
            ShadowCaster surface = draw;
            surface.firstIndex = section.firstIndex;
            surface.indexCount = section.indexCount;
            out.push_back(surface);
        }
    }
}

void RenderSystem::RenderDepthPrepass(const std::vector<ShadowCaster>& draws, VulkanPipeline& pipeline, vk::CommandBuffer commandBuffer,
                                      vk::DescriptorSet sceneSet, const glm::mat4& viewProj, const Frustum& frustum, Stats& stats) {
    // The shadow pass's own recording, from the camera. No draw here has a cutoff, so the cut-out pipeline it takes is never bound.
    Stats recorded;
    RenderDepthOnly(draws, pipeline, pipeline, commandBuffer, sceneSet, viewProj, frustum, recorded);
    stats.depthPrepassDraws += recorded.shadowDrawn;
}

bool RenderSystem::ComputeSceneBounds(entt::registry& registry, MeshRegistry& meshes,
                                      glm::vec3& outMin, glm::vec3& outMax) {
    constexpr float big = std::numeric_limits<float>::max();
    outMin = glm::vec3(big);
    outMax = glm::vec3(-big);

    bool any = false;
    const bool anyInactive = Activation::Any(registry);
    auto view = registry.view<WorldTransformComponent, RenderableComponent>();
    for (auto entity : view) {
        const auto& renderable = view.get<RenderableComponent>(entity);
        if (!renderable.isVisible) continue;
        if (anyInactive && !Activation::IsActive(registry, entity)) continue;

        const GpuMesh* mesh = meshes.Get(renderable.meshID);
        if (!mesh || mesh->indexCount == 0) continue;

        glm::vec3 worldMin, worldMax;
        Frustum::TransformAABB(view.get<WorldTransformComponent>(entity).matrix,
                               renderable.localBoundsMin, renderable.localBoundsMax,
                               worldMin, worldMax);
        outMin = glm::min(outMin, worldMin);
        outMax = glm::max(outMax, worldMax);
        any = true;
    }
    return any;
}

uint32_t RenderSystem::DrawCallsForMesh(const GpuMesh* mesh) {
    return (mesh && mesh->sections.size() > 1)
               ? static_cast<uint32_t>(mesh->sections.size())
               : 1u;
}

bool RenderSystem::SortOpaqueDraws(std::vector<OpaqueDraw>& draws) {
    // The early out is the feature, not an optimisation.
    //
    // Every scene on disk holds no opinion about draw order, and for those the
    // list must be recorded in exactly the sequence the registry produced it -
    // not in whatever sequence a stable sort of all-equal keys happens to
    // produce, which would be the same today and is not a promise the standard
    // makes about a list this code did not build.
    //
    // An opinion is a layer, a key or a y rank (S15). A draw with no y-sort holds
    // +infinity, so "no opinion" is that exact value; a NaN is not it, and the
    // comparison below must see it.
    bool anyOpinion = false;
    for (const OpaqueDraw& draw : draws) {
        if (draw.sortLayer != 0 || draw.sortKey != 0 || draw.yRank != kNoYRank) {
            anyOpinion = true;
            break;
        }
    }
    if (!anyOpinion) return false;

    // Layer, then key, then the y rank (descending, NaN last: a lower world y is
    // drawn later), then the gather order, which the sort being stable keeps. The
    // opaque pass writes depth, so the order decides only ties and overdraw, and a
    // layer here is no more than the first key. The inspector says so.
    std::stable_sort(draws.begin(), draws.end(),
                     [](const OpaqueDraw& left, const OpaqueDraw& right) {
                         if (left.sortLayer != right.sortLayer) return left.sortLayer < right.sortLayer;
                         if (left.sortKey != right.sortKey) return left.sortKey < right.sortKey;
                         return DescendingNaNLast(left.yRank, right.yRank);
                     });
    return true;
}

RenderSystem::PassPlan RenderSystem::PlanPass(const std::vector<PassDraw>& draws,
                                              uint32_t firstInstance,
                                              uint32_t capacity,
                                              uint64_t boundMesh,
                                              uint64_t boundMaterial) {
    PassPlan plan;
    plan.batches.reserve(draws.size());

    // What the NEXT batch to open must bind. Set when a bind is decided and
    // cleared onto the batch that opens after it, because a bind and the
    // batch it serves are decided one draw apart: the bind closes whatever
    // was open, and the thing it was bound for goes in what opens next.
    bool pendingMeshBind = false;
    bool pendingMaterialBind = false;

    for (const PassDraw& draw : draws) {
        // A range with nothing in it draws nothing, and nothing is bound for
        // it. Unreachable today - BuildSections keeps only non-empty runs and
        // the gather skips a mesh with no indices - and kept because the
        // alternative is a drawIndexed of zero indices inside a batch whose
        // other members are real.
        if (draw.indexCount == 0) continue;

        // FULL, and checked BEFORE the binds rather than after. The opaque
        // loop this replaces bound first and recorded second, so once the
        // frame's instance buffer filled it went on binding meshes and
        // descriptors for draws it had already decided not to draw. That is
        // waste in the one frame that can least afford it, and it is also the
        // one thing a plan cannot honestly describe - a batch names the binds
        // it needs, and a bind belonging to no batch belongs nowhere.
        if (firstInstance + plan.instances >= capacity) {
            ++plan.dropped;
            continue;
        }

        // A REBIND CLOSES THE BATCH, because the next draw would read
        // different buffers or a different descriptor than the call already
        // named.
        if (draw.meshKey != boundMesh) {
            boundMesh = draw.meshKey;
            ++plan.meshBinds;
            pendingMeshBind = true;
        }

        // Zero is "this pass has no material set", which is what a null
        // descriptor set meant: no bind, and no batch closed for one.
        if (draw.materialKey != 0 && draw.materialKey != boundMaterial) {
            boundMaterial = draw.materialKey;
            ++plan.materialBinds;
            pendingMaterialBind = true;
        }

        const uint32_t slot = firstInstance + plan.instances;
        ++plan.instances;

        // JOIN THE OPEN BATCH, OR OPEN ANOTHER. A record is only ever
        // appended, so a batch's instances are contiguous by construction,
        // which is what lets one call name them with a first and a count.
        PassBatch* open = plan.batches.empty() ? nullptr : &plan.batches.back();
        // Contiguity is not among the conditions, because it cannot fail. A
        // slot is handed out only here and only in ascending order, and the
        // two ways a draw leaves without one - an empty index range and a full
        // buffer - both take no slot at all, so the run a batch names has no
        // gap in it to check for. A version of this asked anyway; a mutation
        // that deleted the question changed no answer, which is how a
        // condition that cannot be false announces itself.
        const bool joins = open != nullptr && !pendingMeshBind && !pendingMaterialBind &&
                           open->meshKey == draw.meshKey &&
                           open->firstIndex == draw.firstIndex &&
                           open->indexCount == draw.indexCount &&
                           open->materialKey == draw.materialKey &&
                           open->surfaceShader == draw.surfaceShader;

        if (joins) {
            ++open->instanceCount;
            continue;
        }

        PassBatch batch;
        batch.meshKey = draw.meshKey;
        batch.firstIndex = draw.firstIndex;
        batch.indexCount = draw.indexCount;
        batch.materialKey = draw.materialKey;
        batch.surfaceShader = draw.surfaceShader;
        batch.firstInstance = slot;
        batch.instanceCount = 1;
        batch.bindsMesh = pendingMeshBind;
        batch.bindsMaterial = pendingMaterialBind;
        pendingMeshBind = false;
        pendingMaterialBind = false;
        plan.batches.push_back(batch);
    }

    return plan;
}

void RenderSystem::GatherDraws(entt::registry& registry, MeshRegistry& meshes, const Frustum& frustum, const glm::vec3& viewPosition,
                               Stats& stats, std::vector<OpaqueDraw>& opaque, std::vector<TransparentDraw>& transparent, uint32_t layerMask) {
    opaque.clear();
    transparent.clear();

    const bool anyInactive = Activation::Any(registry);
    const bool anyLevels = !registry.view<LodStateComponent>().empty();

    auto view = registry.view<WorldTransformComponent, RenderableComponent>();
    for (auto entity : view) {
        const auto& world = view.get<WorldTransformComponent>(entity);
        const auto& renderable = view.get<RenderableComponent>(entity);

        if (!renderable.isVisible) continue;
        if (anyInactive && !Activation::IsActive(registry, entity)) continue;

        // A level of detail changes what is drawn; the box culled below stays the entity's own mesh's (HK3).
        const uint32_t meshID = drawnMesh(registry, entity, renderable, anyLevels);
        const GpuMesh* mesh = meshes.Get(meshID);
        if (!mesh || mesh->indexCount == 0) continue;
        // HP2: a view draws the layers of its camera's mask.
        if (!CameraViews::Draws(renderable.renderLayers, layerMask)) {
            ++stats.layerHidden;
            continue;
        }

        glm::vec3 worldMin, worldMax;
        Frustum::TransformAABB(world.matrix, renderable.localBoundsMin, renderable.localBoundsMax,
                               worldMin, worldMax);
        if (!frustum.IntersectsAABB(worldMin, worldMax)) {
            ++stats.culled;
            continue;
        }
        ++stats.drawn;
        if (anyLevels) countLevel(registry, entity, *mesh, stats);

        // Diverted AFTER culling, so an off-screen pane costs nothing and the
        // culled count stays honest.
        const auto* material = registry.try_get<MaterialComponent>(entity);
        // A blended ground's soils repeat whatever the material says (HK11): one sampler covers the set.
        const bool clampToEdge = material != nullptr && material->clampToEdge && !renderable.soilBlended;
        // The material's own shader (HK9): the id the sync built it under, and a material that names one with no id is a
        // draw the stock shader makes. A material that names none carries no id, whatever the renderable last held.
        uint32_t surfaceShader = 0;
        if (material && !material->surfaceShaderPath.empty()) {
            surfaceShader = renderable.surfaceShaderID;
            if (surfaceShader == 0) ++stats.surfaceFallbacks;
        }
        if (material && material->transparent) {
            const glm::vec3 centre = (worldMin + worldMax) * 0.5f;
            ++stats.transparentDrawn;
            transparent.push_back(TransparentDraw{
                entity, mesh, world.matrix,
                renderable.albedoTextureID, renderable.normalTextureID,
                renderable.ormTextureID, renderable.overlayTextureID,
                glm::dot(centre - viewPosition, frustum.ViewDirection()),
                renderable.sortKey,
                static_cast<uint32_t>(transparent.size()),
                EquationFor(material->blend),
                renderable.glossTextureID,
                clampToEdge,
                renderable.sortLayer,
                YRankOf(renderable, world.matrix),
                material->groundBias,
                surfaceShader});
            continue;
        }

        // Gathered, not recorded. An order cannot be chosen for draws that
        // have already been submitted.
        opaque.push_back(OpaqueDraw{
            world.matrix,
            mesh->vertexBuffer->GetBuffer(),
            mesh->indexBuffer->GetBuffer(),
            entity,
            mesh->indexCount,
            meshID,
            renderable.albedoTextureID,
            renderable.normalTextureID,
            renderable.ormTextureID,
            renderable.overlayTextureID,
            renderable.sortKey,
            renderable.glossTextureID,
            clampToEdge,
            renderable.sortLayer,
            YRankOf(renderable, world.matrix),
            surfaceShader});
    }

    // Only when somebody has an opinion. With every key equal this returns
    // false having touched nothing, and the loop below records exactly the
    // sequence the view produced - which is what it recorded before this
    // existed.
    SortOpaqueDraws(opaque);

    // The blended list's order is decided here too, and not in the pass that records it: a suite that runs the gather then sees the order a frame would draw in,
    // and a draw that is dropped from the blended pass does not change it. Three keys and the gather order, a total order (SortTransparentDraws).
    SortTransparentDraws(transparent);
}

PushConstantData RenderSystem::DecalRecord(const DecalDraw& draw, const DecalLook& look, int32_t probeIndex) {
    PushConstantData push{};
    push.model = draw.model;
    push.albedoColor = draw.color;
    push.material = glm::vec4(look.asset.roughness, look.asset.metallic, ShaderNumbers::Finite(look.asset.ao, 1.0f), 0.0f);
    push.emissive = glm::vec4(0.0f, 0.0f, 0.0f, ShaderNumbers::Finite(look.asset.occlusionStrength, 1.0f));
    push.probeIndex = probeIndex;
    if (draw.unlit) push.flags |= PushConstantData::kUnlit;
    if (draw.blend == MaterialComponent::BlendMode::Premultiplied) push.flags |= PushConstantData::kPremultiplied;
    return push;
}

void RenderSystem::AppendDecalDraws(entt::registry& registry, MeshRegistry& meshes, const Frustum& frustum, const glm::vec3& viewPosition, Stats& stats,
                                    std::vector<TransparentDraw>& transparent, std::vector<PushConstantData>& records, uint32_t layerMask) {
    records.clear();
    DecalPool* pool = DecalPool::Find(registry);
    if (pool == nullptr) return;
    pool->Prune(registry);
    const GpuMesh* quad = meshes.Get(pool->quadMeshID);
    if (!DecalPool::Any(registry) || !quad || quad->indexCount == 0) return;

    static thread_local std::vector<DecalDraw> draws;
    pool->Gather(registry, draws);
    bool added = false;
    for (const DecalDraw& draw : draws) {
        const DecalLook& look = pool->Looks()[draw.look];
        if (!look.resolved) continue;   // made after this frame's sync: drawn from the next
        glm::vec3 worldMin, worldMax;
        Frustum::TransformAABB(draw.model, glm::vec3(-0.5f, -0.5f, 0.0f), glm::vec3(0.5f, 0.5f, 0.0f), worldMin, worldMax);
        if (!frustum.IntersectsAABB(worldMin, worldMax)) continue;
        if (Decals::BeyondDistance(draw.model, viewPosition, pool->settings.maxDistance)) continue;

        // A decal is on the render layers of what it lies on (HP2), so a view that does not draw the surface does not draw what is on it: without that an overlay
        // that cleared the depth would draw the world's decals over what it holds. One on nothing, or on something not drawn itself, is on the default layer.
        int32_t probeIndex = 0;
        uint32_t layers = kDefaultRenderLayer;
        if (draw.on != entt::null) {
            if (const auto* renderable = registry.try_get<RenderableComponent>(draw.on)) {
                probeIndex = renderable->probeSlot;
                layers = renderable->renderLayers;
            }
        }
        if (!CameraViews::Draws(layers, layerMask)) continue;
        TransparentDraw blended;
        blended.mesh = quad;
        blended.matrix = draw.model;
        blended.albedoTextureID = look.albedoTextureID;
        blended.normalTextureID = look.normalTextureID;
        blended.ormTextureID = look.ormTextureID;
        blended.overlayTextureID = look.overlayTextureID;
        blended.glossTextureID = look.glossTextureID;
        // A depth that is not one: first in its layer, in the order gathered, which is the pool's, so the newest is on top whatever the camera.
        blended.viewDepth = std::numeric_limits<float>::infinity();
        blended.gathered = static_cast<uint32_t>(transparent.size());
        blended.blend = EquationFor(draw.blend);
        blended.clampToEdge = true;
        blended.sortLayer = pool->settings.sortLayer;
        blended.biased = true;
        blended.decal = static_cast<int32_t>(records.size());
        records.push_back(DecalRecord(draw, look, probeIndex));
        transparent.push_back(blended);
        ++stats.decalsDrawn;
        added = true;
    }
    if (added) SortTransparentDraws(transparent);
}

RenderSystem::ParticleRecordFit RenderSystem::ParticlesThatFit(size_t gathered, size_t recordsUsed,
                                                               uint32_t maxInstances) {
    const size_t room = recordsUsed >= maxInstances ? 0 : static_cast<size_t>(maxInstances) - recordsUsed;
    const size_t fit = gathered < room ? gathered : room;
    return {static_cast<uint32_t>(fit), static_cast<uint32_t>(gathered - fit)};
}

void RenderSystem::CountRefusedParticles(Stats& stats, const ParticleRecordFit& fit) {
    stats.dropped += fit.refused;
    stats.particlesDropped += fit.refused;
}

void RenderSystem::Render(
    entt::registry& registry,
    const ScenePipelines& pipelines,
    VulkanPipeline* skyPipeline,
    MeshRegistry& meshes,
    TextureRegistry& textures,
    vk::CommandBuffer commandBuffer,
    vk::DescriptorSet sceneSet,
    const Frustum& frustum,
                          const glm::vec3& viewPosition,
                          Stats& stats,
                          std::vector<PushConstantData>& instances,
                          uint32_t maxInstances,
                          uint32_t layerMask,
                          bool firstView) {
    // Every view of a frame appends to one vector, uploaded once (HP2), so only the first starts it.
    if (firstView) instances.clear();

    VulkanPipeline& pipeline = pipelines.Opaque();
    // Appends one per-draw record and returns where it landed, or -1 when the
    // frame has produced more drawables than the buffer can hold.
    //
    // A refusal DROPS THE DRAW rather than writing past the end, and says so
    // once. Sixty-five thousand records is three times the count at which this
    // engine already misses 60 Hz for other reasons, so this is a backstop
    // rather than a limit anybody should meet.
    static bool warnedInstanceOverflow = false;
    auto record = [&instances, maxInstances](const PushConstantData& data) -> int32_t {
        if (instances.size() >= maxInstances) {
            if (!warnedInstanceOverflow) {
                warnedInstanceOverflow = true;
                SUPERSONIC_LOG_ERROR("RenderSystem")
                    << "more than " << maxInstances
                    << " drawables in one frame; the rest are not drawn." << std::endl;
            }
            return -1;
        }
        instances.push_back(data);
        return static_cast<int32_t>(instances.size()) - 1;
    };

    // Transparent entities are collected during the opaque walk and drawn after
    // it, sorted back to front. Blending is order-dependent: two overlapping
    // panes drawn in the wrong order composite in the wrong order, and the
    // result is wrong rather than merely differently wrong.
    // A scratch kept between frames: a vector's capacity survives clear(), so a
    // frame that draws what the last one drew allocates nothing. These were fresh
    // vectors every frame, sized by the draw count - eight allocations and frees a
    // frame in the engine's busiest function. Cleared at the top of each use, and
    // only ever filled and read inside the one call, so nothing outlives it.
    static thread_local std::vector<TransparentDraw> transparent;

    // ONE ITEM PER DRAW A PASS WILL SUBMIT, gathered before any of it is
    // recorded.
    //
    // The key is what the planner batches on; the rest is what the recorder
    // needs once the planner has answered - the handles those keys stand for,
    // and what a push constant is built from. Splitting them is what lets the
    // decision be a pure function over numbers while the recording keeps its
    // Vulkan handles.
    struct PassItem {
        PassDraw key{};

        // BY VALUE, for the reason OpaqueDraw gives: Get returns a pointer
        // INTO a vector that Upload push_backs onto, so one upload mid-frame
        // would dangle every handle gathered before it.
        vk::Buffer vertexBuffer{};
        vk::Buffer indexBuffer{};
        vk::DescriptorSet materialSet{};

        entt::entity entity{entt::null};

        // THE TWO POINTERS, AND WHAT WOULD INVALIDATE THEM. `matrix` points
        // into the gathered draw list and `surface` two vectors deep into the
        // mesh registry, and both are now dereferenced in the recording below
        // rather than at the moment they are taken - which is a window the
        // code they were copied from did not have.
        //
        // Safe because nothing between the gather and the record touches
        // either: Render only ever calls MeshRegistry::Get, which is a bounds
        // check and an index, and both draw lists are complete and sorted
        // before the first pointer into them is taken. An Upload, a Replace,
        // or a push onto `opaque` or `transparent` in between would break
        // that, silently, as a wrong material rather than an error - and a
        // tilemap rebake is exactly such a call, which is why it runs in
        // SyncResources, before any of this.
        //
        // Copied rather than pointed to would cost four std::string copies
        // per draw per frame, which is worse than the hazard it removes.
        const glm::mat4* matrix{nullptr};

        // The mesh section this draw is, or null for a mesh with one surface -
        // in which case the entity's own material describes it.
        const MeshMaterial* surface{nullptr};

        // A record made already, for a draw that has no entity (a decal, HP4); null for one built from the entity below.
        const PushConstantData* prebuilt{nullptr};
    };

    // Issues a planned pass: binds what each batch says has to be bound,
    // writes one instance record per draw, and submits one call per batch.
    //
    // The plan decides and this records; there is no second opinion here
    // about what a batch is. That is the whole point of the split - a counter
    // and a loop that each decide separately can come to disagree, and this
    // engine has already shipped that once, with a draw-call count that was
    // never the number of draw calls.
    const auto recordPass = [&](const std::vector<PassItem>& items, const PassPlan& plan,
                                VulkanPipeline& passPipeline) {
        size_t batchIndex = 0;
        uint32_t inBatch = 0;
        // The surface shader of the pipeline that is bound: the pass bound the stock one.
        uint32_t boundSurface = 0;

        for (const PassItem& item : items) {
            if (item.key.indexCount == 0) continue;

            // Every batch issued means everything left was refused by a full
            // instance buffer - the plan drops a suffix, never a hole.
            if (batchIndex >= plan.batches.size()) break;

            const PassBatch& batch = plan.batches[batchIndex];

            if (inBatch == 0) {
                // The opaque pass's batches can name another shader (HK9); a blended run is one shader, bound before it.
                // Every one of these pipelines has the same layouts, so what is bound stays bound.
                if (&passPipeline == &pipeline && batch.surfaceShader != boundSurface) {
                    boundSurface = batch.surfaceShader;
                    commandBuffer.bindPipeline(vk::PipelineBindPoint::eGraphics,
                                               pipelines.Opaque(boundSurface).GetPipeline());
                    ++stats.pipelineBinds;
                }
                if (batch.bindsMesh) {
                    const vk::Buffer buffers[] = { item.vertexBuffer };
                    const vk::DeviceSize offsets[] = { 0 };
                    commandBuffer.bindVertexBuffers(0, 1, buffers, offsets);
                    commandBuffer.bindIndexBuffer(item.indexBuffer, 0, vk::IndexType::eUint32);
                }
                if (batch.bindsMaterial) {
                    commandBuffer.bindDescriptorSets(vk::PipelineBindPoint::eGraphics,
                                                     passPipeline.GetLayout(),
                                                     VulkanPipeline::kMaterialSet, 1,
                                                     &item.materialSet, 0, nullptr);
                }
            }

            const int32_t slot = record(item.prebuilt != nullptr
                                            ? *item.prebuilt
                                            : BuildRecord(registry, item.entity, *item.matrix, item.surface, item.key.surfaceShader));

            // The plan stopped at the same capacity `record` enforces, so a
            // refusal here means the two disagree about how full the buffer
            // is - which is a defect rather than a full frame, and stopping
            // is what keeps a batch from naming records that were not written.
            if (slot < 0) break;

            ++inBatch;
            if (inBatch < batch.instanceCount) continue;

            commandBuffer.drawIndexed(batch.indexCount, batch.instanceCount, batch.firstIndex, 0,
                                      batch.firstInstance);
            ++stats.drawCalls;
            ++batchIndex;
            inBatch = 0;
        }

        stats.meshBinds += plan.meshBinds;
        stats.materialBinds += plan.materialBinds;
    };

    commandBuffer.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline.GetPipeline());
    ++stats.pipelineBinds;

    // Set 0 is per-frame and bound once.
    commandBuffer.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, pipeline.GetLayout(),
                                     VulkanPipeline::kSceneSet, 1, &sceneSet, 0, nullptr);

    // What used to be tracked here - the last mesh and material set bound, so
    // consecutive draws sharing either did not rebind - is PlanPass's now, and
    // the batches it returns say which binds a pass actually needs. There were
    // three copies of that bookkeeping and each carried its own chance of
    // getting the reset wrong: the blended pass had to remember to clear both
    // after binding its own pipeline, which is the sort of thing that is
    // invisible when it is missing until two passes disagree about what is
    // bound.
    static thread_local std::vector<OpaqueDraw> opaque;

    // THE GATHER, which is a function of its own (GatherDraws) so that the step from a renderable to a draw record - the sorting layer and the y rank it hands the two
    // sorts - is something a suite runs rather than a statement nobody checks; both lists come back in the order their passes will record.
    GatherDraws(registry, meshes, frustum, viewPosition, stats, opaque, transparent, layerMask);

    // The pool's decals join the blended list (HP4). Their records are built here and kept until the passes below have recorded them.
    static thread_local std::vector<PushConstantData> decalRecords;
    AppendDecalDraws(registry, meshes, frustum, viewPosition, stats, transparent, decalRecords, layerMask);

    // WHAT MAKES TWO DRAWS ONE DRAW is decided by PlanPass now, over the
    // items gathered here: everything that is not per-instance has to match -
    // the mesh, because its vertex and index buffers are bound once; the index
    // range, because that is what the draw call names; and the material set,
    // because it is a descriptor bound once. Everything else - the transform,
    // the colour, the roughness, the skin range - travels in the instance
    // record and is free to differ.
    static thread_local std::vector<PassItem> opaqueItems;
    opaqueItems.clear();
    opaqueItems.reserve(opaque.size());

    for (const OpaqueDraw& draw : opaque) {
        // ONE RANGE PER SURFACE. A model authored as several named materials -
        // BODY, DARK, GLASS, EMISSIVE is a real example - used to be merged
        // down to whichever came first, and arrived in a single flat colour.
        //
        // The buffers are bound once above and the push constant written once
        // here; only the material set changes between ranges, so a model with
        // eight surfaces costs eight draws and no extra bind of anything else.
        //
        // THE ENTITY STILL WINS where it has said anything. A MaterialComponent
        // is what a person edits and what a script tints, so a material
        // authored on the entity overrides every surface; the file's own
        // materials are what an unedited import draws with. Section 0's ids are
        // what the entity path already resolved for it, so the two agree on a
        // single-material model rather than fighting.
        // WHERE THE TEXTURES COME FROM, and the rule is decided by how many
        // surfaces the mesh actually has.
        //
        // One surface: the entity, exactly as before. Its MaterialComponent was
        // either authored or copied off the file at import, so nothing changes
        // for every model that already worked.
        //
        // More than one: the sections, because a MaterialComponent is ONE
        // material and cannot describe eight surfaces. Asking it to would mean
        // picking one of them to be the real one, which is the "first wins"
        // this replaces.
        //
        // Only the MAPS are decided this way. albedoColor, roughness, metallic,
        // emissive and unlit ride in the push constant and are written once for
        // the whole mesh, so tinting an entity red still turns the whole model
        // red across every surface - which is what a script flashing a unit on
        // hit is doing, and it goes on working here.
        const GpuMesh* gpuMesh = meshes.Get(draw.meshID);
        const bool multiSurface = gpuMesh && gpuMesh->sections.size() > 1;

        // The same decision the counter uses, so the two cannot come to
        // disagree about what a draw is.
        const size_t sectionCount = DrawCallsForMesh(gpuMesh);

        for (size_t s = 0; s < sectionCount; ++s) {
            uint32_t albedo = draw.albedoTextureID;
            uint32_t normal = draw.normalTextureID;
            uint32_t orm = draw.ormTextureID;
            uint32_t overlay = draw.overlayTextureID;
            uint32_t gloss = draw.glossTextureID;
            uint32_t firstIndex = 0;
            uint32_t indexCount = draw.indexCount;

            if (multiSurface) {
                const MeshSection& section = gpuMesh->sections[s];
                firstIndex = section.firstIndex;
                indexCount = section.indexCount;
                albedo = section.albedoTextureID;
                normal = section.normalTextureID;
                orm = section.ormTextureID;
                // A file's surface carries no overlay (MeshMaterial has none),
                // and the entity's belongs to the entity's maps, which a
                // multi-surface mesh does not draw with. So black: it adds nothing.
                // Nor a gloss, and only a 2D sprite reads one: the neutral white.
                overlay = textures.GetBlackTexture();
                gloss = textures.GetWhiteTexture();
            }

            // One set per combination of maps, cached, so surfaces and entities
            // sharing a material do not rebind.
            //
            // Note the interaction with sorting: run-length grouping by mesh and
            // material survives only while equal keys keep their gather order,
            // which is why the sort is stable. A key per entity would destroy
            // it, exactly as distance ordering destroyed it for the transparent
            // pass.
            const vk::DescriptorSet materialSet =
                textures.AcquireMaterialSet(albedo, normal, orm, overlay, gloss, draw.clampToEdge);

            PassItem item;
            item.key = PassDraw{ static_cast<uint64_t>(draw.meshID), firstIndex, indexCount,
                                 HandleKey(static_cast<VkDescriptorSet>(materialSet)),
                                 pipelines.OpaqueSurface(draw.surfaceShader) };
            item.vertexBuffer = draw.vertexBuffer;
            item.indexBuffer = draw.indexBuffer;
            item.materialSet = materialSet;
            item.entity = draw.entity;
            item.matrix = &draw.matrix;

            // Written per section, not once for the mesh. HUSK's models carry
            // NO TEXTURES AT ALL - eight surfaces distinguished purely by
            // base colour, metallic and roughness - so a version of this that
            // only varied the maps would have looked finished and changed
            // nothing anyone could see.
            item.surface = multiSurface ? &gpuMesh->sections[s].material : nullptr;
            opaqueItems.push_back(item);
        }
    }

    // WHAT THE PASS WILL COST, answered before a single call is recorded, and
    // then done. There is no second opinion below about what a batch is: the
    // loop that used to decide as it went is gone, and with it the chance for
    // a counter and a submission to drift apart.
    {
        static thread_local std::vector<PassDraw> keys;
        keys.clear();
        keys.reserve(opaqueItems.size());
        for (const PassItem& item : opaqueItems) keys.push_back(item.key);

        // Nothing is bound yet but the pipeline and set 0: the pass has just
        // bound its own pipeline, and a pipeline bind is what invalidates the
        // rest. Said rather than assumed, because it is the one thing the
        // planner cannot see for itself.
        const PassPlan plan = PlanPass(keys, static_cast<uint32_t>(instances.size()), maxInstances);
        stats.dropped += plan.dropped;
        recordPass(opaqueItems, plan, pipeline);
    }

    // ---- Sky -------------------------------------------------------------
    //
    // After the opaque pass so it only shades pixels nothing claimed, and
    // before the transparent one so it cannot paint over a blended surface
    // that deliberately left the depth buffer alone. A fullscreen triangle,
    // needing no vertex input and no material set.
    if (skyPipeline) {
        commandBuffer.bindPipeline(vk::PipelineBindPoint::eGraphics, skyPipeline->GetPipeline());
        ++stats.pipelineBinds;
        commandBuffer.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, skyPipeline->GetLayout(),
                                         VulkanPipeline::kSceneSet, 1, &sceneSet, 0, nullptr);
        commandBuffer.draw(3, 1, 0, 0);

        // A call belonging to no entity, which is why `drawn` could never have
        // accounted for it - and, for the same reason, one belonging to no
        // plan. It binds no mesh and no material set: a fullscreen triangle
        // needs no vertex input. So the frame's draw calls are the passes'
        // batches PLUS this, and a count taken only from the plans would
        // silently report one fewer on every scene with a sky.
        ++stats.drawCalls;

        // Nothing is rebound here on purpose: both blocks below bind their own
        // pipeline and reset the rebind-avoidance state, and the opaque pass
        // above has already finished with it.
    }

    // ---- Transparent pass ------------------------------------------------
    //
    // Back to front by depth ALONG THE VIEW DIRECTION, then by the sort key the
    // scene authored, then by the order they were gathered in. Three keys, so
    // the comparator is a total order and the frame a scene produces does not
    // depend on what std::sort felt like doing with equal elements.
    if (!transparent.empty()) {
        // Already sorted: GatherDraws did it.

        // ONE PIPELINE PER RUN of equal blend, taken in the sorted order - see
        // BlendRun for why the list is not grouped by blend instead. A frame
        // with no additive surface is one run, and records what it did before
        // there was a second blend.
        for (const BlendRun& run : BlendRuns(transparent)) {
            VulkanPipeline& runPipeline = pipelines.Pipeline(run.blend, run.biased, run.surfaceShader);
            const uint32_t runSurface = pipelines.BlendedSurface(run.surfaceShader, run.blend, run.biased);

            commandBuffer.bindPipeline(vk::PipelineBindPoint::eGraphics,
                                       runPipeline.GetPipeline());
            ++stats.pipelineBinds;
            commandBuffer.bindDescriptorSets(vk::PipelineBindPoint::eGraphics,
                                             runPipeline.GetLayout(),
                                             VulkanPipeline::kSceneSet, 1, &sceneSet, 0, nullptr);

            // BATCHED, CONSECUTIVELY, and the back-to-front order survives it -
            // see the particle pass below for the clause of Vulkan's primitive
            // order that says so. This pass refused batching on the grounds
            // that an instanced draw has no internal order; it has one, by
            // instance index, and the records are appended in the sorted order
            // already.
            //
            // Consecutive only, and for a stricter reason than the opaque pass
            // has: there, re-sorting would lose an authored sortKey. Here it
            // would lose the depth order itself, which is not a preference but
            // the difference between a correct frame and a wrong one. That rule
            // is PlanPass's now, and it is the same rule - which is the point of
            // there being one.
            static thread_local std::vector<PassItem> blendedItems;
            blendedItems.clear();
            blendedItems.reserve(run.count);

            for (uint32_t i = run.first; i < run.first + run.count; ++i) {
                const TransparentDraw& draw = transparent[i];
                if (draw.mesh->indexCount == 0) continue;

                const vk::DescriptorSet blendedSet =
                    textures.AcquireMaterialSet(draw.albedoTextureID, draw.normalTextureID,
                                                draw.ormTextureID, draw.overlayTextureID,
                                                draw.glossTextureID, draw.clampToEdge);

                PassItem item;

                // KEYED ON THE MESH POINTER, which is what this pass batches
                // on - the opaque pass has an id and this one does not, and the
                // two are equally good identities inside one frame because a
                // GpuMesh does not move while a frame is being recorded.
                //
                // The index range is the WHOLE mesh, not a section: this pass
                // has never walked sections, so a multi-surface blended mesh
                // draws every index under one material. Reproducing that is the
                // point; giving it sections here would be a behaviour change
                // wearing a refactor's clothes.
                item.key = PassDraw{ HandleKey(draw.mesh), 0, draw.mesh->indexCount,
                                     HandleKey(static_cast<VkDescriptorSet>(blendedSet)), runSurface };
                item.vertexBuffer = draw.mesh->vertexBuffer->GetBuffer();
                item.indexBuffer = draw.mesh->indexBuffer->GetBuffer();
                item.materialSet = blendedSet;
                item.entity = draw.entity;
                item.matrix = &draw.matrix;
                if (draw.decal >= 0) item.prebuilt = &decalRecords[static_cast<size_t>(draw.decal)];
                blendedItems.push_back(item);
            }

            static thread_local std::vector<PassDraw> keys;
            keys.clear();
            keys.reserve(blendedItems.size());
            for (const PassItem& item : blendedItems) keys.push_back(item.key);

            // Starting where the pass before stopped, in the buffer they all
            // share. Nothing is bound: the pipeline bind above invalidates
            // whatever the last pass or run left, which is why this pass used
            // to reset its own rebind-avoidance state by hand.
            const PassPlan plan =
                PlanPass(keys, static_cast<uint32_t>(instances.size()), maxInstances);
            stats.dropped += plan.dropped;
            recordPass(blendedItems, plan, runPipeline);
        }
    }

    // ---- Particles -------------------------------------------------------
    //
    // Small cubes, shrinking as they age, on the TRANSPARENT pipeline - which
    // is what they always wanted. `ParticleEmitterComponent::endColor` defaults
    // to an alpha of zero, so every emitter in the engine is authored to fade
    // out; that alpha was computed, pushed, and then thrown away by an opaque
    // pipeline with blending disabled. Particles vanished at full brightness
    // instead of fading. The comment on MaterialComponent::transparent names
    // particle alpha as a motivation for the blended pass - the pass landed and
    // this caller was left behind on the opaque one.
    //
    // Sorted back to front among themselves, for the reason the meshes above
    // are. They are deliberately NOT merged into that list: a particle is a
    // different mesh with a different material set, so interleaving would cost
    // a mesh-and-material rebind per draw at the point in the frame with the
    // most draws in it. A particle behind a transparent pane therefore
    // composites in the wrong order. That is the trade, written down rather
    // than left to be discovered.
    // A particle is on layer 0 (HP2): no emitter carries a layer of its own.
    if (!CameraViews::Draws(kDefaultRenderLayer, layerMask)) return;

    const GpuMesh* particleMesh = meshes.Get(meshes.GetCubeMesh());
    if (!particleMesh || particleMesh->indexCount == 0) return;

    static thread_local std::vector<ParticleDraw> particles;
    static thread_local std::vector<glm::mat4> beamModels;
    const EffectsWorld* effects = EffectsWorld::Find(std::as_const(registry));
    GatherEffectDraws(registry, frustum, viewPosition, particles, beamModels, effects != nullptr ? &effects->Registry() : nullptr);

    if (particles.empty()) return;

    SortParticleDraws(particles);

    // THIS PASS DOES NOT GO THROUGH PlanPass: a particle's key is its texture, its blend and its lighting (ParticleKey), one instanced draw covers a RUN of
    // consecutive equal keys in the sorted list (PlanParticleRuns), and every emitter that asks for none of the three shares one key, which is the one draw
    // the pass always was. The order is never regrouped by key: it is what makes the blending right.
    //
    // ONE DRAW CALL PER RUN, AND THE BACK-TO-FRONT ORDER SURVIVES IT.
    //
    // This used to be a call per particle, refused batching on the grounds that
    // "two of them submitted as one instanced draw have no defined order
    // between themselves". That is not true, and it is the only thing that was
    // keeping the pass with the most submissions in the frame off the mechanism
    // built to remove them. Vulkan defines primitive order, and one of the four
    // clauses that make it up is "if a drawing command includes multiple
    // instances, the order in which instances are executed, from lower numbered
    // instances to higher" - primitive order is what rasterization order is
    // derived from, and rasterization order is what decides the sequence
    // fragments blend into the framebuffer in.
    //
    // So an instanced draw is ordered, by instance index, and the records were
    // already being appended in the sorted order. The only thing needed was to
    // stop cutting the run into pieces.
    //
    // Particles that ask for nothing of their own share one mesh, one pipeline
    // and one material set, so the whole sorted list is one run. That is the
    // difference between a thousand-particle emitter costing a thousand draw
    // calls and costing one.

    // WHAT THE BUFFER HAS ROOM FOR IS DECIDED BEFORE THE LOOP, and what it has not is counted.
    // A particle takes a record like a drawable, and every drawable of the frame has taken
    // its own already, so a scene whose emitters outgrew the rest of the 65,536 loses the
    // particles sorted nearest the camera last. That used to be a `break` that counted
    // nothing, under a log that said "drawables": the frame was the same as one that drew
    // everything in every counter the engine has. The refused are folded into `dropped`
    // (the `Dropped draws` row, which `tools/speed.py` holds at zero) and counted apart in
    // `particlesDropped`, and the loop below is bounded by what fits, so `record` is never
    // asked to refuse a particle and its own message stays about drawables.
    const ParticleRecordFit room = ParticlesThatFit(particles.size(), instances.size(), maxInstances);
    if (room.refused > 0) {
        CountRefusedParticles(stats, room);
        static bool warnedParticleOverflow = false;
        if (!warnedParticleOverflow) {
            warnedParticleOverflow = true;
            SUPERSONIC_LOG_ERROR("RenderSystem")
                << room.refused << " of " << particles.size() << " particles had no record left in the frame's "
                << maxInstances << "; the rest are not drawn (reported as 'Dropped draws'; this is logged once)."
                << std::endl;
        }
    }

    static thread_local std::vector<ParticleRun> runs;
    PlanParticleRuns(particles, runs);

    const vk::DescriptorSet whiteSet = textures.AcquireMaterialSet(
        textures.GetWhiteTexture(), textures.GetFlatNormalTexture(),
        textures.GetNeutralOrmTexture(), textures.GetBlackTexture(),
        textures.GetWhiteTexture());

    // A textured particle's quad faces the camera (BillboardModel).
    const glm::vec3 cameraRight = frustum.RightDirection();
    const glm::vec3 cameraUp = frustum.UpDirection();

    // What is bound, so that a run binds only what it changes. The first run binds all of it: the pass starts with nothing bound, whatever the blended pass
    // left behind.
    vk::Pipeline boundPipeline{};
    vk::Buffer boundVertices{};
    vk::DescriptorSet boundMaterial{};
    uint32_t draws = 0;
    bool full = false;

    for (const ParticleRun& run : runs) {
        if (full || run.first >= room.fit) break;

        VulkanPipeline& runPipeline = pipelines.Pipeline(run.key.blend, false);
        if (runPipeline.GetPipeline() != boundPipeline) {
            commandBuffer.bindPipeline(vk::PipelineBindPoint::eGraphics, runPipeline.GetPipeline());
            ++stats.pipelineBinds;
            // The scene set is the same for every blended pipeline (their layouts are compatible), so it is bound once.
            if (!boundPipeline) {
                commandBuffer.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, runPipeline.GetLayout(),
                                                 VulkanPipeline::kSceneSet, 1, &sceneSet, 0, nullptr);
            }
            boundPipeline = runPipeline.GetPipeline();
        }

        // The quad for a textured run, the cube for the rest.
        const GpuMesh* runMesh = particleMesh;
        if (run.key.textured) {
            const GpuMesh* quad = meshes.Get(run.key.meshID);
            if (quad && quad->indexCount > 0) runMesh = quad;
        }
        if (runMesh->vertexBuffer->GetBuffer() != boundVertices) {
            const vk::Buffer buffers[] = { runMesh->vertexBuffer->GetBuffer() };
            const vk::DeviceSize offsets[] = { 0 };
            commandBuffer.bindVertexBuffers(0, 1, buffers, offsets);
            commandBuffer.bindIndexBuffer(runMesh->indexBuffer->GetBuffer(), 0, vk::IndexType::eUint32);
            boundVertices = runMesh->vertexBuffer->GetBuffer();
            ++stats.meshBinds;
        }

        // The white set, or the run's picture alone in the albedo slot with the other four neutral, clamped to its edges.
        const vk::DescriptorSet runSet =
            run.key.textured ? textures.AcquireMaterialSet(run.key.textureID, textures.GetFlatNormalTexture(), textures.GetNeutralOrmTexture(),
                                                           textures.GetBlackTexture(), textures.GetWhiteTexture(), /*clampToEdge=*/true)
                             : whiteSet;
        if (runSet && runSet != boundMaterial) {
            commandBuffer.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, runPipeline.GetLayout(),
                                             VulkanPipeline::kMaterialSet, 1, &runSet, 0, nullptr);
            boundMaterial = runSet;
            ++stats.materialBinds;
        }

        int32_t batchFirst = -1;
        uint32_t batchCount = 0;
        const size_t end = std::min<size_t>(static_cast<size_t>(run.first) + run.count, room.fit);
        for (size_t drawn = run.first; drawn < end; ++drawn) {
            const auto& draw = particles[drawn];
            PushConstantData push{};
            // A beam has its own matrix (HP9); a particle's is made from where it is and how big it is.
            push.model = draw.model >= 0      ? beamModels[static_cast<size_t>(draw.model)]
                         : run.key.textured ? BillboardModel(draw.position, draw.size, cameraRight, cameraUp)
                                            : glm::scale(glm::translate(glm::mat4(1.0f), draw.position), glm::vec3(draw.size));
            push.albedoColor = draw.color;
            push.SetUvSlot(draw.uvSlot);
            if (run.key.unlit) push.flags |= PushConstantData::kUnlit;
            // The premultiplied pipeline takes the source colour whole, so the shader has to multiply it by alpha (as for a premultiplied material above).
            if (run.key.blend == BlendEquation::Premultiplied) push.flags |= PushConstantData::kPremultiplied;
            push.material = glm::vec4(1.0f, 0.0f, 1.0f, 0.0f);

            const int32_t slot = record(push);

            // BREAK, not continue, and not reachable while the fit above holds: it
            // is the defence for a `record` that disagrees with `ParticlesThatFit`.
            // `record` refuses only when the frame's instance buffer is full, and it
            // never empties again inside a frame - so every later particle would be
            // refused too, and carrying on would build the same batch out of the
            // same nothing while pretending to try.
            if (slot < 0) {
                full = true;
                break;
            }

            // Contiguity is the invariant a run's batch rests on, and it holds because
            // `record` appends and nothing else records between two particles.
            if (batchCount == 0) batchFirst = slot;
            ++batchCount;
            if (draw.model < 0) ++stats.particlesDrawn;   // a beam is not a particle
        }

        if (batchCount > 0) {
            commandBuffer.drawIndexed(runMesh->indexCount, batchCount, 0, 0, static_cast<uint32_t>(batchFirst));
            ++stats.drawCalls;
            ++draws;
        }
    }

    // Counted only when the frame needed more than the one draw (see Stats::particleRuns).
    if (draws > 1) stats.particleRuns = draws;
}

} // namespace Supersonic
