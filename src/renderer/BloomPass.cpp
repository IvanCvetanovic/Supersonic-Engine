#include "renderer/BloomPass.hpp"
#include "core/AssetIO.hpp"
#include "core/Log.hpp"
#include "renderer/PostPlan.hpp"

#include <array>
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace Supersonic {

namespace {

std::vector<char> readFile(const std::string& path) {
    const std::unique_ptr<std::istream> file = AssetIO::Open(path, std::ios::ate | std::ios::binary);
    if (!file) {
        throw std::runtime_error("BloomPass could not open shader: " + path);
    }
    // SPIR-V is a stream of 32-bit words, and a shader module is created from a
    // pointer to uint32_t: a file whose size is not a multiple of four (a truncated
    // copy, an LFS pointer, an HTML error page saved under the right name) was read
    // past its end by the driver. VulkanPipeline's own loader has the same two checks.
    const std::streamoff end = file->tellg();
    if (end <= 0 || end % 4 != 0) {
        throw std::runtime_error("BloomPass: " + path + " is not SPIR-V (" +
                                 std::to_string(static_cast<long long>(end)) + " bytes)");
    }
    const auto size = static_cast<size_t>(end);
    std::vector<char> buffer(size);
    file->seekg(0);
    file->read(buffer.data(), static_cast<std::streamsize>(size));
    if (!*file) {
        throw std::runtime_error("BloomPass: could not read " + path);
    }
    return buffer;
}

// A shader module that is destroyed when it goes out of scope, however that happens.
// buildPipeline made two and destroyed them on its last line, so a throw from the
// second createShaderModule - or from createGraphicsPipeline - leaked the first, or
// both.
struct ShaderModuleGuard {
    vk::Device device;
    vk::ShaderModule module{};

    explicit ShaderModuleGuard(vk::Device d) : device(d) {}
    ~ShaderModuleGuard() {
        if (module) device.destroyShaderModule(module);
    }
    ShaderModuleGuard(const ShaderModuleGuard&) = delete;
    ShaderModuleGuard& operator=(const ShaderModuleGuard&) = delete;
};

// A colour-only pass whose result is immediately sampled by the next one.
//
// `load` keeps what is already in the image instead of leaving it undefined:
// the screen overlay draws OVER the composite, so it starts from the composite's
// pixels and from the layout the composite left them in.
vk::RenderPass makeSamplablePass(vk::Device device, vk::Format format, bool load = false) {
    vk::AttachmentDescription color{};
    color.format = format;
    color.samples = vk::SampleCountFlagBits::e1;
    // Every pixel is overwritten, so there is nothing worth loading - except
    // for a pass that draws over what is there.
    color.loadOp = load ? vk::AttachmentLoadOp::eLoad : vk::AttachmentLoadOp::eDontCare;
    color.storeOp = vk::AttachmentStoreOp::eStore;
    color.stencilLoadOp = vk::AttachmentLoadOp::eDontCare;
    color.stencilStoreOp = vk::AttachmentStoreOp::eDontCare;
    color.initialLayout = load ? vk::ImageLayout::eShaderReadOnlyOptimal : vk::ImageLayout::eUndefined;
    color.finalLayout = vk::ImageLayout::eShaderReadOnlyOptimal;

    vk::AttachmentReference colorRef{};
    colorRef.attachment = 0;
    colorRef.layout = vk::ImageLayout::eColorAttachmentOptimal;

    vk::SubpassDescription subpass{};
    subpass.pipelineBindPoint = vk::PipelineBindPoint::eGraphics;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &colorRef;

    // Both directions are needed because these images ping-pong: an image
    // written by one pass is sampled by the next, and the one after that writes
    // it again while the previous read may still be in flight.
    std::array<vk::SubpassDependency, 2> dependencies{};

    // WRITE_AFTER_READ: do not start writing until the previous sample is done.
    dependencies[0].srcSubpass = VK_SUBPASS_EXTERNAL;
    dependencies[0].dstSubpass = 0;
    dependencies[0].srcStageMask = vk::PipelineStageFlagBits::eFragmentShader;
    dependencies[0].srcAccessMask = vk::AccessFlagBits::eShaderRead;
    dependencies[0].dstStageMask = vk::PipelineStageFlagBits::eColorAttachmentOutput;
    dependencies[0].dstAccessMask = vk::AccessFlagBits::eColorAttachmentWrite;

    // READ_AFTER_WRITE, for a pass that LOADS what is there (the screen overlay): the composite wrote the image it
    // draws over, and the load is a colour-attachment READ at the attachment-output stage, as the layout transition
    // into the attachment layout is. The composite's own dependency (below) makes its write visible to a
    // fragment-shader read and nothing else, and the one above names only a shader read as its source, so the load
    // read the composite's write with no dependency covering it: synchronization validation reports
    // SYNC-HAZARD-READ-AFTER-WRITE at vkCmdBeginRenderPass on every frame that draws an overlay quad (found by
    // test_gpupass, the first thing to run the overlay under it; a driver that orders the two by sharing a stage
    // and a cache would not show it, and one that does not is entitled to). Named here, for the one pass that needs
    // it, so that every other pass keeps the dependencies it has - which is also why the overlay has a framebuffer of
    // its own: dependencies are part of render pass compatibility.
    if (load) {
        dependencies[0].srcStageMask |= vk::PipelineStageFlagBits::eColorAttachmentOutput;
        dependencies[0].srcAccessMask |= vk::AccessFlagBits::eColorAttachmentWrite;
        dependencies[0].dstAccessMask |= vk::AccessFlagBits::eColorAttachmentRead;
    }

    // READ_AFTER_WRITE: make this pass's output visible to the next one's read.
    dependencies[1].srcSubpass = 0;
    dependencies[1].dstSubpass = VK_SUBPASS_EXTERNAL;
    dependencies[1].srcStageMask = vk::PipelineStageFlagBits::eColorAttachmentOutput;
    dependencies[1].srcAccessMask = vk::AccessFlagBits::eColorAttachmentWrite;
    dependencies[1].dstStageMask = vk::PipelineStageFlagBits::eFragmentShader;
    dependencies[1].dstAccessMask = vk::AccessFlagBits::eShaderRead;

    vk::RenderPassCreateInfo info{};
    info.attachmentCount = 1;
    info.pAttachments = &color;
    info.subpassCount = 1;
    info.pSubpasses = &subpass;
    info.dependencyCount = static_cast<uint32_t>(dependencies.size());
    info.pDependencies = dependencies.data();

    return device.createRenderPass(info);
}

vk::Sampler makeClampedSampler(vk::Device device) {
    vk::SamplerCreateInfo info{};
    info.magFilter = vk::Filter::eLinear;
    info.minFilter = vk::Filter::eLinear;
    // Clamped, not repeated: a blur reads past the edge, and wrapping would
    // smear the opposite side of the screen into it.
    info.addressModeU = vk::SamplerAddressMode::eClampToEdge;
    info.addressModeV = vk::SamplerAddressMode::eClampToEdge;
    info.addressModeW = vk::SamplerAddressMode::eClampToEdge;
    info.mipmapMode = vk::SamplerMipmapMode::eLinear;
    return device.createSampler(info);
}

} // namespace

BloomPass::BloomPass(VulkanDevice& device, uint32_t width, uint32_t height,
                     vk::ImageView sceneView, vk::Sampler sceneSampler,
                     vk::PipelineCache cache, bool singleSampled)
    : m_deviceRef(device),
      m_width(width == 0 ? 1 : width),
      m_height(height == 0 ? 1 : height),
      m_singleSampled(singleSampled) {

    m_halfWidth = m_width / 2 > 0 ? m_width / 2 : 1;
    m_halfHeight = m_height / 2 > 0 ? m_height / 2 : 1;

    m_pipelineCache = cache;

    // A shader that will not load throws from the last of these, and a constructor that throws never runs its destructor: what was made is taken down here, before
    // the unwinding reaches the device it was made on.
    try {
        createRenderPasses();
        createImages();
        createFramebuffers();
        describeStages(sceneView, sceneSampler);
        createDescriptors();
        createPipelines();
    } catch (...) {
        destroy();
        throw;
    }
}

BloomPass::~BloomPass() {
    destroy();
}

void BloomPass::destroy() {
    vk::Device device = m_deviceRef.GetDevice();

    for (vk::Pipeline pipeline : m_pipelines) device.destroyPipeline(pipeline);
    for (vk::PipelineLayout layout : m_pipelineLayouts) device.destroyPipelineLayout(layout);
    if (m_singleLayout) device.destroyDescriptorSetLayout(m_singleLayout);
    if (m_doubleLayout) device.destroyDescriptorSetLayout(m_doubleLayout);
    if (m_descriptorPool) device.destroyDescriptorPool(m_descriptorPool);

    for (vk::Framebuffer framebuffer :
         {m_brightFramebuffer, m_blurFramebuffer, m_outputFramebuffer, m_overlayFramebuffer, m_preFxaaFramebuffer}) {
        if (framebuffer) device.destroyFramebuffer(framebuffer);
    }

    m_brightImage.reset();
    m_blurImage.reset();
    m_outputImage.reset();
    m_preFxaaImage.reset();

    if (m_sampler) device.destroySampler(m_sampler);
    if (m_outputSampler) device.destroySampler(m_outputSampler);

    if (m_hdrPass) device.destroyRenderPass(m_hdrPass);
    if (m_outputPass) device.destroyRenderPass(m_outputPass);
    if (m_overlayPass) device.destroyRenderPass(m_overlayPass);
}

void BloomPass::createRenderPasses() {
    vk::Device device = m_deviceRef.GetDevice();
    m_hdrPass = makeSamplablePass(device, kHdrFormat);
    m_outputPass = makeSamplablePass(device, kOutputFormat);
    m_overlayPass = MakeOverlayRenderPass(device);
}

vk::RenderPass BloomPass::MakeOverlayRenderPass(vk::Device device) {
    return makeSamplablePass(device, kOutputFormat, true);
}

void BloomPass::createImages() {
    // eTransferSrc so the composited result can be read back for --screenshot.
    // Without it the image is display-only: the engine could render a frame and
    // had no way to show anyone what it rendered, which made every visual
    // change unverifiable except by a human looking at a window.
    constexpr auto kUsage = vk::ImageUsageFlagBits::eColorAttachment
                          | vk::ImageUsageFlagBits::eSampled
                          | vk::ImageUsageFlagBits::eTransferSrc;

    m_brightImage = std::make_unique<VulkanImage>(m_deviceRef, m_halfWidth, m_halfHeight,
                                                  kHdrFormat, kUsage, vk::ImageAspectFlagBits::eColor);
    m_blurImage = std::make_unique<VulkanImage>(m_deviceRef, m_halfWidth, m_halfHeight,
                                                kHdrFormat, kUsage, vk::ImageAspectFlagBits::eColor);
    m_outputImage = std::make_unique<VulkanImage>(m_deviceRef, m_width, m_height,
                                                  kOutputFormat, kUsage, vk::ImageAspectFlagBits::eColor);
    m_deviceRef.Name(m_brightImage->GetImage(), "Bloom bright");
    m_deviceRef.Name(m_blurImage->GetImage(), "Bloom blur");
    m_deviceRef.Name(m_outputImage->GetImage(), "Composite output");
    if (m_singleSampled) {
        m_preFxaaImage = std::make_unique<VulkanImage>(m_deviceRef, m_width, m_height,
                                                       kOutputFormat, kUsage, vk::ImageAspectFlagBits::eColor);
        m_deviceRef.Name(m_preFxaaImage->GetImage(), "Composite before FXAA");
    }

    m_sampler = makeClampedSampler(m_deviceRef.GetDevice());
    m_outputSampler = makeClampedSampler(m_deviceRef.GetDevice());
}

void BloomPass::createFramebuffers() {
    vk::Device device = m_deviceRef.GetDevice();

    const auto make = [&](vk::RenderPass pass, vk::ImageView view, uint32_t w, uint32_t h) {
        vk::FramebufferCreateInfo info{};
        info.renderPass = pass;
        info.attachmentCount = 1;
        info.pAttachments = &view;
        info.width = w;
        info.height = h;
        info.layers = 1;
        return device.createFramebuffer(info);
    };

    m_brightFramebuffer = make(m_hdrPass, m_brightImage->GetImageView(), m_halfWidth, m_halfHeight);
    m_blurFramebuffer = make(m_hdrPass, m_blurImage->GetImageView(), m_halfWidth, m_halfHeight);
    m_outputFramebuffer = make(m_outputPass, m_outputImage->GetImageView(), m_width, m_height);
    m_overlayFramebuffer = make(m_overlayPass, m_outputImage->GetImageView(), m_width, m_height);
    if (m_preFxaaImage) {
        m_preFxaaFramebuffer = make(m_outputPass, m_preFxaaImage->GetImageView(), m_width, m_height);
    }
}

// The table Record walks. One row a PostStage (renderer/PostPlan.hpp), at its value: the descriptor pool, the sets, the pipeline layouts and the pipelines are
// all made from it, so a pass that is added is a row here and a name in the plan.
void BloomPass::describeStages(vk::ImageView sceneView, vk::Sampler sceneSampler) {
    const auto sampled = [](vk::ImageView view, vk::Sampler sampler) {
        vk::DescriptorImageInfo image{};
        image.imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal;
        image.imageView = view;
        image.sampler = sampler;
        return image;
    };
    const vk::DescriptorImageInfo scene = sampled(sceneView, sceneSampler);
    const vk::DescriptorImageInfo bright = sampled(m_brightImage->GetImageView(), m_sampler);
    const vk::DescriptorImageInfo blur = sampled(m_blurImage->GetImageView(), m_sampler);

    const vk::Extent2D half{m_halfWidth, m_halfHeight};
    const vk::Extent2D full{m_width, m_height};
    constexpr uint32_t kPush = sizeof(glm::vec4);   // what bright, blur and the plain composite declare
    constexpr uint32_t kFinishingPush = sizeof(Params);

    m_stages.assign(kPostStageCount, Stage{});
    const auto row = [this](PostStage step) -> Stage& { return m_stages[static_cast<std::size_t>(step)]; };

    //  name, fragment shader, render pass, framebuffer, extent, samples, how many, push bytes
    row(PostStage::Bright) = Stage{"bright", "assets/shaders/bloom_bright.spv", m_hdrPass, m_brightFramebuffer, half,
                                   {scene}, 1, kPush};
    row(PostStage::BlurAcross) = Stage{"blur across", "assets/shaders/bloom_blur.spv", m_hdrPass, m_blurFramebuffer, half,
                                       {bright}, 1, kPush};
    // Back into the bright image, so the chain needs two half-resolution images rather than three.
    row(PostStage::BlurDown) = Stage{"blur down", "assets/shaders/bloom_blur.spv", m_hdrPass, m_brightFramebuffer, half,
                                     {blur}, 1, kPush};
    // The composite reads the bright image and not the blur image, because the second blur wrote back into it.
    row(PostStage::CompositeWithBloom) = Stage{"composite", "assets/shaders/bloom_composite.spv", m_outputPass,
                                               m_outputFramebuffer, full, {scene, bright}, 2, kPush};
    // A composite with no bloom still has a binding 1, and it must name an image that is samplable on every frame: the scene is, because the scene pass always
    // runs first. The bright image is only ever samplable because the bright pass left it so, and on the first frame after the target is built it has no
    // layout to sample in at all. The shader does not read binding 1 when the intensity it is pushed is zero.
    row(PostStage::CompositeSceneOnly) = Stage{"composite, no bloom", "assets/shaders/bloom_composite.spv", m_outputPass,
                                               m_outputFramebuffer, full, {scene, scene}, 2, kPush};
    // The finishing composite, bound as the plain one is, into the same image. A push block of its own, so it has a pipeline layout of its own and the
    // other rows' stays the four floats their shaders declare.
    row(PostStage::FinishingWithBloom) = Stage{"finishing composite", "assets/shaders/bloom_composite_fx.spv", m_outputPass,
                                               m_outputFramebuffer, full, {scene, bright}, 2, kFinishingPush};
    row(PostStage::FinishingSceneOnly) = Stage{"finishing composite, no bloom", "assets/shaders/bloom_composite_fx.spv", m_outputPass,
                                               m_outputFramebuffer, full, {scene, scene}, 2, kFinishingPush};
    // FXAA reads what the composite wrote and writes the output image. Only a single-sampled pass has the row; on any other it stays empty, and
    // nothing that walks the table makes anything of an empty row.
    if (m_preFxaaImage) {
        row(PostStage::Fxaa) = Stage{"fxaa", "assets/shaders/fxaa.spv", m_outputPass, m_outputFramebuffer, full,
                                     {sampled(m_preFxaaImage->GetImageView(), m_sampler)}, 1, kPush};
    }

    for (std::size_t i = 0; i < m_stages.size(); ++i) {
        const bool absent = static_cast<PostStage>(i) == PostStage::Fxaa && !m_preFxaaImage;
        if (!m_stages[i].name && !absent) {
            throw std::logic_error("BloomPass: the stage table has no row for stage " + std::to_string(i));
        }
    }
}

void BloomPass::createDescriptors() {
    vk::Device device = m_deviceRef.GetDevice();

    const auto makeLayout = [&](uint32_t count) {
        std::array<vk::DescriptorSetLayoutBinding, 2> bindings{};
        for (uint32_t i = 0; i < count; ++i) {
            bindings[i].binding = i;
            bindings[i].descriptorType = vk::DescriptorType::eCombinedImageSampler;
            bindings[i].descriptorCount = 1;
            bindings[i].stageFlags = vk::ShaderStageFlagBits::eFragment;
        }
        vk::DescriptorSetLayoutCreateInfo info{};
        info.bindingCount = count;
        info.pBindings = bindings.data();
        return device.createDescriptorSetLayout(info);
    };

    m_singleLayout = makeLayout(1);
    m_doubleLayout = makeLayout(2);

    // One set a row, and as many images as the rows sample between them.
    uint32_t images = 0;
    uint32_t rows = 0;
    for (const Stage& stage : m_stages) {
        images += stage.inputCount;
        rows += stage.name ? 1u : 0u;
    }

    vk::DescriptorPoolSize poolSize{};
    poolSize.type = vk::DescriptorType::eCombinedImageSampler;
    poolSize.descriptorCount = images;

    vk::DescriptorPoolCreateInfo poolInfo{};
    poolInfo.maxSets = rows;
    poolInfo.poolSizeCount = 1;
    poolInfo.pPoolSizes = &poolSize;
    m_descriptorPool = device.createDescriptorPool(poolInfo);

    for (Stage& stage : m_stages) {
        if (!stage.name) continue;
        const vk::DescriptorSetLayout layout = stage.inputCount == 1 ? m_singleLayout : m_doubleLayout;
        vk::DescriptorSetAllocateInfo info{};
        info.descriptorPool = m_descriptorPool;
        info.descriptorSetCount = 1;
        info.pSetLayouts = &layout;
        stage.set = device.allocateDescriptorSets(info).front();

        for (uint32_t binding = 0; binding < stage.inputCount; ++binding) {
            vk::WriteDescriptorSet w{};
            w.dstSet = stage.set;
            w.dstBinding = binding;
            w.descriptorType = vk::DescriptorType::eCombinedImageSampler;
            w.descriptorCount = 1;
            w.pImageInfo = &stage.inputs[binding];
            device.updateDescriptorSets(1, &w, 0, nullptr);
        }
    }
}

vk::Pipeline BloomPass::buildPipeline(const std::string& fragmentPath, vk::RenderPass pass,
                                      vk::PipelineLayout layout) const {
    vk::Device device = m_deviceRef.GetDevice();

    const auto makeModule = [&](const std::string& path) {
        const std::vector<char> code = readFile(path);
        vk::ShaderModuleCreateInfo info{};
        info.codeSize = code.size();
        info.pCode = reinterpret_cast<const uint32_t*>(code.data());
        return device.createShaderModule(info);
    };

    ShaderModuleGuard vertGuard(device);
    vertGuard.module = makeModule("assets/shaders/fullscreen_vert.spv");
    ShaderModuleGuard fragGuard(device);
    fragGuard.module = makeModule(fragmentPath);
    const vk::ShaderModule vertModule = vertGuard.module;
    const vk::ShaderModule fragModule = fragGuard.module;

    std::array<vk::PipelineShaderStageCreateInfo, 2> stages{};
    stages[0].stage = vk::ShaderStageFlagBits::eVertex;
    stages[0].module = vertModule;
    stages[0].pName = "main";
    stages[1].stage = vk::ShaderStageFlagBits::eFragment;
    stages[1].module = fragModule;
    stages[1].pName = "main";

    // No vertex input at all: the vertex shader builds its triangle from
    // gl_VertexIndex.
    vk::PipelineVertexInputStateCreateInfo vertexInput{};

    vk::PipelineInputAssemblyStateCreateInfo inputAssembly{};
    inputAssembly.topology = vk::PrimitiveTopology::eTriangleList;

    vk::PipelineViewportStateCreateInfo viewportState{};
    viewportState.viewportCount = 1;
    viewportState.scissorCount = 1;

    vk::PipelineRasterizationStateCreateInfo rasterizer{};
    rasterizer.polygonMode = vk::PolygonMode::eFill;
    rasterizer.cullMode = vk::CullModeFlagBits::eNone;
    rasterizer.frontFace = vk::FrontFace::eCounterClockwise;
    rasterizer.lineWidth = 1.0f;

    vk::PipelineMultisampleStateCreateInfo multisampling{};
    multisampling.rasterizationSamples = vk::SampleCountFlagBits::e1;

    vk::PipelineColorBlendAttachmentState blendAttachment{};
    blendAttachment.colorWriteMask =
        vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
        vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA;
    blendAttachment.blendEnable = VK_FALSE;

    vk::PipelineColorBlendStateCreateInfo colorBlending{};
    colorBlending.attachmentCount = 1;
    colorBlending.pAttachments = &blendAttachment;

    const std::array<vk::DynamicState, 2> dynamicStates = {
        vk::DynamicState::eViewport, vk::DynamicState::eScissor
    };
    vk::PipelineDynamicStateCreateInfo dynamicState{};
    dynamicState.dynamicStateCount = static_cast<uint32_t>(dynamicStates.size());
    dynamicState.pDynamicStates = dynamicStates.data();

    vk::GraphicsPipelineCreateInfo info{};
    info.stageCount = 2;
    info.pStages = stages.data();
    info.pVertexInputState = &vertexInput;
    info.pInputAssemblyState = &inputAssembly;
    info.pViewportState = &viewportState;
    info.pRasterizationState = &rasterizer;
    info.pMultisampleState = &multisampling;
    info.pColorBlendState = &colorBlending;
    info.pDynamicState = &dynamicState;
    info.layout = layout;
    info.renderPass = pass;
    info.subpass = 0;

    // Named before the driver is asked, as VulkanPipeline names its own: the line a log ends on if the
    // driver dies compiling it. The guards destroy both modules on the way out, including when this
    // throws.
    SUPERSONIC_LOG_INFO("BloomPass") << "Creating pipeline: " << fragmentPath << "..." << std::endl;
    const auto result = device.createGraphicsPipeline(m_pipelineCache, info);

    if (result.result != vk::Result::eSuccess) {
        throw std::runtime_error("BloomPass failed to create a pipeline for " + fragmentPath);
    }
    return result.value;
}

// A layout is made of what a row samples and how many bytes it is pushed; a pipeline of that, the row's shader and its render pass. A row that agrees with an
// earlier one takes its: the two blurs, the two composites.
void BloomPass::createPipelines() {
    vk::Device device = m_deviceRef.GetDevice();

    for (std::size_t i = 0; i < m_stages.size(); ++i) {
        Stage& stage = m_stages[i];
        if (!stage.name) continue;
        for (std::size_t j = 0; j < i; ++j) {
            const Stage& made = m_stages[j];
            if (made.inputCount != stage.inputCount || made.pushSize != stage.pushSize) continue;
            stage.layout = made.layout;
            if (made.renderPass == stage.renderPass && std::strcmp(made.shader, stage.shader) == 0) {
                stage.pipeline = made.pipeline;
            }
        }

        if (!stage.layout) {
            vk::PushConstantRange range{};
            range.stageFlags = vk::ShaderStageFlagBits::eFragment;
            range.offset = 0;
            range.size = stage.pushSize;

            const vk::DescriptorSetLayout set = stage.inputCount == 1 ? m_singleLayout : m_doubleLayout;
            vk::PipelineLayoutCreateInfo info{};
            info.setLayoutCount = 1;
            info.pSetLayouts = &set;
            info.pushConstantRangeCount = 1;
            info.pPushConstantRanges = &range;
            stage.layout = device.createPipelineLayout(info);
            m_pipelineLayouts.push_back(stage.layout);
        }
        if (!stage.pipeline) {
            stage.pipeline = buildPipeline(stage.shader, stage.renderPass, stage.layout);
            m_pipelines.push_back(stage.pipeline);
        }
    }
}

BloomPass::Params BloomPass::paramsFor(PostStage step) const {
    Params params{};
    switch (step) {
    case PostStage::Bright:
        params.value = glm::vec4(m_settings.threshold, m_settings.softKnee, 0.0f, 0.0f);
        break;
    case PostStage::BlurAcross:
        // One texel of the half-resolution images, across.
        params.value = glm::vec4(1.0f / static_cast<float>(m_halfWidth), 0.0f, 0.0f, 0.0f);
        break;
    case PostStage::BlurDown:
        params.value = glm::vec4(0.0f, 1.0f / static_cast<float>(m_halfHeight), 0.0f, 0.0f);
        break;
    case PostStage::CompositeWithBloom:
    case PostStage::CompositeSceneOnly:
        params.value = CompositeValue(m_settings);
        break;
    case PostStage::FinishingWithBloom:
    case PostStage::FinishingSceneOnly: {
        params.value = CompositeValue(m_settings);
        params.effects = EffectsValue(m_settings);
        params.finish = FinishValue(m_settings);
        const GradeValues grade = GradeValue(m_settings);
        params.lift = grade.lift;
        params.gamma = grade.gamma;
        params.gain = grade.gain;
        break;
    }
    case PostStage::Fxaa:
        // One texel of the picture, and whether to quantise it: the composite before it did not (Record).
        params.value = glm::vec4(1.0f / static_cast<float>(m_width), 1.0f / static_cast<float>(m_height),
                                 CompositeValue(m_settings).w, 0.0f);
        break;
    case PostStage::Count:
        break;   // not a pass: PlanFor names none
    }
    return params;
}

void BloomPass::recordStage(vk::CommandBuffer cmd, const Stage& stage, vk::Framebuffer framebuffer, const Params& params) const {
    // The stage's row is its PostStage.
    if (m_passObserver) m_passObserver(static_cast<PostStage>(&stage - m_stages.data()));

    vk::RenderPassBeginInfo begin{};
    begin.renderPass = stage.renderPass;
    begin.framebuffer = framebuffer;
    begin.renderArea.offset = vk::Offset2D{0, 0};
    begin.renderArea.extent = stage.extent;
    // loadOp is DontCare on every attachment here, so there is nothing to clear.
    begin.clearValueCount = 0;

    cmd.beginRenderPass(begin, vk::SubpassContents::eInline);

    const vk::Viewport viewport{0.0f, 0.0f, static_cast<float>(stage.extent.width), static_cast<float>(stage.extent.height),
                                0.0f, 1.0f};
    const vk::Rect2D scissor{{0, 0}, stage.extent};
    cmd.setViewport(0, 1, &viewport);
    cmd.setScissor(0, 1, &scissor);

    cmd.bindPipeline(vk::PipelineBindPoint::eGraphics, stage.pipeline);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, stage.layout, 0, 1, &stage.set, 0, nullptr);
    cmd.pushConstants(stage.layout, vk::ShaderStageFlagBits::eFragment, 0, stage.pushSize, &params);

    // Three vertices, no buffers: the fullscreen triangle.
    cmd.draw(3, 1, 0, 0);

    cmd.endRenderPass();
}

void BloomPass::RecordOverlay(vk::CommandBuffer cmd,
                              const std::function<void(vk::CommandBuffer)>& draw) const {
    vk::RenderPassBeginInfo begin{};
    begin.renderPass = m_overlayPass;
    // The overlay's own framebuffer, on the composite's image. It used to be the composite's framebuffer, on the
    // grounds that a framebuffer serves any render pass compatible with the one it was made for and a load op is
    // not part of compatibility; the dependencies are, and this pass names more of them than the composite's does
    // (makeSamplablePass).
    begin.framebuffer = m_overlayFramebuffer;
    begin.renderArea.offset = vk::Offset2D{0, 0};
    begin.renderArea.extent = vk::Extent2D{m_width, m_height};
    begin.clearValueCount = 0;

    cmd.beginRenderPass(begin, vk::SubpassContents::eInline);
    const vk::Viewport viewport{0.0f, 0.0f, static_cast<float>(m_width), static_cast<float>(m_height), 0.0f, 1.0f};
    const vk::Rect2D scissor{{0, 0}, {m_width, m_height}};
    cmd.setViewport(0, 1, &viewport);
    cmd.setScissor(0, 1, &scissor);
    draw(cmd);
    cmd.endRenderPass();
}

void BloomPass::Record(vk::CommandBuffer cmd) const {
    const bool fxaa = RunsFxaa(m_settings, m_singleSampled);
    if (m_settings.fxaa && !m_singleSampled) {
        static bool said = false;   // once a run: a resize makes a new pass, and the answer is the same
        if (!said) {
            said = true;
            SUPERSONIC_LOG_INFO("BloomPass") << "FXAA is ignored on a multisampled scene target." << std::endl;
        }
    }
    for (const PostStage step : PlanFor(m_settings, m_singleSampled)) {
        const Stage& stage = m_stages[static_cast<std::size_t>(step)];
        Params params = paramsFor(step);
        vk::Framebuffer framebuffer = stage.framebuffer;
        const bool composite = step == PostStage::CompositeWithBloom || step == PostStage::CompositeSceneOnly ||
                               step == PostStage::FinishingWithBloom || step == PostStage::FinishingSceneOnly;
        if (fxaa && composite) {
            // The composite writes the image FXAA reads, and leaves the quantise to FXAA, which is the last pass before the store.
            framebuffer = m_preFxaaFramebuffer;
            params.value.w = 0.0f;
        }
        recordStage(cmd, stage, framebuffer, params);
    }
}

} // namespace Supersonic
