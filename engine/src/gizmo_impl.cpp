module;

#include <imgui.h>

module vge;

import std;
import :math;
import :pbr;
import :gizmo;

namespace vge {

namespace {

bool invertMat4(const Mat4& a, Mat4& out) noexcept {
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
    const float ndcY = clip.y / clip.w;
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
        const float invD = 1.0f / dir;
        float t0 = (bmin - origin) * invD;
        float t1 = (bmax - origin) * invD;
        if (t0 > t1) std::swap(t0, t1);
        tmin = std::max(tmin, t0);
        tmax = std::min(tmax, t1);
        return tmax >= tmin;
    };

    if (!slab(ray.origin.x, ray.direction.x, bounds.min.x, bounds.max.x)) return std::nullopt;
    if (!slab(ray.origin.y, ray.direction.y, bounds.min.y, bounds.max.y)) return std::nullopt;
    if (!slab(ray.origin.z, ray.direction.z, bounds.min.z, bounds.max.z)) return std::nullopt;
    return tmin >= 0.0f ? std::optional<float>(tmin) : std::nullopt;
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

    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    dl->AddCircleFilled(originScr, 5.5f, IM_COL32(245, 245, 250, 230));

    for (int i = 0; i < 3; ++i) {
        if (!validTip[i]) continue;
        const bool lit = (i == state.activeAxis) || (state.activeAxis < 0 && i == hoveredAxis);
        const ImU32 col = lit ? kHighlight : kColors[i];
        const float thick = lit ? 4.2f : 2.8f;

        dl->AddLine(originScr, tipScr[i], col, thick);

        if (state.mode == GizmoMode::Translate) {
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

void drawViewportOverlay(const ViewportOverlayState& state, float viewportWidth, float viewportHeight) {
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const UiRect vp = state.viewportRect.valid()
        ? state.viewportRect
        : UiRect{0.0f, 0.0f, std::max(320.0f, viewportWidth), std::max(240.0f, viewportHeight)};

    const float vpL = vp.x;
    const float vpT = vp.y;
    const float vpR = vp.right();
    const float vpB = vp.bottom();
    const float vpW = std::max(120.0f, vp.w);

    dl->PushClipRect({vpL, vpT}, {vpR, vpB}, true);

    // Top-left compact viewport telemetry pill
    {
        std::string info = std::format("{}  |  ({:.1f}, {:.1f}, {:.1f})",
            state.cameraModeLabel.empty() ? "视角" : state.cameraModeLabel,
            state.focusPosition.x, state.focusPosition.y, state.focusPosition.z);
        if (state.paused) {
            info += "  |  已暂停";
        }
        const ImVec2 isz = ImGui::CalcTextSize(info.c_str());
        const float px = vpL + 10.0f;
        const float py = vpT + 10.0f;
        const float maxRight = std::max(px + 40.0f, vpR - 10.0f);
        const float right = std::min(px + isz.x + 12.0f, maxRight);
        if (right > px + 40.0f) {
            dl->AddRectFilled({px - 6.0f, py - 3.0f}, {right, py + isz.y + 3.0f}, IM_COL32(14, 16, 22, 190), 4.0f);
            dl->AddRect({px - 6.0f, py - 3.0f}, {right, py + isz.y + 3.0f}, IM_COL32(96, 108, 128, 170), 4.0f, 0, 1.0f);
            dl->AddText({px, py}, IM_COL32(226, 232, 242, 245), info.c_str());
        }
    }

    // Async asset loading badge
    if (!state.asyncLoadingLabel.empty()) {
        const std::string loadMsg = std::format("后台加载中: {} ...", state.asyncLoadingLabel);
        const ImVec2 sz = ImGui::CalcTextSize(loadMsg.c_str());
        const float lx = std::clamp(vpL + (vpW - sz.x) * 0.5f, vpL + 16.0f, std::max(vpL + 16.0f, vpR - sz.x - 16.0f));
        const float ly = vpT + 44.0f;
        dl->AddRectFilled({lx - 14.0f, ly - 5.0f}, {lx + sz.x + 14.0f, ly + sz.y + 5.0f}, IM_COL32(22, 46, 86, 230), 5.0f);
        dl->AddRect({lx - 14.0f, ly - 5.0f}, {lx + sz.x + 14.0f, ly + sz.y + 5.0f}, IM_COL32(95, 178, 255, 255), 5.0f, 0, 1.4f);
        dl->AddText({lx, ly}, IM_COL32(230, 245, 255, 255), loadMsg.c_str());
    }

    if (state.editorActive) {
        // Subtle viewport frame border inside docked IDE layout
        dl->AddRect({vpL + 0.5f, vpT + 0.5f}, {vpR - 0.5f, vpB - 0.5f}, IM_COL32(72, 78, 92, 160), 0.0f, 0, 1.0f);
    } else {
        // Clean preview mode bottom hint & subtle FPS pill
        const std::string fpsText = std::format("{}  |  {:.0f} FPS",
            state.activeSceneLabel.empty() ? "VGE" : state.activeSceneLabel, state.fps);
        const ImVec2 fs = ImGui::CalcTextSize(fpsText.c_str());
        const float fx = std::max(vpL + 10.0f, vpR - fs.x - 16.0f);
        const float fy = vpT + 10.0f;
        dl->AddRectFilled({fx - 6.0f, fy - 3.0f}, {fx + fs.x + 6.0f, fy + fs.y + 3.0f}, IM_COL32(14, 16, 22, 190), 4.0f);
        dl->AddText({fx, fy}, IM_COL32(242, 206, 98, 245), fpsText.c_str());

        const char* hint = "[F1] 返回编辑器  |  [F2] 切换视角  |  [WASD] 移动  [空格] 跳跃  [右键拖拽] 环绕镜头";
        const ImVec2 hs = ImGui::CalcTextSize(hint);
        const float hx = std::max(vpL + 8.0f, vpL + (vpW - hs.x) * 0.5f);
        dl->AddText({hx, vpB - 20.0f}, IM_COL32(215, 224, 238, 210), hint);
    }

    dl->PopClipRect();
}

} // namespace vge
