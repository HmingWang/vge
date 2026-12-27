export module vge:open_world;

import std;
import :math;
import :asset;
import :physics;
import :traversal;
import :ecs;
import :jolt;
import :wuxia_world;

export namespace vge {

inline constexpr float kOpenWorldChunkSize = 64.0f;

enum class OpenWorldBiome : int {
    EmeraldHighlands = 0,
    JadeLakeBasin = 1,
    ObsidianRidge = 2,
    MistyForest = 3,
    CraggyPeaks = 4,
};

struct OpenWorldLandmark {
    std::string name;
    std::string category;
    Vec3 teleportPos{};
    float yawDeg = 0.0f;
};

namespace ow_detail {

inline float smooth01(float e0, float e1, float x) noexcept {
    const float t = std::clamp((x - e0) / std::max(1e-6f, e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

inline float hash2(int x, int z, std::uint32_t seed = 1337u) noexcept {
    std::uint32_t h = static_cast<std::uint32_t>(x) * 374761393u
                    + static_cast<std::uint32_t>(z) * 668265263u
                    + seed * 1442695041u;
    h = (h ^ (h >> 13u)) * 1274126177u;
    return static_cast<float>((h ^ (h >> 16u)) & 0xFFFFu) / 65535.0f;
}

inline float vnoise(float x, float z) noexcept {
    const int ix = static_cast<int>(std::floor(x));
    const int iz = static_cast<int>(std::floor(z));
    const float fx = x - static_cast<float>(ix);
    const float fz = z - static_cast<float>(iz);
    const float ux = fx * fx * (3.0f - 2.0f * fx);
    const float uz = fz * fz * (3.0f - 2.0f * fz);
    const float a = hash2(ix, iz);
    const float b = hash2(ix + 1, iz);
    const float c = hash2(ix, iz + 1);
    const float d = hash2(ix + 1, iz + 1);
    return (a + (b - a) * ux) + ((c - a) + (a - b - c + d) * ux) * uz;
}

inline float terrainFbm(float x, float z) noexcept {
    float sum = 0.0f;
    float amp = 0.55f;
    float freq = 0.011f;
    for (int i = 0; i < 4; ++i) {
        sum += amp * (vnoise(x * freq, z * freq) * 2.0f - 1.0f);
        freq *= 2.03f;
        amp *= 0.48f;
    }
    return sum;
}

inline void addTri(std::vector<CollisionTriangle>& out, const Vec3& a, const Vec3& b, const Vec3& c) {
    const Vec3 e1 = b - a;
    const Vec3 e2 = c - a;
    const Vec3 cr = cross(e1, e2);
    const float len = length(cr);
    if (len <= 1e-6f) return;
    Vec3 n = cr * (1.0f / len);
    if (std::abs(n.y) > 0.45f && n.y < 0.0f) n = -n;
    CollisionTriangle t;
    t.a = a; t.b = b; t.c = c; t.normal = n;
    t.minX = std::min({a.x, b.x, c.x}); t.maxX = std::max({a.x, b.x, c.x});
    t.minY = std::min({a.y, b.y, c.y}); t.maxY = std::max({a.y, b.y, c.y});
    t.minZ = std::min({a.z, b.z, c.z}); t.maxZ = std::max({a.z, b.z, c.z});
    out.push_back(t);
}

struct OwGeoBuilder {
    std::vector<PBRVertex> verts;
    std::vector<std::uint32_t> indices;
    std::vector<CollisionTriangle>* tris = nullptr;
    CollisionWorld* collision = nullptr;

    void addQuad(const Vec3& a, const Vec3& b, const Vec3& c, const Vec3& d, float uvScale = 0.25f, bool collide = true) {
        const Vec3 e1 = b - a;
        const Vec3 e2 = c - a;
        const Vec3 cr = cross(e1, e2);
        const Vec3 n = (length(cr) > 1e-6f) ? normalize(cr) : Vec3{0.0f, 1.0f, 0.0f};
        const Vec3 t = (length(e1) > 1e-6f) ? normalize(e1) : Vec3{1.0f, 0.0f, 0.0f};
        const float w = std::max(0.25f, length(e1) * uvScale);
        const float h = std::max(0.25f, length(d - a) * uvScale);

        const std::uint32_t base = static_cast<std::uint32_t>(verts.size());
        PBRVertex v0; v0.pos = a; v0.normal = n; v0.uv = {0.0f, h}; v0.tangent = {t, 1.0f};
        PBRVertex v1; v1.pos = b; v1.normal = n; v1.uv = {w,    h}; v1.tangent = {t, 1.0f};
        PBRVertex v2; v2.pos = c; v2.normal = n; v2.uv = {w, 0.0f}; v2.tangent = {t, 1.0f};
        PBRVertex v3; v3.pos = d; v3.normal = n; v3.uv = {0.0f, 0.0f}; v3.tangent = {t, 1.0f};
        verts.push_back(v0); verts.push_back(v1); verts.push_back(v2); verts.push_back(v3);
        indices.insert(indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
        if (collide) {
            if (tris) { addTri(*tris, a, b, c); addTri(*tris, a, c, d); }
            if (collision) { collision->addTriangle(a, b, c); collision->addTriangle(a, c, d); }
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

        addQuad(p001, p101, p111, p011, uvScale, collide);
        addQuad(p100, p000, p010, p110, uvScale, collide);
        addQuad(p101, p100, p110, p111, uvScale, collide);
        addQuad(p000, p001, p011, p010, uvScale, collide);
        addQuad(p011, p111, p110, p010, uvScale, collide);
        addQuad(p000, p100, p101, p001, uvScale, collide);
    }

    void addCylinder(const Vec3& baseCenter, float rBot, float rTop, float height, std::uint32_t segs = 12, float uvScale = 0.4f, bool collide = false) {
        const std::uint32_t start = static_cast<std::uint32_t>(verts.size());
        const float slope = rBot - rTop;
        const float nLen = std::sqrt(height * height + slope * slope);
        const float ny = (nLen > 1e-5f) ? (slope / nLen) : 0.0f;
        const float nr = (nLen > 1e-5f) ? (height / nLen) : 1.0f;
        for (std::uint32_t i = 0; i <= segs; ++i) {
            const float u = static_cast<float>(i) / static_cast<float>(segs);
            const float ang = u * 2.0f * kPi;
            const float c = std::cos(ang), s = std::sin(ang);
            PBRVertex vb; vb.pos = {baseCenter.x + c * rBot, baseCenter.y, baseCenter.z + s * rBot};
            vb.normal = {c * nr, ny, s * nr}; vb.uv = {u * 2.0f * uvScale, height * uvScale}; vb.tangent = {-s, 0, c, 1};
            PBRVertex vt; vt.pos = {baseCenter.x + c * rTop, baseCenter.y + height, baseCenter.z + s * rTop};
            vt.normal = {c * nr, ny, s * nr}; vt.uv = {u * 2.0f * uvScale, 0.0f}; vt.tangent = {-s, 0, c, 1};
            verts.push_back(vb); verts.push_back(vt);
        }
        for (std::uint32_t i = 0; i < segs; ++i) {
            const std::uint32_t b = start + i * 2;
            indices.insert(indices.end(), {b, b + 1, b + 3, b, b + 3, b + 2});
            if (collide) {
                if (tris) { addTri(*tris, verts[b].pos, verts[b + 1].pos, verts[b + 3].pos); addTri(*tris, verts[b].pos, verts[b + 3].pos, verts[b + 2].pos); }
                if (collision) { collision->addTriangle(verts[b].pos, verts[b + 1].pos, verts[b + 3].pos); collision->addTriangle(verts[b].pos, verts[b + 3].pos, verts[b + 2].pos); }
            }
        }
    }

    void addCrystal(const Vec3& base, float radius, float height, const Vec3& tiltDir) {
        const Vec3 dir = normalize(Vec3{tiltDir.x, 1.0f, tiltDir.z});
        const Vec3 ref = (std::abs(dir.y) < 0.9f) ? Vec3{0, 1, 0} : Vec3{1, 0, 0};
        const Vec3 right = normalize(cross(dir, ref));
        const Vec3 fwd = normalize(cross(right, dir));
        const Vec3 tip = base + dir * height;
        const Vec3 mid = base + dir * (height * 0.62f);

        constexpr std::uint32_t kSides = 6;
        for (std::uint32_t i = 0; i < kSides; ++i) {
            const float a0 = (static_cast<float>(i) / kSides) * 2.0f * kPi;
            const float a1 = (static_cast<float>(i + 1) / kSides) * 2.0f * kPi;
            const Vec3 p0 = base + (right * std::cos(a0) + fwd * std::sin(a0)) * radius;
            const Vec3 p1 = base + (right * std::cos(a1) + fwd * std::sin(a1)) * radius;
            const Vec3 m0 = mid + (right * std::cos(a0) + fwd * std::sin(a0)) * (radius * 0.85f);
            const Vec3 m1 = mid + (right * std::cos(a1) + fwd * std::sin(a1)) * (radius * 0.85f);
            addQuad(p0, p1, m1, m0, 0.5f, false);
            const Vec3 n = normalize(cross(m1 - m0, tip - m0));
            const std::uint32_t b = static_cast<std::uint32_t>(verts.size());
            PBRVertex v0; v0.pos = m0; v0.normal = n; v0.uv = {0, 1}; v0.tangent = {1, 0, 0, 1};
            PBRVertex v1; v1.pos = m1; v1.normal = n; v1.uv = {1, 1}; v1.tangent = {1, 0, 0, 1};
            PBRVertex v2; v2.pos = tip; v2.normal = n; v2.uv = {0.5f, 0}; v2.tangent = {1, 0, 0, 1};
            verts.push_back(v0); verts.push_back(v1); verts.push_back(v2);
            indices.insert(indices.end(), {b, b + 1, b + 2});
        }
    }

    MeshId finalize(AssetManager& assets, std::string name) {
        return assets.createMesh(std::move(name), std::move(verts), indices);
    }
};

inline Entity spawnMeshPart(Scene& scene, Entity parent, std::string name, MeshId mesh, MaterialId mat,
                            const Vec3& pos = {}, const Vec3& rotDeg = {}, const Vec3& scale = {1, 1, 1},
                            bool castShadow = true, bool isWater = false) {
    Entity e = scene.createEntity(std::move(name));
    auto& tr = scene.transform(e);
    tr.parent = parent;
    tr.position = pos;
    tr.rotationDeg = rotDeg;
    tr.scale = scale;
    MeshRendererComponent mr;
    mr.mesh = mesh;
    mr.material = mat;
    mr.castShadow = castShadow;
    mr.visible = true;
    mr.isWater = isWater;
    scene.addMeshRenderer(e, mr);
    return e;
}

} // namespace ow_detail

// Exact seamless terrain hole cutouts for descending into Cave & Dungeon
inline bool isTerrainHole(float x, float z) noexcept {
    // Whispering Cavern mouth cutout (East)
    if (x >= 84.5f && x <= 94.0f && z >= -14.0f && z <= -6.0f) return true;
    // Abyssal Crypt Dungeon stairwell cutout (West)
    if (x >= -98.5f && x <= -86.5f && z >= -22.0f && z <= -14.0f) return true;
    return false;
}

// Deterministic continuous open-world heightfield across the entire seamless map
inline float sampleOpenWorldHeight(float x, float z) noexcept {
    const float distOrigin = std::sqrt(x * x + z * z);
    float h = 3.2f + ow_detail::terrainFbm(x, z) * 14.0f;

    // Dramatic encircling outer mountain range (keeps horizon awe-inspiring in all directions!)
    const float rimFactor = ow_detail::smooth01(135.0f, 290.0f, distOrigin);
    h += rimFactor * rimFactor * (48.0f + std::max(0.0f, ow_detail::terrainFbm(x * 1.4f, z * 1.4f)) * 42.0f);

    // 1. Starting Highlands Plateau (0, 4.0, 0)
    const float dStart = ow_detail::smooth01(18.0f, 36.0f, distOrigin);
    h = 4.0f + (h - 4.0f) * dStart;

    // 2. Obsidian Citadel / Castle Foundation Plateau (0, 5.0, -92)
    const float dxC = x;
    const float dzC = z - (-92.0f);
    const float dCastle = std::sqrt(dxC * dxC + dzC * dzC);
    const float wCastle = ow_detail::smooth01(25.0f, 44.0f, dCastle);
    h = 5.0f + (h - 5.0f) * wCastle;

    // Flat scenic causeway road connecting Origin (z=0) -> Castle South Gate (z=-74)
    if (z <= -10.0f && z >= -78.0f) {
        const float wRoad = ow_detail::smooth01(5.5f, 13.0f, std::abs(x));
        const float tRoad = ow_detail::smooth01(-10.0f, -74.0f, z);
        const float roadY = 4.0f + tRoad * 1.0f;
        h = roadY + (h - roadY) * wRoad;
    }

    // 3. Jade Mirror Lake Basin (0, -0.5, 72) — carved deep for underwater swimming & sunken ruins!
    const float lx = x / 44.0f;
    const float lz = (z - 72.0f) / 36.0f;
    const float lDist = std::sqrt(lx * lx + lz * lz);
    if (lDist < 1.25f) {
        const float lakeMask = 1.0f - ow_detail::smooth01(0.42f, 1.18f, lDist);
        const float bedY = -14.5f + std::max(0.0f, lDist - 0.15f) * 3.5f + ow_detail::vnoise(x * 0.08f, z * 0.08f) * 1.4f;
        h = h + (bedY - h) * lakeMask;
    }

    // 4. Whispering Cavern Entrance Plateau (+84, 2.5, -10)
    const float dxCv = x - 86.0f;
    const float dzCv = z - (-10.0f);
    const float dCave = std::sqrt(dxCv * dxCv + dzCv * dzCv);
    const float wCave = ow_detail::smooth01(12.0f, 26.0f, dCave);
    h = 2.5f + (h - 2.5f) * wCave;

    // 5. Abyssal Crypt Dungeon Portal Plateau (-86, 3.0, -18)
    const float dxDg = x - (-88.0f);
    const float dzDg = z - (-18.0f);
    const float dDung = std::sqrt(dxDg * dxDg + dzDg * dzDg);
    const float wDung = ow_detail::smooth01(12.0f, 26.0f, dDung);
    h = 3.0f + (h - 3.0f) * wDung;

    return h;
}

inline Vec3 sampleOpenWorldNormal(float x, float z) noexcept {
    constexpr float eps = 0.85f;
    const float hL = sampleOpenWorldHeight(x - eps, z);
    const float hR = sampleOpenWorldHeight(x + eps, z);
    const float hD = sampleOpenWorldHeight(x, z - eps);
    const float hU = sampleOpenWorldHeight(x, z + eps);
    return normalize({hL - hR, 2.0f * eps, hD - hU});
}

inline OpenWorldBiome sampleOpenWorldBiome(float x, float z) noexcept {
    const float h = sampleOpenWorldHeight(x, z);
    if (h < 0.2f) return OpenWorldBiome::JadeLakeBasin;
    if (h > 26.0f) return OpenWorldBiome::CraggyPeaks;
    if (z < -62.0f) return OpenWorldBiome::ObsidianRidge;
    if (std::abs(x) > 36.0f && h < 18.0f) return OpenWorldBiome::MistyForest;
    return OpenWorldBiome::EmeraldHighlands;
}

inline std::vector<WaterVolumeDef> openWorldWaterVolumes() {
    return {
        WaterVolumeDef{
            .name = "碧波灵湖",
            .center = {0.0f, -8.0f, 72.0f},
            .halfExtents = {44.0f, 8.5f, 36.0f},
            .surfaceY = -0.5f,
        },
        WaterVolumeDef{
            .name = "幽冥地下暗池",
            .center = {119.0f, -11.5f, -10.0f},
            .halfExtents = {11.0f, 3.2f, 11.0f},
            .surfaceY = -9.2f,
        },
    };
}

inline std::vector<InteriorZoneDef> openWorldInteriorZones() {
    return {
        InteriorZoneDef{
            .name = "黑曜王城 · 大殿",
            .kind = InteriorKind::Castle,
            .center = {0.0f, 10.2f, -98.0f},
            .halfExtents = {10.2f, 6.2f, 9.2f},
            .sunDimFactor = 0.22f,
            .skyAmbientScale = 0.36f,
            .interiorFogColor = {0.10f, 0.08f, 0.09f},
            .interiorFogDensity = 0.014f,
        },
        InteriorZoneDef{
            .name = "幽冥溶洞",
            .kind = InteriorKind::Cave,
            .center = {108.0f, -3.0f, -10.0f},
            .halfExtents = {25.0f, 11.5f, 16.0f},
            .sunDimFactor = 0.05f,
            .skyAmbientScale = 0.16f,
            .interiorFogColor = {0.04f, 0.12f, 0.14f},
            .interiorFogDensity = 0.024f,
        },
        InteriorZoneDef{
            .name = "玄阴地宫",
            .kind = InteriorKind::Dungeon,
            .center = {-118.0f, -4.5f, -18.0f},
            .halfExtents = {32.0f, 10.5f, 14.0f},
            .sunDimFactor = 0.04f,
            .skyAmbientScale = 0.14f,
            .interiorFogColor = {0.08f, 0.05f, 0.06f},
            .interiorFogDensity = 0.022f,
        },
    };
}

inline std::vector<OpenWorldLandmark> openWorldLandmarks() {
    return {
        {"青云启程台", "起始高地", {0.0f, 4.1f, 6.0f}, 180.0f},
        {"黑曜王城", "可进入城堡", {0.0f, 5.1f, -66.0f}, 180.0f},
        {"王城大殿", "城堡室内", {0.0f, 5.3f, -94.0f}, 180.0f},
        {"碧波灵湖", "游泳与遗迹", {0.0f, 1.5f, 40.0f}, 0.0f},
        {"幽冥溶洞", "可进入地洞", {78.0f, 2.6f, -10.0f}, 90.0f},
        {"玄阴地宫", "可进入地下城", {-80.0f, 3.1f, -18.0f}, -90.0f},
    };
}

// Builds all 5 seamless enterable landmarks (Castle, Cave, Dungeon, Lake + Sunken Ruins, Starting Shrine)
inline void buildOpenWorldLandmarks(
    AssetManager& assets,
    Scene& scene,
    CollisionWorld& collision,
    PhysicsWorld& physics,
    std::vector<Entity>& outRoots,
    std::vector<PhysicsBodyId>& outStaticBodies
) {
    // Shared Landmark PBR Materials
    const auto obsidianTex = assets.createNoiseTexture(256, {34, 34, 42}, {62, 60, 74}, 701u, true);
    const auto stoneTex    = assets.createNoiseTexture(256, {74, 72, 68}, {118, 112, 102}, 702u, true);
    const auto caveTex     = assets.createNoiseTexture(256, {48, 52, 54}, {82, 86, 84}, 703u, true);
    const auto carpetTex   = assets.createNoiseTexture(128, {132, 22, 22}, {178, 34, 28}, 704u, true);
    const auto stoneNrm    = assets.createStoneNormalTexture(256, 705u, 3.2f);

    const auto castleMat = assets.createMaterial("OW_ObsidianStone", {
        .baseColorFactor = {0.88f, 0.86f, 0.94f, 1.0f},
        .metallicFactor = 0.14f, .roughnessFactor = 0.46f, .normalScale = 1.2f,
        .clearcoatFactor = 0.35f, .clearcoatRoughness = 0.25f, .rimStrength = 0.22f,
    }, obsidianTex, stoneNrm);

    const auto stoneMat = assets.createMaterial("OW_CarvedStone", {
        .baseColorFactor = {0.92f, 0.90f, 0.84f, 1.0f},
        .metallicFactor = 0.08f, .roughnessFactor = 0.62f, .normalScale = 1.15f,
    }, stoneTex, stoneNrm);

    const auto caveMat = assets.createMaterial("OW_CavernRock", {
        .baseColorFactor = {0.82f, 0.88f, 0.86f, 1.0f},
        .metallicFactor = 0.06f, .roughnessFactor = 0.72f, .normalScale = 1.4f,
        .clearcoatFactor = 0.30f, .clearcoatRoughness = 0.22f,
    }, caveTex, stoneNrm);

    const auto goldMat = assets.createMaterial("OW_GildedBronze", {
        .baseColorFactor = {0.94f, 0.74f, 0.30f, 1.0f},
        .metallicFactor = 0.92f, .roughnessFactor = 0.22f,
        .clearcoatFactor = 0.4f, .clearcoatRoughness = 0.15f,
    });

    const auto carpetMat = assets.createMaterial("OW_ImperialCarpet", {
        .baseColorFactor = {0.95f, 0.82f, 0.80f, 1.0f},
        .metallicFactor = 0.04f, .roughnessFactor = 0.76f,
        .subsurfaceStrength = 0.18f,
    }, carpetTex);

    const auto crystalMat = assets.createMaterial("OW_BioCrystal", {
        .baseColorFactor = {0.26f, 0.94f, 0.88f, 1.0f},
        .emissiveFactor = {0.42f, 2.2f, 2.4f, 1.0f},
        .metallicFactor = 0.10f, .roughnessFactor = 0.14f,
        .clearcoatFactor = 0.90f, .clearcoatRoughness = 0.08f, .subsurfaceStrength = 0.65f,
    });

    const auto relicMat = assets.createMaterial("OW_MysticRelic", {
        .baseColorFactor = {1.0f, 0.78f, 0.30f, 1.0f},
        .emissiveFactor = {2.6f, 1.3f, 0.25f, 1.0f},
        .metallicFactor = 0.85f, .roughnessFactor = 0.15f,
    });

    const auto waterMat = assets.createMaterial("OW_JadeWater", {
        .baseColorFactor = {0.08f, 0.46f, 0.48f, 0.85f},
        .metallicFactor = 0.05f, .roughnessFactor = 0.06f,
        .clearcoatFactor = 1.0f, .clearcoatRoughness = 0.04f,
    });

    std::vector<CollisionTriangle> landmarkTris;
    Entity root = scene.createEntity("OpenWorld_Landmarks");
    outRoots.push_back(root);

    auto addLight = [&](std::string name, const Vec3& pos, const Vec3& col, float intensity, float range) {
        Entity le = scene.createEntity(std::move(name));
        auto& tr = scene.transform(le);
        tr.parent = root;
        tr.position = pos;
        LightComponent lc;
        lc.type = LightType::Point;
        lc.color = col;
        lc.intensity = intensity;
        lc.range = range;
        lc.enabled = true;
        scene.addLight(le, lc);
    };

    // ---- 1. Starting Highlands Plateau (0, 4.0, 0) ----
    {
        ow_detail::OwGeoBuilder g; g.tris = &landmarkTris; g.collision = &collision;
        g.addCylinder({0.0f, 3.85f, 0.0f}, 9.5f, 9.2f, 0.22f, 24, 0.25f, true);
        // Keeper's Shrine Altar
        g.addBox({3.8f, 4.35f, -3.5f}, {1.6f, 0.9f, 1.2f}, 0.5f, true);
        g.addBox({3.8f, 5.45f, -3.5f}, {0.9f, 1.2f, 0.7f}, 0.5f, true);
        // Waystone Gate Pillars pointing North toward the Obsidian Castle
        g.addCylinder({-4.2f, 4.0f, -14.0f}, 0.65f, 0.50f, 6.2f, 10, 0.4f, true);
        g.addCylinder({ 4.2f, 4.0f, -14.0f}, 0.65f, 0.50f, 6.2f, 10, 0.4f, true);
        g.addBox({0.0f, 10.4f, -14.0f}, {10.4f, 0.85f, 1.3f}, 0.3f, true);
        ow_detail::spawnMeshPart(scene, root, "OW_StartShrine", g.finalize(assets, "OW_StartShrine"), stoneMat);
        addLight("StartShrineLight", {3.8f, 6.2f, -3.5f}, {1.0f, 0.78f, 0.35f}, 18.0f, 18.0f);
    }

    // ---- 2. Obsidian Citadel / Enterable Castle (0, 5.0, -92) ----
    {
        ow_detail::OwGeoBuilder cGeo; cGeo.tris = &landmarkTris; cGeo.collision = &collision;
        const float y0 = 5.0f;
        // Courtyard stone floor
        cGeo.addBox({0.0f, y0 - 0.12f, -92.0f}, {36.0f, 0.30f, 36.0f}, 0.18f, true);
        // South Curtain Wall with OPEN Gatehouse Archway (x in [-3.4, 3.4], height 5.8m)
        cGeo.addBox({-10.2f, y0 + 4.0f, -75.0f}, {13.6f, 8.0f, 2.0f}, 0.2f, true);
        cGeo.addBox({ 10.2f, y0 + 4.0f, -75.0f}, {13.6f, 8.0f, 2.0f}, 0.2f, true);
        cGeo.addBox({  0.0f, y0 + 7.2f, -75.0f}, { 6.8f, 2.6f, 2.4f}, 0.2f, true);
        // North, West, East Curtain Walls
        cGeo.addBox({  0.0f, y0 + 4.0f, -109.0f}, {36.0f, 8.0f, 2.0f}, 0.2f, true);
        cGeo.addBox({-17.0f, y0 + 4.0f,  -92.0f}, { 2.0f, 8.0f, 34.0f}, 0.2f, true);
        cGeo.addBox({ 17.0f, y0 + 4.0f,  -92.0f}, { 2.0f, 8.0f, 34.0f}, 0.2f, true);
        // 4 Corner Watchtowers
        for (const Vec2& tc : std::array<Vec2, 4>{{{-17, -75}, {17, -75}, {-17, -109}, {17, -109}}}) {
            cGeo.addBox({tc.x, y0 + 7.0f, tc.y}, {4.8f, 14.0f, 4.8f}, 0.2f, true);
            cGeo.addBox({tc.x, y0 + 14.3f, tc.y}, {5.6f, 0.9f, 5.6f}, 0.2f, false);
        }

        // Enterable Grand Keep (20m x 18m x 11m, centered at (0, 5, -98)) with open South Portal (5.6m wide x 5.2m tall)
        cGeo.addBox({-6.4f, y0 + 5.5f, -89.0f}, {7.2f, 11.0f, 1.4f}, 0.22f, true);
        cGeo.addBox({ 6.4f, y0 + 5.5f, -89.0f}, {7.2f, 11.0f, 1.4f}, 0.22f, true);
        cGeo.addBox({ 0.0f, y0 + 8.1f, -89.0f}, {5.6f,  5.8f, 1.6f}, 0.22f, true);
        cGeo.addBox({ 0.0f, y0 + 5.5f, -107.0f}, {20.0f, 11.0f, 1.4f}, 0.22f, true);
        cGeo.addBox({-10.0f, y0 + 5.5f, -98.0f}, {1.4f, 11.0f, 18.0f}, 0.22f, true);
        cGeo.addBox({ 10.0f, y0 + 5.5f, -98.0f}, {1.4f, 11.0f, 18.0f}, 0.22f, true);
        // Keep Roof Ceiling
        cGeo.addBox({0.0f, y0 + 11.2f, -98.0f}, {22.6f, 1.1f, 20.6f}, 0.18f, true);
        // 6 Interior Grand Columns
        for (float pz : {-92.5f, -97.5f, -102.5f}) {
            cGeo.addCylinder({-5.2f, y0, pz}, 0.58f, 0.52f, 10.8f, 10, 0.4f, true);
            cGeo.addCylinder({ 5.2f, y0, pz}, 0.58f, 0.52f, 10.8f, 10, 0.4f, true);
        }
        // Interior 2nd-Floor Balcony & Walkable East Staircase (10 broad steps rising 0.52m each to y = 10.2m!)
        cGeo.addBox({0.0f, y0 + 5.2f, -104.2f}, {18.6f, 0.45f, 4.6f}, 0.22f, true);
        for (int s = 0; s < 10; ++s) {
            const float sy = y0 + (static_cast<float>(s) + 1.0f) * 0.52f;
            const float sz = -91.5f - static_cast<float>(s) * 1.10f;
            cGeo.addBox({7.8f, sy - 0.26f, sz}, {2.8f, 0.52f, 1.15f}, 0.35f, true);
        }
        // Obsidian Throne Dais
        cGeo.addBox({0.0f, y0 + 0.4f, -104.5f}, {4.8f, 0.8f, 3.0f}, 0.3f, true);
        cGeo.addBox({0.0f, y0 + 1.8f, -105.2f}, {2.2f, 2.2f, 1.4f}, 0.3f, true);
        ow_detail::spawnMeshPart(scene, root, "OW_ObsidianCastle", cGeo.finalize(assets, "OW_ObsidianCastle"), castleMat);

        // Imperial Red Carpet down the Throne Room
        ow_detail::OwGeoBuilder carpetGeo;
        carpetGeo.addBox({0.0f, y0 + 0.08f, -96.5f}, {2.8f, 0.06f, 14.5f}, 0.4f, false);
        ow_detail::spawnMeshPart(scene, root, "OW_CastleCarpet", carpetGeo.finalize(assets, "OW_CastleCarpet"), carpetMat, {}, {}, {1, 1, 1}, false);

        // Warm Interior Braziers + Gatehouse Torches
        addLight("CastleGateL", {-4.2f, y0 + 3.6f, -73.0f}, {1.0f, 0.58f, 0.22f}, 22.0f, 20.0f);
        addLight("CastleGateR", { 4.2f, y0 + 3.6f, -73.0f}, {1.0f, 0.58f, 0.22f}, 22.0f, 20.0f);
        addLight("CastleHallFL", {-5.0f, y0 + 3.4f, -92.5f}, {1.0f, 0.62f, 0.25f}, 28.0f, 22.0f);
        addLight("CastleHallFR", { 5.0f, y0 + 3.4f, -92.5f}, {1.0f, 0.62f, 0.25f}, 28.0f, 22.0f);
        addLight("CastleThroneL", {-3.2f, y0 + 3.6f, -103.0f}, {1.0f, 0.55f, 0.18f}, 30.0f, 22.0f);
        addLight("CastleThroneR", { 3.2f, y0 + 3.6f, -103.0f}, {1.0f, 0.55f, 0.18f}, 30.0f, 22.0f);
    }

    // ---- 3. Whispering Cavern (+84, 2.5, -10) -> Seamless Tunnel & Crystal Grotto Pool ----
    {
        ow_detail::OwGeoBuilder cvGeo; cvGeo.tris = &landmarkTris; cvGeo.collision = &collision;
        // Rocky mouth arch framing the terrain hole cutout (x=84.5..94.0, z=-14..-6)
        cvGeo.addBox({89.0f, 5.2f, -14.8f}, {11.0f, 6.5f, 2.6f}, 0.18f, true);
        cvGeo.addBox({89.0f, 5.2f,  -5.2f}, {11.0f, 6.5f, 2.6f}, 0.18f, true);
        cvGeo.addBox({89.0f, 8.2f, -10.0f}, {11.5f, 2.8f, 11.8f}, 0.18f, true);

        // Seamless descending cave tunnel ramp: x = 83.5 -> 106.5, y = 2.5 -> -8.5
        constexpr int kSegs = 8;
        for (int i = 0; i < kSegs; ++i) {
            const float t0 = static_cast<float>(i) / kSegs;
            const float t1 = static_cast<float>(i + 1) / kSegs;
            const float x0 = 83.5f + t0 * 23.0f;
            const float x1 = 83.5f + t1 * 23.0f;
            const float y0 = 2.5f - t0 * 11.0f;
            const float y1 = 2.5f - t1 * 11.0f;
            // Walkable floor ramp
            cvGeo.addQuad({x0, y0, -5.8f}, {x1, y1, -5.8f}, {x1, y1, -14.2f}, {x0, y0, -14.2f}, 0.25f, true);
            // Side walls
            cvGeo.addQuad({x0, y0, -14.2f}, {x1, y1, -14.2f}, {x1, y1 + 6.2f, -14.2f}, {x0, y0 + 6.2f, -14.2f}, 0.22f, true);
            cvGeo.addQuad({x1, y1, -5.8f}, {x0, y0, -5.8f}, {x0, y0 + 6.2f, -5.8f}, {x1, y1 + 6.2f, -5.8f}, 0.22f, true);
            // Ceiling
            cvGeo.addQuad({x0, y0 + 6.2f, -14.2f}, {x1, y1 + 6.2f, -14.2f}, {x1, y1 + 6.2f, -5.8f}, {x0, y0 + 6.2f, -5.8f}, 0.22f, true);
        }

        // Underground Crystal Grotto (x=106.5..132, z=-24..+4, floor y=-8.5, sunken pool floor y=-13.0)
        cvGeo.addBox({119.0f, -13.2f, -10.0f}, {26.0f, 0.8f, 28.0f}, 0.16f, true); // deep grotto bed
        cvGeo.addBox({107.2f,  -8.7f, -10.0f}, { 3.5f, 0.6f, 26.0f}, 0.22f, true); // entry ledge
        cvGeo.addBox({119.0f,   2.8f, -10.0f}, {27.0f, 1.4f, 29.0f}, 0.16f, true); // ceiling
        cvGeo.addBox({132.5f,  -5.0f, -10.0f}, { 2.0f, 16.0f, 29.0f}, 0.16f, true); // east wall
        cvGeo.addBox({119.0f,  -5.0f, -24.5f}, {27.0f, 16.0f,  2.0f}, 0.16f, true); // north wall
        cvGeo.addBox({119.0f,  -5.0f,   4.5f}, {27.0f, 16.0f,  2.0f}, 0.16f, true); // south wall
        cvGeo.addBox({106.0f,  -3.5f, -20.0f}, { 1.8f, 13.0f, 10.0f}, 0.16f, true); // west flank N
        cvGeo.addBox({106.0f,  -3.5f,   0.0f}, { 1.8f, 13.0f, 10.0f}, 0.16f, true); // west flank S
        // Natural hanging stalactites
        for (const Vec3& sp : std::array<Vec3, 5>{{{113, 2.2f, -16}, {122, 2.2f, -5}, {126, 2.2f, -18}, {116, 2.2f, -3}, {128, 2.2f, -11}}}) {
            cvGeo.addCylinder(sp - Vec3{0, 3.2f, 0}, 0.08f, 0.72f, 3.2f, 7, 0.4f, false);
        }
        ow_detail::spawnMeshPart(scene, root, "OW_WhisperingCavern", cvGeo.finalize(assets, "OW_WhisperingCavern"), caveMat);

        // Glowing Bioluminescent Crystal Clusters
        ow_detail::OwGeoBuilder cryGeo;
        cryGeo.addCrystal({112.0f, -8.4f, -17.5f}, 0.75f, 3.8f, {0.2f, 0.0f, 0.3f});
        cryGeo.addCrystal({127.0f, -12.6f, -16.0f}, 0.90f, 5.2f, {-0.3f, 0.0f, 0.2f});
        cryGeo.addCrystal({126.0f, -12.6f, -3.5f}, 0.85f, 4.4f, {-0.2f, 0.0f, -0.3f});
        cryGeo.addCrystal({114.0f, -12.6f, -2.5f}, 0.65f, 3.6f, {0.15f, 0.0f, -0.25f});
        ow_detail::spawnMeshPart(scene, root, "OW_CaveCrystals", cryGeo.finalize(assets, "OW_CaveCrystals"), crystalMat, {}, {}, {1, 1, 1}, false);

        // Subterranean Cave Pool Water Surface (y = -9.2m, 16x16 grid for smooth Gerstner ripples)
        ow_detail::OwGeoBuilder poolGeo;
        constexpr int kPoolGrid = 16;
        const float pMinX = 108.5f, pMaxX = 130.0f;
        const float pMinZ = -21.0f, pMaxZ = 1.0f;
        const float pY = -9.2f;
        for (int gz = 0; gz < kPoolGrid; ++gz) {
            const float z0 = pMinZ + (pMaxZ - pMinZ) * (static_cast<float>(gz) / kPoolGrid);
            const float z1 = pMinZ + (pMaxZ - pMinZ) * (static_cast<float>(gz + 1) / kPoolGrid);
            for (int gx = 0; gx < kPoolGrid; ++gx) {
                const float x0 = pMinX + (pMaxX - pMinX) * (static_cast<float>(gx) / kPoolGrid);
                const float x1 = pMinX + (pMaxX - pMinX) * (static_cast<float>(gx + 1) / kPoolGrid);
                poolGeo.addQuad({x0, pY, z1}, {x1, pY, z1}, {x1, pY, z0}, {x0, pY, z0}, 0.12f, false);
            }
        }
        ow_detail::spawnMeshPart(scene, root, "OW_CavePoolWater", poolGeo.finalize(assets, "OW_CavePoolWater"), waterMat, {}, {}, {1, 1, 1}, false, true);

        addLight("CaveMouthLight", {88.0f, 4.2f, -10.0f}, {0.32f, 0.92f, 0.88f}, 20.0f, 20.0f);
        addLight("CaveCrystal1", {112.0f, -5.0f, -16.0f}, {0.22f, 0.96f, 0.90f}, 34.0f, 26.0f);
        addLight("CaveCrystal2", {126.0f, -6.5f, -10.0f}, {0.28f, 0.88f, 1.0f}, 36.0f, 28.0f);
        addLight("CaveCrystal3", {115.0f, -7.2f, -3.5f}, {0.22f, 0.96f, 0.78f}, 28.0f, 24.0f);
    }

    // ---- 4. Abyssal Crypt Dungeon (-86, 3.0, -18) -> Descending Stairs & Boss Vault ----
    {
        ow_detail::OwGeoBuilder dgGeo; dgGeo.tris = &landmarkTris; dgGeo.collision = &collision;
        // Stone Entrance Portico framing terrain hole cutout (x=-98.5..-86.5, z=-22..-14)
        dgGeo.addBox({-92.5f, 5.2f, -22.6f}, {13.2f, 5.4f, 1.6f}, 0.22f, true);
        dgGeo.addBox({-92.5f, 5.2f, -13.4f}, {13.2f, 5.4f, 1.6f}, 0.22f, true);
        dgGeo.addBox({-92.5f, 8.2f, -18.0f}, {13.8f, 1.4f, 11.2f}, 0.22f, true);
        // 24 Broad Walkable Steps descending West: x = -86.0 -> -101.6, y = 3.0 -> -10.0 (0.54m/step < 0.70m stepUp!)
        constexpr int kSteps = 24;
        for (int s = 0; s < kSteps; ++s) {
            const float sx = -86.3f - static_cast<float>(s) * 0.65f;
            const float sy = 3.0f - (static_cast<float>(s) + 1.0f) * (13.0f / kSteps);
            dgGeo.addBox({sx, sy - 0.30f, -18.0f}, {0.72f, 0.60f, 7.6f}, 0.35f, true);
        }
        // Stairwell Side Walls & Sloped Ceiling
        dgGeo.addBox({-94.0f, -3.5f, -22.3f}, {17.0f, 14.0f, 1.2f}, 0.2f, true);
        dgGeo.addBox({-94.0f, -3.5f, -13.7f}, {17.0f, 14.0f, 1.2f}, 0.2f, true);

        // Antechamber + Hall of Torches (-101.6..-124)
        dgGeo.addBox({-112.8f, -10.3f, -18.0f}, {22.6f, 0.6f, 12.0f}, 0.2f, true);
        dgGeo.addBox({-112.8f,  -1.2f, -18.0f}, {22.6f, 1.2f, 12.0f}, 0.2f, true);
        dgGeo.addBox({-112.8f,  -5.8f, -24.2f}, {22.6f, 9.6f,  1.4f}, 0.2f, true);
        dgGeo.addBox({-112.8f,  -5.8f, -11.8f}, {22.6f, 9.6f,  1.4f}, 0.2f, true);

        // Crypt Boss Vault (-124..-148, z=-30..-6, floor y=-10.0, ceiling y=-0.8)
        dgGeo.addBox({-136.0f, -10.3f, -18.0f}, {24.0f, 0.6f, 24.0f}, 0.18f, true);
        dgGeo.addBox({-136.0f,  -0.5f, -18.0f}, {24.0f, 1.2f, 24.0f}, 0.18f, true);
        dgGeo.addBox({-148.4f,  -5.4f, -18.0f}, { 1.4f, 10.6f, 24.0f}, 0.2f, true);
        dgGeo.addBox({-136.0f,  -5.4f, -30.4f}, {24.0f, 10.6f,  1.4f}, 0.2f, true);
        dgGeo.addBox({-136.0f,  -5.4f,  -5.6f}, {24.0f, 10.6f,  1.4f}, 0.2f, true);
        dgGeo.addBox({-124.0f,  -5.4f, -26.5f}, { 1.4f, 10.6f,  8.5f}, 0.2f, true);
        dgGeo.addBox({-124.0f,  -5.4f,  -9.5f}, { 1.4f, 10.6f,  8.5f}, 0.2f, true);
        // Vault Pillars & Altar
        for (float px : {-130.0f, -141.0f}) {
            dgGeo.addCylinder({px, -10.0f, -24.5f}, 0.68f, 0.62f, 9.2f, 10, 0.35f, true);
            dgGeo.addCylinder({px, -10.0f, -11.5f}, 0.68f, 0.62f, 9.2f, 10, 0.35f, true);
        }
        dgGeo.addBox({-143.5f, -9.2f, -18.0f}, {2.8f, 1.6f, 4.4f}, 0.35f, true);
        ow_detail::spawnMeshPart(scene, root, "OW_AbyssalDungeon", dgGeo.finalize(assets, "OW_AbyssalDungeon"), stoneMat);

        // Glowing Golden Relic on Boss Vault Altar
        ow_detail::OwGeoBuilder relGeo;
        relGeo.addCrystal({-143.5f, -8.3f, -18.0f}, 0.55f, 2.2f, {0, 0, 0});
        ow_detail::spawnMeshPart(scene, root, "OW_CryptRelic", relGeo.finalize(assets, "OW_CryptRelic"), relicMat, {}, {}, {1, 1, 1}, false);

        addLight("DungeonEntry", {-88.0f, 5.2f, -18.0f}, {1.0f, 0.45f, 0.18f}, 24.0f, 20.0f);
        addLight("DungeonHall1", {-106.0f, -5.6f, -18.0f}, {1.0f, 0.52f, 0.18f}, 28.0f, 22.0f);
        addLight("DungeonHall2", {-118.0f, -5.6f, -18.0f}, {1.0f, 0.48f, 0.16f}, 28.0f, 22.0f);
        addLight("DungeonVaultL", {-134.0f, -4.5f, -24.0f}, {1.0f, 0.42f, 0.15f}, 34.0f, 26.0f);
        addLight("DungeonVaultR", {-134.0f, -4.5f, -12.0f}, {1.0f, 0.42f, 0.15f}, 34.0f, 26.0f);
        addLight("DungeonRelic", {-143.0f, -6.2f, -18.0f}, {1.0f, 0.78f, 0.25f}, 42.0f, 28.0f);
    }

    // ---- 5. Jade Mirror Lake Water Surface (y = -0.5m) & Underwater Sunken Ruins ----
    {
        ow_detail::OwGeoBuilder wGeo;
        constexpr int kGridX = 72;
        constexpr int kGridZ = 64;
        const float minX = -44.0f, maxX = 44.0f;
        const float minZ = 36.0f, maxZ = 108.0f;
        const float yW = -0.5f;
        for (int gz = 0; gz < kGridZ; ++gz) {
            const float z0 = minZ + (maxZ - minZ) * (static_cast<float>(gz) / kGridZ);
            const float z1 = minZ + (maxZ - minZ) * (static_cast<float>(gz + 1) / kGridZ);
            for (int gx = 0; gx < kGridX; ++gx) {
                const float x0 = minX + (maxX - minX) * (static_cast<float>(gx) / kGridX);
                const float x1 = minX + (maxX - minX) * (static_cast<float>(gx + 1) / kGridX);
                wGeo.addQuad({x0, yW, z1}, {x1, yW, z1}, {x1, yW, z0}, {x0, yW, z0}, 0.08f, false);
            }
        }
        ow_detail::spawnMeshPart(scene, root, "OW_JadeLakeWater", wGeo.finalize(assets, "OW_JadeLakeWater"), waterMat, {}, {}, {1, 1, 1}, false, true);

        // Submerged Sunken Ruins & Sea Crystals on Lakebed (y = -14.5..-8.0)
        ow_detail::OwGeoBuilder rGeo; rGeo.tris = &landmarkTris; rGeo.collision = &collision;
        rGeo.addCylinder({-6.5f, -14.2f, 70.0f}, 0.85f, 0.72f, 7.6f, 10, 0.35f, true);
        rGeo.addCylinder({ 6.5f, -14.2f, 70.0f}, 0.85f, 0.72f, 7.6f, 10, 0.35f, true);
        rGeo.addBox({0.0f, -6.2f, 70.0f}, {15.5f, 1.1f, 2.0f}, 0.25f, true);
        rGeo.addBox({0.0f, -13.6f, 78.0f}, {6.4f, 1.2f, 6.4f}, 0.22f, true);
        ow_detail::spawnMeshPart(scene, root, "OW_SunkenRuins", rGeo.finalize(assets, "OW_SunkenRuins"), stoneMat);

        ow_detail::OwGeoBuilder scGeo;
        scGeo.addCrystal({-4.2f, -13.0f, 78.0f}, 0.7f, 4.0f, {0.2f, 0.0f, 0.1f});
        scGeo.addCrystal({ 4.2f, -13.0f, 78.0f}, 0.65f, 3.6f, {-0.15f, 0.0f, -0.2f});
        ow_detail::spawnMeshPart(scene, root, "OW_LakeCrystals", scGeo.finalize(assets, "OW_LakeCrystals"), crystalMat, {}, {}, {1, 1, 1}, false);
        addLight("UnderwaterRuinsLight", {0.0f, -9.5f, 76.0f}, {0.18f, 0.92f, 0.96f}, 36.0f, 28.0f);
    }

    (void)goldMat;

    // Upload all landmark static triangles as one dedicated Jolt MeshShape
    const PhysicsBodyId bodyId = physics.addStaticMesh(landmarkTris);
    if (bodyId != kInvalidPhysicsBody) {
        outStaticBodies.push_back(bodyId);
    }
}

// ============================================================================
// Seamless Open-World Chunk Streamer (64m x 64m cells, LOD0/LOD1, zero pop-in)
// ============================================================================
class OpenWorldStreamer {
public:
    int loadRadius = 3;
    int unloadRadius = 4;

    void clear(Scene& scene, PhysicsWorld& physics) {
        for (auto& [key, chunk] : m_activeChunks) {
            if (scene.isValid(chunk.root)) scene.destroyEntity(chunk.root);
            if (chunk.physicsBodyId != kInvalidPhysicsBody) physics.removeStaticMesh(chunk.physicsBodyId);
        }
        m_activeChunks.clear();
    }

    std::size_t activeChunkCount() const noexcept { return m_activeChunks.size(); }
    std::pair<int, int> currentChunkCoords() const noexcept { return {m_lastCenterX, m_lastCenterZ}; }

    void update(const Vec3& playerPos, AssetManager& assets, Scene& scene, PhysicsWorld& physics, int maxNewPerFrame = 2) {
        ensureMaterials(assets);
        const int pcx = static_cast<int>(std::floor(playerPos.x / kOpenWorldChunkSize));
        const int pcz = static_cast<int>(std::floor(playerPos.z / kOpenWorldChunkSize));
        m_lastCenterX = pcx;
        m_lastCenterZ = pcz;

        // 1. Unload distant chunks beyond unloadRadius
        std::vector<std::int64_t> toRemove;
        for (const auto& [key, chunk] : m_activeChunks) {
            if (std::max(std::abs(chunk.cx - pcx), std::abs(chunk.cz - pcz)) > unloadRadius) {
                toRemove.push_back(key);
            }
        }
        for (std::int64_t key : toRemove) {
            auto& ch = m_activeChunks[key];
            if (scene.isValid(ch.root)) scene.destroyEntity(ch.root);
            if (ch.physicsBodyId != kInvalidPhysicsBody) physics.removeStaticMesh(ch.physicsBodyId);
            m_activeChunks.erase(key);
        }

        // 2. Collect missing chunks within loadRadius sorted nearest-first
        struct Candidate { int cx, cz, dist2, lod; };
        std::vector<Candidate> missing;
        for (int dz = -loadRadius; dz <= loadRadius; ++dz) {
            for (int dx = -loadRadius; dx <= loadRadius; ++dx) {
                const int cx = pcx + dx;
                const int cz = pcz + dz;
                if (!m_activeChunks.contains(packKey(cx, cz))) {
                    const int cheb = std::max(std::abs(dx), std::abs(dz));
                    missing.push_back({cx, cz, dx * dx + dz * dz, cheb <= 1 ? 0 : 1});
                }
            }
        }
        std::ranges::sort(missing, [](const Candidate& a, const Candidate& b) { return a.dist2 < b.dist2; });

        int built = 0;
        for (const auto& c : missing) {
            if (built >= maxNewPerFrame) break;
            spawnChunk(c.cx, c.cz, c.lod, assets, scene, physics);
            ++built;
        }
    }

private:
    struct ActiveChunk {
        int cx = 0;
        int cz = 0;
        int lod = 0;
        Entity root = kNullEntity;
        PhysicsBodyId physicsBodyId = kInvalidPhysicsBody;
    };

    struct CachedMesh {
        MeshId meshId = kInvalidAssetId;
        std::vector<CollisionTriangle> tris;
    };

    static std::int64_t packKey(int cx, int cz) noexcept {
        return (static_cast<std::int64_t>(cx) << 32) ^ static_cast<std::uint32_t>(cz);
    }

    void ensureMaterials(AssetManager& assets) {
        if (m_materialsReady) return;
        const auto grassTex = assets.createNoiseTexture(256, {56, 78, 44}, {98, 112, 68}, 811u, true);
        const auto stoneNrm = assets.createTerrainNormalTexture(256, 812u, 1.4f);
        const auto pineTex  = assets.createNoiseTexture(128, {26, 56, 36}, {48, 86, 52}, 813u, true);
        const auto barkTex  = assets.createNoiseTexture(128, {58, 38, 24}, {88, 58, 36}, 814u, true);

        m_terrainMat = assets.createMaterial("OW_TerrainGrassStone", {
            .baseColorFactor = {0.92f, 0.94f, 0.88f, 1.0f},
            .metallicFactor = 0.04f, .roughnessFactor = 0.78f, .normalScale = 0.80f,
        }, grassTex, stoneNrm);
        m_foliageMat = assets.createMaterial("OW_PineNeedles", {
            .baseColorFactor = {0.86f, 0.94f, 0.84f, 1.0f},
            .metallicFactor = 0.02f, .roughnessFactor = 0.76f, .subsurfaceStrength = 0.25f,
        }, pineTex);
        m_trunkMat = assets.createMaterial("OW_PineBark", {
            .baseColorFactor = {0.85f, 0.78f, 0.70f, 1.0f},
            .metallicFactor = 0.02f, .roughnessFactor = 0.86f,
        }, barkTex);

        // Shared procedural pine tree mesh (reused across all chunks!)
        ow_detail::OwGeoBuilder trunk;
        trunk.addCylinder({0, 0, 0}, 0.42f, 0.22f, 4.8f, 8, 0.5f, false);
        m_treeTrunkMesh = trunk.finalize(assets, "OW_SharedPineTrunk");

        ow_detail::OwGeoBuilder crown;
        crown.addCylinder({0, 3.2f, 0}, 2.4f, 0.15f, 3.8f, 9, 0.35f, false);
        crown.addCylinder({0, 5.2f, 0}, 1.8f, 0.10f, 3.4f, 9, 0.35f, false);
        m_treeCrownMesh = crown.finalize(assets, "OW_SharedPineCrown");
        m_materialsReady = true;
    }

    const CachedMesh& getOrBuildChunkMesh(int cx, int cz, int lod, AssetManager& assets) {
        const std::int64_t cacheKey = (packKey(cx, cz) << 1) | (lod & 1);
        if (auto it = m_meshCache.find(cacheKey); it != m_meshCache.end()) {
            return it->second;
        }

        const int res = (lod == 0) ? 16 : 8;
        const float cell = kOpenWorldChunkSize / static_cast<float>(res);
        const float baseX = static_cast<float>(cx) * kOpenWorldChunkSize;
        const float baseZ = static_cast<float>(cz) * kOpenWorldChunkSize;

        std::vector<PBRVertex> verts;
        verts.reserve(static_cast<std::size_t>((res + 1) * (res + 1)));
        for (int gz = 0; gz <= res; ++gz) {
            const float z = baseZ + static_cast<float>(gz) * cell;
            for (int gx = 0; gx <= res; ++gx) {
                const float x = baseX + static_cast<float>(gx) * cell;
                const float y = sampleOpenWorldHeight(x, z);
                const Vec3 n = sampleOpenWorldNormal(x, z);
                PBRVertex v;
                v.pos = {x, y, z};
                v.normal = n;
                v.uv = {x * 0.08f, z * 0.08f};
                v.tangent = {normalize(cross(Vec3{0, 0, 1}, n)), 1.0f};
                verts.push_back(v);
            }
        }

        std::vector<std::uint32_t> indices;
        std::vector<CollisionTriangle> tris;
        const int stride = res + 1;
        for (int gz = 0; gz < res; ++gz) {
            for (int gx = 0; gx < res; ++gx) {
                const float midX = baseX + (static_cast<float>(gx) + 0.5f) * cell;
                const float midZ = baseZ + (static_cast<float>(gz) + 0.5f) * cell;
                if (isTerrainHole(midX, midZ)) continue; // Seamless cave/dungeon opening!

                const std::uint32_t i00 = static_cast<std::uint32_t>(gz * stride + gx);
                const std::uint32_t i10 = i00 + 1;
                const std::uint32_t i01 = i00 + static_cast<std::uint32_t>(stride);
                const std::uint32_t i11 = i01 + 1;
                indices.insert(indices.end(), {i00, i01, i11, i00, i11, i10});
                ow_detail::addTri(tris, verts[i00].pos, verts[i01].pos, verts[i11].pos);
                ow_detail::addTri(tris, verts[i00].pos, verts[i11].pos, verts[i10].pos);
            }
        }

        CachedMesh entry;
        entry.meshId = assets.createMesh(std::format("OW_Chunk_{}_{}_L{}", cx, cz, lod), std::move(verts), indices);
        entry.tris = std::move(tris);
        return m_meshCache.emplace(cacheKey, std::move(entry)).first->second;
    }

    void spawnChunk(int cx, int cz, int lod, AssetManager& assets, Scene& scene, PhysicsWorld& physics) {
        const auto& cached = getOrBuildChunkMesh(cx, cz, lod, assets);
        Entity root = scene.createEntity(std::format("OW_Chunk_{}_{}", cx, cz));
        ow_detail::spawnMeshPart(scene, root, "Terrain", cached.meshId, m_terrainMat, {}, {}, {1, 1, 1}, true, false);

        // Scatter procedural pine trees on valid highlands/forest spots (avoiding water & landmark clearings)
        const float baseX = static_cast<float>(cx) * kOpenWorldChunkSize;
        const float baseZ = static_cast<float>(cz) * kOpenWorldChunkSize;
        for (int t = 0; t < 4; ++t) {
            const float rx = ow_detail::hash2(cx * 17 + t, cz * 31, 421u);
            const float rz = ow_detail::hash2(cx * 23, cz * 19 + t, 919u);
            const float wx = baseX + 6.0f + rx * (kOpenWorldChunkSize - 12.0f);
            const float wz = baseZ + 6.0f + rz * (kOpenWorldChunkSize - 12.0f);
            const float wy = sampleOpenWorldHeight(wx, wz);

            const bool clearStart = (wx * wx + wz * wz) < 28.0f * 28.0f;
            const bool clearCastle = std::abs(wx) < 28.0f && wz > -120.0f && wz < -64.0f;
            const bool clearRoad = std::abs(wx) < 12.0f && wz <= -8.0f && wz >= -76.0f;
            const bool clearCave = std::hypot(wx - 86.0f, wz + 10.0f) < 18.0f;
            const bool clearDung = std::hypot(wx + 88.0f, wz + 18.0f) < 18.0f;
            if (wy < 1.2f || wy > 34.0f || clearStart || clearCastle || clearRoad || clearCave || clearDung) continue;

            const float sc = 0.85f + ow_detail::hash2(cx + t * 5, cz - t * 3, 555u) * 0.65f;
            ow_detail::spawnMeshPart(scene, root, "PineTrunk", m_treeTrunkMesh, m_trunkMat, {wx, wy - 0.1f, wz}, {0, rx * 360.0f, 0}, {sc, sc, sc});
            ow_detail::spawnMeshPart(scene, root, "PineCrown", m_treeCrownMesh, m_foliageMat, {wx, wy - 0.1f, wz}, {0, rx * 360.0f, 0}, {sc, sc, sc});
        }

        const PhysicsBodyId bodyId = physics.addStaticMesh(cached.tris);
        m_activeChunks.emplace(packKey(cx, cz), ActiveChunk{cx, cz, lod, root, bodyId});
    }

    bool m_materialsReady = false;
    MaterialId m_terrainMat = kInvalidAssetId;
    MaterialId m_foliageMat = kInvalidAssetId;
    MaterialId m_trunkMat = kInvalidAssetId;
    MeshId m_treeTrunkMesh = kInvalidAssetId;
    MeshId m_treeCrownMesh = kInvalidAssetId;

    int m_lastCenterX = 0;
    int m_lastCenterZ = 0;
    std::unordered_map<std::int64_t, ActiveChunk> m_activeChunks;
    std::unordered_map<std::int64_t, CachedMesh> m_meshCache;
};

// ============================================================================
// Sculpted 3D Ground Mount (War Steed) & Flying Mount (Celestial Sky Dragon)
// ============================================================================
struct MountVisualRig {
    Entity root = kNullEntity;
    Entity body = kNullEntity;
    Entity leftWing = kNullEntity;
    Entity rightWing = kNullEntity;
    std::vector<Entity> legs;
};

inline MountVisualRig spawnWarSteedMount(AssetManager& assets, Scene& scene, const Vec3& pos) {
    MountVisualRig rig;
    rig.root = scene.createEntity("Mount_WarSteed");
    scene.transform(rig.root).position = pos;
    rig.body = scene.createEntity("WarSteed_Body");
    scene.transform(rig.body).parent = rig.root;

    const auto hideMat = assets.createMaterial("Mount_ObsidianHide", {
        .baseColorFactor = {0.10f, 0.10f, 0.13f, 1.0f},
        .metallicFactor = 0.22f, .roughnessFactor = 0.36f,
        .clearcoatFactor = 0.65f, .clearcoatRoughness = 0.18f, .rimStrength = 0.35f,
    });
    const auto goldMat = assets.createMaterial("Mount_GoldBarding", {
        .baseColorFactor = {0.96f, 0.76f, 0.28f, 1.0f},
        .metallicFactor = 0.94f, .roughnessFactor = 0.18f,
    });
    const auto saddleMat = assets.createMaterial("Mount_CrimsonSaddle", {
        .baseColorFactor = {0.68f, 0.10f, 0.10f, 1.0f},
        .metallicFactor = 0.08f, .roughnessFactor = 0.52f,
    });
    const auto eyeMat = assets.createMaterial("Mount_AmberEyes", {
        .baseColorFactor = {1.0f, 0.78f, 0.22f, 1.0f},
        .emissiveFactor = {2.4f, 1.2f, 0.2f, 1.0f},
    });

    ow_detail::OwGeoBuilder b;
    b.addBox({0.0f, 1.15f, 0.0f}, {0.72f, 0.64f, 1.95f}, 0.5f, false); // barrel torso
    b.addBox({0.0f, 1.56f, 0.85f}, {0.42f, 0.72f, 0.48f}, 0.5f, false); // arched neck
    b.addBox({0.0f, 1.92f, 1.22f}, {0.34f, 0.32f, 0.66f}, 0.5f, false); // head
    b.addBox({0.0f, 1.12f, -1.25f}, {0.18f, 0.65f, 0.28f}, 0.5f, false); // tail
    ow_detail::spawnMeshPart(scene, rig.body, "SteedTorso", b.finalize(assets, "SteedTorso"), hideMat);

    ow_detail::OwGeoBuilder armor;
    armor.addBox({0.0f, 1.38f, 0.88f}, {0.50f, 0.42f, 0.56f}, 0.5f, false); // chest barding
    armor.addBox({0.0f, 1.98f, 1.22f}, {0.38f, 0.18f, 0.56f}, 0.5f, false); // chamfron
    armor.addCrystal({0.0f, 2.08f, 1.36f}, 0.06f, 0.36f, {0.0f, 0.0f, 0.5f}); // Qilin horn
    ow_detail::spawnMeshPart(scene, rig.body, "SteedArmor", armor.finalize(assets, "SteedArmor"), goldMat);

    ow_detail::OwGeoBuilder sad;
    sad.addBox({0.0f, 1.48f, -0.05f}, {0.66f, 0.16f, 0.78f}, 0.5f, false);
    ow_detail::spawnMeshPart(scene, rig.body, "SteedSaddle", sad.finalize(assets, "SteedSaddle"), saddleMat);

    ow_detail::OwGeoBuilder eyes;
    eyes.addBox({-0.16f, 1.96f, 1.42f}, {0.07f, 0.06f, 0.08f}, 1.0f, false);
    eyes.addBox({ 0.16f, 1.96f, 1.42f}, {0.07f, 0.06f, 0.08f}, 1.0f, false);
    ow_detail::spawnMeshPart(scene, rig.body, "SteedEyes", eyes.finalize(assets, "SteedEyes"), eyeMat, {}, {}, {1, 1, 1}, false);

    // 4 articulated galloping legs
    const MeshId legMesh = [&]() {
        ow_detail::OwGeoBuilder lg;
        lg.addBox({0.0f, -0.45f, 0.0f}, {0.20f, 0.90f, 0.22f}, 0.5f, false);
        return lg.finalize(assets, "SteedLeg");
    }();
    for (const Vec3& lp : std::array<Vec3, 4>{{{-0.26f, 0.90f, 0.68f}, {0.26f, 0.90f, 0.68f}, {-0.26f, 0.90f, -0.72f}, {0.26f, 0.90f, -0.72f}}}) {
        rig.legs.push_back(ow_detail::spawnMeshPart(scene, rig.body, "SteedLeg", legMesh, hideMat, lp));
    }
    return rig;
}

inline MountVisualRig spawnSkyDragonMount(AssetManager& assets, Scene& scene, const Vec3& pos) {
    MountVisualRig rig;
    rig.root = scene.createEntity("Mount_SkyDragon");
    scene.transform(rig.root).position = pos;
    rig.body = scene.createEntity("SkyDragon_Body");
    scene.transform(rig.body).parent = rig.root;

    const auto scaleMat = assets.createMaterial("Dragon_AzureScales", {
        .baseColorFactor = {0.08f, 0.34f, 0.44f, 1.0f},
        .metallicFactor = 0.58f, .roughnessFactor = 0.28f,
        .clearcoatFactor = 0.85f, .clearcoatRoughness = 0.14f, .rimStrength = 0.45f,
    });
    const auto goldMat = assets.createMaterial("Dragon_GoldCrest", {
        .baseColorFactor = {0.98f, 0.78f, 0.26f, 1.0f},
        .emissiveFactor = {0.35f, 0.22f, 0.04f, 1.0f},
        .metallicFactor = 0.94f, .roughnessFactor = 0.18f,
    });
    const auto wingMat = assets.createMaterial("Dragon_MembraneWing", {
        .baseColorFactor = {0.14f, 0.62f, 0.68f, 1.0f},
        .emissiveFactor = {0.08f, 0.28f, 0.32f, 1.0f},
        .metallicFactor = 0.18f, .roughnessFactor = 0.38f, .subsurfaceStrength = 0.75f,
    });

    ow_detail::OwGeoBuilder b;
    b.addBox({0.0f, 0.95f, 0.0f}, {0.95f, 0.68f, 2.55f}, 0.5f, false); // dragon body
    b.addBox({0.0f, 1.32f, 1.48f}, {0.58f, 0.50f, 0.95f}, 0.5f, false); // neck
    b.addBox({0.0f, 1.56f, 2.25f}, {0.52f, 0.42f, 0.92f}, 0.5f, false); // horned snout
    b.addBox({0.0f, 0.92f, -1.95f}, {0.55f, 0.42f, 1.75f}, 0.5f, false); // tail base
    b.addBox({0.0f, 0.85f, -3.25f}, {0.26f, 0.22f, 1.45f}, 0.5f, false); // tail tip
    ow_detail::spawnMeshPart(scene, rig.body, "DragonTorso", b.finalize(assets, "DragonTorso"), scaleMat);

    ow_detail::OwGeoBuilder crest;
    crest.addCrystal({-0.22f, 1.72f, 2.08f}, 0.07f, 0.75f, {-0.35f, 0.0f, -0.55f});
    crest.addCrystal({ 0.22f, 1.72f, 2.08f}, 0.07f, 0.75f, { 0.35f, 0.0f, -0.55f});
    crest.addBox({0.0f, 1.34f, -0.05f}, {0.72f, 0.14f, 0.82f}, 0.5f, false); // gilded saddle
    ow_detail::spawnMeshPart(scene, rig.body, "DragonCrest", crest.finalize(assets, "DragonCrest"), goldMat);

    // Articulated sweeping Left / Right Wings
    ow_detail::OwGeoBuilder lw;
    lw.addBox({-1.65f, 0.0f, -0.08f}, {3.3f, 0.10f, 1.35f}, 0.35f, false);
    lw.addBox({-3.65f, -0.05f, -0.35f}, {1.6f, 0.07f, 0.92f}, 0.35f, false);
    rig.leftWing = ow_detail::spawnMeshPart(scene, rig.body, "DragonWingL", lw.finalize(assets, "DragonWingL"), wingMat, {-0.46f, 1.25f, 0.25f});

    ow_detail::OwGeoBuilder rw;
    rw.addBox({ 1.65f, 0.0f, -0.08f}, {3.3f, 0.10f, 1.35f}, 0.35f, false);
    rw.addBox({ 3.65f, -0.05f, -0.35f}, {1.6f, 0.07f, 0.92f}, 0.35f, false);
    rig.rightWing = ow_detail::spawnMeshPart(scene, rig.body, "DragonWingR", rw.finalize(assets, "DragonWingR"), wingMat, { 0.46f, 1.25f, 0.25f});
    return rig;
}

} // namespace vge
