export module vge:wow_world;

import std;
import :math;
import :asset;
import :physics;

export namespace vge {

struct WorldChunkSpawn {
    std::string name;
    MeshId mesh = kInvalidAssetId;
    MaterialId material = kInvalidAssetId;
    bool castShadow = true;
};

struct WorldLightSpawn {
    std::string name;
    Vec3 position{};
    Vec3 color{1.0f, 0.72f, 0.35f};
    float intensity = 14.0f;
    float range = 16.0f;
};

struct WorldSceneAsset {
    std::string name;
    AABB bounds{};
    Vec3 appliedOffset{0.0f, 0.0f, 0.0f}; // Shared recenter offset so appended tiles/WMOs align cleanly
    Vec3 suggestedSpawn{0.0f, 0.5f, 4.0f};
    std::vector<WorldChunkSpawn> chunks;
    std::vector<WorldLightSpawn> lights;
};

namespace world_detail {

inline std::vector<std::uint8_t> readBin(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) {
        throw std::runtime_error(std::format("Failed to open file: {}", path.string()));
    }
    const auto sz = static_cast<std::size_t>(file.tellg());
    std::vector<std::uint8_t> buf(sz);
    file.seekg(0);
    file.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(sz));
    return buf;
}

template <typename T>
inline T readVal(std::span<const std::uint8_t> data, std::size_t off) {
    T v{};
    if (off + sizeof(T) <= data.size()) {
        std::memcpy(&v, data.data() + off, sizeof(T));
    }
    return v;
}

inline bool matchReversedFourCC(const std::uint8_t* p, const char (&fourcc)[5]) noexcept {
    // WoW IFF files store chunk tags reversed on little-endian (e.g. "MOHD" -> "DHOM")
    return (p[0] == fourcc[3] && p[1] == fourcc[2] && p[2] == fourcc[1] && p[3] == fourcc[0])
        || (p[0] == fourcc[0] && p[1] == fourcc[1] && p[2] == fourcc[2] && p[3] == fourcc[3]);
}

inline Vec3 wowToEngine(float wx, float wy, float wz) noexcept {
    return {-wy, wz, wx};
}

inline std::string trimWs(std::string_view sv) {
    const auto first = sv.find_first_not_of(" \t\r\n");
    if (first == std::string_view::npos) return {};
    const auto last = sv.find_last_not_of(" \t\r\n");
    return std::string(sv.substr(first, last - first + 1));
}

inline std::optional<std::filesystem::path> resolveWorldTexture(const std::filesystem::path& baseDir, std::string rawPath) {
    namespace fs = std::filesystem;
    if (rawPath.empty()) return std::nullopt;
    std::ranges::replace(rawPath, '\\', '/');
    const fs::path rel(rawPath);
    const fs::path fname = rel.filename();

    const std::array candidates{
        baseDir / rel,
        baseDir / fname,
        baseDir / "textures" / fname,
        baseDir.parent_path() / rel,
        baseDir.parent_path() / "textures" / fname,
    };
    for (const auto& c : candidates) {
        if (fs::exists(c)) return c;
        auto png = c;
        png.replace_extension(".png");
        if (fs::exists(png)) return png;
        auto blp = c;
        blp.replace_extension(".blp");
        if (fs::exists(blp)) return blp;
    }
    return std::nullopt;
}

inline void registerMeshIntoCollision(
    CollisionWorld& collision,
    std::span<const PBRVertex> verts,
    std::span<const std::uint32_t> indices
) {
    for (std::size_t i = 0; i + 2 < indices.size(); i += 3) {
        const auto i0 = indices[i + 0];
        const auto i1 = indices[i + 1];
        const auto i2 = indices[i + 2];
        if (i0 < verts.size() && i1 < verts.size() && i2 < verts.size()) {
            collision.addTriangle(verts[i0].pos, verts[i1].pos, verts[i2].pos);
        }
    }
}

inline void computeNormalsIfMissing(std::vector<PBRVertex>& verts, std::span<const std::uint32_t> indices) {
    for (std::size_t i = 0; i + 2 < indices.size(); i += 3) {
        auto& v0 = verts[indices[i + 0]];
        auto& v1 = verts[indices[i + 1]];
        auto& v2 = verts[indices[i + 2]];
        if (length(v0.normal) < 0.1f || length(v1.normal) < 0.1f || length(v2.normal) < 0.1f) {
            const Vec3 n = normalize(cross(v1.pos - v0.pos, v2.pos - v0.pos));
            if (length(v0.normal) < 0.1f) v0.normal = n;
            if (length(v1.normal) < 0.1f) v1.normal = n;
            if (length(v2.normal) < 0.1f) v2.normal = n;
        }
    }
}

} // namespace world_detail

// ============================================================================
// 1. Wavefront .obj + .mtl World Loader (wow.export Map Tiles & Stormwind WMO)
// ============================================================================
inline WorldSceneAsset loadObjWorld(
    AssetManager& assets,
    CollisionWorld& collision,
    const std::filesystem::path& objPath,
    bool recenterLargeCoords = true,
    std::optional<Vec3> fixedOffset = std::nullopt,
    const Mat4& instanceTransform = Mat4::identity()
) {
    namespace fs = std::filesystem;

    std::ifstream file(objPath);
    if (!file) {
        throw std::runtime_error(std::format("Failed to open OBJ file: {}", objPath.string()));
    }

    const fs::path baseDir = objPath.parent_path();
    std::unordered_map<std::string, MaterialId> materials;

    auto parseMtl = [&](const fs::path& mtlPath) {
        std::ifstream mf(mtlPath);
        if (!mf) return;

        std::string curName;
        PBRMaterialParams curParams{};
        curParams.roughnessFactor = 0.78f;
        curParams.metallicFactor = 0.05f;
        TextureId curAlbedo = kInvalidAssetId;
        TextureId curNormal = kInvalidAssetId;

        auto flushMat = [&]() {
            if (curName.empty()) return;
            if (!materials.contains(curName)) {
                materials[curName] = assets.createMaterial(curName, curParams, curAlbedo, curNormal);
            }
        };

        std::string line;
        while (std::getline(mf, line)) {
            const std::string t = world_detail::trimWs(line);
            if (t.empty() || t[0] == '#') continue;

            std::istringstream iss(t);
            std::string tok;
            iss >> tok;
            if (tok == "newmtl") {
                flushMat();
                std::getline(iss, curName);
                curName = world_detail::trimWs(curName);
                curParams = PBRMaterialParams{};
                curParams.roughnessFactor = 0.78f;
                curParams.metallicFactor = 0.05f;
                curAlbedo = kInvalidAssetId;
                curNormal = kInvalidAssetId;
            } else if (tok == "Kd") {
                float r = 1, g = 1, b = 1;
                iss >> r >> g >> b;
                curParams.baseColorFactor = {r, g, b, curParams.baseColorFactor.w};
            } else if (tok == "d") {
                float a = 1.0f;
                iss >> a;
                curParams.baseColorFactor.w = a;
            } else if (tok == "map_Kd") {
                std::string texStr;
                std::getline(iss, texStr);
                texStr = world_detail::trimWs(texStr);
                if (auto found = world_detail::resolveWorldTexture(mtlPath.parent_path(), texStr)) {
                    try { curAlbedo = assets.loadTexture(*found, true); } catch (...) {}
                }
            } else if (tok == "map_Bump" || tok == "bump" || tok == "norm") {
                std::string texStr;
                std::getline(iss, texStr);
                texStr = world_detail::trimWs(texStr);
                if (auto found = world_detail::resolveWorldTexture(mtlPath.parent_path(), texStr)) {
                    try { curNormal = assets.loadTexture(*found, false); } catch (...) {}
                }
            }
        }
        flushMat();
    };

    std::vector<Vec3> positions;
    std::vector<Vec3> normals;
    std::vector<Vec2> uvs;
    positions.reserve(65536);
    normals.reserve(65536);
    uvs.reserve(65536);

    struct BatchData {
        std::vector<PBRVertex> verts;
        std::vector<std::uint32_t> indices;
    };
    std::unordered_map<std::string, BatchData> batches;
    std::vector<std::string> batchOrder;
    std::string currentMat = "__default__";

    auto getBatch = [&](const std::string& matName) -> BatchData& {
        auto [it, inserted] = batches.try_emplace(matName);
        if (inserted) batchOrder.push_back(matName);
        return it->second;
    };

    auto parseIdx = [](std::string_view sv, std::size_t count) -> std::int64_t {
        if (sv.empty()) return -1;
        std::int64_t val = 0;
        const auto [ptr, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), val);
        if (ec != std::errc{}) return -1;
        if (val > 0) return val - 1;
        if (val < 0) return static_cast<std::int64_t>(count) + val;
        return -1;
    };

    AABB rawBounds{};
    std::string line;
    while (std::getline(file, line)) {
        if (line.empty() || line[0] == '#') continue;
        if (line.starts_with("v ")) {
            float x = 0, y = 0, z = 0;
            std::istringstream iss(line.substr(2));
            iss >> x >> y >> z;
            positions.push_back({x, y, z});
            rawBounds.expand({x, y, z});
        } else if (line.starts_with("vn ")) {
            float x = 0, y = 1, z = 0;
            std::istringstream iss(line.substr(3));
            iss >> x >> y >> z;
            normals.push_back(normalize({x, y, z}));
        } else if (line.starts_with("vt ")) {
            float u = 0, v = 0;
            std::istringstream iss(line.substr(3));
            iss >> u >> v;
            // OBJ v=0 is bottom, Vulkan/stb_image v=0 is top
            uvs.push_back({u, 1.0f - v});
        } else if (line.starts_with("mtllib ")) {
            const std::string mtlRel = world_detail::trimWs(line.substr(7));
            parseMtl(baseDir / mtlRel);
        } else if (line.starts_with("usemtl ")) {
            currentMat = world_detail::trimWs(line.substr(7));
            if (currentMat.empty()) currentMat = "__default__";
        } else if (line.starts_with("f ")) {
            auto& batch = getBatch(currentMat);
            std::vector<PBRVertex> poly;
            std::string_view rest(line.data() + 2, line.size() - 2);
            std::size_t pos = 0;
            while (pos < rest.size()) {
                while (pos < rest.size() && (rest[pos] == ' ' || rest[pos] == '\t' || rest[pos] == '\r')) ++pos;
                if (pos >= rest.size()) break;
                std::size_t end = pos;
                while (end < rest.size() && rest[end] != ' ' && rest[end] != '\t' && rest[end] != '\r') ++end;
                std::string_view tok = rest.substr(pos, end - pos);
                pos = end;

                const std::size_t s1 = tok.find('/');
                const std::size_t s2 = (s1 != std::string_view::npos) ? tok.find('/', s1 + 1) : std::string_view::npos;
                const auto pIdx = parseIdx(tok.substr(0, s1), positions.size());
                const auto tIdx = (s1 != std::string_view::npos) ? parseIdx(tok.substr(s1 + 1, s2 == std::string_view::npos ? std::string_view::npos : (s2 - s1 - 1)), uvs.size()) : -1;
                const auto nIdx = (s2 != std::string_view::npos) ? parseIdx(tok.substr(s2 + 1), normals.size()) : -1;

                if (pIdx < 0 || static_cast<std::size_t>(pIdx) >= positions.size()) continue;
                PBRVertex v{};
                v.pos = positions[static_cast<std::size_t>(pIdx)];
                v.normal = (nIdx >= 0 && static_cast<std::size_t>(nIdx) < normals.size())
                    ? normals[static_cast<std::size_t>(nIdx)] : Vec3{0.0f, 0.0f, 0.0f};
                v.uv = (tIdx >= 0 && static_cast<std::size_t>(tIdx) < uvs.size())
                    ? uvs[static_cast<std::size_t>(tIdx)] : Vec2{0.0f, 0.0f};
                v.tangent = {0.0f, 0.0f, 0.0f, 0.0f};
                poly.push_back(v);
            }

            if (poly.size() >= 3) {
                const std::uint32_t baseV = static_cast<std::uint32_t>(batch.verts.size());
                for (const auto& pv : poly) batch.verts.push_back(pv);
                for (std::size_t k = 1; k + 1 < poly.size(); ++k) {
                    batch.indices.push_back(baseV);
                    batch.indices.push_back(baseV + static_cast<std::uint32_t>(k));
                    batch.indices.push_back(baseV + static_cast<std::uint32_t>(k + 1));
                }
            }
        }
    }

    // Recenter large world coordinates (e.g., Stormwind tiles at x=-8900) near (0, 0, 0)
    Vec3 offset{0.0f, 0.0f, 0.0f};
    if (fixedOffset.has_value()) {
        offset = *fixedOffset;
    } else if (recenterLargeCoords && !positions.empty()) {
        const Vec3 c = rawBounds.center();
        if (std::abs(c.x) > 50.0f || std::abs(c.z) > 50.0f || std::abs(rawBounds.min.y) > 50.0f) {
            offset = {-c.x, -rawBounds.min.y, -c.z};
        }
    }

    auto applyXform = [&](const Vec3& p) noexcept -> Vec3 {
        return {
            instanceTransform.at(0, 0) * p.x + instanceTransform.at(1, 0) * p.y + instanceTransform.at(2, 0) * p.z + instanceTransform.at(3, 0) + offset.x,
            instanceTransform.at(0, 1) * p.x + instanceTransform.at(1, 1) * p.y + instanceTransform.at(2, 1) * p.z + instanceTransform.at(3, 1) + offset.y,
            instanceTransform.at(0, 2) * p.x + instanceTransform.at(1, 2) * p.y + instanceTransform.at(2, 2) * p.z + instanceTransform.at(3, 2) + offset.z,
        };
    };

    MaterialId defaultMat = assets.createMaterial(
        objPath.stem().string() + "_Default",
        PBRMaterialParams{.baseColorFactor = {0.78f, 0.80f, 0.84f, 1.0f}, .roughnessFactor = 0.82f}
    );

    WorldSceneAsset world;
    world.name = objPath.stem().string();
    world.appliedOffset = offset;
    std::size_t totalTris = 0;

    for (const auto& matName : batchOrder) {
        auto& b = batches[matName];
        if (b.indices.size() < 3) continue;

        for (auto& v : b.verts) {
            v.pos = applyXform(v.pos);
            world.bounds.expand(v.pos);
        }
        world_detail::computeNormalsIfMissing(b.verts, b.indices);
        world_detail::registerMeshIntoCollision(collision, b.verts, b.indices);
        totalTris += b.indices.size() / 3;

        const MaterialId matId = materials.contains(matName) ? materials[matName] : defaultMat;
        const MeshId meshId = assets.createMesh(std::format("{}_{}", world.name, matName), std::move(b.verts), b.indices);
        world.chunks.push_back(WorldChunkSpawn{
            .name = std::format("OBJ_{}", matName),
            .mesh = meshId,
            .material = matId,
            .castShadow = true,
        });
    }

    // Automatically parse companion wow.export `*_ModelPlacementInformation.csv` if present alongside an ADT map OBJ!
    if (!fixedOffset.has_value()) {
        const fs::path csvPath = baseDir / (objPath.stem().string() + "_ModelPlacementInformation.csv");
        if (fs::exists(csvPath)) {
            std::ifstream csv(csvPath);
            std::string csvLine;
            std::getline(csv, csvLine); // Skip header: ModelFile;PositionX;PositionY;PositionZ;RotationX;RotationY;RotationZ;ScaleFactor...
            std::uint32_t placedProps = 0;
            constexpr std::uint32_t kMaxAutoProps = 80; // Cap per tile to keep load times snappy
            while (placedProps < kMaxAutoProps && std::getline(csv, csvLine)) {
                if (csvLine.empty()) continue;
                std::vector<std::string> cols;
                std::stringstream ss(csvLine);
                std::string cell;
                while (std::getline(ss, cell, ';')) cols.push_back(world_detail::trimWs(cell));
                if (cols.size() < 8) continue;

                std::string relModel = cols[0];
                std::ranges::replace(relModel, '\\', '/');
                fs::path propPath = baseDir / relModel;
                if (!fs::exists(propPath)) continue;
                if (propPath.extension() != ".obj") continue;

                try {
                    const float px = std::stof(cols[1]);
                    const float py = std::stof(cols[2]);
                    const float pz = std::stof(cols[3]);
                    const float rx = std::stof(cols[4]);
                    const float ry = std::stof(cols[5]);
                    const float rz = std::stof(cols[6]);
                    const float sc = std::max(0.01f, std::stof(cols[7]));

                    const Mat4 propMat = Mat4::translate({px, py, pz})
                                       * Mat4::rotateEulerXYZ({rx, ry, rz})
                                       * Mat4::scale({sc, sc, sc});
                    auto subWorld = loadObjWorld(assets, collision, propPath, false, offset, propMat);
                    for (auto& ch : subWorld.chunks) {
                        world.chunks.push_back(std::move(ch));
                    }
                    world.bounds.expand(subWorld.bounds.min);
                    world.bounds.expand(subWorld.bounds.max);
                    ++placedProps;
                } catch (...) {}
            }
            if (placedProps > 0) {
                std::println("[VGE World] Auto-placed {} WMO/M2 models from {}", placedProps, csvPath.filename().string());
            }
        }
    }

    const Vec3 ctr = world.bounds.center();
    world.suggestedSpawn = collision.findSafeSpawnPoint({ctr.x, ctr.z});

    std::println("[VGE World] Loaded OBJ '{}' ({} material batches, {} triangles, bounds {:.1f}x{:.1f}x{:.1f}m)",
        world.name, world.chunks.size(), totalTris,
        world.bounds.max.x - world.bounds.min.x,
        world.bounds.max.y - world.bounds.min.y,
        world.bounds.max.z - world.bounds.min.z);
    return world;
}

// ============================================================================
// 2. Native World of Warcraft .wmo Loader (Stormwind Keep, Buildings, Cities)
// ============================================================================
inline WorldSceneAsset loadWowWmo(
    AssetManager& assets,
    CollisionWorld& collision,
    const std::filesystem::path& rootWmoPath
) {
    namespace fs = std::filesystem;

    const auto rootBytes = world_detail::readBin(rootWmoPath);
    const fs::path baseDir = rootWmoPath.parent_path();

    std::uint32_t groupCount = 0;
    std::span<const std::uint8_t> motxSpan;
    std::span<const std::uint8_t> momtSpan;

    std::size_t cursor = 0;
    while (cursor + 8 <= rootBytes.size()) {
        const std::uint8_t* hdr = rootBytes.data() + cursor;
        const std::uint32_t sz = world_detail::readVal<std::uint32_t>(rootBytes, cursor + 4);
        cursor += 8;
        if (cursor + sz > rootBytes.size()) break;

        if (world_detail::matchReversedFourCC(hdr, "MOHD") && sz >= 16) {
            groupCount = world_detail::readVal<std::uint32_t>(rootBytes, cursor + 4);
        } else if (world_detail::matchReversedFourCC(hdr, "MOTX")) {
            motxSpan = std::span<const std::uint8_t>(rootBytes.data() + cursor, sz);
        } else if (world_detail::matchReversedFourCC(hdr, "MOMT")) {
            momtSpan = std::span<const std::uint8_t>(rootBytes.data() + cursor, sz);
        }
        cursor += sz;
    }

    auto readMotxString = [&](std::uint32_t off) -> std::string {
        if (off >= motxSpan.size()) return {};
        const char* start = reinterpret_cast<const char*>(motxSpan.data() + off);
        const std::size_t maxLen = motxSpan.size() - off;
        std::size_t len = 0;
        while (len < maxLen && start[len] != '\0') ++len;
        return std::string(start, len);
    };

    // Parse MOMT materials (64 bytes each)
    const std::size_t matCount = momtSpan.size() / 64;
    std::vector<MaterialId> wmoMaterials(std::max<std::size_t>(1, matCount), kInvalidAssetId);
    for (std::size_t i = 0; i < matCount; ++i) {
        const std::uint32_t tex1Off = world_detail::readVal<std::uint32_t>(momtSpan, i * 64 + 12);
        const std::string texPathStr = readMotxString(tex1Off);
        TextureId albedo = kInvalidAssetId;
        if (auto found = world_detail::resolveWorldTexture(baseDir, texPathStr)) {
            try { albedo = assets.loadTexture(*found, true); } catch (...) {}
        }
        wmoMaterials[i] = assets.createMaterial(
            std::format("{}_WmoMat_{}", rootWmoPath.stem().string(), i),
            PBRMaterialParams{.baseColorFactor = {0.88f, 0.88f, 0.88f, 1.0f}, .roughnessFactor = 0.78f},
            albedo
        );
    }
    if (matCount == 0) {
        wmoMaterials[0] = assets.createMaterial(rootWmoPath.stem().string() + "_Default");
    }

    // Collect all group files: <stem>_000.wmo .. <stem>_NNN.wmo
    std::vector<fs::path> groupFiles;
    const std::uint32_t maxGroups = (groupCount > 0) ? groupCount : 512u;
    for (std::uint32_t g = 0; g < maxGroups; ++g) {
        const fs::path gp = baseDir / std::format("{}_{:03d}.wmo", rootWmoPath.stem().string(), g);
        if (fs::exists(gp)) {
            groupFiles.push_back(gp);
        } else if (groupCount == 0 && g > 8) {
            break;
        }
    }
    if (groupFiles.empty()) {
        throw std::runtime_error(std::format(
            "No WMO group files found for '{}' (expected '{}_000.wmo')",
            rootWmoPath.filename().string(), rootWmoPath.stem().string()
        ));
    }

    struct RawGroup {
        std::string name;
        std::vector<PBRVertex> verts;
        std::vector<std::uint32_t> indices;
        MaterialId material = kInvalidAssetId;
    };
    std::vector<RawGroup> parsedGroups;
    AABB rawBounds{};

    for (const auto& gp : groupFiles) {
        const auto gBytes = world_detail::readBin(gp);
        std::span<const std::uint8_t> mogpSub;

        std::size_t gc = 0;
        while (gc + 8 <= gBytes.size()) {
            const std::uint8_t* gh = gBytes.data() + gc;
            const std::uint32_t gsz = world_detail::readVal<std::uint32_t>(gBytes, gc + 4);
            gc += 8;
            if (gc + gsz > gBytes.size()) break;
            if (world_detail::matchReversedFourCC(gh, "MOGP") && gsz > 68) {
                mogpSub = std::span<const std::uint8_t>(gBytes.data() + gc + 68, gsz - 68);
                break;
            }
            gc += gsz;
        }
        if (mogpSub.empty()) continue;

        std::vector<Vec3> gPos;
        std::vector<Vec3> gNorm;
        std::vector<Vec2> gUv;
        std::vector<std::uint16_t> gIdx;
        struct WmoBatch { std::uint32_t startIdx; std::uint16_t count; std::uint8_t matId; };
        std::vector<WmoBatch> gBatches;

        std::size_t sc = 0;
        while (sc + 8 <= mogpSub.size()) {
            const std::uint8_t* sh = mogpSub.data() + sc;
            const std::uint32_t ssz = world_detail::readVal<std::uint32_t>(mogpSub, sc + 4);
            sc += 8;
            if (sc + ssz > mogpSub.size()) break;

            if (world_detail::matchReversedFourCC(sh, "MOVT")) {
                const std::size_t n = ssz / 12;
                gPos.resize(n);
                for (std::size_t i = 0; i < n; ++i) {
                    const float wx = world_detail::readVal<float>(mogpSub, sc + i * 12 + 0);
                    const float wy = world_detail::readVal<float>(mogpSub, sc + i * 12 + 4);
                    const float wz = world_detail::readVal<float>(mogpSub, sc + i * 12 + 8);
                    gPos[i] = world_detail::wowToEngine(wx, wy, wz);
                    rawBounds.expand(gPos[i]);
                }
            } else if (world_detail::matchReversedFourCC(sh, "MONR")) {
                const std::size_t n = ssz / 12;
                gNorm.resize(n);
                for (std::size_t i = 0; i < n; ++i) {
                    const float wx = world_detail::readVal<float>(mogpSub, sc + i * 12 + 0);
                    const float wy = world_detail::readVal<float>(mogpSub, sc + i * 12 + 4);
                    const float wz = world_detail::readVal<float>(mogpSub, sc + i * 12 + 8);
                    gNorm[i] = normalize(world_detail::wowToEngine(wx, wy, wz));
                }
            } else if (world_detail::matchReversedFourCC(sh, "MOTV") && gUv.empty()) {
                const std::size_t n = ssz / 8;
                gUv.resize(n);
                for (std::size_t i = 0; i < n; ++i) {
                    gUv[i] = {
                        world_detail::readVal<float>(mogpSub, sc + i * 8 + 0),
                        world_detail::readVal<float>(mogpSub, sc + i * 8 + 4),
                    };
                }
            } else if (world_detail::matchReversedFourCC(sh, "MOVI")) {
                const std::size_t n = ssz / 2;
                gIdx.resize(n);
                for (std::size_t i = 0; i < n; ++i) {
                    gIdx[i] = world_detail::readVal<std::uint16_t>(mogpSub, sc + i * 2);
                }
            } else if (world_detail::matchReversedFourCC(sh, "MOBA")) {
                const std::size_t n = ssz / 24;
                for (std::size_t i = 0; i < n; ++i) {
                    const std::size_t bo = sc + i * 24;
                    gBatches.push_back(WmoBatch{
                        .startIdx = world_detail::readVal<std::uint32_t>(mogpSub, bo + 12),
                        .count    = world_detail::readVal<std::uint16_t>(mogpSub, bo + 16),
                        .matId    = mogpSub[bo + 23],
                    });
                }
            }
            sc += ssz;
        }

        if (gPos.empty() || gIdx.size() < 3) continue;
        if (gBatches.empty()) {
            gBatches.push_back({0u, static_cast<std::uint16_t>(std::min<std::size_t>(gIdx.size(), 65535)), 0u});
        }

        for (std::size_t bi = 0; bi < gBatches.size(); ++bi) {
            const auto& bat = gBatches[bi];
            if (bat.count < 3 || bat.startIdx + bat.count > gIdx.size()) continue;

            RawGroup rg;
            rg.name = std::format("{}_b{}", gp.stem().string(), bi);
            rg.material = wmoMaterials[std::min<std::size_t>(bat.matId, wmoMaterials.size() - 1)];

            std::unordered_map<std::uint16_t, std::uint32_t> remap;
            rg.indices.reserve(bat.count);
            for (std::uint32_t k = 0; k < bat.count; ++k) {
                const std::uint16_t vi = gIdx[bat.startIdx + k];
                if (vi >= gPos.size()) continue;
                auto [it, ins] = remap.emplace(vi, static_cast<std::uint32_t>(rg.verts.size()));
                if (ins) {
                    rg.verts.push_back(PBRVertex{
                        .pos = gPos[vi],
                        .normal = (vi < gNorm.size()) ? gNorm[vi] : Vec3{0, 1, 0},
                        .uv = (vi < gUv.size()) ? gUv[vi] : Vec2{0, 0},
                        .tangent = {0, 0, 0, 0},
                    });
                }
                rg.indices.push_back(it->second);
            }
            if (rg.indices.size() >= 3) {
                parsedGroups.push_back(std::move(rg));
            }
        }
    }

    const Vec3 c = rawBounds.center();
    const Vec3 offset{-c.x, -rawBounds.min.y, -c.z};

    WorldSceneAsset world;
    world.name = rootWmoPath.stem().string();
    std::size_t totalTris = 0;

    for (auto& rg : parsedGroups) {
        for (auto& v : rg.verts) {
            v.pos += offset;
            world.bounds.expand(v.pos);
        }
        world_detail::registerMeshIntoCollision(collision, rg.verts, rg.indices);
        totalTris += rg.indices.size() / 3;
        const MeshId meshId = assets.createMesh(rg.name, std::move(rg.verts), rg.indices);
        world.chunks.push_back({rg.name, meshId, rg.material, true});
    }

    const Vec3 ctr = world.bounds.center();
    world.suggestedSpawn = collision.findSafeSpawnPoint({ctr.x, ctr.z});

    std::println("[VGE World] Loaded WoW WMO '{}' ({} groups -> {} batches, {} triangles)",
        world.name, groupFiles.size(), world.chunks.size(), totalTris);
    return world;
}

// ============================================================================
// 3. Native World of Warcraft .adt Terrain Tile Loader (16x16 MCNK Heightmap)
// ============================================================================
inline WorldSceneAsset loadWowAdt(
    AssetManager& assets,
    CollisionWorld& collision,
    const std::filesystem::path& adtPath
) {
    namespace fs = std::filesystem;

    const auto bytes = world_detail::readBin(adtPath);
    const fs::path baseDir = adtPath.parent_path();

    // Parse MTEX texture names (also check Cataclysm+ split `_tex0.adt`)
    std::vector<std::string> texNames;
    auto parseMtex = [&](std::span<const std::uint8_t> data) {
        std::size_t cur = 0;
        while (cur + 8 <= data.size()) {
            const std::uint8_t* hdr = data.data() + cur;
            const std::uint32_t sz = world_detail::readVal<std::uint32_t>(data, cur + 4);
            cur += 8;
            if (cur + sz > data.size()) break;
            if (world_detail::matchReversedFourCC(hdr, "MTEX")) {
                std::size_t p = cur;
                while (p < cur + sz) {
                    const char* s = reinterpret_cast<const char*>(data.data() + p);
                    std::size_t len = 0;
                    while (p + len < cur + sz && s[len] != '\0') ++len;
                    if (len > 0) texNames.emplace_back(s, len);
                    p += len + 1;
                }
            }
            cur += sz;
        }
    };
    parseMtex(bytes);
    if (texNames.empty()) {
        const fs::path tex0 = baseDir / (adtPath.stem().string() + "_tex0.adt");
        if (fs::exists(tex0)) {
            const auto tBytes = world_detail::readBin(tex0);
            parseMtex(tBytes);
        }
    }

    TextureId terrainTex = kInvalidAssetId;
    for (const auto& tn : texNames) {
        if (auto found = world_detail::resolveWorldTexture(baseDir, tn)) {
            try {
                terrainTex = assets.loadTexture(*found, true);
                break;
            } catch (...) {}
        }
    }

    MaterialId terrainMat = assets.createMaterial(
        adtPath.stem().string() + "_TerrainMat",
        PBRMaterialParams{
            .baseColorFactor = (terrainTex != kInvalidAssetId) ? Vec4{1.0f, 1.0f, 1.0f, 1.0f} : Vec4{0.34f, 0.50f, 0.28f, 1.0f},
            .metallicFactor = 0.0f,
            .roughnessFactor = 0.88f,
        },
        terrainTex
    );

    constexpr float kTileSize = 533.33333f;
    constexpr float kChunkSize = kTileSize / 16.0f;
    constexpr float kUnitSize = kChunkSize / 8.0f;

    std::vector<PBRVertex> allVerts;
    std::vector<std::uint32_t> allIndices;
    allVerts.reserve(256 * 145);
    allIndices.reserve(256 * 256 * 3);
    AABB rawBounds{};

    std::size_t cursor = 0;
    std::uint32_t chunkCount = 0;
    while (cursor + 8 <= bytes.size()) {
        const std::uint8_t* hdr = bytes.data() + cursor;
        const std::uint32_t sz = world_detail::readVal<std::uint32_t>(bytes, cursor + 4);
        cursor += 8;
        if (cursor + sz > bytes.size()) break;

        if (world_detail::matchReversedFourCC(hdr, "MCNK") && sz > 128) {
            const float posX = world_detail::readVal<float>(bytes, cursor + 0x68);
            const float posY = world_detail::readVal<float>(bytes, cursor + 0x6C);
            const float posZ = world_detail::readVal<float>(bytes, cursor + 0x70);

            std::array<float, 145> heights{};
            std::array<Vec3, 145> norms{};
            norms.fill({0.0f, 1.0f, 0.0f});
            bool hasHeights = false;

            std::size_t sc = cursor + 128;
            const std::size_t endChunk = cursor + sz;
            while (sc + 8 <= endChunk) {
                const std::uint8_t* sh = bytes.data() + sc;
                const std::uint32_t ssz = world_detail::readVal<std::uint32_t>(bytes, sc + 4);
                sc += 8;
                if (sc + ssz > endChunk) break;

                if (world_detail::matchReversedFourCC(sh, "MCVT") && ssz >= 145 * 4) {
                    for (std::size_t i = 0; i < 145; ++i) {
                        heights[i] = world_detail::readVal<float>(bytes, sc + i * 4);
                    }
                    hasHeights = true;
                } else if (world_detail::matchReversedFourCC(sh, "MCNR") && ssz >= 145 * 3) {
                    for (std::size_t i = 0; i < 145; ++i) {
                        const auto nx = static_cast<std::int8_t>(bytes[sc + i * 3 + 0]) / 127.0f;
                        const auto ny = static_cast<std::int8_t>(bytes[sc + i * 3 + 1]) / 127.0f;
                        const auto nz = static_cast<std::int8_t>(bytes[sc + i * 3 + 2]) / 127.0f;
                        norms[i] = normalize(world_detail::wowToEngine(nx, ny, nz));
                    }
                }
                sc += ssz;
            }

            if (hasHeights) {
                const std::uint32_t baseV = static_cast<std::uint32_t>(allVerts.size());
                // Build 145 interleaved vertices (9 outer, 8 inner, ..., 9 outer)
                std::size_t idx = 0;
                for (int row = 0; row < 17; ++row) {
                    const bool isInner = (row & 1) != 0;
                    const int cols = isInner ? 8 : 9;
                    for (int col = 0; col < cols; ++col) {
                        const float wx = posX - (static_cast<float>(row) * 0.5f) * kUnitSize;
                        const float wy = posY - (static_cast<float>(col) + (isInner ? 0.5f : 0.0f)) * kUnitSize;
                        const float wz = posZ + heights[idx];
                        const Vec3 engPos = world_detail::wowToEngine(wx, wy, wz);
                        rawBounds.expand(engPos);

                        allVerts.push_back(PBRVertex{
                            .pos = engPos,
                            .normal = norms[idx],
                            .uv = {static_cast<float>(col) + (isInner ? 0.5f : 0.0f), static_cast<float>(row) * 0.5f},
                            .tangent = {0, 0, 0, 0},
                        });
                        ++idx;
                    }
                }

                // Emit 4 triangles per 8x8 diamond cell (= 256 triangles per MCNK)
                for (int r = 0; r < 8; ++r) {
                    for (int c = 0; c < 8; ++c) {
                        const std::uint32_t topRow = baseV + static_cast<std::uint32_t>(r * 17);
                        const std::uint32_t midRow = topRow + 9;
                        const std::uint32_t botRow = topRow + 17;

                        const std::uint32_t tl = topRow + static_cast<std::uint32_t>(c);
                        const std::uint32_t tr = tl + 1;
                        const std::uint32_t ct = midRow + static_cast<std::uint32_t>(c);
                        const std::uint32_t bl = botRow + static_cast<std::uint32_t>(c);
                        const std::uint32_t br = bl + 1;

                        allIndices.insert(allIndices.end(), {
                            ct, tl, tr,
                            ct, tr, br,
                            ct, br, bl,
                            ct, bl, tl,
                        });
                    }
                }
                ++chunkCount;
            }
        }
        cursor += sz;
    }

    if (allVerts.empty()) {
        throw std::runtime_error(std::format("ADT file '{}' contained no MCNK heightmap chunks", adtPath.string()));
    }

    const Vec3 ctrRaw = rawBounds.center();
    const Vec3 offset{-ctrRaw.x, -rawBounds.min.y, -ctrRaw.z};

    WorldSceneAsset world;
    world.name = adtPath.stem().string();
    for (auto& v : allVerts) {
        v.pos += offset;
        world.bounds.expand(v.pos);
    }

    world_detail::registerMeshIntoCollision(collision, allVerts, allIndices);
    const MeshId meshId = assets.createMesh(world.name + "_Terrain", std::move(allVerts), allIndices);
    world.chunks.push_back({world.name + "_ADT", meshId, terrainMat, true});

    world.suggestedSpawn = collision.findSafeSpawnPoint({0.0f, 0.0f});

    std::println("[VGE World] Loaded WoW ADT '{}' ({} MCNK chunks, {} triangles)",
        world.name, chunkCount, allIndices.size() / 3);
    return world;
}

// ============================================================================
// 4. Built-in Playable Miniature "Stormwind Trade District Square" Scene
// ============================================================================
inline WorldSceneAsset buildStormwindPlazaDemo(AssetManager& assets, CollisionWorld& collision) {
    struct BoxBuilder {
        std::vector<PBRVertex> verts;
        std::vector<std::uint32_t> indices;

        void addBox(Vec3 center, Vec3 size, float uvScale = 0.25f) {
            const float hx = size.x * 0.5f, hy = size.y * 0.5f, hz = size.z * 0.5f;
            struct Face { Vec3 n; Vec3 t; std::array<Vec3, 4> c; float uLen, vLen; };
            const std::array<Face, 6> faces{{
                {{ 0, 0, 1}, { 1, 0, 0}, {{{-hx,-hy, hz},{ hx,-hy, hz},{ hx, hy, hz},{-hx, hy, hz}}}, size.x, size.y},
                {{ 0, 0,-1}, {-1, 0, 0}, {{{ hx,-hy,-hz},{-hx,-hy,-hz},{-hx, hy,-hz},{ hx, hy,-hz}}}, size.x, size.y},
                {{ 1, 0, 0}, { 0, 0,-1}, {{{ hx,-hy, hz},{ hx,-hy,-hz},{ hx, hy,-hz},{ hx, hy, hz}}}, size.z, size.y},
                {{-1, 0, 0}, { 0, 0, 1}, {{{-hx,-hy,-hz},{-hx,-hy, hz},{-hx, hy, hz},{-hx, hy,-hz}}}, size.z, size.y},
                {{ 0, 1, 0}, { 1, 0, 0}, {{{-hx, hy, hz},{ hx, hy, hz},{ hx, hy,-hz},{-hx, hy,-hz}}}, size.x, size.z},
                {{ 0,-1, 0}, { 1, 0, 0}, {{{-hx,-hy,-hz},{ hx,-hy,-hz},{ hx,-hy, hz},{-hx,-hy, hz}}}, size.x, size.z},
            }};
            for (const auto& f : faces) {
                const std::uint32_t b = static_cast<std::uint32_t>(verts.size());
                const std::array<Vec2, 4> uvs{{{0, f.vLen * uvScale}, {f.uLen * uvScale, f.vLen * uvScale}, {f.uLen * uvScale, 0}, {0, 0}}};
                for (int i = 0; i < 4; ++i) {
                    verts.push_back(PBRVertex{
                        .pos = center + f.c[i],
                        .normal = f.n,
                        .uv = uvs[i],
                        .tangent = {f.t, 1.0f},
                    });
                }
                indices.insert(indices.end(), {b, b + 1, b + 2, b, b + 2, b + 3});
            }
        }

        void addPyramidRoof(Vec3 baseCenter, float width, float depth, float height) {
            const float hx = width * 0.5f, hz = depth * 0.5f;
            const Vec3 apex = baseCenter + Vec3{0.0f, height, 0.0f};
            const std::array<Vec3, 4> base{{
                baseCenter + Vec3{-hx, 0.0f,  hz},
                baseCenter + Vec3{ hx, 0.0f,  hz},
                baseCenter + Vec3{ hx, 0.0f, -hz},
                baseCenter + Vec3{-hx, 0.0f, -hz},
            }};
            for (int i = 0; i < 4; ++i) {
                const Vec3& p0 = base[i];
                const Vec3& p1 = base[(i + 1) % 4];
                const Vec3 n = normalize(cross(p1 - p0, apex - p0));
                const std::uint32_t b = static_cast<std::uint32_t>(verts.size());
                verts.push_back({.pos = p0,   .normal = n, .uv = {0, 1},   .tangent = {0,0,0,0}});
                verts.push_back({.pos = p1,   .normal = n, .uv = {1, 1},   .tangent = {0,0,0,0}});
                verts.push_back({.pos = apex, .normal = n, .uv = {0.5, 0}, .tangent = {0,0,0,0}});
                indices.insert(indices.end(), {b, b + 1, b + 2});
            }
        }
    };

    const auto cobbleTex   = assets.createCheckerTexture(256, 32, {178, 174, 165}, {132, 128, 120});
    const auto stoneWallTex = assets.createCheckerTexture(256, 64, {218, 210, 194}, {190, 182, 166});
    const auto blueRoofTex = assets.createCheckerTexture(256, 32, {42, 78, 148}, {32, 62, 122});
    const auto bevelNormal = assets.createBevelNormalTexture(256, 64);

    const auto cobbleMat = assets.createMaterial("Stormwind_Cobble", {.baseColorFactor = {0.92f, 0.90f, 0.86f, 1.0f}, .metallicFactor = 0.05f, .roughnessFactor = 0.68f, .normalScale = 0.85f}, cobbleTex, bevelNormal);
    const auto stoneMat  = assets.createMaterial("Stormwind_CastleStone", {.baseColorFactor = {0.95f, 0.92f, 0.86f, 1.0f}, .metallicFactor = 0.04f, .roughnessFactor = 0.72f, .normalScale = 0.7f}, stoneWallTex, bevelNormal);
    const auto roofMat   = assets.createMaterial("Stormwind_BlueSlate", {.baseColorFactor = {0.95f, 0.98f, 1.0f, 1.0f}, .metallicFactor = 0.18f, .roughnessFactor = 0.42f, .normalScale = 0.6f}, blueRoofTex, bevelNormal);
    const auto goldMat   = assets.createMaterial("Stormwind_GoldTrim", {.baseColorFactor = {0.96f, 0.78f, 0.28f, 1.0f}, .metallicFactor = 0.88f, .roughnessFactor = 0.22f});
    const auto waterMat  = assets.createMaterial("Stormwind_FountainWater", {.baseColorFactor = {0.16f, 0.56f, 0.84f, 1.0f}, .metallicFactor = 0.15f, .roughnessFactor = 0.08f});
    const auto bannerMat = assets.createMaterial("Stormwind_RoyalBanner", {.baseColorFactor = {0.12f, 0.30f, 0.76f, 1.0f}, .metallicFactor = 0.10f, .roughnessFactor = 0.55f});

    BoxBuilder cobble, stone, roofs, gold, water, banners;

    // 1. Main Trade District Cobblestone Plaza (44m x 44m, top surface at y = 0.0)
    cobble.addBox({0.0f, -0.5f, 0.0f}, {44.0f, 1.0f, 44.0f}, 0.22f);

    // 2. Raised Cathedral/Keep Terrace at North (-Z) at y = +2.4m + TWO climbable 8-step grand staircases!
    cobble.addBox({0.0f, 1.2f, -15.5f}, {32.0f, 2.4f, 11.0f}, 0.22f);
    for (int s = 0; s < 8; ++s) {
        const float stepH = (s + 1) * 0.30f;
        const float stepZ = -6.2f - s * 0.52f;
        // Left & right grand staircases
        cobble.addBox({-7.5f, stepH * 0.5f, stepZ}, {5.2f, stepH, 0.60f}, 0.3f);
        cobble.addBox({ 7.5f, stepH * 0.5f, stepZ}, {5.2f, stepH, 0.60f}, 0.3f);
    }

    // 3. Central Stormwind Fountain (you can jump onto the stone basin rim & center plinth!)
    stone.addBox({0.0f, 0.35f, 0.0f}, {6.8f, 0.70f, 6.8f}, 0.35f);
    water.addBox({0.0f, 0.72f, 0.0f}, {5.4f, 0.12f, 5.4f}, 0.25f);
    stone.addBox({0.0f, 1.35f, 0.0f}, {1.8f, 1.40f, 1.8f}, 0.35f);
    gold.addBox({0.0f, 2.55f, 0.0f}, {1.1f, 1.1f, 1.1f}, 0.5f); // Golden Lion monument block

    // 4. Stormwind Keep / Cathedral Facade & Twin Blue-Spire Towers on the North Terrace
    stone.addBox({0.0f, 7.2f, -19.2f}, {18.0f, 9.6f, 4.6f}, 0.20f);
    roofs.addPyramidRoof({0.0f, 12.0f, -19.2f}, 19.2f, 5.8f, 5.5f);

    for (const float tx : {-11.5f, 11.5f}) {
        stone.addBox({tx, 8.6f, -18.5f}, {5.4f, 12.4f, 5.4f}, 0.20f);
        roofs.addPyramidRoof({tx, 14.8f, -18.5f}, 6.2f, 6.2f, 7.2f);
        gold.addBox({tx, 22.3f, -18.5f}, {0.35f, 1.4f, 0.35f});
    }

    // 5. Flanking Stormwind Houses & Trade Stalls on East (+X) and West (-X)
    for (const float side : {-1.0f, 1.0f}) {
        const float x = side * 17.5f;
        for (const float z : {-6.0f, 4.0f, 13.0f}) {
            stone.addBox({x, 3.8f, z}, {7.0f, 7.6f, 7.8f}, 0.22f);
            roofs.addPyramidRoof({x, 7.6f, z}, 7.8f, 8.6f, 4.8f);
            banners.addBox({x - side * 3.65f, 4.8f, z}, {0.15f, 3.2f, 1.3f});
            gold.addBox({x - side * 3.65f, 6.45f, z}, {0.22f, 0.22f, 1.55f});
        }
    }

    // 6. South Entrance City Gate Arch (+Z)
    stone.addBox({-7.5f, 5.2f, 20.0f}, {9.0f, 10.4f, 3.8f}, 0.20f);
    stone.addBox({ 7.5f, 5.2f, 20.0f}, {9.0f, 10.4f, 3.8f}, 0.20f);
    stone.addBox({ 0.0f, 8.4f, 20.0f}, {8.0f, 4.0f, 3.8f}, 0.20f);
    roofs.addPyramidRoof({-7.5f, 10.4f, 20.0f}, 9.8f, 4.6f, 5.0f);
    roofs.addPyramidRoof({ 7.5f, 10.4f, 20.0f}, 9.8f, 4.6f, 5.0f);

    // 7. Street Lamps (4 corners around the plaza)
    WorldSceneAsset world;
    world.name = "Stormwind Trade District (Demo)";
    for (const Vec3 lp : {Vec3{-7.2f, 0.0f, 6.5f}, Vec3{7.2f, 0.0f, 6.5f}, Vec3{-7.2f, 0.0f, -5.2f}, Vec3{7.2f, 0.0f, -5.2f}}) {
        gold.addBox({lp.x, 2.2f, lp.z}, {0.22f, 4.4f, 0.22f});
        gold.addBox({lp.x, 4.5f, lp.z}, {0.55f, 0.55f, 0.55f});
        world.lights.push_back(WorldLightSpawn{
            .name = "Stormwind_Lamp",
            .position = {lp.x, 4.6f, lp.z},
            .color = {1.0f, 0.72f, 0.34f},
            .intensity = 16.0f,
            .range = 16.0f,
        });
    }

    auto commitBuilder = [&](std::string chunkName, BoxBuilder& bb, MaterialId matId, bool castShadow = true) {
        if (bb.indices.empty()) return;
        for (const auto& v : bb.verts) world.bounds.expand(v.pos);
        world_detail::registerMeshIntoCollision(collision, bb.verts, bb.indices);
        const MeshId mid = assets.createMesh(chunkName, std::move(bb.verts), bb.indices);
        world.chunks.push_back({std::move(chunkName), mid, matId, castShadow});
    };

    commitBuilder("SW_Plaza_Cobblestone", cobble, cobbleMat, false);
    commitBuilder("SW_Castle_Masonry", stone, stoneMat, true);
    commitBuilder("SW_BlueSlate_Roofs", roofs, roofMat, true);
    commitBuilder("SW_Gold_Trim_Lamps", gold, goldMat, true);
    commitBuilder("SW_Fountain_Water", water, waterMat, false);
    commitBuilder("SW_Royal_Banners", banners, bannerMat, true);

    world.suggestedSpawn = collision.findSafeSpawnPoint({0.0f, 8.0f});
    std::println("[VGE World] Built playable Stormwind Plaza Demo ({} chunks, {} collision tris)",
        world.chunks.size(), collision.triangleCount());
    return world;
}

} // namespace vge
