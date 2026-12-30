#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <vector>

#include <vulkan/vulkan.hpp>
#include <glm/glm.hpp>

#include "core/Accessibility.hpp"
#include "core/RenderSettings.hpp"
#include "renderer/VulkanDevice.hpp"
#include "renderer/VulkanImage.hpp"

namespace Supersonic {

// One pass of the chain; defined in renderer/PostPlan.hpp, which says which of them a frame records.
enum class PostStage : uint8_t;

// Bloom, and the tone map that has to follow it.
//
// The chain is: threshold the scene into a half-resolution image, blur that
// separably twice, then add it back and tone map. Half resolution because a
// blur is a low-frequency effect - running it at full resolution costs four
// times the bandwidth to produce an image nobody can tell apart.
//
// This pass also owns the final tone map and sRGB encode. They used to live at
// the end of shader.frag, which was right while that shader produced the image
// on screen; with a floating-point scene target feeding this chain, tone mapping
// before the bright pass would flatten exactly the highlights it looks for.
//
// On a single-sampled target it can also anti-alias what it composited (FXAA,
// assets/shaders/fxaa.frag): the composite then writes an image of its own and
// FXAA writes the output image, which is the one everything else reads either way.
class BloomPass {
public:
    // sceneView/sceneSampler are the resolved scene image. They are sampled, so
    // they must already be in eShaderReadOnlyOptimal when Record runs.
    // `cache` is the renderer's persistent pipeline cache. Optional only so a
    // caller without one still compiles; passing it is what stops a viewport
    // drag recompiling three pipelines from source on every resize, while the
    // renderer's own cache - which exists, persists to disk and is validated
    // against the driver UUID - sat unused two frames away.
    // `singleSampled` says the scene target has one sample: only then is FXAA's image made and the key RenderSettings::fxaa obeyed.
    BloomPass(VulkanDevice& device, uint32_t width, uint32_t height,
              vk::ImageView sceneView, vk::Sampler sceneSampler,
              vk::PipelineCache cache = nullptr, bool singleSampled = false);
    ~BloomPass();

    BloomPass(const BloomPass&) = delete;
    BloomPass& operator=(const BloomPass&) = delete;

    // Records the chain into an already-recording command buffer, after the
    // scene render pass has ended: the passes PlanFor names for the settings
    // (renderer/PostPlan.hpp), in its order.
    void Record(vk::CommandBuffer commandBuffer) const;

    // For a suite: told each pass as it is recorded, in order. A chain that records a pass too many draws the same picture (the composite is sent no bloom),
    // so nothing but this can hold that Record records the plan and nothing else.
    void SetPassObserver(std::function<void(PostStage)> observer) { m_passObserver = std::move(observer); }

    // Opens a pass over the composited, encoded image - loaded, not cleared -
    // hands it to `draw`, and closes it. After Record, on the same command
    // buffer. This is where the screen overlay goes (core/ScreenOverlay.hpp):
    // past the bright pass, the tone map and the encode, so what it draws is
    // blended in display values and blooms nothing.
    void RecordOverlay(vk::CommandBuffer commandBuffer, const std::function<void(vk::CommandBuffer)>& draw) const;

    // A render pass compatible with RecordOverlay's, for building a pipeline
    // against before any target exists. The caller destroys it.
    static vk::RenderPass MakeOverlayRenderPass(vk::Device device);

    // The tone-mapped, sRGB-encoded result. This is what the editor shows.
    vk::ImageView GetOutputView() const { return m_outputImage->GetImageView(); }

    // The composited, tone-mapped, sRGB-encoded image - the one ImGui shows.
    // Exposed for --screenshot, which must capture what was actually displayed
    // rather than the linear HDR scene target behind it.
    vk::Image GetOutputImage() const { return m_outputImage->GetImage(); }
    vk::Sampler GetOutputSampler() const { return m_outputSampler; }

    // Scene colour is floating point so highlights can exceed 1.0; the output is
    // UNORM because it is already encoded and is blitted without conversion.
    static constexpr vk::Format kHdrFormat = vk::Format::eR16G16B16A16Sfloat;
    static constexpr vk::Format kOutputFormat = vk::Format::eR8G8B8A8Unorm;

    // The look, as values rather than as constants.
    //
    // These were compile-time constants with a comment calling that a choice -
    // "one look, chosen". It is a defensible position for an engine with one
    // scene and an indefensible one for an engine meant to host somebody's
    // game: a night level and a bright exterior do not share a bloom
    // threshold, and neither of them should require a rebuild.
    //
    // The shaders already took all four through push constants. Only the C++
    // side was fixed, so this changes what feeds them and nothing else.
    struct Settings {
        // Where a highlight starts to bloom. The scene is HDR at this point, so
        // 1.0 means "brighter than white".
        float threshold{1.0f};

        // How gradually it starts, so a surface drifting past the threshold
        // fades in instead of popping.
        float softKnee{0.5f};

        // How much of the blurred image is added back.
        float intensity{0.55f};

        // Applied in the composite, before the tone map.
        float exposure{1.0f};

        // What the scene target's numbers are (RenderSettings::SceneEncoding).
        // DisplayEncoded records no bright or blur pass and adds no bloom,
        // whatever `intensity` says.
        RenderSettings::SceneEncoding encoding{RenderSettings::SceneEncoding::LinearHdr};

        // Applied after the encoding, before the screen overlay.
        RenderSettings::OutputQuantize quantize{RenderSettings::OutputQuantize::None};

        // The finishing (card S21 B1; RenderSettings says what each is). At these
        // defaults the composite that always ran runs (NeedsFinishing,
        // renderer/PostPlan.hpp).
        RenderSettings::ToneMap toneMap{RenderSettings::ToneMap::Reinhard};
        RenderSettings::OutputTransfer transfer{RenderSettings::OutputTransfer::Gamma22};
        float vignette{0.0f};
        float vignetteSoftness{0.5f};
        float grain{0.0f};
        float chromaticAberration{0.0f};
        bool dither{false};

        // FXAA over the composited picture, on a single-sampled target (RunsFxaa).
        bool fxaa{false};

        // The parametric grade (HK6 stage A), identity at the defaults.
        RenderSettings::Grade grade{};

        // The colour-vision filter (HU10): the player's AccessibilitySettings::colourVision, not a scene setting. None filters nothing.
        ColourVision colourVision{ColourVision::None};

        // Which grain pattern, taken from the frame clock by whoever sets these (GrainSeed). The pass has no registry to read it from.
        std::uint32_t grainSeed{0};
    };

    // Whether the bright and blur passes are recorded. A scene of display
    // values has no radiance above white for them to find, and the three
    // passes are most of what this chain costs.
    static bool RunsBloomChain(const Settings& settings) {
        return settings.encoding != RenderSettings::SceneEncoding::DisplayEncoded;
    }

    // Whether FXAA follows the composite: asked for, and the target has one sample. With more, the key is ignored (FXAA would soften what the
    // multisampling resolved).
    static bool RunsFxaa(const Settings& settings, bool singleSampled) { return settings.fxaa && singleSampled; }

    // Whether the pass made the image the composite writes for FXAA to read: it does when it was built for one sample.
    bool HasFxaaImage() const { return m_preFxaaImage != nullptr; }

    // ---- What is pushed -----------------------------------------------------
    //
    // A scene file, a script or the inspector can put any float in these settings, and one that is not finite or is very large makes pixels that are
    // not numbers, so the numbers the functions below hand the shaders are held to bounds. This is at draw time only: the scene keeps what was
    // written. Inside the bounds a number is pushed as it is, and nothing a person would set is near one. The bounds are on what is pushed, not on
    // what the shaders make of it: a threshold below zero still lifts what the bright pass keeps, a very bright pixel past a half float included.
    //
    // An infinity is held to the bound rather than given the default where a save writes it as the largest float (core/FiniteNumbers), so that the
    // saved scene draws as the unsaved one. A NaN exposure or bloom number, and a finishing or grade number that is not finite, get their defaults
    // here and are saved as them (core/SceneSerializer).

    // The largest exposure and bloom intensity pushed. A half float's scene and bloom under both stay far inside a float, ACES's square included.
    static constexpr float kMaxExposure = 65536.0f;
    static constexpr float kMaxBloomIntensity = 65536.0f;
    // The bloom threshold's and knee's. No half float passes the highest threshold. Far below zero the bright pass's weight,
    // (brightness - threshold) / brightness, would lift a pixel past what its half-float target holds, as a knee far above the highest would.
    static constexpr float kMinBloomThreshold = -1024.0f;
    static constexpr float kMaxBloomThreshold = 131072.0f;
    static constexpr float kMaxBloomKnee = 4096.0f;
    // A knee this large or larger is an infinity as a save may write it: about the largest float, to six digits.
    static constexpr float kEndlessBloomKnee = std::numeric_limits<float>::max() / 2.0f;

    // `value` inside [lowest, highest], and `otherwise` for one that is not a number.
    static float Bounded(float value, float lowest, float highest, float otherwise) {
        return std::isnan(value) ? otherwise : std::clamp(value, lowest, highest);
    }

    // The composite's four numbers, as bloom_composite.frag reads them:
    // x intensity (0 when the chain is not recorded), y exposure, z the
    // encoding's enum value, w 1 to quantise. With the defaults this is
    // (intensity, exposure, 0, 0), the push constant the composite has always
    // been given. Static and device-free so a suite can hold it to the shader.
    //
    // The intensity is never below zero: a negative one would take light away until the scene's was negative, which has no 1/2.2 power.
    static glm::vec4 CompositeValue(const Settings& settings) {
        return glm::vec4(RunsBloomChain(settings) ? Bounded(settings.intensity, 0.0f, kMaxBloomIntensity, Settings{}.intensity) : 0.0f,
                         Bounded(settings.exposure, -kMaxExposure, kMaxExposure, Settings{}.exposure),
                         static_cast<float>(settings.encoding),
                         settings.quantize == RenderSettings::OutputQuantize::Rgb565 ? 1.0f : 0.0f);
    }

    // bloom_bright.frag's numbers: x the threshold, y the soft knee. A knee that is not a number, or is endless (kEndlessBloomKnee), is the
    // default: at the bound it would be a glow over the whole screen.
    static glm::vec2 BrightValue(const Settings& settings) {
        const float knee = settings.softKnee < kEndlessBloomKnee ? std::clamp(settings.softKnee, 0.0f, kMaxBloomKnee) : Settings{}.softKnee;
        return glm::vec2(Bounded(settings.threshold, kMinBloomThreshold, kMaxBloomThreshold, Settings{}.threshold), knee);
    }

    // The longest chromatic aberration pushed, in pixels at a corner: longer than any picture is wide.
    static constexpr float kMaxAberrationPixels = 65536.0f;
    // The widest vignette softness pushed, in distances from the middle to a corner. Far wider still and the shader's smoothstep would divide by a number
    // whose reciprocal a device may round to nothing.
    static constexpr float kMaxVignetteSoftness = 65536.0f;

    // bloom_composite_fx.frag's second and third numbers; its first is CompositeValue. x the operator's enum value, y the transfer's, z the aberration in
    // pixels, w 1 to dither - never with Rgb565, which the C++ side decides here so the shader need not.
    static glm::vec4 EffectsValue(const Settings& settings) {
        const bool dither = settings.dither && settings.quantize != RenderSettings::OutputQuantize::Rgb565;
        return glm::vec4(static_cast<float>(settings.toneMap), static_cast<float>(settings.transfer),
                         std::min(AsStrength(settings.chromaticAberration), kMaxAberrationPixels), dither ? 1.0f : 0.0f);
    }

    // x the vignette's strength, y its softness, z the grain's strength, w its seed: a whole number below 2^24, which a float holds exactly.
    static glm::vec4 FinishValue(const Settings& settings) {
        const float softness = std::isfinite(settings.vignetteSoftness) ? std::min(settings.vignetteSoftness, kMaxVignetteSoftness)
                                                                        : Settings{}.vignetteSoftness;
        return glm::vec4(AsStrength(settings.vignette), softness, AsStrength(settings.grain),
                         static_cast<float>(settings.grainSeed & 0xFFFFFFu));
    }

    // The largest lift, gain, saturation (either sign) and gamma pushed.
    static constexpr float kMaxGradeStrength = 65536.0f;

    // The gamma pushed for a channel of this lift and gain (both already bounded). The shader raises gain * (c + lift * (1 - c)) to 1/max(gamma,
    // 0.001), for a c in [0, 1] and a hair over. Where that can pass 1, a small gamma overflows the power to infinity, and the saturation's mix
    // of infinities is not a number. There the gamma is raised until the power is at most 2^96, which leaves the mix room. A channel that cannot
    // pass 1 keeps its gamma.
    static float GradeGamma(float gamma, float lift, float gain) {
        const double mostOfC = 1.0 + 1.0 / 65536.0;
        const double top = std::max(static_cast<double>(gain) * lift, gain * (mostOfC + lift * (1.0 - mostOfC)));
        if (top <= 1.0) return gamma;
        const float least = std::nextafter(static_cast<float>(std::log2(top) / 96.0), std::numeric_limits<float>::infinity());
        return std::max(gamma, 1e-3f) < least ? least : gamma;
    }

    // bloom_composite_fx.frag's fourth to sixth numbers: the grade's ten floats, lift.xyz and, in lift.w, the saturation; gamma.xyz; gain.xyz. In gamma.w
    // the colour-vision filter's mode (0 none, 1 to 3 as ColourVision counts them); gain.w is spare. A component that is not a finite number is taken as
    // the identity's, a finite one is held to kMaxGradeStrength, and a gamma may be raised (GradeGamma), so that no grade poisons a pixel.
    struct GradeValues {
        glm::vec4 lift{0.0f, 0.0f, 0.0f, 1.0f};
        glm::vec4 gamma{1.0f, 1.0f, 1.0f, 0.0f};
        glm::vec4 gain{1.0f, 1.0f, 1.0f, 0.0f};
    };
    static GradeValues GradeValue(const Settings& settings) {
        const RenderSettings::Grade& grade = settings.grade;
        const auto held = [](float value, float identity) {
            return std::isfinite(value) ? std::clamp(value, -kMaxGradeStrength, kMaxGradeStrength) : identity;
        };
        GradeValues values;
        for (int i = 0; i < 3; ++i) {
            const auto channel = static_cast<std::size_t>(i);
            values.lift[i] = held(grade.lift[channel], 0.0f);
            values.gain[i] = held(grade.gain[channel], 1.0f);
            const float gamma = std::isfinite(grade.gamma[channel]) ? std::min(grade.gamma[channel], kMaxGradeStrength) : 1.0f;
            values.gamma[i] = GradeGamma(gamma, values.lift[i], values.gain[i]);
        }
        values.lift.w = held(grade.saturation, 1.0f);
        const auto mode = static_cast<unsigned>(settings.colourVision);
        values.gamma.w = mode <= static_cast<unsigned>(ColourVision::Tritanopia) ? static_cast<float>(mode) : 0.0f;
        return values;
    }

    // Whether the grade changes anything: whether the pushed numbers differ from the identity's. The filter's mode is not part of it.
    static bool IsGraded(const Settings& settings) {
        const GradeValues grade = GradeValue(settings);
        const GradeValues identity{};
        return grade.lift != identity.lift || glm::vec3(grade.gamma) != glm::vec3(identity.gamma) || glm::vec3(grade.gain) != glm::vec3(identity.gain);
    }

    // A finishing strength as the shader takes it: zero for anything that is not a finite number above zero, so a hand-edited scene cannot brighten
    // the corners or poison a pixel (infinity times the nothing in the middle of a vignette, or of an aberration, is NaN).
    static float AsStrength(float value) { return value > 0.0f && std::isfinite(value) ? value : 0.0f; }

    // The grain's seed for a frame clock of `realSeconds` (SurfaceClock::real): a new one every sixtieth of a second, so a capture at a fixed step
    // draws the same grain every run. The clock wraps at 4096 s, far below where this would lose a whole number.
    static std::uint32_t GrainSeed(double realSeconds) {
        return realSeconds > 0.0 && std::isfinite(realSeconds) ? static_cast<std::uint32_t>(std::llround(realSeconds * 60.0)) : 0u;
    }

    // What a render texture is composited with. Its composited picture is what a HUD image or a screen-overlay quad shows, drawn after the view has
    // been composited, so nothing finishes it later: the exposure, the operator, the transfer, the grade, the player's colour-vision filter and the
    // dithering stay. The vignette, the grain and the aberration are effects of the screen and are left off, and so is FXAA: a surface wearing the
    // texture samples the scene image and is anti-aliased with the view around it, a HUD image or an overlay quad of it is not anti-aliased.
    static Settings ForRenderTexture(Settings settings) {
        settings.vignette = 0.0f;
        settings.grain = 0.0f;
        settings.chromaticAberration = 0.0f;
        settings.fxaa = false;
        return settings;
    }

    void SetSettings(const Settings& settings) { m_settings = settings; }
    const Settings& GetSettings() const { return m_settings; }
    Settings& MutableSettings() { return m_settings; }

private:
    Settings m_settings{};
    std::function<void(PostStage)> m_passObserver;

    // Within the guaranteed push constant range of 128 bytes. A stage is pushed the first pushSize bytes of it: the bright, blur, plain composite and FXAA
    // stages the first four floats, as their shaders declare, and the finishing composite all twenty-four (bloom_composite_fx.frag's Params).
    struct Params {
        glm::vec4 value{0.0f};
        glm::vec4 effects{0.0f};
        glm::vec4 finish{0.0f};
        glm::vec4 lift{0.0f, 0.0f, 0.0f, 1.0f};    // the grade (GradeValue): lift, saturation
        glm::vec4 gamma{1.0f, 1.0f, 1.0f, 0.0f};   // gamma, the colour-vision filter's mode
        glm::vec4 gain{1.0f, 1.0f, 1.0f, 0.0f};    // gain
    };
    static_assert(sizeof(Params) == 96, "six vec4, as bloom_composite_fx.frag declares them");
    static_assert(sizeof(Params) <= 128, "the push constant range Vulkan guarantees");

    // One row of the stage table, in PostStage's order: what the constructor
    // makes the stage's descriptor set and pipeline from, and what Record needs
    // to draw it. Rows that sample and are pushed alike share a pipeline
    // layout, and those of them that also run the same shader into the same
    // render pass share a pipeline: the two blurs, the two composites.
    struct Stage {
        const char* name{nullptr};
        const char* shader{nullptr};   // the fragment stage; fullscreen_vert is every row's vertex stage
        vk::RenderPass renderPass{nullptr};
        vk::Framebuffer framebuffer{nullptr};
        vk::Extent2D extent{};
        std::array<vk::DescriptorImageInfo, 2> inputs{};   // what it samples, in binding order
        uint32_t inputCount{0};
        uint32_t pushSize{0};
        vk::PipelineLayout layout{nullptr};
        vk::Pipeline pipeline{nullptr};
        vk::DescriptorSet set{nullptr};
    };

    void createRenderPasses();
    void createImages();
    void createFramebuffers();
    void describeStages(vk::ImageView sceneView, vk::Sampler sceneSampler);
    void createDescriptors();
    void createPipelines();
    void destroy(); // the destructor's work, and a constructor's that throws

    vk::Pipeline buildPipeline(const std::string& fragmentPath, vk::RenderPass pass,
                               vk::PipelineLayout layout) const;
    Params paramsFor(PostStage step) const;
    void recordStage(vk::CommandBuffer cmd, const Stage& stage, vk::Framebuffer framebuffer, const Params& params) const;

    VulkanDevice& m_deviceRef;
    uint32_t m_width{1};
    uint32_t m_height{1};
    uint32_t m_halfWidth{1};
    uint32_t m_halfHeight{1};
    bool m_singleSampled{false};

    vk::PipelineCache m_pipelineCache{nullptr};
    vk::RenderPass m_hdrPass{nullptr};     // half-res float targets
    vk::RenderPass m_outputPass{nullptr};  // full-res encoded target
    vk::RenderPass m_overlayPass{nullptr}; // the same target, loaded, for the screen overlay

    std::unique_ptr<VulkanImage> m_brightImage;
    std::unique_ptr<VulkanImage> m_blurImage;
    std::unique_ptr<VulkanImage> m_outputImage;
    std::unique_ptr<VulkanImage> m_preFxaaImage;   // what the composite writes when FXAA follows it; only on a single-sampled target

    vk::Framebuffer m_preFxaaFramebuffer{nullptr};
    vk::Framebuffer m_brightFramebuffer{nullptr};
    vk::Framebuffer m_blurFramebuffer{nullptr};
    vk::Framebuffer m_outputFramebuffer{nullptr};
    // The same image again, made for the overlay's own pass: its dependencies differ from the composite's (see
    // makeSamplablePass), so the composite's framebuffer is not compatible with it.
    vk::Framebuffer m_overlayFramebuffer{nullptr};

    vk::Sampler m_sampler{nullptr};        // for the intermediate images
    vk::Sampler m_outputSampler{nullptr};

    vk::DescriptorPool m_descriptorPool{nullptr};
    vk::DescriptorSetLayout m_singleLayout{nullptr};
    vk::DescriptorSetLayout m_doubleLayout{nullptr};

    // The stage table (describeStages), and the layouts and pipelines it made,
    // each once however many rows share it.
    std::vector<Stage> m_stages;
    std::vector<vk::PipelineLayout> m_pipelineLayouts;
    std::vector<vk::Pipeline> m_pipelines;
};

} // namespace Supersonic
