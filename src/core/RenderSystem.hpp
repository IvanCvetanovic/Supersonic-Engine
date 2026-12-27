#pragma once

#include <entt/entt.hpp>
#include <vulkan/vulkan.hpp>
#include <glm/glm.hpp>
#include <limits>
#include <vector>

#include "core/Components.hpp"
#include "renderer/VulkanDevice.hpp"
#include "renderer/VulkanPipeline.hpp"
#include "renderer/ScenePipelines.hpp"
#include "renderer/MeshRegistry.hpp"
#include "renderer/TextureRegistry.hpp"
#include "renderer/Frustum.hpp"

namespace Supersonic {

class AnimationLibrary;
struct DecalDraw;
struct DecalLook;

class RenderSystem {
public:
    // Per-pass counters, surfaced in the editor so culling is measurable
    // rather than something you have to take on faith.
    struct Stats {
        uint32_t drawn{0};
        uint32_t culled{0};

        // Of `drawn`, the ones diverted into the blended pass. Opaque and
        // blended cost different things and are fixed by different work, and
        // until now they were one number.
        uint32_t transparentDrawn{0};

        // DRAW CALLS, which is not the same number as `drawn` and never was.
        //
        // `drawn` counts ENTITIES that survived the frustum. A multi-material
        // model is one of those and issues one call per surface, the sky is a
        // call belonging to no entity, and a particle system is a call per
        // particle counted nowhere at all. So "one draw call per drawable" was
        // a property this engine did not have and nothing could see it.
        //
        // The scene pass only. The shadow pass has `shadowDrawn`, which is
        // already one-to-one with its own submissions.
        //
        // This is the number instancing moves. It is here so that when
        // instancing lands the drop is recorded rather than asserted.
        uint32_t drawCalls{0};

        // Particles submitted. NOT a call each any more - every particle in a
        // frame shares one mesh and one material set, so the whole sorted list
        // goes down as a single instanced draw. Counted separately because a
        // particle is not a drawable, and lumping the two together would make
        // `drawCalls` move for a reason `drawn` cannot explain.
        uint32_t particlesDrawn{0};
        // Summed across every cascade, so with four cascades an object visible
        // in two of them counts twice - which is what it costs.
        uint32_t shadowDrawn{0};
        uint32_t shadowCulled{0};

        // Joint matrices uploaded this frame, across every skinned entity.
        uint32_t skinnedMatrices{0};

        // Skinned entities the joint palette had no room for (HK1). They draw in
        // the bind pose, which on screen is a unit that stands frozen. Zero unless
        // the crowd is larger than the palette (GameManifest::skinPaletteMatrices).
        uint32_t skinnedDropped{0};

        // Levels of detail (HK3): the units with levels that the camera pass drew, by the level drawn, and the triangles of EVERY
        // drawable it drew, so that what the levels save can be read. All zero, and no [Counts] row, in a scene with no levels.
        uint32_t lodDrawn0{0};
        uint32_t lodDrawn1{0};
        uint32_t lodDrawn2{0};
        uint32_t lodDrawnFar{0};    // level 3 and beyond
        uint32_t lodTriangles{0};

        // Depth passes that were not recorded because their shadow map would
        // have come out identical. Out of shadowPasses.
        uint32_t shadowPassesSkipped{0};

        // The depth passes the frame has: the four cascades, six for each point
        // lamp that may cast and one for each spot lamp that may (HK8's budget;
        // 18 at the default). ShadowSettings::PassCount.
        uint32_t shadowPasses{0};

        // Draws the depth prepass recorded (HK6 stage B), zero in a frame that asked for no scene depth.
        uint32_t depthPrepassDraws{0};

        // ---- State changes, which are what batching actually removes ------
        //
        // The draw-call counter records that batching happened; these record
        // what it was FOR. A batch closes because something has to be bound,
        // so a frame's binds are the frame's batches minus the ones that
        // continued - and until now the only evidence that ten thousand cubes
        // bind one mesh once was that the draw count fell.
        //
        // THREE NUMBERS RATHER THAN ONE. A fused `stateChanges` hides which
        // bind moved, and the three cost different things and are fixed by
        // different work: a pipeline bind is the expensive one and happens
        // three times a frame by construction, a mesh bind is two buffer
        // binds, and a material bind is a descriptor set. Same argument the
        // struct already makes for splitting `drawn` from `drawCalls`.
        //
        // THE SCENE PASS ONLY, exactly as `drawCalls` is. The eighteen depth
        // passes bind their own pipeline once each and are counted by
        // `shadowDrawn` and `shadowPassesSkipped`; folding them in here would
        // make a number that moves when a light is added and cannot say why.
        uint32_t pipelineBinds{0};
        uint32_t meshBinds{0};
        uint32_t materialBinds{0};

        // Draws the frame REFUSED because its instance buffer was full, summed
        // across the passes.
        //
        // PassPlan has counted this since planning was split out, and nothing
        // ever read it: the number was computed, used to skip the draw, and
        // dropped on the floor. So a frame that silently declined to draw part
        // of the scene was indistinguishable, in every counter the engine has,
        // from a frame that drew all of it. That is precisely the shape of
        // "things disappear sometimes", and it should never have been the one
        // outcome nothing could see.
        uint32_t dropped{0};

        // Of `dropped`, the particles. Particles take a record each from the same
        // frame buffer as every drawable, and the particle loop used to stop at the
        // first refusal and count nothing: an emitter that outgrew the buffer lost
        // its newest-sorted particles and no counter, in any build, said so. They
        // are folded into `dropped` as well, so the `Dropped draws` row and the
        // speed gate that holds it at zero read them with no new row to record
        // (`tools/speed/counts.json` is exact, and a row it lacks is an error);
        // this field says how many of those were particles, as `transparentDrawn`
        // says how many of the drawn were blended. Written by `Render`, which is
        // the only place the refusal is known.
        uint32_t particlesDropped{0};

        // HUD images copied by this frame (UIImageStore::RecordPendingUploads, HK13): how many, their bytes, and how many updates
        // waited for a later frame because of the upload budget. The renderer writes them; zero in every frame that updated none,
        // and their rows are printed only when some frame's was not.
        uint32_t uiUploadsRecorded{0};
        uint32_t uiUploadBytes{0};
        uint32_t uiUploadsPending{0};

        // Draws whose material names a surface shader (HK9) that was not built, which the stock shader drew. LAST but one for the
        // row order of [Counts], where it is printed only when a frame had one.
        uint32_t surfaceFallbacks{0};

        // The draws the particle pass needed when it needed MORE THAN ONE (HK14: a run per change of texture, blend or lighting in the sorted list); 0 when the
        // particles were one draw or there were none, so that a scene of plain emitters prints no row and counts.json keeps its values. LAST, as above.
        uint32_t particleRuns{0};

        // HK15: how many elements the HUD's draw loops examined this frame (UISystem::Render's UIDrawCounts, copied here by the app; the renderer never writes it,
        // it is what [Counts] prints beside what the frame drew). Zero with no HUD, so the row is left out.
        uint32_t uiElementVisits{0};

        // HP4: decal quads drawn in the blended pass (core/Decals.hpp). Zero with none, so a scene without decals prints no row. After the HUD's, for the same order.
        uint32_t decalsDrawn{0};

        // HP2: renderables the views' layer masks left out (summed over the views of the frame), the overlay views drawn over the main one, and what they drew
        // (`drawn` counts theirs too). LAST, for the row order of [Counts], where each is printed only when a frame had one.
        uint32_t layerHidden{0};
        uint32_t overlayViews{0};
        uint32_t overlayDrawn{0};

        // HP3: render textures (core/RenderTextures.hpp): the pictures drawn this frame, the ones with a camera that were not (nothing shows it, not due, switched off), the
        // renderables drawn into them (`drawn` counts theirs too) and the pixels drawn. LAST, as above; printed only when a frame had one.
        uint32_t renderTextureViews{0};
        uint32_t renderTextureSkipped{0};
        uint32_t renderTextureDrawn{0};
        uint32_t renderTexturePixels{0};
    };

    // How many of a frame's gathered particles the instance buffer has room for
    // after `recordsUsed` records already written, and how many it must refuse.
    // Pure, so the arithmetic that decides what a frame draws is a number a
    // suite can set to three; the loop that records the particles takes `fit`
    // and never asks `record` to refuse, and `refused` is what the frame
    // reports. `recordsUsed` above `maxInstances` (a buffer already over) is
    // no room, not a wrap.
    struct ParticleRecordFit {
        uint32_t fit{0};
        uint32_t refused{0};
    };
    static ParticleRecordFit ParticlesThatFit(size_t gathered, size_t recordsUsed,
                                              uint32_t maxInstances);

    // What a frame reports of the particles `ParticlesThatFit` refused: they are added to `dropped` (the `Dropped draws` row) and to `particlesDropped`.
    // Pure and apart from `Render`, so that the two counters the speed gate and the readout trust are held by a suite and not only by a run of the
    // engine on a scene with more particles than the buffer has records.
    static void CountRefusedParticles(Stats& stats, const ParticleRecordFit& fit);

    // Draws every visible entity using its own MeshComponent geometry,
    // MaterialComponent parameters and its own albedo texture, rather than one
    // hardcoded cube and one global checkerboard for everything.
    // Opaque geometry first, then transparent back-to-front.
    //
    // Two passes rather than one sorted list: opaque draws want to be grouped
    // by material to avoid rebinding, and transparent draws must be ordered by
    // distance instead. Those are different orders and cannot both be had from
    // one traversal.
    //
    // The sky is drawn by this function rather than after it, and the reason is
    // the transparent pass. A blended surface does not write depth, so a pane
    // with nothing but sky behind it leaves the depth buffer at the clear value
    // - and a sky drawn afterwards at z = 1.0 with a lessOrEqual compare passes
    // that test and paints over the pane. Transparency worked indoors, where
    // opaque geometry had claimed the depth, and vanished against the horizon.
    //
    // Drawn between the two passes rather than before both: the depth
    // rejection that makes the sky nearly free still works, because the opaque
    // pass has already run.
    static void Render(
        entt::registry& registry,
        // The opaque pipeline and the blended ones, one per blend equation and bound per run (see BlendRun).
        const ScenePipelines& pipelines,
        VulkanPipeline* skyPipeline,
        MeshRegistry& meshes,
        TextureRegistry& textures,
        vk::CommandBuffer commandBuffer,
        vk::DescriptorSet sceneSet,
        const Frustum& frustum,
        const glm::vec3& viewPosition,
        Stats& stats,

        // Where the per-draw records go. FILLED here and uploaded by the caller
        // after recording finishes, which is in time: recording writes draw
        // commands, and the buffer those commands read is not touched until the
        // GPU runs them.
        //
        // A vector rather than a mapped pointer, so the count is the vector's
        // own size and cannot disagree with what was written.
        std::vector<PushConstantData>& instances,
        uint32_t maxInstances,

        // HP2: the camera's render layer mask, and whether this is the frame's first view (a later one appends to `instances` and keeps what is there).
        uint32_t layerMask = kAllRenderLayers,
        bool firstView = true
    );

    // One entity, resolved down to what a depth pass actually needs.
    //
    // A frame runs EIGHTEEN depth passes - four cascades, six faces for each
    // point-light slot, one for each spot slot - and every one of them used to
    // walk the registry from scratch: two component lookups, a mesh-registry
    // lookup, a try_get for the skin, and eight corner transforms to build the
    // world bounds. All of that is identical in all eighteen. The only thing
    // that differs between passes is which frustum the bounds are tested
    // against.
    //
    // So it is gathered once and the passes read it. That is the difference
    // between eighteen registry traversals per frame and one.

    // The y rank (S15) of a draw that has no y-sort: +infinity, which a descending
    // comparison (higher rank drawn FIRST) puts first, so such a draw is the
    // farthest among those that tie on layer, depth and sortKey.
    static constexpr float kNoYRank = std::numeric_limits<float>::infinity();

    // A draw's y rank, computed at the gather. With ySort off it is kNoYRank; with
    // it on it is the origin's world y plus the offset, so that a LOWER y (nearer
    // the bottom of a +y-up screen) has the lower rank and is drawn later, on top.
    // Static and pure, so that a test can reach it with no registry.
    static float YRankFor(bool ySort, float worldY, float offset);

    // The same, from what the gather has in hand: the renderable's own switch and offset, and the origin's world y read from the WORLD matrix's
    // translation column (glm is column major: `world[3].y`). A function of its own so that "which element of the matrix" is a test that needs no
    // device and not a reading; the mutation pass of S15 swapped it for the x, when the gather was inline and nothing ran it, and nothing noticed.
    // The gather itself is GatherDraws below, run by test_device.
    static float YRankOf(const RenderableComponent& renderable, const glm::mat4& world);

    // One opaque draw, gathered before any of them is recorded.
    //
    // The opaque pass used to record each draw the instant it found it, so its
    // order WAS the registry's and there was no moment at which an order could
    // be chosen. Gathering first is what makes sortKey possible; the transparent
    // pass has always worked this way, because a back-to-front sort needs the
    // same thing.
    struct OpaqueDraw {
        glm::mat4 matrix{1.0f};

        // BY VALUE, for the reason spelled out on ShadowCaster below: Get
        // returns a pointer INTO a vector that Upload push_backs onto, so one
        // upload mid-frame would dangle every pointer gathered before it.
        vk::Buffer vertexBuffer{};
        vk::Buffer indexBuffer{};

        entt::entity entity{entt::null};
        uint32_t indexCount{0};
        uint32_t meshID{0};
        uint32_t albedoTextureID{0};
        uint32_t normalTextureID{0};
        uint32_t ormTextureID{0};
        uint32_t overlayTextureID{0};

        int32_t sortKey{0};

        // The gloss map's, LAST: the gather builds this positionally, and a
        // field added in the middle would shift every value after it into its
        // neighbour's place without a word from the compiler.
        uint32_t glossTextureID{0};

        // MaterialComponent::clampToEdge, after the gloss for the same reason.
        // Read from the material at the gather, every frame, rather than
        // resolved onto the renderable with the ids: a switch is not a path,
        // and the resolve runs only when a path changes.
        bool clampToEdge{false};

        // The sorting layer and the y rank (S15), LAST for the reason the gloss
        // is: the gather is positional. Layer 0 and kNoYRank are what a draw
        // that says nothing holds, and with every draw so the order is unchanged.
        int32_t sortLayer{0};
        float yRank{kNoYRank};

        // The renderable's surfaceShaderID (HK9), for a material that names a shader. LAST.
        uint32_t surfaceShader{0};
    };

    // Orders a gathered opaque list by sorting layer, then sortKey, both
    // ascending, then the y rank (descending, NaN last), STABLY.
    //
    // Returns whether it reordered anything. False means no draw had an
    // opinion (layer 0, key 0 and no y rank on every one), the list was left
    // untouched, and the caller records exactly the sequence it gathered -
    // which is what makes a scene that sets nothing render as it always did,
    // rather than as whatever std::sort felt like.
    //
    // THE LIMIT, which the inspector's tooltip also says: the opaque pass writes
    // depth, so for two opaque surfaces that overlap the depth buffer decides
    // what is in front, and a layer or a rank only reorders the draw calls
    // (overdraw, and which of two coplanar surfaces wins a tie). A 2D scene that
    // wants its order to BE the picture draws its sprites blended.
    //
    // Stable, so equal keys keep gather order. That order is the registry's and
    // is not a contract, but it is TODAY's, and preserving it is the difference
    // between "no scene changed" and "no scene changed much".
    //
    // Static and pure so a test can reach it with no device, no registry and no
    // mesh registry - the same reason ShadowAlphaFor is exposed.
    static bool SortOpaqueDraws(std::vector<OpaqueDraw>& draws);

    // ---- The plan: what a pass will bind and draw, decided before any of it
    // is recorded ----------------------------------------------------------
    //
    // Three passes in this file batch consecutive draws, and until now each
    // wrote the rule out for itself: the opaque pass keyed on mesh id, index
    // range and material set; the blended pass on a mesh POINTER and a
    // material set; the particles on nothing at all, because everything they
    // bind is bound once outside their loop. Three copies of one decision,
    // and not one of them was reachable by a test - the whole thing needs a
    // command buffer, a device and two registries to run.
    //
    // What that costs is written in the plan this engine already has: "assert
    // counts, never milliseconds", against sixty-five suites and not one
    // asserting on any cost quantity. "One draw call per drawable" was false
    // for a year and invisible, and the counter that found it can only be
    // read by launching the editor and looking at a panel.
    //
    // So the decision is separated from the recording. PlanPass takes the
    // draws a pass is about to submit and answers what it will cost: which
    // batches, how many binds, how many records, what is dropped. Pure,
    // static, device-free, and the recorder does what the plan says rather
    // than deciding again - so the counter and the loop cannot come to
    // disagree, which is the same argument DrawCallsForMesh already makes one
    // level down.

    // One draw a pass is about to submit, reduced to what decides whether it
    // can join the batch in front of it.
    //
    // Keyed by NUMBER rather than by Vulkan handle so the decision is
    // testable: a descriptor set and a mesh id are both just identities to
    // the batcher, and a suite cannot make a descriptor set. The caller
    // supplies whatever identity its pass batches on - a mesh id, a pointer,
    // a handle - and only equality is ever asked of it.
    struct PassDraw {
        uint64_t meshKey{0};
        uint32_t firstIndex{0};
        uint32_t indexCount{0};

        // ZERO MEANS NO MATERIAL SET, and therefore no bind - which is what a
        // null descriptor set already meant to the loops this replaces.
        uint64_t materialKey{0};

        // SurfaceShaders' id of the draw's own shader, 0 for the stock one. A change of it ends a batch. LAST for the
        // positional constructors.
        uint32_t surfaceShader{0};
    };

    // One drawIndexed, and what has to be bound before it.
    struct PassBatch {
        uint64_t meshKey{0};
        uint32_t firstIndex{0};
        uint32_t indexCount{0};
        uint64_t materialKey{0};

        // Where this batch's instance records start and how many there are.
        // Contiguous by construction, which is what lets one call name them.
        uint32_t firstInstance{0};
        uint32_t instanceCount{0};

        // Whether the recorder must bind before issuing this batch. False
        // when the previous batch left the right thing bound - which is the
        // whole point of the run-length grouping and the number the state
        // counters report.
        bool bindsMesh{false};
        bool bindsMaterial{false};

        // The draws' surface shader, which the recorder binds the pipeline by.
        uint32_t surfaceShader{0};
    };

    struct PassPlan {
        std::vector<PassBatch> batches;

        uint32_t meshBinds{0};
        uint32_t materialBinds{0};

        // Instance records the recorder must write, in draw order.
        uint32_t instances{0};

        // Draws refused because the frame's instance buffer is full. Planned
        // rather than discovered, so the capacity a pass runs against is a
        // number a test can set to three.
        uint32_t dropped{0};

        uint32_t DrawCalls() const { return static_cast<uint32_t>(batches.size()); }
    };

    // No mesh and no material set bound yet. Not a valid key for either: a
    // mesh id is a vector index and a descriptor handle is a pointer.
    static constexpr uint64_t kNothingBound = 0xFFFFFFFFFFFFFFFFull;

    // Groups consecutive draws into batches, CONSECUTIVE ONLY AND NEVER A
    // RE-SORT.
    //
    // The order of `draws` is load-bearing in all three callers and for two
    // different reasons: the opaque pass carries an authored sortKey, and the
    // blended and particle passes carry a back-to-front depth order that is
    // the difference between a correct frame and a wrong one. A batch closes
    // the moment the mesh, the index range or the material set changes.
    //
    // `firstInstance` is where this pass's records start in the frame's
    // shared instance buffer, and `capacity` is that buffer's size: the
    // passes run one after another into one buffer, so a pass cannot decide
    // its own capacity without knowing what came before it.
    //
    // `boundMesh` and `boundMaterial` are what the pass starts with already
    // bound. Every caller today starts with nothing, and passing that in
    // rather than assuming it is what lets a test ask whether the first draw
    // of a pass rebinds something it already has.
    static PassPlan PlanPass(const std::vector<PassDraw>& draws,
                             uint32_t firstInstance,
                             uint32_t capacity,
                             uint64_t boundMesh = kNothingBound,
                             uint64_t boundMaterial = kNothingBound);

    // How many draw calls one drawable costs in the opaque pass.
    //
    // ONE PER SURFACE for a multi-material model, one for everything else. A
    // single-section mesh takes the same path as a sectionless one on purpose -
    // see GpuMesh::sections - so the loop has no special case, and neither does
    // this.
    //
    // Split out for the same reason the sorts are: it is the DECISION the draw
    // loop bounds itself by, it needs no device, and it is the only place the
    // gap between "drawables" and "draw calls" is decided. The loop uses it, so
    // the counter and the loop cannot come to disagree about what a draw is.
    //
    // A null mesh is one call, matching the loop: a drawable whose mesh has
    // gone is still bound and pushed, it simply submits nothing.
    static uint32_t DrawCallsForMesh(const GpuMesh* mesh);

    // One blended draw, gathered before the pass is recorded.
    //
    // Out here beside OpaqueDraw rather than local to Render for the reason
    // SortOpaqueDraws is static: the ordering is the part with a decision in
    // it, and a decision that cannot be reached without a device is a decision
    // nothing tests.
    struct TransparentDraw {
        entt::entity entity{entt::null};
        const GpuMesh* mesh{nullptr};
        glm::mat4 matrix{1.0f};
        uint32_t albedoTextureID{0};
        uint32_t normalTextureID{0};
        // Matches RenderableComponent's default, which is the neutral ORM and
        // not id 0 - that one is the sRGB white ALBEDO. Unreachable, because
        // the single construction site sets it, and wrong on the day it is not.
        uint32_t ormTextureID{2};
        // And the black overlay's, for the same reason.
        uint32_t overlayTextureID{4};

        // ALONG THE VIEW DIRECTION, not the distance to the camera.
        //
        // This was the squared distance to the camera position, which orders
        // correctly only when everything is roughly ahead of the view. Under an
        // ORTHOGRAPHIC projection it is wrong outright: what decides occlusion
        // is depth along the view axis alone, so two quads at the same depth
        // sorted by how far SIDEWAYS they were, and one off to the edge drew
        // behind one straight ahead. A 2D scene is entirely made of quads at a
        // few depths spread across the screen, which is the case this breaks
        // hardest and the reason it was found.
        //
        // Signed, and not squared: a square throws away the sign, so anything
        // behind the camera sorted as though it were the same distance in
        // front. Perspective culling hid that; an ortho box does not.
        float viewDepth{0.0f};

        // The tie-break, so the order is TOTAL.
        //
        // Coplanar transparent quads are the normal case in 2D, and their depth
        // is not merely close but equal - at which point std::sort is free to
        // order them however it likes, and did. That is a flicker whose cause
        // is the standard library, and it is the same defect the broadphase had
        // until its comparator was made total.
        //
        // sortKey is what the engine already offers for exactly this, and the
        // opaque pass has honoured it since sortKey existed. The blended pass
        // ignored it, so the one place a 2D game most needs explicit layering
        // was the one place it did not work.
        int32_t sortKey{0};

        // Last resort, and it is the gather order. Two draws agreeing on depth
        // AND on sortKey are genuinely unordered by anything the scene said, so
        // this pins them to the order they were found in rather than leaving it
        // to the sort. Stable input, stable frame.
        uint32_t gathered{0};

        // How it composites with what is behind it (MaterialComponent::blend):
        // mixed, added, or premultiplied. Not a sort key: see BlendRun.
        BlendEquation blend{BlendEquation::Mix};

        // The gloss map's, last for the reason OpaqueDraw gives. 0 is the
        // white texture, which is also the gloss map's neutral.
        uint32_t glossTextureID{0};

        // MaterialComponent::clampToEdge, as OpaqueDraw carries it.
        bool clampToEdge{false};

        // The sorting layer and the y rank (S15), last for the same reason: see
        // OpaqueDraw. The layer is the FIRST key of SortTransparentDraws and
        // overrules viewDepth; the rank is the fourth, after sortKey.
        int32_t sortLayer{0};
        float yRank{kNoYRank};

        // MaterialComponent::groundBias (HK10): drawn by the biased variant of its blend's pipeline. Not a sort key
        // either (see BlendRun). Last for the positional constructors.
        bool biased{false};

        // The renderable's surfaceShaderID (HK9), as OpaqueDraw carries it.
        uint32_t surfaceShader{0};

        // HP4: the index of this draw's record in the decal records when it is a decal (which has no entity), else -1. LAST.
        int32_t decal{-1};
    };

    // Orders blended draws by sorting layer (ascending, and FIRST: it overrules
    // the depth, which is what a sorting layer is), then back to front, then by
    // sort key, then by y rank (a lower world y later, NaN last), then by gather
    // order. A TOTAL order on purpose - see TransparentDraw::sortKey.
    //
    // Static and pure, so a test can reach it with no device, no registry and
    // no mesh registry. The same reason SortOpaqueDraws and ShadowAlphaFor are
    // exposed.
    static void SortTransparentDraws(std::vector<TransparentDraw>& draws);

    // THE GATHER (S15): the walk that decides WHAT a frame's scene passes draw and in what order, lifted out of Render so that a suite can run it. Every visible, active
    // renderable with a mesh that has geometry and a box that meets the frustum becomes one record, an opaque one or (its material says transparent) a blended one, carrying
    // the renderable's sorting layer and its y rank (YRankOf over the world matrix); the box is the one the culling counts, `stats` says how many were drawn, culled and
    // diverted into the blended pass, and both lists are cleared first and come back SORTED into the order their passes record (SortOpaqueDraws, SortTransparentDraws).
    //
    // Before this was a function, the one thing S15 adds to the gather (a renderable's layer and rank reaching the sort) was held by no test: the sorts and the rank were
    // tested as pure functions and the codec as a codec, and a gather that passed 0 for the layer, or the no-rank sentinel for the rank, passed every suite. It needs a
    // MeshRegistry (a draw record holds the mesh's buffers), so the suite that runs it is test_device, on whatever device the machine has.
    static void GatherDraws(entt::registry& registry, MeshRegistry& meshes, const Frustum& frustum, const glm::vec3& viewPosition,
                            Stats& stats, std::vector<OpaqueDraw>& opaque, std::vector<TransparentDraw>& transparent,
                            uint32_t layerMask = kAllRenderLayers);

    // THE DECALS (HP4, core/Decals.hpp). `DecalRecord` is one decal's push record, with no device. `AppendDecalDraws` adds a blended, depth-biased
    // draw to `transparent` for every live decal whose quad meets the frustum (its record at `records[decal]`, which is cleared first), counts them
    // in `stats`, prunes what is over and sorts the list again. With no decals `transparent` is untouched. Among decals the order is spawn order:
    // each carries a depth that sorts it first in its layer, newest last, so on top. A decal is drawn by a view whose `layerMask` shares a render layer with the
    // surface it lies on (RenderableComponent::renderLayers; the default layer for one on nothing). Both the pool's records and the DecalComponents are drawn, the components first; one farther
    // from `viewPosition` than DecalSettings::maxDistance is left out.
    static PushConstantData DecalRecord(const DecalDraw& draw, const DecalLook& look, int32_t probeIndex);
    static void AppendDecalDraws(entt::registry& registry, MeshRegistry& meshes, const Frustum& frustum, const glm::vec3& viewPosition, Stats& stats,
                                 std::vector<TransparentDraw>& transparent, std::vector<PushConstantData>& records,
                                 uint32_t layerMask = kAllRenderLayers);

    // A run of consecutive blended draws, in the SORTED order, sharing a blend.
    //
    // The blend is pipeline state, so each run is one pipeline bind. The runs
    // are cut from the sorted list rather than the list being grouped by blend
    // first: grouping would save binds and draw every glow after every pane, or
    // before it, whatever their depths - right in most frames, and wrong in
    // exactly the one where a halo sits between two sprites.
    struct BlendRun {
        uint32_t first{0};
        uint32_t count{0};
        BlendEquation blend{BlendEquation::Mix};
        // Whether the run is drawn with the depth bias of a groundBias material (HK10).
        bool biased{false};
        // The run's surface shader (HK9), 0 for the stock one: a pipeline is one bind.
        uint32_t surfaceShader{0};
    };

    // The runs of `sorted`, in order. None for an empty list, and one for a
    // frame in which every blended surface blends alike - which records what
    // the pass recorded before there was more than one blend.
    static std::vector<BlendRun> BlendRuns(const std::vector<TransparentDraw>& sorted);

    // The pipeline equation a transparent material's blend asks for. Alpha is
    // Mix, Additive is Add, Premultiplied is Premultiplied: one table, so the
    // gather and a suite cannot come to disagree about it.
    static BlendEquation EquationFor(MaterialComponent::BlendMode blend);

    // What a material writes into its draw's record AFTER everything else has
    // had its say - the material branch and a mesh surface's override both
    // write albedoColor, material and emissive, and a 2D sprite gives those
    // fields a meaning of their own (PushConstantData::kSprite2D).
    //
    //   - unlit with sprite2D.enabled: kSprite2D, kNormalYDown when asked,
    //     the light mask, albedoColor.rgb = tint x ambient, emissive =
    //     (tint, height), material = (overlayStrength, 0, 0, alphaCutoff).
    //   - transparent with blend Premultiplied: kPremultiplied.
    //
    // Anything else is left exactly as it was, so every existing draw writes
    // the record it wrote before. Static and pure so a suite can read the
    // packing; BuildRecord calls it last of the material's say.
    static void ApplySprite2D(const MaterialComponent& material, PushConstantData& push);

    // Lays a highlight (HS20, HighlightComponent) over a finished record: the tint multiplies the colour (a lit or unlit albedo, a 2D sprite's base and its light
    // tint), the glow is added to what a lit surface emits and, where nothing reads emission (unlit, 2D sprite), to the colour. Alpha, material and flags are never
    // touched, so cut-outs, blending and shadows are as before. BuildRecord calls it for stock draws only, never for a surface shader's.
    static void ApplyHighlight(const HighlightComponent& highlight, PushConstantData& push);

    // Whether a draw of `material`, made with the surface shader `surfaceShader` (0 for the stock one), takes the emissive map into its overlay slot
    // (HK12): a lit material that names one and is drawn by the stock shader. The gather's one rule, and pure so that a suite can hold it.
    static bool UsesEmissiveMap(const MaterialComponent& material, uint32_t surfaceShader);

    // Whether a draw of `material` made with the surface shader `surfaceShader` (0 for the stock one), skinned or not, takes its soil blend into the
    // five map slots (HK11): the block is on and names a weight map, the material is lit, the draw is the stock shader's and it is not skinned.
    static bool UsesSoilBlend(const MaterialComponent& material, uint32_t surfaceShader, bool skinned);

    // Whether shader.frag reads the soil blend's slots, which is what the sync asks before it hands them over: PushConstantData::kSoilBlendSampled unless
    // the registry's context holds one of these, which is how a suite runs the resolve and the record before the blobs of batch W6-1 exist.
    struct SoilSampling {
        bool sampled{PushConstantData::kSoilBlendSampled};
    };

    // The 128 bytes one draw writes into the instance buffer: the model matrix,
    // the probe, the material (or its defaults), an imported surface when
    // `surface` is one (ResolveSurface), a 2D sprite's packing, and the skin's
    // place in the palette; and for a draw made with a game's surface shader
    // (`surfaceShader` not 0, HK9) the material's surfaceParams over the three
    // material vectors. The scene passes' one record builder, public so that a
    // suite can hold what a draw writes.
    static PushConstantData BuildRecord(const entt::registry& registry, entt::entity entity, const glm::mat4& model,
                                        const MeshMaterial* surface = nullptr, uint32_t surfaceShader = 0);

    // What makes two particles part of one draw (HK14): the texture and whether it is a camera-facing quad with it or the cube with the white set, the mesh, the
    // blend and the lighting. Every particle of an emitter that asks for none of them has the default, so a scene of such emitters is the one draw it always was.
    struct ParticleKey {
        uint32_t textureID{0};
        uint32_t meshID{0};      // the unit quad of a textured particle; unused (0) for the cube
        bool textured{false};
        BlendEquation blend{BlendEquation::Mix};
        bool unlit{false};
        bool operator==(const ParticleKey&) const = default;
    };

    // A run of consecutive particles, in the SORTED order, with one key: one instanced draw.
    struct ParticleRun {
        uint32_t first{0};
        uint32_t count{0};
        ParticleKey key{};
    };

    // One live particle, gathered from every emitter before any of them is
    // recorded. Out here beside TransparentDraw for the same reason: the
    // ordering is the part with a decision in it.
    struct ParticleDraw {
        glm::vec3 position{0.0f};
        glm::vec4 color{1.0f};
        float size{1.0f};

        // Along the view direction and signed, for the reason
        // TransparentDraw::viewDepth gives.
        float viewDepth{0.0f};

        // THE TIE-BREAK, and particles need it more than meshes do.
        //
        // Every particle an emitter spawns on one frame starts at the emitter's
        // own position, so their depths are not merely close but BIT-EQUAL -
        // and the comparator was a single float run through std::sort, which is
        // free to order equal elements however it likes and is not even
        // required to do it the same way twice. That is the defect
        // TransparentDraw::sortKey was added to close, in the one pass where
        // equal keys are the common case rather than the coincidence.
        //
        // There is no authored key to break the tie with: a particle is not an
        // entity and nothing can give it one. Gather order is what there is,
        // and it is a real order - emitters in registry order, particles in
        // pool order - so the frame is reproducible even though the tie is
        // arbitrary.
        uint32_t gathered{0};

        // What it is drawn with (HK14): the run planner cuts on `key`; `uvSlot` is the atlas cell's slot in the frame's UV table, 0 for none. Last for the
        // positional constructors.
        ParticleKey key{};
        int32_t uvSlot{0};
        // A draw that is not a camera-facing quad or a cube (a beam, HP9): the index of its model matrix in the list it was gathered with, -1 for a particle.
        int32_t model{-1};
    };

    // Every draw of the particle pass (HK14, HP9) into `draws` and `models` (both cleared first): the particles of `registry` as GatherParticleDraws makes them, then the beams of the
    // registry (core/Beam.hpp), each as one draw whose `model` indexes `models`. With no beam and no `effects` (the effects world's registry, core/EffectsWorld.hpp, whose
    // particles and beams are added after the registry's own) the draws are exactly GatherParticleDraws'. A hidden unit's are left out when the game's FogHider asks (core/FogExtras.hpp).
    static void GatherEffectDraws(const entt::registry& registry, const Frustum& frustum, const glm::vec3& viewPosition,
                                  std::vector<ParticleDraw>& draws, std::vector<glm::mat4>& models, const entt::registry* effects = nullptr);

    // The runs of `sorted`, in order, into `out` (cleared first): consecutive particles with an equal key. The sorted order is never regrouped, so emitters of
    // different textures or blends still interleave as their depths say. None for no particles. Pure, so a suite reads it with no device.
    static void PlanParticleRuns(const std::vector<ParticleDraw>& sorted, std::vector<ParticleRun>& out);

    // The UV transform slots of the textured emitters' atlas cells (HK14), appended to `table` (which holds the materials' entries, slot 0 the identity), up to
    // `capacity` entries in all. One block per (columns, rows) grid among the emitters that are active, have a picture and a live particle, and have more than one
    // cell; a block holds every cell where one of its emitters flips through them, else the first. Records each emitter's block in uvSlotBase and uvSlotCount.
    // Returns the cells that did not fit (they draw with the identity, the whole picture).
    static uint32_t GatherParticleUvTransforms(entt::registry& registry, std::vector<UvTransform>& table, uint32_t capacity);

    // Where the unit quad of a textured particle goes (HK14): centred on `position`, `size` wide and high, its +x along `right`, its +y along `up` and its +z
    // (the quad's normal) toward the eye. Pure, so that it faces the camera in a suite.
    static glm::mat4 BillboardModel(const glm::vec3& position, float size, const glm::vec3& right, const glm::vec3& up);

    // Every live particle of every emitter that is in the world (a switched-off emitter's particles are frozen, not shown:
    // core/Activation.hpp), in emitter order and pool order, with the depth along the view direction and the gather index
    // the tie-break needs. Out here, and static, so that what is gathered can be held without a device.
    static void GatherParticleDraws(const entt::registry& registry, const glm::vec3& viewPosition,
                                    const glm::vec3& viewDirection, std::vector<ParticleDraw>& out);
    // The same without clearing `out`, and the beams of a registry as GatherEffectDraws adds them (HP9).
    static void AppendParticleDraws(const entt::registry& registry, const glm::vec3& viewPosition,
                                    const glm::vec3& viewDirection, std::vector<ParticleDraw>& out,
                                    const std::vector<entt::entity>* skip = nullptr);
    static void AppendBeamDraws(const entt::registry& registry, const Frustum& frustum, const glm::vec3& viewPosition,
                                std::vector<ParticleDraw>& out, std::vector<glm::mat4>& models, const std::vector<entt::entity>* skip = nullptr);

    // Orders particles back to front, then by gather order. Total, static and
    // pure, for the reason SortTransparentDraws is.
    static void SortParticleDraws(std::vector<ParticleDraw>& draws);

    struct ShadowCaster {
        glm::mat4 model{1.0f};

        // WORLD bounds, already transformed. This is the eight-corner
        // transform that was being redone per pass.
        glm::vec3 worldMin{0.0f};
        glm::vec3 worldMax{0.0f};

        // BY VALUE, not a GpuMesh*.
        //
        // This held a pointer, justified by the mesh registry being write-once.
        // It is not: Replace moves new buffers over an existing id and
        // Invalidate guts one, which is why the class keeps a generation
        // counter. And Get returns a pointer INTO a std::vector that Upload
        // push_backs onto, so one upload during a frame would dangle every
        // pointer gathered before it.
        //
        // Nothing acquires a mesh inside DrawFrame today, so the pointer never
        // actually dangled - but the only thing standing between that and a use
        // after free was a call ordering, defended by a comment that was wrong
        // about why. Three values weigh less than a pointer plus that argument.
        vk::Buffer vertexBuffer{};
        vk::Buffer indexBuffer{};

        // WHICH RUN OF INDICES. A caster used to be a whole mesh, because the
        // depth pass had one material for it - and that made a cut-out on any
        // surface but the first impossible to express: the holes are in that
        // surface's texture, and one draw can bind only one.
        //
        // A mesh whose surfaces all cut at zero is still ONE caster covering
        // every index, which is the overwhelmingly common case and every model
        // in HUSK. Splitting only happens where a surface actually cuts, so
        // nothing that did one draw now does eight.
        uint32_t firstIndex{0};
        uint32_t indexCount{0};
        uint32_t meshID{0};

        uint32_t skinPaletteBase{0};
        int32_t skinJointCount{0};

        // How this caster's albedo is sampled. Identity for almost every
        // caster; the exception is a cut-out surface whose material scrolls,
        // where the holes are somewhere other than where the texture puts them.
        UvTransform uvTransform{};

        // Above zero means this caster occludes only where its albedo is
        // opaque enough, and it is drawn by the cut-out depth pipeline instead
        // of the plain one. Zero - the overwhelmingly common case - means the
        // depth pass never looks at a texture, exactly as before.
        float alphaCutoff{0.0f};

        // The material's own alpha factor, the second half of the same test
        // the scene pass makes: texture alpha times factor, against the cutoff.
        float baseAlpha{1.0f};

        // The albedo this caster is cut against, resolved once for the frame.
        //
        // A HANDLE rather than the texture id, for the reason vertexBuffer
        // above is one: TextureRegistry::ReplaceRGBA swaps the image under a
        // stable id and drops every material set naming it, so the id alone
        // would leave a leaf cut to the texture it replaced - and the shadow
        // cache, which hashes this struct, would never notice.
        //
        // Null on an opaque caster, which is what alphaCutoff == 0 means.
        vk::DescriptorSet materialSet{};

        // What the albedo held when the pass was gathered, when it is a picture the renderer draws (TextureRegistry::ContentStamp): the holes move with what it
        // shows while the set and every handle stay the same. 0 for every other texture, and then it is not part of the signature.
        uint64_t contentStamp{0};
    };

    // What a material asks of the depth pass, reduced to the two numbers the
    // pass can act on. Split out from the gather so the policy is testable
    // without a device: the gather itself needs a MeshRegistry with real GPU
    // buffers in it, and this does not.
    //
    // `casts` is false only for a blended surface that named no cutoff: it
    // occludes nowhere, and never reaches the depth pass at all.
    struct ShadowAlpha {
        bool casts{true};
        float cutoff{0.0f};
        float baseAlpha{1.0f};
    };
    static ShadowAlpha ShadowAlphaFor(const MaterialComponent* material);

    // Everything visible that casts a shadow. Clears `out` and refills it, so a
    // caller can keep one vector for the life of the renderer and never
    // allocate again after the first frame.
    //
    // PARTITIONED, not in registry order: every opaque caster first, then every
    // cut-out one. The depth pass then switches pipeline once per pass instead
    // of once per run of casters, and an opaque caster never pays for the
    // cut-out pipeline's descriptor bind.
    static void GatherShadowCasters(entt::registry& registry, MeshRegistry& meshes,
                                    TextureRegistry& textures,
                                    std::vector<ShadowCaster>& out);

    // What an entity's mesh and texture ids depend on, reduced to a number.
    //
    // Never zero, so a component that has never been resolved is distinguishable
    // from one whose inputs happen to hash to nothing. Either component may be
    // absent, and absent is a different answer from present-and-empty: an entity
    // with no MeshComponent falls back to the cube, and one with an empty path
    // asks the registry for the default primitive.
    //
    // Every path that selects a texture is in it: albedo, normal, ORM and the
    // overlay.
    //
    // `decodesColourTextures` is RenderSettings::decodesColourTextures() for the
    // scene: the same albedo path is a different upload in each colour space,
    // so a scene switching its encoding must re-resolve every entity even
    // though no path on any of them changed. Not defaulted, so a caller cannot
    // forget the scene has a say.
    static uint64_t ResourceSignature(const MeshComponent* mesh,
                                      const MaterialComponent* material,
                                      uint64_t meshGeneration,
                                      uint64_t textureGeneration,
                                      bool decodesColourTextures,
                                      bool skinned = false);

    // Everything one depth pass would draw, reduced to a number.
    //
    // Two shadow maps rendered from the same signature are the same image, so a
    // pass whose signature has not changed since it was last recorded can be
    // skipped entirely - and eighteen render passes per frame is most of what
    // the shadow half of a small scene costs.
    //
    // Culled first, deliberately. A signature over EVERY caster would be dirtied
    // by anything moving anywhere in the level, which in a scene where anything
    // moves means never skipping a pass. Taking only what survives this light's
    // frustum means a crate moving at the far end of the level leaves the lamp
    // over here alone. The cull is the cheap half of the pass, so paying for it
    // twice on the frames that do render is a good trade against paying for the
    // whole pass on the frames that need not.
    //
    // What goes into it is everything that can change the image: the light's
    // transform, and per visible caster its world matrix, its bounds, its mesh,
    // that mesh's buffer handle and index count - so an asset reloaded in place
    // is a different signature - and its skinning offsets. The joint palette
    // itself is mixed in by the caller, since it lives in the renderer.
    static uint64_t ShadowPassSignature(const std::vector<ShadowCaster>& casters,
                                        const glm::mat4& lightViewProj,
                                        const Frustum& lightFrustum,
                                        uint64_t seed);

    // Mixes arbitrary bytes into a signature. FNV-1a: not a hash anyone should
    // rely on for anything but change detection, which is all this is - a
    // collision means a stale shadow, and at 64 bits that is not a risk worth
    // a stronger hash.
    static uint64_t MixSignature(uint64_t signature, const void* data, size_t bytes);

    // The joint palette in a signature (HK1): eight bytes at a time instead of one, because it is the one thing hashed every frame that grows
    // with the crowd (8,192 matrices are 512 KiB). Every matrix, its place in the order and how many there are reach the answer; it is a
    // change detector like the above and nothing else.
    static uint64_t DigestPalette(uint64_t signature, const glm::mat4* matrices, size_t count);

    // Shadow pass for one cascade, cube face or spot.
    //
    // Two pipelines, because the casters want two different things. Almost all
    // of them are solid: only positions matter, no material is bound, and the
    // fragment stage writes nothing. The rest are cut-out, and occlude only
    // where their albedo is opaque - those need the texture, the cutoff, and a
    // cull mode that does not swap which face of a card is doing the casting.
    //
    // The list arrives partitioned, so this switches between the two once.
    static void RenderDepthOnly(
        const std::vector<ShadowCaster>& casters,
        VulkanPipeline& pipeline,
        VulkanPipeline& cutoutPipeline,
        vk::CommandBuffer commandBuffer,
        vk::DescriptorSet sceneSet,
        const glm::mat4& lightViewProj,
        const Frustum& lightFrustum,
        Stats& stats
    );

    // What the depth prepass writes (HK6 stage B; renderer/SceneDepth.hpp): the surfaces the opaque pass draws, and no others. Visible, switched on,
    // with a mesh, not blended (which writes no depth in the scene pass either) and not cut out: an alpha-tested surface would need the cut-out fragment
    // shader seen from the camera, which is a later step. A multi-surface mesh with a cut-out surface contributes its other surfaces one by one.
    // Casting a shadow is not asked. Records are ShadowCasters with no cutoff; culled at record time, against the camera's frustum. Clears `out`.
    static void GatherDepthPrepassDraws(entt::registry& registry, MeshRegistry& meshes, std::vector<ShadowCaster>& out,
                                        uint32_t layerMask = kAllRenderLayers);

    // Records them with the depth-only pipeline, the view-projection multiplied into each draw's push constant; counts stats.depthPrepassDraws.
    static void RenderDepthPrepass(const std::vector<ShadowCaster>& draws, VulkanPipeline& pipeline, vk::CommandBuffer commandBuffer,
                                   vk::DescriptorSet sceneSet, const glm::mat4& viewProj, const Frustum& frustum, Stats& stats);

    // World bounds of everything that can cast or receive, used to fit the
    // cascades' depth range along the light axis. Returns false when the scene
    // has nothing renderable in it.
    static bool ComputeSceneBounds(entt::registry& registry, MeshRegistry& meshes,
                                   glm::vec3& outMin, glm::vec3& outMax);

    // Resolves MeshComponent descriptions and material texture paths to GPU
    // resources, uploading any that are new. Runs outside command buffer
    // recording because it performs transfers.
    //
    // The levels of detail (HK3) are resolved here too. `rigs` is what a rigged unit's levels are compared with: a level of another rig is
    // refused, and so, with no library to compare in, is every skinned level of a skinned entity.
    static void SyncResources(entt::registry& registry, MeshRegistry& meshes, TextureRegistry& textures, AnimationLibrary* rigs = nullptr,
                              SurfaceShaders* surfaces = nullptr);

    // What a surface actually looks like once the entity has had its say.
    //
    // The file describes the model; an override re-materialises one named
    // surface of it. Returned by value rather than applied in place because the
    // file's material belongs to the MESH and is shared by every entity drawing
    // it - writing an entity's team colour into it would colour every other
    // entity's copy, which is the kind of bug that looks like a race.
    //
    // A free function for the same reason MaterialSystem::ApplyImportedMaterial
    // is one: the draw loop needs a Vulkan device to reach and this rule does
    // not, so it can be tested against numbers instead of against a picture.
    static MeshMaterial ResolveSurface(const MeshMaterial& fromFile,
                                       const SurfaceOverridesComponent* overrides);

private:
    // SyncResources' half for levels of detail (HK3): each level's file resolved to a mesh id once, and cached until it changes.
    static void ResolveLevels(entt::registry& registry, MeshRegistry& meshes, TextureRegistry& textures, AnimationLibrary* rigs,
                              bool decodeColour);
};

} // namespace Supersonic
