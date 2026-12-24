#pragma once

#include "renderer/VulkanPipeline.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <utility>

namespace Supersonic {

// The options of the biased variant of the blended pipeline that composites with `equation`, from the options the unbiased
// blended pipelines are built with: the same, plus a depth bias toward the camera (MaterialComponent::groundBias, HK10).
VulkanPipelineOptions GroundBiasedOptions(const VulkanPipelineOptions& blended, BlendEquation equation);

// The three biased variants, each built the first time a draw asks for it and kept: a game that never sets groundBias
// builds none. Not destroyed before the renderer's other pipelines are (a variant is in a command buffer once drawn).
class BiasedPipelines {
public:
    using Make = std::function<std::unique_ptr<VulkanPipeline>(BlendEquation)>;
    explicit BiasedPipelines(Make make) : m_make(std::move(make)) {}

    VulkanPipeline& Get(BlendEquation equation) {
        std::unique_ptr<VulkanPipeline>& slot = m_built[static_cast<size_t>(equation)];
        if (!slot) slot = m_make(equation);
        return *slot;
    }

    uint32_t Built() const {
        uint32_t count = 0;
        for (const std::unique_ptr<VulkanPipeline>& slot : m_built) count += slot ? 1u : 0u;
        return count;
    }

private:
    Make m_make;
    std::array<std::unique_ptr<VulkanPipeline>, 3> m_built;
};

// The pipelines a frame's scene passes may bind, as one view over the renderer's own (HK10, the start of what HK9 step 4
// extends with a shader id). It owns nothing and lasts for one call of RenderSystem::Render.
//
// `biased` picks the variant of a blended pipeline that draws with a depth bias toward the camera (a material's
// groundBias): a draw that does not ask for it is bound to exactly the pipeline it was bound to before the view existed.
class ScenePipelines {
public:
    ScenePipelines(VulkanPipeline& opaque, VulkanPipeline& mix, VulkanPipeline& add, VulkanPipeline& premultiplied,
                   BiasedPipelines& biased)
        : m_opaque(opaque), m_mix(mix), m_add(add), m_premultiplied(premultiplied), m_biased(biased) {}

    // The opaque pass's.
    VulkanPipeline& Opaque() const { return m_opaque; }

    // The blended pass's, for a run of one equation.
    VulkanPipeline& Pipeline(BlendEquation equation, bool biased) const {
        if (biased) return m_biased.Get(equation);
        switch (equation) {
        case BlendEquation::Add: return m_add;
        case BlendEquation::Premultiplied: return m_premultiplied;
        case BlendEquation::Mix: break;
        }
        return m_mix;
    }

private:
    VulkanPipeline& m_opaque;
    VulkanPipeline& m_mix;
    VulkanPipeline& m_add;
    VulkanPipeline& m_premultiplied;
    BiasedPipelines& m_biased;
};

} // namespace Supersonic
