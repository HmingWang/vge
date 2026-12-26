export module vge:descriptor;

import std;
import vulkan;
import :context;
import :buffer;
import :image;

export namespace vge {

class DescriptorSetLayoutBuilder {
public:
    DescriptorSetLayoutBuilder& addBinding(
        std::uint32_t binding,
        vk::DescriptorType type,
        vk::ShaderStageFlags stages,
        std::uint32_t count = 1
    ) {
        m_bindings.push_back(vk::DescriptorSetLayoutBinding{
            .binding = binding,
            .descriptorType = type,
            .descriptorCount = count,
            .stageFlags = stages,
        });
        return *this;
    }

    vk::raii::DescriptorSetLayout build(const Context& ctx) const {
        vk::DescriptorSetLayoutCreateInfo info{
            .bindingCount = static_cast<std::uint32_t>(m_bindings.size()),
            .pBindings = m_bindings.data(),
        };
        return vk::raii::DescriptorSetLayout(ctx.device(), info);
    }

private:
    std::vector<vk::DescriptorSetLayoutBinding> m_bindings;
};

struct PoolSizeRatio {
    vk::DescriptorType type;
    float ratio = 1.0f;
};

class DescriptorAllocator {
public:
    DescriptorAllocator() = default;

    DescriptorAllocator(
        const Context& ctx,
        std::uint32_t maxSets,
        std::span<const PoolSizeRatio> ratios
    ) : m_ctx(&ctx) {
        std::vector<vk::DescriptorPoolSize> poolSizes;
        poolSizes.reserve(ratios.size());
        for (const auto& r : ratios) {
            poolSizes.push_back(vk::DescriptorPoolSize{
                .type = r.type,
                .descriptorCount = std::max(1u, static_cast<std::uint32_t>(r.ratio * static_cast<float>(maxSets))),
            });
        }

        vk::DescriptorPoolCreateInfo poolInfo{
            .flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet,
            .maxSets = maxSets,
            .poolSizeCount = static_cast<std::uint32_t>(poolSizes.size()),
            .pPoolSizes = poolSizes.data(),
        };
        m_pool = vk::raii::DescriptorPool(ctx.device(), poolInfo);
    }

    vk::raii::DescriptorSet allocate(vk::DescriptorSetLayout layout) const {
        vk::DescriptorSetAllocateInfo allocInfo{
            .descriptorPool = *m_pool,
            .descriptorSetCount = 1,
            .pSetLayouts = &layout,
        };
        auto sets = m_ctx->device().allocateDescriptorSets(allocInfo);
        return std::move(sets.front());
    }

    std::vector<vk::raii::DescriptorSet> allocateMany(vk::DescriptorSetLayout layout, std::uint32_t count) const {
        std::vector<vk::DescriptorSetLayout> layouts(count, layout);
        vk::DescriptorSetAllocateInfo allocInfo{
            .descriptorPool = *m_pool,
            .descriptorSetCount = count,
            .pSetLayouts = layouts.data(),
        };
        return m_ctx->device().allocateDescriptorSets(allocInfo);
    }

    void reset() {
        m_pool.reset();
    }

private:
    const Context* m_ctx = nullptr;
    vk::raii::DescriptorPool m_pool{nullptr};
};

class DescriptorWriter {
public:
    DescriptorWriter& writeBuffer(
        std::uint32_t binding,
        const Buffer& buffer,
        vk::DescriptorType type = vk::DescriptorType::eUniformBuffer,
        vk::DeviceSize offset = 0,
        vk::DeviceSize range = vk::WholeSize
    ) {
        const auto& info = m_bufferInfos.emplace_back(buffer.descriptorInfo(offset, range));
        m_writes.push_back(vk::WriteDescriptorSet{
            .dstBinding = binding,
            .descriptorCount = 1,
            .descriptorType = type,
            .pBufferInfo = &info,
        });
        return *this;
    }

    DescriptorWriter& writeImage(
        std::uint32_t binding,
        const Image& image,
        const Sampler& sampler,
        vk::ImageLayout layout = vk::ImageLayout::eShaderReadOnlyOptimal,
        vk::DescriptorType type = vk::DescriptorType::eCombinedImageSampler
    ) {
        const auto& info = m_imageInfos.emplace_back(vk::DescriptorImageInfo{
            .sampler = sampler.handle(),
            .imageView = image.view(),
            .imageLayout = layout,
        });
        m_writes.push_back(vk::WriteDescriptorSet{
            .dstBinding = binding,
            .descriptorCount = 1,
            .descriptorType = type,
            .pImageInfo = &info,
        });
        return *this;
    }

    DescriptorWriter& writeImage(
        std::uint32_t binding,
        vk::ImageView imageView,
        const Sampler& sampler,
        vk::ImageLayout layout = vk::ImageLayout::eShaderReadOnlyOptimal,
        vk::DescriptorType type = vk::DescriptorType::eCombinedImageSampler
    ) {
        const auto& info = m_imageInfos.emplace_back(vk::DescriptorImageInfo{
            .sampler = sampler.handle(),
            .imageView = imageView,
            .imageLayout = layout,
        });
        m_writes.push_back(vk::WriteDescriptorSet{
            .dstBinding = binding,
            .descriptorCount = 1,
            .descriptorType = type,
            .pImageInfo = &info,
        });
        return *this;
    }

    void update(const Context& ctx, vk::DescriptorSet set) {
        for (auto& w : m_writes) {
            w.dstSet = set;
        }
        ctx.device().updateDescriptorSets(m_writes, nullptr);
    }

    void clear() {
        m_bufferInfos.clear();
        m_imageInfos.clear();
        m_writes.clear();
    }

private:
    std::deque<vk::DescriptorBufferInfo> m_bufferInfos;
    std::deque<vk::DescriptorImageInfo> m_imageInfos;
    std::vector<vk::WriteDescriptorSet> m_writes;
};

} // namespace vge
