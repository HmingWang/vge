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

// Gameplay HUD state for the Black Myth: Wukong & Action-Combat overlay
struct WowHudState {
    std::string characterName = "Destined One";
    std::string currentZone = "Black Wind Temple";
    std::string discoveryBanner;
    float discoveryAlpha = 0.0f;
    float hpRatio = 1.0f;
    float staminaRatio = 1.0f;
    float manaRatio = 1.0f;
    float poiseRatio = 1.0f;
    float focusPoints = 0.0f; // 0..300 (3 golden orbs)
    int gourdCharges = 5;
    int maxGourdCharges = 5;
    float cdImmobilize = 0.0f;
    float cdRockSolid = 0.0f;
    float cdCloudStep = 0.0f;
    std::string stanceLabel = "SMASH [劈棍]";
    bool cloudStepActive = false;
    bool rockSolidActive = false;
    bool nearShrine = false;

    // Boss bar (hidden when no living boss)
    std::string bossName;
    float bossHpRatio = 0.0f;
    float bossPoiseRatio = 0.0f;
    int bossPhase = 1;

    // Dramatic center combat callout ("PERFECT DODGE!", "SEE-THROUGH!", "PHASE II")
    std::string calloutText;
    Vec4 calloutColor{1.0f, 0.88f, 0.32f, 1.0f};
    float calloutAlpha = 0.0f;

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
