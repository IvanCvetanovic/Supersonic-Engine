#pragma once

#include <array>

#include <vulkan/vulkan.hpp>

namespace Supersonic {

// NAMES FOR A CAPTURE TOOL. RenderDoc, Nsight and AGI show a frame as a flat list of passes and draws unless the application
// brackets them with VK_EXT_debug_utils labels; with them, "Shadow cascade 2", "Scene", "Bloom and composite", "ImGui" are the
// tree a person opens. A label changes no pixel and no result; only a capture tool reads it. The validation layers are NOT what
// proves that the regions nest: they flag an end with no begin, and do not call a region left open an error (a region may span
// command buffers), so test_gpupass counts the begins and ends the renderer records and the depth each region begins at.
//
// OFF BY DEFAULT, and the reason is the phone: asking for an instance extension is the one thing here that reaches the shipped
// Android and iOS builds' instance creation, where an older loader or a driver may mishandle the label calls, and no planned run
// covers a phone. The instance asks for VK_EXT_debug_utils when the validation layers are on, when `--debug-labels` is passed,
// or when a game sets GameManifest::debugLabels (a capture or perf-diagnostic build), and only if the loader offers it
// (VulkanContext). The functions are extension functions, so they are looked up through vkGetInstanceProcAddr, never linked, and
// null-checked: a Scope over null functions does nothing.
class DebugLabels {
public:
    struct Functions {
        PFN_vkCmdBeginDebugUtilsLabelEXT begin{nullptr};
        PFN_vkCmdEndDebugUtilsLabelEXT end{nullptr};
        PFN_vkCmdInsertDebugUtilsLabelEXT insert{nullptr};
        PFN_vkSetDebugUtilsObjectNameEXT setObjectName{nullptr};

        // Whether a scope can be opened and closed: both ends are there.
        bool CanBracket() const { return begin != nullptr && end != nullptr; }
    };

    // The four functions, when the instance was created WITH the extension (`extensionEnabled`); all null otherwise, without
    // asking the loader at all (a loader may hand back a pointer for an extension the instance did not enable).
    static Functions Load(vk::Instance instance, bool extensionEnabled);

    // Opens a labelled region on a command buffer that is recording, closes it when it goes out of scope. Between passes or
    // inside one: the region may contain render passes, and a label begun outside a render pass must end outside it too.
    class Scope {
    public:
        Scope(const Functions& functions, vk::CommandBuffer commandBuffer, const char* name,
              std::array<float, 4> color = {0.0f, 0.0f, 0.0f, 0.0f});
        ~Scope();

        Scope(const Scope&) = delete;
        Scope& operator=(const Scope&) = delete;

        // Whether a region was begun, and so will be ended: false over null functions or a null command buffer.
        bool IsOpen() const { return m_open; }

    private:
        Functions m_functions;
        vk::CommandBuffer m_commandBuffer;
        bool m_open{false};
    };
};

} // namespace Supersonic
