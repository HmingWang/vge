import std;
import vulkan;
import vge;

namespace {

std::string toLowerCopy(std::string s) {
    std::ranges::transform(s, s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

enum class CameraMode : int {
    WowPlayCharacter = 0, // Third-person WoW character locomotion (WASD + Q/E strafe + Space jump + Mouse)
    FreeFlyWorld     = 1, // Free-flying world explorer (WASD + Q/E + Shift 4x boost, 3000m view distance)
    StudioOrbit      = 2, // Turntable orbit around active character
};

class WowWorldSandboxApp final : public vge::Application {
public:
    WowWorldSandboxApp(std::filesystem::path shaderDir, std::filesystem::path assetDir)
        : vge::Application(vge::AppConfig{
            .window = {
                .title = "VGE Engine - WoW World (Stormwind WMO/ADT/OBJ) + Playable Character + Vulkan 1.3",
                .width = 1520,
                .height = 920,
            },
            .context = {
                .appName = "VGE WoW World & Character Engine",
            },
            .swapchain = {
                .vsync = true,
                .enableDepth = true,
            },
            .managedFrameTransitions = false,
        })
        , m_shaderDir(std::move(shaderDir))
        , m_assetDir(std::move(assetDir)) {}

protected:
    void onInit() override {
        m_assets = std::make_unique<vge::AssetManager>(allocator());
        m_pbrRenderer = std::make_unique<vge::PbrRenderer>(allocator(), renderer().swapchain(), *m_assets, m_shaderDir);
        m_imgui = std::make_unique<vge::ImGuiLayer>(window(), context(), renderer().swapchain());

        // Drag & drop ANY supported world or character file directly from macOS Finder!
        window().setFileDropCallback([this](const std::vector<std::filesystem::path>& paths) {
            for (const auto& p : paths) {
                handleDroppedFile(p);
            }
        });

        // 1. Load playable miniature Stormwind Trade District Plaza!
        loadStormwindPlazaDemo();

        // 2. Load bundled WoW HeroKnight.m2 as playable character!
        const auto demoM2 = m_assetDir / "wow_demo" / "HeroKnight.m2";
        m_charPathInput = demoM2.string();
        m_skinPathInput = (m_assetDir / "wow_demo" / "HeroHordeAlt.blp").string();
        if (std::filesystem::exists(demoM2)) {
            loadCharacterFromPath(demoM2, 1.0f);
        }

        std::println("[VGE WoW World] Ready! WASD = Move, Q/E = Strafe, Space = Jump, F = Attack, Right-Drag = Turn, Wheel = Zoom, Tab = Switch Camera Mode");
    }

    void onUpdate(float dt) override {
        m_lastDt = dt;
        m_frameTimes[m_frameTimeIdx] = dt * 1000.0f;
        m_frameTimeIdx = (m_frameTimeIdx + 1) % m_frameTimes.size();

        const bool kbBlocked = m_imgui->wantCaptureKeyboard();
        if (!kbBlocked && window().isKeyDown(vge::Key::Escape)) {
            window().requestClose();
        }

        // Edge-triggered Tab switches camera/control mode
        const bool tabDown = !kbBlocked && window().isKeyDown(vge::Key::Tab);
        if (tabDown && !m_prevTabDown) {
            m_cameraMode = static_cast<CameraMode>((static_cast<int>(m_cameraMode) + 1) % 3);
            if (m_cameraMode == CameraMode::FreeFlyWorld) {
                m_flyPos = m_lastCameraEye;
                m_flyYawDeg = m_orbitYawDeg + 180.0f;
                m_flyPitchDeg = -m_orbitPitchDeg;
            }
        }
        m_prevTabDown = tabDown;

        // Edge-triggered G drops the player safely onto the ground beneath the current camera & switches to Play mode
        const bool gDown = !kbBlocked && window().isKeyDown(vge::Key::G);
        if (gDown && !m_prevGDown) {
            dropPlayerUnderCamera();
        }
        m_prevGDown = gDown;
        // Update Camera + Character Controller
        if (m_cameraMode == CameraMode::WowPlayCharacter) {
            updateWowPlayMode(dt);
        } else if (m_cameraMode == CameraMode::FreeFlyWorld) {
            updateFreeFlyMode(dt);
        } else {
            updateOrbitStudioMode(dt);
        }

        // Advance ECS systems + GPU skeletal animations
        m_scene.update(dt, m_assets.get());
    }

    void onRender(const vge::FrameContext& frame) override {
        m_imgui->beginFrame();
        drawEditorUI();

        const vge::CameraData cam = computeCameraData();
        m_lastCameraEye = cam.position;

        // Keep dynamic shadow frustum centered on player or fly-camera focus
        auto& s = m_pbrRenderer->settings();
        if (m_cameraMode == CameraMode::FreeFlyWorld) {
            const float yawR = vge::radians(m_flyYawDeg);
            const float pitchR = vge::radians(m_flyPitchDeg);
            const vge::Vec3 fwd{std::cos(pitchR) * std::sin(yawR), std::sin(pitchR), std::cos(pitchR) * std::cos(yawR)};
            s.shadowFocus = m_flyPos + fwd * std::min(s.shadowRadius * 0.6f, 45.0f);
        } else {
            s.shadowFocus = m_player.position + vge::Vec3{0.0f, 1.0f, 0.0f};
        }

        m_pbrRenderer->renderFrame(frame, m_scene, cam, m_imgui.get());
    }

    void onResize(vk::Extent2D newExtent) override {
        if (m_pbrRenderer) {
            m_pbrRenderer->onResize(newExtent);
        }
    }

    void onShutdown() override {
        m_imgui.reset();
        m_pbrRenderer.reset();
        m_assets.reset();
    }

private:
    // =========================================================================
    // World & Character Loading
    // =========================================================================
    void dropPlayerUnderCamera() {
        const vge::Vec3 eye = (m_cameraMode == CameraMode::FreeFlyWorld) ? m_flyPos : m_lastCameraEye;
        const float maxDrop = std::max(800.0f, (m_worldBounds.max.y - m_worldBounds.min.y) + 200.0f);
        // First try directly below the camera eye; if camera is underground or over a hole, search from top of world!
        auto hit = m_collision.sampleGroundHeight(eye.x, eye.z, eye.y + 2.0f, maxDrop);
        if (!hit.hit) {
            hit = m_collision.sampleGroundHeight(eye.x, eye.z, m_worldBounds.max.y + 50.0f, maxDrop);
        }
        if (hit.hit) {
            m_player.position = {eye.x, hit.y + 0.05f, eye.z};
            m_player.verticalVelocity = 0.0f;
            m_player.grounded = true;
            m_statusMsg = std::format("Dropped player onto ground at ({:.1f}, {:.2f}, {:.1f})",
                m_player.position.x, m_player.position.y, m_player.position.z);
        } else {
            m_player.position = m_collision.findSafeSpawnPoint({eye.x, eye.z});
            m_player.verticalVelocity = 0.0f;
            m_player.grounded = true;
            m_statusMsg = std::format("Moved player to nearest solid ground ({:.1f}, {:.2f}, {:.1f})",
                m_player.position.x, m_player.position.y, m_player.position.z);
        }
        syncPlayerEntityTransform();
        m_cameraMode = CameraMode::WowPlayCharacter;
    }

    void replaceWorldEntity(const vge::WorldSceneAsset& world, bool append = false) {
        if (!append) {
            for (const auto e : m_worldRoots) {
                if (m_scene.isValid(e)) m_scene.destroyEntity(e);
            }
            m_worldRoots.clear();
            if (m_scene.isValid(m_customGroundEntity)) {
                m_scene.destroyEntity(m_customGroundEntity);
                m_customGroundEntity = vge::kNullEntity;
            }
            m_worldBounds = world.bounds;
            m_worldName = world.name;
            m_worldAppliedOffset = world.appliedOffset;
            m_hasWorldOffset = true;
            m_customGroundY = world.bounds.min.y;
        } else {
            m_worldBounds.expand(world.bounds.min);
            m_worldBounds.expand(world.bounds.max);
            m_worldName += " + " + world.name;
        }

        m_worldRoots.push_back(m_scene.spawnWorld(world));

        if (!append) {
            // Spawn player safely on walkable surface
            m_player.position = world.suggestedSpawn;
            m_player.verticalVelocity = 0.0f;
            m_player.grounded = true;
            m_player.yawDeg = 180.0f;
            m_orbitYawDeg = 0.0f;
            m_orbitPitchDeg = 18.0f;
            syncPlayerEntityTransform();

            const float span = std::max(
                m_worldBounds.max.x - m_worldBounds.min.x,
                m_worldBounds.max.z - m_worldBounds.min.z
            );
            m_pbrRenderer->settings().shadowRadius = std::clamp(span * 0.45f, 22.0f, 150.0f);
        }
    }

    void addOrUpdateGroundPlane(float yHeight) {
        m_customGroundY = yHeight;
        if (m_scene.isValid(m_customGroundEntity)) {
            m_scene.destroyEntity(m_customGroundEntity);
            m_customGroundEntity = vge::kNullEntity;
        }

        const vge::Vec3 c = m_worldBounds.center();
        const float spanX = std::max(80.0f, (m_worldBounds.max.x - m_worldBounds.min.x) * 1.6f);
        const float spanZ = std::max(80.0f, (m_worldBounds.max.z - m_worldBounds.min.z) * 1.6f);
        const float size = std::max(spanX, spanZ);
        const float h = size * 0.5f;

        const auto tex = m_assets->createCheckerTexture(256, 32, {162, 160, 150}, {126, 124, 114});
        const auto nrm = m_assets->createBevelNormalTexture(256, 64);
        const auto mat = m_assets->createMaterial(
            "Auto_GroundPlane",
            {.baseColorFactor = {0.86f, 0.88f, 0.82f, 1.0f}, .metallicFactor = 0.02f, .roughnessFactor = 0.82f, .normalScale = 0.7f},
            tex, nrm
        );
        const auto mesh = m_assets->createPlaneMesh("AutoGround", size, size * 0.15f);

        m_customGroundEntity = m_scene.createEntity("Auto_GroundPlane");
        m_scene.transform(m_customGroundEntity).position = {c.x, yHeight, c.z};
        m_scene.addMeshRenderer(m_customGroundEntity, {.mesh = mesh, .material = mat, .castShadow = false});

        // Register walkable ground triangles directly into CollisionWorld!
        m_collision.addTriangle({c.x - h, yHeight, c.z + h}, {c.x + h, yHeight, c.z + h}, {c.x + h, yHeight, c.z - h});
        m_collision.addTriangle({c.x - h, yHeight, c.z + h}, {c.x + h, yHeight, c.z - h}, {c.x - h, yHeight, c.z - h});
        (void)m_collision.findSafeSpawnPoint({c.x, c.z});

        if (m_player.position.y < yHeight) {
            m_player.position.y = yHeight;
            m_player.verticalVelocity = 0.0f;
            m_player.grounded = true;
            syncPlayerEntityTransform();
        }
        m_statusMsg = std::format("Added {:.0f}m x {:.0f}m walkable ground at Y = {:.2f}", size, size, yHeight);
    }

    void loadStormwindPlazaDemo() {
        m_collision.clear();
        const auto world = vge::buildStormwindPlazaDemo(*m_assets, m_collision);
        replaceWorldEntity(world);
        m_pbrRenderer->settings().skyColor = {0.34f, 0.56f, 0.86f};
        m_pbrRenderer->settings().fogColor = {0.56f, 0.72f, 0.90f};
        m_pbrRenderer->settings().fogDensity = 0.0045f;
        m_pbrRenderer->settings().enableFog = true;
        m_statusMsg = std::format("Loaded '{}' ({} walkable tris)", world.name, m_collision.triangleCount());
    }

    void loadStudioFloor() {
        m_collision.clear();
        const auto planeMesh = m_assets->createPlaneMesh("StudioFloor", 24.0f, 12.0f);
        const auto checkerTex = m_assets->createCheckerTexture(512, 64, {205, 212, 224}, {52, 64, 82});
        const auto bevelNrm = m_assets->createBevelNormalTexture(256, 64);
        const auto floorMat = m_assets->createMaterial("Studio_Floor", {.baseColorFactor = {0.85f, 0.88f, 0.92f, 1.0f}, .roughnessFactor = 0.45f}, checkerTex, bevelNrm);

        m_collision.addTriangle({-12, 0, 12}, {12, 0, 12}, {12, 0, -12});
        m_collision.addTriangle({-12, 0, 12}, {12, 0, -12}, {-12, 0, -12});
        (void)m_collision.findSafeSpawnPoint({0.0f, 0.0f});

        vge::WorldSceneAsset studio;
        studio.name = "Studio Floor";
        studio.bounds = {{-12, 0, -12}, {12, 4, 12}};
        studio.suggestedSpawn = {0.0f, 0.0f, 0.0f};
        studio.chunks.push_back({"Studio_Plane", planeMesh, floorMat, false});
        studio.lights.push_back({"Studio_KeyBlue", {-3.0f, 2.4f, 2.5f}, {0.35f, 0.72f, 1.0f}, 10.0f, 12.0f});
        studio.lights.push_back({"Studio_RimAmber", {3.2f, 2.2f, -2.0f}, {1.0f, 0.58f, 0.25f}, 11.0f, 12.0f});

        replaceWorldEntity(studio);
        m_pbrRenderer->settings().skyColor = {0.04f, 0.06f, 0.10f};
        m_pbrRenderer->settings().enableFog = false;
        m_statusMsg = "Switched to Studio Floor";
    }

    void loadWorldFromPath(const std::filesystem::path& path) {
        try {
            const std::string ext = toLowerCopy(path.extension().string());
            const bool append = m_appendWorldMode && !m_worldRoots.empty();
            if (!append) {
                m_collision.clear();
            }

            if (ext == ".obj") {
                const std::optional<vge::Vec3> sharedOff = (append && m_hasWorldOffset)
                    ? std::optional<vge::Vec3>(m_worldAppliedOffset)
                    : std::nullopt;
                const auto world = vge::loadObjWorld(*m_assets, m_collision, path, true, sharedOff);
                replaceWorldEntity(world, append);
                m_statusMsg = std::format("{} OBJ '{}' ({} batches, {} col tris)",
                    append ? "Appended" : "Loaded",
                    world.name, world.chunks.size(), m_collision.triangleCount());
            } else if (ext == ".wmo") {
                const auto world = vge::loadWowWmo(*m_assets, m_collision, path);
                replaceWorldEntity(world, append);
                m_statusMsg = std::format("{} WoW WMO '{}' ({} batches, {} col tris)",
                    append ? "Appended" : "Loaded",
                    world.name, world.chunks.size(), m_collision.triangleCount());
            } else if (ext == ".adt") {
                const auto world = vge::loadWowAdt(*m_assets, m_collision, path);
                replaceWorldEntity(world, append);
                m_statusMsg = std::format("{} WoW ADT '{}' ({} col tris)",
                    append ? "Appended" : "Loaded",
                    world.name, m_collision.triangleCount());
            } else if (ext == ".gltf" || ext == ".glb") {
                const auto gltf = m_assets->loadGltf(path, &m_collision);
                if (!append) {
                    for (const auto e : m_worldRoots) {
                        if (m_scene.isValid(e)) m_scene.destroyEntity(e);
                    }
                    m_worldRoots.clear();
                    m_worldName = gltf.name;
                } else {
                    m_worldName += " + " + gltf.name;
                }
                m_worldRoots.push_back(m_scene.spawnGltf(gltf, {0.0f, 0.0f, 0.0f}, 1.0f));
                m_worldBounds = m_collision.bounds();
                const vge::Vec3 c = m_worldBounds.center();
                if (!append) {
                    m_player.position = m_collision.findSafeSpawnPoint({c.x, c.z});
                    m_player.verticalVelocity = 0.0f;
                    m_player.grounded = true;
                    syncPlayerEntityTransform();
                }
                m_statusMsg = std::format("{} glTF World '{}' ({} col tris)",
                    append ? "Appended" : "Loaded",
                    gltf.name, m_collision.triangleCount());
            } else {
                m_statusMsg = std::format("Unsupported world file: {}", ext);
            }
        } catch (const std::exception& e) {
            m_statusMsg = std::format("World load error: {}", e.what());
            std::println(std::cerr, "[VGE World] {}", m_statusMsg);
        }
    }

    void loadCharacterFromPath(const std::filesystem::path& path, float scale = 1.0f) {
        try {
            const std::string ext = toLowerCopy(path.extension().string());
            if (ext == ".m2") {
                const auto wow = vge::loadWowM2(*m_assets, path);
                if (m_scene.isValid(m_activeCharRoot)) {
                    m_scene.destroyEntity(m_activeCharRoot);
                }
                m_activeCharRoot = m_scene.spawnWowCharacter(wow, m_player.position, scale);
                m_player.modelYawOffsetDeg = 0.0f;
                syncPlayerEntityTransform();
                m_statusMsg = std::format("Loaded WoW M2 '{}' ({} geosets, {} anims)",
                    wow.name, wow.submeshes.size(),
                    wow.skeleton != vge::kInvalidSkeletonId ? m_assets->skeleton(wow.skeleton).clipCount() : 0);
            } else if (ext == ".gltf" || ext == ".glb") {
                const auto gltf = m_assets->loadGltf(path);
                if (gltf.skeleton == vge::kInvalidSkeletonId) {
                    // Static glTF with no skeleton -> treat as a walkable world/prop!
                    loadWorldFromPath(path);
                    return;
                }
                if (m_scene.isValid(m_activeCharRoot)) {
                    m_scene.destroyEntity(m_activeCharRoot);
                }
                m_activeCharRoot = m_scene.spawnGltf(gltf, m_player.position, scale);
                // wow.export glTF characters typically face +X, so +90 deg aligns forward to +Z
                m_player.modelYawOffsetDeg = 90.0f;
                syncPlayerEntityTransform();
                m_statusMsg = std::format("Loaded Playable Character '{}' ({} parts, {} anims)",
                    gltf.name, gltf.nodes.size(),
                    m_assets->skeleton(gltf.skeleton).clipCount());
            } else {
                m_statusMsg = std::format("Unsupported character format: {}", ext);
            }
        } catch (const std::exception& e) {
            m_statusMsg = std::format("Character load error: {}", e.what());
            std::println(std::cerr, "[VGE Character] {}", m_statusMsg);
        }
    }

    void applySkinTextureFromPath(const std::filesystem::path& texPath) {
        try {
            const auto texId = m_assets->loadTexture(texPath, true);
            if (!m_scene.isValid(m_activeCharRoot)) {
                m_statusMsg = "No active character to apply skin texture to.";
                return;
            }
            const auto geosets = m_scene.wowGeosetsOf(m_activeCharRoot);
            std::unordered_set<vge::MaterialId> updated;
            for (const auto g : geosets) {
                const auto* geo = m_scene.tryGetWowGeoset(g);
                const auto* mr  = m_scene.tryGetMeshRenderer(g);
                if (geo && mr && (geo->textureType == 1 || geo->geosetId == 0)) {
                    if (updated.insert(mr->material).second) {
                        m_assets->replaceMaterialAlbedo(mr->material, texId);
                    }
                }
            }
            if (updated.empty() && !geosets.empty()) {
                if (const auto* mr = m_scene.tryGetMeshRenderer(geosets.front())) {
                    m_assets->replaceMaterialAlbedo(mr->material, texId);
                }
            }
            m_statusMsg = std::format("Applied skin '{}' to character!", texPath.filename().string());
        } catch (const std::exception& e) {
            m_statusMsg = std::format("Skin error: {}", e.what());
        }
    }

    void handleDroppedFile(const std::filesystem::path& path) {
        const std::string ext = toLowerCopy(path.extension().string());
        if (ext == ".obj" || ext == ".wmo" || ext == ".adt") {
            m_worldPathInput = path.string();
            loadWorldFromPath(path);
        } else if (ext == ".m2" || ext == ".gltf" || ext == ".glb") {
            m_charPathInput = path.string();
            loadCharacterFromPath(path, 1.0f);
        } else if (ext == ".blp" || ext == ".png" || ext == ".jpg" || ext == ".jpeg") {
            m_skinPathInput = path.string();
            applySkinTextureFromPath(path);
        } else {
            m_statusMsg = std::format("Unsupported dropped file: {}", path.filename().string());
        }
    }

    // =========================================================================
    // Camera & WoW Character Controller Logic
    // =========================================================================
    void syncPlayerEntityTransform() {
        if (!m_scene.isValid(m_activeCharRoot)) return;
        auto& tr = m_scene.transform(m_activeCharRoot);
        tr.position = m_player.position;
        tr.rotationDeg = {0.0f, m_player.yawDeg + m_player.modelYawOffsetDeg, 0.0f};
    }

    void updateWowPlayMode(float dt) {
        const bool mouseBlocked = m_imgui->wantCaptureMouse();
        const bool kbBlocked = m_imgui->wantCaptureKeyboard();

        // Mouse wheel zooms camera smoothly like WoW
        const double scroll = window().consumeScrollDeltaY();
        if (!mouseBlocked && std::abs(scroll) > 1e-4) {
            m_thirdPersonDist = std::clamp(m_thirdPersonDist - static_cast<float>(scroll) * 0.75f, 2.0f, 32.0f);
        }

        const auto [mx, my] = window().cursorPosition();
        const bool leftDown  = !mouseBlocked && window().isMouseButtonDown(vge::MouseButton::Left);
        const bool rightDown = !mouseBlocked && window().isMouseButtonDown(vge::MouseButton::Right);

        if (leftDown || rightDown) {
            if (m_mouseDragging) {
                const float dx = static_cast<float>(mx - m_lastMouseX);
                const float dy = static_cast<float>(my - m_lastMouseY);
                m_orbitYawDeg   -= dx * 0.30f;
                m_orbitPitchDeg  = std::clamp(m_orbitPitchDeg + dy * 0.24f, -20.0f, 75.0f);
            }
            m_mouseDragging = true;
        } else {
            m_mouseDragging = false;
        }
        m_lastMouseX = mx;
        m_lastMouseY = my;

        const bool spaceDown = !kbBlocked && window().isKeyDown(vge::Key::Space);
        const bool fDown     = !kbBlocked && window().isKeyDown(vge::Key::F);

        vge::CharacterControllerInput input{};
        if (!kbBlocked) {
            input.forward       = window().isKeyDown(vge::Key::W) || window().isKeyDown(vge::Key::Up);
            input.backward      = window().isKeyDown(vge::Key::S) || window().isKeyDown(vge::Key::Down);
            input.turnLeft      = window().isKeyDown(vge::Key::A) || window().isKeyDown(vge::Key::Left);
            input.turnRight     = window().isKeyDown(vge::Key::D) || window().isKeyDown(vge::Key::Right);
            input.strafeLeft    = window().isKeyDown(vge::Key::Q);
            input.strafeRight   = window().isKeyDown(vge::Key::E);
            input.jumpPressed   = spaceDown && !m_prevSpaceDown;
            input.attackPressed = fDown && !m_prevFDown;
            input.walkMode      = window().isKeyDown(vge::Key::LeftShift);
            input.rightMouseHeld = rightDown;
            // Camera sits behind player at (orbitYawDeg), so camera looks along (orbitYawDeg + 180)
            input.cameraYawDeg  = m_orbitYawDeg + 180.0f;
        }
        m_prevSpaceDown = spaceDown;
        m_prevFDown = fDown;

        // If moving with A/D (without mouse drag), gently align behind-camera to follow character facing
        const float prevPlayerYaw = m_player.yawDeg;
        m_player.update(dt, input, m_collision);
        if (!leftDown && !rightDown) {
            const float deltaYaw = m_player.yawDeg - prevPlayerYaw;
            m_orbitYawDeg += deltaYaw;
        }

        syncPlayerEntityTransform();

        // Automatically drive character skeletal animations with smooth cross-fade!
        if (m_autoLocomotionAnim && m_scene.isValid(m_activeCharRoot)) {
            if (auto* anim = m_scene.tryGetAnimator(m_activeCharRoot)) {
                if (anim->skeleton != vge::kInvalidSkeletonId) {
                    const auto& skel = m_assets->skeleton(anim->skeleton);
                    if (const auto clip = vge::CharacterController::findClipForState(skel, m_player.state)) {
                        anim->playClip(*clip, m_crossFadeSec);
                    }
                }
            }
        }
    }

    void updateFreeFlyMode(float dt) {
        const bool mouseBlocked = m_imgui->wantCaptureMouse();
        const bool kbBlocked = m_imgui->wantCaptureKeyboard();

        const double scroll = window().consumeScrollDeltaY();
        if (!mouseBlocked && std::abs(scroll) > 1e-4) {
            m_flySpeed = std::clamp(m_flySpeed * (scroll > 0 ? 1.18f : 0.85f), 2.0f, 300.0f);
        }

        const auto [mx, my] = window().cursorPosition();
        if (!mouseBlocked && (window().isMouseButtonDown(vge::MouseButton::Right) || window().isMouseButtonDown(vge::MouseButton::Left))) {
            if (m_mouseDragging) {
                m_flyYawDeg   -= static_cast<float>(mx - m_lastMouseX) * 0.25f;
                m_flyPitchDeg  = std::clamp(m_flyPitchDeg - static_cast<float>(my - m_lastMouseY) * 0.22f, -88.0f, 88.0f);
            }
            m_mouseDragging = true;
        } else {
            m_mouseDragging = false;
        }
        m_lastMouseX = mx;
        m_lastMouseY = my;

        if (kbBlocked) return;

        const float yawR = vge::radians(m_flyYawDeg);
        const float pitchR = vge::radians(m_flyPitchDeg);
        const vge::Vec3 fwd{std::cos(pitchR) * std::sin(yawR), std::sin(pitchR), std::cos(pitchR) * std::cos(yawR)};
        const vge::Vec3 right = vge::normalize(vge::cross(fwd, {0.0f, 1.0f, 0.0f}));

        float speed = m_flySpeed * (window().isKeyDown(vge::Key::LeftShift) ? 4.0f : 1.0f);
        if (window().isKeyDown(vge::Key::W) || window().isKeyDown(vge::Key::Up))    m_flyPos += fwd * (speed * dt);
        if (window().isKeyDown(vge::Key::S) || window().isKeyDown(vge::Key::Down))  m_flyPos -= fwd * (speed * dt);
        if (window().isKeyDown(vge::Key::D) || window().isKeyDown(vge::Key::Right)) m_flyPos += right * (speed * dt);
        if (window().isKeyDown(vge::Key::A) || window().isKeyDown(vge::Key::Left))  m_flyPos -= right * (speed * dt);
        if (window().isKeyDown(vge::Key::E) || window().isKeyDown(vge::Key::Space)) m_flyPos.y += speed * dt;
        if (window().isKeyDown(vge::Key::Q))                                        m_flyPos.y -= speed * dt;
    }

    void updateOrbitStudioMode(float dt) {
        const bool mouseBlocked = m_imgui->wantCaptureMouse();
        const bool kbBlocked = m_imgui->wantCaptureKeyboard();

        const double scroll = window().consumeScrollDeltaY();
        if (!mouseBlocked && std::abs(scroll) > 1e-4) {
            m_thirdPersonDist = std::clamp(m_thirdPersonDist - static_cast<float>(scroll) * 0.5f, 1.8f, 35.0f);
        }

        const auto [mx, my] = window().cursorPosition();
        if (!mouseBlocked && (window().isMouseButtonDown(vge::MouseButton::Right) || window().isMouseButtonDown(vge::MouseButton::Left))) {
            if (m_mouseDragging) {
                m_orbitYawDeg  -= static_cast<float>(mx - m_lastMouseX) * 0.32f;
                m_orbitPitchDeg = std::clamp(m_orbitPitchDeg + static_cast<float>(my - m_lastMouseY) * 0.24f, -60.0f, 80.0f);
            }
            m_mouseDragging = true;
        } else {
            m_mouseDragging = false;
        }
        m_lastMouseX = mx;
        m_lastMouseY = my;

        if (!kbBlocked) {
            if (window().isKeyDown(vge::Key::A)) m_orbitYawDeg -= 65.0f * dt;
            if (window().isKeyDown(vge::Key::D)) m_orbitYawDeg += 65.0f * dt;
            if (window().isKeyDown(vge::Key::W)) m_thirdPersonDist = std::max(1.8f, m_thirdPersonDist - 4.0f * dt);
            if (window().isKeyDown(vge::Key::S)) m_thirdPersonDist = std::min(35.0f, m_thirdPersonDist + 4.0f * dt);
        }
    }

    vge::CameraData computeCameraData() const {
        const float aspect = renderer().swapchain().aspectRatio();
        const vge::Mat4 proj = vge::Mat4::perspectiveVulkan(vge::radians(50.0f), aspect, 0.15f, 3000.0f);

        if (m_cameraMode == CameraMode::FreeFlyWorld) {
            const float yawR = vge::radians(m_flyYawDeg);
            const float pitchR = vge::radians(m_flyPitchDeg);
            const vge::Vec3 fwd{std::cos(pitchR) * std::sin(yawR), std::sin(pitchR), std::cos(pitchR) * std::cos(yawR)};
            return vge::CameraData{
                .position = m_flyPos,
                .view = vge::Mat4::lookAt(m_flyPos, m_flyPos + fwd, {0.0f, 1.0f, 0.0f}),
                .proj = proj,
            };
        }

        const vge::Vec3 target = m_player.position + vge::Vec3{0.0f, 1.45f, 0.0f};
        const float yawR = vge::radians(m_orbitYawDeg);
        const float pitchR = vge::radians(m_orbitPitchDeg);
        const vge::Vec3 eye{
            target.x + m_thirdPersonDist * std::cos(pitchR) * std::sin(yawR),
            target.y + m_thirdPersonDist * std::sin(pitchR),
            target.z + m_thirdPersonDist * std::cos(pitchR) * std::cos(yawR),
        };
        return vge::CameraData{
            .position = eye,
            .view = vge::Mat4::lookAt(eye, target, {0.0f, 1.0f, 0.0f}),
            .proj = proj,
        };
    }

    // =========================================================================
    // ImGui World & WoW Character Studio UI
    // =========================================================================
    void drawEditorUI() {
        namespace ui = vge::ui;

        // ---- Left Panel: World, Character Controller & Geosets ----
        ui::setNextWindowPos(14.0f, 14.0f);
        ui::setNextWindowSize(365.0f, 890.0f);
        if (ui::beginWindow("VGE WoW World & Character Studio")) {
            static const std::vector<std::string> kModes{
                "WoW 3rd-Person Play (WASD + Space Jump)",
                "Free-Fly Explorer (3000m View)",
                "Studio Orbit Turntable",
            };
            int modeIdx = static_cast<int>(m_cameraMode);
            if (ui::combo("Mode [Tab]", &modeIdx, kModes)) {
                m_cameraMode = static_cast<CameraMode>(modeIdx);
                if (m_cameraMode == CameraMode::FreeFlyWorld) {
                    m_flyPos = m_lastCameraEye;
                    m_flyYawDeg = m_orbitYawDeg + 180.0f;
                    m_flyPitchDeg = -m_orbitPitchDeg;
                }
            }

            // Update Camera + Character Controller
        if (m_cameraMode == CameraMode::WowPlayCharacter) {
                ui::textMuted("WASD: Move | Q/E: Strafe | Space: Jump | F: Attack");
                ui::textMuted("Right-Drag: Turn & Steer | Left-Drag: Orbit | Wheel: Zoom");
            } else if (m_cameraMode == CameraMode::FreeFlyWorld) {
                ui::textMuted("WASD + Q/E: Fly | Shift: 4x Boost | Drag: Look | Wheel: Speed");
                ui::sliderFloat("Fly Speed (m/s)", &m_flySpeed, 2.0f, 200.0f);
            }
            ui::textMuted("Drag & drop .obj/.wmo/.adt/.gltf/.m2/.blp onto window!");

            if (!m_statusMsg.empty()) {
                ui::separator();
                ui::text(m_statusMsg);
            }

            // 1. World / Terrain / Stormwind Loader
            if (ui::collapsingHeader("1. WoW World & Terrain (.obj / .wmo / .adt / .gltf)")) {
                ui::textMuted(std::format("Active World: {} ({} col tris)", m_worldName, m_collision.triangleCount()));
                ui::inputText("World Path", m_worldPathInput);
                if (ui::button("Load World")) {
                    loadWorldFromPath(m_worldPathInput);
                }
                ui::sameLine();
                if (ui::button("Stormwind Demo")) {
                    loadStormwindPlazaDemo();
                }
                ui::sameLine();
                if (ui::button("Studio Floor")) {
                    loadStudioFloor();
                }
                ui::checkbox("Append to Current World (Terrain + WMO)", &m_appendWorldMode);
                if (ui::button("Add Walkable Ground Plane")) {
                    addOrUpdateGroundPlane(m_customGroundY);
                }
                ui::sliderFloat("Ground Y", &m_customGroundY, m_worldBounds.min.y - 20.0f, m_worldBounds.max.y + 10.0f);
                if (ui::button("Drop Player Under Cam [G]")) {
                    dropPlayerUnderCamera();
                }
                ui::sameLine();
                if (ui::button("Safe Spawn")) {
                    const vge::Vec3 c = m_worldBounds.center();
                    m_player.position = m_collision.findSafeSpawnPoint({c.x, c.z});
                    m_player.verticalVelocity = 0.0f;
                    m_player.grounded = true;
                    syncPlayerEntityTransform();
                }
                if (ui::button("Focus Fly Cam Over World")) {
                    const vge::Vec3 c = m_worldBounds.center();
                    const float h = std::max(25.0f, (m_worldBounds.max.y - m_worldBounds.min.y) * 0.9f);
                    m_flyPos = {c.x, m_worldBounds.min.y + h, c.z + 35.0f};
                    m_flyYawDeg = 180.0f;
                    m_flyPitchDeg = -28.0f;
                    m_cameraMode = CameraMode::FreeFlyWorld;
                }
            }

            // 2. Character Loader & WoW Locomotion Controls
            if (ui::collapsingHeader("2. Playable Character (.m2 / .gltf / .glb + .blp)")) {
                ui::inputText("Char Path", m_charPathInput);
                if (ui::button("Load Character")) {
                    loadCharacterFromPath(m_charPathInput, 1.0f);
                }
                ui::sameLine();
                if (ui::button("Demo HeroKnight")) {
                    loadCharacterFromPath(m_assetDir / "wow_demo" / "HeroKnight.m2", 1.0f);
                }

                ui::inputText("Skin Path", m_skinPathInput);
                if (ui::button("Apply .blp/.png")) {
                    applySkinTextureFromPath(m_skinPathInput);
                }
                ui::sameLine();
                if (ui::button("Swap Horde/Alliance")) {
                    m_useHordeSkin = !m_useHordeSkin;
                    const auto alt = m_assetDir / "wow_demo" / (m_useHordeSkin ? "HeroHordeAlt.blp" : "HeroSkin.blp");
                    if (std::filesystem::exists(alt)) applySkinTextureFromPath(alt);
                }

                ui::separator();
                ui::text(std::format("Pos: ({:.1f}, {:.2f}, {:.1f})  Grounded: {}",
                    m_player.position.x, m_player.position.y, m_player.position.z,
                    m_player.grounded ? "Yes" : "Air"));
                ui::checkbox("Auto Locomotion Anims (Stand/Run/Jump/Attack)", &m_autoLocomotionAnim);
                ui::sliderFloat("Model Facing Offset", &m_player.modelYawOffsetDeg, -180.0f, 180.0f);
                ui::sliderFloat("Run Speed", &m_player.runSpeed, 2.0f, 25.0f);
                ui::sliderFloat("Jump Force", &m_player.jumpSpeed, 4.0f, 18.0f);
            }

            // 3. Skeletal Animation Control
            if (auto* anim = m_scene.tryGetAnimator(m_activeCharRoot)) {
                if (anim->skeleton != vge::kInvalidSkeletonId && ui::collapsingHeader("3. Skeletal Animation (GPU Skinning)")) {
                    const auto& skel = m_assets->skeleton(anim->skeleton);
                    ui::textMuted(std::format("{} ({} joints, {} clips)", skel.name, skel.boneCount(), skel.clipCount()));

                    std::vector<std::string> clipNames;
                    clipNames.reserve(skel.clipCount());
                    for (const auto& c : skel.clips) clipNames.push_back(c.name);

                    int curIdx = static_cast<int>(anim->currentClip);
                    if (ui::combo("Clip", &curIdx, clipNames)) {
                        m_autoLocomotionAnim = false;
                        anim->playClip(static_cast<std::uint32_t>(curIdx), m_crossFadeSec);
                    }
                    ui::checkbox("Playing", &anim->playing);
                    ui::sameLine();
                    ui::checkbox("Loop", &anim->looping);
                    ui::sliderFloat("Speed", &anim->playbackSpeed, 0.0f, 2.5f);
                    ui::sliderFloat("Cross-Fade (s)", &m_crossFadeSec, 0.0f, 0.8f);
                }
            }

            // 4. WoW Geosets / Body Parts
            if (m_scene.isValid(m_activeCharRoot)) {
                const auto geosets = m_scene.wowGeosetsOf(m_activeCharRoot);
                if (!geosets.empty() && ui::collapsingHeader("4. Character Geosets / Parts", false)) {
                    if (ui::button("Show All")) {
                        for (const auto g : geosets) {
                            if (auto* mr = m_scene.tryGetMeshRenderer(g)) mr->visible = true;
                        }
                    }
                    ui::sameLine();
                    if (ui::button("Default")) {
                        for (const auto g : geosets) {
                            const auto* geo = m_scene.tryGetWowGeoset(g);
                            auto* mr = m_scene.tryGetMeshRenderer(g);
                            if (geo && mr) mr->visible = (geo->geosetId == 0) || ((geo->geosetId % 100) == 1);
                        }
                    }
                    for (const auto g : geosets) {
                        const auto* geo = m_scene.tryGetWowGeoset(g);
                        auto* mr = m_scene.tryGetMeshRenderer(g);
                        if (!geo || !mr) continue;
                        ui::pushId(static_cast<int>(g.id));
                        const std::string label = std::format("[{:04d}] {}", geo->geosetId, geo->groupName);
                        ui::checkbox(label.c_str(), &mr->visible);
                        ui::popId();
                    }
                }
            }
        }
        ui::endWindow();

        // ---- Right Panel: Render, Frustum Culling, Atmosphere & VMA Monitor ----
        const auto ext = renderer().swapchain().extent();
        ui::setNextWindowPos(static_cast<float>(ext.width > 340 ? ext.width - 334 : 390), 14.0f);
        ui::setNextWindowSize(320.0f, 580.0f);
        if (ui::beginWindow("VGE Render, Culling & VMA Monitor")) {
            const float fps = m_lastDt > 1e-5f ? 1.0f / m_lastDt : 0.0f;
            ui::text(std::format("FPS: {:.1f}  ({:.2f} ms)", fps, m_lastDt * 1000.0f));
            ui::textMuted(context().deviceProperties().deviceName.data());
            ui::plotLines("Frame ms", m_frameTimes, 0.0f, 33.3f, 38.0f);

            if (ui::collapsingHeader("VMA & Frustum Culling")) {
                const auto st = allocator().stats();
                ui::text(std::format("Draw Calls: {} drawn | {} culled",
                    m_pbrRenderer->lastDrawnMeshes(), m_pbrRenderer->lastCulledMeshes()));
                ui::text(std::format("VMA: {} allocs | {:.2f} / {:.2f} MB",
                    st.allocationCount,
                    static_cast<double>(st.usedBytes) / (1024.0 * 1024.0),
                    static_cast<double>(st.allocatedBytes) / (1024.0 * 1024.0)));
                ui::textMuted(std::format("Assets: {} meshes, {} tex, {} mats",
                    m_assets->meshCount(), m_assets->textureCount(), m_assets->materialCount()));
            }

            if (ui::collapsingHeader("Render Graph (Sync2 Passes)")) {
                const auto& rg = m_pbrRenderer->renderGraph();
                ui::textMuted(std::format("Sync2 Barriers / Frame: {}", rg.lastBarrierCount()));
                for (const auto& p : rg.passSummaries()) {
                    ui::text(std::format("  {} [R:{} W:{} B:{}]", p.name, p.readCount, p.writeCount, p.barrierCount));
                }
            }

            if (ui::collapsingHeader("Shadows, Fog & Post-Process")) {
                auto& s = m_pbrRenderer->settings();
                ui::checkbox("Frustum Culling", &s.enableFrustumCulling);
                ui::checkbox("Dynamic Shadows (2048 PCF)", &s.enableShadows);
                ui::checkbox("Atmospheric Fog", &s.enableFog);
                ui::checkbox("ACES Filmic ToneMap", &s.enableToneMapping);
                ui::checkbox("Vignette", &s.enableVignette);
                if (m_pbrRenderer->supportsWireframe()) {
                    ui::checkbox("Wireframe", &s.wireframe);
                }
                ui::sliderFloat("Shadow Radius (m)", &s.shadowRadius, 8.0f, 200.0f);
                ui::sliderFloat("Fog Density", &s.fogDensity, 0.0f, 0.025f);
                ui::sliderFloat("Exposure", &s.exposure, 0.2f, 3.0f);
                ui::sliderFloat("Ambient IBL", &s.ambientStrength, 0.0f, 1.0f);
                ui::sliderFloat("Sun Azimuth", &s.sunAzimuthDeg, -180.0f, 180.0f);
                ui::sliderFloat("Sun Elevation", &s.sunElevationDeg, 10.0f, 88.0f);
                ui::colorEdit3("Sky Color", &s.skyColor.x);
                ui::colorEdit3("Fog Color", &s.fogColor.x);
            }
        }
        ui::endWindow();
    }

    std::filesystem::path m_shaderDir;
    std::filesystem::path m_assetDir;

    std::unique_ptr<vge::AssetManager> m_assets;
    std::unique_ptr<vge::PbrRenderer> m_pbrRenderer;
    std::unique_ptr<vge::ImGuiLayer> m_imgui;

    vge::Scene m_scene;
    vge::CollisionWorld m_collision{4.0f};
    vge::CharacterController m_player{};

    std::vector<vge::Entity> m_worldRoots;
    vge::Entity m_customGroundEntity = vge::kNullEntity;
    vge::Entity m_activeCharRoot = vge::kNullEntity;
    vge::AABB m_worldBounds{};
    vge::Vec3 m_worldAppliedOffset{0.0f, 0.0f, 0.0f};
    bool m_hasWorldOffset = false;
    bool m_appendWorldMode = false;
    float m_customGroundY = 0.0f;
    std::string m_worldName = "None";

    CameraMode m_cameraMode = CameraMode::WowPlayCharacter;
    float m_orbitYawDeg = 0.0f;
    float m_orbitPitchDeg = 18.0f;
    float m_thirdPersonDist = 6.2f;

    vge::Vec3 m_flyPos{0.0f, 12.0f, 22.0f};
    float m_flyYawDeg = 180.0f;
    float m_flyPitchDeg = -18.0f;
    float m_flySpeed = 24.0f;
    vge::Vec3 m_lastCameraEye{0.0f, 5.0f, 12.0f};

    bool m_mouseDragging = false;
    double m_lastMouseX = 0.0;
    double m_lastMouseY = 0.0;
    bool m_prevSpaceDown = false;
    bool m_prevFDown = false;
    bool m_prevGDown = false;
    bool m_prevTabDown = false;

    std::string m_worldPathInput;
    std::string m_charPathInput;
    std::string m_skinPathInput;
    std::string m_statusMsg;
    bool m_autoLocomotionAnim = true;
    bool m_useHordeSkin = false;
    float m_crossFadeSec = 0.18f;

    float m_lastDt = 0.016f;
    std::array<float, 90> m_frameTimes{};
    std::size_t m_frameTimeIdx = 0;
};

} // namespace

int main(int argc, char** argv) {
    try {
        std::filesystem::path shaderDir = VGE_SHADER_DIR;
        std::filesystem::path assetDir  = VGE_ASSET_DIR;
        if (argc > 0) {
            const auto exeDir = std::filesystem::weakly_canonical(argv[0]).parent_path();
            if (std::filesystem::exists(exeDir / "shaders")) shaderDir = exeDir / "shaders";
            if (std::filesystem::exists(exeDir / "assets"))  assetDir  = exeDir / "assets";
        }

        WowWorldSandboxApp app(std::move(shaderDir), std::move(assetDir));
        app.run();
        return 0;
    } catch (const std::exception& e) {
        std::println(std::cerr, "[Fatal Error] {}", e.what());
        return 1;
    }
}
