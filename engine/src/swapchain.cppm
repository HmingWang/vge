export module vge:swapchain;

import std;
import vulkan;
import :context;
import :allocator;
import :image;

export namespace vge {

struct SwapchainConfig {
    bool vsync = true;
    bool enableDepth = true;
};

class Swapchain {
public:
    Swapchain(const Allocator& allocator, vk::Extent2D windowExtent, const SwapchainConfig& config = {})
        : m_ctx(&allocator.context())
        , m_allocator(&allocator)
        , m_config(config) {
        create(windowExtent, nullptr);
    }

    Swapchain(const Swapchain&) = delete;
    Swapchain& operator=(const Swapchain&) = delete;
    Swapchain(Swapchain&&) noexcept = default;
    Swapchain& operator=(Swapchain&&) noexcept = default;

    void recreate(vk::Extent2D newExtent) {
        m_ctx->waitIdle();
        vk::raii::SwapchainKHR oldSwapchain = std::move(m_swapchain);
        m_imageViews.clear();
        m_images.clear();
        m_depthImage = Image{};
        create(newExtent, *oldSwapchain);
    }

    vk::SwapchainKHR handle() const noexcept { return *m_swapchain; }
    vk::Format colorFormat() const noexcept { return m_colorFormat; }
    vk::Format depthFormat() const noexcept { return m_depthFormat; }
    vk::Extent2D extent() const noexcept { return m_extent; }
    std::uint32_t imageCount() const noexcept { return static_cast<std::uint32_t>(m_images.size()); }
    bool hasDepth() const noexcept { return m_config.enableDepth; }

    vk::Image image(std::uint32_t index) const noexcept { return m_images[index]; }
    vk::ImageView imageView(std::uint32_t index) const noexcept { return *m_imageViews[index]; }
    vk::ImageView depthImageView() const noexcept { return m_depthImage.view(); }
    vk::Image depthImage() const noexcept { return m_depthImage.handle(); }

    float aspectRatio() const noexcept {
        return m_extent.height == 0
            ? 1.0f
            : static_cast<float>(m_extent.width) / static_cast<float>(m_extent.height);
    }

    // Returns image index, or std::nullopt if swapchain is out-of-date and must be recreated.
    std::optional<std::uint32_t> acquireNextImage(vk::Semaphore signalSemaphore) const {
        try {
            auto [result, imageIndex] = m_swapchain.acquireNextImage(
                std::numeric_limits<std::uint64_t>::max(),
                signalSemaphore,
                nullptr
            );
            if (result == vk::Result::eErrorOutOfDateKHR) {
                return std::nullopt;
            }
            return imageIndex;
        } catch (const vk::OutOfDateKHRError&) {
            return std::nullopt;
        }
    }

    // Returns false if swapchain is out-of-date or suboptimal and should be recreated.
    bool present(std::uint32_t imageIndex, vk::Semaphore waitSemaphore) const {
        vk::SwapchainKHR sc = *m_swapchain;
        vk::PresentInfoKHR presentInfo{
            .waitSemaphoreCount = 1,
            .pWaitSemaphores = &waitSemaphore,
            .swapchainCount = 1,
            .pSwapchains = &sc,
            .pImageIndices = &imageIndex,
        };
        try {
            const vk::Result res = m_ctx->presentQueue().presentKHR(presentInfo);
            return res == vk::Result::eSuccess;
        } catch (const vk::OutOfDateKHRError&) {
            return false;
        }
    }

private:
    vk::SurfaceFormatKHR chooseSurfaceFormat(std::span<const vk::SurfaceFormatKHR> formats) const {
        for (const auto& fmt : formats) {
            if (fmt.format == vk::Format::eB8G8R8A8Srgb &&
                fmt.colorSpace == vk::ColorSpaceKHR::eSrgbNonlinear) {
                return fmt;
            }
        }
        return formats.front();
    }

    vk::PresentModeKHR choosePresentMode(std::span<const vk::PresentModeKHR> modes) const {
        if (!m_config.vsync) {
            for (const auto& mode : modes) {
                if (mode == vk::PresentModeKHR::eMailbox) {
                    return mode;
                }
            }
            for (const auto& mode : modes) {
                if (mode == vk::PresentModeKHR::eImmediate) {
                    return mode;
                }
            }
        }
        return vk::PresentModeKHR::eFifo;
    }

    vk::Extent2D chooseExtent(const vk::SurfaceCapabilitiesKHR& caps, vk::Extent2D requested) const {
        if (caps.currentExtent.width != std::numeric_limits<std::uint32_t>::max()) {
            return caps.currentExtent;
        }
        return vk::Extent2D{
            .width = std::clamp(requested.width, caps.minImageExtent.width, caps.maxImageExtent.width),
            .height = std::clamp(requested.height, caps.minImageExtent.height, caps.maxImageExtent.height),
        };
    }

    void create(vk::Extent2D windowExtent, vk::SwapchainKHR oldSwapchain) {
        const auto& phys = m_ctx->physicalDevice();
        const auto& surface = m_ctx->surface();

        const auto caps = phys.getSurfaceCapabilitiesKHR(*surface);
        const auto formats = phys.getSurfaceFormatsKHR(*surface);
        const auto modes = phys.getSurfacePresentModesKHR(*surface);

        const auto surfaceFormat = chooseSurfaceFormat(formats);
        const auto presentMode = choosePresentMode(modes);
        m_extent = chooseExtent(caps, windowExtent);
        m_colorFormat = surfaceFormat.format;

        std::uint32_t imgCount = caps.minImageCount + 1;
        if (caps.maxImageCount > 0 && imgCount > caps.maxImageCount) {
            imgCount = caps.maxImageCount;
        }

        const std::array queueFamilyIndices{
            m_ctx->graphicsQueueFamily(),
            m_ctx->presentQueueFamily(),
        };
        const bool concurrent = m_ctx->graphicsQueueFamily() != m_ctx->presentQueueFamily();

        vk::SwapchainCreateInfoKHR createInfo{
            .surface = *surface,
            .minImageCount = imgCount,
            .imageFormat = surfaceFormat.format,
            .imageColorSpace = surfaceFormat.colorSpace,
            .imageExtent = m_extent,
            .imageArrayLayers = 1,
            .imageUsage = vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eTransferDst,
            .imageSharingMode = concurrent ? vk::SharingMode::eConcurrent : vk::SharingMode::eExclusive,
            .queueFamilyIndexCount = concurrent ? 2u : 0u,
            .pQueueFamilyIndices = concurrent ? queueFamilyIndices.data() : nullptr,
            .preTransform = caps.currentTransform,
            .compositeAlpha = vk::CompositeAlphaFlagBitsKHR::eOpaque,
            .presentMode = presentMode,
            .clipped = vk::True,
            .oldSwapchain = oldSwapchain,
        };

        m_swapchain = vk::raii::SwapchainKHR(m_ctx->device(), createInfo);
        m_images = m_swapchain.getImages();

        m_imageViews.reserve(m_images.size());
        for (vk::Image img : m_images) {
            vk::ImageViewCreateInfo viewInfo{
                .image = img,
                .viewType = vk::ImageViewType::e2D,
                .format = m_colorFormat,
                .subresourceRange = vk::ImageSubresourceRange{
                    .aspectMask = vk::ImageAspectFlagBits::eColor,
                    .baseMipLevel = 0,
                    .levelCount = 1,
                    .baseArrayLayer = 0,
                    .layerCount = 1,
                },
            };
            m_imageViews.emplace_back(m_ctx->device(), viewInfo);
        }

        if (m_config.enableDepth) {
            m_depthFormat = m_ctx->findDepthFormat();
            m_depthImage = Image::createDepthAttachment(*m_allocator, m_extent, m_depthFormat, true);
        } else {
            m_depthFormat = vk::Format::eUndefined;
        }
    }

    const Context* m_ctx = nullptr;
    const Allocator* m_allocator = nullptr;
    SwapchainConfig m_config{};

    vk::raii::SwapchainKHR m_swapchain{nullptr};
    std::vector<vk::Image> m_images;
    std::vector<vk::raii::ImageView> m_imageViews;
    Image m_depthImage;

    vk::Format m_colorFormat = vk::Format::eUndefined;
    vk::Format m_depthFormat = vk::Format::eUndefined;
    vk::Extent2D m_extent{};
};

} // namespace vge
