export module vge:gizmo;

import std;
import :math;
import :pbr;

export namespace vge {

struct WorldRay {
    Vec3 origin{};
    Vec3 direction{0.0f, 0.0f, -1.0f};
};

// Unprojects a window pixel coordinate into a 3D world-space ray (compatible with Vulkan Y-down clip space)
WorldRay screenPointToWorldRay(
    float mouseX,
    float mouseY,
    float viewportWidth,
    float viewportHeight,
    const CameraData& camera
);

// Fast ray vs AABB slab intersection (returns distance t >= 0 on hit)
std::optional<float> rayIntersectAabb(const WorldRay& ray, const AABB& bounds);

enum class GizmoMode : int {
    Translate = 0,
    Rotate    = 1,
    Scale     = 2,
};

struct GizmoState {
    GizmoMode mode = GizmoMode::Translate;
    int activeAxis = -1; // -1 = none, 0 = X, 1 = Y, 2 = Z
    float lastDragScreenX = 0.0f;
    float lastDragScreenY = 0.0f;
};

// Renders an interactive RGB 3-axis Transform Gizmo in the 3D viewport and edits position/rotation/scale on drag.
// Returns true if the user is actively interacting with (hovering/dragging) the gizmo.
bool drawTransformGizmo3D(
    GizmoState& state,
    Vec3& position,
    Vec3& rotationDeg,
    Vec3& scale,
    const CameraData& camera,
    float viewportWidth,
    float viewportHeight
);

struct UiRect {
    float x = 0.0f;
    float y = 0.0f;
    float w = 0.0f;
    float h = 0.0f;
    float right() const noexcept { return x + w; }
    float bottom() const noexcept { return y + h; }
    bool valid() const noexcept { return w > 1.0f && h > 1.0f; }
};

struct EditorLayoutConfig {
    float displayWidth = 1600.0f;
    float displayHeight = 960.0f;
    bool editorActive = true;
    bool showHierarchy = true;
    bool showInspector = true;
    bool showBottomDrawer = true;
    float hierarchyWidth = 256.0f;
    float inspectorWidth = 332.0f;
    float bottomHeight = 220.0f;
    float menuBarHeight = 24.0f;
    float toolbarHeight = 34.0f;
    float statusBarHeight = 22.0f;
};

struct EditorLayoutRects {
    UiRect toolbar{};
    UiRect hierarchy{};
    UiRect inspector{};
    UiRect bottomDrawer{};
    UiRect statusBar{};
    UiRect viewport{};
};

inline EditorLayoutRects computeEditorLayout(const EditorLayoutConfig& cfg) noexcept {
    EditorLayoutRects out{};
    const float dispW = std::max(1.0f, cfg.displayWidth);
    const float dispH = std::max(1.0f, cfg.displayHeight);

    if (!cfg.editorActive) {
        out.viewport = {0.0f, 0.0f, dispW, dispH};
        return out;
    }

    const float menuH = std::clamp(cfg.menuBarHeight, 0.0f, dispH * 0.15f);
    const float toolH = std::clamp(cfg.toolbarHeight, 0.0f, dispH * 0.15f);
    const float statusH = std::clamp(cfg.statusBarHeight, 0.0f, dispH * 0.12f);

    out.toolbar = {0.0f, menuH, dispW, toolH};
    out.statusBar = {0.0f, dispH - statusH, dispW, statusH};

    const float topY = menuH + toolH;
    const float midH = std::max(80.0f, dispH - topY - statusH);
    const float minVpW = std::min(320.0f, dispW * 0.35f);
    const float minVpH = std::min(220.0f, midH * 0.45f);

    float botH = 0.0f;
    if (cfg.showBottomDrawer && midH >= 240.0f) {
        const float maxBotH = std::max(110.0f, midH - minVpH);
        botH = std::clamp(cfg.bottomHeight, 110.0f, maxBotH);
    }
    const float sideH = std::max(60.0f, midH - botH);

    float leftW = cfg.showHierarchy ? std::clamp(cfg.hierarchyWidth, 180.0f, dispW * 0.36f) : 0.0f;
    float rightW = cfg.showInspector ? std::clamp(cfg.inspectorWidth, 180.0f, dispW * 0.36f) : 0.0f;
    const float maxSideTotal = std::max(0.0f, dispW - minVpW);
    if (leftW + rightW > maxSideTotal && (leftW + rightW) > 1e-4f) {
        const float scale = maxSideTotal / (leftW + rightW);
        leftW *= scale;
        rightW *= scale;
    }

    if (leftW > 1.0f) {
        out.hierarchy = {0.0f, topY, leftW, sideH};
    }
    if (rightW > 1.0f) {
        out.inspector = {dispW - rightW, topY, rightW, sideH};
    }
    if (botH > 1.0f) {
        out.bottomDrawer = {0.0f, topY + sideH, dispW, botH};
    }
    out.viewport = {leftW, topY, std::max(1.0f, dispW - leftW - rightW), sideH};
    return out;
}

// Generic 3D viewport overlay state (camera telemetry, async loading badge, hints)
struct ViewportOverlayState {
    UiRect viewportRect{};
    bool editorActive = true;
    std::string cameraModeLabel;
    std::string activeSceneLabel;
    std::string asyncLoadingLabel;
    Vec3 focusPosition{};
    float fps = 0.0f;
    bool paused = false;
};

void drawViewportOverlay(const ViewportOverlayState& state, float viewportWidth, float viewportHeight);

} // namespace vge
