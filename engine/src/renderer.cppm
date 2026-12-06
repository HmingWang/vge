export module vge:renderer;

import std;
import vulkan;
import :window;
import :context;
import :allocator;
import :swapchain;
import :image;

export namespace vge {

inline constexpr std::uint32_t kMaxFramesInFlight = 2;

struct FrameContext {
    const vk::raii::CommandBuffer* cmd = nullptr;
    std::uint32_t frameIndex = 0;       // 0 .. kMaxFramesInFlight - 1
    std::uint32_t imageIndex = 0;       // 0 .. swapchain.imageCount() - 1
    vk::Extent2D extent{};

    const vk::raii::CommandBuffer& commandBuffer() const noexcept { return *cmd; }
};

class Renderer {
public:
    Renderer(Window& window, const Allocator& allocator, const SwapchainConfig& swapchainConfig = {})
        : m_window(&window)
        , m_ctx(&allocator.context())
        , m_allocator(&allocator)
        , m_swapchain(allocator, window.framebufferExtent(), swapchainConfig) {
        createFrameResources();
        createSwapchainSemaphores();
    }

    ~Renderer() {
        if (m_ctx) {
            m_ctx->waitIdle();
        }
    }

    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    const Swapchain& swapchain() const noexcept { return m_swapchain; }
    const Allocator& allocator() const noexcept { return *m_allocator; }

    // Begins a frame. When using RenderGraph, pass autoTransition = false so the graph manages transitions.
    std::optional<FrameContext> beginFrame(bool autoTransition = true) {
        auto& frame = m_frames[m_currentFrame];

        (void)m_ctx->device().waitForFences(*frame.inFlightFence, vk::True, std::numeric_limits<std::uint64_t>::max());

        if (m_window->consumeResizedFlag()) {
            recreateSwapchain();
            return std::nullopt;
        }

        const auto acquired = m_swapchain.acquireNextImage(*frame.imageAvailable);
        if (!acquired.has_value()) {
            recreateSwapchain();
            return std::nullopt;
        }

        m_ctx->device().resetFences(*frame.inFlightFence);
        frame.commandPool.reset();

        const auto& cmd = frame.commandBuffer;
        cmd.begin(vk::CommandBufferBeginInfo{
            .flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit,
        });

        if (autoTransition) {
            transitionImageLayout(
                cmd,
                m_swapchain.image(*acquired),
                vk::ImageLayout::eUndefined,
                vk::ImageLayout::eColorAttachmentOptimal,
                vk::ImageAspectFlagBits::eColor
            );

            if (m_swapchain.hasDepth()) {
                transitionImageLayout(
                    cmd,
                    m_swapchain.depthImage(),
                    vk::ImageLayout::eUndefined,
                    vk::ImageLayout::eDepthAttachmentOptimal,
                    vk::ImageAspectFlagBits::eDepth
                );
            }
        }

        return FrameContext{
            .cmd = &cmd,
            .frameIndex = m_currentFrame,
            .imageIndex = *acquired,
            .extent = m_swapchain.extent(),
        };
    }

    // Begins Vulkan 1.3 Dynamic Rendering targeting the current swapchain image (+ optional depth buffer)
    void beginRendering(
        const FrameContext& frame,
        std::array<float, 4> clearColor = {0.06f, 0.07f, 0.10f, 1.0f},
        float clearDepth = 1.0f
    ) const {
        vk::RenderingAttachmentInfo colorAttachment{
            .imageView = m_swapchain.imageView(frame.imageIndex),
            .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
            .loadOp = vk::AttachmentLoadOp::eClear,
            .storeOp = vk::AttachmentStoreOp::eStore,
            .clearValue = vk::ClearValue{vk::ClearColorValue{clearColor}},
        };

        vk::RenderingAttachmentInfo depthAttachment{};
        if (m_swapchain.hasDepth()) {
            depthAttachment = vk::RenderingAttachmentInfo{
                .imageView = m_swapchain.depthImageView(),
                .imageLayout = vk::ImageLayout::eDepthAttachmentOptimal,
                .loadOp = vk::AttachmentLoadOp::eClear,
                .storeOp = vk::AttachmentStoreOp::eDontCare,
                .clearValue = vk::ClearValue{vk::ClearDepthStencilValue{clearDepth, 0}},
            };
        }

        vk::RenderingInfo renderingInfo{
            .renderArea = vk::Rect2D{{0, 0}, frame.extent},
            .layerCount = 1,
            .colorAttachmentCount = 1,
            .pColorAttachments = &colorAttachment,
            .pDepthAttachment = m_swapchain.hasDepth() ? &depthAttachment : nullptr,
        };

        const auto& cmd = frame.commandBuffer();
        cmd.beginRendering(renderingInfo);

        vk::Viewport viewport{
            .x = 0.0f,
            .y = 0.0f,
            .width = static_cast<float>(frame.extent.width),
            .height = static_cast<float>(frame.extent.height),
            .minDepth = 0.0f,
            .maxDepth = 1.0f,
        };
        vk::Rect2D scissor{{0, 0}, frame.extent};
        cmd.setViewport(0, viewport);
        cmd.setScissor(0, scissor);
    }

    void endRendering(const FrameContext& frame) const {
        frame.commandBuffer().endRendering();
    }

    // Transitions swapchain image to PresentSrcKHR (if autoTransition), submits via Synchronization2, and presents.
    void endFrame(const FrameContext& frame, bool autoTransition = true) {
        auto& sync = m_frames[frame.frameIndex];
        const auto& cmd = frame.commandBuffer();

        if (autoTransition) {
            transitionImageLayout(
                cmd,
                m_swapchain.image(frame.imageIndex),
                vk::ImageLayout::eColorAttachmentOptimal,
                vk::ImageLayout::ePresentSrcKHR,
                vk::ImageAspectFlagBits::eColor
            );
        }

        cmd.end();

        vk::Semaphore renderFinished = *m_renderFinishedSemaphores[frame.imageIndex];

        vk::SemaphoreSubmitInfo waitInfo{
            .semaphore = *sync.imageAvailable,
            .stageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
        };
        vk::CommandBufferSubmitInfo cmdInfo{
            .commandBuffer = *cmd,
        };
        vk::SemaphoreSubmitInfo signalInfo{
            .semaphore = renderFinished,
            .stageMask = vk::PipelineStageFlagBits2::eAllGraphics,
        };
        vk::SubmitInfo2 submitInfo{
            .waitSemaphoreInfoCount = 1,
            .pWaitSemaphoreInfos = &waitInfo,
            .commandBufferInfoCount = 1,
            .pCommandBufferInfos = &cmdInfo,
            .signalSemaphoreInfoCount = 1,
            .pSignalSemaphoreInfos = &signalInfo,
        };

        m_ctx->graphicsQueue().submit2(submitInfo, *sync.inFlightFence);

        const bool presentedOk = m_swapchain.present(frame.imageIndex, renderFinished);
        if (!presentedOk || m_window->consumeResizedFlag()) {
            recreateSwapchain();
        }

        m_currentFrame = (m_currentFrame + 1) % kMaxFramesInFlight;
    }

    void setResizeCallback(std::function<void(vk::Extent2D)> cb) {
        m_onResize = std::move(cb);
    }

private:
    struct FrameSync {
        vk::raii::CommandPool commandPool{nullptr};
        vk::raii::CommandBuffer commandBuffer{nullptr};
        vk::raii::Semaphore imageAvailable{nullptr};
        vk::raii::Fence inFlightFence{nullptr};
    };

    void createFrameResources() {
        m_frames.reserve(kMaxFramesInFlight);
        for (std::uint32_t i = 0; i < kMaxFramesInFlight; ++i) {
            FrameSync fs;
            fs.commandPool = vk::raii::CommandPool(
                m_ctx->device(),
                vk::CommandPoolCreateInfo{
                    .flags = vk::CommandPoolCreateFlagBits::eResetCommandBuffer,
                    .queueFamilyIndex = m_ctx->graphicsQueueFamily(),
                }
            );
            auto cmds = m_ctx->device().allocateCommandBuffers(vk::CommandBufferAllocateInfo{
                .commandPool = *fs.commandPool,
                .level = vk::CommandBufferLevel::ePrimary,
                .commandBufferCount = 1,
            });
            fs.commandBuffer = std::move(cmds.front());
            fs.imageAvailable = vk::raii::Semaphore(m_ctx->device(), vk::SemaphoreCreateInfo{});
            fs.inFlightFence = vk::raii::Fence(
                m_ctx->device(),
                vk::FenceCreateInfo{.flags = vk::FenceCreateFlagBits::eSignaled}
            );
            m_frames.push_back(std::move(fs));
        }
    }

    void createSwapchainSemaphores() {
        m_renderFinishedSemaphores.clear();
        m_renderFinishedSemaphores.reserve(m_swapchain.imageCount());
        for (std::uint32_t i = 0; i < m_swapchain.imageCount(); ++i) {
            m_renderFinishedSemaphores.emplace_back(m_ctx->device(), vk::SemaphoreCreateInfo{});
        }
    }

    void recreateSwapchain() {
        vk::Extent2D extent = m_window->framebufferExtent();
        while (extent.width == 0 || extent.height == 0) {
            m_window->waitEvents();
            extent = m_window->framebufferExtent();
        }
        m_swapchain.recreate(extent);
        createSwapchainSemaphores();
        if (m_onResize) {
            m_onResize(m_swapchain.extent());
        }
    }

    Window* m_window = nullptr;
    const Context* m_ctx = nullptr;
    const Allocator* m_allocator = nullptr;
    Swapchain m_swapchain;

    std::vector<FrameSync> m_frames;
    std::vector<vk::raii::Semaphore> m_renderFinishedSemaphores;
    std::uint32_t m_currentFrame = 0;
    std::function<void(vk::Extent2D)> m_onResize;
};

} // namespace vge
