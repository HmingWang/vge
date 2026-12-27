module;

#define GLFW_INCLUDE_VULKAN
#include <GLFW/glfw3.h>

export module vge:window;

import std;
import vulkan;

export namespace vge {

enum class Key : int {
    Escape = GLFW_KEY_ESCAPE,
    Space  = GLFW_KEY_SPACE,
    W      = GLFW_KEY_W,
    A      = GLFW_KEY_A,
    S      = GLFW_KEY_S,
    D      = GLFW_KEY_D,
    Q      = GLFW_KEY_Q,
    E      = GLFW_KEY_E,
    Up     = GLFW_KEY_UP,
    Down   = GLFW_KEY_DOWN,
    Left   = GLFW_KEY_LEFT,
    Right  = GLFW_KEY_RIGHT,
    R      = GLFW_KEY_R,
    F      = GLFW_KEY_F,
    G      = GLFW_KEY_G,
    J      = GLFW_KEY_J,
    K      = GLFW_KEY_K,
    L      = GLFW_KEY_L,
    C      = GLFW_KEY_C,
    V      = GLFW_KEY_V,
    X      = GLFW_KEY_X,
    Z      = GLFW_KEY_Z,
    H      = GLFW_KEY_H,
    B      = GLFW_KEY_B,
    M      = GLFW_KEY_M,
    Tab    = GLFW_KEY_TAB,
    Key1   = GLFW_KEY_1,
    Key2   = GLFW_KEY_2,
    Key3   = GLFW_KEY_3,
    Key4   = GLFW_KEY_4,
    Key5   = GLFW_KEY_5,
    Key6   = GLFW_KEY_6,
    F1     = GLFW_KEY_F1,
    F2     = GLFW_KEY_F2,
    F3     = GLFW_KEY_F3,
    LeftShift   = GLFW_KEY_LEFT_SHIFT,
    LeftControl = GLFW_KEY_LEFT_CONTROL,
    LeftAlt     = GLFW_KEY_LEFT_ALT,
};

enum class MouseButton : int {
    Left   = GLFW_MOUSE_BUTTON_LEFT,
    Right  = GLFW_MOUSE_BUTTON_RIGHT,
    Middle = GLFW_MOUSE_BUTTON_MIDDLE,
};

struct WindowConfig {
    std::string title = "VGE - Vulkan Game Engine";
    std::uint32_t width = 1280;
    std::uint32_t height = 720;
    bool resizable = true;
};

class Window {
public:
    explicit Window(const WindowConfig& config = {}) {
        if (!glfwInit()) {
            throw std::runtime_error("Failed to initialize GLFW");
        }
        if (!glfwVulkanSupported()) {
            glfwTerminate();
            throw std::runtime_error("GLFW reports Vulkan is not supported on this system");
        }

        glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
        glfwWindowHint(GLFW_RESIZABLE, config.resizable ? GLFW_TRUE : GLFW_FALSE);

        m_window = glfwCreateWindow(
            static_cast<int>(config.width),
            static_cast<int>(config.height),
            config.title.c_str(),
            nullptr,
            nullptr
        );
        if (!m_window) {
            glfwTerminate();
            throw std::runtime_error("Failed to create GLFW window");
        }

        glfwSetWindowUserPointer(m_window, this);
        glfwSetFramebufferSizeCallback(m_window, [](GLFWwindow* win, int, int) {
            auto* self = static_cast<Window*>(glfwGetWindowUserPointer(win));
            if (self) {
                self->m_framebufferResized = true;
            }
        });
        glfwSetScrollCallback(m_window, [](GLFWwindow* win, double, double yoffset) {
            auto* self = static_cast<Window*>(glfwGetWindowUserPointer(win));
            if (self) {
                self->m_scrollDeltaY += yoffset;
            }
        });
        glfwSetDropCallback(m_window, [](GLFWwindow* win, int count, const char** paths) {
            auto* self = static_cast<Window*>(glfwGetWindowUserPointer(win));
            if (self && self->m_dropCallback && count > 0 && paths) {
                std::vector<std::filesystem::path> dropped;
                dropped.reserve(static_cast<std::size_t>(count));
                for (int i = 0; i < count; ++i) {
                    if (paths[i]) dropped.emplace_back(paths[i]);
                }
                self->m_dropCallback(dropped);
            }
        });
    }

    ~Window() {
        if (m_window) {
            glfwDestroyWindow(m_window);
            m_window = nullptr;
            glfwTerminate();
        }
    }

    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;

    Window(Window&& other) noexcept
        : m_window(std::exchange(other.m_window, nullptr))
        , m_framebufferResized(other.m_framebufferResized) {
        if (m_window) {
            glfwSetWindowUserPointer(m_window, this);
        }
    }

    Window& operator=(Window&& other) noexcept {
        if (this != &other) {
            if (m_window) {
                glfwDestroyWindow(m_window);
                glfwTerminate();
            }
            m_window = std::exchange(other.m_window, nullptr);
            m_framebufferResized = other.m_framebufferResized;
            if (m_window) {
                glfwSetWindowUserPointer(m_window, this);
            }
        }
        return *this;
    }

    bool shouldClose() const noexcept { return glfwWindowShouldClose(m_window) != 0; }
    void requestClose() noexcept { glfwSetWindowShouldClose(m_window, GLFW_TRUE); }
    void pollEvents() const noexcept { glfwPollEvents(); }
    void waitEvents() const noexcept { glfwWaitEvents(); }

    void setTitle(std::string_view title) {
        std::string s(title);
        glfwSetWindowTitle(m_window, s.c_str());
    }

    vk::Extent2D framebufferExtent() const noexcept {
        int w = 0, h = 0;
        glfwGetFramebufferSize(m_window, &w, &h);
        return {static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h)};
    }

    std::pair<float, float> contentScale() const noexcept {
        float sx = 1.0f, sy = 1.0f;
        glfwGetWindowContentScale(m_window, &sx, &sy);
        if (sx <= 0.0f) sx = 1.0f;
        if (sy <= 0.0f) sy = 1.0f;
        return {std::clamp(sx, 1.0f, 3.0f), std::clamp(sy, 1.0f, 3.0f)};
    }

    std::pair<float, float> logicalSize() const noexcept {
        int w = 0, h = 0;
        glfwGetWindowSize(m_window, &w, &h);
        return {static_cast<float>(std::max(1, w)), static_cast<float>(std::max(1, h))};
    }

    bool consumeResizedFlag() noexcept {
        return std::exchange(m_framebufferResized, false);
    }

    bool isKeyDown(Key key) const noexcept {
        return glfwGetKey(m_window, static_cast<int>(key)) == GLFW_PRESS;
    }

    bool isMouseButtonDown(MouseButton btn) const noexcept {
        return glfwGetMouseButton(m_window, static_cast<int>(btn)) == GLFW_PRESS;
    }

    double consumeScrollDeltaY() noexcept {
        return std::exchange(m_scrollDeltaY, 0.0);
    }

    std::pair<double, double> cursorPosition() const noexcept {
        double x = 0.0, y = 0.0;
        glfwGetCursorPos(m_window, &x, &y);
        return {x, y};
    }

    static std::vector<const char*> requiredVulkanExtensions() {
        std::uint32_t count = 0;
        const char** raw = glfwGetRequiredInstanceExtensions(&count);
        if (!raw || count == 0) {
            throw std::runtime_error("glfwGetRequiredInstanceExtensions returned empty list");
        }
        return {raw, raw + count};
    }

    vk::raii::SurfaceKHR createSurface(const vk::raii::Instance& instance) const {
        VkSurfaceKHR rawSurface = VK_NULL_HANDLE;
        const VkResult res = glfwCreateWindowSurface(
            static_cast<VkInstance>(*instance),
            m_window,
            nullptr,
            &rawSurface
        );
        if (res != VK_SUCCESS) {
            throw std::runtime_error("Failed to create Vulkan window surface via GLFW");
        }
        return vk::raii::SurfaceKHR(instance, rawSurface);
    }

    void setFileDropCallback(std::function<void(const std::vector<std::filesystem::path>&)> cb) {
        m_dropCallback = std::move(cb);
    }

    GLFWwindow* nativeHandle() const noexcept { return m_window; }

private:
    GLFWwindow* m_window = nullptr;
    bool m_framebufferResized = false;
    double m_scrollDeltaY = 0.0;
    std::function<void(const std::vector<std::filesystem::path>&)> m_dropCallback;
};

} // namespace vge
