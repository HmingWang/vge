export module vge:wow_m2;

import std;
import :math;
import :skeleton;
import :asset;

export namespace vge {

struct WowSubmeshSpawn {
    std::string name;
    std::uint32_t geosetId = 0;        // Raw M2 skinSectionId (e.g., 0=Body, 101=Hair01, 501=Boots01, 1501=Cape01)
    std::uint32_t geosetGroup = 0;     // geosetId / 100
    std::uint32_t textureType = 0;     // M2Texture::type (0=Hardcoded, 1=BodySkin, 2=Cape, 6=Hair...)
    MeshId mesh = kInvalidAssetId;
    MaterialId material = kInvalidAssetId;
    bool defaultVisible = true;
};

struct WowCharacterAsset {
    std::string name;
    std::uint32_t m2Version = 0;
    bool isMd21Chunked = false;
    SkeletonId skeleton = kInvalidSkeletonId;
    std::uint32_t defaultClip = 0;
    std::vector<WowSubmeshSpawn> submeshes;
};

namespace detail {

struct M2ArrayRef {
    std::uint32_t count = 0;
    std::uint32_t offset = 0;
};

template <typename T>
inline T readPod(std::span<const std::uint8_t> data, std::size_t offset) {
    T v{};
    if (offset + sizeof(T) <= data.size()) {
        std::memcpy(&v, data.data() + offset, sizeof(T));
    }
    return v;
}

inline M2ArrayRef readM2Array(std::span<const std::uint8_t> data, std::size_t offset) {
    return M2ArrayRef{
        .count = readPod<std::uint32_t>(data, offset),
        .offset = readPod<std::uint32_t>(data, offset + 4),
    };
}

// Convert WoW coordinate space (Z-up, +X forward, +Y left) -> Engine space (Y-up, +Z forward, +X right)
inline Vec3 wowPosToEngine(float wx, float wy, float wz) noexcept {
    return {-wy, wz, wx};
}

inline Quat wowQuatToEngine(float qx, float qy, float qz, float qw) noexcept {
    return Quat::normalize({-qy, qz, qx, qw});
}

// WotLK+ M2CompQuat (4 x int16) -> float quaternion
inline Quat decodeM2CompQuat(std::int16_t x, std::int16_t y, std::int16_t z, std::int16_t w) noexcept {
    auto unpack = [](std::int16_t v) noexcept -> float {
        return static_cast<float>(v < 0 ? (static_cast<int>(v) + 32768) : (static_cast<int>(v) - 32767)) / 32767.0f;
    };
    return wowQuatToEngine(unpack(x), unpack(y), unpack(z), unpack(w));
}

inline std::vector<std::uint8_t> readBinaryFile(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) {
        throw std::runtime_error(std::format("Failed to open binary file: {}", path.string()));
    }
    const auto sz = static_cast<std::size_t>(file.tellg());
    std::vector<std::uint8_t> buf(sz);
    file.seekg(0);
    file.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(sz));
    return buf;
}

inline std::string toLowerAscii(std::string s) {
    std::ranges::transform(s, s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

inline std::optional<std::filesystem::path> findTextureCandidate(
    const std::filesystem::path& modelDir,
    std::string_view m2TexPath,
    std::uint32_t texType,
    std::uint32_t txid
) {
    namespace fs = std::filesystem;

    // 1. Direct or filename-based search for hardcoded texture paths (replace backslashes)
    if (!m2TexPath.empty()) {
        std::string normalized(m2TexPath);
        std::ranges::replace(normalized, '\\', '/');
        const fs::path relPath(normalized);
        const fs::path baseName = relPath.filename();

        const std::array candidates{
            modelDir / relPath,
            modelDir / baseName,
            modelDir / "textures" / baseName,
            modelDir.parent_path() / relPath,
        };
        for (const auto& c : candidates) {
            if (fs::exists(c)) return c;
            auto pngAlt = c;
            pngAlt.replace_extension(".png");
            if (fs::exists(pngAlt)) return pngAlt;
        }
    }

    // 2. Retail TXID FileDataID lookup (e.g. "123456.blp" or "123456.png")
    if (txid != 0) {
        for (const char* ext : {".blp", ".png", ".jpg"}) {
            const fs::path p = modelDir / std::format("{}{}", txid, ext);
            if (fs::exists(p)) return p;
        }
    }

    // 3. Heuristic matching for character replaceable skin/hair/cape textures in modelDir
    if (fs::exists(modelDir) && fs::is_directory(modelDir)) {
        std::vector<std::string_view> hints;
        if (texType == 1 || texType == 8 || texType == 11) hints = {"skin", "body", "diffuse", "base"};
        else if (texType == 2) hints = {"cape", "cloak", "armor", "object"};
        else if (texType == 6) hints = {"hair"};
        else if (texType == 12) hints = {"armor", "skin2", "extra"};

        std::optional<fs::path> firstBlp;
        for (const auto& entry : fs::directory_iterator(modelDir)) {
            if (!entry.is_regular_file()) continue;
            const std::string ext = toLowerAscii(entry.path().extension().string());
            if (ext != ".blp" && ext != ".png") continue;
            if (!firstBlp) firstBlp = entry.path();

            const std::string fname = toLowerAscii(entry.path().filename().string());
            for (const auto h : hints) {
                if (fname.find(h) != std::string::npos) {
                    return entry.path();
                }
            }
        }
        if (texType == 1 && firstBlp) {
            return firstBlp;
        }
    }
    return std::nullopt;
}

inline bool isDefaultVisibleGeoset(std::uint32_t geosetId) noexcept {
    if (geosetId == 0) return true; // Base body
    const std::uint32_t group = geosetId / 100;
    const std::uint32_t variant = geosetId % 100;
    // Show variant 01 of standard visible character body/equipment slots by default
    if (variant == 1) {
        switch (group) {
            case 0:  // Default hairstyle 01
            case 4:  // Gloves 01
            case 5:  // Boots 01
            case 7:  // Ears 01
            case 8:  // Sleeves 01
            case 10: // Chest 01
            case 11: // Pants 01
            case 13: // Trousers 01
            case 15: // Cape 01
            case 20: // Feet 01
            case 22: // Torso 01
            case 23: // Hands 01
                return true;
            default:
                return false;
        }
    }
    return false;
}

} // namespace detail

// Loads a native World of Warcraft .m2 (MD20 or Retail MD21 chunked) + .skin + .blp character model
inline WowCharacterAsset loadWowM2(
    AssetManager& assets,
    const std::filesystem::path& m2Path,
    const std::filesystem::path& explicitSkinPath = {}
) {
    namespace fs = std::filesystem;

    const auto fileBytes = detail::readBinaryFile(m2Path);
    if (fileBytes.size() < 0x90) {
        throw std::runtime_error(std::format("WoW M2 file too small: {}", m2Path.string()));
    }

    // 1. Detect MD20 (Classic/WotLK/Cata) vs MD21 (Legion/BfA/Dragonflight/TWW chunked container)
    std::span<const std::uint8_t> md20Span;
    std::vector<std::uint32_t> sfidList;
    std::vector<std::uint32_t> txidList;
    bool isMd21 = false;

    if (std::memcmp(fileBytes.data(), "MD20", 4) == 0) {
        md20Span = fileBytes;
    } else if (std::memcmp(fileBytes.data(), "MD21", 4) == 0) {
        isMd21 = true;
        std::size_t cursor = 0;
        while (cursor + 8 <= fileBytes.size()) {
            const char* tag = reinterpret_cast<const char*>(fileBytes.data() + cursor);
            const std::uint32_t chunkSize = detail::readPod<std::uint32_t>(fileBytes, cursor + 4);
            cursor += 8;
            if (cursor + chunkSize > fileBytes.size()) break;

            if (std::memcmp(tag, "MD21", 4) == 0 && chunkSize >= 0x90) {
                md20Span = std::span<const std::uint8_t>(fileBytes.data() + cursor, chunkSize);
            } else if (std::memcmp(tag, "SFID", 4) == 0) {
                const std::size_t n = chunkSize / 4;
                sfidList.resize(n);
                std::memcpy(sfidList.data(), fileBytes.data() + cursor, n * 4);
            } else if (std::memcmp(tag, "TXID", 4) == 0) {
                const std::size_t n = chunkSize / 4;
                txidList.resize(n);
                std::memcpy(txidList.data(), fileBytes.data() + cursor, n * 4);
            }
            cursor += chunkSize;
        }
        if (md20Span.empty() || std::memcmp(md20Span.data(), "MD20", 4) != 0) {
            throw std::runtime_error("MD21 chunked file does not contain a valid MD20 payload");
        }
    } else {
        throw std::runtime_error(std::format("Unrecognized M2 header (expected MD20 or MD21): {}", m2Path.string()));
    }

    const std::uint32_t version = detail::readPod<std::uint32_t>(md20Span, 0x04);
    const auto nameArr          = detail::readM2Array(md20Span, 0x08);
    const auto seqArr           = detail::readM2Array(md20Span, 0x1C);
    const auto boneArr          = detail::readM2Array(md20Span, 0x2C);
    const auto vertArr          = detail::readM2Array(md20Span, 0x3C);
    const auto texArr           = detail::readM2Array(md20Span, 0x50);
    const auto texLookupArr     = detail::readM2Array(md20Span, 0x80);

    std::string modelName = m2Path.stem().string();
    if (nameArr.count > 1 && nameArr.offset + nameArr.count <= md20Span.size()) {
        std::string parsed(reinterpret_cast<const char*>(md20Span.data() + nameArr.offset), nameArr.count);
        if (auto nul = parsed.find('\0'); nul != std::string::npos) parsed.resize(nul);
        if (!parsed.empty()) modelName = std::move(parsed);
    }

    // 2. Parse M2 Vertices (48 bytes each)
    if (vertArr.count == 0 || vertArr.offset + static_cast<std::size_t>(vertArr.count) * 48 > md20Span.size()) {
        throw std::runtime_error("M2 vertex table is empty or out of bounds");
    }

    std::vector<PBRVertex> m2Vertices(vertArr.count);
    for (std::uint32_t i = 0; i < vertArr.count; ++i) {
        const std::size_t off = vertArr.offset + static_cast<std::size_t>(i) * 48;
        const float px = detail::readPod<float>(md20Span, off + 0x00);
        const float py = detail::readPod<float>(md20Span, off + 0x04);
        const float pz = detail::readPod<float>(md20Span, off + 0x08);

        const std::uint8_t w0 = md20Span[off + 0x0C];
        const std::uint8_t w1 = md20Span[off + 0x0D];
        const std::uint8_t w2 = md20Span[off + 0x0E];
        const std::uint8_t w3 = md20Span[off + 0x0F];

        const std::uint8_t b0 = md20Span[off + 0x10];
        const std::uint8_t b1 = md20Span[off + 0x11];
        const std::uint8_t b2 = md20Span[off + 0x12];
        const std::uint8_t b3 = md20Span[off + 0x13];

        const float nx = detail::readPod<float>(md20Span, off + 0x14);
        const float ny = detail::readPod<float>(md20Span, off + 0x18);
        const float nz = detail::readPod<float>(md20Span, off + 0x1C);

        const float u0 = detail::readPod<float>(md20Span, off + 0x20);
        const float v0 = detail::readPod<float>(md20Span, off + 0x24);

        const float fw0 = static_cast<float>(w0) / 255.0f;
        const float fw1 = static_cast<float>(w1) / 255.0f;
        const float fw2 = static_cast<float>(w2) / 255.0f;
        const float fw3 = static_cast<float>(w3) / 255.0f;
        const float wSum = fw0 + fw1 + fw2 + fw3;
        const float wInv = (wSum > 1e-5f) ? (1.0f / wSum) : 0.0f;

        m2Vertices[i] = PBRVertex{
            .pos = detail::wowPosToEngine(px, py, pz),
            .normal = normalize(detail::wowPosToEngine(nx, ny, nz)),
            .uv = {u0, v0},
            .tangent = {0.0f, 0.0f, 0.0f, 0.0f},
            .boneIndices = {b0, b1, b2, b3},
            .boneWeights = {fw0 * wInv, fw1 * wInv, fw2 * wInv, fw3 * wInv},
        };
    }

    // 3. Parse M2 Textures & TexLookup Table
    const fs::path modelDir = m2Path.parent_path();
    struct ParsedTex {
        std::uint32_t type = 0;
        std::string filename;
        TextureId texId = kInvalidAssetId;
    };
    std::vector<ParsedTex> parsedTextures(texArr.count);
    for (std::uint32_t i = 0; i < texArr.count; ++i) {
        const std::size_t off = texArr.offset + static_cast<std::size_t>(i) * 16;
        if (off + 16 > md20Span.size()) break;
        parsedTextures[i].type = detail::readPod<std::uint32_t>(md20Span, off + 0x00);
        const auto fnArr = detail::readM2Array(md20Span, off + 0x08);
        if (fnArr.count > 0 && fnArr.offset + fnArr.count <= md20Span.size()) {
            std::string fn(reinterpret_cast<const char*>(md20Span.data() + fnArr.offset), fnArr.count);
            if (auto nul = fn.find('\0'); nul != std::string::npos) fn.resize(nul);
            parsedTextures[i].filename = std::move(fn);
        }
        const std::uint32_t txid = (i < txidList.size()) ? txidList[i] : 0u;
        if (auto found = detail::findTextureCandidate(modelDir, parsedTextures[i].filename, parsedTextures[i].type, txid)) {
            try {
                parsedTextures[i].texId = assets.loadTexture(*found, true);
            } catch (const std::exception& e) {
                std::println(std::cerr, "[WoW M2] Warning: failed to load texture '{}': {}", found->string(), e.what());
            }
        }
    }

    std::vector<std::uint16_t> texLookup(texLookupArr.count);
    for (std::uint32_t i = 0; i < texLookupArr.count; ++i) {
        texLookup[i] = detail::readPod<std::uint16_t>(md20Span, texLookupArr.offset + static_cast<std::size_t>(i) * 2);
    }

    // 4. Parse M2 Skeleton (Bones + Sequences + M2Track Keyframes)
    SkeletonId skelId = kInvalidSkeletonId;
    std::uint32_t defaultClip = 0;
    if (boneArr.count > 0 && boneArr.offset + static_cast<std::size_t>(boneArr.count) * 88 <= md20Span.size()) {
        Skeleton skel;
        skel.name = modelName + "_Skeleton";
        skel.mode = SkinningMode::WowPivot;
        skel.bones.resize(boneArr.count);

        // Parse M2Sequence table (64 bytes each)
        const std::uint32_t seqCount = (seqArr.offset + static_cast<std::size_t>(seqArr.count) * 64 <= md20Span.size())
            ? seqArr.count : 0u;
        skel.clips.resize(seqCount);
        for (std::uint32_t s = 0; s < seqCount; ++s) {
            const std::size_t sOff = seqArr.offset + static_cast<std::size_t>(s) * 64;
            const std::uint16_t animId = detail::readPod<std::uint16_t>(md20Span, sOff + 0x00);
            const std::uint16_t subId  = detail::readPod<std::uint16_t>(md20Span, sOff + 0x02);
            const std::uint32_t durMs  = detail::readPod<std::uint32_t>(md20Span, sOff + 0x04);

            auto& clip = skel.clips[s];
            clip.wowAnimId = animId;
            clip.wowSubAnimId = subId;
            clip.name = wowAnimationName(animId, subId);
            clip.durationSec = std::max(0.05f, static_cast<float>(durMs) / 1000.0f);
            clip.tracks.resize(boneArr.count);
        }

        // Parse M2CompBone table (88 bytes each)
        for (std::uint32_t b = 0; b < boneArr.count; ++b) {
            const std::size_t bOff = boneArr.offset + static_cast<std::size_t>(b) * 88;
            const std::int16_t parent = detail::readPod<std::int16_t>(md20Span, bOff + 0x08);
            const float pivX = detail::readPod<float>(md20Span, bOff + 0x4C);
            const float pivY = detail::readPod<float>(md20Span, bOff + 0x50);
            const float pivZ = detail::readPod<float>(md20Span, bOff + 0x54);

            skel.bones[b].name = std::format("M2Bone_{}", b);
            skel.bones[b].parentIndex = parent;
            skel.bones[b].pivot = detail::wowPosToEngine(pivX, pivY, pivZ);

            // Track 1: Translation (offset +0x10, 20 bytes)
            const auto tTimesOuter = detail::readM2Array(md20Span, bOff + 0x14);
            const auto tValsOuter  = detail::readM2Array(md20Span, bOff + 0x1C);
            // Track 2: Rotation (offset +0x24, 20 bytes)
            const auto rTimesOuter = detail::readM2Array(md20Span, bOff + 0x28);
            const auto rValsOuter  = detail::readM2Array(md20Span, bOff + 0x30);
            // Track 3: Scaling (offset +0x38, 20 bytes)
            const auto sTimesOuter = detail::readM2Array(md20Span, bOff + 0x3C);
            const auto sValsOuter  = detail::readM2Array(md20Span, bOff + 0x44);

            for (std::uint32_t s = 0; s < seqCount; ++s) {
                auto& dstTrack = skel.clips[s].tracks[b];

                // Translation keyframes (Vec3)
                if (s < tTimesOuter.count && s < tValsOuter.count) {
                    const auto tArr = detail::readM2Array(md20Span, tTimesOuter.offset + s * 8);
                    const auto vArr = detail::readM2Array(md20Span, tValsOuter.offset + s * 8);
                    const std::uint32_t kCount = std::min(tArr.count, vArr.count);
                    if (kCount > 0 && tArr.offset + kCount * 4 <= md20Span.size() && vArr.offset + kCount * 12 <= md20Span.size()) {
                        dstTrack.translations.reserve(kCount);
                        for (std::uint32_t k = 0; k < kCount; ++k) {
                            const float timeSec = static_cast<float>(detail::readPod<std::uint32_t>(md20Span, tArr.offset + k * 4)) / 1000.0f;
                            const float tx = detail::readPod<float>(md20Span, vArr.offset + k * 12 + 0);
                            const float ty = detail::readPod<float>(md20Span, vArr.offset + k * 12 + 4);
                            const float tz = detail::readPod<float>(md20Span, vArr.offset + k * 12 + 8);
                            dstTrack.translations.push_back({timeSec, detail::wowPosToEngine(tx, ty, tz)});
                        }
                    }
                }

                // Rotation keyframes (M2CompQuat 4 x int16)
                if (s < rTimesOuter.count && s < rValsOuter.count) {
                    const auto tArr = detail::readM2Array(md20Span, rTimesOuter.offset + s * 8);
                    const auto vArr = detail::readM2Array(md20Span, rValsOuter.offset + s * 8);
                    const std::uint32_t kCount = std::min(tArr.count, vArr.count);
                    if (kCount > 0 && tArr.offset + kCount * 4 <= md20Span.size() && vArr.offset + kCount * 8 <= md20Span.size()) {
                        dstTrack.rotations.reserve(kCount);
                        for (std::uint32_t k = 0; k < kCount; ++k) {
                            const float timeSec = static_cast<float>(detail::readPod<std::uint32_t>(md20Span, tArr.offset + k * 4)) / 1000.0f;
                            const std::int16_t qx = detail::readPod<std::int16_t>(md20Span, vArr.offset + k * 8 + 0);
                            const std::int16_t qy = detail::readPod<std::int16_t>(md20Span, vArr.offset + k * 8 + 2);
                            const std::int16_t qz = detail::readPod<std::int16_t>(md20Span, vArr.offset + k * 8 + 4);
                            const std::int16_t qw = detail::readPod<std::int16_t>(md20Span, vArr.offset + k * 8 + 6);
                            dstTrack.rotations.push_back({timeSec, detail::decodeM2CompQuat(qx, qy, qz, qw)});
                        }
                    }
                }

                // Scaling keyframes (Vec3)
                if (s < sTimesOuter.count && s < sValsOuter.count) {
                    const auto tArr = detail::readM2Array(md20Span, sTimesOuter.offset + s * 8);
                    const auto vArr = detail::readM2Array(md20Span, sValsOuter.offset + s * 8);
                    const std::uint32_t kCount = std::min(tArr.count, vArr.count);
                    if (kCount > 0 && tArr.offset + kCount * 4 <= md20Span.size() && vArr.offset + kCount * 12 <= md20Span.size()) {
                        dstTrack.scales.reserve(kCount);
                        for (std::uint32_t k = 0; k < kCount; ++k) {
                            const float timeSec = static_cast<float>(detail::readPod<std::uint32_t>(md20Span, tArr.offset + k * 4)) / 1000.0f;
                            const float sx = detail::readPod<float>(md20Span, vArr.offset + k * 12 + 0);
                            const float sy = detail::readPod<float>(md20Span, vArr.offset + k * 12 + 4);
                            const float sz = detail::readPod<float>(md20Span, vArr.offset + k * 12 + 8);
                            dstTrack.scales.push_back({timeSec, {sy, sz, sx}});
                        }
                    }
                }
            }
        }

        if (skel.clips.empty()) {
            AnimationClip bindPose;
            bindPose.name = "BindPose [0]";
            bindPose.durationSec = 1.0f;
            bindPose.tracks.resize(boneArr.count);
            skel.clips.push_back(std::move(bindPose));
        }

        defaultClip = skel.findDefaultStandClip();
        skelId = assets.registerSkeleton(std::move(skel));
    }

    // 5. Locate & Parse .skin file (LOD 0)
    fs::path skinPath = explicitSkinPath;
    if (skinPath.empty()) {
        const fs::path stemPath = modelDir / m2Path.stem();
        const std::array skinCandidates{
            fs::path(stemPath.string() + "00.skin"),
            fs::path(stemPath.string() + "01.skin"),
            fs::path(stemPath.string() + ".skin"),
        };
        for (const auto& c : skinCandidates) {
            if (fs::exists(c)) {
                skinPath = c;
                break;
            }
        }
        if (skinPath.empty() && !sfidList.empty()) {
            const fs::path sfidSkin = modelDir / std::format("{}.skin", sfidList.front());
            if (fs::exists(sfidSkin)) skinPath = sfidSkin;
        }
    }

    if (skinPath.empty() || !fs::exists(skinPath)) {
        throw std::runtime_error(std::format(
            "Could not find companion .skin file for '{}' (expected '{}00.skin')",
            m2Path.filename().string(), m2Path.stem().string()
        ));
    }

    const auto skinBytes = detail::readBinaryFile(skinPath);
    if (skinBytes.size() < 44 || std::memcmp(skinBytes.data(), "SKIN", 4) != 0) {
        throw std::runtime_error(std::format("Invalid SKIN file header: {}", skinPath.string()));
    }

    const auto skinVertsArr   = detail::readM2Array(skinBytes, 0x04);
    const auto skinTrisArr    = detail::readM2Array(skinBytes, 0x0C);
    const auto skinSubmeshArr = detail::readM2Array(skinBytes, 0x1C);
    const auto skinBatchArr   = detail::readM2Array(skinBytes, 0x24);

    std::vector<std::uint16_t> skinVertIndices(skinVertsArr.count);
    for (std::uint32_t i = 0; i < skinVertsArr.count; ++i) {
        skinVertIndices[i] = detail::readPod<std::uint16_t>(skinBytes, skinVertsArr.offset + static_cast<std::size_t>(i) * 2);
    }

    std::vector<std::uint16_t> skinTris(skinTrisArr.count);
    for (std::uint32_t i = 0; i < skinTrisArr.count; ++i) {
        skinTris[i] = detail::readPod<std::uint16_t>(skinBytes, skinTrisArr.offset + static_cast<std::size_t>(i) * 2);
    }

    // Map each skinSectionIndex -> texture index in parsedTextures via M2Batch table
    std::unordered_map<std::uint32_t, std::uint32_t> sectionToTexIdx;
    for (std::uint32_t i = 0; i < skinBatchArr.count; ++i) {
        const std::size_t off = skinBatchArr.offset + static_cast<std::size_t>(i) * 24;
        if (off + 24 > skinBytes.size()) break;
        const std::uint16_t sectionIdx = detail::readPod<std::uint16_t>(skinBytes, off + 0x04);
        const std::uint16_t texComboIdx = detail::readPod<std::uint16_t>(skinBytes, off + 0x10);
        if (texComboIdx < texLookup.size()) {
            const std::uint16_t texIdx = texLookup[texComboIdx];
            if (texIdx < parsedTextures.size() && !sectionToTexIdx.contains(sectionIdx)) {
                sectionToTexIdx[sectionIdx] = texIdx;
            }
        }
    }

    // Create a shared PBR material per unique M2 texture slot (so skin swaps affect all submeshes using that slot!)
    std::vector<MaterialId> textureSlotMaterials(std::max<std::size_t>(1, parsedTextures.size()), kInvalidAssetId);
    for (std::size_t i = 0; i < parsedTextures.size(); ++i) {
        PBRMaterialParams params{};
        params.roughnessFactor = 0.62f;
        params.metallicFactor = (parsedTextures[i].type == 2) ? 0.35f : 0.08f;
        if (parsedTextures[i].texId == kInvalidAssetId) {
            // Distinct fallback tint per texture type so parts remain readable without BLPs
            if (parsedTextures[i].type == 1) params.baseColorFactor = {0.82f, 0.68f, 0.58f, 1.0f};
            else if (parsedTextures[i].type == 6) params.baseColorFactor = {0.28f, 0.22f, 0.16f, 1.0f};
            else if (parsedTextures[i].type == 2) params.baseColorFactor = {0.58f, 0.18f, 0.20f, 1.0f};
            else params.baseColorFactor = {0.72f, 0.75f, 0.80f, 1.0f};
        }
        textureSlotMaterials[i] = assets.createMaterial(
            std::format("{}_TexSlot{}_T{}", modelName, i, parsedTextures[i].type),
            params,
            parsedTextures[i].texId
        );
    }
    if (parsedTextures.empty()) {
        textureSlotMaterials[0] = assets.createMaterial(modelName + "_DefaultMat");
    }

    // 6. Build one GPU Mesh per SKIN Submesh (Geoset) so every WoW body/armor part can be toggled independently!
    WowCharacterAsset result;
    result.name = modelName;
    result.m2Version = version;
    result.isMd21Chunked = isMd21;
    result.skeleton = skelId;
    result.defaultClip = defaultClip;

    for (std::uint32_t s = 0; s < skinSubmeshArr.count; ++s) {
        const std::size_t off = skinSubmeshArr.offset + static_cast<std::size_t>(s) * 48;
        if (off + 48 > skinBytes.size()) break;

        const std::uint16_t geosetId    = detail::readPod<std::uint16_t>(skinBytes, off + 0x00);
        const std::uint16_t level       = detail::readPod<std::uint16_t>(skinBytes, off + 0x02);
        const std::uint32_t indexStart  = static_cast<std::uint32_t>(detail::readPod<std::uint16_t>(skinBytes, off + 0x08))
                                        + (static_cast<std::uint32_t>(level) << 16);
        const std::uint32_t indexCount  = detail::readPod<std::uint16_t>(skinBytes, off + 0x0A);

        if (indexCount < 3 || indexStart + indexCount > skinTris.size()) continue;

        // Remap referenced vertices cleanly into a compact submesh vertex buffer
        std::vector<PBRVertex> subVerts;
        std::vector<std::uint32_t> subIndices;
        subIndices.reserve(indexCount);
        std::unordered_map<std::uint32_t, std::uint32_t> globalToLocal;

        for (std::uint32_t k = 0; k < indexCount; ++k) {
            const std::uint16_t skinVIdx = skinTris[indexStart + k];
            if (skinVIdx >= skinVertIndices.size()) continue;
            const std::uint16_t m2VIdx = skinVertIndices[skinVIdx];
            if (m2VIdx >= m2Vertices.size()) continue;

            auto [it, inserted] = globalToLocal.emplace(m2VIdx, static_cast<std::uint32_t>(subVerts.size()));
            if (inserted) {
                subVerts.push_back(m2Vertices[m2VIdx]);
            }
            subIndices.push_back(it->second);
        }

        if (subVerts.empty() || subIndices.size() < 3) continue;

        std::uint32_t texSlot = 0;
        std::uint32_t texType = 0;
        if (auto it = sectionToTexIdx.find(s); it != sectionToTexIdx.end()) {
            texSlot = it->second;
            if (texSlot < parsedTextures.size()) texType = parsedTextures[texSlot].type;
        }

        const std::string subName = std::format("{} [{} #{}]",
            wowGeosetGroupName(geosetId), modelName, geosetId);

        const MeshId meshId = assets.createMesh(subName, std::move(subVerts), subIndices);
        result.submeshes.push_back(WowSubmeshSpawn{
            .name = subName,
            .geosetId = geosetId,
            .geosetGroup = static_cast<std::uint32_t>(geosetId) / 100u,
            .textureType = texType,
            .mesh = meshId,
            .material = textureSlotMaterials[std::min<std::size_t>(texSlot, textureSlotMaterials.size() - 1)],
            .defaultVisible = detail::isDefaultVisibleGeoset(geosetId),
        });
    }

    std::println("[VGE] Loaded WoW M2 '{}' (v{}, {}, {} submeshes/geosets, {} bones, {} anims)",
        result.name,
        result.m2Version,
        result.isMd21Chunked ? "MD21" : "MD20",
        result.submeshes.size(),
        skelId != kInvalidSkeletonId ? assets.skeleton(skelId).boneCount() : 0,
        skelId != kInvalidSkeletonId ? assets.skeleton(skelId).clipCount() : 0);

    return result;
}

} // namespace vge
