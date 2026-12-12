export module vge:gizmo;

import std;
import :math;
import :pbr;
import :combat;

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

// Gameplay HUD state for the WoW & Action-Combat overlay
struct WowHudState {
    std::string characterName = "Hero";
    std::string currentZone = "Stormwind Trade District";
    std::string discoveryBanner;
    float discoveryAlpha = 0.0f;
    float hpRatio = 1.0f;
    float staminaRatio = 1.0f;
    float poiseRatio = 1.0f;
    bool grounded = true;
    bool editorPanelsVisible = true;
    std::string asyncLoadingLabel;
    float yawDeg = 0.0f;
    Vec3 playerPos{};
    bool attackActive = false;
    std::string combatStateLabel = "Idle";
    std::uint32_t comboCount = 0;
    float comboPulse = 0.0f;
    bool perfectParryReady = false;
    bool iFrameActive = false;
    bool hitFlashActive = false;
};

// Action bar click result bitmask (1..6)
int drawWowGameplayHud(const WowHudState& hud, float viewportWidth, float viewportHeight);

// Projects & draws 3D combat overlays: Lock-On diamond reticle, Enemy HP/Poise bars, Windup `!` warning, & Floating Damage Numbers
void drawCombatOverlay3D(
    const CombatSystem& combat,
    const CameraData& camera,
    float viewportWidth,
    float viewportHeight
);

} // namespace vge
