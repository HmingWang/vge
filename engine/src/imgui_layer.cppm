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

inline std::optional<std::filesystem::path> findSystemChineseFontPath() {
    static constexpr std::array<const char*, 12> kCandidates{
        // macOS (pure TrueType sfnt first — stb_truetype compatible)
        "/System/Library/Fonts/STHeiti Medium.ttc",
        "/System/Library/Fonts/Supplemental/Arial Unicode.ttf",
        "/System/Library/Fonts/STHeiti Light.ttc",
        "/System/Library/Fonts/Supplemental/Songti.ttc",
        "/System/Library/Fonts/PingFang.ttc",
        // Linux
        "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
        "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc",
        "/usr/share/fonts/truetype/droid/DroidSansFallbackFull.ttf",
        "/usr/share/fonts/truetype/wqy/wqy-microhei.ttc",
        // Windows
        "C:/Windows/Fonts/msyh.ttc",
        "C:/Windows/Fonts/msyh.ttf",
        "C:/Windows/Fonts/simhei.ttf",
    };
    std::error_code ec;
    for (const char* raw : kCandidates) {
        std::filesystem::path p(raw);
        if (std::filesystem::exists(p, ec) && !ec && std::filesystem::is_regular_file(p, ec) && !ec) {
            return p;
        }
        ec.clear();
    }
    return std::nullopt;
}

inline const ImWchar* chineseGlyphRanges() noexcept {
    static constexpr ImWchar kRanges[] = {
        0x0020, 0x00FF, // Basic Latin + Latin Supplement (° · ×)
        0x2000, 0x206F, // General Punctuation (— …)
        0x25A0, 0x25CF, // Geometric Shapes (■ ▲ ▶ ▼ ◀ ◆ ●)
        0x3000, 0x30FF, // CJK Symbols & Punctuation (、 。 「 」 『 』 【 】)
        0x31F0, 0x31FF, // Katakana Phonetic Extensions
        0x4E00, 0x9FAF, // Full CJK Unified Ideographs (~20,912 glyphs)
        0xFF00, 0xFFEF, // Halfwidth & Fullwidth Forms (！ （ ） ， ：)
        0xFFFD, 0xFFFD, // Replacement Character
        0,
    };
    return kRanges;
}

inline bool loadChineseImGuiFont(float pixelSize = 13.5f, float dpiScale = 1.0f) {
    ImGuiIO& io = ImGui::GetIO();
    const auto fontPath = findSystemChineseFontPath();
    if (!fontPath) return false;

    const float clampedDpi = std::clamp(dpiScale, 1.0f, 3.0f);
    ImFontConfig cfg{};
    cfg.OversampleH = (clampedDpi > 1.25f) ? 1 : 2;
    cfg.OversampleV = 1;
    cfg.PixelSnapH = true;
    cfg.RasterizerDensity = clampedDpi;

    io.Fonts->TexDesiredWidth = 4096;
    const std::string pathStr = fontPath->string();
    ImFont* font = io.Fonts->AddFontFromFileTTF(
        pathStr.c_str(),
        pixelSize,
        &cfg,
        chineseGlyphRanges()
    );
    if (!font) return false;
    io.FontDefault = font;
    return true;
}

inline bool verifyChineseImGuiFontBuild(
    std::span<const std::uint32_t> codepoints,
    float pixelSize = 13.5f,
    float dpiScale = 2.0f
) {
    ImGuiContext* prevCtx = ImGui::GetCurrentContext();
    ImGuiContext* tempCtx = ImGui::CreateContext();
    ImGui::SetCurrentContext(tempCtx);

    bool ok = false;
    if (loadChineseImGuiFont(pixelSize, dpiScale)) {
        ImGuiIO& io = ImGui::GetIO();
        if (io.Fonts->Build() && io.FontDefault != nullptr &&
            io.Fonts->TexWidth <= 8192 && io.Fonts->TexHeight <= 8192) {
            ok = true;
            for (const std::uint32_t cp : codepoints) {
                if (io.FontDefault->FindGlyphNoFallback(static_cast<ImWchar>(cp)) == nullptr) {
                    ok = false;
                    break;
                }
            }
        }
    }

    ImGui::DestroyContext(tempCtx);
    ImGui::SetCurrentContext(prevCtx);
    return ok;
}

class ImGuiLayer {
public:
    ImGuiLayer(const Window& window, const Context& ctx, const Swapchain& swapchain)
        : m_ctx(&ctx) {
        IMGUI_CHECKVERSION();
        ImGui::CreateContext();

        ImGuiIO& io = ImGui::GetIO();
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        applyEngineDarkTheme();
        const float dpiScale = window.contentScale().first;
        (void)loadChineseImGuiFont(13.5f, dpiScale);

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
        s.WindowRounding = 0.0f;
        s.ChildRounding = 3.0f;
        s.FrameRounding = 3.0f;
        s.GrabRounding = 3.0f;
        s.ScrollbarRounding = 4.0f;
        s.TabRounding = 3.0f;
        s.PopupRounding = 4.0f;
        s.WindowBorderSize = 1.0f;
        s.TabBarBorderSize = 1.0f;
        s.WindowPadding = ImVec2(8.0f, 8.0f);
        s.FramePadding = ImVec2(5.0f, 3.0f);
        s.ItemSpacing = ImVec2(6.0f, 4.0f);
        s.ScrollbarSize = 11.0f;

        auto& c = s.Colors;
        // Unreal Engine 5 Slate + Unity Pro Obsidian Charcoal + Imperial Gold Accents
        c[ImGuiCol_WindowBg]            = ImVec4(0.095f, 0.102f, 0.118f, 0.98f);
        c[ImGuiCol_ChildBg]             = ImVec4(0.072f, 0.078f, 0.092f, 0.96f);
        c[ImGuiCol_PopupBg]             = ImVec4(0.082f, 0.088f, 0.104f, 0.98f);
        c[ImGuiCol_Border]              = ImVec4(0.20f, 0.22f, 0.27f, 0.85f);
        c[ImGuiCol_Header]              = ImVec4(0.14f, 0.155f, 0.185f, 0.95f);
        c[ImGuiCol_HeaderHovered]       = ImVec4(0.22f, 0.24f, 0.29f, 1.00f);
        c[ImGuiCol_HeaderActive]        = ImVec4(0.36f, 0.28f, 0.14f, 1.00f);
        c[ImGuiCol_TitleBg]             = ImVec4(0.075f, 0.080f, 0.094f, 1.00f);
        c[ImGuiCol_TitleBgActive]       = ImVec4(0.115f, 0.122f, 0.140f, 1.00f);
        c[ImGuiCol_MenuBarBg]           = ImVec4(0.062f, 0.067f, 0.078f, 1.00f);
        c[ImGuiCol_Tab]                 = ImVec4(0.085f, 0.092f, 0.108f, 1.00f);
        c[ImGuiCol_TabHovered]          = ImVec4(0.26f, 0.22f, 0.14f, 1.00f);
        c[ImGuiCol_TabSelected]         = ImVec4(0.16f, 0.175f, 0.210f, 1.00f);
        c[ImGuiCol_TabSelectedOverline] = ImVec4(0.90f, 0.68f, 0.22f, 1.00f);
        c[ImGuiCol_Button]              = ImVec4(0.14f, 0.15f, 0.18f, 0.96f);
        c[ImGuiCol_ButtonHovered]       = ImVec4(0.26f, 0.24f, 0.18f, 1.00f);
        c[ImGuiCol_ButtonActive]        = ImVec4(0.46f, 0.35f, 0.14f, 1.00f);
        c[ImGuiCol_FrameBg]             = ImVec4(0.060f, 0.065f, 0.078f, 1.00f);
        c[ImGuiCol_FrameBgHovered]      = ImVec4(0.13f, 0.145f, 0.175f, 1.00f);
        c[ImGuiCol_FrameBgActive]       = ImVec4(0.18f, 0.20f, 0.25f, 1.00f);
        c[ImGuiCol_SliderGrab]          = ImVec4(0.86f, 0.66f, 0.24f, 1.00f);
        c[ImGuiCol_SliderGrabActive]    = ImVec4(1.00f, 0.80f, 0.34f, 1.00f);
        c[ImGuiCol_CheckMark]           = ImVec4(0.95f, 0.76f, 0.30f, 1.00f);
        c[ImGuiCol_Separator]           = ImVec4(0.26f, 0.28f, 0.34f, 0.70f);
        c[ImGuiCol_TableHeaderBg]       = ImVec4(0.11f, 0.12f, 0.145f, 1.00f);
        c[ImGuiCol_TableRowBgAlt]       = ImVec4(1.0f, 1.0f, 1.0f, 0.03f);
    }

    const Context* m_ctx = nullptr;
    bool m_initialized = false;
};

// Clean C++23 module-friendly UI widget wrappers (so user code doesn't need `#include <imgui.h>`)
namespace ui {

inline std::pair<float, float> displaySize() {
    const ImVec2 ds = ImGui::GetIO().DisplaySize;
    return {std::max(1.0f, ds.x), std::max(1.0f, ds.y)};
}

inline void setNextWindowPos(float x, float y, bool firstUseOnly = true) {
    ImGui::SetNextWindowPos(ImVec2(x, y), firstUseOnly ? ImGuiCond_FirstUseEver : ImGuiCond_Always);
}

inline void setNextWindowSize(float w, float h, bool firstUseOnly = true) {
    ImGui::SetNextWindowSize(ImVec2(w, h), firstUseOnly ? ImGuiCond_FirstUseEver : ImGuiCond_Always);
}

inline void setNextWindowSizeConstraints(float minW, float minH, float maxW, float maxH) {
    ImGui::SetNextWindowSizeConstraints(ImVec2(minW, minH), ImVec2(std::max(minW, maxW), std::max(minH, maxH)));
}

inline void keepCurrentWindowInBounds(float dispW, float dispH, float topInset = 24.0f) {
    if (dispW < 64.0f || dispH < 64.0f) return;
    ImVec2 pos = ImGui::GetWindowPos();
    ImVec2 sz = ImGui::GetWindowSize();

    const float maxW = std::max(120.0f, dispW - 8.0f);
    const float maxH = std::max(120.0f, dispH - topInset - 8.0f);
    if (sz.x > maxW || sz.y > maxH) {
        sz.x = std::min(sz.x, maxW);
        sz.y = std::min(sz.y, maxH);
        ImGui::SetWindowSize(sz, ImGuiCond_Always);
    }

    const float maxX = std::max(0.0f, dispW - sz.x);
    const float maxY = std::max(topInset, dispH - sz.y);
    const bool dragging = ImGui::IsMouseDragging(ImGuiMouseButton_Left);
    const bool completelyOut = (pos.x + sz.x < 40.0f || pos.x > dispW - 40.0f ||
                                pos.y < topInset - 4.0f || pos.y > dispH - 40.0f);
    if (!dragging || completelyOut) {
        const float cx = std::clamp(pos.x, 0.0f, maxX);
        const float cy = std::clamp(pos.y, topInset, maxY);
        if (std::abs(cx - pos.x) > 0.5f || std::abs(cy - pos.y) > 0.5f) {
            ImGui::SetWindowPos(ImVec2(cx, cy), ImGuiCond_Always);
        }
    }
}

inline bool beginWindow(const char* title, bool* open = nullptr) {
    return ImGui::Begin(title, open);
}

inline void endWindow() {
    ImGui::End();
}

inline bool beginChild(const char* id, float w = 0.0f, float h = 0.0f, bool border = true) {
    return ImGui::BeginChild(id, ImVec2(w, h), border ? ImGuiChildFlags_Borders : ImGuiChildFlags_None);
}

inline void endChild() {
    ImGui::EndChild();
}

inline void text(std::string_view msg) {
    ImGui::TextUnformatted(msg.data(), msg.data() + msg.size());
}

inline void textColored(float r, float g, float b, float a, std::string_view msg) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(r, g, b, a));
    ImGui::TextUnformatted(msg.data(), msg.data() + msg.size());
    ImGui::PopStyleColor();
}

inline void textMuted(std::string_view msg) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.62f, 0.68f, 0.78f, 1.0f));
    ImGui::TextUnformatted(msg.data(), msg.data() + msg.size());
    ImGui::PopStyleColor();
}

inline void separator() { ImGui::Separator(); }
inline void sameLine(float offsetFromStart = 0.0f, float spacing = -1.0f) {
    ImGui::SameLine(offsetFromStart, spacing);
}
inline void pushId(int id) { ImGui::PushID(id); }
inline void popId() { ImGui::PopID(); }
inline void setNextItemWidth(float w) { ImGui::SetNextItemWidth(w); }
inline void dummy(float w, float h) { ImGui::Dummy(ImVec2(w, h)); }
inline bool isItemHovered() { return ImGui::IsItemHovered(); }
inline void setTooltip(std::string_view msg) {
    ImGui::BeginTooltip();
    ImGui::TextUnformatted(msg.data(), msg.data() + msg.size());
    ImGui::EndTooltip();
}
inline std::pair<float, float> getContentRegionAvail() {
    const ImVec2 a = ImGui::GetContentRegionAvail();
    return {a.x, a.y};
}

inline bool beginDockedPane(const char* title, float x, float y, float w, float h, bool showTitleBar = true) {
    ImGui::SetNextWindowPos(ImVec2(x, y), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(std::max(1.0f, w), std::max(1.0f, h)), ImGuiCond_Always);
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize
                           | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings
                           | ImGuiWindowFlags_NoBringToFrontOnFocus;
    if (!showTitleBar) flags |= ImGuiWindowFlags_NoTitleBar;
    return ImGui::Begin(title, nullptr, flags);
}

inline bool beginToolbar(const char* id, float x, float y, float w, float h) {
    ImGui::SetNextWindowPos(ImVec2(x, y), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(std::max(1.0f, w), std::max(1.0f, h)), ImGuiCond_Always);
    constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove
                                     | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse
                                     | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse
                                     | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 5.0f));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.072f, 0.078f, 0.092f, 1.00f));
    return ImGui::Begin(id, nullptr, flags);
}

inline void endToolbar() {
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
}

inline bool beginStatusBar(const char* id, float x, float y, float w, float h) {
    ImGui::SetNextWindowPos(ImVec2(x, y), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(std::max(1.0f, w), std::max(1.0f, h)), ImGuiCond_Always);
    constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove
                                     | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse
                                     | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse
                                     | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 2.0f));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.055f, 0.060f, 0.072f, 1.00f));
    return ImGui::Begin(id, nullptr, flags);
}

inline void endStatusBar() {
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
}

inline void drawVerticalSplitter(
    const char* id,
    float x,
    float y,
    float h,
    float* width,
    float minW,
    float maxW,
    bool invertDelta = false
) {
    constexpr float kGrabW = 6.0f;
    ImGui::SetNextWindowPos(ImVec2(x - kGrabW * 0.5f, y), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(kGrabW, std::max(10.0f, h)), ImGuiCond_Always);
    constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove
                                     | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground
                                     | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoFocusOnAppearing;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    if (ImGui::Begin(id, nullptr, flags)) {
        ImGui::InvisibleButton("##vsplit", ImVec2(kGrabW, std::max(10.0f, h)));
        const bool hovered = ImGui::IsItemHovered();
        const bool active = ImGui::IsItemActive();
        if (hovered || active) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
            ImGui::GetForegroundDrawList()->AddLine(
                ImVec2(x, y), ImVec2(x, y + h),
                active ? IM_COL32(236, 182, 62, 235) : IM_COL32(188, 146, 56, 165),
                2.0f
            );
        }
        if (active && width) {
            const float dx = ImGui::GetIO().MouseDelta.x;
            *width = std::clamp(*width + (invertDelta ? -dx : dx), minW, maxW);
        }
    }
    ImGui::End();
    ImGui::PopStyleVar();
}

inline void drawHorizontalSplitter(
    const char* id,
    float x,
    float y,
    float w,
    float* bottomHeight,
    float minH,
    float maxH
) {
    constexpr float kGrabH = 6.0f;
    ImGui::SetNextWindowPos(ImVec2(x, y - kGrabH * 0.5f), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(std::max(10.0f, w), kGrabH), ImGuiCond_Always);
    constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove
                                     | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground
                                     | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoFocusOnAppearing;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    if (ImGui::Begin(id, nullptr, flags)) {
        ImGui::InvisibleButton("##hsplit", ImVec2(std::max(10.0f, w), kGrabH));
        const bool hovered = ImGui::IsItemHovered();
        const bool active = ImGui::IsItemActive();
        if (hovered || active) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
            ImGui::GetForegroundDrawList()->AddLine(
                ImVec2(x, y), ImVec2(x + w, y),
                active ? IM_COL32(236, 182, 62, 235) : IM_COL32(188, 146, 56, 165),
                2.0f
            );
        }
        if (active && bottomHeight) {
            const float dy = ImGui::GetIO().MouseDelta.y;
            *bottomHeight = std::clamp(*bottomHeight - dy, minH, maxH);
        }
    }
    ImGui::End();
    ImGui::PopStyleVar();
}

inline bool treeNode(const char* label, bool selected, bool isLeaf, bool defaultOpen = false) {
    ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_OpenOnArrow;
    if (selected) flags |= ImGuiTreeNodeFlags_Selected;
    if (isLeaf) flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
    if (defaultOpen) flags |= ImGuiTreeNodeFlags_DefaultOpen;
    return ImGui::TreeNodeEx(label, flags);
}

inline bool isItemClicked() { return ImGui::IsItemClicked(ImGuiMouseButton_Left); }
inline void treePop() { ImGui::TreePop(); }

inline bool beginTable(const char* id, int cols, bool scrollY = false, float height = 0.0f) {
    ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH
                          | ImGuiTableFlags_BordersOuter | ImGuiTableFlags_Resizable;
    if (scrollY) flags |= ImGuiTableFlags_ScrollY;
    return ImGui::BeginTable(id, cols, flags, ImVec2(0.0f, height));
}

inline void endTable() { ImGui::EndTable(); }

inline void tableSetupColumn(const char* label, float initWidth = 0.0f, bool stretch = false) {
    ImGuiTableColumnFlags flags = stretch ? ImGuiTableColumnFlags_WidthStretch : ImGuiTableColumnFlags_WidthFixed;
    ImGui::TableSetupColumn(label, flags, initWidth);
}

inline void tableHeadersRow() { ImGui::TableHeadersRow(); }
inline void tableNextRow() { ImGui::TableNextRow(); }
inline void tableNextColumn() { ImGui::TableNextColumn(); }

inline void pushButtonColor(float r, float g, float b, float a = 1.0f) {
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(r, g, b, a));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(std::min(1.0f, r * 1.25f), std::min(1.0f, g * 1.25f), std::min(1.0f, b * 1.25f), a));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(r * 0.85f, g * 0.85f, b * 0.85f, a));
}

inline void popButtonColor() { ImGui::PopStyleColor(3); }

inline bool dragFloat(const char* id, float* val, float speed = 0.05f, float minV = 0.0f, float maxV = 0.0f, const char* fmt = "%.2f") {
    return ImGui::DragFloat(id, val, speed, minV, maxV, fmt);
}

inline bool drawVec3Control(const char* label, float values[3], float resetValue = 0.0f, float speed = 0.05f) {
    bool changed = false;
    ImGui::PushID(label);

    const float availW = ImGui::GetContentRegionAvail().x;
    const float labelW = std::clamp(availW * 0.24f, 44.0f, 68.0f);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(label);
    ImGui::SameLine(labelW);

    const float btnW = 19.0f;
    const float groupGap = 4.0f;
    const float totalInputW = std::max(60.0f, availW - labelW - 3.0f * btnW - 2.0f * groupGap);
    const float dragW = totalInputW / 3.0f;

    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(1.0f, 2.0f));

    auto axis = [&](const char* axLabel, const char* dragId, float& v, ImVec4 col) {
        ImGui::PushStyleColor(ImGuiCol_Button, col);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(std::min(1.0f, col.x + 0.14f), std::min(1.0f, col.y + 0.14f), std::min(1.0f, col.z + 0.14f), 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, col);
        if (ImGui::Button(axLabel, ImVec2(btnW, 0.0f))) {
            v = resetValue;
            changed = true;
        }
        ImGui::PopStyleColor(3);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(dragW);
        if (ImGui::DragFloat(dragId, &v, speed, 0.0f, 0.0f, "%.2f")) {
            changed = true;
        }
    };

    axis("X", "##X", values[0], ImVec4(0.72f, 0.18f, 0.18f, 1.0f));
    ImGui::SameLine(0.0f, groupGap);
    axis("Y", "##Y", values[1], ImVec4(0.20f, 0.58f, 0.24f, 1.0f));
    ImGui::SameLine(0.0f, groupGap);
    axis("Z", "##Z", values[2], ImVec4(0.18f, 0.40f, 0.78f, 1.0f));

    ImGui::PopStyleVar();
    ImGui::PopID();
    return changed;
}

inline void drawCardHeaderBar(float r, float g, float b, float height = 4.0f) {
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x;
    const ImU32 col = IM_COL32(
        static_cast<int>(std::clamp(r, 0.0f, 1.0f) * 255.0f),
        static_cast<int>(std::clamp(g, 0.0f, 1.0f) * 255.0f),
        static_cast<int>(std::clamp(b, 0.0f, 1.0f) * 255.0f),
        255
    );
    ImGui::GetWindowDrawList()->AddRectFilled(p, ImVec2(p.x + w, p.y + height), col, 2.0f);
    ImGui::Dummy(ImVec2(w, height + 2.0f));
}

inline bool button(const char* label) {
    return ImGui::Button(label);
}

inline bool smallButton(const char* label) {
    return ImGui::SmallButton(label);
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
