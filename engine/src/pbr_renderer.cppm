export module vge:pbr;

import std;
import vulkan;
import :math;
import :context;
import :allocator;
import :buffer;
import :image;
import :environment;
import :swapchain;
import :descriptor;
import :pipeline;
import :renderer;
import :render_graph;
import :asset;
import :ecs;
import :imgui;
import :vfx;

export namespace vge {

inline constexpr std::uint32_t kMaxPointLights = 16;
inline constexpr std::uint32_t kShadowAtlasWidth = 4096;
inline constexpr std::uint32_t kShadowAtlasHeight = 2048;
inline constexpr std::uint32_t kBloomMipCount = 5;
inline constexpr std::uint32_t kMaxBoneMatrices = 4096;
inline constexpr std::uint32_t kMaxVfxVertices = 32768;

struct PbrRenderSettings {
    // 1. Cascaded Shadows (3-Cascade 4096x2048 Atlas + 16-tap Rotated Poisson PCF)
    bool  enableShadows = true;
    float shadowBias = 0.0012f;
    float shadowSoftness = 1.05f;
    float shadowRadius = 42.0f;
    Vec3  shadowFocus{0.0f, 0.0f, 0.0f};

    // 2. Physical Sun, Sky Dome & IBL
    float sunAzimuthDeg = 28.0f;
    float sunElevationDeg = 24.0f;
    float sunIntensity = 4.6f;
    Vec3  sunColor{1.0f, 0.84f, 0.62f};
    Vec3  skyColor{0.18f, 0.24f, 0.36f}; // Legacy clear fallback
    Vec3  skyZenithColor{0.09f, 0.14f, 0.28f};
    Vec3  skyHorizonColor{0.68f, 0.44f, 0.28f};
    float cloudCoverage = 0.48f;
    float ambientStrength = 0.36f;
    float iblStrength = 1.0f;
    bool  enableSkyDome = true;

    // 2b. HDR Cubemap Skybox & Global Illumination (L2 SH9 + Prefiltered IBL + Real-Time SSGI)
    int   skyboxPreset = 0; // 0=BlackWindDusk, 1=GoldenDawn, 2=BloodMoonNight, 3=JadeMountainMist, 4=CustomHdri
    bool  enableSkyboxCubemap = true;
    float skyboxRotationDeg = 0.0f;
    float skyboxExposure = 1.0f;
    float giStrength = 1.15f;
    float skyVisibilityStrength = 0.65f;
    float multiBounceStrength = 0.45f;
    bool  enableSsgi = true;
    float ssgiIntensity = 0.85f;
    float ssgiRadius = 3.2f;
    bool  enableDynamicTimeOfDay = false;
    float timeOfDayHours = 17.4f;
    float timeOfDaySpeed = 0.35f;

    // 3. Height Fog & Volumetric Sun God-Rays
    bool  enableFog = true;
    Vec3  fogColor{0.46f, 0.38f, 0.34f};
    float fogDensity = 0.0115f;
    float fogBaseHeight = -1.5f;
    float fogHeightFalloff = 0.085f;
    float fogMieScatter = 0.65f;
    bool  enableGodRays = true;
    float godRayWeight = 0.34f;

    // 4. Screen-Space Ambient Occlusion (SSAO + Bilateral Blur)
    bool  enableSsao = true;
    float ssaoRadius = 0.72f;
    float ssaoIntensity = 1.15f;
    float ssaoBias = 0.025f;

    // 5. Dual-Kawase HDR Bloom (5-Mip Pyramid)
    bool  enableBloom = true;
    float bloomThreshold = 1.05f;
    float bloomKnee = 0.55f;
    float bloomIntensity = 0.42f;
    float bloomRadius = 1.25f;

    // 6. Tone Mapping, Color Grading & Anti-Aliasing
    int   toneMapper = 1; // 0 = ACES Filmic, 1 = AgX Cinema (UE5 look), 2 = Reinhard Extended
    float exposure = 1.08f;
    float contrast = 1.06f;
    float saturation = 1.10f;
    float colorTempShift = 0.08f;
    float vignetteStrength = 0.22f;
    float filmGrain = 0.014f;
    float chromaticAberration = 0.0010f;
    bool  enableToneMapping = true;
    bool  enableVignette = true;
    bool  enableFxaa = true;
    bool  enableFrustumCulling = true;
    bool  wireframe = false;

    // Transient runtime environment state (water/interiors; not saved to preset JSON)
    float underwaterFactor = 0.0f;
    float waterSurfaceY = -1000.0f;
    float interiorBlend = 0.0f;
    float interiorSunScale = 1.0f;
    Vec4  waterWake{0.0f, -1000.0f, 0.0f, 0.0f}; // xyz = player world pos, w = wake intensity

    // Transient runtime combat pulse (does not overwrite base setting when saved)
    float dynamicChromaticBoost = 0.0f;

    void applyMoodPreset(int moodId) noexcept {
        switch (moodId) {
            case 0: // Black Wind Dusk (黑风山 · 黄昏)
                sunAzimuthDeg = 28.0f; sunElevationDeg = 24.0f; sunIntensity = 5.4f;
                sunColor = {1.0f, 0.82f, 0.56f};
                skyZenithColor = {0.07f, 0.13f, 0.28f};
                skyHorizonColor = {0.78f, 0.45f, 0.24f};
                skyColor = skyHorizonColor;
                cloudCoverage = 0.50f;
                ambientStrength = 0.38f; iblStrength = 1.18f;
                fogColor = {0.42f, 0.33f, 0.28f}; fogDensity = 0.0115f;
                fogBaseHeight = -1.5f; fogHeightFalloff = 0.085f; fogMieScatter = 0.72f;
                godRayWeight = 0.38f;
                toneMapper = 1;
                exposure = 1.12f; contrast = 1.06f; saturation = 1.12f; colorTempShift = 0.08f;
                skyboxPreset = 0; skyboxExposure = 1.05f; giStrength = 1.18f;
                skyVisibilityStrength = 0.65f; multiBounceStrength = 0.48f; ssgiIntensity = 0.88f;
                timeOfDayHours = 17.4f;
                break;
            case 1: // Golden Dawn (禅院破晓)
                sunAzimuthDeg = -36.0f; sunElevationDeg = 34.0f; sunIntensity = 4.8f;
                sunColor = {1.0f, 0.92f, 0.74f};
                skyZenithColor = {0.16f, 0.34f, 0.68f};
                skyHorizonColor = {0.88f, 0.72f, 0.56f};
                skyColor = skyHorizonColor;
                cloudCoverage = 0.40f;
                ambientStrength = 0.42f; iblStrength = 1.15f;
                fogColor = {0.64f, 0.66f, 0.72f}; fogDensity = 0.0085f;
                fogBaseHeight = -1.0f; fogHeightFalloff = 0.09f; fogMieScatter = 0.55f;
                godRayWeight = 0.32f;
                exposure = 1.02f; contrast = 1.04f; saturation = 1.06f; colorTempShift = 0.04f;
                skyboxPreset = 1; skyboxExposure = 1.02f; giStrength = 1.22f;
                skyVisibilityStrength = 0.62f; multiBounceStrength = 0.52f; ssgiIntensity = 0.78f;
                timeOfDayHours = 6.8f;
                break;
            case 2: // Blood Moon Boss (血月妖雾)
                sunAzimuthDeg = 18.0f; sunElevationDeg = 28.0f; sunIntensity = 3.8f;
                sunColor = {1.0f, 0.30f, 0.22f};
                skyZenithColor = {0.03f, 0.03f, 0.07f};
                skyHorizonColor = {0.36f, 0.08f, 0.09f};
                skyColor = skyHorizonColor;
                cloudCoverage = 0.62f;
                ambientStrength = 0.28f; iblStrength = 0.85f;
                fogColor = {0.20f, 0.07f, 0.08f}; fogDensity = 0.015f;
                fogBaseHeight = -1.0f; fogHeightFalloff = 0.07f; fogMieScatter = 0.85f;
                godRayWeight = 0.44f;
                exposure = 1.24f; contrast = 1.14f; saturation = 1.18f; colorTempShift = 0.16f;
                skyboxPreset = 2; skyboxExposure = 1.15f; giStrength = 1.05f;
                skyVisibilityStrength = 0.72f; multiBounceStrength = 0.38f; ssgiIntensity = 0.92f;
                timeOfDayHours = 22.5f;
                break;
            case 3: // Jade Mist (青岚仙雾)
            default:
                sunAzimuthDeg = 52.0f; sunElevationDeg = 38.0f; sunIntensity = 3.6f;
                sunColor = {0.82f, 0.96f, 0.92f};
                skyZenithColor = {0.08f, 0.20f, 0.26f};
                skyHorizonColor = {0.42f, 0.62f, 0.58f};
                skyColor = skyHorizonColor;
                cloudCoverage = 0.58f;
                ambientStrength = 0.46f; iblStrength = 1.10f;
                fogColor = {0.32f, 0.48f, 0.46f}; fogDensity = 0.014f;
                fogBaseHeight = -0.5f; fogHeightFalloff = 0.065f; fogMieScatter = 0.42f;
                godRayWeight = 0.28f;
                exposure = 1.06f; contrast = 1.03f; saturation = 0.96f; colorTempShift = -0.14f;
                skyboxPreset = 3; skyboxExposure = 1.00f; giStrength = 1.20f;
                skyVisibilityStrength = 0.58f; multiBounceStrength = 0.50f; ssgiIntensity = 0.72f;
                timeOfDayHours = 10.5f;
                break;
        }
    }

    void applyQualityPreset(int qualityId) noexcept {
        if (qualityId == 0) { // Cinematic Epic (UE5-style)
            enableShadows = true; shadowSoftness = 1.15f;
            enableSkyDome = true; enableSkyboxCubemap = true; enableFog = true; enableGodRays = true;
            enableSsao = true; ssaoIntensity = 1.20f;
            enableSsgi = true; ssgiIntensity = 0.85f;
            enableBloom = true; bloomIntensity = 0.44f;
            enableFxaa = true; enableToneMapping = true; enableVignette = true;
        } else if (qualityId == 1) { // High
            enableShadows = true; shadowSoftness = 0.90f;
            enableSkyDome = true; enableSkyboxCubemap = true; enableFog = true; enableGodRays = false;
            enableSsao = true; ssaoIntensity = 0.95f;
            enableSsgi = true; ssgiIntensity = 0.60f;
            enableBloom = true; bloomIntensity = 0.34f;
            enableFxaa = true; enableToneMapping = true; enableVignette = true;
        } else { // Performance
            enableShadows = true; shadowSoftness = 0.55f;
            enableSkyDome = true; enableSkyboxCubemap = true; enableFog = true; enableGodRays = false;
            enableSsao = false; enableSsgi = false; enableBloom = false;
            enableFxaa = false; enableToneMapping = true; enableVignette = false;
        }
    }
};

struct CameraData {
    Vec3 position{0.0f, 2.5f, 6.0f};
    Mat4 view = Mat4::identity();
    Mat4 proj = Mat4::identity();
};

class PbrRenderer {
public:
    PbrRenderer(
        const Allocator& allocator,
        const Swapchain& swapchain,
        const AssetManager& assets,
        const std::filesystem::path& shaderDir
    ) : m_ctx(&allocator.context())
      , m_allocator(&allocator)
      , m_swapchain(&swapchain)
      , m_assets(&assets)
      , m_shadowSampler(Sampler::createShadowSampler(allocator.context()))
      , m_linearClampSampler(Sampler::createClampLinear(allocator.context()))
      , m_nearestClampSampler(Sampler::createClampNearest(allocator.context()))
      , m_cubemapSampler(Sampler::createCubemapLinear(allocator.context())) {
        m_supportsWireframe = m_ctx->physicalDevice().getFeatures().fillModeNonSolid == vk::True;

        rebuildEnvironmentMap();
        createOffscreenTargets(swapchain.extent());
        createDescriptors();
        updateResolutionDescriptors();
        createPipelines(shaderDir);
    }

    PbrRenderer(const PbrRenderer&) = delete;
    PbrRenderer& operator=(const PbrRenderer&) = delete;

    void onResize(vk::Extent2D newExtent) {
        if (newExtent.width == 0 || newExtent.height == 0) return;
        m_ctx->waitIdle();
        createResolutionTargets(newExtent);
        updateResolutionDescriptors();
    }

    PbrRenderSettings& settings() noexcept { return m_settings; }
    const PbrRenderSettings& settings() const noexcept { return m_settings; }
    const RenderGraph& renderGraph() const noexcept { return m_renderGraph; }
    bool supportsWireframe() const noexcept { return m_supportsWireframe; }
    std::uint32_t lastDrawnMeshes() const noexcept { return m_lastDrawnMeshes; }
    std::uint32_t lastCulledMeshes() const noexcept { return m_lastCulledMeshes; }
    const std::string& activeSkyboxName() const noexcept { return m_envMap.name; }

    void rebuildEnvironmentMap() {
        m_ctx->waitIdle();
        const int p = std::clamp(m_settings.skyboxPreset, 0, 3);
        const SkyboxBakeParams params{
            .preset = static_cast<SkyboxPreset>(p),
            .sunDir = computeSunDirection(),
            .sunColor = m_settings.sunColor,
            .sunIntensity = m_settings.sunIntensity,
            .zenithColor = m_settings.skyZenithColor,
            .horizonColor = m_settings.skyHorizonColor,
            .fogColor = m_settings.fogColor,
            .cloudCoverage = m_settings.cloudCoverage,
            .envSize = 256,
            .prefilterSize = 64,
        };
        const SkyboxBakeData bake = bakeProceduralSkybox(params);
        m_envMap = EnvironmentMap::upload(*m_allocator, bake);
        m_bakedSkyboxPreset = p;
        if (m_settings.skyboxPreset == 4) m_settings.skyboxPreset = p;
        if (!m_sceneSets.empty()) {
            updateSceneEnvironmentDescriptors();
        }
    }

    void loadHdriSkybox(const std::filesystem::path& path) {
        m_ctx->waitIdle();
        const SkyboxBakeData bake = bakeSkyboxFromEquirectangularFile(path, 256, 64);
        m_envMap = EnvironmentMap::upload(*m_allocator, bake);
        m_settings.skyboxPreset = static_cast<int>(SkyboxPreset::CustomHdri);
        m_bakedSkyboxPreset = m_settings.skyboxPreset;
        m_settings.enableSkyboxCubemap = true;
        if (!m_sceneSets.empty()) {
            updateSceneEnvironmentDescriptors();
        }
    }

    void renderFrame(
        const FrameContext& frame,
        const Scene& scene,
        const CameraData& camera,
        const ImGuiLayer* imguiLayer = nullptr,
        std::span<const VfxVertex> vfxVertices = {},
        float elapsedTimeSec = 0.0f
    ) {
        if (m_settings.skyboxPreset != m_bakedSkyboxPreset &&
            m_settings.skyboxPreset >= 0 && m_settings.skyboxPreset <= 3) {
            rebuildEnvironmentMap();
        }

        const std::array<Mat4, 3> cascades = computeCascadeMatrices();
        extractFrustumPlanes(camera.proj * camera.view);
        updateSceneUbo(frame.frameIndex, scene, camera, cascades, elapsedTimeSec);
        uploadBonePalettes(frame.frameIndex, scene);
        m_lastVfxVertexCount = static_cast<std::uint32_t>(std::min<std::size_t>(vfxVertices.size(), kMaxVfxVertices));
        if (m_lastVfxVertexCount > 0) {
            m_vfxBuffers[frame.frameIndex].writeSpan(vfxVertices.first(m_lastVfxVertexCount));
        }

        // Declarative Vulkan 1.3 Synchronization2 RenderGraph
        m_renderGraph.clear();

        const auto shadowRes     = m_renderGraph.importImage("CSM Shadow Atlas (4096x2048 D32F)", m_shadowAtlas, RGUsage::Undefined);
        const auto hdrRes        = m_renderGraph.importImage("HDR Color (RGBA16F)", m_hdrColor, RGUsage::Undefined);
        const auto opaqueCopyRes = m_renderGraph.importImage("Opaque Scene Copy (RGBA16F)", m_sceneOpaqueCopy, RGUsage::Undefined);
        const auto ssaoRawRes    = m_renderGraph.importImage("SSAO Half-Res (RG16F)", m_ssaoRaw, RGUsage::Undefined);
        const auto ssaoBlurRes = m_renderGraph.importImage("SSAO Bilateral Blur (RG16F)", m_ssaoBlur, RGUsage::Undefined);
        const auto ssgiRawRes  = m_renderGraph.importImage("SSGI Half-Res (RGBA16F)", m_ssgiRaw, RGUsage::Undefined);
        const auto ssgiBlurRes = m_renderGraph.importImage("SSGI Bilateral Blur (RGBA16F)", m_ssgiBlur, RGUsage::Undefined);
        const auto ldrRes      = m_renderGraph.importImage("LDR Composite (RGBA16F)", m_ldrColor, RGUsage::Undefined);

        std::array<RGResourceHandle, kBloomMipCount> bloomRes{};
        for (std::uint32_t i = 0; i < kBloomMipCount; ++i) {
            bloomRes[i] = m_renderGraph.importImage(std::format("Bloom Mip {}", i), m_bloomMips[i], RGUsage::Undefined);
        }

        const auto depthRes = m_renderGraph.importImage(
            "Scene Depth (D32F)",
            m_swapchain->depthImage(),
            m_swapchain->depthImageView(),
            m_swapchain->depthFormat(),
            frame.extent,
            vk::ImageAspectFlagBits::eDepth,
            RGUsage::Undefined
        );
        const auto swapRes = m_renderGraph.importImage(
            "Swapchain Color (BGRA8_SRGB)",
            m_swapchain->image(frame.imageIndex),
            m_swapchain->imageView(frame.imageIndex),
            m_swapchain->colorFormat(),
            frame.extent,
            vk::ImageAspectFlagBits::eColor,
            RGUsage::Undefined
        );

        // Pass 1: 3-Cascade Directional Shadow Atlas (Near 14m / Mid 45m / Far 140m)
        m_renderGraph.addPass(
            "1. CSM Shadow Atlas (3 Cascades)",
            [&](RGPassBuilder& b) {
                b.write(shadowRes, RGUsage::DepthAttachmentWrite);
            },
            [this, &frame, &scene, cascades](const vk::raii::CommandBuffer& cmd) {
                recordShadowAtlasPass(cmd, frame, scene, cascades);
            }
        );

        // Pass 2: Opaque HDR Cook-Torrance/Clearcoat/SSS PBR + Skybox
        m_renderGraph.addPass(
            "2. Opaque HDR PBR + Skybox",
            [&](RGPassBuilder& b) {
                b.read(shadowRes, RGUsage::SampledFragment);
                b.write(hdrRes, RGUsage::ColorAttachmentWrite);
                b.write(depthRes, RGUsage::DepthAttachmentWrite);
            },
            [this, &frame, &scene](const vk::raii::CommandBuffer& cmd) {
                recordPbrPass(cmd, frame, scene);
            }
        );

        // Pass 2b: Snapshot Opaque HDR Scene for Realistic Water Refraction & SSR
        m_renderGraph.addPass(
            "2b. Copy Opaque (Water SSR/Refr)",
            [&](RGPassBuilder& b) {
                b.read(hdrRes, RGUsage::TransferSrc);
                b.write(opaqueCopyRes, RGUsage::TransferDst);
            },
            [this, &frame](const vk::raii::CommandBuffer& cmd) {
                vk::ImageCopy region{
                    .srcSubresource = {vk::ImageAspectFlagBits::eColor, 0, 0, 1},
                    .srcOffset = {0, 0, 0},
                    .dstSubresource = {vk::ImageAspectFlagBits::eColor, 0, 0, 1},
                    .dstOffset = {0, 0, 0},
                    .extent = {frame.extent.width, frame.extent.height, 1},
                };
                cmd.copyImage(
                    m_hdrColor.handle(), vk::ImageLayout::eTransferSrcOptimal,
                    m_sceneOpaqueCopy.handle(), vk::ImageLayout::eTransferDstOptimal,
                    region
                );
            }
        );

        // Pass 2c: Realistic Gerstner Water (Refraction + SSR + Foam) + Additive HDR VFX
        m_renderGraph.addPass(
            "2c. Realistic Water + HDR VFX",
            [&](RGPassBuilder& b) {
                b.read(shadowRes, RGUsage::SampledFragment);
                b.read(opaqueCopyRes, RGUsage::SampledFragment);
                b.read(depthRes, RGUsage::DepthReadOnly);
                b.write(hdrRes, RGUsage::ColorAttachmentReadWrite);
            },
            [this, &frame, &scene](const vk::raii::CommandBuffer& cmd) {
                recordWaterAndVfxPass(cmd, frame, scene);
            }
        );

        // Pass 3: Half-Res Screen-Space Ambient Occlusion (SSAO)
        m_renderGraph.addPass(
            "3. SSAO (Half-Res)",
            [&](RGPassBuilder& b) {
                b.read(depthRes, RGUsage::DepthReadOnly);
                b.write(ssaoRawRes, RGUsage::ColorAttachmentWrite);
            },
            [this, &frame](const vk::raii::CommandBuffer& cmd) {
                recordSsaoPass(cmd, frame);
            }
        );

        // Pass 4: SSAO Bilateral Depth-Aware Blur
        m_renderGraph.addPass(
            "4. SSAO Bilateral Blur",
            [&](RGPassBuilder& b) {
                b.read(ssaoRawRes, RGUsage::SampledFragment);
                b.read(depthRes, RGUsage::DepthReadOnly);
                b.write(ssaoBlurRes, RGUsage::ColorAttachmentWrite);
            },
            [this](const vk::raii::CommandBuffer& cmd) {
                recordSsaoBlurPass(cmd);
            }
        );

        // Pass 4b: Half-Res Real-Time Screen-Space Global Illumination (SSGI)
        m_renderGraph.addPass(
            "4b. SSGI Raymarch (Half-Res)",
            [&](RGPassBuilder& b) {
                b.read(hdrRes, RGUsage::SampledFragment);
                b.read(depthRes, RGUsage::DepthReadOnly);
                b.write(ssgiRawRes, RGUsage::ColorAttachmentWrite);
            },
            [this, &frame](const vk::raii::CommandBuffer& cmd) {
                recordSsgiPass(cmd, frame);
            }
        );

        // Pass 4c: SSGI Depth-Aware Bilateral Denoise
        m_renderGraph.addPass(
            "4c. SSGI Bilateral Denoise",
            [&](RGPassBuilder& b) {
                b.read(ssgiRawRes, RGUsage::SampledFragment);
                b.read(depthRes, RGUsage::DepthReadOnly);
                b.write(ssgiBlurRes, RGUsage::ColorAttachmentWrite);
            },
            [this](const vk::raii::CommandBuffer& cmd) {
                recordSsgiBlurPass(cmd);
            }
        );

        // Pass 5..9: Dual-Kawase Bloom Downsample Pyramid (5 Mips, Karis anti-firefly)
        for (std::uint32_t i = 0; i < kBloomMipCount; ++i) {
            const auto srcRes = (i == 0) ? hdrRes : bloomRes[i - 1];
            m_renderGraph.addPass(
                std::format("5.{}. Bloom Down Mip {}", i, i),
                [&, srcRes, i](RGPassBuilder& b) {
                    b.read(srcRes, RGUsage::SampledFragment);
                    b.write(bloomRes[i], RGUsage::ColorAttachmentWrite);
                },
                [this, i](const vk::raii::CommandBuffer& cmd) {
                    recordBloomDownPass(cmd, i);
                }
            );
        }

        // Pass 10: Dual-Kawase Bloom Additive Upsample Chain (Mip 4 -> Mip 0)
        for (int i = static_cast<int>(kBloomMipCount) - 2; i >= 0; --i) {
            const std::uint32_t dstIdx = static_cast<std::uint32_t>(i);
            m_renderGraph.addPass(
                std::format("6.{}. Bloom Up Mip {}", dstIdx, dstIdx),
                [&, dstIdx](RGPassBuilder& b) {
                    b.read(bloomRes[dstIdx + 1], RGUsage::SampledFragment);
                    b.write(bloomRes[dstIdx], RGUsage::ColorAttachmentReadWrite);
                },
                [this, dstIdx](const vk::raii::CommandBuffer& cmd) {
                    recordBloomUpPass(cmd, dstIdx);
                }
            );
        }

        // Pass 11: Cinematic Composite (SSAO + SSGI + God-Rays + Bloom + CA + ACES/AgX + Color Grade)
        m_renderGraph.addPass(
            "7. ToneMap / AgX / GodRays / GI",
            [&](RGPassBuilder& b) {
                b.read(hdrRes, RGUsage::SampledFragment);
                b.read(bloomRes[0], RGUsage::SampledFragment);
                b.read(ssaoBlurRes, RGUsage::SampledFragment);
                b.read(depthRes, RGUsage::DepthReadOnly);
                b.read(ssgiBlurRes, RGUsage::SampledFragment);
                b.write(ldrRes, RGUsage::ColorAttachmentWrite);
            },
            [this, &frame](const vk::raii::CommandBuffer& cmd) {
                recordToneMapPass(cmd, frame);
            }
        );

        // Pass 12: FXAA 3.11 Edge Anti-Aliasing -> Swapchain (Linear -> Hardware sRGB)
        m_renderGraph.addPass(
            "8. FXAA Anti-Aliasing",
            [&](RGPassBuilder& b) {
                b.read(ldrRes, RGUsage::SampledFragment);
                b.write(swapRes, RGUsage::ColorAttachmentWrite);
            },
            [this, &frame](const vk::raii::CommandBuffer& cmd) {
                recordFxaaPass(cmd, frame);
            }
        );

        // Pass 13: ImGui Editor / Wukong HUD Overlay
        if (imguiLayer) {
            m_renderGraph.addPass(
                "9. UI / Wukong HUD Overlay",
                [&](RGPassBuilder& b) {
                    b.write(swapRes, RGUsage::ColorAttachmentReadWrite);
                },
                [this, &frame, imguiLayer](const vk::raii::CommandBuffer& cmd) {
                    imguiLayer->render(cmd, m_swapchain->imageView(frame.imageIndex), frame.extent);
                }
            );
        }

        m_renderGraph.markForPresent(swapRes);
        m_renderGraph.execute(frame.commandBuffer());
    }

private:
    struct alignas(16) GpuPointLight {
        Vec4 positionRange{};
        Vec4 colorIntensity{};
    };

    struct alignas(16) GpuSceneUBO {
        Mat4 view;
        Mat4 proj;
        Mat4 viewProj;
        Mat4 invViewProj;
        Mat4 invProj;
        std::array<Mat4, 3> lightSpaceMatrices{};
        Vec4 cascadeSplits;     // x=near, y=mid, z=far, w=shadowSoftness
        Vec4 cameraPos;         // xyz=camPos, w=ambientStrength
        Vec4 sunDirection;      // xyz=sunDir, w=shadowBias
        Vec4 sunColorIntensity; // rgb=color, w=intensity
        Vec4 skyZenithColor;    // rgb=zenith, w=cloudCoverage
        Vec4 skyHorizonColor;   // rgb=horizon, w=elapsedTime
        Vec4 fogColorDensity;   // rgb=fogColor, w=fogDensity
        Vec4 fogHeightParams;   // x=baseHeight, y=heightFalloff, z=mieScatter, w=godRayWeight
        Vec4 params;            // x=pointLightCount, y=enableShadows, z=iblStrength, w=exposure
        std::array<GpuPointLight, kMaxPointLights> pointLights{};
        Vec4 skyboxParams;      // x=skyboxRotRad, y=skyboxExposure, z=useCubemap, w=giStrength
        Vec4 giParams;          // x=ssgiIntensity, y=ssgiRadius, z=skyVisibility, w=multiBounceStrength
        std::array<Vec4, 9> shCoeffs{};
        Vec4 envStateParams;    // x=underwaterFactor, y=waterSurfaceY, z=interiorBlend, w=interiorSunScale
    };

    struct ShadowPush {
        Mat4 lightMvp;
        std::uint32_t boneOffset = 0;
        std::uint32_t boneCount = 0;
        std::uint32_t pad0 = 0;
        std::uint32_t pad1 = 0;
    };

    struct MeshPush {
        Mat4 model;
        std::uint32_t boneOffset = 0;
        std::uint32_t boneCount = 0;
        std::uint32_t pad0 = 0;
        std::uint32_t pad1 = 0;
    };

    struct WaterPush {
        Mat4 model;
        Vec4 playerWake{};
    };

    struct SsaoPush {
        float radius = 0.72f;
        float bias = 0.025f;
        float intensity = 1.15f;
        float enabled = 1.0f;
    };

    struct SsgiPush {
        float radius = 3.2f;
        float intensity = 0.85f;
        float thickness = 1.25f;
        float enabled = 1.0f;
    };

    struct BloomDownPush {
        Vec2 srcTexelSize{};
        float threshold = 1.05f;
        float knee = 0.55f;
        std::uint32_t isFirstMip = 0;
        std::uint32_t enabled = 1;
        float pad0 = 0.0f;
        float pad1 = 0.0f;
    };

    struct BloomUpPush {
        Vec2 srcTexelSize{};
        float filterRadius = 1.25f;
        float pad = 0.0f;
    };

    struct ToneMapPush {
        float exposure = 1.08f;
        float bloomIntensity = 0.42f;
        float ssaoIntensity = 1.15f;
        float ssgiIntensity = 0.85f;
        float contrast = 1.06f;
        float saturation = 1.10f;
        float colorTempShift = 0.08f;
        float vignetteStrength = 0.22f;
        float filmGrain = 0.014f;
        float chromaticAberration = 0.0010f;
        float godRayWeight = 0.34f;
        std::uint32_t toneMapper = 1;
        std::uint32_t flags = 0x3F;
        float pad0 = 0.0f;
        float pad1 = 0.0f;
        float pad2 = 0.0f;
    };

    struct FxaaPush {
        Vec2 texelSize{};
        std::uint32_t enabled = 1;
        float pad = 0.0f;
    };

    static vk::Extent2D halfExtent(vk::Extent2D e, std::uint32_t shift = 1) noexcept {
        return {std::max(1u, e.width >> shift), std::max(1u, e.height >> shift)};
    }

    void createResolutionTargets(vk::Extent2D extent) {
        m_hdrColor = Image::createColorAttachment(
            *m_allocator, extent, vk::Format::eR16G16B16A16Sfloat,
            vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferSrc
        );
        m_sceneOpaqueCopy = Image::createColorAttachment(
            *m_allocator, extent, vk::Format::eR16G16B16A16Sfloat,
            vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst
        );
        m_ldrColor = Image::createColorAttachment(*m_allocator, extent, vk::Format::eR16G16B16A16Sfloat, vk::ImageUsageFlagBits::eSampled);

        const vk::Extent2D half = halfExtent(extent, 1);
        m_ssaoRaw  = Image::createColorAttachment(*m_allocator, half, vk::Format::eR16G16Sfloat, vk::ImageUsageFlagBits::eSampled);
        m_ssaoBlur = Image::createColorAttachment(*m_allocator, half, vk::Format::eR16G16Sfloat, vk::ImageUsageFlagBits::eSampled);
        m_ssgiRaw  = Image::createColorAttachment(*m_allocator, half, vk::Format::eR16G16B16A16Sfloat, vk::ImageUsageFlagBits::eSampled);
        m_ssgiBlur = Image::createColorAttachment(*m_allocator, half, vk::Format::eR16G16B16A16Sfloat, vk::ImageUsageFlagBits::eSampled);

        for (std::uint32_t i = 0; i < kBloomMipCount; ++i) {
            const vk::Extent2D mipExt = halfExtent(extent, i + 1);
            m_bloomMips[i] = Image::createColorAttachment(*m_allocator, mipExt, vk::Format::eR16G16B16A16Sfloat, vk::ImageUsageFlagBits::eSampled);
        }
    }

    void createOffscreenTargets(vk::Extent2D extent) {
        m_shadowAtlas = Image::createDepthAttachment(
            *m_allocator,
            vk::Extent2D{kShadowAtlasWidth, kShadowAtlasHeight},
            vk::Format::eD32Sfloat,
            true
        );
        createResolutionTargets(extent);
    }

    void createDescriptors() {
        // Set 0: Global Scene UBO + CSM Shadow Atlas + Bone Palette SSBO + Skybox & Prefilter Cubemaps
        m_sceneLayout = DescriptorSetLayoutBuilder{}
            .addBinding(0, vk::DescriptorType::eUniformBuffer, vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment)
            .addBinding(1, vk::DescriptorType::eCombinedImageSampler, vk::ShaderStageFlagBits::eFragment)
            .addBinding(2, vk::DescriptorType::eStorageBuffer, vk::ShaderStageFlagBits::eVertex)
            .addBinding(3, vk::DescriptorType::eCombinedImageSampler, vk::ShaderStageFlagBits::eFragment)
            .addBinding(4, vk::DescriptorType::eCombinedImageSampler, vk::ShaderStageFlagBits::eFragment)
            .build(*m_ctx);

        // Single-texture layout (Bloom Down/Up, SSAO raw, FXAA)
        m_singleTexLayout = DescriptorSetLayoutBuilder{}
            .addBinding(0, vk::DescriptorType::eCombinedImageSampler, vk::ShaderStageFlagBits::eFragment)
            .build(*m_ctx);

        // Two-texture layout (SSAO bilateral blur / SSGI raymarch / SSGI blur)
        m_ssaoBlurLayout = DescriptorSetLayoutBuilder{}
            .addBinding(0, vk::DescriptorType::eCombinedImageSampler, vk::ShaderStageFlagBits::eFragment)
            .addBinding(1, vk::DescriptorType::eCombinedImageSampler, vk::ShaderStageFlagBits::eFragment)
            .build(*m_ctx);

        // Composite Post layout (HDR + Bloom + SSAO + Depth + SSGI)
        m_postLayout = DescriptorSetLayoutBuilder{}
            .addBinding(0, vk::DescriptorType::eCombinedImageSampler, vk::ShaderStageFlagBits::eFragment)
            .addBinding(1, vk::DescriptorType::eCombinedImageSampler, vk::ShaderStageFlagBits::eFragment)
            .addBinding(2, vk::DescriptorType::eCombinedImageSampler, vk::ShaderStageFlagBits::eFragment)
            .addBinding(3, vk::DescriptorType::eCombinedImageSampler, vk::ShaderStageFlagBits::eFragment)
            .addBinding(4, vk::DescriptorType::eCombinedImageSampler, vk::ShaderStageFlagBits::eFragment)
            .build(*m_ctx);

        static constexpr std::array poolRatios{
            PoolSizeRatio{vk::DescriptorType::eUniformBuffer, 1.0f},
            PoolSizeRatio{vk::DescriptorType::eStorageBuffer, 1.0f},
            PoolSizeRatio{vk::DescriptorType::eCombinedImageSampler, 6.0f},
        };
        m_descriptorPool = DescriptorAllocator(*m_ctx, kMaxFramesInFlight + 32, poolRatios);

        m_sceneSets = m_descriptorPool.allocateMany(*m_sceneLayout, kMaxFramesInFlight);
        m_sceneUbos.reserve(kMaxFramesInFlight);
        m_boneBuffers.reserve(kMaxFramesInFlight);
        m_vfxBuffers.reserve(kMaxFramesInFlight);
        const std::vector<Mat4> identityBones(kMaxBoneMatrices, Mat4::identity());
        for (std::uint32_t i = 0; i < kMaxFramesInFlight; ++i) {
            m_sceneUbos.push_back(Buffer::createUniformBuffer(*m_allocator, sizeof(GpuSceneUBO)));
            m_boneBuffers.push_back(Buffer::createStorageBuffer(*m_allocator, sizeof(Mat4) * kMaxBoneMatrices, true));
            m_vfxBuffers.push_back(Buffer(
                *m_allocator,
                sizeof(VfxVertex) * kMaxVfxVertices,
                vk::BufferUsageFlagBits::eVertexBuffer,
                MemoryUsage::CpuToGpu,
                true
            ));
            m_boneBuffers[i].writeSpan<Mat4>(identityBones);
            DescriptorWriter{}
                .writeBuffer(0, m_sceneUbos[i])
                .writeImage(1, m_shadowAtlas, m_shadowSampler, vk::ImageLayout::eShaderReadOnlyOptimal)
                .writeBuffer(2, m_boneBuffers[i], vk::DescriptorType::eStorageBuffer)
                .writeImage(3, m_envMap.skyboxCube, m_cubemapSampler, vk::ImageLayout::eShaderReadOnlyOptimal)
                .writeImage(4, m_envMap.prefilterCube, m_cubemapSampler, vk::ImageLayout::eShaderReadOnlyOptimal)
                .update(*m_ctx, *m_sceneSets[i]);
        }

        m_ssaoSet = m_descriptorPool.allocate(*m_singleTexLayout);
        m_ssaoBlurSet = m_descriptorPool.allocate(*m_ssaoBlurLayout);
        m_ssgiSet = m_descriptorPool.allocate(*m_ssaoBlurLayout);
        m_ssgiBlurSet = m_descriptorPool.allocate(*m_ssaoBlurLayout);
        m_waterEnvSet = m_descriptorPool.allocate(*m_ssaoBlurLayout);
        m_bloomDownSets = m_descriptorPool.allocateMany(*m_singleTexLayout, kBloomMipCount);
        m_bloomUpSets = m_descriptorPool.allocateMany(*m_singleTexLayout, kBloomMipCount - 1);
        m_postSet = m_descriptorPool.allocate(*m_postLayout);
        m_fxaaSet = m_descriptorPool.allocate(*m_singleTexLayout);
    }

    void updateSceneEnvironmentDescriptors() {
        for (std::uint32_t i = 0; i < kMaxFramesInFlight; ++i) {
            DescriptorWriter{}
                .writeImage(3, m_envMap.skyboxCube, m_cubemapSampler, vk::ImageLayout::eShaderReadOnlyOptimal)
                .writeImage(4, m_envMap.prefilterCube, m_cubemapSampler, vk::ImageLayout::eShaderReadOnlyOptimal)
                .update(*m_ctx, *m_sceneSets[i]);
        }
    }

    void updateResolutionDescriptors() {
        DescriptorWriter{}
            .writeImage(0, m_swapchain->depthImageView(), m_nearestClampSampler, vk::ImageLayout::eDepthReadOnlyOptimal)
            .update(*m_ctx, *m_ssaoSet);

        DescriptorWriter{}
            .writeImage(0, m_ssaoRaw, m_linearClampSampler, vk::ImageLayout::eShaderReadOnlyOptimal)
            .writeImage(1, m_swapchain->depthImageView(), m_nearestClampSampler, vk::ImageLayout::eDepthReadOnlyOptimal)
            .update(*m_ctx, *m_ssaoBlurSet);

        DescriptorWriter{}
            .writeImage(0, m_hdrColor, m_linearClampSampler, vk::ImageLayout::eShaderReadOnlyOptimal)
            .writeImage(1, m_swapchain->depthImageView(), m_nearestClampSampler, vk::ImageLayout::eDepthReadOnlyOptimal)
            .update(*m_ctx, *m_ssgiSet);

        DescriptorWriter{}
            .writeImage(0, m_ssgiRaw, m_linearClampSampler, vk::ImageLayout::eShaderReadOnlyOptimal)
            .writeImage(1, m_swapchain->depthImageView(), m_nearestClampSampler, vk::ImageLayout::eDepthReadOnlyOptimal)
            .update(*m_ctx, *m_ssgiBlurSet);

        DescriptorWriter{}
            .writeImage(0, m_sceneOpaqueCopy, m_linearClampSampler, vk::ImageLayout::eShaderReadOnlyOptimal)
            .writeImage(1, m_swapchain->depthImageView(), m_nearestClampSampler, vk::ImageLayout::eDepthReadOnlyOptimal)
            .update(*m_ctx, *m_waterEnvSet);

        for (std::uint32_t i = 0; i < kBloomMipCount; ++i) {
            const Image& src = (i == 0) ? m_hdrColor : m_bloomMips[i - 1];
            DescriptorWriter{}
                .writeImage(0, src, m_linearClampSampler, vk::ImageLayout::eShaderReadOnlyOptimal)
                .update(*m_ctx, *m_bloomDownSets[i]);
        }
        for (std::uint32_t i = 0; i + 1 < kBloomMipCount; ++i) {
            DescriptorWriter{}
                .writeImage(0, m_bloomMips[i + 1], m_linearClampSampler, vk::ImageLayout::eShaderReadOnlyOptimal)
                .update(*m_ctx, *m_bloomUpSets[i]);
        }

        DescriptorWriter{}
            .writeImage(0, m_hdrColor, m_linearClampSampler, vk::ImageLayout::eShaderReadOnlyOptimal)
            .writeImage(1, m_bloomMips[0], m_linearClampSampler, vk::ImageLayout::eShaderReadOnlyOptimal)
            .writeImage(2, m_ssaoBlur, m_linearClampSampler, vk::ImageLayout::eShaderReadOnlyOptimal)
            .writeImage(3, m_swapchain->depthImageView(), m_nearestClampSampler, vk::ImageLayout::eDepthReadOnlyOptimal)
            .writeImage(4, m_ssgiBlur, m_linearClampSampler, vk::ImageLayout::eShaderReadOnlyOptimal)
            .update(*m_ctx, *m_postSet);

        DescriptorWriter{}
            .writeImage(0, m_ldrColor, m_linearClampSampler, vk::ImageLayout::eShaderReadOnlyOptimal)
            .update(*m_ctx, *m_fxaaSet);
    }

    void createPipelines(const std::filesystem::path& shaderDir) {
        auto shadowVert    = ShaderModule::fromFile(*m_ctx, shaderDir / "shadow.vert.spv");
        auto pbrVert       = ShaderModule::fromFile(*m_ctx, shaderDir / "pbr.vert.spv");
        auto pbrFrag       = ShaderModule::fromFile(*m_ctx, shaderDir / "pbr.frag.spv");
        auto waterVert     = ShaderModule::fromFile(*m_ctx, shaderDir / "water.vert.spv");
        auto waterFrag     = ShaderModule::fromFile(*m_ctx, shaderDir / "water.frag.spv");
        auto skyVert       = ShaderModule::fromFile(*m_ctx, shaderDir / "sky.vert.spv");
        auto skyFrag       = ShaderModule::fromFile(*m_ctx, shaderDir / "sky.frag.spv");
        auto fullVert      = ShaderModule::fromFile(*m_ctx, shaderDir / "tonemap.vert.spv");
        auto ssaoFrag      = ShaderModule::fromFile(*m_ctx, shaderDir / "ssao.frag.spv");
        auto ssaoBlurFrag  = ShaderModule::fromFile(*m_ctx, shaderDir / "ssao_blur.frag.spv");
        auto ssgiFrag      = ShaderModule::fromFile(*m_ctx, shaderDir / "ssgi.frag.spv");
        auto ssgiBlurFrag  = ShaderModule::fromFile(*m_ctx, shaderDir / "ssgi_blur.frag.spv");
        auto bloomDownFrag = ShaderModule::fromFile(*m_ctx, shaderDir / "bloom_downsample.frag.spv");
        auto bloomUpFrag   = ShaderModule::fromFile(*m_ctx, shaderDir / "bloom_upsample.frag.spv");
        auto toneFrag      = ShaderModule::fromFile(*m_ctx, shaderDir / "tonemap.frag.spv");
        auto fxaaFrag      = ShaderModule::fromFile(*m_ctx, shaderDir / "fxaa.frag.spv");
        auto vfxVert       = ShaderModule::fromFile(*m_ctx, shaderDir / "vfx.vert.spv");
        auto vfxFrag       = ShaderModule::fromFile(*m_ctx, shaderDir / "vfx.frag.spv");

        // 1. CSM Shadow Atlas Pipeline (double-sided so thin eaves/capes/plumes/weapons cast gap-free shadows!)
        m_shadowPipeline = GraphicsPipelineBuilder{}
            .setVertexShaderOnly(shadowVert)
            .setVertexType<PBRVertex>()
            .setCullMode(vk::CullModeFlagBits::eNone, vk::FrontFace::eCounterClockwise)
            .setDepthTest(true, true)
            .setDepthBias(0.95f, 2.0f)
            .setDepthFormat(m_shadowAtlas.format())
            .setDescriptorSetLayouts({*m_sceneLayout})
            .addPushConstantRange(vk::ShaderStageFlagBits::eVertex, sizeof(ShadowPush))
            .build(*m_ctx);

        // 2. HDR PBR Pipeline (solid, double-sided for foliage/capes/hair cards)
        m_pbrPipeline = GraphicsPipelineBuilder{}
            .setShaders(pbrVert, pbrFrag)
            .setVertexType<PBRVertex>()
            .setCullMode(vk::CullModeFlagBits::eNone, vk::FrontFace::eCounterClockwise)
            .setDepthTest(true, true)
            .setColorFormat(m_hdrColor.format())
            .setDepthFormat(m_swapchain->depthFormat())
            .setDescriptorSetLayouts({*m_sceneLayout, m_assets->materialDescriptorLayout()})
            .addPushConstantRange(vk::ShaderStageFlagBits::eVertex, sizeof(MeshPush))
            .build(*m_ctx);

        if (m_supportsWireframe) {
            m_pbrWireframePipeline = GraphicsPipelineBuilder{}
                .setShaders(pbrVert, pbrFrag)
                .setVertexType<PBRVertex>()
                .setPolygonMode(vk::PolygonMode::eLine)
                .setCullMode(vk::CullModeFlagBits::eNone, vk::FrontFace::eCounterClockwise)
                .setDepthTest(true, true)
                .setColorFormat(m_hdrColor.format())
                .setDepthFormat(m_swapchain->depthFormat())
                .setDescriptorSetLayouts({*m_sceneLayout, m_assets->materialDescriptorLayout()})
                .addPushConstantRange(vk::ShaderStageFlagBits::eVertex, sizeof(MeshPush))
                .build(*m_ctx);
        }

        // 2b. Physical Rayleigh/Mie Sky Dome + Drifting FBM Clouds
        m_skyPipeline = GraphicsPipelineBuilder{}
            .setShaders(skyVert, skyFrag)
            .setCullMode(vk::CullModeFlagBits::eNone)
            .setDepthTest(true, false, vk::CompareOp::eLessOrEqual)
            .setColorFormat(m_hdrColor.format())
            .setDepthFormat(m_swapchain->depthFormat())
            .setDescriptorSetLayouts({*m_sceneLayout})
            .build(*m_ctx);

        // 2b-water. Realistic AAA Gerstner Water (Refraction + Beer-Lambert + SSR + Caustics + Foam + Wake)
        m_waterPipeline = GraphicsPipelineBuilder{}
            .setShaders(waterVert, waterFrag)
            .setVertexType<PBRVertex>()
            .setCullMode(vk::CullModeFlagBits::eNone)
            .setDepthTest(true, false)
            .setBlending(BlendMode::Alpha)
            .setColorFormat(m_hdrColor.format())
            .setDepthFormat(m_swapchain->depthFormat())
            .setDescriptorSetLayouts({*m_sceneLayout, m_assets->materialDescriptorLayout(), *m_ssaoBlurLayout})
            .addPushConstantRange(vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment, sizeof(WaterPush))
            .build(*m_ctx);

        // 2c. Additive HDR Combat VFX (Weapon Ribbon Trails & Sparks)
        m_vfxPipeline = GraphicsPipelineBuilder{}
            .setShaders(vfxVert, vfxFrag)
            .setVertexType<VfxVertex>()
            .setCullMode(vk::CullModeFlagBits::eNone)
            .setDepthTest(true, false)
            .setBlending(BlendMode::Additive)
            .setColorFormat(m_hdrColor.format())
            .setDepthFormat(m_swapchain->depthFormat())
            .setDescriptorSetLayouts({*m_sceneLayout})
            .build(*m_ctx);

        // 3. Half-Res SSAO
        m_ssaoPipeline = GraphicsPipelineBuilder{}
            .setShaders(fullVert, ssaoFrag)
            .setCullMode(vk::CullModeFlagBits::eNone)
            .setDepthTest(false, false)
            .setColorFormat(m_ssaoRaw.format())
            .setDescriptorSetLayouts({*m_sceneLayout, *m_singleTexLayout})
            .addPushConstantRange(vk::ShaderStageFlagBits::eFragment, sizeof(SsaoPush))
            .build(*m_ctx);

        // 4. SSAO Bilateral Blur
        m_ssaoBlurPipeline = GraphicsPipelineBuilder{}
            .setShaders(fullVert, ssaoBlurFrag)
            .setCullMode(vk::CullModeFlagBits::eNone)
            .setDepthTest(false, false)
            .setColorFormat(m_ssaoBlur.format())
            .setDescriptorSetLayouts({*m_ssaoBlurLayout})
            .build(*m_ctx);

        // 4b. Half-Res Real-Time SSGI Raymarch
        m_ssgiPipeline = GraphicsPipelineBuilder{}
            .setShaders(fullVert, ssgiFrag)
            .setCullMode(vk::CullModeFlagBits::eNone)
            .setDepthTest(false, false)
            .setColorFormat(m_ssgiRaw.format())
            .setDescriptorSetLayouts({*m_sceneLayout, *m_ssaoBlurLayout})
            .addPushConstantRange(vk::ShaderStageFlagBits::eFragment, sizeof(SsgiPush))
            .build(*m_ctx);

        // 4c. SSGI Bilateral Denoise
        m_ssgiBlurPipeline = GraphicsPipelineBuilder{}
            .setShaders(fullVert, ssgiBlurFrag)
            .setCullMode(vk::CullModeFlagBits::eNone)
            .setDepthTest(false, false)
            .setColorFormat(m_ssgiBlur.format())
            .setDescriptorSetLayouts({*m_ssaoBlurLayout})
            .build(*m_ctx);

        // 5. Dual-Kawase Bloom Downsample
        m_bloomDownPipeline = GraphicsPipelineBuilder{}
            .setShaders(fullVert, bloomDownFrag)
            .setCullMode(vk::CullModeFlagBits::eNone)
            .setDepthTest(false, false)
            .setColorFormat(m_bloomMips[0].format())
            .setDescriptorSetLayouts({*m_singleTexLayout})
            .addPushConstantRange(vk::ShaderStageFlagBits::eFragment, sizeof(BloomDownPush))
            .build(*m_ctx);

        // 6. Dual-Kawase Bloom Additive Upsample
        m_bloomUpPipeline = GraphicsPipelineBuilder{}
            .setShaders(fullVert, bloomUpFrag)
            .setCullMode(vk::CullModeFlagBits::eNone)
            .setDepthTest(false, false)
            .setBlending(BlendMode::Additive)
            .setColorFormat(m_bloomMips[0].format())
            .setDescriptorSetLayouts({*m_singleTexLayout})
            .addPushConstantRange(vk::ShaderStageFlagBits::eFragment, sizeof(BloomUpPush))
            .build(*m_ctx);

        // 7. Cinematic Post Composite (SSAO + God-Rays + Bloom + CA + ACES/AgX + Color Grade)
        m_toneMapPipeline = GraphicsPipelineBuilder{}
            .setShaders(fullVert, toneFrag)
            .setCullMode(vk::CullModeFlagBits::eNone)
            .setDepthTest(false, false)
            .setColorFormat(m_ldrColor.format())
            .setDescriptorSetLayouts({*m_sceneLayout, *m_postLayout})
            .addPushConstantRange(vk::ShaderStageFlagBits::eFragment, sizeof(ToneMapPush))
            .build(*m_ctx);

        // 8. FXAA 3.11 Edge Anti-Aliasing -> Swapchain (BGRA8_SRGB)
        m_fxaaPipeline = GraphicsPipelineBuilder{}
            .setShaders(fullVert, fxaaFrag)
            .setCullMode(vk::CullModeFlagBits::eNone)
            .setDepthTest(false, false)
            .setColorFormat(m_swapchain->colorFormat())
            .setDescriptorSetLayouts({*m_singleTexLayout})
            .addPushConstantRange(vk::ShaderStageFlagBits::eFragment, sizeof(FxaaPush))
            .build(*m_ctx);
    }

    Vec3 computeSunDirection() const noexcept {
        const float az = radians(m_settings.sunAzimuthDeg);
        const float el = radians(m_settings.sunElevationDeg);
        return normalize({
            std::cos(el) * std::sin(az),
            std::sin(el),
            std::cos(el) * std::cos(az),
        });
    }

    std::array<Mat4, 3> computeCascadeMatrices() const noexcept {
        const Vec3 sunDir = computeSunDirection();
        const Vec3 focus = m_settings.shadowFocus;
        const float base = std::clamp(m_settings.shadowRadius, 12.0f, 120.0f);
        const std::array<float, 3> radii{base * 0.34f, base * 1.05f, base * 2.85f};
        const std::array<float, 3> resolutions{2048.0f, 1024.0f, 1024.0f};
        std::array<Mat4, 3> out{};
        const Vec3 up = (std::abs(sunDir.y) > 0.96f) ? Vec3{0.0f, 0.0f, 1.0f} : Vec3{0.0f, 1.0f, 0.0f};

        for (int i = 0; i < 3; ++i) {
            const float r = radii[i];
            const float pullback = std::max(85.0f, r * 3.0f);
            // Origin-centered light view + texel-snapped ortho bounds eliminates shadow shimmering!
            const Mat4 lightView = Mat4::lookAt(sunDir * pullback, {0.0f, 0.0f, 0.0f}, up);
            const float fx = lightView.at(0, 0) * focus.x + lightView.at(1, 0) * focus.y + lightView.at(2, 0) * focus.z;
            const float fy = lightView.at(0, 1) * focus.x + lightView.at(1, 1) * focus.y + lightView.at(2, 1) * focus.z;
            const float texelWorld = (2.0f * r) / resolutions[i];
            const float snapX = std::floor(fx / texelWorld) * texelWorld;
            const float snapY = std::floor(fy / texelWorld) * texelWorld;
            const Mat4 lightProj = Mat4::orthoVulkan(snapX - r, snapX + r, snapY - r, snapY + r, 1.0f, pullback + r * 3.5f);
            out[i] = lightProj * lightView;
        }
        return out;
    }

    void extractFrustumPlanes(const Mat4& vp) noexcept {
        auto row = [&](int r) noexcept -> Vec4 {
            return {vp.at(0, r), vp.at(1, r), vp.at(2, r), vp.at(3, r)};
        };
        const Vec4 r0 = row(0), r1 = row(1), r2 = row(2), r3 = row(3);
        auto makePlane = [](const Vec4& v) noexcept -> Vec4 {
            const float len = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
            const float inv = (len > 1e-6f) ? (1.0f / len) : 1.0f;
            return {v.x * inv, v.y * inv, v.z * inv, v.w * inv};
        };
        m_frustumPlanes[0] = makePlane({r3.x + r0.x, r3.y + r0.y, r3.z + r0.z, r3.w + r0.w});
        m_frustumPlanes[1] = makePlane({r3.x - r0.x, r3.y - r0.y, r3.z - r0.z, r3.w - r0.w});
        m_frustumPlanes[2] = makePlane({r3.x + r1.x, r3.y + r1.y, r3.z + r1.z, r3.w + r1.w});
        m_frustumPlanes[3] = makePlane({r3.x - r1.x, r3.y - r1.y, r3.z - r1.z, r3.w - r1.w});
        m_frustumPlanes[4] = makePlane({r2.x,        r2.y,        r2.z,        r2.w});
        m_frustumPlanes[5] = makePlane({r3.x - r2.x, r3.y - r2.y, r3.z - r2.z, r3.w - r2.w});
    }

    bool isWorldAabbVisible(const AABB& localBounds, const Mat4& worldMat) const noexcept {
        if (!m_settings.enableFrustumCulling) return true;
        const Vec3 c = localBounds.center();
        const Vec3 e = localBounds.extents();
        const Vec3 wc{
            worldMat.at(0, 0) * c.x + worldMat.at(1, 0) * c.y + worldMat.at(2, 0) * c.z + worldMat.at(3, 0),
            worldMat.at(0, 1) * c.x + worldMat.at(1, 1) * c.y + worldMat.at(2, 1) * c.z + worldMat.at(3, 1),
            worldMat.at(0, 2) * c.x + worldMat.at(1, 2) * c.y + worldMat.at(2, 2) * c.z + worldMat.at(3, 2),
        };
        const Vec3 we{
            std::abs(worldMat.at(0, 0)) * e.x + std::abs(worldMat.at(1, 0)) * e.y + std::abs(worldMat.at(2, 0)) * e.z,
            std::abs(worldMat.at(0, 1)) * e.x + std::abs(worldMat.at(1, 1)) * e.y + std::abs(worldMat.at(2, 1)) * e.z,
            std::abs(worldMat.at(0, 2)) * e.x + std::abs(worldMat.at(1, 2)) * e.y + std::abs(worldMat.at(2, 2)) * e.z,
        };
        for (const auto& p : m_frustumPlanes) {
            const float dist = p.x * wc.x + p.y * wc.y + p.z * wc.z + p.w;
            const float radius = std::abs(p.x) * we.x + std::abs(p.y) * we.y + std::abs(p.z) * we.z;
            if (dist + radius < 0.0f) return false;
        }
        return true;
    }

    void updateSceneUbo(
        std::uint32_t frameIndex,
        const Scene& scene,
        const CameraData& camera,
        const std::array<Mat4, 3>& cascades,
        float elapsedTimeSec
    ) {
        const Mat4 vp = camera.proj * camera.view;
        GpuSceneUBO ubo{};
        ubo.view = camera.view;
        ubo.proj = camera.proj;
        ubo.viewProj = vp;
        ubo.invViewProj = Mat4::inverse(vp);
        ubo.invProj = Mat4::inverse(camera.proj);
        ubo.lightSpaceMatrices = cascades;
        const float base = std::clamp(m_settings.shadowRadius, 12.0f, 120.0f);
        ubo.cascadeSplits = {base * 0.34f * 1.15f, base * 1.05f * 1.15f, base * 2.85f * 1.15f, m_settings.shadowSoftness};
        ubo.cameraPos = {camera.position, m_settings.ambientStrength};
        ubo.sunDirection = {computeSunDirection(), m_settings.shadowBias};
        ubo.sunColorIntensity = {m_settings.sunColor, m_settings.sunIntensity};
        ubo.skyZenithColor = {m_settings.skyZenithColor, m_settings.cloudCoverage};
        ubo.skyHorizonColor = {m_settings.skyHorizonColor, elapsedTimeSec};
        ubo.fogColorDensity = {m_settings.fogColor, m_settings.enableFog ? m_settings.fogDensity : 0.0f};
        ubo.fogHeightParams = {m_settings.fogBaseHeight, m_settings.fogHeightFalloff, m_settings.fogMieScatter, m_settings.enableGodRays ? m_settings.godRayWeight : 0.0f};

        // Collect all enabled point lights and upload the 16 closest to the camera (great for open worlds!)
        struct LightCandidate { float dist2; GpuPointLight gpu; };
        std::vector<LightCandidate> candidates;
        scene.forEachLight([&](Entity, const TransformComponent& tr, const LightComponent& light) {
            if (light.type == LightType::Point) {
                const Vec3 d = tr.position - camera.position;
                candidates.push_back({
                    dot(d, d),
                    GpuPointLight{
                        .positionRange = {tr.position, light.range},
                        .colorIntensity = {light.color, light.intensity},
                    },
                });
            }
        });
        std::ranges::sort(candidates, [](const LightCandidate& a, const LightCandidate& b) {
            return a.dist2 < b.dist2;
        });
        const std::uint32_t pointCount = static_cast<std::uint32_t>(std::min<std::size_t>(candidates.size(), kMaxPointLights));
        for (std::uint32_t i = 0; i < pointCount; ++i) {
            ubo.pointLights[i] = candidates[i].gpu;
        }
        ubo.params = {
            static_cast<float>(pointCount),
            m_settings.enableShadows ? 1.0f : 0.0f,
            m_settings.iblStrength,
            m_settings.exposure,
        };
        ubo.skyboxParams = {
            radians(m_settings.skyboxRotationDeg),
            m_settings.skyboxExposure,
            m_settings.enableSkyboxCubemap ? 1.0f : 0.0f,
            m_settings.giStrength,
        };
        ubo.giParams = {
            m_settings.enableSsgi ? m_settings.ssgiIntensity : 0.0f,
            m_settings.ssgiRadius,
            m_settings.skyVisibilityStrength,
            m_settings.multiBounceStrength,
        };
        ubo.shCoeffs = m_envMap.irradianceSH.coeffs;
        ubo.envStateParams = {
            m_settings.underwaterFactor,
            m_settings.waterSurfaceY,
            m_settings.interiorBlend,
            m_settings.interiorSunScale,
        };
        m_sceneUbos[frameIndex].write(ubo);
    }

    void uploadBonePalettes(std::uint32_t frameIndex, const Scene& scene) {
        m_entityBoneSlices.clear();
        std::uint32_t cursor = 0;
        scene.forEachAnimator([&](Entity ent, const AnimatorComponent& anim) {
            const std::uint32_t count = static_cast<std::uint32_t>(anim.bonePalette.size());
            if (count == 0 || cursor + count > kMaxBoneMatrices) return;
            m_boneBuffers[frameIndex].writeSpan<Mat4>(anim.bonePalette, static_cast<std::size_t>(cursor) * sizeof(Mat4));
            m_entityBoneSlices[ent.id] = {cursor, count};
            cursor += count;
        });
    }

    std::pair<std::uint32_t, std::uint32_t> boneSliceFor(Entity skeletonEntity) const noexcept {
        if (!skeletonEntity.valid()) return {0u, 0u};
        if (auto it = m_entityBoneSlices.find(skeletonEntity.id); it != m_entityBoneSlices.end()) {
            return it->second;
        }
        return {0u, 0u};
    }

    void recordShadowAtlasPass(
        const vk::raii::CommandBuffer& cmd,
        const FrameContext& frame,
        const Scene& scene,
        const std::array<Mat4, 3>& cascades
    ) const {
        vk::RenderingAttachmentInfo depthAttachment{
            .imageView = m_shadowAtlas.view(),
            .imageLayout = vk::ImageLayout::eDepthAttachmentOptimal,
            .loadOp = vk::AttachmentLoadOp::eClear,
            .storeOp = vk::AttachmentStoreOp::eStore,
            .clearValue = vk::ClearValue{vk::ClearDepthStencilValue{1.0f, 0}},
        };
        vk::RenderingInfo renderingInfo{
            .renderArea = vk::Rect2D{{0, 0}, {kShadowAtlasWidth, kShadowAtlasHeight}},
            .layerCount = 1,
            .colorAttachmentCount = 0,
            .pDepthAttachment = &depthAttachment,
        };
        cmd.beginRendering(renderingInfo);

        if (m_settings.enableShadows) {
            m_shadowPipeline.bind(cmd);
            m_shadowPipeline.bindDescriptorSet(cmd, *m_sceneSets[frame.frameIndex], 0);

            struct CascadeRect { float x, y, w, h; };
            static constexpr std::array<CascadeRect, 3> kRects{{
                {   0.0f,    0.0f, 2048.0f, 2048.0f}, // Cascade 0 (near)
                {2048.0f,    0.0f, 1024.0f, 1024.0f}, // Cascade 1 (mid)
                {2048.0f, 1024.0f, 1024.0f, 1024.0f}, // Cascade 2 (far)
            }};

            for (int c = 0; c < 3; ++c) {
                const auto& r = kRects[c];
                cmd.setViewport(0, vk::Viewport{r.x, r.y, r.w, r.h, 0.0f, 1.0f});
                cmd.setScissor(0, vk::Rect2D{
                    {static_cast<std::int32_t>(r.x), static_cast<std::int32_t>(r.y)},
                    {static_cast<std::uint32_t>(r.w), static_cast<std::uint32_t>(r.h)},
                });
                const Mat4& lightSpace = cascades[c];
                scene.forEachRenderable([&](Entity, const Mat4& worldMat, const MeshRendererComponent& mr) {
                    if (!mr.castShadow || mr.isWater) return;
                    const auto [boneOffset, boneCount] = boneSliceFor(mr.skeletonEntity);
                    const ShadowPush push{.lightMvp = lightSpace * worldMat, .boneOffset = boneOffset, .boneCount = boneCount};
                    m_shadowPipeline.pushConstants(cmd, vk::ShaderStageFlagBits::eVertex, push);
                    m_assets->mesh(mr.mesh).bindAndDraw(cmd);
                });
            }
        }
        cmd.endRendering();
    }

    void recordPbrPass(const vk::raii::CommandBuffer& cmd, const FrameContext& frame, const Scene& scene) const {
        vk::RenderingAttachmentInfo colorAttachment{
            .imageView = m_hdrColor.view(),
            .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
            .loadOp = vk::AttachmentLoadOp::eClear,
            .storeOp = vk::AttachmentStoreOp::eStore,
            .clearValue = vk::ClearValue{vk::ClearColorValue{std::array{
                m_settings.skyColor.x, m_settings.skyColor.y, m_settings.skyColor.z, 1.0f
            }}},
        };
        vk::RenderingAttachmentInfo depthAttachment{
            .imageView = m_swapchain->depthImageView(),
            .imageLayout = vk::ImageLayout::eDepthAttachmentOptimal,
            .loadOp = vk::AttachmentLoadOp::eClear,
            .storeOp = vk::AttachmentStoreOp::eStore, // KEEP depth for SSAO & Volumetric God-Rays!
            .clearValue = vk::ClearValue{vk::ClearDepthStencilValue{1.0f, 0}},
        };
        vk::RenderingInfo renderingInfo{
            .renderArea = vk::Rect2D{{0, 0}, frame.extent},
            .layerCount = 1,
            .colorAttachmentCount = 1,
            .pColorAttachments = &colorAttachment,
            .pDepthAttachment = &depthAttachment,
        };
        cmd.beginRendering(renderingInfo);
        cmd.setViewport(0, vk::Viewport{0.0f, 0.0f, static_cast<float>(frame.extent.width), static_cast<float>(frame.extent.height), 0.0f, 1.0f});
        cmd.setScissor(0, vk::Rect2D{{0, 0}, frame.extent});

        const Pipeline& activePipe = (m_settings.wireframe && m_supportsWireframe) ? m_pbrWireframePipeline : m_pbrPipeline;
        activePipe.bind(cmd);
        activePipe.bindDescriptorSet(cmd, *m_sceneSets[frame.frameIndex], 0);

        m_lastDrawnMeshes = 0;
        m_lastCulledMeshes = 0;
        scene.forEachRenderable([&](Entity, const Mat4& worldMat, const MeshRendererComponent& mr) {
            if (mr.isWater) return;
            const auto& mesh = m_assets->mesh(mr.mesh);
            const auto [boneOffset, boneCount] = boneSliceFor(mr.skeletonEntity);
            if (boneCount == 0 && !isWorldAabbVisible(mesh.bounds, worldMat)) {
                ++m_lastCulledMeshes;
                return;
            }
            const auto& mat = m_assets->material(mr.material);
            activePipe.bindDescriptorSet(cmd, *mat.descriptorSet, 1);
            const MeshPush push{.model = worldMat, .boneOffset = boneOffset, .boneCount = boneCount};
            activePipe.pushConstants(cmd, vk::ShaderStageFlagBits::eVertex, push);
            mesh.bindAndDraw(cmd);
            ++m_lastDrawnMeshes;
        });

        // Draw Physical Rayleigh/Mie Sky Dome / HDR Cubemap Skybox behind opaque geometry
        if (m_settings.enableSkyDome && !m_settings.wireframe) {
            m_skyPipeline.bind(cmd);
            m_skyPipeline.bindDescriptorSet(cmd, *m_sceneSets[frame.frameIndex], 0);
            cmd.draw(3, 1, 0, 0);
        }

        cmd.endRendering();
    }

    void recordWaterAndVfxPass(const vk::raii::CommandBuffer& cmd, const FrameContext& frame, const Scene& scene) const {
        vk::RenderingAttachmentInfo colorAttachment{
            .imageView = m_hdrColor.view(),
            .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
            .loadOp = vk::AttachmentLoadOp::eLoad,
            .storeOp = vk::AttachmentStoreOp::eStore,
        };
        vk::RenderingAttachmentInfo depthAttachment{
            .imageView = m_swapchain->depthImageView(),
            .imageLayout = vk::ImageLayout::eDepthReadOnlyOptimal,
            .loadOp = vk::AttachmentLoadOp::eLoad,
            .storeOp = vk::AttachmentStoreOp::eStore,
        };
        vk::RenderingInfo renderingInfo{
            .renderArea = vk::Rect2D{{0, 0}, frame.extent},
            .layerCount = 1,
            .colorAttachmentCount = 1,
            .pColorAttachments = &colorAttachment,
            .pDepthAttachment = &depthAttachment,
        };
        cmd.beginRendering(renderingInfo);
        cmd.setViewport(0, vk::Viewport{0.0f, 0.0f, static_cast<float>(frame.extent.width), static_cast<float>(frame.extent.height), 0.0f, 1.0f});
        cmd.setScissor(0, vk::Rect2D{{0, 0}, frame.extent});

        // Draw Realistic Gerstner Water Surfaces (reading Opaque Scene Copy & Read-Only Scene Depth!)
        if (!m_settings.wireframe) {
            bool boundWaterPipe = false;
            scene.forEachRenderable([&](Entity, const Mat4& worldMat, const MeshRendererComponent& mr) {
                if (!mr.isWater) return;
                if (!boundWaterPipe) {
                    m_waterPipeline.bind(cmd);
                    m_waterPipeline.bindDescriptorSet(cmd, *m_sceneSets[frame.frameIndex], 0);
                    m_waterPipeline.bindDescriptorSet(cmd, *m_waterEnvSet, 2);
                    boundWaterPipe = true;
                }
                const auto& mesh = m_assets->mesh(mr.mesh);
                const auto& mat = m_assets->material(mr.material);
                m_waterPipeline.bindDescriptorSet(cmd, *mat.descriptorSet, 1);
                const WaterPush push{.model = worldMat, .playerWake = m_settings.waterWake};
                m_waterPipeline.pushConstants(cmd, vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment, push);
                mesh.bindAndDraw(cmd);
                ++m_lastDrawnMeshes;
            });
        }

        // Draw Additive HDR Combat VFX (Weapon Ribbon Trails + Hit Sparks + Underwater Bubbles)
        if (m_lastVfxVertexCount > 0) {
            m_vfxPipeline.bind(cmd);
            m_vfxPipeline.bindDescriptorSet(cmd, *m_sceneSets[frame.frameIndex], 0);
            const vk::Buffer vfxBuf = m_vfxBuffers[frame.frameIndex].handle();
            const vk::DeviceSize zeroOffset = 0;
            cmd.bindVertexBuffers(0, vfxBuf, zeroOffset);
            cmd.draw(m_lastVfxVertexCount, 1, 0, 0);
        }

        cmd.endRendering();
    }

    void recordFullscreenPass(
        const vk::raii::CommandBuffer& cmd,
        const Image& dst,
        vk::AttachmentLoadOp loadOp = vk::AttachmentLoadOp::eDontCare
    ) const {
        vk::RenderingAttachmentInfo colorAttachment{
            .imageView = dst.view(),
            .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
            .loadOp = loadOp,
            .storeOp = vk::AttachmentStoreOp::eStore,
        };
        const vk::Extent2D ext = dst.extent2D();
        vk::RenderingInfo renderingInfo{
            .renderArea = vk::Rect2D{{0, 0}, ext},
            .layerCount = 1,
            .colorAttachmentCount = 1,
            .pColorAttachments = &colorAttachment,
        };
        cmd.beginRendering(renderingInfo);
        cmd.setViewport(0, vk::Viewport{0.0f, 0.0f, static_cast<float>(ext.width), static_cast<float>(ext.height), 0.0f, 1.0f});
        cmd.setScissor(0, vk::Rect2D{{0, 0}, ext});
    }

    void recordSsaoPass(const vk::raii::CommandBuffer& cmd, const FrameContext& frame) const {
        recordFullscreenPass(cmd, m_ssaoRaw);
        m_ssaoPipeline.bind(cmd);
        m_ssaoPipeline.bindDescriptorSet(cmd, *m_sceneSets[frame.frameIndex], 0);
        m_ssaoPipeline.bindDescriptorSet(cmd, *m_ssaoSet, 1);
        const SsaoPush push{
            .radius = m_settings.ssaoRadius,
            .bias = m_settings.ssaoBias,
            .intensity = m_settings.ssaoIntensity,
            .enabled = m_settings.enableSsao ? 1.0f : 0.0f,
        };
        m_ssaoPipeline.pushConstants(cmd, vk::ShaderStageFlagBits::eFragment, push);
        cmd.draw(3, 1, 0, 0);
        cmd.endRendering();
    }

    void recordSsaoBlurPass(const vk::raii::CommandBuffer& cmd) const {
        recordFullscreenPass(cmd, m_ssaoBlur);
        m_ssaoBlurPipeline.bind(cmd);
        m_ssaoBlurPipeline.bindDescriptorSet(cmd, *m_ssaoBlurSet, 0);
        cmd.draw(3, 1, 0, 0);
        cmd.endRendering();
    }

    void recordSsgiPass(const vk::raii::CommandBuffer& cmd, const FrameContext& frame) const {
        recordFullscreenPass(cmd, m_ssgiRaw);
        m_ssgiPipeline.bind(cmd);
        m_ssgiPipeline.bindDescriptorSet(cmd, *m_sceneSets[frame.frameIndex], 0);
        m_ssgiPipeline.bindDescriptorSet(cmd, *m_ssgiSet, 1);
        const SsgiPush push{
            .radius = m_settings.ssgiRadius,
            .intensity = m_settings.ssgiIntensity,
            .thickness = 1.25f,
            .enabled = m_settings.enableSsgi ? 1.0f : 0.0f,
        };
        m_ssgiPipeline.pushConstants(cmd, vk::ShaderStageFlagBits::eFragment, push);
        cmd.draw(3, 1, 0, 0);
        cmd.endRendering();
    }

    void recordSsgiBlurPass(const vk::raii::CommandBuffer& cmd) const {
        recordFullscreenPass(cmd, m_ssgiBlur);
        m_ssgiBlurPipeline.bind(cmd);
        m_ssgiBlurPipeline.bindDescriptorSet(cmd, *m_ssgiBlurSet, 0);
        cmd.draw(3, 1, 0, 0);
        cmd.endRendering();
    }

    void recordBloomDownPass(const vk::raii::CommandBuffer& cmd, std::uint32_t mipIdx) const {
        recordFullscreenPass(cmd, m_bloomMips[mipIdx]);
        const Image& src = (mipIdx == 0) ? m_hdrColor : m_bloomMips[mipIdx - 1];
        const vk::Extent2D sExt = src.extent2D();
        m_bloomDownPipeline.bind(cmd);
        m_bloomDownPipeline.bindDescriptorSet(cmd, *m_bloomDownSets[mipIdx], 0);
        const BloomDownPush push{
            .srcTexelSize = {1.0f / static_cast<float>(std::max(1u, sExt.width)), 1.0f / static_cast<float>(std::max(1u, sExt.height))},
            .threshold = m_settings.bloomThreshold,
            .knee = m_settings.bloomKnee,
            .isFirstMip = (mipIdx == 0) ? 1u : 0u,
            .enabled = m_settings.enableBloom ? 1u : 0u,
        };
        m_bloomDownPipeline.pushConstants(cmd, vk::ShaderStageFlagBits::eFragment, push);
        cmd.draw(3, 1, 0, 0);
        cmd.endRendering();
    }

    void recordBloomUpPass(const vk::raii::CommandBuffer& cmd, std::uint32_t dstIdx) const {
        recordFullscreenPass(cmd, m_bloomMips[dstIdx], vk::AttachmentLoadOp::eLoad);
        if (m_settings.enableBloom) {
            const vk::Extent2D sExt = m_bloomMips[dstIdx + 1].extent2D();
            m_bloomUpPipeline.bind(cmd);
            m_bloomUpPipeline.bindDescriptorSet(cmd, *m_bloomUpSets[dstIdx], 0);
            const BloomUpPush push{
                .srcTexelSize = {1.0f / static_cast<float>(std::max(1u, sExt.width)), 1.0f / static_cast<float>(std::max(1u, sExt.height))},
                .filterRadius = m_settings.bloomRadius,
            };
            m_bloomUpPipeline.pushConstants(cmd, vk::ShaderStageFlagBits::eFragment, push);
            cmd.draw(3, 1, 0, 0);
        }
        cmd.endRendering();
    }

    void recordToneMapPass(const vk::raii::CommandBuffer& cmd, const FrameContext& frame) const {
        recordFullscreenPass(cmd, m_ldrColor);
        m_toneMapPipeline.bind(cmd);
        m_toneMapPipeline.bindDescriptorSet(cmd, *m_sceneSets[frame.frameIndex], 0);
        m_toneMapPipeline.bindDescriptorSet(cmd, *m_postSet, 1);

        std::uint32_t flags = 0;
        if (m_settings.enableToneMapping) flags |= 1u;
        if (m_settings.enableVignette)    flags |= 2u;
        if (m_settings.enableBloom)       flags |= 4u;
        if (m_settings.enableSsao)        flags |= 8u;
        if (m_settings.enableGodRays)     flags |= 16u;
        if (m_settings.enableSsgi)        flags |= 32u;

        const ToneMapPush push{
            .exposure = m_settings.exposure,
            .bloomIntensity = m_settings.bloomIntensity,
            .ssaoIntensity = m_settings.ssaoIntensity,
            .ssgiIntensity = m_settings.ssgiIntensity,
            .contrast = m_settings.contrast,
            .saturation = m_settings.saturation,
            .colorTempShift = m_settings.colorTempShift,
            .vignetteStrength = m_settings.vignetteStrength,
            .filmGrain = m_settings.filmGrain,
            .chromaticAberration = m_settings.chromaticAberration + m_settings.dynamicChromaticBoost,
            .godRayWeight = m_settings.godRayWeight,
            .toneMapper = static_cast<std::uint32_t>(std::clamp(m_settings.toneMapper, 0, 2)),
            .flags = flags,
        };
        m_toneMapPipeline.pushConstants(cmd, vk::ShaderStageFlagBits::eFragment, push);
        cmd.draw(3, 1, 0, 0);
        cmd.endRendering();
    }

    void recordFxaaPass(const vk::raii::CommandBuffer& cmd, const FrameContext& frame) const {
        vk::RenderingAttachmentInfo colorAttachment{
            .imageView = m_swapchain->imageView(frame.imageIndex),
            .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
            .loadOp = vk::AttachmentLoadOp::eDontCare,
            .storeOp = vk::AttachmentStoreOp::eStore,
        };
        vk::RenderingInfo renderingInfo{
            .renderArea = vk::Rect2D{{0, 0}, frame.extent},
            .layerCount = 1,
            .colorAttachmentCount = 1,
            .pColorAttachments = &colorAttachment,
        };
        cmd.beginRendering(renderingInfo);
        cmd.setViewport(0, vk::Viewport{0.0f, 0.0f, static_cast<float>(frame.extent.width), static_cast<float>(frame.extent.height), 0.0f, 1.0f});
        cmd.setScissor(0, vk::Rect2D{{0, 0}, frame.extent});

        m_fxaaPipeline.bind(cmd);
        m_fxaaPipeline.bindDescriptorSet(cmd, *m_fxaaSet, 0);
        const FxaaPush push{
            .texelSize = {1.0f / static_cast<float>(std::max(1u, frame.extent.width)), 1.0f / static_cast<float>(std::max(1u, frame.extent.height))},
            .enabled = m_settings.enableFxaa ? 1u : 0u,
        };
        m_fxaaPipeline.pushConstants(cmd, vk::ShaderStageFlagBits::eFragment, push);
        cmd.draw(3, 1, 0, 0);
        cmd.endRendering();
    }

    const Context* m_ctx = nullptr;
    const Allocator* m_allocator = nullptr;
    const Swapchain* m_swapchain = nullptr;
    const AssetManager* m_assets = nullptr;

    Sampler m_shadowSampler;
    Sampler m_linearClampSampler;
    Sampler m_nearestClampSampler;
    Sampler m_cubemapSampler;
    EnvironmentMap m_envMap;
    int m_bakedSkyboxPreset = -1;
    Image m_shadowAtlas;
    Image m_hdrColor;
    Image m_sceneOpaqueCopy;
    Image m_ldrColor;
    Image m_ssaoRaw;
    Image m_ssaoBlur;
    Image m_ssgiRaw;
    Image m_ssgiBlur;
    std::array<Image, kBloomMipCount> m_bloomMips{};

    vk::raii::DescriptorSetLayout m_sceneLayout{nullptr};
    vk::raii::DescriptorSetLayout m_singleTexLayout{nullptr};
    vk::raii::DescriptorSetLayout m_ssaoBlurLayout{nullptr};
    vk::raii::DescriptorSetLayout m_postLayout{nullptr};
    DescriptorAllocator m_descriptorPool;

    std::vector<vk::raii::DescriptorSet> m_sceneSets;
    std::vector<Buffer> m_sceneUbos;
    std::vector<Buffer> m_boneBuffers;
    std::vector<Buffer> m_vfxBuffers;
    std::uint32_t m_lastVfxVertexCount = 0;
    std::unordered_map<std::uint32_t, std::pair<std::uint32_t, std::uint32_t>> m_entityBoneSlices;

    vk::raii::DescriptorSet m_ssaoSet{nullptr};
    vk::raii::DescriptorSet m_ssaoBlurSet{nullptr};
    vk::raii::DescriptorSet m_ssgiSet{nullptr};
    vk::raii::DescriptorSet m_ssgiBlurSet{nullptr};
    vk::raii::DescriptorSet m_waterEnvSet{nullptr};
    std::vector<vk::raii::DescriptorSet> m_bloomDownSets;
    std::vector<vk::raii::DescriptorSet> m_bloomUpSets;
    vk::raii::DescriptorSet m_postSet{nullptr};
    vk::raii::DescriptorSet m_fxaaSet{nullptr};

    Pipeline m_shadowPipeline;
    Pipeline m_pbrPipeline;
    Pipeline m_pbrWireframePipeline;
    Pipeline m_waterPipeline;
    Pipeline m_skyPipeline;
    Pipeline m_vfxPipeline;
    Pipeline m_ssaoPipeline;
    Pipeline m_ssaoBlurPipeline;
    Pipeline m_ssgiPipeline;
    Pipeline m_ssgiBlurPipeline;
    Pipeline m_bloomDownPipeline;
    Pipeline m_bloomUpPipeline;
    Pipeline m_toneMapPipeline;
    Pipeline m_fxaaPipeline;
    bool m_supportsWireframe = false;

    PbrRenderSettings m_settings{};
    RenderGraph m_renderGraph;
    std::array<Vec4, 6> m_frustumPlanes{};
    mutable std::uint32_t m_lastDrawnMeshes = 0;
    mutable std::uint32_t m_lastCulledMeshes = 0;
};

} // namespace vge
