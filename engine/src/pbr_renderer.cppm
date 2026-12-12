export module vge:pbr;

import std;
import vulkan;
import :math;
import :context;
import :allocator;
import :buffer;
import :image;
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

inline constexpr std::uint32_t kMaxPointLights = 8;
inline constexpr std::uint32_t kShadowMapSize = 2048;
inline constexpr std::uint32_t kMaxBoneMatrices = 4096;
inline constexpr std::uint32_t kMaxVfxVertices = 32768;

struct PbrRenderSettings {
    float exposure = 1.10f;
    float ambientStrength = 0.34f;
    float shadowBias = 0.0015f;
    float shadowRadius = 32.0f;
    Vec3 shadowFocus{0.0f, 0.0f, 0.0f};
    float sunAzimuthDeg = 42.0f;
    float sunElevationDeg = 52.0f;
    float sunIntensity = 3.2f;
    Vec3 sunColor{1.0f, 0.96f, 0.88f};
    Vec3 skyColor{0.34f, 0.56f, 0.86f};
    Vec3 fogColor{0.56f, 0.72f, 0.90f};
    float fogDensity = 0.0045f;
    bool enableShadows = true;
    bool enableFog = true;
    bool enableFrustumCulling = true;
    bool enableToneMapping = true;
    bool enableVignette = true;
    bool wireframe = false;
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
      , m_hdrSampler(Sampler::createClampLinear(allocator.context())) {
        m_supportsWireframe = m_ctx->physicalDevice().getFeatures().fillModeNonSolid == vk::True;

        createOffscreenTargets(swapchain.extent());
        createDescriptors();
        createPipelines(shaderDir);
    }

    PbrRenderer(const PbrRenderer&) = delete;
    PbrRenderer& operator=(const PbrRenderer&) = delete;

    void onResize(vk::Extent2D newExtent) {
        m_ctx->waitIdle();
        createHdrTarget(newExtent);
        updatePostProcessDescriptor();
    }

    PbrRenderSettings& settings() noexcept { return m_settings; }
    const PbrRenderSettings& settings() const noexcept { return m_settings; }
    const RenderGraph& renderGraph() const noexcept { return m_renderGraph; }
    bool supportsWireframe() const noexcept { return m_supportsWireframe; }
    std::uint32_t lastDrawnMeshes() const noexcept { return m_lastDrawnMeshes; }
    std::uint32_t lastCulledMeshes() const noexcept { return m_lastCulledMeshes; }

    void renderFrame(
        const FrameContext& frame,
        const Scene& scene,
        const CameraData& camera,
        const ImGuiLayer* imguiLayer = nullptr,
        std::span<const VfxVertex> vfxVertices = {}
    ) {
        const Mat4 lightSpace = computeSunLightSpaceMatrix();
        extractFrustumPlanes(camera.proj * camera.view);
        updateSceneUbo(frame.frameIndex, scene, camera, lightSpace);
        uploadBonePalettes(frame.frameIndex, scene);
        m_lastVfxVertexCount = static_cast<std::uint32_t>(std::min<std::size_t>(vfxVertices.size(), kMaxVfxVertices));
        if (m_lastVfxVertexCount > 0) {
            m_vfxBuffers[frame.frameIndex].writeSpan(vfxVertices.first(m_lastVfxVertexCount));
        }

        // Build declarative Render Graph for this frame
        m_renderGraph.clear();

        const auto shadowRes = m_renderGraph.importImage("ShadowMap (2048x2048 D32F)", m_shadowMap, RGUsage::Undefined);
        const auto hdrRes    = m_renderGraph.importImage("HDR Color (RGBA16F)", m_hdrColor, RGUsage::Undefined);
        const auto depthRes  = m_renderGraph.importImage(
            "Scene Depth (D32F)",
            m_swapchain->depthImage(),
            m_swapchain->depthImageView(),
            m_swapchain->depthFormat(),
            frame.extent,
            vk::ImageAspectFlagBits::eDepth,
            RGUsage::Undefined
        );
        const auto swapRes   = m_renderGraph.importImage(
            "Swapchain Color (BGRA8_SRGB)",
            m_swapchain->image(frame.imageIndex),
            m_swapchain->imageView(frame.imageIndex),
            m_swapchain->colorFormat(),
            frame.extent,
            vk::ImageAspectFlagBits::eColor,
            RGUsage::Undefined
        );

        // Pass 1: Directional Shadow Map Pass
        m_renderGraph.addPass(
            "1. ShadowMap Pass",
            [&](RGPassBuilder& b) {
                b.write(shadowRes, RGUsage::DepthAttachmentWrite);
            },
            [this, &frame, &scene, lightSpace](const vk::raii::CommandBuffer& cmd) {
                recordShadowPass(cmd, frame, scene, lightSpace);
            }
        );

        // Pass 2: HDR Cook-Torrance PBR Forward Pass
        m_renderGraph.addPass(
            "2. HDR PBR Forward Pass",
            [&](RGPassBuilder& b) {
                b.read(shadowRes, RGUsage::SampledFragment);
                b.write(hdrRes, RGUsage::ColorAttachmentWrite);
                b.write(depthRes, RGUsage::DepthAttachmentWrite);
            },
            [this, &frame, &scene](const vk::raii::CommandBuffer& cmd) {
                recordPbrPass(cmd, frame, scene);
            }
        );

        // Pass 3: Post-Processing (ACES Filmic Tone Mapping + Exposure + Vignette)
        m_renderGraph.addPass(
            "3. ACES ToneMap PostPass",
            [&](RGPassBuilder& b) {
                b.read(hdrRes, RGUsage::SampledFragment);
                b.write(swapRes, RGUsage::ColorAttachmentWrite);
            },
            [this, &frame](const vk::raii::CommandBuffer& cmd) {
                recordToneMapPass(cmd, frame);
            }
        );

        // Pass 4: Dear ImGui Editor Overlay Pass
        if (imguiLayer) {
            m_renderGraph.addPass(
                "4. ImGui Editor Overlay",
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
        Vec4 positionRange{};   // xyz = pos, w = range
        Vec4 colorIntensity{};  // rgb = color, w = intensity
    };

    struct alignas(16) GpuSceneUBO {
        Mat4 view;
        Mat4 proj;
        Mat4 lightSpaceMatrix;
        Vec4 cameraPos;         // xyz = camPos, w = ambientStrength
        Vec4 sunDirection;      // xyz = dir towards sun, w = shadowBias
        Vec4 sunColorIntensity; // rgb = color, w = intensity
        Vec4 params;            // x = pointLightCount, y = enableShadows
        Vec4 fogColorDensity;   // rgb = fogColor, w = fogDensity (0 = disabled)
        std::array<GpuPointLight, kMaxPointLights> pointLights{};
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

    struct ToneMapPush {
        float exposure = 1.0f;
        std::uint32_t enableToneMapping = 1;
        std::uint32_t enableVignette = 1;
        float pad = 0.0f;
    };

    void createHdrTarget(vk::Extent2D extent) {
        m_hdrColor = Image::createColorAttachment(
            *m_allocator,
            extent,
            vk::Format::eR16G16B16A16Sfloat,
            vk::ImageUsageFlagBits::eSampled
        );
    }

    void createOffscreenTargets(vk::Extent2D extent) {
        m_shadowMap = Image::createDepthAttachment(
            *m_allocator,
            vk::Extent2D{kShadowMapSize, kShadowMapSize},
            vk::Format::eD32Sfloat,
            true
        );
        createHdrTarget(extent);
    }

    void createDescriptors() {
        // Set 0: Global Scene UBO + Shadow Map Sampler + GPU Bone Palette SSBO
        m_sceneLayout = DescriptorSetLayoutBuilder{}
            .addBinding(0, vk::DescriptorType::eUniformBuffer, vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment)
            .addBinding(1, vk::DescriptorType::eCombinedImageSampler, vk::ShaderStageFlagBits::eFragment)
            .addBinding(2, vk::DescriptorType::eStorageBuffer, vk::ShaderStageFlagBits::eVertex)
            .build(*m_ctx);

        // Post-process Set 0: HDR Color texture
        m_postLayout = DescriptorSetLayoutBuilder{}
            .addBinding(0, vk::DescriptorType::eCombinedImageSampler, vk::ShaderStageFlagBits::eFragment)
            .build(*m_ctx);

        static constexpr std::array poolRatios{
            PoolSizeRatio{vk::DescriptorType::eUniformBuffer, 1.0f},
            PoolSizeRatio{vk::DescriptorType::eStorageBuffer, 1.0f},
            PoolSizeRatio{vk::DescriptorType::eCombinedImageSampler, 2.0f},
        };
        m_descriptorPool = DescriptorAllocator(*m_ctx, kMaxFramesInFlight + 4, poolRatios);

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
                .writeImage(1, m_shadowMap, m_shadowSampler, vk::ImageLayout::eShaderReadOnlyOptimal)
                .writeBuffer(2, m_boneBuffers[i], vk::DescriptorType::eStorageBuffer)
                .update(*m_ctx, *m_sceneSets[i]);
        }

        m_postSet = m_descriptorPool.allocate(*m_postLayout);
        updatePostProcessDescriptor();
    }

    void updatePostProcessDescriptor() {
        DescriptorWriter{}
            .writeImage(0, m_hdrColor, m_hdrSampler, vk::ImageLayout::eShaderReadOnlyOptimal)
            .update(*m_ctx, *m_postSet);
    }

    void createPipelines(const std::filesystem::path& shaderDir) {
        auto shadowVert = ShaderModule::fromFile(*m_ctx, shaderDir / "shadow.vert.spv");
        auto pbrVert    = ShaderModule::fromFile(*m_ctx, shaderDir / "pbr.vert.spv");
        auto pbrFrag    = ShaderModule::fromFile(*m_ctx, shaderDir / "pbr.frag.spv");
        auto toneVert   = ShaderModule::fromFile(*m_ctx, shaderDir / "tonemap.vert.spv");
        auto toneFrag   = ShaderModule::fromFile(*m_ctx, shaderDir / "tonemap.frag.spv");
        auto vfxVert    = ShaderModule::fromFile(*m_ctx, shaderDir / "vfx.vert.spv");
        auto vfxFrag    = ShaderModule::fromFile(*m_ctx, shaderDir / "vfx.frag.spv");

        // 1. Shadow Map Pipeline (depth-only + GPU skinning via Set 0 BonePalette)
        m_shadowPipeline = GraphicsPipelineBuilder{}
            .setVertexShaderOnly(shadowVert)
            .setVertexType<PBRVertex>()
            .setCullMode(vk::CullModeFlagBits::eFront, vk::FrontFace::eCounterClockwise)
            .setDepthTest(true, true)
            .setDepthBias(1.25f, 1.75f)
            .setDepthFormat(m_shadowMap.format())
            .setDescriptorSetLayouts({*m_sceneLayout})
            .addPushConstantRange(vk::ShaderStageFlagBits::eVertex, sizeof(ShadowPush))
            .build(*m_ctx);

        // 2. HDR PBR Pipeline (solid, double-sided for WoW hair cards / capes / thin armor)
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

        // 2b. Optional Wireframe PBR Pipeline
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

        // 2c. HDR Additive Combat VFX Pipeline (Weapon Ribbon Trails & Hit Spark Particles)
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

        // 3. Fullscreen ToneMap Post-Processing Pipeline (vertex-less fullscreen triangle)
        m_toneMapPipeline = GraphicsPipelineBuilder{}
            .setShaders(toneVert, toneFrag)
            .setCullMode(vk::CullModeFlagBits::eNone)
            .setDepthTest(false, false)
            .setColorFormat(m_swapchain->colorFormat())
            .setDescriptorSetLayouts({*m_postLayout})
            .addPushConstantRange(vk::ShaderStageFlagBits::eFragment, sizeof(ToneMapPush))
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

    Mat4 computeSunLightSpaceMatrix() const noexcept {
        const Vec3 sunDir = computeSunDirection();
        const float r = std::clamp(m_settings.shadowRadius, 6.0f, 300.0f);
        const Vec3 focus = m_settings.shadowFocus;
        const Vec3 lightPos = focus + sunDir * (r * 1.8f);
        const Mat4 lightView = Mat4::lookAt(lightPos, focus, {0.0f, 1.0f, 0.0f});
        const Mat4 lightProj = Mat4::orthoVulkan(-r, r, -r, r, 1.0f, r * 4.5f);
        return lightProj * lightView;
    }

    // Gribb-Hartmann 6-plane frustum extraction for Vulkan [0, 1] depth clip space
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
        m_frustumPlanes[0] = makePlane({r3.x + r0.x, r3.y + r0.y, r3.z + r0.z, r3.w + r0.w}); // Left
        m_frustumPlanes[1] = makePlane({r3.x - r0.x, r3.y - r0.y, r3.z - r0.z, r3.w - r0.w}); // Right
        m_frustumPlanes[2] = makePlane({r3.x + r1.x, r3.y + r1.y, r3.z + r1.z, r3.w + r1.w}); // Bottom
        m_frustumPlanes[3] = makePlane({r3.x - r1.x, r3.y - r1.y, r3.z - r1.z, r3.w - r1.w}); // Top
        m_frustumPlanes[4] = makePlane({r2.x,        r2.y,        r2.z,        r2.w});        // Near (z >= 0)
        m_frustumPlanes[5] = makePlane({r3.x - r2.x, r3.y - r2.y, r3.z - r2.z, r3.w - r2.w}); // Far  (z <= w)
    }

    bool isWorldAabbVisible(const AABB& localBounds, const Mat4& worldMat) const noexcept {
        if (!m_settings.enableFrustumCulling) return true;
        const Vec3 c = localBounds.center();
        const Vec3 e = localBounds.extents();

        // Transform AABB center and compute conservative world-space extents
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
        const Mat4& lightSpace
    ) {
        GpuSceneUBO ubo{};
        ubo.view = camera.view;
        ubo.proj = camera.proj;
        ubo.lightSpaceMatrix = lightSpace;
        ubo.cameraPos = {camera.position, m_settings.ambientStrength};
        ubo.sunDirection = {computeSunDirection(), m_settings.shadowBias};
        ubo.sunColorIntensity = {m_settings.sunColor, m_settings.sunIntensity};

        std::uint32_t pointCount = 0;
        scene.forEachLight([&](Entity, const TransformComponent& tr, const LightComponent& light) {
            if (light.type == LightType::Point && pointCount < kMaxPointLights) {
                ubo.pointLights[pointCount++] = GpuPointLight{
                    .positionRange = {tr.position, light.range},
                    .colorIntensity = {light.color, light.intensity},
                };
            }
        });
        ubo.params = {
            static_cast<float>(pointCount),
            m_settings.enableShadows ? 1.0f : 0.0f,
            0.0f,
            0.0f,
        };
        ubo.fogColorDensity = {
            m_settings.fogColor,
            m_settings.enableFog ? m_settings.fogDensity : 0.0f,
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

    void recordShadowPass(
        const vk::raii::CommandBuffer& cmd,
        const FrameContext& frame,
        const Scene& scene,
        const Mat4& lightSpace
    ) const {
        vk::RenderingAttachmentInfo depthAttachment{
            .imageView = m_shadowMap.view(),
            .imageLayout = vk::ImageLayout::eDepthAttachmentOptimal,
            .loadOp = vk::AttachmentLoadOp::eClear,
            .storeOp = vk::AttachmentStoreOp::eStore,
            .clearValue = vk::ClearValue{vk::ClearDepthStencilValue{1.0f, 0}},
        };
        vk::RenderingInfo renderingInfo{
            .renderArea = vk::Rect2D{{0, 0}, {kShadowMapSize, kShadowMapSize}},
            .layerCount = 1,
            .colorAttachmentCount = 0,
            .pDepthAttachment = &depthAttachment,
        };
        cmd.beginRendering(renderingInfo);

        cmd.setViewport(0, vk::Viewport{
            .x = 0.0f, .y = 0.0f,
            .width = static_cast<float>(kShadowMapSize),
            .height = static_cast<float>(kShadowMapSize),
            .minDepth = 0.0f, .maxDepth = 1.0f,
        });
        cmd.setScissor(0, vk::Rect2D{{0, 0}, {kShadowMapSize, kShadowMapSize}});

        if (m_settings.enableShadows) {
            m_shadowPipeline.bind(cmd);
            m_shadowPipeline.bindDescriptorSet(cmd, *m_sceneSets[frame.frameIndex], 0);
            scene.forEachRenderable([&](Entity, const Mat4& worldMat, const MeshRendererComponent& mr) {
                if (!mr.castShadow) return;
                const auto [boneOffset, boneCount] = boneSliceFor(mr.skeletonEntity);
                const ShadowPush push{
                    .lightMvp = lightSpace * worldMat,
                    .boneOffset = boneOffset,
                    .boneCount = boneCount,
                };
                m_shadowPipeline.pushConstants(cmd, vk::ShaderStageFlagBits::eVertex, push);
                m_assets->mesh(mr.mesh).bindAndDraw(cmd);
            });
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
            .storeOp = vk::AttachmentStoreOp::eDontCare,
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

        cmd.setViewport(0, vk::Viewport{
            .x = 0.0f, .y = 0.0f,
            .width = static_cast<float>(frame.extent.width),
            .height = static_cast<float>(frame.extent.height),
            .minDepth = 0.0f, .maxDepth = 1.0f,
        });
        cmd.setScissor(0, vk::Rect2D{{0, 0}, frame.extent});

        const Pipeline& activePipe = (m_settings.wireframe && m_supportsWireframe)
            ? m_pbrWireframePipeline
            : m_pbrPipeline;

        activePipe.bind(cmd);
        activePipe.bindDescriptorSet(cmd, *m_sceneSets[frame.frameIndex], 0);

        m_lastDrawnMeshes = 0;
        m_lastCulledMeshes = 0;
        scene.forEachRenderable([&](Entity, const Mat4& worldMat, const MeshRendererComponent& mr) {
            const auto& mesh = m_assets->mesh(mr.mesh);
            const auto [boneOffset, boneCount] = boneSliceFor(mr.skeletonEntity);

            // Cull off-screen static meshes using transformed world AABB
            if (boneCount == 0 && !isWorldAabbVisible(mesh.bounds, worldMat)) {
                ++m_lastCulledMeshes;
                return;
            }

            const auto& mat = m_assets->material(mr.material);
            activePipe.bindDescriptorSet(cmd, *mat.descriptorSet, 1);

            const MeshPush push{
                .model = worldMat,
                .boneOffset = boneOffset,
                .boneCount = boneCount,
            };
            activePipe.pushConstants(cmd, vk::ShaderStageFlagBits::eVertex, push);
            mesh.bindAndDraw(cmd);
            ++m_lastDrawnMeshes;
        });

        // Additive HDR Combat VFX (Weapon Ribbon Trails + Hit Sparks) rendered straight into HDR target!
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

    void recordToneMapPass(const vk::raii::CommandBuffer& cmd, const FrameContext& frame) const {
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

        cmd.setViewport(0, vk::Viewport{
            .x = 0.0f, .y = 0.0f,
            .width = static_cast<float>(frame.extent.width),
            .height = static_cast<float>(frame.extent.height),
            .minDepth = 0.0f, .maxDepth = 1.0f,
        });
        cmd.setScissor(0, vk::Rect2D{{0, 0}, frame.extent});

        m_toneMapPipeline.bind(cmd);
        m_toneMapPipeline.bindDescriptorSet(cmd, *m_postSet, 0);

        const ToneMapPush push{
            .exposure = m_settings.exposure,
            .enableToneMapping = m_settings.enableToneMapping ? 1u : 0u,
            .enableVignette = m_settings.enableVignette ? 1u : 0u,
        };
        m_toneMapPipeline.pushConstants(cmd, vk::ShaderStageFlagBits::eFragment, push);
        cmd.draw(3, 1, 0, 0);

        cmd.endRendering();
    }

    const Context* m_ctx = nullptr;
    const Allocator* m_allocator = nullptr;
    const Swapchain* m_swapchain = nullptr;
    const AssetManager* m_assets = nullptr;

    Sampler m_shadowSampler;
    Sampler m_hdrSampler;
    Image m_shadowMap;
    Image m_hdrColor;

    vk::raii::DescriptorSetLayout m_sceneLayout{nullptr};
    vk::raii::DescriptorSetLayout m_postLayout{nullptr};
    DescriptorAllocator m_descriptorPool;
    std::vector<vk::raii::DescriptorSet> m_sceneSets;
    std::vector<Buffer> m_sceneUbos;
    std::vector<Buffer> m_boneBuffers;
    std::vector<Buffer> m_vfxBuffers;
    std::uint32_t m_lastVfxVertexCount = 0;
    std::unordered_map<std::uint32_t, std::pair<std::uint32_t, std::uint32_t>> m_entityBoneSlices;
    vk::raii::DescriptorSet m_postSet{nullptr};

    Pipeline m_shadowPipeline;
    Pipeline m_pbrPipeline;
    Pipeline m_pbrWireframePipeline;
    Pipeline m_vfxPipeline;
    Pipeline m_toneMapPipeline;
    bool m_supportsWireframe = false;

    PbrRenderSettings m_settings{};
    RenderGraph m_renderGraph;
    std::array<Vec4, 6> m_frustumPlanes{};
    mutable std::uint32_t m_lastDrawnMeshes = 0;
    mutable std::uint32_t m_lastCulledMeshes = 0;
};

} // namespace vge
