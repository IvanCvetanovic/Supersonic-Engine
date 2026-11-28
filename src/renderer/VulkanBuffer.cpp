#include "renderer/VulkanBuffer.hpp"
#include "core/Profiler.hpp"

#include <cstring>
#include <iostream>
#include <stdexcept>

namespace Supersonic {

VulkanBuffer::VulkanBuffer(
    VmaAllocator allocator,
    vk::DeviceSize size,
    vk::BufferUsageFlags usage,
    VmaMemoryUsage memoryUsage,
    VmaAllocationCreateFlags allocationFlags)
    : m_allocator(allocator), m_size(size) {

    if (m_allocator == VK_NULL_HANDLE) {
        throw std::runtime_error("Cannot create VulkanBuffer with null VmaAllocator!");
    }

    VkBufferCreateInfo bufferInfo{};
    bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bufferInfo.size = static_cast<VkDeviceSize>(m_size);
    bufferInfo.usage = static_cast<VkBufferUsageFlags>(usage);
    bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

    VmaAllocationCreateInfo allocInfo{};
    allocInfo.usage = memoryUsage;
    allocInfo.flags = allocationFlags;

    VkBuffer rawBuffer = VK_NULL_HANDLE;
    VkResult result = vmaCreateBuffer(
        m_allocator,
        &bufferInfo,
        &allocInfo,
        &rawBuffer,
        &m_allocation,
        &m_allocationInfo
    );

    if (result != VK_SUCCESS) {
        throw std::runtime_error("Failed to allocate buffer via VMA! VkResult: " + std::to_string(static_cast<int>(result)));
    }

    // Constructed, not assigned: on a 32-bit build a VkBuffer is a uint64_t,
    // and vulkan.hpp makes the conversion from it explicit there.
    m_buffer = vk::Buffer(rawBuffer);
}

VulkanBuffer::~VulkanBuffer() {
    if (m_buffer && m_allocation && m_allocator) {
        vmaDestroyBuffer(m_allocator, static_cast<VkBuffer>(m_buffer), m_allocation);
        m_buffer = nullptr;
        m_allocation = VK_NULL_HANDLE;
    }
}

void VulkanBuffer::Map(void** data) {
    VkResult result = vmaMapMemory(m_allocator, m_allocation, data);
    if (result != VK_SUCCESS) {
        throw std::runtime_error("Failed to map VMA memory!");
    }
}

void VulkanBuffer::Unmap() {
    vmaUnmapMemory(m_allocator, m_allocation);
}

void VulkanBuffer::UploadData(const void* data, vk::DeviceSize size) {
    // From the start of the buffer, which is what it always did: the range flushed is [0, size).
    UploadData(data, size, 0);
}

void VulkanBuffer::UploadData(const void* data, vk::DeviceSize size, vk::DeviceSize offset) {
    // Compared as offset > m_size and size > m_size - offset, which cannot wrap: offset + size could, for a size near the
    // top of the range, and a write that wrapped would land at the start of the mapping.
    if (offset > m_size || size > m_size - offset) {
        throw std::runtime_error("Attempted to upload data larger than VMA buffer size!");
    }

    if (m_allocationInfo.pMappedData != nullptr) {
        std::memcpy(static_cast<char*>(m_allocationInfo.pMappedData) + offset, data, static_cast<size_t>(size));
    } else {
        void* mappedPtr = nullptr;
        Map(&mappedPtr);
        std::memcpy(static_cast<char*>(mappedPtr) + offset, data, static_cast<size_t>(size));
        Unmap();
    }

    // Required for correctness on HOST_VISIBLE memory that is not
    // HOST_COHERENT. Desktop drivers usually hand out coherent memory for
    // CPU_TO_GPU, so this is a no-op there, but on a non-coherent fallback heap
    // the matrices written each frame would sit in a write-combine buffer the
    // GPU never sees - a frozen camera with no error anywhere.
    vmaFlushAllocation(m_allocator, m_allocation, offset, size);
}

void VulkanBuffer::CopyBuffer(
    VulkanDevice& device,
    vk::CommandPool commandPool,
    vk::Buffer srcBuffer,
    vk::Buffer dstBuffer,
    vk::DeviceSize size) {

    vk::CommandBufferAllocateInfo allocInfo{};
    allocInfo.level = vk::CommandBufferLevel::ePrimary;
    allocInfo.commandPool = commandPool;
    allocInfo.commandBufferCount = 1;

    vk::CommandBuffer commandBuffer = device.GetDevice().allocateCommandBuffers(allocInfo)[0];

    vk::CommandBufferBeginInfo beginInfo{};
    beginInfo.flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit;
    commandBuffer.begin(beginInfo);

    vk::BufferCopy copyRegion{};
    copyRegion.srcOffset = 0;
    copyRegion.dstOffset = 0;
    copyRegion.size = size;

    commandBuffer.copyBuffer(srcBuffer, dstBuffer, 1, &copyRegion);
    commandBuffer.end();

    vk::SubmitInfo submitInfo{};
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers = &commandBuffer;

    vk::Result submitRes = device.GetGraphicsQueue().submit(1, &submitInfo, nullptr);
    if (submitRes != vk::Result::eSuccess) {
        throw std::runtime_error("Failed to submit buffer copy command buffer!");
    }

    { Profiler::DrainScope drain; device.GetGraphicsQueue().waitIdle(); }
    device.GetDevice().freeCommandBuffers(commandPool, 1, &commandBuffer);
}

} // namespace Supersonic
