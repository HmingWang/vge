export module vge:app;

import std;
import vulkan;
import :window;
import :context;
import :allocator;
import :swapchain;
import :renderer;

export namespace vge {

struct AppConfig {
    WindowConfig window{};
    ContextConfig context{};
    SwapchainConfig swapchain{};
    bool managedFrameTransitions = true; // Set false when using RenderGraph to drive swapchain transitions
};

class Application {
public:
    explicit Application(const AppConfig& config = {})
        : m_window(config.window)
        , m_context(m_window, config.context)
        , m_allocator(m_context)
        , m_renderer(m_window, m_allocator, config.swapchain)
        , m_managedTransitions(config.managedFrameTransitions) {
        m_renderer.setResizeCallback([this](vk::Extent2D newExtent) {
            onResize(newExtent);
        });
    }

    virtual ~Application() = default;

    Application(const Application&) = delete;
    Application& operator=(const Application&) = delete;

    void run() {
        onInit();

        using Clock = std::chrono::steady_clock;
        auto lastTime = Clock::now();

        while (!m_window.shouldClose()) {
            m_window.pollEvents();

            const auto now = Clock::now();
            const float dt = std::min(0.1f, std::chrono::duration<float>(now - lastTime).count());
            lastTime = now;
            m_elapsedTime += dt;

            onUpdate(dt);

            if (auto frame = m_renderer.beginFrame(m_managedTransitions)) {
                onRender(*frame);
                m_renderer.endFrame(*frame, m_managedTransitions);
            }
        }

        m_context.waitIdle();
        onShutdown();
    }

protected:
    virtual void onInit() {}
    virtual void onUpdate(float /*dt*/) {}
    virtual void onRender(const FrameContext& /*frame*/) = 0;
    virtual void onResize(vk::Extent2D /*newExtent*/) {}
    virtual void onShutdown() {}

    Window& window() noexcept { return m_window; }
    const Window& window() const noexcept { return m_window; }
    const Context& context() const noexcept { return m_context; }
    const Allocator& allocator() const noexcept { return m_allocator; }
    Renderer& renderer() noexcept { return m_renderer; }
    const Renderer& renderer() const noexcept { return m_renderer; }
    float elapsedTime() const noexcept { return m_elapsedTime; }

private:
    Window m_window;
    Context m_context;
    Allocator m_allocator;
    Renderer m_renderer;
    bool m_managedTransitions = true;
    float m_elapsedTime = 0.0f;
};

} // namespace vge
