#pragma once

#include <span>
#include <vector>

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include "core/AnimationBudget.hpp"
#include "core/AnimationLibrary.hpp"
#include "core/Skeleton.hpp"

namespace Supersonic {

class Frustum;
struct AnimatorComponent;
struct SkinnedMeshComponent;

// Skeletal animation: clock, pose evaluation and palette packing.
//
// Deliberately free of Vulkan, which is why the palette gather lives here rather
// than in RenderSystem: RenderSystem calls vkCmd* and cannot be linked by a test
// target, and this is precisely the code - interpolation, joint composition,
// bounds - that most needs one.
// One joint's transform before it is composed into a matrix.
//
// Blending has to happen here rather than on the composed matrices: lerping two
// rotation matrices component by component does not produce a rotation, and a
// character mid-transition shears and collapses instead of turning.
struct JointPose {
    glm::vec3 translation{0.0f};
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    glm::vec3 scale{1.0f};
};

class AnimationSystem {
public:
    // Resolves each animated entity's rig from its mesh path, replacing
    // SkinnedMeshComponent. Resolved rather than serialised, so a Play/Stop or
    // an undo cannot lose the rig.
    static void SyncSkeletons(entt::registry& registry, AnimationLibrary& library);

    // Starts a cross-fade when the clip asked for differs from the one playing (and records it as playing): the one rule for the
    // frame path's Advance and the tick's (HP5).
    static void BeginTransition(AnimatorComponent& animator, const AnimationLibrary& library, uint32_t skeletonID);

    // The clip `name` of the skin's rig, as AnimationLibrary::FindClip answers it (the first of the name, the first clip for an empty name, null when the rig has
    // none), found once: the slot is kept on the skin and taken while the rig, its generation and the name there still match (HS14).
    static const AnimationClip* ResolveClip(const AnimationLibrary& library, SkinnedMeshComponent& skin, const std::string& name);

    // The time a unit of a budget with phase buckets is sampled at (core/AnimationBudget.hpp): the start of the bucket, of `buckets` in `duration`, that `time`'s
    // phase is in, plus `offset` buckets for a loop. A loop wraps; a clip played once is clamped, and its end is a bucket of its own. No buckets or no length: `time`.
    static float BucketedTime(float time, float duration, bool loop, uint32_t buckets, uint32_t offset);

    // Advances the clock only. Separate from EvaluatePoses because the editor
    // must be able to scrub a pose without gameplay running. An animator marked
    // `simulated` is the tick's (SimAnimationSystem) and is left alone here; the
    // events its ticks crossed are listed with this frame's (HP5).
    static void Advance(entt::registry& registry, const AnimationLibrary& library, float deltaTime);

    // Samples each animator's clip and composes the joint matrices. Also widens
    // RenderableComponent's bounds to the posed extent, since culling against
    // the bind pose makes a character reaching outside it vanish mid-animation.
    static void EvaluatePoses(entt::registry& registry, const AnimationLibrary& library);

    // Packs every skinned entity's matrices back to back and records where each
    // one starts. Returns the number of matrices written; entities that do not
    // fit get paletteBase = -1 and draw unskinned rather than reading past the
    // end of the buffer. `dropped`, when given, is set to the number of skins
    // left out for lack of ROOM (HK1): an empty or switched-off skin is not one.
    //
    // The cameras are used only when every active skin together does NOT fit: `priority`, the main camera's frustum, which draws
    // the layers of `priorityLayers`, and `others`, the frame's other cameras (overlays, HP2, and pictures something shows, HP3;
    // their `position` is not read). The skins whose posed bounds one of them meets, on a layer that camera draws, are served first
    // and the others fill what room is left, both in registry order, so that the ones left standing are the ones nobody sees. It is
    // priority and not exclusion, and by membership and never by distance, so a base moves only when a skin enters or leaves a
    // view (a moved base re-records the shadow passes holding it). When everything fits, the cameras change nothing. Over capacity,
    // a skin out of view whose shadow is in it may cast its bind-pose shadow.
    //
    // A unit drawn at an unskinned level of detail (LodStateComponent, HK3) is not a skin here: it gets -1, asks for nothing and
    // is not counted as left out. Its pose is still evaluated.
    static uint32_t GatherPalettes(entt::registry& registry,
                                   std::vector<glm::mat4>& outPalette,
                                   uint32_t capacity,
                                   uint32_t* dropped = nullptr,
                                   const Frustum* priority = nullptr,
                                   uint32_t priorityLayers = 0xFFFFFFFFu,
                                   std::span<const AnimationView::Also> others = {});

    // Samples one clip at a time into local joint transforms. Exposed for tests.
    static void SampleClip(const Skeleton& skeleton, const AnimationClip& clip, float time,
                           std::vector<glm::mat4>& outLocals);

    // Same, stopping at TRS so the result can be blended with another pose.
    static void SamplePose(const Skeleton& skeleton, const AnimationClip& clip, float time,
                           std::vector<JointPose>& outPose);

    // Cross-fades two poses. weight 0 is entirely `from`, 1 is entirely `to`.
    // Rotations take the shortest path; without that a transition between two
    // nearly identical orientations can spin the whole way round.
    static void BlendPoses(const std::vector<JointPose>& from,
                           const std::vector<JointPose>& to,
                           float weight,
                           std::vector<JointPose>& outPose);

    static void PoseToLocals(const std::vector<JointPose>& pose,
                             std::vector<glm::mat4>& outLocals);

    // One joint's local matrix: translate * rotate * scale. What PoseToLocals makes of every entry.
    static glm::mat4 LocalFromPose(const JointPose& pose);

    // THE DETERMINISTIC SAMPLER (HP5), for animators on the simulation tick. The key search, step and cubic spline are SamplePose's
    // and translations and scales come out bit for bit the same; a LINEAR rotation key is a normalised lerp (Nlerp below) where
    // SamplePose takes glm::slerp, whose acos and sin are the C library's and differ between platforms. So a rotation between two
    // keys is up to a fraction of a degree off the arc's constant speed (under a degree for keys 90 degrees apart) and exact at
    // every key. `needed`, when given (one entry per joint), limits the work to the marked joints; the others keep the rest pose.
    static void SamplePoseDet(const Skeleton& skeleton, const AnimationClip& clip, float time, std::vector<JointPose>& outPose,
                              const std::vector<uint8_t>* needed = nullptr);

    // BlendPoses without libm: the same lerp of translations and scales, Nlerp of rotations.
    static void BlendPosesDet(const std::vector<JointPose>& from, const std::vector<JointPose>& to, float weight,
                              std::vector<JointPose>& outPose);

    // a * (1 - t) + b * t, with b negated when the two are more than a right angle apart as four-vectors (the short way round,
    // q and -q being one orientation), then normalised. + - * / and sqrt only, so the same bits everywhere. `a` if the sum vanishes.
    static glm::quat Nlerp(const glm::quat& a, const glm::quat& b, float t);

    // Composes local transforms into model-space joint matrices, applying the
    // inverse bind. One forward pass, which is only correct because the skeleton
    // stores joints parent-before-child.
    static void ComposePose(const Skeleton& skeleton, const std::vector<glm::mat4>& locals,
                            std::vector<glm::mat4>& outMatrices);

    // Joint `joint`'s transform in the skinned entity's own (model) space at the pose `jointMatrices` was composed from: the
    // `globals[joint]` ComposePose builds before it applies the inverse bind, recovered from what it stores,
    // `jointMatrices[joint] * inverse(inverseBind)` (S18, sockets). Pure. The identity for a joint that is out of range or a
    // matrix list that is shorter than the skeleton; non-finite where the inverse bind is singular, which the caller checks.
    static glm::mat4 JointModelMatrix(const Skeleton& skeleton, const std::vector<glm::mat4>& jointMatrices, size_t joint);
};

} // namespace Supersonic
