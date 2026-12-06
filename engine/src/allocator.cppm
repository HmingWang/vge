module;

#include <vk_mem_alloc.h>

export module vge:allocator;

import std;
import vulkan;
import :context;

export namespace vge {

enum class MemoryUsage {
    GpuOnly,    // Device-local memory (vertex/index buffers, textures, attachments)
    CpuToGpu,   // Host-visible sequential write (staging, uniform buffers)
    GpuToCpu,   // Host-visible random readback
    Auto,       // Let VMA choose optimal heap
};

struct AllocatorStats {
    std::uint32_t blockCount = 0;
    std::uint32_t allocationCount = 0;
    std::uint64_t usedBytes = 0;
    std::uint64_t allocatedBytes = 0;
};

struct VmaBufferAllocation {
    VkBuffer buffer = VK_NULL_HANDLE;
    VmaAllocation allocation = nullptr;
    void* mappedPtr = nullptr;
};

struct VmaImageAllocation {
    VkImage image = VK_NULL_HANDLE;
    VmaAllocation allocation = nullptr;
};

class Allocator {
public:
    explicit Allocator(const Context& ctx)
        : m_ctx(&ctx) {
        VmaAllocatorCreateInfo createInfo{};
        createInfo.vulkanApiVersion = VK_API_VERSION_1_3;
        createInfo.physicalDevice = static_cast<VkPhysicalDevice>(*ctx.physicalDevice());
        createInfo.device = static_cast<VkDevice>(*ctx.device());
        createInfo.instance = static_cast<VkInstance>(*ctx.instance());

        const VkResult res = vmaCreateAllocator(&createInfo, &m_allocator);
        if (res != VK_SUCCESS) {
            throw std::runtime_error("Failed to create VMA allocator");
        }
    }

    ~Allocator() {
        if (m_allocator) {
            vmaDestroyAllocator(m_allocator);
            m_allocator = nullptr;
        }
    }

    Allocator(const Allocator&) = delete;
    Allocator& operator=(const Allocator&) = delete;
    Allocator(Allocator&&) = delete;
    Allocator& operator=(Allocator&&) = delete;

    const Context& context() const noexcept { return *m_ctx; }
    VmaAllocator handle() const noexcept { return m_allocator; }

    VmaBufferAllocation createBuffer(
        vk::DeviceSize size,
        vk::BufferUsageFlags usage,
        MemoryUsage memUsage,
        bool persistentlyMapped = false
    ) const {
        VkBufferCreateInfo bufferInfo{};
        bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bufferInfo.size = static_cast<VkDeviceSize>(size);
        bufferInfo.usage = static_cast<VkBufferUsageFlags>(usage);
        bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

        VmaAllocationCreateInfo allocInfo{};
        switch (memUsage) {
            case MemoryUsage::GpuOnly:
                allocInfo.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
                break;
            case MemoryUsage::CpuToGpu:
                allocInfo.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST;
                allocInfo.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT;
                break;
            case MemoryUsage::GpuToCpu:
                allocInfo.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST;
                allocInfo.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT;
                break;
            case MemoryUsage::Auto:
                allocInfo.usage = VMA_MEMORY_USAGE_AUTO;
                break;
        }
        if (persistentlyMapped) {
            allocInfo.flags |= VMA_ALLOCATION_CREATE_MAPPED_BIT;
        }

        VmaBufferAllocation out{};
        VmaAllocationInfo resultInfo{};
        const VkResult res = vmaCreateBuffer(
            m_allocator,
            &bufferInfo,
            &allocInfo,
            &out.buffer,
            &out.allocation,
            &resultInfo
        );
        if (res != VK_SUCCESS) {
            throw std::runtime_error("VMA failed to allocate GPU buffer");
        }
        out.mappedPtr = persistentlyMapped ? resultInfo.pMappedData : nullptr;
        return out;
    }

    void destroyBuffer(VmaBufferAllocation& alloc) const noexcept {
        if (m_allocator && alloc.buffer != VK_NULL_HANDLE) {
            vmaDestroyBuffer(m_allocator, alloc.buffer, alloc.allocation);
            alloc.buffer = VK_NULL_HANDLE;
            alloc.allocation = nullptr;
            alloc.mappedPtr = nullptr;
        }
    }

    VmaImageAllocation createImage(
        const vk::ImageCreateInfo& createInfo,
        MemoryUsage memUsage = MemoryUsage::GpuOnly
    ) const {
        const VkImageCreateInfo rawInfo = static_cast<VkImageCreateInfo>(createInfo);

        VmaAllocationCreateInfo allocInfo{};
        allocInfo.usage = (memUsage == MemoryUsage::GpuOnly)
            ? VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE
            : VMA_MEMORY_USAGE_AUTO;

        VmaImageAllocation out{};
        const VkResult res = vmaCreateImage(
            m_allocator,
            &rawInfo,
            &allocInfo,
            &out.image,
            &out.allocation,
            nullptr
        );
        if (res != VK_SUCCESS) {
            throw std::runtime_error("VMA failed to allocate GPU image");
        }
        return out;
    }

    void destroyImage(VmaImageAllocation& alloc) const noexcept {
        if (m_allocator && alloc.image != VK_NULL_HANDLE) {
            vmaDestroyImage(m_allocator, alloc.image, alloc.allocation);
            alloc.image = VK_NULL_HANDLE;
            alloc.allocation = nullptr;
        }
    }

    void* map(VmaAllocation allocation) const {
        void* ptr = nullptr;
        if (vmaMapMemory(m_allocator, allocation, &ptr) != VK_SUCCESS) {
            throw std::runtime_error("VMA failed to map memory");
        }
        return ptr;
    }

    void unmap(VmaAllocation allocation) const noexcept {
        vmaUnmapMemory(m_allocator, allocation);
    }

    void flush(VmaAllocation allocation, vk::DeviceSize offset = 0, vk::DeviceSize size = vk::WholeSize) const noexcept {
        vmaFlushAllocation(m_allocator, allocation, offset, size);
    }

    AllocatorStats stats() const noexcept {
        VmaTotalStatistics total{};
        vmaCalculateStatistics(m_allocator, &total);
        return AllocatorStats{
            .blockCount = total.total.statistics.blockCount,
            .allocationCount = total.total.statistics.allocationCount,
            .usedBytes = total.total.statistics.allocationBytes,
            .allocatedBytes = total.total.statistics.blockBytes,
        };
    }

private:
    const Context* m_ctx = nullptr;
    VmaAllocator m_allocator = nullptr;
};

} // namespace vge
