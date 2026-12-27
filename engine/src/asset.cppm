module;

#include <cstddef>
#include <stb_image.h>
#include <cgltf.h>

export module vge:asset;

import std;
import vulkan;
import :math;
import :context;
import :allocator;
import :buffer;
import :image;
import :descriptor;
import :skeleton;
import :wow_blp;
import :physics;

export namespace vge {

using MeshId = std::uint32_t;
using TextureId = std::uint32_t;
using MaterialId = std::uint32_t;
inline constexpr std::uint32_t kInvalidAssetId = std::numeric_limits<std::uint32_t>::max();

struct PBRVertex {
    Vec3 pos{};
    Vec3 normal{0.0f, 1.0f, 0.0f};
    Vec2 uv{};
    Vec4 tangent{1.0f, 0.0f, 0.0f, 1.0f};                  // xyz = tangent, w = handedness
    std::array<std::uint32_t, 4> boneIndices{0, 0, 0, 0};  // location 4 (uvec4)
    Vec4 boneWeights{0.0f, 0.0f, 0.0f, 0.0f};              // location 5 (vec4); sum == 0 => rigid mesh

    static vk::VertexInputBindingDescription bindingDescription() {
        return vk::VertexInputBindingDescription{
            .binding = 0,
            .stride = sizeof(PBRVertex),
            .inputRate = vk::VertexInputRate::eVertex,
        };
    }

    static std::vector<vk::VertexInputAttributeDescription> attributeDescriptions() {
        return {
            vk::VertexInputAttributeDescription{
                .location = 0,
                .binding = 0,
                .format = vk::Format::eR32G32B32Sfloat,
                .offset = static_cast<std::uint32_t>(offsetof(PBRVertex, pos)),
            },
            vk::VertexInputAttributeDescription{
                .location = 1,
                .binding = 0,
                .format = vk::Format::eR32G32B32Sfloat,
                .offset = static_cast<std::uint32_t>(offsetof(PBRVertex, normal)),
            },
            vk::VertexInputAttributeDescription{
                .location = 2,
                .binding = 0,
                .format = vk::Format::eR32G32Sfloat,
                .offset = static_cast<std::uint32_t>(offsetof(PBRVertex, uv)),
            },
            vk::VertexInputAttributeDescription{
                .location = 3,
                .binding = 0,
                .format = vk::Format::eR32G32B32A32Sfloat,
                .offset = static_cast<std::uint32_t>(offsetof(PBRVertex, tangent)),
            },
            vk::VertexInputAttributeDescription{
                .location = 4,
                .binding = 0,
                .format = vk::Format::eR32G32B32A32Uint,
                .offset = static_cast<std::uint32_t>(offsetof(PBRVertex, boneIndices)),
            },
            vk::VertexInputAttributeDescription{
                .location = 5,
                .binding = 0,
                .format = vk::Format::eR32G32B32A32Sfloat,
                .offset = static_cast<std::uint32_t>(offsetof(PBRVertex, boneWeights)),
            },
        };
    }
};

struct Mesh {
    std::string name;
    Buffer vertexBuffer;
    Buffer indexBuffer;
    std::uint32_t vertexCount = 0;
    std::uint32_t indexCount = 0;
    AABB bounds{};

    void bindAndDraw(const vk::raii::CommandBuffer& cmd) const {
        cmd.bindVertexBuffers(0, vertexBuffer.handle(), vk::DeviceSize{0});
        cmd.bindIndexBuffer(indexBuffer.handle(), 0, vk::IndexType::eUint32);
        cmd.drawIndexed(indexCount, 1, 0, 0, 0);
    }
};

struct alignas(16) PBRMaterialParams {
    Vec4 baseColorFactor{1.0f, 1.0f, 1.0f, 1.0f};
    Vec4 emissiveFactor{0.0f, 0.0f, 0.0f, 1.0f};
    float metallicFactor = 0.0f;
    float roughnessFactor = 0.5f;
    float normalScale = 1.0f;
    float aoStrength = 1.0f;
    float clearcoatFactor = 0.0f;     // Lacquered armor, wet temple stone, gilded weapons
    float clearcoatRoughness = 0.15f;
    float subsurfaceStrength = 0.0f;  // Skin, foliage, silk banners, jade wrap SSS
    float rimStrength = 0.25f;        // Heroic silhouette rim lighting
};

struct PBRMaterial {
    std::string name;
    PBRMaterialParams params{};
    TextureId albedoTex = kInvalidAssetId;
    TextureId normalTex = kInvalidAssetId;
    TextureId metallicRoughnessTex = kInvalidAssetId;
    Buffer uniformBuffer;
    vk::raii::DescriptorSet descriptorSet{nullptr};
};

struct GltfNodeSpawn {
    std::string name;
    Vec3 position{};
    Vec3 rotationDeg{};
    Vec3 scale{1.0f, 1.0f, 1.0f};
    MeshId mesh = kInvalidAssetId;
    MaterialId material = kInvalidAssetId;
    SkeletonId skeleton = kInvalidSkeletonId;
    std::uint32_t geosetId = 0;
    bool defaultVisible = true;
};

struct GltfAsset {
    std::string name;
    SkeletonId skeleton = kInvalidSkeletonId;
    std::uint32_t defaultClip = 0;
    std::vector<GltfNodeSpawn> nodes;
};

struct AssetMemorySnapshot {
    std::size_t meshCount = 0;
    std::size_t textureCount = 0;
    std::size_t materialCount = 0;
    std::size_t skeletonCount = 0;
    std::uint64_t meshBytes = 0;
    std::uint64_t textureBytes = 0;
    std::uint64_t materialBytes = 0;
    std::size_t cachedTexturePaths = 0;
};

class AssetManager {
public:
    explicit AssetManager(const Allocator& allocator)
        : m_ctx(&allocator.context())
        , m_allocator(&allocator)
        , m_defaultSampler(allocator.context()) {
        // Set 1 layout: PBR material parameters + Albedo / Normal / MetallicRoughness maps
        m_materialLayout = DescriptorSetLayoutBuilder{}
            .addBinding(0, vk::DescriptorType::eUniformBuffer, vk::ShaderStageFlagBits::eFragment)
            .addBinding(1, vk::DescriptorType::eCombinedImageSampler, vk::ShaderStageFlagBits::eFragment)
            .addBinding(2, vk::DescriptorType::eCombinedImageSampler, vk::ShaderStageFlagBits::eFragment)
            .addBinding(3, vk::DescriptorType::eCombinedImageSampler, vk::ShaderStageFlagBits::eFragment)
            .build(*m_ctx);

        static constexpr std::array poolRatios{
            PoolSizeRatio{vk::DescriptorType::eUniformBuffer, 1.0f},
            PoolSizeRatio{vk::DescriptorType::eCombinedImageSampler, 3.0f},
        };
        m_materialPool = DescriptorAllocator(*m_ctx, 2048, poolRatios);

        // Built-in fallback 1x1 textures
        static constexpr std::array<std::uint8_t, 4> kWhitePixel{255, 255, 255, 255};
        static constexpr std::array<std::uint8_t, 4> kFlatNormalPixel{128, 128, 255, 255};
        m_whiteTexture = registerTexture(Image::createTexture2D(*m_allocator, 1, 1, kWhitePixel, vk::Format::eR8G8B8A8Srgb));
        m_flatNormalTexture = registerTexture(Image::createTexture2D(*m_allocator, 1, 1, kFlatNormalPixel, vk::Format::eR8G8B8A8Unorm));
        m_whiteLinearTexture = registerTexture(Image::createTexture2D(*m_allocator, 1, 1, kWhitePixel, vk::Format::eR8G8B8A8Unorm));
    }

    AssetManager(const AssetManager&) = delete;
    AssetManager& operator=(const AssetManager&) = delete;

    vk::DescriptorSetLayout materialDescriptorLayout() const noexcept { return *m_materialLayout; }
    TextureId whiteTexture() const noexcept { return m_whiteTexture; }
    TextureId flatNormalTexture() const noexcept { return m_flatNormalTexture; }
    TextureId whiteLinearTexture() const noexcept { return m_whiteLinearTexture; }

    const Mesh& mesh(MeshId id) const { return m_meshes.at(id); }
    const Image& texture(TextureId id) const { return m_textures.at(id); }
    PBRMaterial& material(MaterialId id) { return m_materials.at(id); }
    const PBRMaterial& material(MaterialId id) const { return m_materials.at(id); }
    Skeleton& skeleton(SkeletonId id) { return m_skeletons.at(id); }
    const Skeleton& skeleton(SkeletonId id) const { return m_skeletons.at(id); }

    std::size_t meshCount() const noexcept { return m_meshes.size(); }
    std::size_t textureCount() const noexcept { return m_textures.size(); }
    std::size_t materialCount() const noexcept { return m_materials.size(); }
    std::size_t skeletonCount() const noexcept { return m_skeletons.size(); }

    const std::vector<Mesh>& meshes() const noexcept { return m_meshes; }
    const std::vector<PBRMaterial>& materials() const noexcept { return m_materials; }
    const std::vector<Image>& textures() const noexcept { return m_textures; }

    AssetMemorySnapshot memorySnapshot() const noexcept {
        AssetMemorySnapshot snap{};
        snap.meshCount = m_meshes.size();
        snap.textureCount = m_textures.size();
        snap.materialCount = m_materials.size();
        snap.skeletonCount = m_skeletons.size();
        snap.cachedTexturePaths = m_textureCache.size();
        for (const auto& m : m_meshes) {
            snap.meshBytes += static_cast<std::uint64_t>(m.vertexCount) * sizeof(PBRVertex)
                            + static_cast<std::uint64_t>(m.indexCount) * sizeof(std::uint32_t);
        }
        for (const auto& tex : m_textures) {
            const auto ext = tex.extent();
            const std::uint64_t base = static_cast<std::uint64_t>(ext.width) * ext.height * 4ull;
            snap.textureBytes += (tex.mipLevels() > 1u) ? (base * 4ull / 3ull) : base;
        }
        snap.materialBytes = static_cast<std::uint64_t>(m_materials.size()) * sizeof(PBRMaterialParams);
        return snap;
    }

    bool reloadCachedTexture(const std::filesystem::path& path) {
        std::error_code ec;
        if (!std::filesystem::exists(path, ec) || ec) return false;

        std::string ext = path.extension().string();
        std::ranges::transform(ext, ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

        bool reloadedAny = false;
        for (int srgbFlag = 0; srgbFlag <= 1; ++srgbFlag) {
            const bool srgb = (srgbFlag != 0);
            const std::string key = std::format("{}|{}", path.string(), srgb ? 1 : 0);
            auto it = m_textureCache.find(key);
            if (it == m_textureCache.end()) continue;
            const TextureId texId = it->second;
            if (texId >= m_textures.size()) continue;

            Image newImg;
            if (ext == ".blp") {
                const BlpImage blp = loadBlp2File(path);
                newImg = Image::createTexture2D(
                    *m_allocator,
                    blp.width,
                    blp.height,
                    blp.rgba,
                    srgb ? vk::Format::eR8G8B8A8Srgb : vk::Format::eR8G8B8A8Unorm
                );
            } else {
                int width = 0, height = 0, channels = 0;
                stbi_uc* pixels = stbi_load(path.c_str(), &width, &height, &channels, STBI_rgb_alpha);
                if (!pixels) continue;
                const auto byteCount = static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4;
                newImg = Image::createTexture2D(
                    *m_allocator,
                    static_cast<std::uint32_t>(width),
                    static_cast<std::uint32_t>(height),
                    std::span<const std::uint8_t>(pixels, byteCount),
                    srgb ? vk::Format::eR8G8B8A8Srgb : vk::Format::eR8G8B8A8Unorm
                );
                stbi_image_free(pixels);
            }

            m_ctx->waitIdle();
            m_textures[texId] = std::move(newImg);

            for (auto& mat : m_materials) {
                if (mat.albedoTex == texId || mat.normalTex == texId || mat.metallicRoughnessTex == texId) {
                    DescriptorWriter{}
                        .writeImage(1, m_textures.at(mat.albedoTex), m_defaultSampler)
                        .writeImage(2, m_textures.at(mat.normalTex), m_defaultSampler)
                        .writeImage(3, m_textures.at(mat.metallicRoughnessTex), m_defaultSampler)
                        .update(*m_ctx, *mat.descriptorSet);
                }
            }
            reloadedAny = true;
        }
        return reloadedAny;
    }

    std::size_t evictMissingTextureCacheEntries() {
        std::size_t removed = 0;
        std::error_code ec;
        for (auto it = m_textureCache.begin(); it != m_textureCache.end(); ) {
            const auto sep = it->first.rfind('|');
            const std::string rawPath = (sep != std::string::npos) ? it->first.substr(0, sep) : it->first;
            ec.clear();
            if (!std::filesystem::exists(rawPath, ec) || ec) {
                it = m_textureCache.erase(it);
                ++removed;
            } else {
                ++it;
            }
        }
        return removed;
    }

    SkeletonId registerSkeleton(Skeleton skel) {
        const SkeletonId id = static_cast<SkeletonId>(m_skeletons.size());
        m_skeletons.push_back(std::move(skel));
        return id;
    }

    // ---- Textures (stb_image + BLP2 + procedural) ----

    TextureId loadTexture(const std::filesystem::path& path, bool srgb = true) {
        const std::string key = std::format("{}|{}", path.string(), srgb ? 1 : 0);
        if (auto it = m_textureCache.find(key); it != m_textureCache.end()) {
            return it->second;
        }

        std::string ext = path.extension().string();
        std::ranges::transform(ext, ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

        if (ext == ".blp") {
            const BlpImage blp = loadBlp2File(path);
            Image img = Image::createTexture2D(
                *m_allocator,
                blp.width,
                blp.height,
                blp.rgba,
                srgb ? vk::Format::eR8G8B8A8Srgb : vk::Format::eR8G8B8A8Unorm
            );
            const TextureId id = registerTexture(std::move(img));
            m_textureCache.emplace(key, id);
            return id;
        }

        int width = 0, height = 0, channels = 0;
        stbi_uc* pixels = stbi_load(path.c_str(), &width, &height, &channels, STBI_rgb_alpha);
        if (!pixels) {
            throw std::runtime_error(std::format("stb_image failed to load texture: {}", path.string()));
        }

        const auto byteCount = static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4;
        Image img = Image::createTexture2D(
            *m_allocator,
            static_cast<std::uint32_t>(width),
            static_cast<std::uint32_t>(height),
            std::span<const std::uint8_t>(pixels, byteCount),
            srgb ? vk::Format::eR8G8B8A8Srgb : vk::Format::eR8G8B8A8Unorm
        );
        stbi_image_free(pixels);

        const TextureId id = registerTexture(std::move(img));
        m_textureCache.emplace(key, id);
        return id;
    }

    TextureId loadTextureFromMemory(std::span<const std::uint8_t> encodedBytes, bool srgb = true) {
        if (encodedBytes.size() >= 4 &&
            encodedBytes[0] == 'B' && encodedBytes[1] == 'L' &&
            encodedBytes[2] == 'P' && encodedBytes[3] == '2') {
            const BlpImage blp = decodeBlp2(encodedBytes);
            return registerTexture(Image::createTexture2D(
                *m_allocator, blp.width, blp.height, blp.rgba,
                srgb ? vk::Format::eR8G8B8A8Srgb : vk::Format::eR8G8B8A8Unorm
            ));
        }

        int width = 0, height = 0, channels = 0;
        stbi_uc* pixels = stbi_load_from_memory(
            encodedBytes.data(),
            static_cast<int>(encodedBytes.size()),
            &width,
            &height,
            &channels,
            STBI_rgb_alpha
        );
        if (!pixels) {
            throw std::runtime_error("stb_image failed to decode embedded texture from memory");
        }
        const auto byteCount = static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4;
        Image img = Image::createTexture2D(
            *m_allocator,
            static_cast<std::uint32_t>(width),
            static_cast<std::uint32_t>(height),
            std::span<const std::uint8_t>(pixels, byteCount),
            srgb ? vk::Format::eR8G8B8A8Srgb : vk::Format::eR8G8B8A8Unorm
        );
        stbi_image_free(pixels);
        return registerTexture(std::move(img));
    }

    TextureId createCheckerTexture(
        std::uint32_t size = 256,
        std::uint32_t tileSize = 32,
        std::array<std::uint8_t, 3> colorA = {225, 230, 238},
        std::array<std::uint8_t, 3> colorB = {48, 62, 86}
    ) {
        std::vector<std::uint8_t> pixels(static_cast<std::size_t>(size) * size * 4);
        for (std::uint32_t y = 0; y < size; ++y) {
            for (std::uint32_t x = 0; x < size; ++x) {
                const bool odd = (((x / tileSize) + (y / tileSize)) & 1u) != 0;
                const auto& c = odd ? colorB : colorA;
                const std::size_t idx = (static_cast<std::size_t>(y) * size + x) * 4;
                pixels[idx + 0] = c[0];
                pixels[idx + 1] = c[1];
                pixels[idx + 2] = c[2];
                pixels[idx + 3] = 255;
            }
        }
        return registerTexture(Image::createTexture2D(*m_allocator, size, size, pixels, vk::Format::eR8G8B8A8Srgb));
    }

    TextureId createBevelNormalTexture(std::uint32_t size = 256, std::uint32_t tileSize = 64) {
        std::vector<std::uint8_t> pixels(static_cast<std::size_t>(size) * size * 4);
        const std::uint32_t bevel = std::max(2u, tileSize / 12u);
        for (std::uint32_t y = 0; y < size; ++y) {
            for (std::uint32_t x = 0; x < size; ++x) {
                const std::uint32_t lx = x % tileSize;
                const std::uint32_t ly = y % tileSize;
                float nx = 0.0f, ny = 0.0f, nz = 1.0f;
                if (lx < bevel) nx = -0.45f;
                else if (lx >= tileSize - bevel) nx = 0.45f;
                if (ly < bevel) ny = -0.45f;
                else if (ly >= tileSize - bevel) ny = 0.45f;
                const Vec3 n = normalize({nx, ny, nz});
                const std::size_t idx = (static_cast<std::size_t>(y) * size + x) * 4;
                pixels[idx + 0] = static_cast<std::uint8_t>((n.x * 0.5f + 0.5f) * 255.0f);
                pixels[idx + 1] = static_cast<std::uint8_t>((n.y * 0.5f + 0.5f) * 255.0f);
                pixels[idx + 2] = static_cast<std::uint8_t>((n.z * 0.5f + 0.5f) * 255.0f);
                pixels[idx + 3] = 255;
            }
        }
        return registerTexture(Image::createTexture2D(*m_allocator, size, size, pixels, vk::Format::eR8G8B8A8Unorm));
    }

    // ---- Materials ----

    MaterialId createMaterial(
        std::string name,
        const PBRMaterialParams& params = {},
        TextureId albedoTex = kInvalidAssetId,
        TextureId normalTex = kInvalidAssetId,
        TextureId metallicRoughnessTex = kInvalidAssetId
    ) {
        PBRMaterial mat;
        mat.name = std::move(name);
        mat.params = params;
        mat.albedoTex = (albedoTex == kInvalidAssetId) ? m_whiteTexture : albedoTex;
        mat.normalTex = (normalTex == kInvalidAssetId) ? m_flatNormalTexture : normalTex;
        mat.metallicRoughnessTex = (metallicRoughnessTex == kInvalidAssetId) ? m_whiteLinearTexture : metallicRoughnessTex;
        mat.uniformBuffer = Buffer::createUniformBuffer(*m_allocator, sizeof(PBRMaterialParams));
        mat.uniformBuffer.write(mat.params);
        mat.descriptorSet = m_materialPool.allocate(*m_materialLayout);

        DescriptorWriter{}
            .writeBuffer(0, mat.uniformBuffer)
            .writeImage(1, m_textures.at(mat.albedoTex), m_defaultSampler)
            .writeImage(2, m_textures.at(mat.normalTex), m_defaultSampler)
            .writeImage(3, m_textures.at(mat.metallicRoughnessTex), m_defaultSampler)
            .update(*m_ctx, *mat.descriptorSet);

        const MaterialId id = static_cast<MaterialId>(m_materials.size());
        m_materials.push_back(std::move(mat));
        return id;
    }

    void syncMaterialToGpu(MaterialId id) {
        auto& mat = m_materials.at(id);
        mat.uniformBuffer.write(mat.params);
    }

    // Live skin / texture swap on an existing material (waits idle safely before updating descriptor)
    void replaceMaterialAlbedo(MaterialId id, TextureId newAlbedo) {
        m_ctx->waitIdle();
        auto& mat = m_materials.at(id);
        mat.albedoTex = (newAlbedo == kInvalidAssetId) ? m_whiteTexture : newAlbedo;
        DescriptorWriter{}
            .writeImage(1, m_textures.at(mat.albedoTex), m_defaultSampler)
            .update(*m_ctx, *mat.descriptorSet);
    }

    // ---- Procedural & Custom Meshes ----

    MeshId createMesh(std::string name, std::vector<PBRVertex> vertices, std::span<const std::uint32_t> indices) {
        computeMissingTangents(vertices, indices);

        Mesh m;
        m.name = std::move(name);
        m.vertexCount = static_cast<std::uint32_t>(vertices.size());
        m.indexCount = static_cast<std::uint32_t>(indices.size());
        for (const auto& v : vertices) {
            m.bounds.expand(v.pos);
        }
        m.vertexBuffer = Buffer::createVertexBuffer<PBRVertex>(*m_allocator, vertices);
        m.indexBuffer = Buffer::createIndexBuffer<std::uint32_t>(*m_allocator, indices);

        const MeshId id = static_cast<MeshId>(m_meshes.size());
        m_meshes.push_back(std::move(m));
        return id;
    }

    MeshId createCubeMesh(std::string name = "Cube") {
        std::vector<PBRVertex> v = {
            {{-0.5f,-0.5f, 0.5f}, { 0, 0, 1}, {0,1}, { 1,0,0,1}},
            {{ 0.5f,-0.5f, 0.5f}, { 0, 0, 1}, {1,1}, { 1,0,0,1}},
            {{ 0.5f, 0.5f, 0.5f}, { 0, 0, 1}, {1,0}, { 1,0,0,1}},
            {{-0.5f, 0.5f, 0.5f}, { 0, 0, 1}, {0,0}, { 1,0,0,1}},
            {{ 0.5f,-0.5f,-0.5f}, { 0, 0,-1}, {0,1}, {-1,0,0,1}},
            {{-0.5f,-0.5f,-0.5f}, { 0, 0,-1}, {1,1}, {-1,0,0,1}},
            {{-0.5f, 0.5f,-0.5f}, { 0, 0,-1}, {1,0}, {-1,0,0,1}},
            {{ 0.5f, 0.5f,-0.5f}, { 0, 0,-1}, {0,0}, {-1,0,0,1}},
            {{ 0.5f,-0.5f, 0.5f}, { 1, 0, 0}, {0,1}, { 0,0,-1,1}},
            {{ 0.5f,-0.5f,-0.5f}, { 1, 0, 0}, {1,1}, { 0,0,-1,1}},
            {{ 0.5f, 0.5f,-0.5f}, { 1, 0, 0}, {1,0}, { 0,0,-1,1}},
            {{ 0.5f, 0.5f, 0.5f}, { 1, 0, 0}, {0,0}, { 0,0,-1,1}},
            {{-0.5f,-0.5f,-0.5f}, {-1, 0, 0}, {0,1}, { 0,0, 1,1}},
            {{-0.5f,-0.5f, 0.5f}, {-1, 0, 0}, {1,1}, { 0,0, 1,1}},
            {{-0.5f, 0.5f, 0.5f}, {-1, 0, 0}, {1,0}, { 0,0, 1,1}},
            {{-0.5f, 0.5f,-0.5f}, {-1, 0, 0}, {0,0}, { 0,0, 1,1}},
            {{-0.5f, 0.5f, 0.5f}, { 0, 1, 0}, {0,1}, { 1,0,0,1}},
            {{ 0.5f, 0.5f, 0.5f}, { 0, 1, 0}, {1,1}, { 1,0,0,1}},
            {{ 0.5f, 0.5f,-0.5f}, { 0, 1, 0}, {1,0}, { 1,0,0,1}},
            {{-0.5f, 0.5f,-0.5f}, { 0, 1, 0}, {0,0}, { 1,0,0,1}},
            {{-0.5f,-0.5f,-0.5f}, { 0,-1, 0}, {0,1}, { 1,0,0,1}},
            {{ 0.5f,-0.5f,-0.5f}, { 0,-1, 0}, {1,1}, { 1,0,0,1}},
            {{ 0.5f,-0.5f, 0.5f}, { 0,-1, 0}, {1,0}, { 1,0,0,1}},
            {{-0.5f,-0.5f, 0.5f}, { 0,-1, 0}, {0,0}, { 1,0,0,1}},
        };

        std::vector<std::uint32_t> idx;
        idx.reserve(36);
        for (std::uint32_t f = 0; f < 6; ++f) {
            const std::uint32_t b = f * 4;
            idx.insert(idx.end(), {b, b + 1, b + 2, b, b + 2, b + 3});
        }
        return createMesh(std::move(name), std::move(v), idx);
    }

    MeshId createSphereMesh(std::string name = "Sphere", std::uint32_t sectors = 36, std::uint32_t stacks = 24, float radius = 0.5f) {
        std::vector<PBRVertex> vertices;
        std::vector<std::uint32_t> indices;

        for (std::uint32_t y = 0; y <= stacks; ++y) {
            const float v = static_cast<float>(y) / static_cast<float>(stacks);
            const float phi = v * kPi;
            for (std::uint32_t x = 0; x <= sectors; ++x) {
                const float u = static_cast<float>(x) / static_cast<float>(sectors);
                const float theta = u * 2.0f * kPi;

                const Vec3 n{
                    std::sin(phi) * std::cos(theta),
                    std::cos(phi),
                    std::sin(phi) * std::sin(theta)
                };
                const Vec3 t = normalize({-std::sin(theta), 0.0f, std::cos(theta)});
                vertices.push_back(PBRVertex{
                    .pos = n * radius,
                    .normal = n,
                    .uv = {u, v},
                    .tangent = {t, 1.0f},
                });
            }
        }

        for (std::uint32_t y = 0; y < stacks; ++y) {
            for (std::uint32_t x = 0; x < sectors; ++x) {
                const std::uint32_t i0 = y * (sectors + 1) + x;
                const std::uint32_t i1 = i0 + sectors + 1;
                indices.push_back(i0);
                indices.push_back(i0 + 1);
                indices.push_back(i1);
                indices.push_back(i0 + 1);
                indices.push_back(i1 + 1);
                indices.push_back(i1);
            }
        }
        return createMesh(std::move(name), std::move(vertices), indices);
    }

    MeshId createPlaneMesh(std::string name = "Plane", float size = 12.0f, float uvRepeat = 6.0f) {
        const float h = size * 0.5f;
        std::vector<PBRVertex> vertices = {
            {{-h, 0.0f,  h}, {0, 1, 0}, {0.0f,     uvRepeat}, {1, 0, 0, 1}},
            {{ h, 0.0f,  h}, {0, 1, 0}, {uvRepeat, uvRepeat}, {1, 0, 0, 1}},
            {{ h, 0.0f, -h}, {0, 1, 0}, {uvRepeat, 0.0f},     {1, 0, 0, 1}},
            {{-h, 0.0f, -h}, {0, 1, 0}, {0.0f,     0.0f},     {1, 0, 0, 1}},
        };
        const std::vector<std::uint32_t> indices = {0, 1, 2, 0, 2, 3};
        return createMesh(std::move(name), std::move(vertices), indices);
    }

    MeshId createCylinderMesh(
        std::string name = "Cylinder",
        float radiusBottom = 0.5f,
        float radiusTop = 0.5f,
        float height = 1.0f,
        std::uint32_t segments = 24,
        bool capped = true
    ) {
        std::vector<PBRVertex> verts;
        std::vector<std::uint32_t> idx;
        const float halfH = height * 0.5f;
        const float slope = radiusBottom - radiusTop;
        const float nLen = std::sqrt(height * height + slope * slope);
        const float ny = (nLen > 1e-5f) ? (slope / nLen) : 0.0f;
        const float nr = (nLen > 1e-5f) ? (height / nLen) : 1.0f;

        for (std::uint32_t i = 0; i <= segments; ++i) {
            const float u = static_cast<float>(i) / static_cast<float>(segments);
            const float ang = u * 2.0f * kPi;
            const float c = std::cos(ang), s = std::sin(ang);
            const Vec3 n{c * nr, ny, s * nr};
            const Vec3 t{-s, 0.0f, c};
            verts.push_back({{c * radiusBottom, -halfH, s * radiusBottom}, n, {u, 1.0f}, {t, 1.0f}});
            verts.push_back({{c * radiusTop,     halfH, s * radiusTop},    n, {u, 0.0f}, {t, 1.0f}});
        }
        for (std::uint32_t i = 0; i < segments; ++i) {
            const std::uint32_t b = i * 2;
            idx.insert(idx.end(), {b, b + 1, b + 3, b, b + 3, b + 2});
        }
        if (capped) {
            if (radiusTop > 1e-4f) {
                const std::uint32_t centerIdx = static_cast<std::uint32_t>(verts.size());
                verts.push_back({{0.0f, halfH, 0.0f}, {0, 1, 0}, {0.5f, 0.5f}, {1, 0, 0, 1}});
                for (std::uint32_t i = 0; i <= segments; ++i) {
                    const float ang = (static_cast<float>(i) / static_cast<float>(segments)) * 2.0f * kPi;
                    const float c = std::cos(ang), s = std::sin(ang);
                    verts.push_back({{c * radiusTop, halfH, s * radiusTop}, {0, 1, 0}, {0.5f + c * 0.5f, 0.5f + s * 0.5f}, {1, 0, 0, 1}});
                }
                for (std::uint32_t i = 0; i < segments; ++i) {
                    idx.insert(idx.end(), {centerIdx, centerIdx + 1 + i + 1, centerIdx + 1 + i});
                }
            }
            if (radiusBottom > 1e-4f) {
                const std::uint32_t centerIdx = static_cast<std::uint32_t>(verts.size());
                verts.push_back({{0.0f, -halfH, 0.0f}, {0, -1, 0}, {0.5f, 0.5f}, {1, 0, 0, 1}});
                for (std::uint32_t i = 0; i <= segments; ++i) {
                    const float ang = (static_cast<float>(i) / static_cast<float>(segments)) * 2.0f * kPi;
                    const float c = std::cos(ang), s = std::sin(ang);
                    verts.push_back({{c * radiusBottom, -halfH, s * radiusBottom}, {0, -1, 0}, {0.5f + c * 0.5f, 0.5f + s * 0.5f}, {1, 0, 0, 1}});
                }
                for (std::uint32_t i = 0; i < segments; ++i) {
                    idx.insert(idx.end(), {centerIdx, centerIdx + 1 + i, centerIdx + 1 + i + 1});
                }
            }
        }
        return createMesh(std::move(name), std::move(verts), idx);
    }

    TextureId registerRawTexture(std::uint32_t width, std::uint32_t height, std::span<const std::uint8_t> rgbaPixels, bool srgb = true) {
        return registerTexture(Image::createTexture2D(
            *m_allocator, width, height, rgbaPixels,
            srgb ? vk::Format::eR8G8B8A8Srgb : vk::Format::eR8G8B8A8Unorm
        ));
    }

    TextureId createNoiseTexture(
        std::uint32_t size,
        std::array<std::uint8_t, 3> colorA,
        std::array<std::uint8_t, 3> colorB,
        std::uint32_t seed = 1337u,
        bool srgb = true
    ) {
        auto hash2 = [&](int x, int y) noexcept -> float {
            std::uint32_t n = static_cast<std::uint32_t>(x) * 374761393u
                            + static_cast<std::uint32_t>(y) * 668265263u
                            + seed * 1442695041u;
            n = (n ^ (n >> 13)) * 1274126177u;
            n = n ^ (n >> 16);
            return static_cast<float>(n & 0xFFFFu) / 65535.0f;
        };
        auto valueNoise = [&](float u, float v, int period) noexcept -> float {
            const float fx = u * static_cast<float>(period);
            const float fy = v * static_cast<float>(period);
            const int x0 = static_cast<int>(std::floor(fx));
            const int y0 = static_cast<int>(std::floor(fy));
            const float tx = fx - static_cast<float>(x0);
            const float ty = fy - static_cast<float>(y0);
            const float sx = tx * tx * (3.0f - 2.0f * tx);
            const float sy = ty * ty * (3.0f - 2.0f * ty);
            const int ix0 = ((x0 % period) + period) % period;
            const int ix1 = (ix0 + 1) % period;
            const int iy0 = ((y0 % period) + period) % period;
            const int iy1 = (iy0 + 1) % period;
            const float a = hash2(ix0, iy0);
            const float b = hash2(ix1, iy0);
            const float c = hash2(ix0, iy1);
            const float d = hash2(ix1, iy1);
            return (a + (b - a) * sx) + ((c + (d - c) * sx) - (a + (b - a) * sx)) * sy;
        };

        std::vector<std::uint8_t> pixels(static_cast<std::size_t>(size) * size * 4);
        for (std::uint32_t y = 0; y < size; ++y) {
            for (std::uint32_t x = 0; x < size; ++x) {
                const float u = static_cast<float>(x) / static_cast<float>(size);
                const float v = static_cast<float>(y) / static_cast<float>(size);
                float n = valueNoise(u, v, 4) * 0.50f
                        + valueNoise(u, v, 8) * 0.28f
                        + valueNoise(u, v, 16) * 0.14f
                        + valueNoise(u, v, 32) * 0.08f;
                n = std::clamp(n, 0.0f, 1.0f);
                const std::size_t off = (static_cast<std::size_t>(y) * size + x) * 4;
                for (int c = 0; c < 3; ++c) {
                    const float val = static_cast<float>(colorA[c]) * (1.0f - n) + static_cast<float>(colorB[c]) * n;
                    pixels[off + c] = static_cast<std::uint8_t>(std::clamp(val, 0.0f, 255.0f));
                }
                pixels[off + 3] = 255;
            }
        }
        return registerTexture(Image::createTexture2D(
            *m_allocator, size, size, pixels,
            srgb ? vk::Format::eR8G8B8A8Srgb : vk::Format::eR8G8B8A8Unorm
        ));
    }

    TextureId createStoneNormalTexture(std::uint32_t size = 256, std::uint32_t seed = 42u, float strength = 2.6f) {
        auto hash2 = [&](int x, int y) noexcept -> float {
            std::uint32_t n = static_cast<std::uint32_t>(x) * 374761393u
                            + static_cast<std::uint32_t>(y) * 668265263u
                            + seed * 1442695041u;
            n = (n ^ (n >> 13)) * 1274126177u;
            n = n ^ (n >> 16);
            return static_cast<float>(n & 0xFFFFu) / 65535.0f;
        };
        auto heightAt = [&](int x, int y) noexcept -> float {
            const int ix = ((x % static_cast<int>(size)) + static_cast<int>(size)) % static_cast<int>(size);
            const int iy = ((y % static_cast<int>(size)) + static_cast<int>(size)) % static_cast<int>(size);
            const float coarse = hash2(ix / 16, iy / 16) * 0.5f;
            const float mid    = hash2(ix / 4, iy / 4) * 0.35f;
            const float fine   = hash2(ix, iy) * 0.15f;
            // Subtle flagstone mortar groove
            const int tx = ix % 64;
            const int ty = iy % 64;
            const float groove = (tx < 2 || ty < 2 || tx > 62 || ty > 62) ? -0.45f : 0.0f;
            return coarse + mid + fine + groove;
        };
        std::vector<std::uint8_t> pixels(static_cast<std::size_t>(size) * size * 4);
        for (std::uint32_t y = 0; y < size; ++y) {
            for (std::uint32_t x = 0; x < size; ++x) {
                const float hL = heightAt(static_cast<int>(x) - 1, static_cast<int>(y));
                const float hR = heightAt(static_cast<int>(x) + 1, static_cast<int>(y));
                const float hD = heightAt(static_cast<int>(x), static_cast<int>(y) - 1);
                const float hU = heightAt(static_cast<int>(x), static_cast<int>(y) + 1);
                const Vec3 n = normalize({(hL - hR) * strength, (hD - hU) * strength, 1.0f});
                const std::size_t off = (static_cast<std::size_t>(y) * size + x) * 4;
                pixels[off + 0] = static_cast<std::uint8_t>(std::clamp((n.x * 0.5f + 0.5f) * 255.0f, 0.0f, 255.0f));
                pixels[off + 1] = static_cast<std::uint8_t>(std::clamp((n.y * 0.5f + 0.5f) * 255.0f, 0.0f, 255.0f));
                pixels[off + 2] = static_cast<std::uint8_t>(std::clamp((n.z * 0.5f + 0.5f) * 255.0f, 0.0f, 255.0f));
                pixels[off + 3] = 255;
            }
        }
        return registerTexture(Image::createTexture2D(*m_allocator, size, size, pixels, vk::Format::eR8G8B8A8Unorm));
    }

    // Smooth organic tileable terrain normal map (no square mortar grooves or blocky quantization!)
    TextureId createTerrainNormalTexture(std::uint32_t size = 256, std::uint32_t seed = 812u, float strength = 1.5f) {
        auto hash2 = [&](int x, int y) noexcept -> float {
            std::uint32_t n = static_cast<std::uint32_t>(x) * 374761393u
                            + static_cast<std::uint32_t>(y) * 668265263u
                            + seed * 1442695041u;
            n = (n ^ (n >> 13u)) * 1274126177u;
            n = n ^ (n >> 16u);
            return static_cast<float>(n & 0xFFFFu) / 65535.0f;
        };
        auto tileNoise = [&](float u, float v, int period) noexcept -> float {
            const float fx = u * static_cast<float>(period);
            const float fy = v * static_cast<float>(period);
            const int x0 = static_cast<int>(std::floor(fx));
            const int y0 = static_cast<int>(std::floor(fy));
            const float tx = fx - static_cast<float>(x0);
            const float ty = fy - static_cast<float>(y0);
            const float sx = tx * tx * (3.0f - 2.0f * tx);
            const float sy = ty * ty * (3.0f - 2.0f * ty);
            const int ix0 = ((x0 % period) + period) % period;
            const int ix1 = (ix0 + 1) % period;
            const int iy0 = ((y0 % period) + period) % period;
            const int iy1 = (iy0 + 1) % period;
            const float a = hash2(ix0, iy0);
            const float b = hash2(ix1, iy0);
            const float c = hash2(ix0, iy1);
            const float d = hash2(ix1, iy1);
            return (a + (b - a) * sx) + ((c - a) + (a - b - c + d) * sx) * sy;
        };
        auto heightAt = [&](int x, int y) noexcept -> float {
            const float u = static_cast<float>(((x % static_cast<int>(size)) + static_cast<int>(size)) % static_cast<int>(size)) / static_cast<float>(size);
            const float v = static_cast<float>(((y % static_cast<int>(size)) + static_cast<int>(size)) % static_cast<int>(size)) / static_cast<float>(size);
            return tileNoise(u, v, 4) * 0.55f + tileNoise(u, v, 8) * 0.30f + tileNoise(u, v, 16) * 0.15f;
        };
        std::vector<std::uint8_t> pixels(static_cast<std::size_t>(size) * size * 4);
        for (std::uint32_t y = 0; y < size; ++y) {
            for (std::uint32_t x = 0; x < size; ++x) {
                const float hL = heightAt(static_cast<int>(x) - 1, static_cast<int>(y));
                const float hR = heightAt(static_cast<int>(x) + 1, static_cast<int>(y));
                const float hD = heightAt(static_cast<int>(x), static_cast<int>(y) - 1);
                const float hU = heightAt(static_cast<int>(x), static_cast<int>(y) + 1);
                const Vec3 n = normalize({(hL - hR) * strength, (hD - hU) * strength, 1.0f});
                const std::size_t off = (static_cast<std::size_t>(y) * size + x) * 4;
                pixels[off + 0] = static_cast<std::uint8_t>(std::clamp((n.x * 0.5f + 0.5f) * 255.0f, 0.0f, 255.0f));
                pixels[off + 1] = static_cast<std::uint8_t>(std::clamp((n.y * 0.5f + 0.5f) * 255.0f, 0.0f, 255.0f));
                pixels[off + 2] = static_cast<std::uint8_t>(std::clamp((n.z * 0.5f + 0.5f) * 255.0f, 0.0f, 255.0f));
                pixels[off + 3] = 255;
            }
        }
        return registerTexture(Image::createTexture2D(*m_allocator, size, size, pixels, vk::Format::eR8G8B8A8Unorm));
    }

    // ---- glTF 2.0 (.gltf / .glb) Loader via cgltf (with Skins & Animations for wow.export / WMV) ----

    GltfAsset loadGltf(const std::filesystem::path& path, CollisionWorld* collisionOut = nullptr) {
        cgltf_options options{};
        cgltf_data* data = nullptr;
        if (cgltf_parse_file(&options, path.c_str(), &data) != cgltf_result_success) {
            throw std::runtime_error(std::format("cgltf failed to parse glTF file: {}", path.string()));
        }

        struct GltfGuard {
            cgltf_data* ptr = nullptr;
            ~GltfGuard() { if (ptr) cgltf_free(ptr); }
        } guard{data};

        if (cgltf_load_buffers(&options, data, path.c_str()) != cgltf_result_success) {
            throw std::runtime_error(std::format("cgltf failed to load buffers for: {}", path.string()));
        }

        const auto baseDir = path.parent_path();

        auto loadGltfTex = [&](const cgltf_texture_view& view, bool srgb) -> TextureId {
            if (!view.texture || !view.texture->image) {
                return kInvalidAssetId;
            }
            const cgltf_image* img = view.texture->image;
            if (img->buffer_view && img->buffer_view->buffer && img->buffer_view->buffer->data) {
                const auto* basePtr = static_cast<const std::uint8_t*>(img->buffer_view->buffer->data);
                return loadTextureFromMemory(
                    std::span<const std::uint8_t>(basePtr + img->buffer_view->offset, img->buffer_view->size),
                    srgb
                );
            }
            if (img->uri && std::strncmp(img->uri, "data:", 5) != 0) {
                const auto texPath = baseDir / img->uri;
                if (std::filesystem::exists(texPath)) {
                    return loadTexture(texPath, srgb);
                }
            }
            return kInvalidAssetId;
        };

        // 1. Import materials
        std::vector<MaterialId> importedMaterials;
        importedMaterials.reserve(data->materials_count);
        for (std::size_t i = 0; i < data->materials_count; ++i) {
            const cgltf_material& src = data->materials[i];
            PBRMaterialParams params{};
            TextureId albedo = kInvalidAssetId;
            TextureId normal = kInvalidAssetId;
            TextureId mr = kInvalidAssetId;

            if (src.has_pbr_metallic_roughness) {
                const auto& pbr = src.pbr_metallic_roughness;
                params.baseColorFactor = {
                    pbr.base_color_factor[0],
                    pbr.base_color_factor[1],
                    pbr.base_color_factor[2],
                    pbr.base_color_factor[3],
                };
                params.metallicFactor = pbr.metallic_factor;
                params.roughnessFactor = pbr.roughness_factor;
                albedo = loadGltfTex(pbr.base_color_texture, true);
                mr = loadGltfTex(pbr.metallic_roughness_texture, false);
            }
            params.emissiveFactor = {
                src.emissive_factor[0],
                src.emissive_factor[1],
                src.emissive_factor[2],
                1.0f,
            };
            if (src.normal_texture.texture) {
                params.normalScale = src.normal_texture.scale;
                normal = loadGltfTex(src.normal_texture, false);
            }

            std::string matName = src.name ? std::string(src.name) : std::format("{}_mat_{}", path.stem().string(), i);
            importedMaterials.push_back(createMaterial(std::move(matName), params, albedo, normal, mr));
        }

        MaterialId fallbackMaterial = importedMaterials.empty()
            ? createMaterial(std::format("{}_default_mat", path.stem().string()))
            : importedMaterials.front();

        // 2. Import primary skin + animations (if present)
        GltfAsset asset;
        asset.name = path.stem().string();

        if (data->skins_count > 0) {
            const cgltf_skin& skin = data->skins[0];
            Skeleton skel;
            skel.name = skin.name ? std::string(skin.name) : (asset.name + "_Skeleton");
            skel.mode = SkinningMode::GltfInverseBind;

            // Collect ALL skin joints AND every non-joint ancestor node (critical for wow.export `bone_*_p` pivot nodes!)
            std::vector<const cgltf_node*> hierarchyNodes;
            std::unordered_map<const cgltf_node*, std::uint32_t> nodeToBoneIdx;

            auto ensureNode = [&](auto&& self, const cgltf_node* node) -> std::uint32_t {
                if (auto it = nodeToBoneIdx.find(node); it != nodeToBoneIdx.end()) {
                    return it->second;
                }
                if (node->parent) {
                    (void)self(self, node->parent);
                }
                const std::uint32_t idx = static_cast<std::uint32_t>(hierarchyNodes.size());
                hierarchyNodes.push_back(node);
                nodeToBoneIdx[node] = idx;
                return idx;
            };

            skel.skinJoints.resize(skin.joints_count);
            skel.inverseBindMatrices.resize(skin.joints_count, Mat4::identity());

            for (std::size_t j = 0; j < skin.joints_count; ++j) {
                skel.skinJoints[j] = ensureNode(ensureNode, skin.joints[j]);
                if (skin.inverse_bind_matrices && j < skin.inverse_bind_matrices->count) {
                    float m[16];
                    cgltf_accessor_read_float(skin.inverse_bind_matrices, j, m, 16);
                    for (int k = 0; k < 16; ++k) skel.inverseBindMatrices[j].m[k] = m[k];
                }
            }

            skel.bones.resize(hierarchyNodes.size());
            for (std::size_t i = 0; i < hierarchyNodes.size(); ++i) {
                const cgltf_node* hn = hierarchyNodes[i];
                auto& b = skel.bones[i];
                b.name = hn->name ? std::string(hn->name) : std::format("Node_{}", i);
                if (hn->parent) {
                    if (auto it = nodeToBoneIdx.find(hn->parent); it != nodeToBoneIdx.end()) {
                        b.parentIndex = static_cast<std::int32_t>(it->second);
                    }
                }
                if (hn->has_matrix) {
                    b.hasRestMatrix = true;
                    for (int k = 0; k < 16; ++k) b.restMatrix.m[k] = hn->matrix[k];
                } else {
                    if (hn->has_translation) {
                        b.restTranslation = {hn->translation[0], hn->translation[1], hn->translation[2]};
                    }
                    if (hn->has_rotation) {
                        b.restRotation = Quat::normalize({hn->rotation[0], hn->rotation[1], hn->rotation[2], hn->rotation[3]});
                    }
                    if (hn->has_scale) {
                        b.restScale = {hn->scale[0], hn->scale[1], hn->scale[2]};
                    }
                }
            }

            // Parse glTF animations targeting ANY node in the skeleton hierarchy (joints or pivot nodes)
            skel.clips.reserve(data->animations_count);
            for (std::size_t a = 0; a < data->animations_count; ++a) {
                const cgltf_animation& anim = data->animations[a];
                AnimationClip clip;
                clip.name = anim.name ? std::string(anim.name) : std::format("Anim_{}", a);
                clip.tracks.resize(hierarchyNodes.size());
                clip.durationSec = 0.0f;

                for (std::size_t c = 0; c < anim.channels_count; ++c) {
                    const cgltf_animation_channel& ch = anim.channels[c];
                    if (!ch.target_node || !ch.sampler || !ch.sampler->input || !ch.sampler->output) continue;
                    auto it = nodeToBoneIdx.find(ch.target_node);
                    if (it == nodeToBoneIdx.end()) continue;

                    const std::size_t boneIdx = it->second;
                    const cgltf_accessor* inAcc = ch.sampler->input;
                    const cgltf_accessor* outAcc = ch.sampler->output;
                    const std::size_t count = std::min(inAcc->count, outAcc->count);
                    if (count == 0) continue;

                    if (ch.target_path == cgltf_animation_path_type_translation) {
                        auto& dst = clip.tracks[boneIdx].translations;
                        dst.reserve(count);
                        for (std::size_t k = 0; k < count; ++k) {
                            float t = 0.0f, v[3] = {0, 0, 0};
                            cgltf_accessor_read_float(inAcc, k, &t, 1);
                            cgltf_accessor_read_float(outAcc, k, v, 3);
                            clip.durationSec = std::max(clip.durationSec, t);
                            dst.push_back({t, {v[0], v[1], v[2]}});
                        }
                    } else if (ch.target_path == cgltf_animation_path_type_rotation) {
                        auto& dst = clip.tracks[boneIdx].rotations;
                        dst.reserve(count);
                        for (std::size_t k = 0; k < count; ++k) {
                            float t = 0.0f, q[4] = {0, 0, 0, 1};
                            cgltf_accessor_read_float(inAcc, k, &t, 1);
                            cgltf_accessor_read_float(outAcc, k, q, 4);
                            clip.durationSec = std::max(clip.durationSec, t);
                            dst.push_back({t, Quat::normalize({q[0], q[1], q[2], q[3]})});
                        }
                    } else if (ch.target_path == cgltf_animation_path_type_scale) {
                        auto& dst = clip.tracks[boneIdx].scales;
                        dst.reserve(count);
                        for (std::size_t k = 0; k < count; ++k) {
                            float t = 0.0f, s[3] = {1, 1, 1};
                            cgltf_accessor_read_float(inAcc, k, &t, 1);
                            cgltf_accessor_read_float(outAcc, k, s, 3);
                            clip.durationSec = std::max(clip.durationSec, t);
                            dst.push_back({t, {s[0], s[1], s[2]}});
                        }
                    }
                }
                if (clip.durationSec <= 1e-4f) clip.durationSec = 1.0f;
                skel.clips.push_back(std::move(clip));
            }

            asset.defaultClip = skel.findDefaultStandClip();
            asset.skeleton = registerSkeleton(std::move(skel));
        }

        // 3. Import mesh primitives (including JOINTS_0 & WEIGHTS_0)
        auto importPrimitive = [&](const cgltf_primitive& prim, const std::string& meshName) -> std::pair<MeshId, MaterialId> {
            const cgltf_accessor* posAcc = nullptr;
            const cgltf_accessor* normAcc = nullptr;
            const cgltf_accessor* uvAcc = nullptr;
            const cgltf_accessor* tanAcc = nullptr;
            const cgltf_accessor* jointAcc = nullptr;
            const cgltf_accessor* weightAcc = nullptr;

            for (std::size_t a = 0; a < prim.attributes_count; ++a) {
                const auto& attr = prim.attributes[a];
                if (attr.type == cgltf_attribute_type_position) posAcc = attr.data;
                else if (attr.type == cgltf_attribute_type_normal) normAcc = attr.data;
                else if (attr.type == cgltf_attribute_type_texcoord && attr.index == 0) uvAcc = attr.data;
                else if (attr.type == cgltf_attribute_type_tangent) tanAcc = attr.data;
                else if (attr.type == cgltf_attribute_type_joints && attr.index == 0) jointAcc = attr.data;
                else if (attr.type == cgltf_attribute_type_weights && attr.index == 0) weightAcc = attr.data;
            }
            if (!posAcc) {
                return {kInvalidAssetId, kInvalidAssetId};
            }

            std::vector<PBRVertex> vertices(posAcc->count);
            for (std::size_t v = 0; v < posAcc->count; ++v) {
                float p[3] = {0, 0, 0};
                cgltf_accessor_read_float(posAcc, v, p, 3);
                vertices[v].pos = {p[0], p[1], p[2]};

                if (normAcc) {
                    float n[3] = {0, 1, 0};
                    cgltf_accessor_read_float(normAcc, v, n, 3);
                    vertices[v].normal = normalize({n[0], n[1], n[2]});
                }
                if (uvAcc) {
                    float t[2] = {0, 0};
                    cgltf_accessor_read_float(uvAcc, v, t, 2);
                    vertices[v].uv = {t[0], t[1]};
                }
                if (tanAcc) {
                    float tg[4] = {1, 0, 0, 1};
                    cgltf_accessor_read_float(tanAcc, v, tg, 4);
                    vertices[v].tangent = {tg[0], tg[1], tg[2], tg[3]};
                } else {
                    vertices[v].tangent = {0.0f, 0.0f, 0.0f, 0.0f};
                }
                if (jointAcc && weightAcc) {
                    cgltf_uint j[4] = {0, 0, 0, 0};
                    float w[4] = {0, 0, 0, 0};
                    cgltf_accessor_read_uint(jointAcc, v, j, 4);
                    cgltf_accessor_read_float(weightAcc, v, w, 4);
                    const float wsum = w[0] + w[1] + w[2] + w[3];
                    const float inv = (wsum > 1e-5f) ? (1.0f / wsum) : 0.0f;
                    vertices[v].boneIndices = {j[0], j[1], j[2], j[3]};
                    vertices[v].boneWeights = {w[0] * inv, w[1] * inv, w[2] * inv, w[3] * inv};
                }
            }

            std::vector<std::uint32_t> indices;
            if (prim.indices) {
                indices.resize(prim.indices->count);
                for (std::size_t i = 0; i < prim.indices->count; ++i) {
                    indices[i] = static_cast<std::uint32_t>(cgltf_accessor_read_index(prim.indices, i));
                }
            } else {
                indices.resize(vertices.size());
                std::iota(indices.begin(), indices.end(), 0u);
            }

            if (!normAcc) {
                computeFlatNormals(vertices, indices);
            }

            if (collisionOut && data->skins_count == 0) {
                for (std::size_t i = 0; i + 2 < indices.size(); i += 3) {
                    const auto i0 = indices[i + 0];
                    const auto i1 = indices[i + 1];
                    const auto i2 = indices[i + 2];
                    if (i0 < vertices.size() && i1 < vertices.size() && i2 < vertices.size()) {
                        collisionOut->addTriangle(vertices[i0].pos, vertices[i1].pos, vertices[i2].pos);
                    }
                }
            }

            MaterialId matId = fallbackMaterial;
            if (prim.material) {
                const auto idx = static_cast<std::size_t>(prim.material - data->materials);
                if (idx < importedMaterials.size()) {
                    matId = importedMaterials[idx];
                }
            }

            const MeshId meshId = createMesh(meshName, std::move(vertices), indices);
            return {meshId, matId};
        };

        for (std::size_t n = 0; n < data->nodes_count; ++n) {
            const cgltf_node& node = data->nodes[n];
            if (!node.mesh) continue;

            const std::string baseName = node.name ? std::string(node.name)
                : (node.mesh->name ? std::string(node.mesh->name) : std::format("{}_node_{}", asset.name, n));

            Vec3 pos{};
            Vec3 scale{1.0f, 1.0f, 1.0f};
            Vec3 rotDeg{};
            if (node.has_translation) {
                pos = {node.translation[0], node.translation[1], node.translation[2]};
            }
            if (node.has_scale) {
                scale = {node.scale[0], node.scale[1], node.scale[2]};
            }
            if (node.has_rotation) {
                const float qx = node.rotation[0], qy = node.rotation[1], qz = node.rotation[2], qw = node.rotation[3];
                const float sinr = 2.0f * (qw * qx + qy * qz);
                const float cosr = 1.0f - 2.0f * (qx * qx + qy * qy);
                const float sinp = std::clamp(2.0f * (qw * qy - qz * qx), -1.0f, 1.0f);
                const float siny = 2.0f * (qw * qz + qx * qy);
                const float cosy = 1.0f - 2.0f * (qy * qy + qz * qz);
                rotDeg = {
                    degrees(std::atan2(sinr, cosr)),
                    degrees(std::asin(sinp)),
                    degrees(std::atan2(siny, cosy)),
                };
            }

            for (std::size_t p = 0; p < node.mesh->primitives_count; ++p) {
                const auto& prim = node.mesh->primitives[p];
                if (prim.type != cgltf_primitive_type_triangles) continue;
                const std::string primName = node.mesh->primitives_count > 1
                    ? std::format("{}_prim{}", baseName, p)
                    : baseName;
                auto [meshId, matId] = importPrimitive(prim, primName);
                if (meshId != kInvalidAssetId) {
                    asset.nodes.push_back(GltfNodeSpawn{
                        .name = primName,
                        .position = pos,
                        .rotationDeg = rotDeg,
                        .scale = scale,
                        .mesh = meshId,
                        .material = matId,
                        .skeleton = node.skin ? asset.skeleton : kInvalidSkeletonId,
                    });
                }
            }
        }

        std::println("[VGE] Loaded glTF '{}' ({} mesh nodes, {} mats, {} bones, {} anims)",
            path.filename().string(),
            asset.nodes.size(),
            importedMaterials.size(),
            asset.skeleton != kInvalidSkeletonId ? skeleton(asset.skeleton).boneCount() : 0,
            asset.skeleton != kInvalidSkeletonId ? skeleton(asset.skeleton).clipCount() : 0);
        return asset;
    }

private:
    TextureId registerTexture(Image img) {
        const TextureId id = static_cast<TextureId>(m_textures.size());
        m_textures.push_back(std::move(img));
        return id;
    }

    static void computeFlatNormals(std::vector<PBRVertex>& vertices, std::span<const std::uint32_t> indices) {
        for (auto& v : vertices) v.normal = {0.0f, 0.0f, 0.0f};
        for (std::size_t i = 0; i + 2 < indices.size(); i += 3) {
            auto& v0 = vertices[indices[i + 0]];
            auto& v1 = vertices[indices[i + 1]];
            auto& v2 = vertices[indices[i + 2]];
            const Vec3 n = cross(v1.pos - v0.pos, v2.pos - v0.pos);
            v0.normal += n;
            v1.normal += n;
            v2.normal += n;
        }
        for (auto& v : vertices) {
            v.normal = length(v.normal) > 1e-6f ? normalize(v.normal) : Vec3{0.0f, 1.0f, 0.0f};
        }
    }

    static void computeMissingTangents(std::vector<PBRVertex>& vertices, std::span<const std::uint32_t> indices) {
        bool needsTangents = false;
        for (const auto& v : vertices) {
            if (v.tangent.w == 0.0f) {
                needsTangents = true;
                break;
            }
        }
        if (!needsTangents) return;

        std::vector<Vec3> tanAccum(vertices.size(), Vec3{0.0f, 0.0f, 0.0f});
        for (std::size_t i = 0; i + 2 < indices.size(); i += 3) {
            const auto i0 = indices[i + 0];
            const auto i1 = indices[i + 1];
            const auto i2 = indices[i + 2];
            const Vec3 e1 = vertices[i1].pos - vertices[i0].pos;
            const Vec3 e2 = vertices[i2].pos - vertices[i0].pos;
            const Vec2 d1 = vertices[i1].uv - vertices[i0].uv;
            const Vec2 d2 = vertices[i2].uv - vertices[i0].uv;
            const float det = d1.x * d2.y - d2.x * d1.y;
            if (std::abs(det) > 1e-6f) {
                const float inv = 1.0f / det;
                const Vec3 t{
                    inv * (d2.y * e1.x - d1.y * e2.x),
                    inv * (d2.y * e1.y - d1.y * e2.y),
                    inv * (d2.y * e1.z - d1.y * e2.z),
                };
                tanAccum[i0] += t;
                tanAccum[i1] += t;
                tanAccum[i2] += t;
            }
        }
        for (std::size_t i = 0; i < vertices.size(); ++i) {
            const Vec3& n = vertices[i].normal;
            Vec3 t = tanAccum[i];
            t = t - n * dot(n, t);
            if (length(t) <= 1e-6f) {
                const Vec3 up = std::abs(n.y) < 0.99f ? Vec3{0, 1, 0} : Vec3{1, 0, 0};
                t = cross(up, n);
            }
            vertices[i].tangent = {normalize(t), 1.0f};
        }
    }

    const Context* m_ctx = nullptr;
    const Allocator* m_allocator = nullptr;
    Sampler m_defaultSampler;

    vk::raii::DescriptorSetLayout m_materialLayout{nullptr};
    DescriptorAllocator m_materialPool;

    TextureId m_whiteTexture = kInvalidAssetId;
    TextureId m_flatNormalTexture = kInvalidAssetId;
    TextureId m_whiteLinearTexture = kInvalidAssetId;

    std::vector<Image> m_textures;
    std::vector<Mesh> m_meshes;
    std::vector<PBRMaterial> m_materials;
    std::vector<Skeleton> m_skeletons;
    std::unordered_map<std::string, TextureId> m_textureCache;
};

} // namespace vge
