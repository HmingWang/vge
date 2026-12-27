export module vge:wuxia_character;

import std;
import :math;
import :skeleton;
import :asset;
import :wuxia_world;

export namespace vge {

// 26-bone articulated Wuxia rig indices (usable by CPU tests & runtime animation)
namespace wuxia_bone {
inline constexpr std::uint32_t Root       = 0;
inline constexpr std::uint32_t Pelvis     = 1;
inline constexpr std::uint32_t SpineLower = 2;
inline constexpr std::uint32_t SpineUpper = 3;
inline constexpr std::uint32_t Chest      = 4;
inline constexpr std::uint32_t Neck       = 5;
inline constexpr std::uint32_t Head       = 6;
inline constexpr std::uint32_t ShoulderL  = 7;
inline constexpr std::uint32_t UpperArmL  = 8;
inline constexpr std::uint32_t ForeArmL   = 9;
inline constexpr std::uint32_t HandL      = 10;
inline constexpr std::uint32_t ShoulderR  = 11;
inline constexpr std::uint32_t UpperArmR  = 12;
inline constexpr std::uint32_t ForeArmR   = 13;
inline constexpr std::uint32_t HandR      = 14;
inline constexpr std::uint32_t ThighL     = 15;
inline constexpr std::uint32_t ShinL      = 16;
inline constexpr std::uint32_t FootL      = 17;
inline constexpr std::uint32_t ThighR     = 18;
inline constexpr std::uint32_t ShinR      = 19;
inline constexpr std::uint32_t FootR      = 20;
inline constexpr std::uint32_t CapeUpper  = 21;
inline constexpr std::uint32_t CapeMid    = 22;
inline constexpr std::uint32_t CapeLower  = 23;
inline constexpr std::uint32_t PlumeL     = 24;
inline constexpr std::uint32_t PlumeR     = 25;
inline constexpr std::uint32_t Count      = 26;
} // namespace wuxia_bone

namespace detail {

inline Quat quatMul(const Quat& a, const Quat& b) noexcept {
    return {
        a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
        a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
        a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
        a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z,
    };
}

inline Quat eulerDegToQuat(float rx, float ry, float rz) noexcept {
    // Matches Mat4::rotateEulerXYZ: Rz * Ry * Rx
    const Quat qx = Quat::fromAxisAngle({1.0f, 0.0f, 0.0f}, radians(rx));
    const Quat qy = Quat::fromAxisAngle({0.0f, 1.0f, 0.0f}, radians(ry));
    const Quat qz = Quat::fromAxisAngle({0.0f, 0.0f, 1.0f}, radians(rz));
    return Quat::normalize(quatMul(quatMul(qz, qy), qx));
}

inline void addRotKey(AnimationClip& clip, std::uint32_t bone, float t, float rx, float ry, float rz) {
    if (bone >= clip.tracks.size()) return;
    clip.tracks[bone].rotations.push_back({t, eulerDegToQuat(rx, ry, rz)});
}

inline void addPosKey(AnimationClip& clip, std::uint32_t bone, float t, const Vec3& restPos, const Vec3& delta) {
    if (bone >= clip.tracks.size()) return;
    clip.tracks[bone].translations.push_back({t, restPos + delta});
}

inline AnimationClip makeClip(std::string name, float dur) {
    AnimationClip c;
    c.name = std::move(name);
    c.durationSec = dur;
    c.tracks.resize(wuxia_bone::Count);
    return c;
}

// High-detail smooth anatomical & armor mesh builder with multi-bone skinning
struct SculptBuilder {
    std::vector<PBRVertex> verts;
    std::vector<std::uint32_t> indices;

    void addVertex(const Vec3& p, const Vec3& n, const Vec2& uv, std::uint32_t b0, std::uint32_t b1, float w0) {
        w0 = std::clamp(w0, 0.0f, 1.0f);
        const float w1 = 1.0f - w0;
        const Vec3 nn = (length(n) > 1e-6f) ? normalize(n) : Vec3{0, 1, 0};
        Vec3 tang = cross(nn, (std::abs(nn.y) < 0.9f) ? Vec3{0, 1, 0} : Vec3{1, 0, 0});
        tang = (length(tang) > 1e-6f) ? normalize(tang) : Vec3{1, 0, 0};
        verts.push_back(PBRVertex{
            .pos = p, .normal = nn, .uv = uv, .tangent = {tang, 1.0f},
            .boneIndices = {b0, b1, 0, 0},
            .boneWeights = {w0, w1, 0.0f, 0.0f},
        });
    }

    // Smooth elliptical multi-ring loft with optional organic ripple & dual-bone blending along height
    struct Ring {
        Vec3 center{};
        float rx = 0.1f;
        float rz = 0.1f;
        std::uint32_t bone = 0;
    };

    void addLoft(const std::vector<Ring>& rings, std::uint32_t segs = 20, bool capBottom = true, bool capTop = true, float uvScaleY = 1.0f) {
        if (rings.size() < 2) return;
        const std::uint32_t base = static_cast<std::uint32_t>(verts.size());

        for (std::size_t r = 0; r < rings.size(); ++r) {
            const auto& ring = rings[r];
            const float v = (static_cast<float>(r) / static_cast<float>(rings.size() - 1)) * uvScaleY;

            // Smooth axial slope normal
            const Vec3 prevC = (r > 0) ? rings[r - 1].center : ring.center;
            const Vec3 nextC = (r + 1 < rings.size()) ? rings[r + 1].center : ring.center;
            const float prevR = (r > 0) ? (rings[r - 1].rx + rings[r - 1].rz) * 0.5f : (ring.rx + ring.rz) * 0.5f;
            const float nextR = (r + 1 < rings.size()) ? (rings[r + 1].rx + rings[r + 1].rz) * 0.5f : (ring.rx + ring.rz) * 0.5f;
            const float dy = nextC.y - prevC.y;
            const float dr = nextR - prevR;
            const float tilt = (std::abs(dy) > 1e-4f) ? std::clamp(-dr / dy, -1.2f, 1.2f) : 0.0f;

            // Smoothly blend with neighbor bone for crease-free bending joints
            std::uint32_t b0 = ring.bone;
            std::uint32_t b1 = ring.bone;
            float w0 = 1.0f;
            if (r > 0 && rings[r - 1].bone != ring.bone) {
                b1 = rings[r - 1].bone;
                w0 = 0.65f;
            } else if (r + 1 < rings.size() && rings[r + 1].bone != ring.bone) {
                b1 = rings[r + 1].bone;
                w0 = 0.65f;
            }

            for (std::uint32_t i = 0; i <= segs; ++i) {
                const float u = static_cast<float>(i) / static_cast<float>(segs);
                const float ang = u * 2.0f * kPi;
                const float c = std::cos(ang), s = std::sin(ang);
                const Vec3 pos{ring.center.x + c * ring.rx, ring.center.y, ring.center.z + s * ring.rz};
                const Vec3 nrm = normalize({c / std::max(0.01f, ring.rx), tilt, s / std::max(0.01f, ring.rz)});
                addVertex(pos, nrm, {u * 2.0f, v}, b0, b1, w0);
            }
        }

        const std::uint32_t stride = segs + 1;
        for (std::size_t r = 0; r + 1 < rings.size(); ++r) {
            for (std::uint32_t i = 0; i < segs; ++i) {
                const std::uint32_t a = base + static_cast<std::uint32_t>(r) * stride + i;
                const std::uint32_t b = a + 1;
                const std::uint32_t c = a + stride;
                const std::uint32_t d = c + 1;
                indices.insert(indices.end(), {a, c, d, a, d, b});
            }
        }
        if (capBottom && (rings.front().rx > 1e-3f || rings.front().rz > 1e-3f)) {
            const auto& r0 = rings.front();
            const std::uint32_t ci = static_cast<std::uint32_t>(verts.size());
            addVertex(r0.center, {0, -1, 0}, {0.5f, 0.5f}, r0.bone, r0.bone, 1.0f);
            for (std::uint32_t i = 0; i < segs; ++i) {
                indices.insert(indices.end(), {ci, base + i + 1, base + i});
            }
        }
        if (capTop && (rings.back().rx > 1e-3f || rings.back().rz > 1e-3f)) {
            const auto& rL = rings.back();
            const std::uint32_t rowStart = base + static_cast<std::uint32_t>(rings.size() - 1) * stride;
            const std::uint32_t ci = static_cast<std::uint32_t>(verts.size());
            addVertex(rL.center, {0, 1, 0}, {0.5f, 0.5f}, rL.bone, rL.bone, 1.0f);
            for (std::uint32_t i = 0; i < segs; ++i) {
                indices.insert(indices.end(), {ci, rowStart + i, rowStart + i + 1});
            }
        }
    }

    // Smooth UV-ellipsoid bound to one bone (pauldrons, head, chest armor dome, kneepads, eyes)
    void addEllipsoid(const Vec3& center, const Vec3& radii, std::uint32_t bone, std::uint32_t segs = 18, std::uint32_t stacks = 12, const Vec3& rotDeg = {}) {
        const Mat4 rot = Mat4::rotateEulerXYZ(rotDeg);
        auto xform = [&](const Vec3& v) -> Vec3 {
            return {
                rot.at(0, 0) * v.x + rot.at(1, 0) * v.y + rot.at(2, 0) * v.z,
                rot.at(0, 1) * v.x + rot.at(1, 1) * v.y + rot.at(2, 1) * v.z,
                rot.at(0, 2) * v.x + rot.at(1, 2) * v.y + rot.at(2, 2) * v.z,
            };
        };
        const std::uint32_t base = static_cast<std::uint32_t>(verts.size());
        for (std::uint32_t y = 0; y <= stacks; ++y) {
            const float v = static_cast<float>(y) / static_cast<float>(stacks);
            const float phi = v * kPi;
            for (std::uint32_t x = 0; x <= segs; ++x) {
                const float u = static_cast<float>(x) / static_cast<float>(segs);
                const float theta = u * 2.0f * kPi;
                const Vec3 unit{std::sin(phi) * std::cos(theta), std::cos(phi), std::sin(phi) * std::sin(theta)};
                const Vec3 localP{unit.x * radii.x, unit.y * radii.y, unit.z * radii.z};
                const Vec3 localN = normalize({unit.x / std::max(0.005f, radii.x), unit.y / std::max(0.005f, radii.y), unit.z / std::max(0.005f, radii.z)});
                addVertex(center + xform(localP), xform(localN), {u, v}, bone, bone, 1.0f);
            }
        }
        const std::uint32_t stride = segs + 1;
        for (std::uint32_t y = 0; y < stacks; ++y) {
            for (std::uint32_t x = 0; x < segs; ++x) {
                const std::uint32_t a = base + y * stride + x;
                const std::uint32_t b = a + stride;
                indices.insert(indices.end(), {a, b, a + 1, a + 1, b, b + 1});
            }
        }
    }

    // Curved ribbon strip for flowing cape, waist sashes, and iconic twin Phoenix Feather Plumes (雉鸡翎)
    void addCurvedRibbon(
        const std::vector<std::tuple<Vec3, float, std::uint32_t>>& spinePoints, // center, halfWidth, bone
        float curveBackDrop = 0.0f,
        float thickness = 0.012f
    ) {
        if (spinePoints.size() < 2) return;
        const std::uint32_t base = static_cast<std::uint32_t>(verts.size());
        constexpr std::uint32_t cols = 6;
        for (std::size_t r = 0; r < spinePoints.size(); ++r) {
            const auto& [center, halfW, bone] = spinePoints[r];
            const float v = static_cast<float>(r) / static_cast<float>(spinePoints.size() - 1);
            const std::uint32_t bNext = (r + 1 < spinePoints.size()) ? std::get<2>(spinePoints[r + 1]) : bone;
            for (std::uint32_t c = 0; c <= cols; ++c) {
                const float u = static_cast<float>(c) / static_cast<float>(cols);
                const float xOff = (u * 2.0f - 1.0f) * halfW;
                const float archZ = -std::abs(u * 2.0f - 1.0f) * curveBackDrop - thickness * 0.5f;
                const float w0 = (bNext != bone) ? 0.65f : 1.0f;
                addVertex({center.x + xOff, center.y, center.z + archZ}, {0, 0.1f, -1}, {u, v}, bone, bNext, w0);
            }
        }
        const std::uint32_t stride = cols + 1;
        for (std::size_t r = 0; r + 1 < spinePoints.size(); ++r) {
            for (std::uint32_t c = 0; c < cols; ++c) {
                const std::uint32_t a = base + static_cast<std::uint32_t>(r) * stride + c;
                const std::uint32_t b = a + 1;
                const std::uint32_t d = a + stride;
                const std::uint32_t e = d + 1;
                indices.insert(indices.end(), {a, d, e, a, e, b});
            }
        }
    }

    // Flared armor spike / horn / coronet wing
    void addTaperedSpike(const Vec3& basePos, const Vec3& tipPos, float rBase, float rTip, std::uint32_t bone, std::uint32_t segs = 10) {
        const Vec3 dir = tipPos - basePos;
        const float len = length(dir);
        if (len < 1e-4f) return;
        const Vec3 axis = dir * (1.0f / len);
        const Vec3 ref = (std::abs(axis.y) < 0.9f) ? Vec3{0, 1, 0} : Vec3{1, 0, 0};
        const Vec3 right = normalize(cross(axis, ref));
        const Vec3 fwd = normalize(cross(right, axis));

        const std::uint32_t start = static_cast<std::uint32_t>(verts.size());
        constexpr int rings = 4;
        for (int r = 0; r <= rings; ++r) {
            const float t = static_cast<float>(r) / static_cast<float>(rings);
            const Vec3 c = lerp(basePos, tipPos, t);
            const float rad = std::lerp(rBase, rTip, t);
            for (std::uint32_t i = 0; i <= segs; ++i) {
                const float ang = (static_cast<float>(i) / static_cast<float>(segs)) * 2.0f * kPi;
                const Vec3 radial = right * std::cos(ang) + fwd * std::sin(ang);
                addVertex(c + radial * rad, radial, {static_cast<float>(i) / segs, t}, bone, bone, 1.0f);
            }
        }
        const std::uint32_t stride = segs + 1;
        for (int r = 0; r < rings; ++r) {
            for (std::uint32_t i = 0; i < segs; ++i) {
                const std::uint32_t a = start + static_cast<std::uint32_t>(r) * stride + i;
                const std::uint32_t b = a + stride;
                indices.insert(indices.end(), {a, b, b + 1, a, b + 1, a + 1});
            }
        }
    }

    // Layered waist tasset skirt plate (armored fauld panel)
    void addTassetPlate(const Vec3& topCenter, float topW, float botW, float height, float angleOutDeg, float yawDeg, std::uint32_t bone) {
        const Mat4 rot = Mat4::rotate(radians(yawDeg), {0, 1, 0}) * Mat4::rotate(radians(angleOutDeg), {1, 0, 0});
        auto xf = [&](const Vec3& v) -> Vec3 {
            return {
                rot.at(0, 0) * v.x + rot.at(1, 0) * v.y + rot.at(2, 0) * v.z,
                rot.at(0, 1) * v.x + rot.at(1, 1) * v.y + rot.at(2, 1) * v.z,
                rot.at(0, 2) * v.x + rot.at(1, 2) * v.y + rot.at(2, 2) * v.z,
            };
        };
        const Vec3 n = xf({0, 0, 1});
        const std::uint32_t b = static_cast<std::uint32_t>(verts.size());
        addVertex(topCenter + xf({-topW, 0.0f, 0.0f}), n, {0, 0}, bone, wuxia_bone::Pelvis, 0.72f);
        addVertex(topCenter + xf({ topW, 0.0f, 0.0f}), n, {1, 0}, bone, wuxia_bone::Pelvis, 0.72f);
        addVertex(topCenter + xf({ botW, -height, 0.0f}), n, {1, 1}, bone, wuxia_bone::Pelvis, 0.50f);
        addVertex(topCenter + xf({-botW, -height, 0.0f}), n, {0, 1}, bone, wuxia_bone::Pelvis, 0.50f);
        indices.insert(indices.end(), {b, b + 2, b + 3, b, b + 1, b + 2});
    }
};

// Procedural 512x512 Chinese Ming Lamellar Scale-Armor PBR Texture Trio
struct CharacterTextureSet {
    TextureId albedo = kInvalidAssetId;
    TextureId normal = kInvalidAssetId;
    TextureId mr     = kInvalidAssetId; // G = roughness, B = metallic
};

inline CharacterTextureSet createLamellarArmorTextures(
    AssetManager& assets,
    std::array<std::uint8_t, 3> darkCol,
    std::array<std::uint8_t, 3> brightCol,
    std::uint8_t baseRoughByte,
    std::uint8_t baseMetalByte
) {
    constexpr std::uint32_t sz = 256;
    std::vector<std::uint8_t> alb(sz * sz * 4), nrm(sz * sz * 4), mr(sz * sz * 4);
    auto scaleHeight = [](std::uint32_t x, std::uint32_t y) noexcept -> float {
        const float cellW = 16.0f, cellH = 18.0f;
        const int row = static_cast<int>(y / cellH);
        const float fx = std::fmod(static_cast<float>(x) + ((row & 1) ? cellW * 0.5f : 0.0f), cellW) / cellW;
        const float fy = std::fmod(static_cast<float>(y), cellH) / cellH;
        const float dx = fx - 0.5f;
        const float arch = std::max(0.0f, 1.0f - dx * dx * 3.2f);
        const float lt = std::clamp(fy / 0.22f, 0.0f, 1.0f);
        const float lip = (lt * lt * (3.0f - 2.0f * lt)) * (1.0f - 0.35f * fy);
        const float seam = (fx < 0.07f || fx > 0.93f || fy < 0.08f) ? 0.15f : 1.0f;
        return arch * lip * seam;
    };

    for (std::uint32_t y = 0; y < sz; ++y) {
        for (std::uint32_t x = 0; x < sz; ++x) {
            const float h  = scaleHeight(x, y);
            const float hL = scaleHeight((x + sz - 1) % sz, y);
            const float hR = scaleHeight((x + 1) % sz, y);
            const float hD = scaleHeight(x, (y + sz - 1) % sz);
            const float hU = scaleHeight(x, (y + 1) % sz);
            const Vec3 n = normalize({(hL - hR) * 3.8f, (hD - hU) * 3.8f, 1.0f});

            const std::size_t off = (static_cast<std::size_t>(y) * sz + x) * 4;
            for (int c = 0; c < 3; ++c) {
                const float v = static_cast<float>(darkCol[c]) * (1.0f - h) + static_cast<float>(brightCol[c]) * h;
                alb[off + c] = static_cast<std::uint8_t>(std::clamp(v, 0.0f, 255.0f));
            }
            alb[off + 3] = 255;

            nrm[off + 0] = static_cast<std::uint8_t>(std::clamp((n.x * 0.5f + 0.5f) * 255.0f, 0.0f, 255.0f));
            nrm[off + 1] = static_cast<std::uint8_t>(std::clamp((n.y * 0.5f + 0.5f) * 255.0f, 0.0f, 255.0f));
            nrm[off + 2] = static_cast<std::uint8_t>(std::clamp((n.z * 0.5f + 0.5f) * 255.0f, 0.0f, 255.0f));
            nrm[off + 3] = 255;

            const float rough = std::clamp((static_cast<float>(baseRoughByte) / 255.0f) + (1.0f - h) * 0.35f, 0.14f, 0.95f);
            const float metal = std::clamp((static_cast<float>(baseMetalByte) / 255.0f) * (0.45f + 0.55f * h), 0.0f, 1.0f);
            mr[off + 0] = 255;
            mr[off + 1] = static_cast<std::uint8_t>(rough * 255.0f);
            mr[off + 2] = static_cast<std::uint8_t>(metal * 255.0f);
            mr[off + 3] = 255;
        }
    }

    return {
        .albedo = assets.registerRawTexture(sz, sz, alb, true),
        .normal = assets.registerRawTexture(sz, sz, nrm, false),
        .mr     = assets.registerRawTexture(sz, sz, mr, false),
    };
}

inline CharacterTextureSet createBrocadeSilkTextures(
    AssetManager& assets,
    std::array<std::uint8_t, 3> clothCol,
    std::array<std::uint8_t, 3> trimCol
) {
    constexpr std::uint32_t sz = 256;
    std::vector<std::uint8_t> alb(sz * sz * 4), nrm(sz * sz * 4);
    for (std::uint32_t y = 0; y < sz; ++y) {
        for (std::uint32_t x = 0; x < sz; ++x) {
            const float u = static_cast<float>(x) / static_cast<float>(sz);
            const float v = static_cast<float>(y) / static_cast<float>(sz);
            const float weave = 0.5f + 0.5f * std::sin(u * 120.0f) * std::cos(v * 120.0f);
            const float cloudPattern = std::pow(std::abs(std::sin(u * 12.566f + std::sin(v * 6.283f) * 1.4f)), 6.0f);
            const float goldTrim = (v > 0.86f || std::abs(u - 0.5f) > 0.44f) ? 0.9f : cloudPattern * 0.45f;
            const std::size_t off = (static_cast<std::size_t>(y) * sz + x) * 4;
            for (int c = 0; c < 3; ++c) {
                const float base = static_cast<float>(clothCol[c]) * (0.85f + 0.15f * weave);
                const float val = base * (1.0f - goldTrim) + static_cast<float>(trimCol[c]) * goldTrim;
                alb[off + c] = static_cast<std::uint8_t>(std::clamp(val, 0.0f, 255.0f));
            }
            alb[off + 3] = 255;
            nrm[off + 0] = static_cast<std::uint8_t>(128.0f + std::cos(u * 120.0f) * 24.0f);
            nrm[off + 1] = static_cast<std::uint8_t>(128.0f + std::sin(v * 120.0f) * 24.0f);
            nrm[off + 2] = 250;
            nrm[off + 3] = 255;
        }
    }
    return {
        .albedo = assets.registerRawTexture(sz, sz, alb, true),
        .normal = assets.registerRawTexture(sz, sz, nrm, false),
        .mr     = assets.whiteLinearTexture(),
    };
}

} // namespace detail

// Pure-CPU 26-bone Wuxia Humanoid Skeleton + ALL 18 Choreographed Martial Arts Clips
// (callable headlessly in vge_wow_test without a Vulkan device!)
inline Skeleton buildWuxiaHumanoidSkeleton(std::string name = "WuxiaRig", float bodyScale = 1.0f) {
    Skeleton skel;
    skel.name = std::move(name);
    skel.mode = SkinningMode::GltfInverseBind;

    struct BoneDef { const char* name; std::int32_t parent; Vec3 modelPos; };
    const std::array<BoneDef, wuxia_bone::Count> kDefs{{
        {"Root",       -1, { 0.00f, 0.00f,  0.00f}},
        {"Pelvis",      0, { 0.00f, 0.94f,  0.00f}},
        {"SpineLower",  1, { 0.00f, 1.08f,  0.00f}},
        {"SpineUpper",  2, { 0.00f, 1.24f,  0.01f}},
        {"Chest",       3, { 0.00f, 1.40f,  0.01f}},
        {"Neck",        4, { 0.00f, 1.54f,  0.00f}},
        {"Head",        5, { 0.00f, 1.66f,  0.01f}},
        {"ShoulderL",   4, { 0.14f, 1.45f,  0.00f}},
        {"UpperArmL",   7, { 0.25f, 1.43f,  0.00f}},
        {"ForeArmL",    8, { 0.44f, 1.22f,  0.04f}},
        {"HandL",       9, { 0.56f, 1.02f,  0.14f}},
        {"ShoulderR",   4, {-0.14f, 1.45f,  0.00f}},
        {"UpperArmR",  11, {-0.25f, 1.43f,  0.00f}},
        {"ForeArmR",   12, {-0.44f, 1.22f,  0.06f}},
        {"HandR",      13, {-0.54f, 1.02f,  0.18f}},
        {"ThighL",      1, { 0.11f, 0.92f,  0.00f}},
        {"ShinL",      15, { 0.12f, 0.50f,  0.01f}},
        {"FootL",      16, { 0.12f, 0.08f,  0.00f}},
        {"ThighR",      1, {-0.11f, 0.92f,  0.00f}},
        {"ShinR",      18, {-0.12f, 0.50f,  0.01f}},
        {"FootR",      19, {-0.12f, 0.08f,  0.00f}},
        {"CapeUpper",   4, { 0.00f, 1.44f, -0.13f}},
        {"CapeMid",    21, { 0.00f, 1.05f, -0.20f}},
        {"CapeLower",  22, { 0.00f, 0.58f, -0.26f}},
        {"PlumeL",      6, { 0.08f, 1.88f, -0.04f}},
        {"PlumeR",      6, {-0.08f, 1.88f, -0.04f}},
    }};

    skel.bones.resize(wuxia_bone::Count);
    skel.skinJoints.resize(wuxia_bone::Count);
    skel.inverseBindMatrices.resize(wuxia_bone::Count);
    std::array<Vec3, wuxia_bone::Count> restLocal{};

    for (std::uint32_t i = 0; i < wuxia_bone::Count; ++i) {
        const Vec3 wp = kDefs[i].modelPos * bodyScale;
        const Vec3 parentWp = (kDefs[i].parent >= 0) ? (kDefs[kDefs[i].parent].modelPos * bodyScale) : Vec3{};
        restLocal[i] = wp - parentWp;
        skel.bones[i] = Bone{
            .name = kDefs[i].name,
            .parentIndex = kDefs[i].parent,
            .restTranslation = restLocal[i],
            .restRotation = Quat::identity(),
            .restScale = {1, 1, 1},
            .inverseBindMatrix = Mat4::translate(-wp),
        };
        skel.skinJoints[i] = i;
        skel.inverseBindMatrices[i] = Mat4::translate(-wp);
    }

    using namespace wuxia_bone;
    using namespace detail;

    // 1. Stand (1.8s breathing + poised combat-ready Wukong stance)
    {
        auto c = makeClip("Stand", 1.8f);
        addPosKey(c, Pelvis, 0.0f, restLocal[Pelvis], {0, -0.02f * bodyScale, 0});
        addPosKey(c, Pelvis, 0.9f, restLocal[Pelvis], {0,  0.02f * bodyScale, 0});
        addPosKey(c, Pelvis, 1.8f, restLocal[Pelvis], {0, -0.02f * bodyScale, 0});
        addRotKey(c, SpineUpper, 0.0f, 4, -8, 0); addRotKey(c, SpineUpper, 0.9f, 1, -6, 0); addRotKey(c, SpineUpper, 1.8f, 4, -8, 0);
        addRotKey(c, Head, 0.0f, -2, 8, 0); addRotKey(c, Head, 0.9f, 0, 6, 0); addRotKey(c, Head, 1.8f, -2, 8, 0);
        addRotKey(c, UpperArmR, 0.0f, -22, 0, 12); addRotKey(c, UpperArmR, 0.9f, -18, 0, 14); addRotKey(c, UpperArmR, 1.8f, -22, 0, 12);
        addRotKey(c, ForeArmR, 0.0f, -48, 0, 0); addRotKey(c, ForeArmR, 1.8f, -48, 0, 0);
        addRotKey(c, UpperArmL, 0.0f, -12, 0, -16); addRotKey(c, UpperArmL, 0.9f, -8, 0, -14); addRotKey(c, UpperArmL, 1.8f, -12, 0, -16);
        addRotKey(c, ForeArmL, 0.0f, -32, 0, 0); addRotKey(c, ForeArmL, 1.8f, -32, 0, 0);
        addRotKey(c, ThighL, 0.0f, -8, 6, 0); addRotKey(c, ShinL, 0.0f, 14, 0, 0);
        addRotKey(c, ThighR, 0.0f, 6, -8, 0); addRotKey(c, ShinR, 0.0f, 10, 0, 0);
        skel.clips.push_back(std::move(c));
    }

    // 2. Walk (0.95s heroic martial stride)
    {
        auto c = makeClip("Walk", 0.95f);
        for (int s = 0; s <= 4; ++s) {
            const float t = (static_cast<float>(s) / 4.0f) * 0.95f;
            const float ph = (static_cast<float>(s) / 4.0f) * 2.0f * kPi;
            const float swing = std::sin(ph);
            const float bob = std::abs(std::cos(ph)) * 0.04f * bodyScale;
            addPosKey(c, Pelvis, t, restLocal[Pelvis], {0, bob - 0.02f * bodyScale, 0});
            addRotKey(c, Pelvis, t, 4, swing * 8.0f, 0);
            addRotKey(c, SpineUpper, t, 5, -swing * 10.0f, 0);
            addRotKey(c, ThighL, t, swing * 26.0f, 0, 0);
            addRotKey(c, ShinL,  t, std::max(0.0f, -swing) * 34.0f + 8.0f, 0, 0);
            addRotKey(c, ThighR, t, -swing * 26.0f, 0, 0);
            addRotKey(c, ShinR,  t, std::max(0.0f, swing) * 34.0f + 8.0f, 0, 0);
            addRotKey(c, UpperArmL, t, -swing * 22.0f, 0, -14);
            addRotKey(c, UpperArmR, t, swing * 12.0f - 18.0f, 0, 14);
            addRotKey(c, ForeArmR, t, -42, 0, 0);
        }
        skel.clips.push_back(std::move(c));
    }

    // 3. Run (0.60s dynamic Wukong sprint — leaned forward, weapon trailing!)
    {
        auto c = makeClip("Run", 0.60f);
        for (int s = 0; s <= 4; ++s) {
            const float t = (static_cast<float>(s) / 4.0f) * 0.60f;
            const float ph = (static_cast<float>(s) / 4.0f) * 2.0f * kPi;
            const float sw = std::sin(ph);
            const float bob = std::abs(std::cos(ph)) * 0.08f * bodyScale;
            addPosKey(c, Pelvis, t, restLocal[Pelvis], {0, bob - 0.05f * bodyScale, 0});
            addRotKey(c, Pelvis, t, 14, sw * 12.0f, 0);
            addRotKey(c, SpineUpper, t, 16, -sw * 14.0f, 0);
            addRotKey(c, Head, t, -20, sw * 6.0f, 0);
            addRotKey(c, ThighL, t, sw * 46.0f, 0, 0);
            addRotKey(c, ShinL,  t, std::max(0.0f, -sw) * 62.0f + 16.0f, 0, 0);
            addRotKey(c, ThighR, t, -sw * 46.0f, 0, 0);
            addRotKey(c, ShinR,  t, std::max(0.0f, sw) * 62.0f + 16.0f, 0, 0);
            addRotKey(c, UpperArmL, t, -sw * 38.0f + 12.0f, 0, -22);
            addRotKey(c, ForeArmL,  t, -48, 0, 0);
            addRotKey(c, UpperArmR, t, 38.0f, 0, 26.0f); // Trails staff heroically behind!
            addRotKey(c, ForeArmR,  t, -26.0f, 0, 0);
        }
        skel.clips.push_back(std::move(c));
    }

    // 4. Jump (0.75s dynamic knee tuck)
    {
        auto c = makeClip("Jump", 0.75f);
        addRotKey(c, SpineUpper, 0.0f, 12, 0, 0); addRotKey(c, SpineUpper, 0.35f, -6, 0, 0); addRotKey(c, SpineUpper, 0.75f, 10, 0, 0);
        addRotKey(c, ThighL, 0.0f, -42, 0, 0); addRotKey(c, ShinL, 0.0f, 65, 0, 0);
        addRotKey(c, ThighR, 0.0f, -20, 0, 0); addRotKey(c, ShinR, 0.0f, 45, 0, 0);
        addRotKey(c, UpperArmR, 0.0f, -55, 0, 32); addRotKey(c, UpperArmL, 0.0f, -45, 0, -32);
        skel.clips.push_back(std::move(c));
    }

    // 5. Attack_Light1 (0.44s horizontal right-to-left cleave)
    {
        auto c = makeClip("Attack_Light1", 0.44f);
        addRotKey(c, Pelvis, 0.0f, 8, -32, 0); addRotKey(c, Pelvis, 0.14f, 12, 34, 0); addRotKey(c, Pelvis, 0.44f, 6, 18, 0);
        addRotKey(c, SpineUpper, 0.0f, 10, -40, 0); addRotKey(c, SpineUpper, 0.16f, 16, 46, 0); addRotKey(c, SpineUpper, 0.44f, 8, 22, 0);
        addRotKey(c, UpperArmR, 0.0f, -45, -35, 62); addRotKey(c, UpperArmR, 0.16f, -68, 52, -18); addRotKey(c, UpperArmR, 0.44f, -35, 25, 0);
        addRotKey(c, ForeArmR, 0.0f, -62, 0, 0); addRotKey(c, ForeArmR, 0.16f, -18, 0, 0); addRotKey(c, ForeArmR, 0.44f, -42, 0, 0);
        addRotKey(c, UpperArmL, 0.0f, -15, 0, -35); addRotKey(c, UpperArmL, 0.16f, 22, 0, -45);
        addRotKey(c, ThighL, 0.0f, -18, 0, 0); addRotKey(c, ThighL, 0.16f, -36, 0, 0); addRotKey(c, ShinL, 0.16f, 38, 0, 0);
        addRotKey(c, ThighR, 0.16f, 24, 0, 0);
        skel.clips.push_back(std::move(c));
    }

    // 6. Attack_Light2 (0.44s reverse left-to-right cross slash)
    {
        auto c = makeClip("Attack_Light2", 0.44f);
        addRotKey(c, Pelvis, 0.0f, 10, 36, 0); addRotKey(c, Pelvis, 0.15f, 14, -38, 0); addRotKey(c, Pelvis, 0.44f, 6, -18, 0);
        addRotKey(c, SpineUpper, 0.0f, 12, 48, 0); addRotKey(c, SpineUpper, 0.16f, 18, -50, 0); addRotKey(c, SpineUpper, 0.44f, 6, -20, 0);
        addRotKey(c, UpperArmR, 0.0f, -72, 62, -25); addRotKey(c, UpperArmR, 0.16f, -52, -55, 68); addRotKey(c, UpperArmR, 0.44f, -24, -18, 25);
        addRotKey(c, ForeArmR, 0.0f, -30, 0, 0); addRotKey(c, ForeArmR, 0.16f, -16, 0, 0);
        addRotKey(c, ThighR, 0.16f, -32, 0, 0); addRotKey(c, ShinR, 0.16f, 34, 0, 0);
        skel.clips.push_back(std::move(c));
    }

    // 7. Attack_Light3 (0.48s 360-degree spinning whirl strike!)
    {
        auto c = makeClip("Attack_Light3", 0.48f);
        addRotKey(c, Root, 0.0f, 0, 0, 0); addRotKey(c, Root, 0.24f, 0, 180, 0); addRotKey(c, Root, 0.48f, 0, 360, 0);
        addRotKey(c, SpineUpper, 0.0f, 18, -20, 0); addRotKey(c, SpineUpper, 0.24f, 22, 0, 0); addRotKey(c, SpineUpper, 0.48f, 10, 0, 0);
        addRotKey(c, UpperArmR, 0.0f, -85, 0, 75); addRotKey(c, UpperArmR, 0.24f, -88, 0, 82); addRotKey(c, UpperArmR, 0.48f, -35, 0, 18);
        addRotKey(c, UpperArmL, 0.0f, -35, 0, -58); addRotKey(c, UpperArmL, 0.48f, -15, 0, -22);
        addPosKey(c, Pelvis, 0.0f, restLocal[Pelvis], {0, -0.06f * bodyScale, 0});
        addPosKey(c, Pelvis, 0.24f, restLocal[Pelvis], {0, 0.08f * bodyScale, 0});
        addPosKey(c, Pelvis, 0.48f, restLocal[Pelvis], {0, -0.04f * bodyScale, 0});
        skel.clips.push_back(std::move(c));
    }

    // 8. Attack_Light4 (0.50s rising twin dragon uppercut)
    {
        auto c = makeClip("Attack_Light4", 0.50f);
        addPosKey(c, Pelvis, 0.0f, restLocal[Pelvis], {0, -0.14f * bodyScale, 0});
        addPosKey(c, Pelvis, 0.22f, restLocal[Pelvis], {0, 0.10f * bodyScale, 0});
        addPosKey(c, Pelvis, 0.50f, restLocal[Pelvis], {0, -0.02f * bodyScale, 0});
        addRotKey(c, SpineUpper, 0.0f, 24, -22, 0); addRotKey(c, SpineUpper, 0.22f, -22, 24, 0); addRotKey(c, SpineUpper, 0.50f, 6, 0, 0);
        addRotKey(c, UpperArmR, 0.0f, 25, 0, 28); addRotKey(c, UpperArmR, 0.24f, -148, 12, 16); addRotKey(c, UpperArmR, 0.50f, -45, 0, 12);
        addRotKey(c, UpperArmL, 0.0f, 15, 0, -24); addRotKey(c, UpperArmL, 0.24f, -135, -12, -14);
        skel.clips.push_back(std::move(c));
    }

    // 9. Attack_Light5 (0.62s airborne leap -> devastating overhead slam!)
    {
        auto c = makeClip("Attack_Light5", 0.62f);
        addPosKey(c, Pelvis, 0.0f, restLocal[Pelvis], {0, -0.10f * bodyScale, 0});
        addPosKey(c, Pelvis, 0.20f, restLocal[Pelvis], {0,  0.42f * bodyScale, 0});
        addPosKey(c, Pelvis, 0.36f, restLocal[Pelvis], {0, -0.22f * bodyScale, 0});
        addPosKey(c, Pelvis, 0.62f, restLocal[Pelvis], {0, -0.04f * bodyScale, 0});
        addRotKey(c, SpineUpper, 0.0f, -25, 0, 0); addRotKey(c, SpineUpper, 0.20f, -35, 0, 0); addRotKey(c, SpineUpper, 0.36f, 44, 0, 0); addRotKey(c, SpineUpper, 0.62f, 12, 0, 0);
        addRotKey(c, UpperArmR, 0.0f, -155, 0, 18); addRotKey(c, UpperArmR, 0.20f, -168, 0, 14); addRotKey(c, UpperArmR, 0.36f, -38, 0, 8);
        addRotKey(c, UpperArmL, 0.20f, -158, 0, -14); addRotKey(c, UpperArmL, 0.36f, -36, 0, -8);
        addRotKey(c, ThighL, 0.20f, -55, 0, 0); addRotKey(c, ShinL, 0.20f, 80, 0, 0);
        addRotKey(c, ThighL, 0.36f, -58, 0, 0); addRotKey(c, ShinL, 0.36f, 75, 0, 0);
        skel.clips.push_back(std::move(c));
    }

    // 10. Attack_Heavy_Smash (0.68s iconic Wukong coiled overhead smash!)
    {
        auto c = makeClip("Attack_Heavy_Smash", 0.68f);
        addPosKey(c, Pelvis, 0.0f, restLocal[Pelvis], {0, 0.0f, 0});
        addPosKey(c, Pelvis, 0.24f, restLocal[Pelvis], {0, 0.28f * bodyScale, 0});
        addPosKey(c, Pelvis, 0.40f, restLocal[Pelvis], {0, -0.26f * bodyScale, 0});
        addPosKey(c, Pelvis, 0.68f, restLocal[Pelvis], {0, -0.05f * bodyScale, 0});
        addRotKey(c, SpineUpper, 0.0f, -18, 0, 0); addRotKey(c, SpineUpper, 0.24f, -42, 0, 0); addRotKey(c, SpineUpper, 0.40f, 48, 0, 0); addRotKey(c, SpineUpper, 0.68f, 12, 0, 0);
        addRotKey(c, UpperArmR, 0.24f, -172, 0, 12); addRotKey(c, UpperArmR, 0.40f, -34, 0, 6);
        addRotKey(c, UpperArmL, 0.24f, -166, 0, -12); addRotKey(c, UpperArmL, 0.40f, -34, 0, -6);
        skel.clips.push_back(std::move(c));
    }

    // 11. Attack_Heavy_Pillar (0.70s elevated 360° tempest slam)
    {
        auto c = makeClip("Attack_Heavy_Pillar", 0.70f);
        addPosKey(c, Pelvis, 0.0f, restLocal[Pelvis], {0, 0.35f * bodyScale, 0});
        addPosKey(c, Pelvis, 0.45f, restLocal[Pelvis], {0, -0.18f * bodyScale, 0});
        addRotKey(c, Root, 0.0f, 0, 0, 0); addRotKey(c, Root, 0.24f, 0, 180, 0); addRotKey(c, Root, 0.48f, 0, 360, 0);
        addRotKey(c, UpperArmR, 0.0f, -92, 0, 86); addRotKey(c, UpperArmR, 0.45f, -68, 0, 64);
        addRotKey(c, UpperArmL, 0.0f, -92, 0, -86); addRotKey(c, UpperArmL, 0.45f, -42, 0, -45);
        skel.clips.push_back(std::move(c));
    }

    // 12. Attack_Heavy_Thrust (0.60s coiled pull -> explosive lance lunge!)
    {
        auto c = makeClip("Attack_Heavy_Thrust", 0.60f);
        addPosKey(c, Pelvis, 0.0f, restLocal[Pelvis], {0, -0.12f * bodyScale, -0.16f * bodyScale});
        addPosKey(c, Pelvis, 0.24f, restLocal[Pelvis], {0, -0.10f * bodyScale,  0.24f * bodyScale});
        addPosKey(c, Pelvis, 0.60f, restLocal[Pelvis], {0,  0.0f, 0.0f});
        addRotKey(c, SpineUpper, 0.0f, 16, -42, 0); addRotKey(c, SpineUpper, 0.24f, 28, 12, 0); addRotKey(c, SpineUpper, 0.60f, 6, 0, 0);
        addRotKey(c, UpperArmR, 0.0f, 24, -18, 22); addRotKey(c, UpperArmR, 0.24f, -92, 0, 0); addRotKey(c, ForeArmR, 0.24f, -5, 0, 0);
        addRotKey(c, ThighL, 0.24f, -45, 0, 0); addRotKey(c, ThighR, 0.24f, 38, 0, 0);
        skel.clips.push_back(std::move(c));
    }

    // 13. Dodge_Roll (0.42s low athletic dash tuck)
    {
        auto c = makeClip("Dodge_Roll", 0.42f);
        addPosKey(c, Pelvis, 0.0f, restLocal[Pelvis], {0, -0.22f * bodyScale, 0});
        addPosKey(c, Pelvis, 0.21f, restLocal[Pelvis], {0, -0.28f * bodyScale, 0});
        addPosKey(c, Pelvis, 0.42f, restLocal[Pelvis], {0, -0.04f * bodyScale, 0});
        addRotKey(c, SpineUpper, 0.0f, 45, 0, 0); addRotKey(c, SpineUpper, 0.21f, 62, 18, 0); addRotKey(c, SpineUpper, 0.42f, 14, 0, 0);
        addRotKey(c, ThighL, 0.21f, -55, 0, 0); addRotKey(c, ShinL, 0.21f, 82, 0, 0);
        addRotKey(c, ThighR, 0.21f, 25, 0, 0); addRotKey(c, ShinR, 0.21f, 55, 0, 0);
        addRotKey(c, UpperArmR, 0.21f, 35, 0, 35); addRotKey(c, UpperArmL, 0.21f, -45, 0, -25);
        skel.clips.push_back(std::move(c));
    }

    // 14. Block_Guard (0.50s braced diagonal defensive guard)
    {
        auto c = makeClip("Block_Guard", 0.50f);
        addPosKey(c, Pelvis, 0.0f, restLocal[Pelvis], {0, -0.08f * bodyScale, 0});
        addRotKey(c, SpineUpper, 0.0f, 14, -22, 0);
        addRotKey(c, UpperArmR, 0.0f, -78, 36, 18); addRotKey(c, ForeArmR, 0.0f, -68, 0, 0);
        addRotKey(c, UpperArmL, 0.0f, -62, -26, -18); addRotKey(c, ForeArmL, 0.0f, -72, 0, 0);
        addRotKey(c, ThighL, 0.0f, -24, 0, 0); addRotKey(c, ShinL, 0.0f, 28, 0, 0);
        addRotKey(c, ThighR, 0.0f, 16, 0, 0);
        skel.clips.push_back(std::move(c));
    }

    // 15. Spell_Cast (0.55s Daoist left-hand seal thrust)
    {
        auto c = makeClip("Spell_Cast", 0.55f);
        addRotKey(c, SpineUpper, 0.0f, -6, 18, 0); addRotKey(c, SpineUpper, 0.22f, 14, -22, 0); addRotKey(c, SpineUpper, 0.55f, 4, 0, 0);
        addRotKey(c, UpperArmL, 0.0f, -45, 0, -22); addRotKey(c, UpperArmL, 0.22f, -94, 0, -6); addRotKey(c, UpperArmL, 0.55f, -22, 0, -14);
        addRotKey(c, UpperArmR, 0.22f, 22, 0, 28);
        skel.clips.push_back(std::move(c));
    }

    // 16. Hit_Flinch (0.32s chest recoil)
    {
        auto c = makeClip("Hit_Flinch", 0.32f);
        addRotKey(c, SpineUpper, 0.0f, -28, 12, -8); addRotKey(c, SpineUpper, 0.32f, 4, 0, 0);
        addRotKey(c, Head, 0.0f, -24, 0, 0); addRotKey(c, Head, 0.32f, 0, 0, 0);
        addRotKey(c, UpperArmL, 0.0f, -20, 0, -45); addRotKey(c, UpperArmR, 0.0f, -25, 0, 48);
        skel.clips.push_back(std::move(c));
    }

    // 17. Stagger_Kneel (1.20s broken-posture knee drop)
    {
        auto c = makeClip("Stagger_Kneel", 1.20f);
        addPosKey(c, Pelvis, 0.0f, restLocal[Pelvis], {0, -0.32f * bodyScale, 0});
        addRotKey(c, SpineUpper, 0.0f, 36, 0, 0);
        addRotKey(c, Head, 0.0f, 28, 0, 0);
        addRotKey(c, ThighL, 0.0f, -68, 0, 0); addRotKey(c, ShinL, 0.0f, 88, 0, 0);
        addRotKey(c, ThighR, 0.0f, 18, 0, 0); addRotKey(c, ShinR, 0.0f, 92, 0, 0);
        addRotKey(c, UpperArmR, 0.0f, 12, 0, 28); addRotKey(c, UpperArmL, 0.0f, 18, 0, -28);
        skel.clips.push_back(std::move(c));
    }

    // 18. Death_Fall (0.90s dramatic collapse)
    {
        auto c = makeClip("Death_Fall", 0.90f);
        addPosKey(c, Pelvis, 0.0f, restLocal[Pelvis], {0, 0, 0});
        addPosKey(c, Pelvis, 0.90f, restLocal[Pelvis], {0, -0.78f * bodyScale, -0.45f * bodyScale});
        addRotKey(c, Root, 0.0f, 0, 0, 0); addRotKey(c, Root, 0.90f, -86, 0, 0);
        addRotKey(c, UpperArmL, 0.90f, -32, 0, -68); addRotKey(c, UpperArmR, 0.90f, -24, 0, 62);
        skel.clips.push_back(std::move(c));
    }

    return skel;
}

enum class WuxiaArchetype : std::uint8_t {
    DestinedOne = 0, // 天命人 (齐天大圣)
    BlackWindBoss,   // 黑风大王 (妖王 Boss)
    TempleGuard,     // 黑风妖将
};

inline GltfAsset buildSculptedWuxiaCharacter(AssetManager& assets, WuxiaArchetype type, float bodyScale = 1.0f) {
    using namespace wuxia_bone;
    using namespace detail;

    const bool isHero = (type == WuxiaArchetype::DestinedOne);
    const bool isBoss = (type == WuxiaArchetype::BlackWindBoss);
    const std::string charName = isHero ? "Destined One [天命人]"
                               : isBoss ? "Black Wind Sovereign [黑风大王]"
                               : "Temple Guard [黑风妖将]";

    GltfAsset asset;
    asset.name = charName;
    Skeleton skel = buildWuxiaHumanoidSkeleton(charName + "_Rig", bodyScale);
    const SkeletonId skelId = assets.registerSkeleton(std::move(skel));
    asset.skeleton = skelId;
    asset.defaultClip = 0;

    // ---- Rich Procedural 256x256 Lamellar Armor & Brocade Silk Materials ----
    const auto armorTex = isHero
        ? createLamellarArmorTextures(assets, {48, 36, 20}, {168, 132, 62}, 86, 215)
        : isBoss
        ? createLamellarArmorTextures(assets, {18, 16, 20}, {68, 56, 52}, 78, 232)
        : createLamellarArmorTextures(assets, {36, 30, 24}, {112, 86, 56}, 96, 200);

    const auto silkTex = isHero
        ? createBrocadeSilkTextures(assets, {158, 26, 22}, {238, 188, 66})
        : isBoss
        ? createBrocadeSilkTextures(assets, {72, 12, 14}, {212, 124, 38})
        : createBrocadeSilkTextures(assets, {104, 24, 22}, {178, 134, 58});

    const auto armorMat = assets.createMaterial(charName + "_Armor", {
        .baseColorFactor = {1.0f, 1.0f, 1.0f, 1.0f},
        .metallicFactor = 1.0f, .roughnessFactor = 1.0f, .normalScale = 1.25f,
        .clearcoatFactor = isBoss ? 0.85f : 0.72f, .clearcoatRoughness = 0.14f, .rimStrength = 0.48f,
    }, armorTex.albedo, armorTex.normal, armorTex.mr);

    const auto goldMat = assets.createMaterial(charName + "_Gold", {
        .baseColorFactor = isBoss ? Vec4{0.82f, 0.56f, 0.24f, 1.0f} : Vec4{1.0f, 0.80f, 0.30f, 1.0f},
        .emissiveFactor = isHero ? Vec4{0.35f, 0.20f, 0.04f, 1.0f} : Vec4{0.0f, 0.0f, 0.0f, 1.0f},
        .metallicFactor = 0.96f, .roughnessFactor = 0.18f,
        .clearcoatFactor = 0.75f, .clearcoatRoughness = 0.08f, .rimStrength = 0.55f,
    });

    const auto silkMat = assets.createMaterial(charName + "_Silk", {
        .baseColorFactor = {1.0f, 1.0f, 1.0f, 1.0f},
        .metallicFactor = 0.12f, .roughnessFactor = 0.62f, .normalScale = 0.85f,
        .subsurfaceStrength = 0.42f, .rimStrength = 0.50f,
    }, silkTex.albedo, silkTex.normal);

    const auto skinMat = assets.createMaterial(charName + "_Skin", {
        .baseColorFactor = isHero ? Vec4{0.86f, 0.66f, 0.50f, 1.0f}
                         : isBoss ? Vec4{0.22f, 0.20f, 0.22f, 1.0f}
                         : Vec4{0.62f, 0.48f, 0.38f, 1.0f},
        .metallicFactor = 0.0f, .roughnessFactor = 0.52f,
        .subsurfaceStrength = 0.52f, .rimStrength = 0.36f,
    });

    const auto eyeMat = assets.createMaterial(charName + "_Eyes", {
        .baseColorFactor = isBoss ? Vec4{1.0f, 0.32f, 0.08f, 1.0f} : Vec4{1.0f, 0.84f, 0.28f, 1.0f},
        .emissiveFactor = isBoss ? Vec4{7.0f, 1.8f, 0.3f, 1.0f} : Vec4{3.2f, 2.2f, 0.5f, 1.0f},
        .roughnessFactor = 0.12f,
    });

    const auto darkUnderMat = assets.createMaterial(charName + "_Under", {
        .baseColorFactor = {0.10f, 0.10f, 0.12f, 1.0f},
        .metallicFactor = 0.22f, .roughnessFactor = 0.58f, .rimStrength = 0.32f,
    });

    const float s = bodyScale;
    const float wMul = isBoss ? 1.24f : 1.0f;

    // 1. Sculpted Armor Body (Cuirass, Pauldrons, Tassets, Vambraces, Greaves, Boots)
    SculptBuilder armorGeo;
    armorGeo.addLoft({
        {{0, 0.90f * s, 0}, 0.165f * s * wMul, 0.120f * s * wMul, Pelvis},
        {{0, 1.04f * s, 0}, 0.155f * s * wMul, 0.115f * s * wMul, SpineLower},
        {{0, 1.20f * s, 0.01f * s}, 0.175f * s * wMul, 0.130f * s * wMul, SpineUpper},
        {{0, 1.38f * s, 0.02f * s}, 0.225f * s * wMul, 0.152f * s * wMul, Chest},
        {{0, 1.48f * s, 0.01f * s}, 0.210f * s * wMul, 0.138f * s * wMul, Chest},
        {{0, 1.54f * s, 0}, 0.095f * s, 0.092f * s, Neck},
    }, 22, true, true, 1.6f);

    // Sculpted layered waist fauld tasset armor plates (8 panels around hips)
    for (int i = 0; i < 8; ++i) {
        const float yaw = static_cast<float>(i) * 45.0f;
        const float rad = radians(yaw);
        const Vec3 pos{std::sin(rad) * 0.175f * s * wMul, 0.96f * s, std::cos(rad) * 0.145f * s * wMul};
        armorGeo.addTassetPlate(pos, 0.072f * s * wMul, 0.092f * s * wMul, 0.34f * s, 14.0f, yaw, (i % 2 == 0) ? ThighL : ThighR);
    }

    // Arms (sculpted shoulder -> bicep -> elbow -> forearm vambrace)
    for (int side : {-1, 1}) {
        const float sx = static_cast<float>(side);
        const std::uint32_t uArm = (side > 0) ? UpperArmL : UpperArmR;
        const std::uint32_t fArm = (side > 0) ? ForeArmL  : ForeArmR;
        const std::uint32_t shld = (side > 0) ? ShoulderL : ShoulderR;

        // Massive ornate shoulder pauldron dome
        armorGeo.addEllipsoid({sx * 0.27f * s * wMul, 1.44f * s, 0.0f}, {0.135f * s * wMul, 0.105f * s * wMul, 0.135f * s * wMul}, shld, 18, 12, {0, 0, -sx * 24.0f});
        if (isBoss) {
            armorGeo.addTaperedSpike({sx * 0.30f * s * wMul, 1.49f * s, 0}, {sx * 0.44f * s * wMul, 1.68f * s, -0.05f * s}, 0.045f * s, 0.008f * s, shld, 10);
        }

        // Bicep & forearm
        armorGeo.addLoft({
            {{sx * 0.26f * s * wMul, 1.42f * s, 0.00f}, 0.068f * s * wMul, 0.068f * s * wMul, uArm},
            {{sx * 0.36f * s * wMul, 1.31f * s, 0.02f * s}, 0.062f * s * wMul, 0.062f * s * wMul, uArm},
            {{sx * 0.44f * s * wMul, 1.22f * s, 0.05f * s}, 0.056f * s * wMul, 0.056f * s * wMul, fArm},
            {{sx * 0.54f * s * wMul, 1.04f * s, 0.15f * s}, 0.046f * s * wMul, 0.046f * s * wMul, fArm},
        }, 16, true, true, 1.2f);
    }

    // Armored legs & tall war boots
    for (int side : {-1, 1}) {
        const float sx = static_cast<float>(side);
        const std::uint32_t th = (side > 0) ? ThighL : ThighR;
        const std::uint32_t sn = (side > 0) ? ShinL  : ShinR;
        const std::uint32_t ft = (side > 0) ? FootL  : FootR;

        armorGeo.addLoft({
            {{sx * 0.115f * s * wMul, 0.92f * s, 0.00f}, 0.098f * s * wMul, 0.102f * s * wMul, th},
            {{sx * 0.120f * s * wMul, 0.70f * s, 0.01f * s}, 0.088f * s * wMul, 0.092f * s * wMul, th},
            {{sx * 0.120f * s * wMul, 0.50f * s, 0.01f * s}, 0.070f * s * wMul, 0.074f * s * wMul, sn},
            {{sx * 0.120f * s * wMul, 0.28f * s, 0.00f}, 0.074f * s * wMul, 0.076f * s * wMul, sn},
            {{sx * 0.120f * s * wMul, 0.10f * s, 0.00f}, 0.058f * s * wMul, 0.064f * s * wMul, ft},
            {{sx * 0.120f * s * wMul, 0.008f * s, 0.00f}, 0.062f * s * wMul, 0.070f * s * wMul, ft},
        }, 16, true, true, 1.4f);
        // Sculpted upturned Chinese war boot sole flush with y = 0.000
        armorGeo.addEllipsoid({sx * 0.12f * s * wMul, 0.048f * s, 0.075f * s}, {0.065f * s * wMul, 0.048f * s, 0.125f * s}, ft, 14, 10);
        // Knee guard
        armorGeo.addEllipsoid({sx * 0.12f * s * wMul, 0.51f * s, 0.085f * s}, {0.062f * s, 0.068f * s, 0.042f * s}, sn, 12, 8);
    }

    // Helm / Demon Mask shell for Boss & Guard
    if (!isHero) {
        armorGeo.addEllipsoid({0.0f, 1.73f * s, -0.01f * s}, {0.135f * s * wMul, 0.145f * s * wMul, 0.145f * s * wMul}, Head, 20, 14);
        if (isBoss) {
            // Towering curved obsidian demon horns!
            armorGeo.addTaperedSpike({ 0.10f * s, 1.82f * s, 0.0f}, { 0.29f * s, 2.16f * s, -0.08f * s}, 0.045f * s, 0.008f * s, Head, 12);
            armorGeo.addTaperedSpike({-0.10f * s, 1.82f * s, 0.0f}, {-0.29f * s, 2.16f * s, -0.08f * s}, 0.045f * s, 0.008f * s, Head, 12);
        } else {
            // Guard helmet crest
            armorGeo.addTaperedSpike({0.0f, 1.86f * s, 0.0f}, {0.0f, 2.08f * s, -0.02f * s}, 0.032f * s, 0.005f * s, Head, 10);
        }
    }

    asset.nodes.push_back({
        .name = charName + "_Armor",
        .mesh = assets.createMesh(charName + "_ArmorMesh", std::move(armorGeo.verts), armorGeo.indices),
        .material = armorMat,
        .skeleton = skelId,
    });

    // 2. Sculpted Head, Neck & Hands (with subsurface skin scattering!)
    SculptBuilder skinGeo;
    skinGeo.addLoft({
        {{0, 1.50f * s, 0}, 0.068f * s, 0.068f * s, Neck},
        {{0, 1.60f * s, 0.005f * s}, 0.062f * s, 0.064f * s, Neck},
    }, 14, true, true);
    skinGeo.addEllipsoid({0.0f, 1.68f * s, 0.01f * s}, {0.105f * s, 0.132f * s, 0.118f * s}, Head, 20, 14);
    skinGeo.addEllipsoid({ 0.54f * s * wMul, 1.01f * s, 0.16f * s}, {0.048f * s, 0.052f * s, 0.062f * s}, HandL, 12, 10);
    skinGeo.addEllipsoid({-0.54f * s * wMul, 1.01f * s, 0.18f * s}, {0.048f * s, 0.052f * s, 0.062f * s}, HandR, 12, 10);
    asset.nodes.push_back({
        .name = charName + "_Skin",
        .mesh = assets.createMesh(charName + "_SkinMesh", std::move(skinGeo.verts), skinGeo.indices),
        .material = skinMat,
        .skeleton = skelId,
    });

    // 3. Glowing Intense Eyes (golden for Hero, molten crimson for Black Wind Sovereign!)
    SculptBuilder eyeGeo;
    eyeGeo.addEllipsoid({ 0.042f * s, 1.69f * s, 0.112f * s}, {0.018f * s, 0.010f * s, 0.012f * s}, Head, 10, 8);
    eyeGeo.addEllipsoid({-0.042f * s, 1.69f * s, 0.112f * s}, {0.018f * s, 0.010f * s, 0.012f * s}, Head, 10, 8);
    asset.nodes.push_back({
        .name = charName + "_Eyes",
        .mesh = assets.createMesh(charName + "_EyeMesh", std::move(eyeGeo.verts), eyeGeo.indices),
        .material = eyeMat,
        .skeleton = skelId,
    });

    // 4. Imperial Gold Trim, Belt Buckle, Chest Medallion & Wukong Phoenix-Wing Coronet (凤翅紫金冠)
    SculptBuilder goldGeo;
    // Ornate chest dragon-mirror medallion (护心镜)
    goldGeo.addEllipsoid({0.0f, 1.32f * s, 0.155f * s * wMul}, {0.105f * s, 0.095f * s, 0.032f * s}, Chest, 18, 12);
    // Heavy sculpted waist belt + buckle
    goldGeo.addLoft({
        {{0, 0.94f * s, 0}, 0.175f * s * wMul, 0.132f * s * wMul, Pelvis},
        {{0, 1.02f * s, 0}, 0.170f * s * wMul, 0.128f * s * wMul, Pelvis},
    }, 20, true, true);
    goldGeo.addEllipsoid({0.0f, 0.98f * s, 0.140f * s * wMul}, {0.068f * s, 0.052f * s, 0.025f * s}, Pelvis, 14, 10);

    // Shoulder gold rim rings & gauntlets
    for (int side : {-1, 1}) {
        const float sx = static_cast<float>(side);
        goldGeo.addEllipsoid({sx * 0.25f * s * wMul, 1.49f * s, 0.0f}, {0.082f * s * wMul, 0.042f * s, 0.082f * s * wMul}, (side > 0) ? ShoulderL : ShoulderR, 14, 8);
    }

    if (isHero) {
        // Golden Forehead Circlet (紧箍) + Phoenix-Wing Golden Coronet (凤翅紫金冠)
        goldGeo.addLoft({
            {{0, 1.74f * s, 0.01f * s}, 0.118f * s, 0.126f * s, Head},
            {{0, 1.785f * s, 0.01f * s}, 0.122f * s, 0.130f * s, Head},
        }, 22, false, false);
        goldGeo.addTaperedSpike({ 0.11f * s, 1.78f * s, 0.02f * s}, { 0.28f * s, 1.98f * s, -0.05f * s}, 0.026f * s, 0.005f * s, Head, 10);
        goldGeo.addTaperedSpike({-0.11f * s, 1.78f * s, 0.02f * s}, {-0.28f * s, 1.98f * s, -0.05f * s}, 0.026f * s, 0.005f * s, Head, 10);
        goldGeo.addEllipsoid({0.0f, 1.81f * s, 0.11f * s}, {0.036f * s, 0.052f * s, 0.022f * s}, Head, 12, 8);
    }
    asset.nodes.push_back({
        .name = charName + "_GoldTrim",
        .mesh = assets.createMesh(charName + "_GoldMesh", std::move(goldGeo.verts), goldGeo.indices),
        .material = goldMat,
        .skeleton = skelId,
    });

    // 5. Flowing Multi-Segment Crimson Brocade Cape & Iconic Wukong Twin Phoenix Plumes (雉鸡翎)
    SculptBuilder silkGeo;
    silkGeo.addCurvedRibbon({
        {{0.0f, 1.46f * s, -0.14f * s}, 0.22f * s * wMul, CapeUpper},
        {{0.0f, 1.24f * s, -0.18f * s}, 0.29f * s * wMul, CapeUpper},
        {{0.0f, 0.98f * s, -0.22f * s}, 0.36f * s * wMul, CapeMid},
        {{0.0f, 0.72f * s, -0.27f * s}, 0.42f * s * wMul, CapeMid},
        {{0.0f, 0.42f * s, -0.32f * s}, 0.48f * s * wMul, CapeLower},
        {{0.0f, 0.14f * s, -0.36f * s}, 0.52f * s * wMul, CapeLower},
    }, 0.08f * s, 0.015f * s);

    if (isHero) {
        // Iconic 1.4m sweeping golden-red Pheasant Feather Plumes (雉鸡翎) trailing from coronet!
        silkGeo.addCurvedRibbon({
            {{ 0.08f * s, 1.86f * s, -0.02f * s}, 0.026f * s, PlumeL},
            {{ 0.20f * s, 2.08f * s, -0.22f * s}, 0.032f * s, PlumeL},
            {{ 0.34f * s, 2.18f * s, -0.58f * s}, 0.028f * s, PlumeL},
            {{ 0.44f * s, 2.05f * s, -1.04f * s}, 0.018f * s, PlumeL},
            {{ 0.48f * s, 1.82f * s, -1.48f * s}, 0.008f * s, PlumeL},
        }, 0.01f * s, 0.01f * s);
        silkGeo.addCurvedRibbon({
            {{-0.08f * s, 1.86f * s, -0.02f * s}, 0.026f * s, PlumeR},
            {{-0.20f * s, 2.08f * s, -0.22f * s}, 0.032f * s, PlumeR},
            {{-0.34f * s, 2.18f * s, -0.58f * s}, 0.028f * s, PlumeR},
            {{-0.44f * s, 2.05f * s, -1.04f * s}, 0.018f * s, PlumeR},
            {{-0.48f * s, 1.82f * s, -1.48f * s}, 0.008f * s, PlumeR},
        }, 0.01f * s, 0.01f * s);
    }
    // Front crimson waist sash tabard
    silkGeo.addCurvedRibbon({
        {{0.0f, 0.94f * s,  0.14f * s * wMul}, 0.085f * s, Pelvis},
        {{0.0f, 0.68f * s,  0.17f * s * wMul}, 0.105f * s, Pelvis},
        {{0.0f, 0.42f * s,  0.19f * s * wMul}, 0.115f * s, Pelvis},
    }, -0.02f * s, 0.01f * s);
    asset.nodes.push_back({
        .name = charName + "_SilkCape",
        .mesh = assets.createMesh(charName + "_SilkMesh", std::move(silkGeo.verts), silkGeo.indices),
        .material = silkMat,
        .skeleton = skelId,
    });

    // 6. Dark Mane / Fur Collar framing shoulders (signature Wukong & Black Wind Boss silhouette!)
    SculptBuilder furGeo;
    furGeo.addEllipsoid({0.0f, 1.50f * s, -0.04f * s}, {0.265f * s * wMul, 0.072f * s, 0.195f * s * wMul}, Chest, 18, 10);
    if (isHero) {
        furGeo.addEllipsoid({0.0f, 1.72f * s, -0.06f * s}, {0.125f * s, 0.125f * s, 0.115f * s}, Head, 16, 12);
    }
    asset.nodes.push_back({
        .name = charName + "_FurCollar",
        .mesh = assets.createMesh(charName + "_FurMesh", std::move(furGeo.verts), furGeo.indices),
        .material = darkUnderMat,
        .skeleton = skelId,
    });

    return asset;
}

inline GltfAsset createDestinedOneCharacter(AssetManager& assets) {
    return buildSculptedWuxiaCharacter(assets, WuxiaArchetype::DestinedOne, 1.0f);
}

inline GltfAsset createBlackWindBossCharacter(AssetManager& assets) {
    return buildSculptedWuxiaCharacter(assets, WuxiaArchetype::BlackWindBoss, 1.38f);
}

inline GltfAsset createTempleGuardCharacter(AssetManager& assets) {
    return buildSculptedWuxiaCharacter(assets, WuxiaArchetype::TempleGuard, 1.06f);
}

// Boss Weapon: "黑风偃月刀" (Black Wind Crescent Glaive)
inline WuxiaWeaponAsset createBossCrescentGlaiveAsset(AssetManager& assets) {
    WuxiaWeaponAsset w;
    w.name = "Black Wind Glaive [黑风偃月刀]";
    w.hiltLocalPos = {0.0f, -0.95f, 0.0f};
    w.tipLocalPos  = {0.0f,  1.95f, 0.0f};

    const auto darkIron = assets.createMaterial("Glaive_Obsidian", {
        .baseColorFactor = {0.18f, 0.16f, 0.19f, 1.0f},
        .metallicFactor = 0.92f, .roughnessFactor = 0.24f,
        .clearcoatFactor = 0.8f, .clearcoatRoughness = 0.1f,
    });
    const auto magmaEdge = assets.createMaterial("Glaive_CrimsonEdge", {
        .baseColorFactor = {1.0f, 0.35f, 0.12f, 1.0f},
        .emissiveFactor = {4.2f, 0.85f, 0.20f, 1.0f},
        .metallicFactor = 0.85f, .roughnessFactor = 0.18f,
    });
    const auto gold = assets.createMaterial("Glaive_Gold", {
        .baseColorFactor = {0.95f, 0.72f, 0.26f, 1.0f},
        .metallicFactor = 0.94f, .roughnessFactor = 0.22f,
    });

    const auto shaft = assets.createCylinderMesh("Glaive_Shaft", 0.032f, 0.032f, 2.25f, 14);
    const auto cube  = assets.createCubeMesh("Glaive_Blade");
    w.parts.push_back({"Shaft", shaft, darkIron, {0, 0.15f, 0}, {}, {1, 1, 1}});
    w.parts.push_back({"Collar", assets.createCylinderMesh("Glaive_Collar", 0.068f, 0.056f, 0.16f, 14), gold, {0, 1.18f, 0}, {}, {1, 1, 1}});
    w.parts.push_back({"BladeCore", cube, darkIron, {0, 1.56f, 0.04f}, {0, 0, 0}, {0.035f, 0.82f, 0.18f}});
    w.parts.push_back({"BladeEdge", cube, magmaEdge, {0, 1.58f, 0.14f}, {0, 0, 0}, {0.018f, 0.78f, 0.055f}});
    w.parts.push_back({"Tip", assets.createCylinderMesh("Glaive_Tip", 0.095f, 0.005f, 0.28f, 4), magmaEdge, {0, 2.04f, 0.06f}, {}, {0.35f, 1.0f, 1.1f}});
    return w;
}

// Guard Weapon: "玄铁长枪" (Iron War Spear)
inline WuxiaWeaponAsset createGuardSpearAsset(AssetManager& assets) {
    WuxiaWeaponAsset w;
    w.name = "Iron War Spear [玄铁长枪]";
    w.hiltLocalPos = {0.0f, -0.8f, 0.0f};
    w.tipLocalPos  = {0.0f,  1.65f, 0.0f};

    const auto wood = assets.createMaterial("Spear_Wood", {.baseColorFactor = {0.26f, 0.14f, 0.10f, 1.0f}, .roughnessFactor = 0.62f});
    const auto steel = assets.createMaterial("Spear_Steel", {.baseColorFactor = {0.72f, 0.76f, 0.82f, 1.0f}, .metallicFactor = 0.94f, .roughnessFactor = 0.22f});
    const auto tassel = assets.createMaterial("Spear_Tassel", {.baseColorFactor = {0.82f, 0.14f, 0.12f, 1.0f}, .roughnessFactor = 0.75f});

    w.parts.push_back({"Shaft", assets.createCylinderMesh("Spear_Shaft", 0.022f, 0.022f, 2.25f, 12), wood, {0, 0.25f, 0}, {}, {1, 1, 1}});
    w.parts.push_back({"Tassel", assets.createCylinderMesh("Spear_Tassel", 0.065f, 0.028f, 0.22f, 10), tassel, {0, 1.32f, 0}, {}, {1, 1, 1}});
    w.parts.push_back({"Head", assets.createCylinderMesh("Spear_Head", 0.048f, 0.002f, 0.42f, 6), steel, {0, 1.58f, 0}, {}, {0.65f, 1.0f, 1.2f}});
    return w;
}

} // namespace vge
