export module vge:buffer;

import std;
import vulkan;
import :context;
import :allocator;

export namespace vge {

class Buffer {
public:
    Buffer() = default;

    Buffer(
        const Allocator& allocator,
        vk::DeviceSize size,
        vk::BufferUsageFlags usage,
        MemoryUsage memUsage,
        bool persistentlyMapped = false
    ) : m_allocator(&allocator)
      , m_size(size) {
        m_alloc = allocator.createBuffer(size, usage, memUsage, persistentlyMapped);
    }

    ~Buffer() {
        reset();
    }

    Buffer(const Buffer&) = delete;
    Buffer& operator=(const Buffer&) = delete;

    Buffer(Buffer&& other) noexcept
        : m_allocator(std::exchange(other.m_allocator, nullptr))
        , m_alloc(std::exchange(other.m_alloc, {}))
        , m_size(std::exchange(other.m_size, 0)) {}

    Buffer& operator=(Buffer&& other) noexcept {
        if (this != &other) {
            reset();
            m_allocator = std::exchange(other.m_allocator, nullptr);
            m_alloc = std::exchange(other.m_alloc, {});
            m_size = std::exchange(other.m_size, 0);
        }
        return *this;
    }

    void reset() noexcept {
        if (m_allocator && m_alloc.buffer) {
            m_allocator->destroyBuffer(m_alloc);
        }
        m_allocator = nullptr;
        m_size = 0;
    }

    void write(const void* data, std::size_t byteSize, std::size_t offset = 0) {
        if (offset + byteSize > m_size) {
            throw std::out_of_range("Buffer::write exceeds buffer size");
        }
        if (m_alloc.mappedPtr) {
            std::memcpy(static_cast<std::byte*>(m_alloc.mappedPtr) + offset, data, byteSize);
            m_allocator->flush(m_alloc.allocation, offset, byteSize);
        } else {
            void* ptr = m_allocator->map(m_alloc.allocation);
            std::memcpy(static_cast<std::byte*>(ptr) + offset, data, byteSize);
            m_allocator->flush(m_alloc.allocation, offset, byteSize);
            m_allocator->unmap(m_alloc.allocation);
        }
    }

    template <typename T>
    void write(const T& value, std::size_t offset = 0) {
        write(&value, sizeof(T), offset);
    }

    template <typename T>
    void writeSpan(std::span<const T> data, std::size_t offset = 0) {
        write(data.data(), data.size_bytes(), offset);
    }

    bool valid() const noexcept { return m_alloc.buffer != nullptr; }
    vk::Buffer handle() const noexcept { return vk::Buffer(m_alloc.buffer); }
    vk::DeviceSize size() const noexcept { return m_size; }
    void* mappedPtr() const noexcept { return m_alloc.mappedPtr; }

    vk::DescriptorBufferInfo descriptorInfo(vk::DeviceSize offset = 0, vk::DeviceSize range = vk::WholeSize) const noexcept {
        return vk::DescriptorBufferInfo{
            .buffer = handle(),
            .offset = offset,
            .range = range,
        };
    }

    static Buffer createStaging(const Allocator& allocator, const void* data, vk::DeviceSize size) {
        Buffer staging(
            allocator,
            size,
            vk::BufferUsageFlagBits::eTransferSrc,
            MemoryUsage::CpuToGpu,
            true
        );
        staging.write(data, static_cast<std::size_t>(size));
        return staging;
    }

    static Buffer createDeviceLocal(
        const Allocator& allocator,
        const void* data,
        vk::DeviceSize size,
        vk::BufferUsageFlags usage
    ) {
        Buffer staging = createStaging(allocator, data, size);
        Buffer gpuBuffer(
            allocator,
            size,
            usage | vk::BufferUsageFlagBits::eTransferDst,
            MemoryUsage::GpuOnly
        );
        allocator.context().immediateSubmit([&](const vk::raii::CommandBuffer& cmd) {
            vk::BufferCopy region{.srcOffset = 0, .dstOffset = 0, .size = size};
            cmd.copyBuffer(staging.handle(), gpuBuffer.handle(), region);
        });
        return gpuBuffer;
    }

    template <typename T>
    static Buffer createVertexBuffer(const Allocator& allocator, std::span<const T> vertices) {
        return createDeviceLocal(allocator, vertices.data(), vertices.size_bytes(), vk::BufferUsageFlagBits::eVertexBuffer);
    }

    template <typename T>
    static Buffer createIndexBuffer(const Allocator& allocator, std::span<const T> indices) {
        return createDeviceLocal(allocator, indices.data(), indices.size_bytes(), vk::BufferUsageFlagBits::eIndexBuffer);
    }

    static Buffer createUniformBuffer(const Allocator& allocator, vk::DeviceSize size) {
        return Buffer(
            allocator,
            size,
            vk::BufferUsageFlagBits::eUniformBuffer,
            MemoryUsage::CpuToGpu,
            true
        );
    }

    static Buffer createStorageBuffer(const Allocator& allocator, vk::DeviceSize size, bool hostVisible = true) {
        return Buffer(
            allocator,
            size,
            vk::BufferUsageFlagBits::eStorageBuffer,
            hostVisible ? MemoryUsage::CpuToGpu : MemoryUsage::GpuOnly,
            hostVisible
        );
    }

private:
    const Allocator* m_allocator = nullptr;
    VmaBufferAllocation m_alloc{};
    vk::DeviceSize m_size = 0;
};

} // namespace vge
