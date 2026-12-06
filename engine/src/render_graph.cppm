export module vge:render_graph;

import std;
import vulkan;
import :image;

export namespace vge {

struct RGResourceHandle {
    std::uint32_t index = std::numeric_limits<std::uint32_t>::max();
    bool valid() const noexcept { return index != std::numeric_limits<std::uint32_t>::max(); }
    bool operator==(const RGResourceHandle&) const = default;
};

enum class RGUsage {
    Undefined,
    ColorAttachmentWrite,
    ColorAttachmentReadWrite,
    DepthAttachmentWrite,
    DepthReadOnly,
    SampledFragment,
    TransferSrc,
    TransferDst,
    Present,
};

struct RGStateInfo {
    vk::ImageLayout layout = vk::ImageLayout::eUndefined;
    vk::PipelineStageFlags2 stage = vk::PipelineStageFlagBits2::eTopOfPipe;
    vk::AccessFlags2 access{};
    bool isWrite = false;
};

inline RGStateInfo usageToState(RGUsage usage) noexcept {
    switch (usage) {
        case RGUsage::Undefined:
            return {vk::ImageLayout::eUndefined, vk::PipelineStageFlagBits2::eTopOfPipe, {}, false};
        case RGUsage::ColorAttachmentWrite:
            return {
                vk::ImageLayout::eColorAttachmentOptimal,
                vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                vk::AccessFlagBits2::eColorAttachmentWrite,
                true,
            };
        case RGUsage::ColorAttachmentReadWrite:
            return {
                vk::ImageLayout::eColorAttachmentOptimal,
                vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                vk::AccessFlagBits2::eColorAttachmentRead | vk::AccessFlagBits2::eColorAttachmentWrite,
                true,
            };
        case RGUsage::DepthAttachmentWrite:
            return {
                vk::ImageLayout::eDepthAttachmentOptimal,
                vk::PipelineStageFlagBits2::eEarlyFragmentTests | vk::PipelineStageFlagBits2::eLateFragmentTests,
                vk::AccessFlagBits2::eDepthStencilAttachmentRead | vk::AccessFlagBits2::eDepthStencilAttachmentWrite,
                true,
            };
        case RGUsage::DepthReadOnly:
            return {
                vk::ImageLayout::eDepthReadOnlyOptimal,
                vk::PipelineStageFlagBits2::eEarlyFragmentTests | vk::PipelineStageFlagBits2::eFragmentShader,
                vk::AccessFlagBits2::eDepthStencilAttachmentRead | vk::AccessFlagBits2::eShaderRead,
                false,
            };
        case RGUsage::SampledFragment:
            return {
                vk::ImageLayout::eShaderReadOnlyOptimal,
                vk::PipelineStageFlagBits2::eFragmentShader,
                vk::AccessFlagBits2::eShaderRead,
                false,
            };
        case RGUsage::TransferSrc:
            return {
                vk::ImageLayout::eTransferSrcOptimal,
                vk::PipelineStageFlagBits2::eTransfer,
                vk::AccessFlagBits2::eTransferRead,
                false,
            };
        case RGUsage::TransferDst:
            return {
                vk::ImageLayout::eTransferDstOptimal,
                vk::PipelineStageFlagBits2::eTransfer,
                vk::AccessFlagBits2::eTransferWrite,
                true,
            };
        case RGUsage::Present:
            return {
                vk::ImageLayout::ePresentSrcKHR,
                vk::PipelineStageFlagBits2::eBottomOfPipe,
                {},
                false,
            };
    }
    return {};
}

struct RGImageResource {
    std::string name;
    vk::Image image{};
    vk::ImageView view{};
    vk::Format format = vk::Format::eUndefined;
    vk::Extent2D extent{};
    vk::ImageAspectFlags aspect = vk::ImageAspectFlagBits::eColor;
    RGStateInfo currentState{};
};

struct RGPassAccess {
    RGResourceHandle resource{};
    RGUsage usage = RGUsage::Undefined;
};

class RGPassBuilder {
public:
    explicit RGPassBuilder(std::vector<RGPassAccess>& accesses)
        : m_accesses(accesses) {}

    RGPassBuilder& read(RGResourceHandle res, RGUsage usage = RGUsage::SampledFragment) {
        m_accesses.push_back({res, usage});
        return *this;
    }

    RGPassBuilder& write(RGResourceHandle res, RGUsage usage = RGUsage::ColorAttachmentWrite) {
        m_accesses.push_back({res, usage});
        return *this;
    }

private:
    std::vector<RGPassAccess>& m_accesses;
};

struct RGPassSummary {
    std::string name;
    std::uint32_t readCount = 0;
    std::uint32_t writeCount = 0;
    std::uint32_t barrierCount = 0;
};

class RenderGraph {
public:
    using ExecuteFn = std::function<void(const vk::raii::CommandBuffer&)>;

    void clear() {
        m_resources.clear();
        m_passes.clear();
        m_presentTargets.clear();
        m_summaries.clear();
        m_lastBarrierCount = 0;
    }

    RGResourceHandle importImage(
        std::string name,
        vk::Image image,
        vk::ImageView view,
        vk::Format format,
        vk::Extent2D extent,
        vk::ImageAspectFlags aspect = vk::ImageAspectFlagBits::eColor,
        RGUsage initialUsage = RGUsage::Undefined
    ) {
        const std::uint32_t idx = static_cast<std::uint32_t>(m_resources.size());
        m_resources.push_back(RGImageResource{
            .name = std::move(name),
            .image = image,
            .view = view,
            .format = format,
            .extent = extent,
            .aspect = aspect,
            .currentState = usageToState(initialUsage),
        });
        return {idx};
    }

    RGResourceHandle importImage(
        std::string name,
        const Image& image,
        RGUsage initialUsage = RGUsage::Undefined
    ) {
        return importImage(
            std::move(name),
            image.handle(),
            image.view(),
            image.format(),
            image.extent2D(),
            image.aspect(),
            initialUsage
        );
    }

    template <typename SetupFn>
    void addPass(std::string name, SetupFn&& setupFn, ExecuteFn executeFn) {
        PassNode node;
        node.name = std::move(name);
        node.execute = std::move(executeFn);
        RGPassBuilder builder(node.accesses);
        std::forward<SetupFn>(setupFn)(builder);
        m_passes.push_back(std::move(node));
    }

    void markForPresent(RGResourceHandle handle) {
        m_presentTargets.push_back(handle);
    }

    const RGImageResource& resource(RGResourceHandle h) const {
        return m_resources.at(h.index);
    }

    // Executes all passes in dependency order and emits batched Vulkan 1.3 Synchronization2 barriers
    void execute(const vk::raii::CommandBuffer& cmd) {
        m_summaries.clear();
        m_summaries.reserve(m_passes.size());
        m_lastBarrierCount = 0;

        for (auto& pass : m_passes) {
            std::vector<vk::ImageMemoryBarrier2> barriers;
            std::uint32_t reads = 0;
            std::uint32_t writes = 0;

            for (const auto& acc : pass.accesses) {
                auto& res = m_resources.at(acc.resource.index);
                const RGStateInfo nextState = usageToState(acc.usage);
                if (nextState.isWrite) ++writes;
                else ++reads;

                const bool layoutChanged = (res.currentState.layout != nextState.layout);
                const bool hazard = res.currentState.isWrite || nextState.isWrite;

                if (layoutChanged || hazard) {
                    barriers.push_back(vk::ImageMemoryBarrier2{
                        .srcStageMask = res.currentState.stage,
                        .srcAccessMask = res.currentState.access,
                        .dstStageMask = nextState.stage,
                        .dstAccessMask = nextState.access,
                        .oldLayout = res.currentState.layout,
                        .newLayout = nextState.layout,
                        .srcQueueFamilyIndex = vk::QueueFamilyIgnored,
                        .dstQueueFamilyIndex = vk::QueueFamilyIgnored,
                        .image = res.image,
                        .subresourceRange = vk::ImageSubresourceRange{
                            .aspectMask = res.aspect,
                            .baseMipLevel = 0,
                            .levelCount = 1,
                            .baseArrayLayer = 0,
                            .layerCount = 1,
                        },
                    });
                }
                res.currentState = nextState;
            }

            if (!barriers.empty()) {
                vk::DependencyInfo depInfo{
                    .imageMemoryBarrierCount = static_cast<std::uint32_t>(barriers.size()),
                    .pImageMemoryBarriers = barriers.data(),
                };
                cmd.pipelineBarrier2(depInfo);
                m_lastBarrierCount += static_cast<std::uint32_t>(barriers.size());
            }

            m_summaries.push_back(RGPassSummary{
                .name = pass.name,
                .readCount = reads,
                .writeCount = writes,
                .barrierCount = static_cast<std::uint32_t>(barriers.size()),
            });

            if (pass.execute) {
                pass.execute(cmd);
            }
        }

        // Transition present targets to PresentSrcKHR
        if (!m_presentTargets.empty()) {
            std::vector<vk::ImageMemoryBarrier2> presentBarriers;
            const RGStateInfo presentState = usageToState(RGUsage::Present);
            for (const auto h : m_presentTargets) {
                auto& res = m_resources.at(h.index);
                if (res.currentState.layout != vk::ImageLayout::ePresentSrcKHR) {
                    presentBarriers.push_back(vk::ImageMemoryBarrier2{
                        .srcStageMask = res.currentState.stage,
                        .srcAccessMask = res.currentState.access,
                        .dstStageMask = presentState.stage,
                        .dstAccessMask = presentState.access,
                        .oldLayout = res.currentState.layout,
                        .newLayout = vk::ImageLayout::ePresentSrcKHR,
                        .srcQueueFamilyIndex = vk::QueueFamilyIgnored,
                        .dstQueueFamilyIndex = vk::QueueFamilyIgnored,
                        .image = res.image,
                        .subresourceRange = vk::ImageSubresourceRange{
                            .aspectMask = res.aspect,
                            .baseMipLevel = 0,
                            .levelCount = 1,
                            .baseArrayLayer = 0,
                            .layerCount = 1,
                        },
                    });
                    res.currentState = presentState;
                }
            }
            if (!presentBarriers.empty()) {
                vk::DependencyInfo depInfo{
                    .imageMemoryBarrierCount = static_cast<std::uint32_t>(presentBarriers.size()),
                    .pImageMemoryBarriers = presentBarriers.data(),
                };
                cmd.pipelineBarrier2(depInfo);
                m_lastBarrierCount += static_cast<std::uint32_t>(presentBarriers.size());
            }
        }
    }

    const std::vector<RGPassSummary>& passSummaries() const noexcept { return m_summaries; }
    std::uint32_t lastBarrierCount() const noexcept { return m_lastBarrierCount; }

private:
    struct PassNode {
        std::string name;
        std::vector<RGPassAccess> accesses;
        ExecuteFn execute;
    };

    std::vector<RGImageResource> m_resources;
    std::vector<PassNode> m_passes;
    std::vector<RGResourceHandle> m_presentTargets;
    std::vector<RGPassSummary> m_summaries;
    std::uint32_t m_lastBarrierCount = 0;
};

} // namespace vge
