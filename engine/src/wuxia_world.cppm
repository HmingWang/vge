export module vge:wuxia_world;

import std;
import :math;
import :asset;
import :physics;
import :wow_world;

export namespace vge {

struct WeaponPartDef {
    std::string name;
    MeshId mesh = kInvalidAssetId;
    MaterialId material = kInvalidAssetId;
    Vec3 localPos{};
    Vec3 localRotDeg{};
    Vec3 localScale{1.0f, 1.0f, 1.0f};
};

struct WuxiaWeaponAsset {
    std::string name;
    std::vector<WeaponPartDef> parts;
    Vec3 hiltLocalPos{0.0f, -0.55f, 0.0f};
    Vec3 tipLocalPos{0.0f, 1.25f, 0.0f};
};

namespace detail {

struct WuxiaGeoBuilder {
    std::vector<PBRVertex> verts;
    std::vector<std::uint32_t> indices;
    CollisionWorld* collision = nullptr;

    void addQuad(const Vec3& a, const Vec3& b, const Vec3& c, const Vec3& d, float uvScale = 1.0f, bool collide = true) {
        const Vec3 e1 = b - a;
        const Vec3 e2 = c - a;
        const float len = length(cross(e1, e2));
        const Vec3 n = (len > 1e-6f) ? normalize(cross(e1, e2)) : Vec3{0.0f, 1.0f, 0.0f};
        Vec3 t = (length(e1) > 1e-6f) ? normalize(e1) : Vec3{1.0f, 0.0f, 0.0f};
        const float w = std::max(0.25f, length(e1) * uvScale);
        const float h = std::max(0.25f, length(d - a) * uvScale);

        const std::uint32_t base = static_cast<std::uint32_t>(verts.size());
        verts.push_back({a, n, {0.0f, h}, {t, 1.0f}});
        verts.push_back({b, n, {w,    h}, {t, 1.0f}});
        verts.push_back({c, n, {w, 0.0f}, {t, 1.0f}});
        verts.push_back({d, n, {0.0f, 0.0f}, {t, 1.0f}});
        indices.insert(indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
        if (collide && collision) {
            collision->addTriangle(a, b, c);
            collision->addTriangle(a, c, d);
        }
    }

    void addBox(const Vec3& center, const Vec3& size, float uvScale = 0.25f, bool collide = true) {
        const float hx = size.x * 0.5f, hy = size.y * 0.5f, hz = size.z * 0.5f;
        const Vec3 p000{center.x - hx, center.y - hy, center.z - hz};
        const Vec3 p100{center.x + hx, center.y - hy, center.z - hz};
        const Vec3 p110{center.x + hx, center.y + hy, center.z - hz};
        const Vec3 p010{center.x - hx, center.y + hy, center.z - hz};
        const Vec3 p001{center.x - hx, center.y - hy, center.z + hz};
        const Vec3 p101{center.x + hx, center.y - hy, center.z + hz};
        const Vec3 p111{center.x + hx, center.y + hy, center.z + hz};
        const Vec3 p011{center.x - hx, center.y + hy, center.z + hz};

        addQuad(p001, p101, p111, p011, uvScale, collide); // +Z
        addQuad(p100, p000, p010, p110, uvScale, collide); // -Z
        addQuad(p101, p100, p110, p111, uvScale, collide); // +X
        addQuad(p000, p001, p011, p010, uvScale, collide); // -X
        addQuad(p011, p111, p110, p010, uvScale, collide); // +Y
        addQuad(p000, p100, p101, p001, uvScale, collide); // -Y
    }

    void addCylinder(const Vec3& baseCenter, float rBot, float rTop, float height, std::uint32_t segs = 16, float uvScale = 0.5f, bool collide = false) {
        const std::uint32_t start = static_cast<std::uint32_t>(verts.size());
        const float slope = rBot - rTop;
        const float nLen = std::sqrt(height * height + slope * slope);
        const float ny = (nLen > 1e-5f) ? (slope / nLen) : 0.0f;
        const float nr = (nLen > 1e-5f) ? (height / nLen) : 1.0f;

        for (std::uint32_t i = 0; i <= segs; ++i) {
            const float u = static_cast<float>(i) / static_cast<float>(segs);
            const float ang = u * 2.0f * kPi;
            const float c = std::cos(ang), s = std::sin(ang);
            const Vec3 n{c * nr, ny, s * nr};
            const Vec3 t{-s, 0.0f, c};
            verts.push_back({{baseCenter.x + c * rBot, baseCenter.y,          baseCenter.z + s * rBot}, n, {u * 2.0f * uvScale, height * uvScale}, {t, 1.0f}});
            verts.push_back({{baseCenter.x + c * rTop, baseCenter.y + height, baseCenter.z + s * rTop}, n, {u * 2.0f * uvScale, 0.0f},             {t, 1.0f}});
        }
        for (std::uint32_t i = 0; i < segs; ++i) {
            const std::uint32_t b = start + i * 2;
            indices.insert(indices.end(), {b, b + 1, b + 3, b, b + 3, b + 2});
            if (collide && collision) {
                collision->addTriangle(verts[b].pos, verts[b + 1].pos, verts[b + 3].pos);
                collision->addTriangle(verts[b].pos, verts[b + 3].pos, verts[b + 2].pos);
            }
        }
        // Top cap
        if (rTop > 1e-3f) {
            const std::uint32_t cIdx = static_cast<std::uint32_t>(verts.size());
            verts.push_back({{baseCenter.x, baseCenter.y + height, baseCenter.z}, {0, 1, 0}, {0.5f, 0.5f}, {1, 0, 0, 1}});
            for (std::uint32_t i = 0; i <= segs; ++i) {
                const float ang = (static_cast<float>(i) / static_cast<float>(segs)) * 2.0f * kPi;
                const float c = std::cos(ang), s = std::sin(ang);
                verts.push_back({{baseCenter.x + c * rTop, baseCenter.y + height, baseCenter.z + s * rTop}, {0, 1, 0}, {0.5f + c * 0.5f, 0.5f + s * 0.5f}, {1, 0, 0, 1}});
            }
            for (std::uint32_t i = 0; i < segs; ++i) {
                indices.insert(indices.end(), {cIdx, cIdx + 1 + i + 1, cIdx + 1 + i});
            }
        }
    }

    // Classic Chinese upturned curved pagoda eave roof tier
    void addPagodaRoof(const Vec3& center, float halfW, float halfD, float topW, float topD, float height, float eaveLift = 0.75f, float uvScale = 0.25f) {
        const float y0 = center.y;
        const float y1 = center.y + height;

        // 4 upturned corners
        const Vec3 c00{center.x - halfW, y0 + eaveLift, center.z + halfD};
        const Vec3 c10{center.x + halfW, y0 + eaveLift, center.z + halfD};
        const Vec3 c11{center.x + halfW, y0 + eaveLift, center.z - halfD};
        const Vec3 c01{center.x - halfW, y0 + eaveLift, center.z - halfD};

        // 4 mid-edge points dipping lower for iconic swooping silhouette
        const Vec3 mS{center.x,         y0, center.z + halfD * 0.90f};
        const Vec3 mN{center.x,         y0, center.z - halfD * 0.90f};
        const Vec3 mE{center.x + halfW * 0.90f, y0, center.z};
        const Vec3 mW{center.x - halfW * 0.90f, y0, center.z};

        // Upper ridge rectangle
        const Vec3 t00{center.x - topW, y1, center.z + topD};
        const Vec3 t10{center.x + topW, y1, center.z + topD};
        const Vec3 t11{center.x + topW, y1, center.z - topD};
        const Vec3 t01{center.x - topW, y1, center.z - topD};
        const Vec3 tmS{center.x, y1, center.z + topD};
        const Vec3 tmN{center.x, y1, center.z - topD};
        const Vec3 tmE{center.x + topW, y1, center.z};
        const Vec3 tmW{center.x - topW, y1, center.z};

        // Front (+Z) curved halves
        addQuad(c00, mS, tmS, t00, uvScale, false);
        addQuad(mS, c10, t10, tmS, uvScale, false);
        // Back (-Z) curved halves
        addQuad(c11, mN, tmN, t11, uvScale, false);
        addQuad(mN, c01, t01, tmN, uvScale, false);
        // Right (+X) curved halves
        addQuad(c10, mE, tmE, t10, uvScale, false);
        addQuad(mE, c11, t11, tmE, uvScale, false);
        // Left (-X) curved halves
        addQuad(c01, mW, tmW, t01, uvScale, false);
        addQuad(mW, c00, t00, tmW, uvScale, false);
        // Underside soffit
        addQuad(t01, t11, t10, t00, uvScale, false);
    }

    // Craggy stylized mountain peak silhouette
    void addMountainPeak(const Vec3& base, float radius, float height, std::uint32_t segs, std::uint32_t seed) {
        auto jitter = [&](std::uint32_t k) noexcept -> float {
            std::uint32_t n = k * 747796405u + seed * 2891336453u;
            n = ((n >> ((n >> 28u) + 4u)) ^ n) * 277803737u;
            return static_cast<float>((n ^ (n >> 22u)) & 0xFFFFu) / 65535.0f;
        };
        const Vec3 apex{base.x + (jitter(1) - 0.5f) * radius * 0.25f, base.y + height, base.z + (jitter(2) - 0.5f) * radius * 0.25f};
        for (std::uint32_t i = 0; i < segs; ++i) {
            const float a0 = (static_cast<float>(i) / static_cast<float>(segs)) * 2.0f * kPi;
            const float a1 = (static_cast<float>(i + 1) / static_cast<float>(segs)) * 2.0f * kPi;
            const float r0 = radius * (0.76f + 0.42f * jitter(i * 3 + 10));
            const float r1 = radius * (0.76f + 0.42f * jitter(((i + 1) % segs) * 3 + 10));
            const float rm0 = r0 * (0.48f + 0.14f * jitter(i * 5 + 20));
            const float rm1 = r1 * (0.48f + 0.14f * jitter(((i + 1) % segs) * 5 + 20));
            const float midY = base.y + height * (0.46f + 0.12f * jitter(i * 7 + 30));

            const Vec3 p0{base.x + std::cos(a0) * r0, base.y, base.z + std::sin(a0) * r0};
            const Vec3 p1{base.x + std::cos(a1) * r1, base.y, base.z + std::sin(a1) * r1};
            const Vec3 m0{base.x + std::cos(a0) * rm0, midY, base.z + std::sin(a0) * rm0};
            const Vec3 m1{base.x + std::cos(a1) * rm1, midY, base.z + std::sin(a1) * rm1};

            addQuad(p1, p0, m0, m1, 0.08f, false);
            // Upper ridge face toward apex
            const Vec3 n = normalize(cross(m0 - m1, apex - m1));
            const std::uint32_t b = static_cast<std::uint32_t>(verts.size());
            verts.push_back({m1, n, {0, 1}, {1, 0, 0, 1}});
            verts.push_back({m0, n, {1, 1}, {1, 0, 0, 1}});
            verts.push_back({apex, n, {0.5f, 0}, {1, 0, 0, 1}});
            indices.insert(indices.end(), {b, b + 1, b + 2});
        }
    }

    MeshId finalize(AssetManager& assets, std::string name) {
        return assets.createMesh(std::move(name), std::move(verts), indices);
    }
};

} // namespace detail

// Builds "黑风山 · 观音禅院" — an atmospheric AAA Chinese mountain temple arena with PBR materials,
// Clearcoat lacquered vermilion pillars, curved dark-slate pagoda roofs, bronze braziers, Keeper's Shrine,
// towering craggy peaks, and full Jolt-ready walkable courtyard + grand staircase collision.
inline WorldSceneAsset buildBlackWindTempleWorld(AssetManager& assets, CollisionWorld& collision) {
    WorldSceneAsset world;
    world.name = "Black Wind Temple [黑风山·观音禅院]";

    // ---- Rich Procedural PBR Texture & Material Library ----
    const auto stoneTex    = assets.createNoiseTexture(256, {58, 62, 60}, {102, 98, 88}, 101u, true);
    const auto stoneNrm    = assets.createStoneNormalTexture(256, 102u, 3.0f);
    // Procedural Wet Rainwater Puddle Metallic-Roughness Map (dry stone=0.78, glossy puddles=0.08!)
    TextureId wetStoneMr = assets.whiteLinearTexture();
    {
        constexpr std::uint32_t pSz = 256;
        std::vector<std::uint8_t> mrPx(pSz * pSz * 4);
        for (std::uint32_t y = 0; y < pSz; ++y) {
            for (std::uint32_t x = 0; x < pSz; ++x) {
                const float u = static_cast<float>(x) / static_cast<float>(pSz);
                const float v = static_cast<float>(y) / static_cast<float>(pSz);
                const float wave = std::sin(u * 12.566f + std::cos(v * 6.283f) * 1.6f)
                                 * std::cos(v * 12.566f - std::sin(u * 6.283f) * 1.3f);
                const float t = std::clamp((wave - 0.14f) / 0.24f, 0.0f, 1.0f);
                const float puddleMask = t * t * (3.0f - 2.0f * t);
                const float rough = 0.78f * (1.0f - puddleMask) + 0.08f * puddleMask;
                const float metal = 0.03f * (1.0f - puddleMask) + 0.10f * puddleMask;
                const std::size_t off = (static_cast<std::size_t>(y) * pSz + x) * 4;
                mrPx[off + 0] = 255;
                mrPx[off + 1] = static_cast<std::uint8_t>(rough * 255.0f);
                mrPx[off + 2] = static_cast<std::uint8_t>(metal * 255.0f);
                mrPx[off + 3] = 255;
            }
        }
        wetStoneMr = assets.registerRawTexture(pSz, pSz, mrPx, false);
    }

    const auto mossTex     = assets.createNoiseTexture(256, {48, 56, 42}, {82, 88, 66}, 203u, true);
    const auto lacquerTex  = assets.createNoiseTexture(128, {118, 22, 18}, {154, 34, 24}, 307u, true);
    const auto roofTex     = assets.createNoiseTexture(256, {34, 38, 44}, {58, 62, 70}, 409u, true);
    const auto cliffTex    = assets.createNoiseTexture(256, {42, 44, 48}, {78, 76, 72}, 511u, true);
    const auto pineTex     = assets.createNoiseTexture(128, {24, 52, 34}, {46, 82, 50}, 613u, true);
    const auto woodTex     = assets.createNoiseTexture(128, {62, 40, 26}, {92, 60, 38}, 719u, true);

    const auto stoneMat = assets.createMaterial("Temple_MossyFlagstone", {
        .baseColorFactor = {0.92f, 0.90f, 0.86f, 1.0f},
        .metallicFactor = 1.0f, .roughnessFactor = 1.0f, .normalScale = 1.15f,
        .clearcoatFactor = 0.65f, .clearcoatRoughness = 0.09f, .rimStrength = 0.18f,
    }, stoneTex, stoneNrm, wetStoneMr);

    const auto altarMat = assets.createMaterial("Temple_CarvedGranite", {
        .baseColorFactor = {0.88f, 0.86f, 0.80f, 1.0f},
        .metallicFactor = 0.06f, .roughnessFactor = 0.62f, .normalScale = 1.0f,
        .clearcoatFactor = 0.15f, .clearcoatRoughness = 0.32f,
    }, mossTex, stoneNrm);

    const auto lacquerMat = assets.createMaterial("Temple_VermilionLacquer", {
        .baseColorFactor = {0.96f, 0.85f, 0.80f, 1.0f},
        .metallicFactor = 0.08f, .roughnessFactor = 0.34f, .normalScale = 0.35f,
        .clearcoatFactor = 0.90f, .clearcoatRoughness = 0.12f, .rimStrength = 0.32f,
    }, lacquerTex);

    const auto roofMat = assets.createMaterial("Temple_DarkSlateRoof", {
        .baseColorFactor = {0.82f, 0.86f, 0.92f, 1.0f},
        .metallicFactor = 0.18f, .roughnessFactor = 0.44f, .normalScale = 1.2f,
        .clearcoatFactor = 0.45f, .clearcoatRoughness = 0.24f, .rimStrength = 0.28f,
    }, roofTex, stoneNrm);

    const auto goldMat = assets.createMaterial("Temple_ImperialGold", {
        .baseColorFactor = {0.96f, 0.76f, 0.30f, 1.0f},
        .metallicFactor = 0.94f, .roughnessFactor = 0.22f,
        .clearcoatFactor = 0.55f, .clearcoatRoughness = 0.10f, .rimStrength = 0.40f,
    });

    const auto bronzeMat = assets.createMaterial("Temple_AgedBronze", {
        .baseColorFactor = {0.42f, 0.34f, 0.22f, 1.0f},
        .metallicFactor = 0.82f, .roughnessFactor = 0.42f,
    });

    const auto emberMat = assets.createMaterial("Temple_GlowingEmber", {
        .baseColorFactor = {1.0f, 0.55f, 0.16f, 1.0f},
        .emissiveFactor = {5.8f, 2.2f, 0.45f, 1.0f},
        .roughnessFactor = 0.35f,
    });

    const auto shrineGlowMat = assets.createMaterial("Shrine_GoldenIncense", {
        .baseColorFactor = {1.0f, 0.86f, 0.38f, 1.0f},
        .emissiveFactor = {4.2f, 2.8f, 0.65f, 1.0f},
        .roughnessFactor = 0.25f,
    });

    const auto cliffMat = assets.createMaterial("Mountain_Basalt", {
        .baseColorFactor = {0.82f, 0.80f, 0.78f, 1.0f},
        .metallicFactor = 0.02f, .roughnessFactor = 0.88f, .normalScale = 1.4f, .rimStrength = 0.22f,
    }, cliffTex, stoneNrm);

    const auto woodMat = assets.createMaterial("Temple_DarkWood", {
        .baseColorFactor = {0.90f, 0.84f, 0.76f, 1.0f},
        .roughnessFactor = 0.72f,
    }, woodTex);

    const auto pineMat = assets.createMaterial("Temple_AncientPine", {
        .baseColorFactor = {0.85f, 0.95f, 0.82f, 1.0f},
        .roughnessFactor = 0.76f, .subsurfaceStrength = 0.48f, .rimStrength = 0.35f,
    }, pineTex);

    // ---- 1. Courtyard Flagstone Arena & Raised Grand Terrace ----
    detail::WuxiaGeoBuilder stoneGeo; stoneGeo.collision = &collision;
    // Lower boss courtyard: 44m x 44m at Y=0
    stoneGeo.addBox({0.0f, -0.5f, 0.0f}, {44.0f, 1.0f, 44.0f}, 0.14f, true);
    // Low stone border curb
    stoneGeo.addBox({-21.5f, 0.45f, 0.0f}, {1.2f, 0.9f, 44.0f}, 0.28f, true);
    stoneGeo.addBox({ 21.5f, 0.45f, 0.0f}, {1.2f, 0.9f, 44.0f}, 0.28f, true);
    stoneGeo.addBox({0.0f, 0.45f,  21.5f}, {44.0f, 0.9f, 1.2f}, 0.28f, true);
    // Raised Main Hall Terrace (Z = -18 .. -34, Y = 1.8)
    stoneGeo.addBox({0.0f, 0.9f, -25.0f}, {34.0f, 1.8f, 18.0f}, 0.16f, true);
    // Walkable Grand Staircase (6 smooth 0.30m steps from Z = -10.5 to -16.0)
    for (int i = 0; i < 6; ++i) {
        const float stepH = (i + 1) * 0.30f;
        const float stepZ = -10.8f - static_cast<float>(i) * 0.92f;
        stoneGeo.addBox({0.0f, stepH * 0.5f, stepZ}, {12.0f, stepH, 1.05f}, 0.22f, true);
    }
    // Side balustrades flanking stairs
    for (float sx : {-6.5f, 6.5f}) {
        stoneGeo.addBox({sx, 1.15f, -13.2f}, {0.8f, 2.3f, 6.0f}, 0.25f, true);
        stoneGeo.addBox({sx, 2.35f, -10.4f}, {1.15f, 0.5f, 1.15f}, 0.25f, false);
    }
    // Entry Paifang (Stone Archway Gate) behind player spawn
    stoneGeo.addBox({-5.8f, 3.8f, 18.0f}, {1.35f, 7.6f, 1.35f}, 0.28f, true);
    stoneGeo.addBox({ 5.8f, 3.8f, 18.0f}, {1.35f, 7.6f, 1.35f}, 0.28f, true);
    world.chunks.push_back({"Courtyard_And_Stairs", stoneGeo.finalize(assets, "Wuxia_Courtyard"), stoneMat, true});

    // ---- 2. Carved Stone Lantern Pedestals, Central Incense Ring & Keeper's Shrine ----
    detail::WuxiaGeoBuilder altarGeo; altarGeo.collision = &collision;
    // Center ceremonial stone dais markings
    altarGeo.addCylinder({0.0f, 0.0f, -1.5f}, 5.2f, 5.0f, 0.14f, 32, 0.4f, false);
    // Corner courtyard stone pillar bases
    const std::array<Vec3, 6> kBrazierPos{{
        {-9.2f, 0.0f,  5.5f}, { 9.2f, 0.0f,  5.5f},
        {-9.2f, 0.0f, -5.5f}, { 9.2f, 0.0f, -5.5f},
        {-7.2f, 1.8f, -16.8f}, { 7.2f, 1.8f, -16.8f},
    }};
    for (const auto& bp : kBrazierPos) {
        altarGeo.addBox({bp.x, bp.y + 0.55f, bp.z}, {1.35f, 1.1f, 1.35f}, 0.4f, true);
    }
    // Keeper's Shrine (土地庙) Stone Base at (-13.5, 0, 10.5)
    altarGeo.addBox({-13.5f, 0.45f, 10.5f}, {3.2f, 0.9f, 2.6f}, 0.35f, true);
    altarGeo.addBox({-13.5f, 1.65f, 10.8f}, {1.9f, 1.7f, 1.2f}, 0.35f, true);
    // Main Temple Inner Wall
    altarGeo.addBox({0.0f, 5.8f, -29.5f}, {22.0f, 8.0f, 1.6f}, 0.18f, true);
    world.chunks.push_back({"Carved_Stone_Altars", altarGeo.finalize(assets, "Wuxia_Altars"), altarMat, true});

    // ---- 3. Vermilion Lacquered Temple Pillars & Paifang Crossbeams (Clearcoat!) ----
    detail::WuxiaGeoBuilder lacGeo; lacGeo.collision = &collision;
    for (float px : {-9.5f, -4.5f, 4.5f, 9.5f}) {
        lacGeo.addCylinder({px, 1.8f, -19.5f}, 0.52f, 0.46f, 7.6f, 20, 0.6f, true);
        lacGeo.addCylinder({px, 1.8f, -26.5f}, 0.52f, 0.46f, 7.6f, 20, 0.6f, true);
    }
    // Grand lintel beams
    lacGeo.addBox({0.0f, 9.3f, -19.5f}, {22.4f, 0.95f, 1.05f}, 0.3f, false);
    lacGeo.addBox({0.0f, 9.3f, -26.5f}, {22.4f, 0.95f, 1.05f}, 0.3f, false);
    // Second floor hall facade
    lacGeo.addBox({0.0f, 12.2f, -23.0f}, {15.5f, 4.2f, 6.2f}, 0.25f, false);
    // Entry Paifang crossbeams
    lacGeo.addBox({0.0f, 6.8f, 18.0f}, {14.2f, 0.85f, 1.1f}, 0.3f, false);
    lacGeo.addBox({0.0f, 8.4f, 18.0f}, {10.4f, 0.65f, 0.85f}, 0.3f, false);
    // Keeper's Shrine lacquered posts
    lacGeo.addCylinder({-14.3f, 0.9f, 9.9f}, 0.14f, 0.12f, 2.2f, 12, 0.5f, false);
    lacGeo.addCylinder({-12.7f, 0.9f, 9.9f}, 0.14f, 0.12f, 2.2f, 12, 0.5f, false);
    world.chunks.push_back({"Vermilion_Lacquer_Pillars", lacGeo.finalize(assets, "Wuxia_Lacquer"), lacquerMat, true});

    // ---- 4. Upturned Tiered Pagoda Dark-Slate Roofs ----
    detail::WuxiaGeoBuilder roofGeo{};
    roofGeo.addPagodaRoof({0.0f,  9.4f, -23.0f}, 15.2f, 7.6f, 8.4f, 4.0f, 2.8f, 1.15f);
    roofGeo.addPagodaRoof({0.0f, 13.8f, -23.0f}, 11.4f, 5.8f, 4.8f, 1.8f, 3.2f, 1.35f);
    roofGeo.addPagodaRoof({0.0f,  7.4f,  18.0f},  8.4f, 2.6f, 4.2f, 0.8f, 1.6f, 0.65f);
    roofGeo.addPagodaRoof({-13.5f, 3.0f, 10.4f},  2.2f, 1.9f, 0.9f, 0.6f, 1.1f, 0.45f);
    world.chunks.push_back({"Pagoda_Slate_Roofs", roofGeo.finalize(assets, "Wuxia_Roofs"), roofMat, true});

    // ---- 5. Imperial Gold Roof Ridges, Plaques & Pillar Rings ----
    detail::WuxiaGeoBuilder goldGeo{};
    goldGeo.addBox({0.0f, 17.1f, -23.0f}, {9.8f, 0.55f, 0.65f}, 0.5f, false);
    goldGeo.addCylinder({-4.9f, 17.1f, -23.0f}, 0.45f, 0.10f, 1.3f, 10, 0.5f, false);
    goldGeo.addCylinder({ 4.9f, 17.1f, -23.0f}, 0.45f, 0.10f, 1.3f, 10, 0.5f, false);
    goldGeo.addCylinder({ 0.0f, 17.1f, -23.0f}, 0.65f, 0.18f, 2.1f, 12, 0.5f, false); // Golden spire
    // Temple signboard plaque over main hall
    goldGeo.addBox({0.0f, 8.3f, -18.8f}, {4.2f, 1.4f, 0.25f}, 0.5f, false);
    for (float px : {-9.5f, -4.5f, 4.5f, 9.5f}) {
        goldGeo.addCylinder({px, 2.4f, -19.5f}, 0.58f, 0.58f, 0.30f, 18, 0.5f, false);
        goldGeo.addCylinder({px, 8.4f, -19.5f}, 0.54f, 0.54f, 0.26f, 18, 0.5f, false);
    }
    world.chunks.push_back({"Imperial_Gold_Ornament", goldGeo.finalize(assets, "Wuxia_Gold"), goldMat, true});

    // ---- 6. Bronze Incense Burner & 6 Temple Braziers + Glowing Ember Cores ----
    detail::WuxiaGeoBuilder bronzeGeo; bronzeGeo.collision = &collision;
    // Monumental bronze cauldron ahead of stairs (to the side so clear sightline to Boss!)
    bronzeGeo.addCylinder({-8.2f, 0.0f, -11.2f}, 1.05f, 1.38f, 1.35f, 16, 0.6f, true);
    bronzeGeo.addCylinder({ 8.2f, 0.0f, -11.2f}, 1.05f, 1.38f, 1.35f, 16, 0.6f, true);
    detail::WuxiaGeoBuilder emberGeo{};
    for (const auto& bp : kBrazierPos) {
        bronzeGeo.addCylinder({bp.x, bp.y + 1.1f, bp.z}, 0.42f, 0.72f, 0.65f, 14, 0.5f, true);
        emberGeo.addCylinder({bp.x, bp.y + 1.65f, bp.z}, 0.52f, 0.14f, 0.52f, 10, 0.5f, false);
        world.lights.push_back({
            .name = "TempleBrazierLight",
            .position = {bp.x, bp.y + 2.45f, bp.z},
            .color = {1.0f, 0.56f, 0.20f},
            .intensity = 19.0f,
            .range = 16.0f,
        });
    }
    world.chunks.push_back({"Bronze_Braziers", bronzeGeo.finalize(assets, "Wuxia_Bronze"), bronzeMat, true});
    world.chunks.push_back({"Brazier_Embers", emberGeo.finalize(assets, "Wuxia_Embers"), emberMat, false});

    // Glowing Keeper's Shrine Golden Incense Orb
    detail::WuxiaGeoBuilder shrineGeo{};
    shrineGeo.addCylinder({-13.5f, 0.9f, 9.7f}, 0.28f, 0.18f, 0.75f, 12, 0.5f, false);
    world.chunks.push_back({"Keepers_Shrine_Aura", shrineGeo.finalize(assets, "Wuxia_ShrineGlow"), shrineGlowMat, false});
    world.lights.push_back({
        .name = "KeepersShrineLight",
        .position = {-13.5f, 2.2f, 9.5f},
        .color = {1.0f, 0.84f, 0.36f},
        .intensity = 22.0f,
        .range = 14.0f,
    });

    // ---- 7. Dramatic Ring of Towering Black Wind Mountain Peaks ----
    detail::WuxiaGeoBuilder mtnGeo{};
    for (int i = 0; i < 14; ++i) {
        const float ang = (static_cast<float>(i) / 14.0f) * 2.0f * kPi;
        const float dist = 62.0f + static_cast<float>((i * 19) % 28);
        const float rad  = 18.0f + static_cast<float>((i * 7) % 14);
        const float h    = 36.0f + static_cast<float>((i * 23) % 44);
        mtnGeo.addMountainPeak({std::cos(ang) * dist, -12.0f, std::sin(ang) * dist}, rad, h, 9, static_cast<std::uint32_t>(i * 77 + 13));
    }
    world.chunks.push_back({"Black_Wind_Mountains", mtnGeo.finalize(assets, "Wuxia_Mountains"), cliffMat, true});

    // ---- 8. Ancient Cypress / Pine Trees Framing the Courtyard ----
    detail::WuxiaGeoBuilder trunkGeo{};
    detail::WuxiaGeoBuilder leafGeo{};
    const std::array<Vec3, 8> kTrees{{
        {-16.5f, 0.0f,  2.5f}, { 16.5f, 0.0f,  2.5f},
        {-16.8f, 0.0f, -9.0f}, { 16.8f, 0.0f, -9.0f},
        {-18.0f, 1.8f, -20.5f}, { 18.0f, 1.8f, -20.5f},
        {-12.0f, 0.0f, 17.5f}, { 12.0f, 0.0f, 17.5f},
    }};
    for (std::size_t i = 0; i < kTrees.size(); ++i) {
        const auto& tp = kTrees[i];
        const float s = 0.85f + 0.18f * static_cast<float>(i % 3);
        trunkGeo.addCylinder(tp, 0.48f * s, 0.24f * s, 6.2f * s, 10, 0.5f, false);
        leafGeo.addCylinder(tp + Vec3{0, 3.8f * s, 0}, 3.1f * s, 0.55f * s, 2.8f * s, 10, 0.5f, false);
        leafGeo.addCylinder(tp + Vec3{0, 5.4f * s, 0}, 2.4f * s, 0.35f * s, 2.6f * s, 10, 0.5f, false);
        leafGeo.addCylinder(tp + Vec3{0, 7.0f * s, 0}, 1.6f * s, 0.12f * s, 2.1f * s, 10, 0.5f, false);
    }
    world.chunks.push_back({"Ancient_Pine_Trunks", trunkGeo.finalize(assets, "Wuxia_Trunks"), woodMat, true});
    world.chunks.push_back({"Ancient_Pine_Canopy", leafGeo.finalize(assets, "Wuxia_Canopy"), pineMat, true});

    world.bounds = collision.bounds();
    world.suggestedSpawn = {0.0f, 0.0f, 10.5f}; // Lower courtyard facing the Grand Temple & Boss!
    return world;
}

// Builds the iconic "如意金箍棒" (Ruyi Golden-Banded Staff) multi-part weapon asset
inline WuxiaWeaponAsset createRuyiStaffAsset(AssetManager& assets) {
    WuxiaWeaponAsset w;
    w.name = "Ruyi Jingu Bang [如意金箍棒]";
    w.hiltLocalPos = {0.0f, -0.75f, 0.0f};
    w.tipLocalPos  = {0.0f,  1.45f, 0.0f};

    const auto crimsonMat = assets.createMaterial("Ruyi_CrimsonShaft", {
        .baseColorFactor = {0.42f, 0.08f, 0.06f, 1.0f},
        .metallicFactor = 0.25f, .roughnessFactor = 0.28f,
        .clearcoatFactor = 0.92f, .clearcoatRoughness = 0.10f,
    });
    const auto goldMat = assets.createMaterial("Ruyi_GoldenBands", {
        .baseColorFactor = {1.0f, 0.78f, 0.26f, 1.0f},
        .emissiveFactor = {1.45f, 0.85f, 0.14f, 1.0f},
        .metallicFactor = 0.96f, .roughnessFactor = 0.18f,
        .clearcoatFactor = 0.65f, .clearcoatRoughness = 0.08f,
    });

    const auto shaft = assets.createCylinderMesh("Ruyi_Shaft", 0.026f, 0.026f, 2.15f, 16);
    const auto band  = assets.createCylinderMesh("Ruyi_Band",  0.044f, 0.044f, 0.24f, 18);
    const auto ring  = assets.createCylinderMesh("Ruyi_Ring",  0.052f, 0.052f, 0.045f, 18);

    w.parts.push_back({"Shaft", shaft, crimsonMat, {0.0f, 0.35f, 0.0f}, {}, {1, 1, 1}});
    w.parts.push_back({"TopBand", band, goldMat, {0.0f, 1.32f, 0.0f}, {}, {1, 1, 1}});
    w.parts.push_back({"BotBand", band, goldMat, {0.0f, -0.62f, 0.0f}, {}, {1, 1, 1}});
    w.parts.push_back({"TopRing", ring, goldMat, {0.0f, 1.18f, 0.0f}, {}, {1, 1, 1}});
    w.parts.push_back({"BotRing", ring, goldMat, {0.0f, -0.48f, 0.0f}, {}, {1, 1, 1}});
    return w;
}

// Builds a glowing "轩辕神剑" (Xuan-Yuan Celestial Blade) multi-part sword asset
inline WuxiaWeaponAsset createWuxiaBladeAsset(AssetManager& assets) {
    WuxiaWeaponAsset w;
    w.name = "Xuan-Yuan Blade [轩辕神剑]";
    w.hiltLocalPos = {0.0f, 0.05f, 0.0f};
    w.tipLocalPos  = {0.0f, 1.48f, 0.0f};

    const auto bladeMat = assets.createMaterial("XuanYuan_JadeSteel", {
        .baseColorFactor = {0.82f, 0.90f, 0.98f, 1.0f},
        .emissiveFactor = {0.42f, 0.88f, 1.45f, 1.0f},
        .metallicFactor = 0.95f, .roughnessFactor = 0.14f,
        .clearcoatFactor = 0.8f, .clearcoatRoughness = 0.06f,
    });
    const auto goldMat = assets.createMaterial("XuanYuan_GoldGuard", {
        .baseColorFactor = {1.0f, 0.78f, 0.28f, 1.0f},
        .metallicFactor = 0.94f, .roughnessFactor = 0.20f,
    });
    const auto gripMat = assets.createMaterial("XuanYuan_Wrap", {
        .baseColorFactor = {0.14f, 0.18f, 0.26f, 1.0f},
        .roughnessFactor = 0.65f,
    });

    const auto cube = assets.createCubeMesh("Blade_Seg");
    const auto grip = assets.createCylinderMesh("Sword_Grip", 0.022f, 0.024f, 0.34f, 12);
    w.parts.push_back({"Grip", grip, gripMat, {0.0f, -0.10f, 0.0f}, {}, {1, 1, 1}});
    w.parts.push_back({"Pommel", cube, goldMat, {0.0f, -0.28f, 0.0f}, {}, {0.075f, 0.075f, 0.075f}});
    w.parts.push_back({"Crossguard", cube, goldMat, {0.0f, 0.09f, 0.0f}, {}, {0.28f, 0.048f, 0.085f}});
    w.parts.push_back({"BladeBody", cube, bladeMat, {0.0f, 0.72f, 0.0f}, {}, {0.078f, 1.24f, 0.022f}});
    w.parts.push_back({"BladeTip", assets.createCylinderMesh("Sword_Tip", 0.046f, 0.002f, 0.24f, 4), bladeMat, {0.0f, 1.44f, 0.0f}, {0, 45.0f, 0}, {1.0f, 1.0f, 0.35f}});
    return w;
}

} // namespace vge
