#pragma once

#include "renderer/VulkanPipeline.hpp"

namespace Supersonic {

// The pipelines a frame's scene passes may bind, as one view over the renderer's own (HK10, the start of what HK9 step 4
// extends with a shader id). It owns nothing and lasts for one call of RenderSystem::Render.
//
// `biased` picks the variant of a blended pipeline that draws with a depth bias toward the camera (a material's
// groundBias): a draw that does not ask for it is bound to exactly the pipeline it was bound to before the view existed.
class ScenePipelines {
public:
    ScenePipelines(VulkanPipeline& opaque, VulkanPipeline& mix, VulkanPipeline& add, VulkanPipeline& premultiplied)
        : m_opaque(opaque), m_mix(mix), m_add(add), m_premultiplied(premultiplied) {}

    // The opaque pass's.
    VulkanPipeline& Opaque() const { return m_opaque; }

    // The blended pass's, for a run of one equation.
    VulkanPipeline& Pipeline(BlendEquation equation, bool biased) const {
        (void)biased;  // no biased variants yet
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
};

} // namespace Supersonic
