export module vge:image;

import std;
import vulkan;
import :context;
import :allocator;
import :buffer;

export namespace vge {

// Vulkan 1.3 Synchronization2 image layout transition helper
inline void transitionImageLayout(
    const vk::raii::CommandBuffer& cmd,
    vk::Image image,
    vk::ImageLayout oldLayout,
    vk::ImageLayout newLayout,
    vk::ImageAspectFlags aspectMask = vk::ImageAspectFlagBits::eColor,
    std::uint32_t mipLevels = 1,
    std::uint32_t layerCount = 1
) {
    if (oldLayout == newLayout) return;

    vk::PipelineStageFlags2 srcStage = vk::PipelineStageFlagBits2::eAllCommands;
    vk::AccessFlags2 srcAccess{};
    vk::PipelineStageFlags2 dstStage = vk::PipelineStageFlagBits2::eAllCommands;
    vk::AccessFlags2 dstAccess{};

    if (oldLayout == vk::ImageLayout::eUndefined) {
        srcStage = vk::PipelineStageFlagBits2::eTopOfPipe;
        srcAccess = {};
    } else if (oldLayout == vk::ImageLayout::eTransferDstOptimal) {
        srcStage = vk::PipelineStageFlagBits2::eTransfer;
        srcAccess = vk::AccessFlagBits2::eTransferWrite;
    } else if (oldLayout == vk::ImageLayout::eColorAttachmentOptimal) {
        srcStage = vk::PipelineStageFlagBits2::eColorAttachmentOutput;
        srcAccess = vk::AccessFlagBits2::eColorAttachmentWrite;
    } else if (oldLayout == vk::ImageLayout::eDepthAttachmentOptimal ||
               oldLayout == vk::ImageLayout::eDepthStencilAttachmentOptimal) {
        srcStage = vk::PipelineStageFlagBits2::eEarlyFragmentTests | vk::PipelineStageFlagBits2::eLateFragmentTests;
        srcAccess = vk::AccessFlagBits2::eDepthStencilAttachmentWrite;
    } else if (oldLayout == vk::ImageLayout::eShaderReadOnlyOptimal) {
        srcStage = vk::PipelineStageFlagBits2::eFragmentShader;
        srcAccess = vk::AccessFlagBits2::eShaderRead;
    } else if (oldLayout == vk::ImageLayout::ePresentSrcKHR) {
        srcStage = vk::PipelineStageFlagBits2::eColorAttachmentOutput;
        srcAccess = {};
    }

    if (newLayout == vk::ImageLayout::eTransferDstOptimal) {
        dstStage = vk::PipelineStageFlagBits2::eTransfer;
        dstAccess = vk::AccessFlagBits2::eTransferWrite;
    } else if (newLayout == vk::ImageLayout::eShaderReadOnlyOptimal) {
        dstStage = vk::PipelineStageFlagBits2::eFragmentShader;
        dstAccess = vk::AccessFlagBits2::eShaderRead;
    } else if (newLayout == vk::ImageLayout::eColorAttachmentOptimal) {
        dstStage = vk::PipelineStageFlagBits2::eColorAttachmentOutput;
        dstAccess = vk::AccessFlagBits2::eColorAttachmentRead | vk::AccessFlagBits2::eColorAttachmentWrite;
    } else if (newLayout == vk::ImageLayout::eDepthAttachmentOptimal ||
               newLayout == vk::ImageLayout::eDepthStencilAttachmentOptimal) {
        dstStage = vk::PipelineStageFlagBits2::eEarlyFragmentTests | vk::PipelineStageFlagBits2::eLateFragmentTests;
        dstAccess = vk::AccessFlagBits2::eDepthStencilAttachmentRead | vk::AccessFlagBits2::eDepthStencilAttachmentWrite;
    } else if (newLayout == vk::ImageLayout::ePresentSrcKHR) {
        dstStage = vk::PipelineStageFlagBits2::eBottomOfPipe;
        dstAccess = {};
    }

    vk::ImageMemoryBarrier2 barrier{
        .srcStageMask = srcStage,
        .srcAccessMask = srcAccess,
        .dstStageMask = dstStage,
        .dstAccessMask = dstAccess,
        .oldLayout = oldLayout,
        .newLayout = newLayout,
        .srcQueueFamilyIndex = vk::QueueFamilyIgnored,
        .dstQueueFamilyIndex = vk::QueueFamilyIgnored,
        .image = image,
        .subresourceRange = vk::ImageSubresourceRange{
            .aspectMask = aspectMask,
            .baseMipLevel = 0,
            .levelCount = mipLevels,
            .baseArrayLayer = 0,
            .layerCount = layerCount,
        },
    };

    vk::DependencyInfo depInfo{
        .imageMemoryBarrierCount = 1,
        .pImageMemoryBarriers = &barrier,
    };
    cmd.pipelineBarrier2(depInfo);
}

struct ImageConfig {
    vk::Extent3D extent{1, 1, 1};
    vk::Format format = vk::Format::eR8G8B8A8Srgb;
    vk::ImageUsageFlags usage = vk::ImageUsageFlagBits::eSampled;
    vk::ImageAspectFlags aspect = vk::ImageAspectFlagBits::eColor;
    vk::SampleCountFlagBits samples = vk::SampleCountFlagBits::e1;
    std::uint32_t mipLevels = 1;
};

class Image {
public:
    Image() = default;

    Image(const Allocator& allocator, const ImageConfig& config)
        : m_allocator(&allocator)
        , m_format(config.format)
        , m_extent(config.extent)
        , m_aspect(config.aspect)
        , m_mipLevels(config.mipLevels) {
        vk::ImageCreateInfo imageInfo{
            .imageType = vk::ImageType::e2D,
            .format = config.format,
            .extent = config.extent,
            .mipLevels = config.mipLevels,
            .arrayLayers = 1,
            .samples = config.samples,
            .tiling = vk::ImageTiling::eOptimal,
            .usage = config.usage,
            .sharingMode = vk::SharingMode::eExclusive,
            .initialLayout = vk::ImageLayout::eUndefined,
        };
        m_alloc = allocator.createImage(imageInfo, MemoryUsage::GpuOnly);

        vk::ImageViewCreateInfo viewInfo{
            .image = handle(),
            .viewType = vk::ImageViewType::e2D,
            .format = config.format,
            .subresourceRange = vk::ImageSubresourceRange{
                .aspectMask = config.aspect,
                .baseMipLevel = 0,
                .levelCount = config.mipLevels,
                .baseArrayLayer = 0,
                .layerCount = 1,
            },
        };
        m_view = vk::raii::ImageView(allocator.context().device(), viewInfo);
    }

    ~Image() {
        reset();
    }

    Image(const Image&) = delete;
    Image& operator=(const Image&) = delete;

    Image(Image&& other) noexcept
        : m_allocator(std::exchange(other.m_allocator, nullptr))
        , m_alloc(std::exchange(other.m_alloc, {}))
        , m_view(std::move(other.m_view))
        , m_format(other.m_format)
        , m_extent(other.m_extent)
        , m_aspect(other.m_aspect)
        , m_mipLevels(other.m_mipLevels) {}

    Image& operator=(Image&& other) noexcept {
        if (this != &other) {
            reset();
            m_allocator = std::exchange(other.m_allocator, nullptr);
            m_alloc = std::exchange(other.m_alloc, {});
            m_view = std::move(other.m_view);
            m_format = other.m_format;
            m_extent = other.m_extent;
            m_aspect = other.m_aspect;
            m_mipLevels = other.m_mipLevels;
        }
        return *this;
    }

    void reset() noexcept {
        m_view = vk::raii::ImageView{nullptr};
        if (m_allocator && m_alloc.image) {
            m_allocator->destroyImage(m_alloc);
        }
        m_allocator = nullptr;
    }

    bool valid() const noexcept { return m_alloc.image != nullptr; }
    vk::Image handle() const noexcept { return vk::Image(m_alloc.image); }
    vk::ImageView view() const noexcept { return *m_view; }
    vk::Format format() const noexcept { return m_format; }
    vk::Extent3D extent() const noexcept { return m_extent; }
    vk::Extent2D extent2D() const noexcept { return {m_extent.width, m_extent.height}; }
    vk::ImageAspectFlags aspect() const noexcept { return m_aspect; }
    std::uint32_t mipLevels() const noexcept { return m_mipLevels; }

    static Image createColorAttachment(
        const Allocator& allocator,
        vk::Extent2D extent,
        vk::Format format,
        vk::ImageUsageFlags extraUsage = vk::ImageUsageFlagBits::eSampled
    ) {
        return Image(allocator, ImageConfig{
            .extent = {extent.width, extent.height, 1},
            .format = format,
            .usage = vk::ImageUsageFlagBits::eColorAttachment | extraUsage,
            .aspect = vk::ImageAspectFlagBits::eColor,
        });
    }

    static Image createDepthAttachment(
        const Allocator& allocator,
        vk::Extent2D extent,
        vk::Format depthFormat,
        bool sampled = false
    ) {
        vk::ImageUsageFlags usage = vk::ImageUsageFlagBits::eDepthStencilAttachment;
        if (sampled) {
            usage |= vk::ImageUsageFlagBits::eSampled;
        }
        return Image(allocator, ImageConfig{
            .extent = {extent.width, extent.height, 1},
            .format = depthFormat,
            .usage = usage,
            .aspect = vk::ImageAspectFlagBits::eDepth,
        });
    }

    static Image createTexture2D(
        const Allocator& allocator,
        std::uint32_t width,
        std::uint32_t height,
        std::span<const std::uint8_t> rgbaPixels,
        vk::Format format = vk::Format::eR8G8B8A8Srgb
    ) {
        const vk::DeviceSize expectedBytes = static_cast<vk::DeviceSize>(width) * height * 4;
        if (rgbaPixels.size() < expectedBytes) {
            throw std::invalid_argument("Image::createTexture2D pixel buffer is smaller than width * height * 4");
        }

        Buffer staging = Buffer::createStaging(allocator, rgbaPixels.data(), expectedBytes);
        Image tex(allocator, ImageConfig{
            .extent = {width, height, 1},
            .format = format,
            .usage = vk::ImageUsageFlagBits::eTransferDst | vk::ImageUsageFlagBits::eSampled,
            .aspect = vk::ImageAspectFlagBits::eColor,
        });

        allocator.context().immediateSubmit([&](const vk::raii::CommandBuffer& cmd) {
            transitionImageLayout(
                cmd,
                tex.handle(),
                vk::ImageLayout::eUndefined,
                vk::ImageLayout::eTransferDstOptimal
            );

            vk::BufferImageCopy region{
                .bufferOffset = 0,
                .bufferRowLength = 0,
                .bufferImageHeight = 0,
                .imageSubresource = vk::ImageSubresourceLayers{
                    .aspectMask = vk::ImageAspectFlagBits::eColor,
                    .mipLevel = 0,
                    .baseArrayLayer = 0,
                    .layerCount = 1,
                },
                .imageOffset = {0, 0, 0},
                .imageExtent = {width, height, 1},
            };
            cmd.copyBufferToImage(staging.handle(), tex.handle(), vk::ImageLayout::eTransferDstOptimal, region);

            transitionImageLayout(
                cmd,
                tex.handle(),
                vk::ImageLayout::eTransferDstOptimal,
                vk::ImageLayout::eShaderReadOnlyOptimal
            );
        });

        return tex;
    }

private:
    const Allocator* m_allocator = nullptr;
    VmaImageAllocation m_alloc{};
    vk::raii::ImageView m_view{nullptr};
    vk::Format m_format = vk::Format::eUndefined;
    vk::Extent3D m_extent{};
    vk::ImageAspectFlags m_aspect = vk::ImageAspectFlagBits::eColor;
    std::uint32_t m_mipLevels = 1;
};

struct SamplerConfig {
    vk::Filter magFilter = vk::Filter::eLinear;
    vk::Filter minFilter = vk::Filter::eLinear;
    vk::SamplerMipmapMode mipmapMode = vk::SamplerMipmapMode::eLinear;
    vk::SamplerAddressMode addressMode = vk::SamplerAddressMode::eRepeat;
    vk::BorderColor borderColor = vk::BorderColor::eIntOpaqueBlack;
    bool enableAnisotropy = true;
};

class Sampler {
public:
    Sampler() = default;

    explicit Sampler(const Context& ctx, const SamplerConfig& config = {}) {
        const auto features = ctx.physicalDevice().getFeatures();
        const bool useAniso = config.enableAnisotropy && features.samplerAnisotropy;
        const float maxAniso = useAniso ? std::min(16.0f, ctx.deviceProperties().limits.maxSamplerAnisotropy) : 1.0f;

        vk::SamplerCreateInfo info{
            .magFilter = config.magFilter,
            .minFilter = config.minFilter,
            .mipmapMode = config.mipmapMode,
            .addressModeU = config.addressMode,
            .addressModeV = config.addressMode,
            .addressModeW = config.addressMode,
            .anisotropyEnable = useAniso ? vk::True : vk::False,
            .maxAnisotropy = maxAniso,
            .compareEnable = vk::False,
            .minLod = 0.0f,
            .maxLod = vk::LodClampNone,
            .borderColor = config.borderColor,
            .unnormalizedCoordinates = vk::False,
        };
        m_sampler = vk::raii::Sampler(ctx.device(), info);
    }

    static Sampler createClampLinear(const Context& ctx) {
        return Sampler(ctx, SamplerConfig{
            .addressMode = vk::SamplerAddressMode::eClampToEdge,
            .enableAnisotropy = false,
        });
    }

    static Sampler createClampNearest(const Context& ctx) {
        return Sampler(ctx, SamplerConfig{
            .magFilter = vk::Filter::eNearest,
            .minFilter = vk::Filter::eNearest,
            .mipmapMode = vk::SamplerMipmapMode::eNearest,
            .addressMode = vk::SamplerAddressMode::eClampToEdge,
            .enableAnisotropy = false,
        });
    }

    static Sampler createShadowSampler(const Context& ctx) {
        return Sampler(ctx, SamplerConfig{
            .magFilter = vk::Filter::eLinear,
            .minFilter = vk::Filter::eLinear,
            .mipmapMode = vk::SamplerMipmapMode::eNearest,
            .addressMode = vk::SamplerAddressMode::eClampToBorder,
            .borderColor = vk::BorderColor::eFloatOpaqueWhite,
            .enableAnisotropy = false,
        });
    }

    vk::Sampler handle() const noexcept { return *m_sampler; }

private:
    vk::raii::Sampler m_sampler{nullptr};
};

} // namespace vge
