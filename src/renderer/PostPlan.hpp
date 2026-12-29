#pragma once

// Which passes BloomPass records, in order, for a set of settings.
//
// A function of the settings alone, so a suite holds it without a device (tests/test_screenoverlay.cpp). BloomPass::Record walks what it returns over its table
// of stages and decides nothing else: a step that adds a pass says so here.

#include <array>
#include <cstddef>
#include <cstdint>

#include "renderer/BloomPass.hpp"

namespace Supersonic {

// One pass of the post chain. The value is the row of BloomPass's stage table.
enum class PostStage : uint8_t {
    Bright,              // what of the scene is above the threshold, at half resolution
    BlurAcross,          // blurred across, into the second half resolution image
    BlurDown,            // and down, back into the first
    CompositeWithBloom,  // the scene plus that bloom, exposure, tone map and encode, into the output image
    CompositeSceneOnly,  // the same composite with the scene bound where the bloom would be, for a chain that records none
    FinishingWithBloom,  // the finishing composite (bloom_composite_fx.frag) with the bloom
    FinishingSceneOnly,  // and without it
    Fxaa,                // anti-aliasing of whichever composite ran, into the output image (fxaa.frag); only on a single-sampled target
    Count
};

inline constexpr std::size_t kPostStageCount = static_cast<std::size_t>(PostStage::Count);

// The steps of one frame's chain, in the order they are recorded. Of a fixed size, so asking for a plan allocates nothing.
struct PostPlan {
    std::array<PostStage, kPostStageCount> steps{};
    std::size_t count{0};

    const PostStage* begin() const { return steps.data(); }
    const PostStage* end() const { return steps.data() + count; }
};

// Whether the frame's composite is the finishing one: only when the settings ask for something the plain composite cannot draw. A DisplayEncoded scene's
// numbers are display values already, so naming an operator or a transfer asks for nothing there; dithering asks for nothing under Rgb565, where it is
// never done. A strength that is zero, negative or not a number asks for nothing, and so does a grade that is the identity (a number in it that is not
// finite counts as the identity's). A grade that is not the identity, and a colour-vision filter, ask for it in every encoding, DisplayEncoded
// included.
inline bool NeedsFinishing(const BloomPass::Settings& settings) {
    if (BloomPass::AsStrength(settings.vignette) > 0.0f || BloomPass::AsStrength(settings.grain) > 0.0f ||
        BloomPass::AsStrength(settings.chromaticAberration) > 0.0f) {
        return true;
    }
    if (BloomPass::IsGraded(settings)) return true;
    if (settings.colourVision != ColourVision::None) return true;
    if (BloomPass::EffectsValue(settings).w > 0.0f) return true;
    if (settings.encoding == RenderSettings::SceneEncoding::LinearHdr && settings.toneMap != RenderSettings::ToneMap::Reinhard) return true;
    return settings.encoding != RenderSettings::SceneEncoding::DisplayEncoded && settings.transfer != RenderSettings::OutputTransfer::Gamma22;
}

// The composite alone for a DisplayEncoded scene, and for one that turned the bloom down to exactly nothing: the composite reads scene + bloom * intensity, so
// at zero the three passes that make the bloom would make a term that adds nothing (for every finite value bloom * 0 is a zero, and scene + 0 is scene).
// Otherwise the whole chain. The composite is never left out: it writes the image --screenshot reads and the screen overlay loads (with FXAA, the image
// FXAA reads, and FXAA writes that one). Which composite is NeedsFinishing's answer; whether FXAA follows it, RunsFxaa's (`singleSampled` is what the pass
// was built for).
inline PostPlan PlanFor(const BloomPass::Settings& settings, bool singleSampled = false) {
    const bool finishing = NeedsFinishing(settings);
    PostPlan plan;
    if (!BloomPass::RunsBloomChain(settings) || settings.intensity == 0.0f) {
        plan = PostPlan{{finishing ? PostStage::FinishingSceneOnly : PostStage::CompositeSceneOnly}, 1};
    } else {
        plan = PostPlan{{PostStage::Bright, PostStage::BlurAcross, PostStage::BlurDown,
                         finishing ? PostStage::FinishingWithBloom : PostStage::CompositeWithBloom}, 4};
    }
    if (BloomPass::RunsFxaa(settings, singleSampled)) plan.steps[plan.count++] = PostStage::Fxaa;
    return plan;
}

// The post chain's settings for a scene's look (RenderSettings, null for a scene that never said), the frame clock's real seconds and the player's
// colour-vision filter (AccessibilitySettings, which no scene holds, so it is set whether or not the scene has a look). The app and the suites' frame
// harness both push these, so a field added here cannot be forgotten by one of them.
inline BloomPass::Settings PostSettingsFor(const RenderSettings* rendering, double realSeconds, ColourVision colourVision) {
    BloomPass::Settings applied;
    applied.colourVision = colourVision;
    if (rendering == nullptr) return applied;
    applied.threshold = rendering->bloomThreshold;
    applied.softKnee = rendering->bloomSoftKnee;
    applied.intensity = rendering->bloomIntensity;
    applied.exposure = rendering->exposure;
    // The encoding decides whether the bloom runs at all (BloomPass::RunsBloomChain), so a DisplayEncoded scene gets no bloom whatever its
    // intensity says.
    applied.encoding = rendering->encoding;
    applied.quantize = rendering->quantize;
    applied.toneMap = rendering->toneMap;
    applied.transfer = rendering->transfer;
    applied.vignette = rendering->vignette;
    applied.vignetteSoftness = rendering->vignetteSoftness;
    applied.grain = rendering->grain;
    applied.chromaticAberration = rendering->chromaticAberration;
    applied.dither = rendering->dither;
    applied.fxaa = rendering->fxaa;
    applied.grade = rendering->grade;
    applied.grainSeed = BloomPass::GrainSeed(realSeconds);
    return applied;
}

} // namespace Supersonic
