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

inline std::uint32_t computeMipLevels(std::uint32_t width, std::uint32_t height) noexcept {
    const std::uint32_t maxDim = std::max(width, height);
    if (maxDim <= 1) return 1u;
    return static_cast<std::uint32_t>(std::floor(std::log2(static_cast<double>(maxDim)))) + 1u;
}

struct ImageConfig {
    vk::Extent3D extent{1, 1, 1};
    vk::Format format = vk::Format::eR8G8B8A8Srgb;
    vk::ImageUsageFlags usage = vk::ImageUsageFlagBits::eSampled;
    vk::ImageAspectFlags aspect = vk::ImageAspectFlagBits::eColor;
    vk::SampleCountFlagBits samples = vk::SampleCountFlagBits::e1;
    std::uint32_t mipLevels = 1;
    std::uint32_t arrayLayers = 1;
    vk::ImageViewType viewType = vk::ImageViewType::e2D;
    vk::ImageCreateFlags flags{};
};

class Image {
public:
    Image() = default;

    Image(const Allocator& allocator, const ImageConfig& config)
        : m_allocator(&allocator)
        , m_format(config.format)
        , m_extent(config.extent)
        , m_aspect(config.aspect)
        , m_mipLevels(config.mipLevels)
        , m_arrayLayers(config.arrayLayers) {
        vk::ImageCreateInfo imageInfo{
            .flags = config.flags,
            .imageType = vk::ImageType::e2D,
            .format = config.format,
            .extent = config.extent,
            .mipLevels = config.mipLevels,
            .arrayLayers = config.arrayLayers,
            .samples = config.samples,
            .tiling = vk::ImageTiling::eOptimal,
            .usage = config.usage,
            .sharingMode = vk::SharingMode::eExclusive,
            .initialLayout = vk::ImageLayout::eUndefined,
        };
        m_alloc = allocator.createImage(imageInfo, MemoryUsage::GpuOnly);

        vk::ImageViewCreateInfo viewInfo{
            .image = handle(),
            .viewType = config.viewType,
            .format = config.format,
            .subresourceRange = vk::ImageSubresourceRange{
                .aspectMask = config.aspect,
                .baseMipLevel = 0,
                .levelCount = config.mipLevels,
                .baseArrayLayer = 0,
                .layerCount = config.arrayLayers,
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
        , m_mipLevels(other.m_mipLevels)
        , m_arrayLayers(other.m_arrayLayers) {}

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
            m_arrayLayers = other.m_arrayLayers;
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
    std::uint32_t arrayLayers() const noexcept { return m_arrayLayers; }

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

        const std::uint32_t mipLevels = computeMipLevels(width, height);
        const bool isSrgb = (format == vk::Format::eR8G8B8A8Srgb);

        // Generate complete CPU 2x2 box-filtered mip chain (sRGB-correct for albedo, linear for normal/MR)
        std::vector<std::uint8_t> allMips;
        allMips.reserve(expectedBytes + (expectedBytes >> 1));
        allMips.insert(allMips.end(), rgbaPixels.begin(), rgbaPixels.begin() + static_cast<std::ptrdiff_t>(expectedBytes));

        std::vector<vk::BufferImageCopy> regions;
        regions.reserve(mipLevels);
        regions.push_back(vk::BufferImageCopy{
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
        });

        std::uint32_t prevW = width, prevH = height;
        std::size_t prevOffset = 0;
        for (std::uint32_t mip = 1; mip < mipLevels; ++mip) {
            const std::uint32_t mipW = std::max(1u, prevW >> 1);
            const std::uint32_t mipH = std::max(1u, prevH >> 1);
            const std::size_t dstOffset = allMips.size();
            allMips.resize(dstOffset + static_cast<std::size_t>(mipW) * mipH * 4);

            for (std::uint32_t y = 0; y < mipH; ++y) {
                const std::uint32_t sy0 = std::min(prevH - 1u, y * 2u);
                const std::uint32_t sy1 = std::min(prevH - 1u, sy0 + 1u);
                for (std::uint32_t x = 0; x < mipW; ++x) {
                    const std::uint32_t sx0 = std::min(prevW - 1u, x * 2u);
                    const std::uint32_t sx1 = std::min(prevW - 1u, sx0 + 1u);

                    const std::size_t p00 = prevOffset + (static_cast<std::size_t>(sy0) * prevW + sx0) * 4;
                    const std::size_t p10 = prevOffset + (static_cast<std::size_t>(sy0) * prevW + sx1) * 4;
                    const std::size_t p01 = prevOffset + (static_cast<std::size_t>(sy1) * prevW + sx0) * 4;
                    const std::size_t p11 = prevOffset + (static_cast<std::size_t>(sy1) * prevW + sx1) * 4;
                    const std::size_t dst = dstOffset + (static_cast<std::size_t>(y) * mipW + x) * 4;

                    if (isSrgb) {
                        for (int c = 0; c < 3; ++c) {
                            const float s0 = std::pow(allMips[p00 + c] / 255.0f, 2.2f);
                            const float s1 = std::pow(allMips[p10 + c] / 255.0f, 2.2f);
                            const float s2 = std::pow(allMips[p01 + c] / 255.0f, 2.2f);
                            const float s3 = std::pow(allMips[p11 + c] / 255.0f, 2.2f);
                            const float avg = std::pow(std::clamp((s0 + s1 + s2 + s3) * 0.25f, 0.0f, 1.0f), 1.0f / 2.2f);
                            allMips[dst + c] = static_cast<std::uint8_t>(std::clamp(avg * 255.0f + 0.5f, 0.0f, 255.0f));
                        }
                        const std::uint32_t aSum = allMips[p00 + 3] + allMips[p10 + 3] + allMips[p01 + 3] + allMips[p11 + 3];
                        allMips[dst + 3] = static_cast<std::uint8_t>((aSum + 2u) >> 2);
                    } else {
                        for (int c = 0; c < 4; ++c) {
                            const std::uint32_t sum = allMips[p00 + c] + allMips[p10 + c] + allMips[p01 + c] + allMips[p11 + c];
                            allMips[dst + c] = static_cast<std::uint8_t>((sum + 2u) >> 2);
                        }
                    }
                }
            }

            regions.push_back(vk::BufferImageCopy{
                .bufferOffset = static_cast<vk::DeviceSize>(dstOffset),
                .bufferRowLength = 0,
                .bufferImageHeight = 0,
                .imageSubresource = vk::ImageSubresourceLayers{
                    .aspectMask = vk::ImageAspectFlagBits::eColor,
                    .mipLevel = mip,
                    .baseArrayLayer = 0,
                    .layerCount = 1,
                },
                .imageOffset = {0, 0, 0},
                .imageExtent = {mipW, mipH, 1},
            });

            prevOffset = dstOffset;
            prevW = mipW;
            prevH = mipH;
        }

        Buffer staging = Buffer::createStaging(allocator, allMips.data(), static_cast<vk::DeviceSize>(allMips.size()));
        Image tex(allocator, ImageConfig{
            .extent = {width, height, 1},
            .format = format,
            .usage = vk::ImageUsageFlagBits::eTransferDst | vk::ImageUsageFlagBits::eSampled,
            .aspect = vk::ImageAspectFlagBits::eColor,
            .mipLevels = mipLevels,
        });

        allocator.context().immediateSubmit([&](const vk::raii::CommandBuffer& cmd) {
            transitionImageLayout(
                cmd,
                tex.handle(),
                vk::ImageLayout::eUndefined,
                vk::ImageLayout::eTransferDstOptimal,
                vk::ImageAspectFlagBits::eColor,
                mipLevels,
                1
            );

            cmd.copyBufferToImage(staging.handle(), tex.handle(), vk::ImageLayout::eTransferDstOptimal, regions);

            transitionImageLayout(
                cmd,
                tex.handle(),
                vk::ImageLayout::eTransferDstOptimal,
                vk::ImageLayout::eShaderReadOnlyOptimal,
                vk::ImageAspectFlagBits::eColor,
                mipLevels,
                1
            );
        });

        return tex;
    }

    static Image createCubemapRGBA16F(
        const Allocator& allocator,
        std::uint32_t baseSize,
        std::span<const std::vector<std::uint16_t>> mipData
    ) {
        if (baseSize == 0 || mipData.empty()) {
            throw std::invalid_argument("Image::createCubemapRGBA16F requires non-zero baseSize and mipData");
        }

        const std::uint32_t mipLevels = static_cast<std::uint32_t>(mipData.size());
        vk::DeviceSize totalBytes = 0;
        for (std::uint32_t mip = 0; mip < mipLevels; ++mip) {
            const std::uint32_t mipSize = std::max(1u, baseSize >> mip);
            const std::size_t expectedHalfs = 6ull * mipSize * mipSize * 4ull;
            if (mipData[mip].size() < expectedHalfs) {
                throw std::invalid_argument("Image::createCubemapRGBA16F mip buffer is too small");
            }
            totalBytes += static_cast<vk::DeviceSize>(expectedHalfs) * sizeof(std::uint16_t);
        }

        std::vector<std::uint16_t> packed;
        packed.reserve(totalBytes / sizeof(std::uint16_t));
        for (std::uint32_t mip = 0; mip < mipLevels; ++mip) {
            const std::uint32_t mipSize = std::max(1u, baseSize >> mip);
            const std::size_t count = 6ull * mipSize * mipSize * 4ull;
            packed.insert(packed.end(), mipData[mip].begin(), mipData[mip].begin() + static_cast<std::ptrdiff_t>(count));
        }

        Buffer staging = Buffer::createStaging(allocator, packed.data(), totalBytes);
        Image cube(allocator, ImageConfig{
            .extent = {baseSize, baseSize, 1},
            .format = vk::Format::eR16G16B16A16Sfloat,
            .usage = vk::ImageUsageFlagBits::eTransferDst | vk::ImageUsageFlagBits::eSampled,
            .aspect = vk::ImageAspectFlagBits::eColor,
            .mipLevels = mipLevels,
            .arrayLayers = 6,
            .viewType = vk::ImageViewType::eCube,
            .flags = vk::ImageCreateFlagBits::eCubeCompatible,
        });

        allocator.context().immediateSubmit([&](const vk::raii::CommandBuffer& cmd) {
            transitionImageLayout(
                cmd,
                cube.handle(),
                vk::ImageLayout::eUndefined,
                vk::ImageLayout::eTransferDstOptimal,
                vk::ImageAspectFlagBits::eColor,
                mipLevels,
                6
            );

            std::vector<vk::BufferImageCopy> regions;
            regions.reserve(mipLevels);
            vk::DeviceSize offset = 0;
            for (std::uint32_t mip = 0; mip < mipLevels; ++mip) {
                const std::uint32_t mipSize = std::max(1u, baseSize >> mip);
                regions.push_back(vk::BufferImageCopy{
                    .bufferOffset = offset,
                    .bufferRowLength = 0,
                    .bufferImageHeight = 0,
                    .imageSubresource = vk::ImageSubresourceLayers{
                        .aspectMask = vk::ImageAspectFlagBits::eColor,
                        .mipLevel = mip,
                        .baseArrayLayer = 0,
                        .layerCount = 6,
                    },
                    .imageOffset = {0, 0, 0},
                    .imageExtent = {mipSize, mipSize, 1},
                });
                offset += static_cast<vk::DeviceSize>(6ull * mipSize * mipSize * 4ull) * sizeof(std::uint16_t);
            }
            cmd.copyBufferToImage(staging.handle(), cube.handle(), vk::ImageLayout::eTransferDstOptimal, regions);

            transitionImageLayout(
                cmd,
                cube.handle(),
                vk::ImageLayout::eTransferDstOptimal,
                vk::ImageLayout::eShaderReadOnlyOptimal,
                vk::ImageAspectFlagBits::eColor,
                mipLevels,
                6
            );
        });

        return cube;
    }

private:
    const Allocator* m_allocator = nullptr;
    VmaImageAllocation m_alloc{};
    vk::raii::ImageView m_view{nullptr};
    vk::Format m_format = vk::Format::eUndefined;
    vk::Extent3D m_extent{};
    vk::ImageAspectFlags m_aspect = vk::ImageAspectFlagBits::eColor;
    std::uint32_t m_mipLevels = 1;
    std::uint32_t m_arrayLayers = 1;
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

    static Sampler createCubemapLinear(const Context& ctx) {
        return Sampler(ctx, SamplerConfig{
            .magFilter = vk::Filter::eLinear,
            .minFilter = vk::Filter::eLinear,
            .mipmapMode = vk::SamplerMipmapMode::eLinear,
            .addressMode = vk::SamplerAddressMode::eClampToEdge,
            .enableAnisotropy = false,
        });
    }

    vk::Sampler handle() const noexcept { return *m_sampler; }

private:
    vk::raii::Sampler m_sampler{nullptr};
};

} // namespace vge
