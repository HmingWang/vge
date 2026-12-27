module;

#include <imgui.h>

module vge;

import std;
import :math;
import :pbr;
import :combat;
import :gizmo;

namespace vge {

namespace {

bool invertMat4(const Mat4& a, Mat4& out) noexcept {
    // Standard Gauss-Jordan 4x4 matrix inversion
    float m[4][8]{};
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) m[r][c] = a.at(c, r);
        m[r][4 + r] = 1.0f;
    }
    for (int col = 0; col < 4; ++col) {
        int pivot = col;
        float maxAbs = std::abs(m[col][col]);
        for (int r = col + 1; r < 4; ++r) {
            if (std::abs(m[r][col]) > maxAbs) {
                maxAbs = std::abs(m[r][col]);
                pivot = r;
            }
        }
        if (maxAbs < 1e-7f) return false;
        if (pivot != col) {
            for (int j = 0; j < 8; ++j) std::swap(m[col][j], m[pivot][j]);
        }
        const float invPiv = 1.0f / m[col][col];
        for (int j = 0; j < 8; ++j) m[col][j] *= invPiv;
        for (int r = 0; r < 4; ++r) {
            if (r == col) continue;
            const float f = m[r][col];
            for (int j = 0; j < 8; ++j) m[r][j] -= f * m[col][j];
        }
    }
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) out.at(c, r) = m[r][4 + c];
    }
    return true;
}

Vec4 mulMat4Vec4(const Mat4& m, const Vec4& v) noexcept {
    return {
        m.at(0, 0) * v.x + m.at(1, 0) * v.y + m.at(2, 0) * v.z + m.at(3, 0) * v.w,
        m.at(0, 1) * v.x + m.at(1, 1) * v.y + m.at(2, 1) * v.z + m.at(3, 1) * v.w,
        m.at(0, 2) * v.x + m.at(1, 2) * v.y + m.at(2, 2) * v.z + m.at(3, 2) * v.w,
        m.at(0, 3) * v.x + m.at(1, 3) * v.y + m.at(2, 3) * v.z + m.at(3, 3) * v.w,
    };
}

bool projectWorldToScreen(
    const Vec3& p,
    const Mat4& vp,
    float w,
    float h,
    ImVec2& outScreen
) noexcept {
    const Vec4 clip = mulMat4Vec4(vp, {p, 1.0f});
    if (clip.w <= 1e-4f) return false;
    const float ndcX = clip.x / clip.w;
    const float ndcY = clip.y / clip.w; // Vulkan perspective already flips Y so +1 is bottom
    outScreen.x = (ndcX * 0.5f + 0.5f) * w;
    outScreen.y = (ndcY * 0.5f + 0.5f) * h;
    return true;
}

float pointToSegmentDistSq(ImVec2 p, ImVec2 a, ImVec2 b) noexcept {
    const float vx = b.x - a.x, vy = b.y - a.y;
    const float wx = p.x - a.x, wy = p.y - a.y;
    const float c1 = vx * wx + vy * wy;
    if (c1 <= 0.0f) return wx * wx + wy * wy;
    const float c2 = vx * vx + vy * vy;
    if (c2 <= c1) {
        const float dx = p.x - b.x, dy = p.y - b.y;
        return dx * dx + dy * dy;
    }
    const float t = c1 / c2;
    const float px = a.x + t * vx, py = a.y + t * vy;
    const float dx = p.x - px, dy = p.y - py;
    return dx * dx + dy * dy;
}

} // namespace

WorldRay screenPointToWorldRay(
    float mouseX,
    float mouseY,
    float viewportWidth,
    float viewportHeight,
    const CameraData& camera
) {
    const float ndcX = (mouseX / std::max(1.0f, viewportWidth)) * 2.0f - 1.0f;
    const float ndcY = (mouseY / std::max(1.0f, viewportHeight)) * 2.0f - 1.0f;

    Mat4 invVp = Mat4::identity();
    if (!invertMat4(camera.proj * camera.view, invVp)) {
        return {camera.position, {0.0f, 0.0f, -1.0f}};
    }

    const Vec4 nearW = mulMat4Vec4(invVp, {ndcX, ndcY, 0.0f, 1.0f});
    const Vec4 farW  = mulMat4Vec4(invVp, {ndcX, ndcY, 0.999f, 1.0f});
    const Vec3 p0 = (std::abs(nearW.w) > 1e-6f) ? Vec3{nearW.x / nearW.w, nearW.y / nearW.w, nearW.z / nearW.w} : camera.position;
    const Vec3 p1 = (std::abs(farW.w)  > 1e-6f) ? Vec3{farW.x  / farW.w,  farW.y  / farW.w,  farW.z  / farW.w}  : (camera.position + Vec3{0, 0, -1});
    return {camera.position, normalize(p1 - p0)};
}

std::optional<float> rayIntersectAabb(const WorldRay& ray, const AABB& bounds) {
    float tmin = 0.0f;
    float tmax = 1e30f;

    auto slab = [&](float origin, float dir, float bmin, float bmax) -> bool {
        if (std::abs(dir) < 1e-7f) {
            return origin >= bmin && origin <= bmax;
        }
        const float inv = 1.0f / dir;
        float t1 = (bmin - origin) * inv;
        float t2 = (bmax - origin) * inv;
        if (t1 > t2) std::swap(t1, t2);
        tmin = std::max(tmin, t1);
        tmax = std::min(tmax, t2);
        return tmin <= tmax;
    };

    if (!slab(ray.origin.x, ray.direction.x, bounds.min.x, bounds.max.x)) return std::nullopt;
    if (!slab(ray.origin.y, ray.direction.y, bounds.min.y, bounds.max.y)) return std::nullopt;
    if (!slab(ray.origin.z, ray.direction.z, bounds.min.z, bounds.max.z)) return std::nullopt;
    return tmin;
}

bool drawTransformGizmo3D(
    GizmoState& state,
    Vec3& position,
    Vec3& rotationDeg,
    Vec3& scale,
    const CameraData& camera,
    float viewportWidth,
    float viewportHeight
) {
    const Mat4 vp = camera.proj * camera.view;
    ImVec2 originScr{};
    if (!projectWorldToScreen(position, vp, viewportWidth, viewportHeight, originScr)) {
        state.activeAxis = -1;
        return false;
    }

    const float camDist = std::max(1.5f, length(camera.position - position));
    const float axisLen = camDist * 0.18f;

    static constexpr std::array<Vec3, 3> kAxes{{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}};
    static constexpr std::array<const char*, 3> kLabels{"X", "Y", "Z"};
    const std::array<ImU32, 3> kColors{
        IM_COL32(235, 78, 78, 255),
        IM_COL32(82, 224, 112, 255),
        IM_COL32(78, 148, 245, 255),
    };
    const ImU32 kHighlight = IM_COL32(255, 232, 95, 255);

    std::array<ImVec2, 3> tipScr{};
    std::array<bool, 3> validTip{};
    for (int i = 0; i < 3; ++i) {
        validTip[i] = projectWorldToScreen(position + kAxes[i] * axisLen, vp, viewportWidth, viewportHeight, tipScr[i]);
    }

    ImGuiIO& io = ImGui::GetIO();
    const ImVec2 mouse = io.MousePos;
    const bool uiCaptured = io.WantCaptureMouse && state.activeAxis < 0;

    int hoveredAxis = -1;
    if (!uiCaptured) {
        float bestD2 = 16.0f * 16.0f;
        for (int i = 0; i < 3; ++i) {
            if (!validTip[i]) continue;
            const float d2 = pointToSegmentDistSq(mouse, originScr, tipScr[i]);
            if (d2 < bestD2) {
                bestD2 = d2;
                hoveredAxis = i;
            }
        }
    }

    // Handle left-mouse drag along the chosen 3D axis
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && hoveredAxis >= 0 && !uiCaptured) {
        state.activeAxis = hoveredAxis;
        state.lastDragScreenX = mouse.x;
        state.lastDragScreenY = mouse.y;
    }
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        state.activeAxis = -1;
    }

    if (state.activeAxis >= 0 && validTip[state.activeAxis]) {
        const int a = state.activeAxis;
        const float dx = mouse.x - state.lastDragScreenX;
        const float dy = mouse.y - state.lastDragScreenY;
        state.lastDragScreenX = mouse.x;
        state.lastDragScreenY = mouse.y;

        const float ax = tipScr[a].x - originScr.x;
        const float ay = tipScr[a].y - originScr.y;
        const float scrLen = std::sqrt(ax * ax + ay * ay);
        if (scrLen > 2.0f) {
            const float projPixels = (dx * ax + dy * ay) / scrLen;
            if (state.mode == GizmoMode::Translate) {
                const float worldDelta = (projPixels / scrLen) * axisLen;
                if (a == 0) position.x += worldDelta;
                else if (a == 1) position.y += worldDelta;
                else position.z += worldDelta;
            } else if (state.mode == GizmoMode::Rotate) {
                const float degDelta = projPixels * 0.65f;
                if (a == 0) rotationDeg.x = std::fmod(rotationDeg.x + degDelta, 360.0f);
                else if (a == 1) rotationDeg.y = std::fmod(rotationDeg.y + degDelta, 360.0f);
                else rotationDeg.z = std::fmod(rotationDeg.z + degDelta, 360.0f);
            } else {
                const float scaleDelta = (projPixels / scrLen) * 0.8f;
                if (a == 0) scale.x = std::max(0.05f, scale.x + scaleDelta);
                else if (a == 1) scale.y = std::max(0.05f, scale.y + scaleDelta);
                else scale.z = std::max(0.05f, scale.z + scaleDelta);
            }
        }
    }

    // Draw crisp 3D gizmo overlay on BackgroundDrawList
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    dl->AddCircleFilled(originScr, 5.5f, IM_COL32(245, 245, 250, 230));

    for (int i = 0; i < 3; ++i) {
        if (!validTip[i]) continue;
        const bool lit = (i == state.activeAxis) || (state.activeAxis < 0 && i == hoveredAxis);
        const ImU32 col = lit ? kHighlight : kColors[i];
        const float thick = lit ? 4.2f : 2.8f;

        dl->AddLine(originScr, tipScr[i], col, thick);

        if (state.mode == GizmoMode::Translate) {
            // Arrowhead
            const float vx = tipScr[i].x - originScr.x;
            const float vy = tipScr[i].y - originScr.y;
            const float len = std::max(1.0f, std::sqrt(vx * vx + vy * vy));
            const float ux = vx / len, uy = vy / len;
            const float px = -uy, py = ux;
            const ImVec2 pBase{tipScr[i].x - ux * 12.0f, tipScr[i].y - uy * 12.0f};
            dl->AddTriangleFilled(
                {tipScr[i].x + ux * 4.0f, tipScr[i].y + uy * 4.0f},
                {pBase.x + px * 5.5f, pBase.y + py * 5.5f},
                {pBase.x - px * 5.5f, pBase.y - py * 5.5f},
                col
            );
        } else if (state.mode == GizmoMode::Scale) {
            dl->AddRectFilled({tipScr[i].x - 5.0f, tipScr[i].y - 5.0f}, {tipScr[i].x + 5.0f, tipScr[i].y + 5.0f}, col);
        } else {
            dl->AddCircle(tipScr[i], 7.0f, col, 16, thick);
        }

        dl->AddText({tipScr[i].x + 8.0f, tipScr[i].y - 8.0f}, col, kLabels[i]);
    }

    return (state.activeAxis >= 0) || (hoveredAxis >= 0);
}

int drawWowGameplayHud(const WowHudState& hud, float viewportWidth, float viewportHeight) {
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    int triggeredAction = 0;

    const float fullW = std::max(320.0f, viewportWidth);
    const float fullH = std::max(240.0f, viewportHeight);
    const UiRect vp = hud.viewportRect.valid()
        ? hud.viewportRect
        : UiRect{0.0f, 0.0f, fullW, fullH};

    const float vpL = vp.x;
    const float vpT = vp.y;
    const float vpR = vp.right();
    const float vpB = vp.bottom();
    const float vpW = std::max(120.0f, vp.w);
    const float vpH = std::max(100.0f, vp.h);

    dl->PushClipRect({vpL, vpT}, {vpR, vpB}, true);

    // Subtle crimson edge flash on player hit (strictly inside 3D viewport)
    if (hud.hitFlashActive) {
        dl->AddRect({vpL + 2.0f, vpT + 2.0f}, {vpR - 2.0f, vpB - 2.0f}, IM_COL32(255, 42, 42, 165), 0.0f, 0, 6.0f);
    }
    // Subtle cyan ethereal vignette when Cloud Step is active
    if (hud.cloudStepActive) {
        dl->AddRect({vpL + 3.0f, vpT + 3.0f}, {vpR - 3.0f, vpB - 3.0f}, IM_COL32(95, 220, 255, 110), 0.0f, 0, 4.0f);
    }

    // 1. Top-Center Cinematic Boss Health & Posture Bar (strictly inside viewport rect)
    const bool showBossBar = (!hud.bossName.empty() && vpW >= 180.0f);
    if (showBossBar) {
        const float bw = std::clamp(vpW - 44.0f, 150.0f, 480.0f);
        const float bx = vpL + (vpW - bw) * 0.5f;
        const float by = vpT + (hud.editorPanelsVisible ? 22.0f : 32.0f);

        const std::string title = (hud.bossPhase >= 2)
            ? std::format("{}   [二阶段]", hud.bossName)
            : hud.bossName;
        const ImVec2 ts = ImGui::CalcTextSize(title.c_str());
        const float tx = std::clamp(bx + (bw - ts.x) * 0.5f, vpL + 8.0f, std::max(vpL + 8.0f, vpR - ts.x - 8.0f));
        dl->AddText({tx + 1.0f, by - 15.0f + 1.0f}, IM_COL32(0, 0, 0, 220), title.c_str());
        dl->AddText({tx, by - 15.0f},
            hud.bossPhase >= 2 ? IM_COL32(255, 130, 88, 255) : IM_COL32(246, 224, 174, 255), title.c_str());

        dl->AddRectFilled({bx - 3.0f, by - 2.0f}, {bx + bw + 3.0f, by + 16.0f}, IM_COL32(10, 10, 14, 225), 3.0f);
        dl->AddRect({bx - 3.0f, by - 2.0f}, {bx + bw + 3.0f, by + 16.0f}, IM_COL32(198, 160, 72, 220), 3.0f, 0, 1.5f);

        const float hpR = std::clamp(hud.bossHpRatio, 0.0f, 1.0f);
        dl->AddRectFilled({bx, by}, {bx + bw * hpR, by + 10.0f}, IM_COL32(178, 34, 34, 255), 2.0f);
        dl->AddRectFilled({bx, by}, {bx + bw * hpR, by + 3.0f}, IM_COL32(238, 102, 76, 170), 1.0f);

        const float poR = std::clamp(hud.bossPoiseRatio, 0.0f, 1.0f);
        dl->AddRectFilled({bx, by + 11.0f}, {bx + bw * poR, by + 14.0f}, IM_COL32(246, 198, 72, 240), 1.0f);
    }

    // 7b. Traversal Mode / Speed / Interior / Streamed Chunks Pill (top-left of 3D viewport)
    {
        const float px = vpL + 12.0f;
        const float py = vpT + (showBossBar ? (hud.editorPanelsVisible ? 44.0f : 56.0f) : 10.0f);
        std::string info = std::format("{}  |  {:.1f} 米/秒", hud.traversalLabel, hud.speedMps);
        if (!hud.interiorLabel.empty()) {
            info += std::format("  |  {}", hud.interiorLabel);
        }
        if (hud.activeChunks > 0) {
            info += std::format("  |  区块 ({},{}) [{}]", hud.chunkX, hud.chunkZ, hud.activeChunks);
        }
        const ImVec2 isz = ImGui::CalcTextSize(info.c_str());
        const float maxPillRight = std::max(px + 40.0f, vpR - 10.0f);
        const float clampedRight = std::min(px + isz.x + 12.0f, maxPillRight);
        if (clampedRight > px + 40.0f) {
            dl->AddRectFilled({px - 6.0f, py - 3.0f}, {clampedRight, py + isz.y + 3.0f}, IM_COL32(10, 14, 22, 195), 4.0f);
            dl->AddRect({px - 6.0f, py - 3.0f}, {clampedRight, py + isz.y + 3.0f}, IM_COL32(94, 186, 202, 175), 4.0f, 0, 1.0f);
            dl->AddText({px, py}, IM_COL32(218, 244, 252, 255), info.c_str());
        }
    }

    // 4. Combo Rank Counter (right-center inside viewport)
    if (hud.comboCount >= 2 && vpW >= 240.0f) {
        const char* rank = "不错";
        ImU32 rankCol = IM_COL32(255, 224, 110, 255);
        if (hud.comboCount >= 14) { rank = "SSS · 齐天大圣！"; rankCol = IM_COL32(255, 76, 52, 255); }
        else if (hud.comboCount >= 9) { rank = "SS · 斗战胜佛！"; rankCol = IM_COL32(255, 146, 48, 255); }
        else if (hud.comboCount >= 5) { rank = "S · 势如破竹！"; rankCol = IM_COL32(255, 202, 58, 255); }
        else if (hud.comboCount >= 3) { rank = "A · 身法灵动"; rankCol = IM_COL32(138, 232, 255, 255); }

        const float cx = std::max(vpL + 10.0f, vpR - 168.0f);
        const float cy = std::clamp(vpT + vpH * 0.34f - hud.comboPulse * 8.0f, vpT + 60.0f, std::max(vpT + 60.0f, vpB - 70.0f));
        dl->AddRectFilled({cx - 10.0f, cy - 6.0f}, {cx + 158.0f, cy + 42.0f}, IM_COL32(12, 14, 20, 205), 6.0f);
        dl->AddRect({cx - 10.0f, cy - 6.0f}, {cx + 158.0f, cy + 42.0f}, rankCol, 6.0f, 0, 1.8f);
        const std::string hitLine = std::format("{} 连击", hud.comboCount);
        dl->AddText({cx, cy}, rankCol, hitLine.c_str());
        dl->AddText({cx, cy + 17.0f}, IM_COL32(245, 248, 255, 240), rank);
    }

    // 5. Dramatic Center Combat Callout
    if (hud.calloutAlpha > 0.02f && !hud.calloutText.empty()) {
        const auto aByte = static_cast<ImU32>(std::clamp(hud.calloutAlpha, 0.0f, 1.0f) * 255.0f);
        const ImU32 cCol = IM_COL32(
            static_cast<int>(std::clamp(hud.calloutColor.x, 0.0f, 1.0f) * 255.0f),
            static_cast<int>(std::clamp(hud.calloutColor.y, 0.0f, 1.0f) * 255.0f),
            static_cast<int>(std::clamp(hud.calloutColor.z, 0.0f, 1.0f) * 255.0f),
            aByte
        );
        const ImVec2 sz = ImGui::CalcTextSize(hud.calloutText.c_str());
        const float bx = std::clamp(vpL + (vpW - sz.x) * 0.5f, vpL + 16.0f, std::max(vpL + 16.0f, vpR - sz.x - 16.0f));
        const float by = vpT + vpH * 0.24f;
        dl->AddRectFilled({bx - 22.0f, by - 6.0f}, {bx + sz.x + 22.0f, by + sz.y + 6.0f}, IM_COL32(10, 10, 14, aByte * 185 / 255), 5.0f);
        dl->AddRect({bx - 22.0f, by - 6.0f}, {bx + sz.x + 22.0f, by + sz.y + 6.0f}, cCol, 5.0f, 0, 1.4f);
        dl->AddText({bx, by}, cCol, hud.calloutText.c_str());
    }

    // 6. Zone Discovery Banner
    if (hud.discoveryAlpha > 0.02f && !hud.discoveryBanner.empty()) {
        const auto alphaByte = static_cast<ImU32>(std::clamp(hud.discoveryAlpha, 0.0f, 1.0f) * 255.0f);
        const std::string banner = std::format("~ {} ~", hud.discoveryBanner);
        const ImVec2 sz = ImGui::CalcTextSize(banner.c_str());
        const float bx = std::clamp(vpL + (vpW - sz.x) * 0.5f, vpL + 16.0f, std::max(vpL + 16.0f, vpR - sz.x - 16.0f));
        const float by = vpT + 78.0f;
        dl->AddRectFilled({bx - 18.0f, by - 5.0f}, {bx + sz.x + 18.0f, by + sz.y + 5.0f}, IM_COL32(10, 12, 18, alphaByte * 175 / 255), 5.0f);
        dl->AddText({bx, by}, IM_COL32(255, 218, 96, alphaByte), banner.c_str());
    }

    // 7. Async Loading Progress Badge
    if (!hud.asyncLoadingLabel.empty()) {
        const std::string loadMsg = std::format("后台加载中: {} ...", hud.asyncLoadingLabel);
        const ImVec2 sz = ImGui::CalcTextSize(loadMsg.c_str());
        const float lx = std::clamp(vpL + (vpW - sz.x) * 0.5f, vpL + 16.0f, std::max(vpL + 16.0f, vpR - sz.x - 16.0f));
        const float ly = vpT + 108.0f;
        dl->AddRectFilled({lx - 14.0f, ly - 5.0f}, {lx + sz.x + 14.0f, ly + sz.y + 5.0f}, IM_COL32(22, 46, 86, 230), 5.0f);
        dl->AddRect({lx - 14.0f, ly - 5.0f}, {lx + sz.x + 14.0f, ly + sz.y + 5.0f}, IM_COL32(95, 178, 255, 255), 5.0f, 0, 1.4f);
        dl->AddText({lx, ly}, IM_COL32(230, 245, 255, 255), loadMsg.c_str());
    }

    if (hud.editorPanelsVisible) {
        // Editor Docked Mode: Compact single-strip mini status bar inside bottom-left of 3D viewport
        const float stripW = std::min(360.0f, vpW - 20.0f);
        if (stripW >= 180.0f) {
            const float sx = vpL + 10.0f;
            const float sy = std::max(vpT + 10.0f, vpB - 30.0f);
            dl->AddRectFilled({sx, sy}, {sx + stripW, sy + 22.0f}, IM_COL32(10, 12, 16, 198), 4.0f);
            dl->AddRect({sx, sy}, {sx + stripW, sy + 22.0f}, IM_COL32(140, 114, 58, 165), 4.0f, 0, 1.0f);

            const float hpR = std::clamp(hud.hpRatio, 0.0f, 1.0f);
            const float stR = std::clamp(hud.staminaRatio, 0.0f, 1.0f);
            const float mpR = std::clamp(hud.manaRatio, 0.0f, 1.0f);
            const float barW = std::max(44.0f, (stripW - 146.0f) * 0.33f);
            dl->AddRectFilled({sx + 6.0f, sy + 7.0f}, {sx + 6.0f + barW, sy + 15.0f}, IM_COL32(28, 24, 24, 235), 2.0f);
            dl->AddRectFilled({sx + 6.0f, sy + 7.0f}, {sx + 6.0f + barW * hpR, sy + 15.0f}, IM_COL32(214, 72, 62, 250), 2.0f);

            const float bx2 = sx + 10.0f + barW;
            dl->AddRectFilled({bx2, sy + 7.0f}, {bx2 + barW, sy + 15.0f}, IM_COL32(24, 24, 28, 235), 2.0f);
            dl->AddRectFilled({bx2, sy + 7.0f}, {bx2 + barW * stR, sy + 15.0f}, IM_COL32(236, 178, 52, 245), 2.0f);

            const float bx3 = bx2 + 4.0f + barW;
            dl->AddRectFilled({bx3, sy + 7.0f}, {bx3 + barW, sy + 15.0f}, IM_COL32(20, 26, 36, 235), 2.0f);
            dl->AddRectFilled({bx3, sy + 7.0f}, {bx3 + barW * mpR, sy + 15.0f}, IM_COL32(68, 162, 245, 245), 2.0f);

            const std::string tag = std::format("{} · 葫芦{} · {}豆",
                hud.stanceLabel, hud.gourdCharges, std::clamp(static_cast<int>(hud.focusPoints / 100.0f), 0, 3));
            dl->AddText({bx3 + barW + 8.0f, sy + 4.0f}, IM_COL32(242, 224, 168, 255), tag.c_str());
        }
        // Subtle viewport border highlight frame
        dl->AddRect({vpL + 0.5f, vpT + 0.5f}, {vpR - 0.5f, vpB - 0.5f}, IM_COL32(72, 78, 92, 160), 0.0f, 0, 1.0f);
        dl->PopClipRect();
        return triggeredAction;
    }

    // ---- Pure Play Mode (F1): Full Black Myth: Wukong style bottom HUD ----
    const float barTotalW = std::min(536.0f, vpW - 24.0f);
    const float barTotalH = 44.0f;
    const float spellBarX = vpL + (vpW - barTotalW) * 0.5f;
    const float spellBarY = std::max(vpT + 36.0f, vpB - barTotalH - 22.0f);

    // 2. Bottom-Left Hero Vitality Cluster
    {
        const float vw = std::clamp(vpW * 0.165f, 184.0f, 228.0f);
        const float vx = vpL + 14.0f;
        const bool overlapsSpell = (vx + vw + 18.0f > spellBarX);
        const float rawVy = overlapsSpell ? (spellBarY - 96.0f) : (vpB - 102.0f);
        const float vy = std::clamp(rawVy, vpT + 32.0f, std::max(vpT + 32.0f, vpB - 80.0f));

        const ImU32 frameBorder = hud.rockSolidActive ? IM_COL32(255, 212, 68, 255)
                                : hud.perfectParryReady ? IM_COL32(255, 232, 112, 255)
                                : hud.iFrameActive ? IM_COL32(92, 228, 255, 255)
                                : IM_COL32(168, 134, 62, 185);
        dl->AddRectFilled({vx - 6.0f, vy - 22.0f}, {vx + vw + 6.0f, vy + 70.0f}, IM_COL32(10, 12, 18, 210), 6.0f);
        dl->AddRect({vx - 6.0f, vy - 22.0f}, {vx + vw + 6.0f, vy + 70.0f}, frameBorder, 6.0f, 0, 1.5f);

        const std::string heroHdr = std::format("{}  |  葫芦 {}/{}", hud.characterName, hud.gourdCharges, hud.maxGourdCharges);
        dl->AddText({vx, vy - 18.0f}, IM_COL32(248, 222, 148, 255), heroHdr.c_str());

        const float hpR = std::clamp(hud.hpRatio, 0.0f, 1.0f);
        dl->AddRectFilled({vx, vy + 2.0f}, {vx + vw, vy + 14.0f}, IM_COL32(28, 24, 24, 240), 2.0f);
        dl->AddRectFilled({vx, vy + 2.0f}, {vx + vw * hpR, vy + 14.0f}, hpR < 0.3f ? IM_COL32(224, 52, 46, 255) : IM_COL32(224, 214, 194, 245), 2.0f);

        const float stR = std::clamp(hud.staminaRatio, 0.0f, 1.0f);
        dl->AddRectFilled({vx, vy + 19.0f}, {vx + vw, vy + 28.0f}, IM_COL32(24, 24, 28, 240), 2.0f);
        dl->AddRectFilled({vx, vy + 19.0f}, {vx + vw * stR, vy + 28.0f}, IM_COL32(236, 178, 52, 245), 2.0f);

        const float mpR = std::clamp(hud.manaRatio, 0.0f, 1.0f);
        dl->AddRectFilled({vx, vy + 33.0f}, {vx + vw, vy + 42.0f}, IM_COL32(20, 26, 36, 240), 2.0f);
        dl->AddRectFilled({vx, vy + 33.0f}, {vx + vw * mpR, vy + 42.0f}, IM_COL32(68, 162, 245, 245), 2.0f);

        const char* statusTag = hud.nearShrine ? "[H] 在土地庙休整"
                              : hud.rockSolidActive ? "铜头铁臂生效中"
                              : hud.cloudStepActive ? "聚形散气（破隐 2.1x）"
                              : hud.combatStateLabel.c_str();
        dl->AddText({vx, vy + 48.0f}, hud.nearShrine ? IM_COL32(255, 224, 88, 255) : IM_COL32(202, 210, 226, 225), statusTag);
    }

    // 3. Bottom-Right Wuxia Stance & 3 Golden Focus Orbs Cluster
    {
        const float fw = 186.0f;
        const float fx = std::max(vpL + 14.0f, vpR - fw - 14.0f);
        const bool overlapsSpell = (fx - 18.0f < spellBarX + barTotalW);
        const float rawFy = overlapsSpell ? (spellBarY - 92.0f) : (vpB - 96.0f);
        const float fy = std::clamp(rawFy, vpT + 32.0f, std::max(vpT + 32.0f, vpB - 76.0f));

        dl->AddRectFilled({fx - 8.0f, fy - 22.0f}, {fx + fw + 6.0f, fy + 64.0f}, IM_COL32(10, 12, 18, 210), 6.0f);
        dl->AddRect({fx - 8.0f, fy - 22.0f}, {fx + fw + 6.0f, fy + 64.0f}, IM_COL32(188, 148, 64, 200), 6.0f, 0, 1.5f);

        dl->AddText({fx, fy - 18.0f}, IM_COL32(252, 220, 124, 255), hud.stanceLabel.c_str());

        const int fullOrbs = std::clamp(static_cast<int>(hud.focusPoints / 100.0f), 0, 3);
        for (int i = 0; i < 3; ++i) {
            const ImVec2 oc{fx + 30.0f + static_cast<float>(i) * 58.0f, fy + 21.0f};
            const bool lit = (i < fullOrbs);
            dl->AddCircleFilled(oc, 15.0f, lit ? IM_COL32(255, 204, 62, 240) : IM_COL32(34, 34, 42, 230), 24);
            dl->AddCircle(oc, 15.0f, lit ? IM_COL32(255, 244, 178, 255) : IM_COL32(138, 114, 66, 200), 24, 2.0f);
            if (lit) {
                dl->AddCircle(oc, 19.0f, IM_COL32(255, 194, 52, 120), 24, 2.0f);
            }
        }
        const float focusFrac = std::clamp(hud.focusPoints / 300.0f, 0.0f, 1.0f);
        dl->AddRectFilled({fx, fy + 46.0f}, {fx + fw - 4.0f, fy + 53.0f}, IM_COL32(26, 26, 32, 235), 2.0f);
        dl->AddRectFilled({fx, fy + 46.0f}, {fx + (fw - 4.0f) * focusFrac, fy + 53.0f}, IM_COL32(252, 198, 58, 250), 2.0f);
    }

    // 7c. Underwater Oxygen / Breath Gauge
    if (hud.showOxygenBar) {
        const float oxW = std::min(240.0f, vpW - 40.0f);
        const float oxX = vpL + (vpW - oxW) * 0.5f;
        const float oxY = std::max(vpT + 36.0f, spellBarY - 34.0f);
        const float r = std::clamp(hud.oxygenRatio, 0.0f, 1.0f);
        const ImU32 fillCol = (r < 0.25f) ? IM_COL32(244, 68, 62, 255) : IM_COL32(56, 206, 246, 255);
        dl->AddRectFilled({oxX - 4.0f, oxY - 15.0f}, {oxX + oxW + 4.0f, oxY + 13.0f}, IM_COL32(8, 16, 24, 220), 4.0f);
        dl->AddRect({oxX - 4.0f, oxY - 15.0f}, {oxX + oxW + 4.0f, oxY + 13.0f}, fillCol, 4.0f, 0, 1.3f);
        dl->AddText({oxX, oxY - 14.0f}, IM_COL32(210, 244, 255, 255), std::format("氧气  {:.0f}%", r * 100.0f).c_str());
        dl->AddRectFilled({oxX, oxY + 2.0f}, {oxX + oxW, oxY + 9.0f}, IM_COL32(20, 32, 44, 240), 2.0f);
        dl->AddRectFilled({oxX, oxY + 2.0f}, {oxX + oxW * r, oxY + 9.0f}, fillCol, 2.0f);
    }

    // 8. Bottom-Center Wuxia Mystical Spell Bar ([1-4] Spells + [5] Stance + [6] Lock)
    const float btnW = std::max(54.0f, (barTotalW - 16.0f - 5.0f * 6.0f) / 6.0f);
    ImGui::SetNextWindowPos({spellBarX, spellBarY}, ImGuiCond_Always);
    ImGui::SetNextWindowSize({barTotalW, barTotalH}, ImGuiCond_Always);
    constexpr ImGuiWindowFlags barFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove
                                        | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar;
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.05f, 0.06f, 0.09f, 0.90f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.76f, 0.58f, 0.24f, 0.85f));
    if (ImGui::Begin("##WuxiaSpellBar", nullptr, barFlags)) {
        const std::array<std::string, 6> labels{
            hud.cdImmobilize > 0.05f ? std::format("[1] {:.1f}s", hud.cdImmobilize) : "[1] 定身",
            hud.cdRockSolid  > 0.05f ? std::format("[2] {:.1f}s", hud.cdRockSolid)  : "[2] 铜头",
            hud.cdCloudStep  > 0.05f ? std::format("[3] {:.1f}s", hud.cdCloudStep)  : "[3] 聚形",
            std::format("[4] 葫芦({})", hud.gourdCharges),
            "[Z/5] 棍势",
            "[Tab] 锁定",
        };
        for (int i = 0; i < 6; ++i) {
            if (i > 0) ImGui::SameLine();
            if (ImGui::Button(labels[i].c_str(), ImVec2(btnW, 28.0f))) {
                triggeredAction = i + 1;
            }
        }
    }
    ImGui::End();
    ImGui::PopStyleColor(2);

    const char* hint = (vpW < 980.0f)
        ? "[F1] 编辑器  [M] 战马  [V] 应龙  [J/K/L/C] 战斗  [1-4] 法术"
        : "[F1] 返回编辑器  |  [M] 战马  [V] 应龙  [空格/Ctrl] 上浮/下潜  [J/K/L/C] 战斗  [1-4] 法术  [F2] 视角";
    const ImVec2 hs = ImGui::CalcTextSize(hint);
    const float hx = std::max(vpL + 8.0f, vpL + (vpW - hs.x) * 0.5f);
    dl->AddText({hx, vpB - 18.0f}, IM_COL32(215, 224, 238, 200), hint);

    dl->PopClipRect();
    return triggeredAction;
}

void drawCombatOverlay3D(
    const CombatSystem& combat,
    const CameraData& camera,
    float viewportWidth,
    float viewportHeight
) {
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const Mat4 vp = camera.proj * camera.view;

    // 1. Enemy Overhead HP & Poise Bars + Windup Telegraph `!` + Lock-On Reticle
    for (const auto& e : combat.enemies) {
        if (!e.isAlive()) continue;

        const bool isLocked = (combat.lockedEnemyId == e.id);

        // Lock-On Diamond Reticle projected on enemy chest
        if (isLocked) {
            ImVec2 chestScr{};
            if (projectWorldToScreen(e.position + Vec3{0.0f, 1.15f, 0.0f}, vp, viewportWidth, viewportHeight, chestScr)) {
                const float r = 16.0f;
                const ImU32 lockCol = e.isTelegraphing() ? IM_COL32(255, 65, 55, 255) : IM_COL32(255, 224, 92, 245);
                dl->AddQuad(
                    {chestScr.x, chestScr.y - r},
                    {chestScr.x + r, chestScr.y},
                    {chestScr.x, chestScr.y + r},
                    {chestScr.x - r, chestScr.y},
                    lockCol, 2.4f
                );
                dl->AddCircleFilled(chestScr, 3.2f, lockCol);
            }
        }

        // Overhead Nameplate + HP + Poise Bar
        ImVec2 headScr{};
        if (!projectWorldToScreen(e.position + Vec3{0.0f, e.height + 0.35f, 0.0f}, vp, viewportWidth, viewportHeight, headScr)) {
            continue;
        }
        if (headScr.x < -80.0f || headScr.x > viewportWidth + 80.0f || headScr.y < -40.0f || headScr.y > viewportHeight + 40.0f) {
            continue;
        }

        const float bw = isLocked ? 98.0f : 78.0f;
        const float bx = std::clamp(headScr.x - bw * 0.5f, 8.0f, std::max(8.0f, viewportWidth - bw - 8.0f));
        const float by = std::clamp(headScr.y, 44.0f, std::max(44.0f, viewportHeight - 28.0f));
        const float labelCenterX = bx + bw * 0.5f;

        // Name & Staggered/Windup/Frozen status badge
        if (e.isImmobilized()) {
            const std::string frozen = std::format("定身 ({:.1f}秒)", e.immobilizeTimer);
            const ImVec2 fs = ImGui::CalcTextSize(frozen.c_str());
            const float fx = std::clamp(labelCenterX - fs.x * 0.5f, 10.0f, std::max(10.0f, viewportWidth - fs.x - 10.0f));
            dl->AddRectFilled({fx - 6.0f, by - 36.0f}, {fx + fs.x + 6.0f, by - 18.0f}, IM_COL32(128, 92, 10, 235), 4.0f);
            dl->AddText({fx, by - 34.0f}, IM_COL32(255, 238, 128, 255), frozen.c_str());
        } else if (e.isTelegraphing()) {
            // Bold Sekiro-style Crimson Attack Telegraph Warning!
            const char* warn = "! 攻击预警 !";
            const ImVec2 ws = ImGui::CalcTextSize(warn);
            const float wx = std::clamp(labelCenterX - ws.x * 0.5f, 10.0f, std::max(10.0f, viewportWidth - ws.x - 10.0f));
            dl->AddRectFilled({wx - 6.0f, by - 36.0f}, {wx + ws.x + 6.0f, by - 18.0f}, IM_COL32(180, 18, 18, 230), 4.0f);
            dl->AddText({wx, by - 34.0f}, IM_COL32(255, 236, 130, 255), warn);
        } else if (e.aiState == EnemyAiState::Staggered) {
            const char* stag = "破防处决！";
            const ImVec2 ss = ImGui::CalcTextSize(stag);
            const float sx = std::clamp(labelCenterX - ss.x * 0.5f, 10.0f, std::max(10.0f, viewportWidth - ss.x - 10.0f));
            dl->AddText({sx, by - 32.0f}, IM_COL32(90, 235, 255, 255), stag);
        }

        const ImVec2 ns = ImGui::CalcTextSize(e.name.c_str());
        const float nx = std::clamp(labelCenterX - ns.x * 0.5f, 8.0f, std::max(8.0f, viewportWidth - ns.x - 8.0f));
        dl->AddText({nx, by - 16.0f}, isLocked ? IM_COL32(255, 232, 128, 255) : IM_COL32(235, 235, 240, 225), e.name.c_str());

        // HP bar
        const float hpR = std::clamp(e.hp / std::max(1.0f, e.maxHp), 0.0f, 1.0f);
        dl->AddRectFilled({bx - 1.0f, by - 1.0f}, {bx + bw + 1.0f, by + 13.0f}, IM_COL32(10, 12, 16, 210), 3.0f);
        dl->AddRectFilled({bx, by}, {bx + bw * hpR, by + 8.0f}, IM_COL32(218, 52, 52, 245), 2.0f);

        // Poise / Posture bar (golden-orange underneath HP)
        const float poR = std::clamp(e.poise / std::max(1.0f, e.maxPoise), 0.0f, 1.0f);
        dl->AddRectFilled({bx, by + 9.0f}, {bx + bw * poR, by + 12.0f}, IM_COL32(246, 198, 62, 240), 1.0f);
    }

    // 2. Floating World-Space Damage Numbers & Parry/Dodge Popups
    for (const auto& dn : combat.damageNumbers) {
        ImVec2 scr{};
        if (!projectWorldToScreen(dn.worldPos, vp, viewportWidth, viewportHeight, scr)) continue;
        const float alpha = std::clamp(1.0f - (dn.age / std::max(0.05f, dn.lifetime)), 0.0f, 1.0f);
        const auto aByte = static_cast<ImU32>(alpha * 255.0f);
        const ImU32 textCol = IM_COL32(
            static_cast<int>(std::clamp(dn.color.x, 0.0f, 1.0f) * 255.0f),
            static_cast<int>(std::clamp(dn.color.y, 0.0f, 1.0f) * 255.0f),
            static_cast<int>(std::clamp(dn.color.z, 0.0f, 1.0f) * 255.0f),
            aByte
        );
        const ImVec2 sz = ImGui::CalcTextSize(dn.text.c_str());
        const ImVec2 pos{scr.x - sz.x * 0.5f, scr.y - sz.y * 0.5f};
        // Drop shadow for sharp legibility against bright Stormwind stone
        dl->AddText({pos.x + 1.5f, pos.y + 1.5f}, IM_COL32(0, 0, 0, aByte), dn.text.c_str());
        dl->AddText(pos, textCol, dn.text.c_str());
    }
}

} // namespace vge
