#include "renderer/DebugLabels.hpp"

namespace Supersonic {

DebugLabels::Functions DebugLabels::Load(vk::Instance instance, bool extensionEnabled) {
    Functions functions;
    if (!extensionEnabled || !instance) return functions;

    const auto find = [&](const char* name) {
        return vkGetInstanceProcAddr(static_cast<VkInstance>(instance), name);
    };
    functions.begin = reinterpret_cast<PFN_vkCmdBeginDebugUtilsLabelEXT>(find("vkCmdBeginDebugUtilsLabelEXT"));
    functions.end = reinterpret_cast<PFN_vkCmdEndDebugUtilsLabelEXT>(find("vkCmdEndDebugUtilsLabelEXT"));
    functions.insert = reinterpret_cast<PFN_vkCmdInsertDebugUtilsLabelEXT>(find("vkCmdInsertDebugUtilsLabelEXT"));
    functions.setObjectName = reinterpret_cast<PFN_vkSetDebugUtilsObjectNameEXT>(find("vkSetDebugUtilsObjectNameEXT"));

    // One missing end of a pair is worse than none: a begin that is never closed is a leaked region in a capture, and an end
    // with no begin is a validation error. So an instance that gave only one of them gets neither.
    if (!functions.CanBracket()) {
        functions.begin = nullptr;
        functions.end = nullptr;
    }
    return functions;
}

DebugLabels::Scope::Scope(const Functions& functions, vk::CommandBuffer commandBuffer, const char* name,
                          std::array<float, 4> color)
    : m_functions(functions), m_commandBuffer(commandBuffer) {
    if (!m_functions.CanBracket() || !m_commandBuffer) return;
    VkDebugUtilsLabelEXT label{};
    label.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_LABEL_EXT;
    label.pLabelName = name;
    for (std::size_t i = 0; i < 4; ++i) label.color[i] = color[i];
    m_functions.begin(static_cast<VkCommandBuffer>(m_commandBuffer), &label);
    m_open = true;
}

DebugLabels::Scope::~Scope() {
    if (m_open) m_functions.end(static_cast<VkCommandBuffer>(m_commandBuffer));
}

} // namespace Supersonic
