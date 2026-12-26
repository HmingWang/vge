module;

#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_vulkan.h>

export module vge:imgui;

import std;
import vulkan;
import :window;
import :context;
import :swapchain;

export namespace vge {

class ImGuiLayer {
public:
    ImGuiLayer(const Window& window, const Context& ctx, const Swapchain& swapchain)
        : m_ctx(&ctx) {
        IMGUI_CHECKVERSION();
        ImGui::CreateContext();

        ImGuiIO& io = ImGui::GetIO();
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        applyEngineDarkTheme();

        ImGui_ImplGlfw_InitForVulkan(window.nativeHandle(), true);

        const VkFormat colorFormat = static_cast<VkFormat>(swapchain.colorFormat());
        VkPipelineRenderingCreateInfoKHR renderingInfo{};
        renderingInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO_KHR;
        renderingInfo.colorAttachmentCount = 1;
        renderingInfo.pColorAttachmentFormats = &colorFormat;

        ImGui_ImplVulkan_InitInfo initInfo{};
        initInfo.Instance = static_cast<VkInstance>(*ctx.instance());
        initInfo.PhysicalDevice = static_cast<VkPhysicalDevice>(*ctx.physicalDevice());
        initInfo.Device = static_cast<VkDevice>(*ctx.device());
        initInfo.QueueFamily = ctx.graphicsQueueFamily();
        initInfo.Queue = static_cast<VkQueue>(*ctx.graphicsQueue());
        initInfo.DescriptorPoolSize = 64;
        initInfo.MinImageCount = std::max(2u, swapchain.imageCount());
        initInfo.ImageCount = std::max(2u, swapchain.imageCount());
        initInfo.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
        initInfo.UseDynamicRendering = true;
        initInfo.PipelineRenderingCreateInfo = renderingInfo;

        if (!ImGui_ImplVulkan_Init(&initInfo)) {
            throw std::runtime_error("Failed to initialize Dear ImGui Vulkan Dynamic Rendering backend");
        }
        m_initialized = true;
    }

    ~ImGuiLayer() {
        if (m_initialized) {
            m_ctx->waitIdle();
            ImGui_ImplVulkan_Shutdown();
            ImGui_ImplGlfw_Shutdown();
            ImGui::DestroyContext();
            m_initialized = false;
        }
    }

    ImGuiLayer(const ImGuiLayer&) = delete;
    ImGuiLayer& operator=(const ImGuiLayer&) = delete;

    void beginFrame() const {
        ImGui_ImplVulkan_NewFrame();
        ImGui_ImplGlfw_NewFrame();
        ImGui::NewFrame();
    }

    // Finalizes ImGui draw data and records a Vulkan 1.3 Dynamic Rendering pass (LoadOp::eLoad) onto the target view
    void render(
        const vk::raii::CommandBuffer& cmd,
        vk::ImageView targetView,
        vk::Extent2D extent
    ) const {
        ImGui::Render();
        ImDrawData* drawData = ImGui::GetDrawData();
        if (!drawData) return;

        vk::RenderingAttachmentInfo colorAttachment{
            .imageView = targetView,
            .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
            .loadOp = vk::AttachmentLoadOp::eLoad,
            .storeOp = vk::AttachmentStoreOp::eStore,
        };
        vk::RenderingInfo renderingInfo{
            .renderArea = vk::Rect2D{{0, 0}, extent},
            .layerCount = 1,
            .colorAttachmentCount = 1,
            .pColorAttachments = &colorAttachment,
        };

        cmd.beginRendering(renderingInfo);
        ImGui_ImplVulkan_RenderDrawData(drawData, static_cast<VkCommandBuffer>(*cmd));
        cmd.endRendering();
    }

    bool wantCaptureMouse() const noexcept {
        return ImGui::GetIO().WantCaptureMouse;
    }

    bool wantCaptureKeyboard() const noexcept {
        return ImGui::GetIO().WantCaptureKeyboard;
    }

private:
    static void applyEngineDarkTheme() {
        ImGui::StyleColorsDark();
        ImGuiStyle& s = ImGui::GetStyle();
        s.WindowRounding = 6.0f;
        s.FrameRounding = 4.0f;
        s.GrabRounding = 4.0f;
        s.ScrollbarRounding = 4.0f;
        s.WindowPadding = ImVec2(10.0f, 10.0f);
        s.FramePadding = ImVec2(6.0f, 4.0f);
        s.ItemSpacing = ImVec2(8.0f, 5.0f);

        auto& c = s.Colors;
        // Unreal Engine 5 Obsidian + Imperial Gold Wuxia Studio Theme
        c[ImGuiCol_WindowBg]         = ImVec4(0.055f, 0.060f, 0.075f, 0.94f);
        c[ImGuiCol_ChildBg]          = ImVec4(0.070f, 0.076f, 0.095f, 0.85f);
        c[ImGuiCol_Border]           = ImVec4(0.46f, 0.36f, 0.18f, 0.48f);
        c[ImGuiCol_Header]           = ImVec4(0.18f, 0.16f, 0.13f, 0.92f);
        c[ImGuiCol_HeaderHovered]    = ImVec4(0.32f, 0.26f, 0.15f, 0.95f);
        c[ImGuiCol_HeaderActive]     = ImVec4(0.48f, 0.36f, 0.16f, 1.00f);
        c[ImGuiCol_TitleBg]          = ImVec4(0.045f, 0.048f, 0.060f, 1.00f);
        c[ImGuiCol_TitleBgActive]    = ImVec4(0.12f, 0.10f, 0.07f, 1.00f);
        c[ImGuiCol_MenuBarBg]        = ImVec4(0.045f, 0.048f, 0.062f, 1.00f);
        c[ImGuiCol_Tab]              = ImVec4(0.11f, 0.11f, 0.14f, 0.92f);
        c[ImGuiCol_TabHovered]       = ImVec4(0.42f, 0.33f, 0.16f, 0.95f);
        c[ImGuiCol_TabSelected]      = ImVec4(0.58f, 0.43f, 0.17f, 1.00f);
        c[ImGuiCol_Button]           = ImVec4(0.16f, 0.15f, 0.13f, 0.92f);
        c[ImGuiCol_ButtonHovered]    = ImVec4(0.36f, 0.28f, 0.15f, 1.00f);
        c[ImGuiCol_ButtonActive]     = ImVec4(0.56f, 0.42f, 0.16f, 1.00f);
        c[ImGuiCol_FrameBg]          = ImVec4(0.11f, 0.12f, 0.15f, 1.00f);
        c[ImGuiCol_FrameBgHovered]   = ImVec4(0.18f, 0.18f, 0.22f, 1.00f);
        c[ImGuiCol_SliderGrab]       = ImVec4(0.86f, 0.66f, 0.24f, 1.00f);
        c[ImGuiCol_SliderGrabActive] = ImVec4(1.00f, 0.80f, 0.34f, 1.00f);
        c[ImGuiCol_CheckMark]        = ImVec4(0.95f, 0.76f, 0.30f, 1.00f);
        c[ImGuiCol_Separator]        = ImVec4(0.45f, 0.36f, 0.18f, 0.35f);
    }

    const Context* m_ctx = nullptr;
    bool m_initialized = false;
};

// Clean C++23 module-friendly UI widget wrappers (so user code doesn't need `#include <imgui.h>`)
namespace ui {

inline void setNextWindowPos(float x, float y, bool firstUseOnly = true) {
    ImGui::SetNextWindowPos(ImVec2(x, y), firstUseOnly ? ImGuiCond_FirstUseEver : ImGuiCond_Always);
}

inline void setNextWindowSize(float w, float h, bool firstUseOnly = true) {
    ImGui::SetNextWindowSize(ImVec2(w, h), firstUseOnly ? ImGuiCond_FirstUseEver : ImGuiCond_Always);
}

inline bool beginWindow(const char* title, bool* open = nullptr) {
    return ImGui::Begin(title, open);
}

inline void endWindow() {
    ImGui::End();
}

inline void text(std::string_view msg) {
    ImGui::TextUnformatted(msg.data(), msg.data() + msg.size());
}

inline void textMuted(std::string_view msg) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.62f, 0.68f, 0.78f, 1.0f));
    ImGui::TextUnformatted(msg.data(), msg.data() + msg.size());
    ImGui::PopStyleColor();
}

inline void separator() { ImGui::Separator(); }
inline void sameLine() { ImGui::SameLine(); }
inline void pushId(int id) { ImGui::PushID(id); }
inline void popId() { ImGui::PopID(); }

inline bool button(const char* label) {
    return ImGui::Button(label);
}

inline bool checkbox(const char* label, bool* value) {
    return ImGui::Checkbox(label, value);
}

inline bool sliderFloat(const char* label, float* value, float minVal, float maxVal) {
    return ImGui::SliderFloat(label, value, minVal, maxVal);
}

inline bool sliderInt(const char* label, int* value, int minVal, int maxVal) {
    return ImGui::SliderInt(label, value, minVal, maxVal);
}

inline bool beginTabBar(const char* id) { return ImGui::BeginTabBar(id); }
inline void endTabBar() { ImGui::EndTabBar(); }
inline bool beginTabItem(const char* label) { return ImGui::BeginTabItem(label); }
inline void endTabItem() { ImGui::EndTabItem(); }

inline bool beginMainMenuBar() { return ImGui::BeginMainMenuBar(); }
inline void endMainMenuBar() { ImGui::EndMainMenuBar(); }
inline bool beginMenu(const char* label) { return ImGui::BeginMenu(label); }
inline void endMenu() { ImGui::EndMenu(); }
inline bool menuItem(const char* label, const char* shortcut = nullptr, bool selected = false) {
    return ImGui::MenuItem(label, shortcut, selected);
}

inline void progressBar(float fraction, const char* overlay = nullptr) {
    ImGui::ProgressBar(std::clamp(fraction, 0.0f, 1.0f), ImVec2(-1.0f, 16.0f), overlay);
}

inline void pushAccentButton(bool active) {
    if (active) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.68f, 0.48f, 0.14f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.84f, 0.62f, 0.20f, 1.0f));
    } else {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.14f, 0.14f, 0.17f, 0.92f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.26f, 0.22f, 0.15f, 1.0f));
    }
}
inline void popAccentButton() { ImGui::PopStyleColor(2); }

inline bool dragFloat3(const char* label, float values[3], float speed = 0.05f) {
    return ImGui::DragFloat3(label, values, speed);
}

inline bool colorEdit3(const char* label, float rgb[3]) {
    return ImGui::ColorEdit3(label, rgb);
}

inline bool selectable(const char* label, bool selected) {
    return ImGui::Selectable(label, selected);
}

inline bool collapsingHeader(const char* label, bool defaultOpen = true) {
    return ImGui::CollapsingHeader(label, defaultOpen ? ImGuiTreeNodeFlags_DefaultOpen : 0);
}

inline void plotLines(const char* label, std::span<const float> values, float scaleMin, float scaleMax, float height = 50.0f) {
    ImGui::PlotLines(label, values.data(), static_cast<int>(values.size()), 0, nullptr, scaleMin, scaleMax, ImVec2(0.0f, height));
}

inline bool inputText(const char* label, std::string& str) {
    char buf[512]{};
    const std::size_t n = std::min(str.size(), sizeof(buf) - 1);
    std::memcpy(buf, str.data(), n);
    if (ImGui::InputText(label, buf, sizeof(buf))) {
        str = buf;
        return true;
    }
    return false;
}

inline bool combo(const char* label, int* currentItem, const std::vector<std::string>& items) {
    if (items.empty()) return false;
    const int safeIdx = std::clamp(*currentItem, 0, static_cast<int>(items.size()) - 1);
    bool changed = false;
    if (ImGui::BeginCombo(label, items[safeIdx].c_str())) {
        for (int i = 0; i < static_cast<int>(items.size()); ++i) {
            const bool isSelected = (i == safeIdx);
            if (ImGui::Selectable(items[i].c_str(), isSelected)) {
                *currentItem = i;
                changed = true;
            }
            if (isSelected) ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }
    return changed;
}

} // namespace ui

} // namespace vge
