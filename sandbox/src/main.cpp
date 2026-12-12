import std;
import vulkan;
import vge;

namespace {

std::string toLowerCopy(std::string s) {
    std::ranges::transform(s, s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

enum class CameraMode : int {
    WowPlayCharacter = 0, // Third-person WoW character locomotion + Jolt CharacterVirtual + Wall Collision
    FreeFlyWorld     = 1, // Free-flying world explorer (3000m view distance)
    StudioOrbit      = 2, // Turntable orbit around active character
};

class WowWorldSandboxApp final : public vge::Application {
public:
    WowWorldSandboxApp(std::filesystem::path shaderDir, std::filesystem::path assetDir)
        : vge::Application(vge::AppConfig{
            .window = {
                .title = "VGE Engine - Vulkan 1.3 | Jolt Physics | miniaudio | Gizmo | Scene JSON | WoW World",
                .width = 1520,
                .height = 920,
            },
            .context = {
                .appName = "VGE Complete Game Engine Sandbox",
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

        // Reusable prop meshes & materials (for Jolt dynamic crates & spheres!)
        m_crateMesh  = m_assets->createCubeMesh("PhysicsCrate");
        m_sphereMesh = m_assets->createSphereMesh("PhysicsSphere", 28, 20, 0.42f);
        const auto woodTex = m_assets->createCheckerTexture(128, 32, {168, 122, 74}, {132, 92, 52});
        const auto bevelNrm = m_assets->createBevelNormalTexture(128, 32);
        m_crateMat = m_assets->createMaterial("Crate_Wood", {.baseColorFactor = {0.95f, 0.88f, 0.78f, 1.0f}, .metallicFactor = 0.05f, .roughnessFactor = 0.65f, .normalScale = 0.8f}, woodTex, bevelNrm);
        m_ballMat  = m_assets->createMaterial("Sphere_ArcaneGold", {.baseColorFactor = {0.96f, 0.74f, 0.24f, 1.0f}, .metallicFactor = 0.85f, .roughnessFactor = 0.20f});

        // Start ambient Stormwind BGM & combat SFX paths via miniaudio
        const auto audioDir = m_assetDir / "audio";
        m_sfxFootstep    = audioDir / "footstep.wav";
        m_sfxJump        = audioDir / "jump.wav";
        m_sfxLand        = audioDir / "land.wav";
        m_sfxAttack      = audioDir / "attack.wav";
        m_sfxChime       = audioDir / "zone_chime.wav";
        m_sfxWhooshLight = audioDir / "whoosh_light.wav";
        m_sfxWhooshHeavy = audioDir / "whoosh_heavy.wav";
        m_sfxHitLight    = audioDir / "hit_flesh.wav";
        m_sfxHitHeavy    = audioDir / "hit_heavy.wav";
        m_sfxParry       = audioDir / "parry_clang.wav";
        m_sfxDodge       = audioDir / "dodge_dash.wav";
        m_bgmPath        = audioDir / "bgm_stormwind.wav";
        (void)m_audio.playBgm(m_bgmPath, m_bgmVolume, true);

        // Dynamic combat impact flash point light (flashes brightly on Hit / Crit / Parry!)
        m_impactLightEntity = m_scene.createEntity("CombatImpactLight");
        m_scene.addLight(m_impactLightEntity, {
            .type = vge::LightType::Point,
            .color = {1.0f, 0.78f, 0.32f},
            .intensity = 0.0f,
            .range = 9.0f,
            .enabled = false,
        });

        // Drag & drop ANY supported world, character, scene, or skin file from Finder!
        window().setFileDropCallback([this](const std::vector<std::filesystem::path>& paths) {
            for (const auto& p : paths) {
                handleDroppedFile(p);
            }
        });

        // 1. Load playable Stormwind Plaza Demo + Jolt Physics MeshShape + Trigger Zones + Demo Crates!
        loadStormwindPlazaDemo();

        // 2. Load bundled WoW HeroKnight.m2 as playable character!
        const auto demoM2 = m_assetDir / "wow_demo" / "HeroKnight.m2";
        m_charPathInput = demoM2.string();
        m_skinPathInput = (m_assetDir / "wow_demo" / "HeroHordeAlt.blp").string();
        if (std::filesystem::exists(demoM2)) {
            loadCharacterFromPath(demoM2, 1.0f);
        }

        // Spawn a small stack of Jolt physics crates right near the fountain to smash around!
        spawnDynamicProp("crate", {3.2f, 0.6f, 5.2f}, {});
        spawnDynamicProp("crate", {3.2f, 1.5f, 5.2f}, {});
        spawnDynamicProp("sphere", {-3.0f, 1.8f, 4.8f}, {});

        // Spawn 3 armored Action-Combat Enemy Knights in the Stormwind courtyard!
        spawnEnemyWave();

        std::println("[VGE Action Engine] Ready! [J]=3-Combo | [K]=Heavy | [L]=Dodge(I-Frame) | [C]=Parry | [Tab]=Lock-On | [F1]=HUD | [F2]=Cam");
    }

    void onUpdate(float dt) override {
        m_lastDt = dt;
        m_frameTimes[m_frameTimeIdx] = dt * 1000.0f;
        m_frameTimeIdx = (m_frameTimeIdx + 1) % m_frameTimes.size();

        // Pump background JobSystem main-thread GPU upload queue
        m_jobs.pumpMainThread(4);
        m_audio.update();

        const bool kbBlocked = m_imgui->wantCaptureKeyboard();
        if (!kbBlocked && window().isKeyDown(vge::Key::Escape)) {
            window().requestClose();
        }

        // F1 toggles Pure Game Mode (hides Editor panels, keeps WoW HUD!)
        const bool f1Down = window().isKeyDown(vge::Key::F1);
        if (f1Down && !m_prevF1Down) {
            m_showEditorPanels = !m_showEditorPanels;
        }
        m_prevF1Down = f1Down;

        // F2 switches camera/control mode
        const bool f2Down = !kbBlocked && window().isKeyDown(vge::Key::F2);
        if (f2Down && !m_prevF2Down) {
            m_cameraMode = static_cast<CameraMode>((static_cast<int>(m_cameraMode) + 1) % 3);
            if (m_cameraMode == CameraMode::FreeFlyWorld) {
                m_flyPos = m_lastCameraEye;
                m_flyYawDeg = m_orbitYawDeg + 180.0f;
                m_flyPitchDeg = -m_orbitPitchDeg;
            }
        }
        m_prevF2Down = f2Down;

        // Tab or Middle Mouse toggles/cycles Action Combat Target Lock-On!
        const bool tabDown = !kbBlocked && (window().isKeyDown(vge::Key::Tab) || window().isMouseButtonDown(vge::MouseButton::Middle));
        if (tabDown && !m_prevTabDown) {
            const bool locked = m_combat.toggleOrCycleLockOn(m_player.position);
            if (locked) {
                if (const auto* le = m_combat.lockedEnemy()) {
                    m_statusMsg = std::format("Locked onto {}", le->name);
                    m_audio.playSfx2D(m_sfxChime, 0.35f, 1.45f);
                }
            } else {
                m_statusMsg = "Lock-On released";
            }
        }
        m_prevTabDown = tabDown;

        // G drops player onto ground under camera
        const bool gDown = !kbBlocked && window().isKeyDown(vge::Key::G);
        if (gDown && !m_prevGDown) {
            dropPlayerUnderCamera();
        }
        m_prevGDown = gDown;

        // Action Bar hotkeys 1..6
        if (!kbBlocked) {
            checkHotkey(window().isKeyDown(vge::Key::Key1), m_prevKey[0], 1);
            checkHotkey(window().isKeyDown(vge::Key::Key2), m_prevKey[1], 2);
            checkHotkey(window().isKeyDown(vge::Key::Key3), m_prevKey[2], 3);
            checkHotkey(window().isKeyDown(vge::Key::Key4), m_prevKey[3], 4);
            checkHotkey(window().isKeyDown(vge::Key::Key5), m_prevKey[4], 5);
            checkHotkey(window().isKeyDown(vge::Key::Key6), m_prevKey[5], 6);
        }

        // Step Jolt Physics simulation & sync dynamic rigid bodies into ECS Transforms
        m_physics.step(dt);
        m_scene.syncRigidBodiesFromPhysics(m_physics);

        // Update Camera + Character Controller + Action Combat FSM + Enemy AI + GPU VFX!
        if (m_cameraMode == CameraMode::WowPlayCharacter) {
            updateWowPlayMode(dt);
        } else if (m_cameraMode == CameraMode::FreeFlyWorld) {
            updateFreeFlyMode(dt);
        } else {
            updateOrbitStudioMode(dt);
        }

        // Update GPU Weapon Trails & Spark Particles + decaying impact flash light
        m_vfx.update(dt);
        updateImpactLight(dt);

        // Check Jolt Trigger Volumes for Zone Discovery banner + Chime SFX!
        updateTriggerZones(dt);

        // Advance ECS systems + GPU skeletal animations
        m_scene.update(dt, m_assets.get());

        // Update 3D audio listener to match camera eye & orientation
        const vge::CameraData cam = computeCameraData(dt);
        const vge::Vec3 fwd = vge::normalize(
            (m_cameraMode == CameraMode::FreeFlyWorld)
                ? freeFlyForward()
                : (m_player.position + vge::Vec3{0, 1.45f, 0} - cam.position)
        );
        m_audio.updateListener(cam.position, fwd);
    }

    void onRender(const vge::FrameContext& frame) override {
        m_imgui->beginFrame();

        const vge::CameraData cam = computeCameraData(0.0f);
        m_lastCameraEye = cam.position;
        const float vpW = static_cast<float>(frame.extent.width);
        const float vpH = static_cast<float>(frame.extent.height);

        // Interactive 3D Transform Gizmo for currently selected entity (when Editor panels are visible)
        m_gizmoInteracting = false;
        if (m_showEditorPanels && m_scene.isValid(m_selectedEntity)) {
            auto& tr = m_scene.transform(m_selectedEntity);
            const vge::Vec3 beforePos = tr.position;
            m_gizmoInteracting = vge::drawTransformGizmo3D(
                m_gizmoState,
                tr.position,
                tr.rotationDeg,
                tr.scale,
                cam,
                vpW,
                vpH
            );
            // If user dragged a physics body or player with the Gizmo, sync it into Jolt Physics!
            if (m_gizmoInteracting && vge::length(tr.position - beforePos) > 1e-5f) {
                if (m_selectedEntity == m_activeCharRoot) {
                    m_player.position = tr.position;
                    m_physics.setCharacterPosition(tr.position);
                } else if (const auto* rb = m_scene.tryGetRigidBody(m_selectedEntity)) {
                    m_physics.setBodyPosition(rb->bodyId, tr.position);
                }
            }
        }

        // Left-click 3D Viewport Picking (select props/character by clicking directly in 3D space!)
        handleViewportPicking(cam, vpW, vpH);

        // Draw 3D Combat Overlays (Lock-On Diamond Reticle, Enemy HP/Poise/Telegraph Bars, Floating Damage Numbers)
        vge::drawCombatOverlay3D(m_combat, cam, vpW, vpH);

        // Draw Action RPG + WoW Gameplay HUD (HP/Stamina/Poise, Combo Rank, Zone Discovery, Async Badge, Action Bar)
        const vge::WowHudState hudState{
            .characterName = m_scene.isValid(m_activeCharRoot) ? m_scene.tag(m_activeCharRoot).name : "Hero",
            .currentZone = m_currentZoneName,
            .discoveryBanner = m_discoveryBanner,
            .discoveryAlpha = m_discoveryBannerAlpha,
            .hpRatio = m_combat.player.hp / std::max(1.0f, m_combat.player.maxHp),
            .staminaRatio = m_combat.player.stamina / std::max(1.0f, m_combat.player.maxStamina),
            .poiseRatio = m_combat.player.poise / std::max(1.0f, m_combat.player.maxPoise),
            .grounded = m_player.grounded,
            .editorPanelsVisible = m_showEditorPanels,
            .asyncLoadingLabel = m_jobs.activeTaskLabel(),
            .yawDeg = m_player.yawDeg,
            .playerPos = m_player.position,
            .attackActive = m_combat.player.isAttacking(),
            .combatStateLabel = vge::combatStateName(m_combat.player.state),
            .comboCount = m_combat.player.comboCount,
            .comboPulse = m_combat.player.comboBannerPulse,
            .perfectParryReady = m_combat.player.isPerfectParryActive(),
            .iFrameActive = m_combat.player.isInvincible(),
            .hitFlashActive = m_combat.player.hitFlashTimer > 0.0f,
        };
        const int clickedAction = vge::drawWowGameplayHud(hudState, vpW, vpH);
        if (clickedAction > 0) {
            executeActionBarSlot(clickedAction);
        }

        if (m_showEditorPanels) {
            drawEditorUI();
        }

        // Dynamic shadow frustum follows player or fly camera
        auto& s = m_pbrRenderer->settings();
        if (m_cameraMode == CameraMode::FreeFlyWorld) {
            s.shadowFocus = m_flyPos + freeFlyForward() * std::min(s.shadowRadius * 0.6f, 45.0f);
        } else {
            s.shadowFocus = m_player.position + vge::Vec3{0.0f, 1.0f, 0.0f};
        }

        // Build GPU HDR Additive VFX vertices (Weapon Ribbon Trails + Camera-facing Hit Sparks)
        const vge::Vec3 camRight{cam.view.at(0, 0), cam.view.at(1, 0), cam.view.at(2, 0)};
        const vge::Vec3 camUp{cam.view.at(0, 1), cam.view.at(1, 1), cam.view.at(2, 1)};
        m_vfx.buildVertices(camRight, camUp, m_vfxVertices);

        m_pbrRenderer->renderFrame(frame, m_scene, cam, m_imgui.get(), m_vfxVertices);
    }

    void onResize(vk::Extent2D newExtent) override {
        if (m_pbrRenderer) {
            m_pbrRenderer->onResize(newExtent);
        }
    }

    void onShutdown() override {
        m_audio.stopBgm();
        m_imgui.reset();
        m_pbrRenderer.reset();
        m_assets.reset();
    }

private:
    // =========================================================================
    // Action Bar & Gameplay Triggers
    // =========================================================================
    void checkHotkey(bool isDown, bool& prevDown, int slot) {
        if (isDown && !prevDown) executeActionBarSlot(slot);
        prevDown = isDown;
    }

    void executeActionBarSlot(int slot) {
        switch (slot) {
            case 1: // Light 3-Hit Combo
                m_actionLightRequested = true;
                break;
            case 2: // Heavy Guard-Breaker
                m_actionHeavyRequested = true;
                break;
            case 3: // Dodge Roll (I-Frames)
                m_actionDodgeRequested = true;
                break;
            case 4: // Quick Parry pulse
                m_actionParryPulseTimer = 0.26f;
                break;
            case 5: // Target Lock-On
                (void)m_combat.toggleOrCycleLockOn(m_player.position);
                break;
            case 6: { // Toss Jolt Physics Crate in front of player!
                const float yawR = vge::radians(m_player.yawDeg);
                const vge::Vec3 fwd{std::sin(yawR), 0.0f, std::cos(yawR)};
                spawnDynamicProp("crate", m_player.position + fwd * 1.8f + vge::Vec3{0.0f, 1.6f, 0.0f}, fwd * 5.5f + vge::Vec3{0, 2.5f, 0});
                m_audio.playSfx3D(m_sfxJump, m_player.position, 0.55f, 2.0f, 35.0f, 0.85f);
                break;
            }
            default:
                break;
        }
    }

    float combatPitchJitter() const noexcept {
        return 0.92f + 0.16f * std::fmod(elapsedTime() * 7.31f + static_cast<float>(m_combat.player.comboCount) * 0.29f, 1.0f);
    }

    void triggerImpactLight(const vge::Vec3& pos, const vge::Vec3& color, float intensity, float duration = 0.12f) {
        if (!m_scene.isValid(m_impactLightEntity)) return;
        m_scene.transform(m_impactLightEntity).position = pos;
        if (auto* l = m_scene.tryGetLight(m_impactLightEntity)) {
            l->color = color;
            l->intensity = intensity;
            l->enabled = true;
        }
        m_impactLightTimer = duration;
        m_impactLightMaxDur = duration;
        m_impactLightPeak = intensity;
    }

    void updateImpactLight(float dt) {
        if (!m_scene.isValid(m_impactLightEntity)) return;
        auto* l = m_scene.tryGetLight(m_impactLightEntity);
        if (!l) return;
        if (m_impactLightTimer > 0.0f) {
            m_impactLightTimer = std::max(0.0f, m_impactLightTimer - dt);
            const float f = m_impactLightTimer / std::max(0.01f, m_impactLightMaxDur);
            l->intensity = m_impactLightPeak * f;
            l->enabled = (l->intensity > 0.1f);
        } else {
            l->enabled = false;
        }
    }

    void clearEnemyEntities() {
        for (const auto& e : m_combat.enemies) {
            const vge::Entity ent{e.entityId};
            if (m_scene.isValid(ent)) m_scene.destroyEntity(ent);
        }
        m_combat.clearEnemies();
        m_vfx.enemyTrails.clear();
    }

    void spawnEnemyWave() {
        clearEnemyEntities();
        const auto demoM2 = m_assetDir / "wow_demo" / "HeroKnight.m2";
        const auto hordeTexPath = m_assetDir / "wow_demo" / "HeroHordeAlt.blp";
        const bool hasM2 = std::filesystem::exists(demoM2);
        const vge::TextureId hordeTex = std::filesystem::exists(hordeTexPath)
            ? m_assets->loadTexture(hordeTexPath, true)
            : vge::kInvalidAssetId;

        struct WaveSpec {
            const char* name;
            vge::Vec3 offset;
            float hp;
            float poise;
            float dmg;
            float scale;
        };
        const std::array<WaveSpec, 3> specs{{
            {"Stormwind Duelist", {-4.2f, 0.0f, -4.0f}, 110.0f,  70.0f, 16.0f, 1.00f},
            {"Crimson Vanguard",  { 4.5f, 0.0f, -4.6f}, 145.0f,  90.0f, 20.0f, 1.08f},
            {"Iron Sentinel",     { 0.0f, 0.0f, -9.2f}, 190.0f, 115.0f, 24.0f, 1.18f},
        }};

        for (const auto& sp : specs) {
            vge::Vec3 pos = m_player.position + sp.offset;
            if (m_collision.triangleCount() > 0) {
                const auto g = m_collision.sampleGroundHeight(pos.x, pos.z, pos.y + 4.0f, 16.0f);
                if (g.hit) {
                    pos.y = g.y;
                }
            }
            vge::Entity root = vge::kNullEntity;
            if (hasM2) {
                const auto wow = vge::loadWowM2(*m_assets, demoM2);
                root = m_scene.spawnWowCharacter(wow, pos, sp.scale);
                m_scene.tag(root).name = sp.name;
                if (hordeTex != vge::kInvalidAssetId) {
                    std::unordered_set<vge::MaterialId> done;
                    for (const auto g : m_scene.wowGeosetsOf(root)) {
                        if (const auto* mr = m_scene.tryGetMeshRenderer(g)) {
                            if (done.insert(mr->material).second) {
                                m_assets->replaceMaterialAlbedo(mr->material, hordeTex);
                            }
                        }
                    }
                }
            } else {
                root = m_scene.createEntity(sp.name);
                m_scene.transform(root).position = pos + vge::Vec3{0.0f, 0.9f, 0.0f};
                m_scene.transform(root).scale = {0.8f * sp.scale, 1.8f * sp.scale, 0.8f * sp.scale};
                m_scene.addMeshRenderer(root, {.mesh = m_crateMesh, .material = m_ballMat, .castShadow = true, .visible = true});
            }
            m_combat.addEnemy(sp.name, root.id, pos, sp.hp, sp.poise, sp.dmg);
        }
        m_statusMsg = std::format("Spawned {} Enemy Knights — press [Tab] to Lock-On, [J/K/L/C] to Fight!", specs.size());
    }

    void applyMeleeShockwaveToProps(const vge::Vec3& origin, const vge::Vec3& fwd, float range, float impulseMag) {
        for (const auto e : m_propEntities) {
            if (!m_scene.isValid(e)) continue;
            const auto* rb = m_scene.tryGetRigidBody(e);
            if (!rb || rb->bodyId == vge::kInvalidPhysicsBody) continue;
            const vge::Vec3 toProp = m_scene.transform(e).position - origin;
            const float dist = vge::length(toProp);
            if (dist > 0.05f && dist <= range + 0.8f) {
                const vge::Vec3 dir = vge::normalize(toProp);
                if (vge::dot(dir, fwd) > 0.1f) {
                    m_physics.addImpulse(rb->bodyId, (dir * 0.85f + vge::Vec3{0.0f, 0.55f, 0.0f}) * impulseMag);
                    m_vfx.spawnHitSparks(m_scene.transform(e).position, dir * -1.0f, 10, {2.8f, 1.8f, 0.6f, 1.0f}, 5.5f, 0.12f);
                }
            }
        }
    }

    vge::Entity spawnDynamicProp(const std::string& kind, const vge::Vec3& pos, const vge::Vec3& vel, const vge::Vec3& scale = {0.85f, 0.85f, 0.85f}) {
        const std::string name = std::format("{}_{}", kind == "sphere" ? "Ball" : "Crate", ++m_propCounter);
        const vge::Entity e = m_scene.createEntity(name);
        auto& tr = m_scene.transform(e);
        tr.position = pos;
        tr.scale = scale;

        vge::PhysicsBodyId bodyId = vge::kInvalidPhysicsBody;
        if (kind == "sphere") {
            const float radius = 0.42f * std::max({scale.x, scale.y, scale.z});
            bodyId = m_physics.spawnDynamicSphere(pos, radius, 8.0f, vel);
            m_scene.addMeshRenderer(e, {.mesh = m_sphereMesh, .material = m_ballMat, .castShadow = true, .visible = true});
        } else {
            const vge::Vec3 halfExt = scale * 0.5f;
            bodyId = m_physics.spawnDynamicBox(pos, halfExt, 14.0f, vel);
            m_scene.addMeshRenderer(e, {.mesh = m_crateMesh, .material = m_crateMat, .castShadow = true, .visible = true});
        }
        m_scene.addRigidBody(e, {.bodyId = bodyId, .propKind = kind, .isDynamic = true});
        m_propEntities.push_back(e);
        return e;
    }

    void clearSpawnedProps() {
        for (const auto e : m_propEntities) {
            if (m_scene.isValid(e)) {
                if (const auto* rb = m_scene.tryGetRigidBody(e)) {
                    m_physics.removeBody(rb->bodyId);
                }
                if (m_selectedEntity == e) m_selectedEntity = vge::kNullEntity;
                m_scene.destroyEntity(e);
            }
        }
        m_propEntities.clear();
        m_physics.clearDynamicBodies();
    }

    void updateTriggerZones(float dt) {
        if (m_discoveryBannerAlpha > 0.0f) {
            m_discoveryBannerAlpha = std::max(0.0f, m_discoveryBannerAlpha - dt * 0.35f);
        }
        const auto zoneOpt = m_physics.zoneContaining(m_player.position + vge::Vec3{0.0f, 1.0f, 0.0f});
        const std::string nextZone = zoneOpt.value_or(m_worldName);
        if (nextZone != m_currentZoneName) {
            m_currentZoneName = nextZone;
            if (zoneOpt.has_value()) {
                m_discoveryBanner = nextZone;
                m_discoveryBannerAlpha = 1.6f; // Holds bright briefly, then fades smoothly
                m_audio.playSfx2D(m_sfxChime, 0.65f);
            }
        }
    }

    // =========================================================================
    // 3D Viewport Mouse Picking
    // =========================================================================
    void handleViewportPicking(const vge::CameraData& cam, float vpW, float vpH) {
        const bool mouseBlocked = m_imgui->wantCaptureMouse() || m_gizmoInteracting;
        const bool leftNow = !mouseBlocked && window().isMouseButtonDown(vge::MouseButton::Left);
        const auto [mx, my] = window().cursorPosition();

        if (leftNow && !m_pickMouseDown) {
            m_pickPressX = mx;
            m_pickPressY = my;
            m_pickCandidate = true;
        }
        if (!leftNow && m_pickMouseDown && m_pickCandidate && !mouseBlocked) {
            const double moveSq = (mx - m_pickPressX) * (mx - m_pickPressX) + (my - m_pickPressY) * (my - m_pickPressY);
            if (moveSq < 25.0) { // Clean click (not a camera drag!)
                const vge::WorldRay ray = vge::screenPointToWorldRay(
                    static_cast<float>(mx), static_cast<float>(my), vpW, vpH, cam
                );
                vge::Entity bestEntity = vge::kNullEntity;
                float bestT = 1e30f;

                // Test spawned props & active character
                auto testSelectable = [&](vge::Entity e, float defaultHalfExtent) {
                    if (!m_scene.isValid(e)) return;
                    const auto& tr = m_scene.transform(e);
                    vge::AABB box;
                    if (const auto* mr = m_scene.tryGetMeshRenderer(e)) {
                        const auto& mb = m_assets->mesh(mr->mesh).bounds;
                        const vge::Vec3 he = mb.extents() * tr.scale;
                        const vge::Vec3 c = tr.position + mb.center() * tr.scale;
                        box = {c - he, c + he};
                    } else {
                        const vge::Vec3 he{defaultHalfExtent, defaultHalfExtent * 1.6f, defaultHalfExtent};
                        const vge::Vec3 c = tr.position + vge::Vec3{0, defaultHalfExtent, 0};
                        box = {c - he, c + he};
                    }
                    if (const auto hitT = vge::rayIntersectAabb(ray, box); hitT && *hitT < bestT) {
                        bestT = *hitT;
                        bestEntity = e;
                    }
                };

                for (const auto e : m_propEntities) testSelectable(e, 0.5f);
                testSelectable(m_activeCharRoot, 0.65f);

                if (bestEntity.valid()) {
                    m_selectedEntity = bestEntity;
                    m_statusMsg = std::format("Selected '{}' (Drag RGB Gizmo axes to edit)", m_scene.tag(bestEntity).name);
                }
            }
        }
        m_pickMouseDown = leftNow;
    }

    // =========================================================================
    // Scene JSON Serialization (.vgescene)
    // =========================================================================
    void saveCurrentScene(const std::filesystem::path& path) {
        try {
            vge::SceneSnapshot snap;
            snap.worldKind = m_currentWorldKind;
            snap.worldPath = m_currentWorldPath;
            snap.characterPath = m_currentCharPath;
            snap.playerPosition = m_player.position;
            snap.playerYawDeg = m_player.yawDeg;
            snap.modelYawOffsetDeg = m_player.modelYawOffsetDeg;
            snap.renderSettings = m_pbrRenderer->settings();

            for (const auto e : m_propEntities) {
                if (!m_scene.isValid(e)) continue;
                const auto& tr = m_scene.transform(e);
                vge::SerializedProp sp;
                sp.name = m_scene.tag(e).name;
                sp.position = tr.position;
                sp.rotationDeg = tr.rotationDeg;
                sp.scale = tr.scale;
                if (const auto* rb = m_scene.tryGetRigidBody(e)) {
                    sp.kind = rb->propKind;
                    sp.dynamicPhysics = rb->isDynamic;
                }
                if (const auto* mr = m_scene.tryGetMeshRenderer(e)) {
                    const auto& mat = m_assets->material(mr->material).params;
                    sp.color = {mat.baseColorFactor.x, mat.baseColorFactor.y, mat.baseColorFactor.z};
                    sp.metallic = mat.metallicFactor;
                    sp.roughness = mat.roughnessFactor;
                }
                snap.props.push_back(std::move(sp));
            }
            for (const auto& tz : m_physics.triggerZones()) {
                snap.triggers.push_back({tz.name, tz.center, tz.halfExtents});
            }

            vge::saveSceneSnapshot(path, snap);
            m_statusMsg = std::format("Saved scene -> '{}' ({} props)", path.filename().string(), snap.props.size());
            m_audio.playSfx2D(m_sfxChime, 0.45f, 1.25f);
        } catch (const std::exception& e) {
            m_statusMsg = std::format("Save error: {}", e.what());
        }
    }

    void loadSavedScene(const std::filesystem::path& path) {
        try {
            const auto snap = vge::loadSceneSnapshot(path);
            clearSpawnedProps();

            if (snap.worldKind == "file" && !snap.worldPath.empty() && std::filesystem::exists(snap.worldPath)) {
                m_appendWorldMode = false;
                loadWorldFromPath(snap.worldPath);
            } else if (snap.worldKind == "studio") {
                loadStudioFloor();
            } else {
                loadStormwindPlazaDemo();
            }

            if (!snap.characterPath.empty() && std::filesystem::exists(snap.characterPath)) {
                loadCharacterFromPath(snap.characterPath, 1.0f);
            }

            m_player.position = snap.playerPosition;
            m_player.yawDeg = snap.playerYawDeg;
            m_player.modelYawOffsetDeg = snap.modelYawOffsetDeg;
            m_physics.setCharacterPosition(m_player.position);
            syncPlayerEntityTransform();

            m_pbrRenderer->settings() = snap.renderSettings;

            if (!snap.triggers.empty()) {
                m_physics.clearTriggerZones();
                for (const auto& t : snap.triggers) {
                    m_physics.addTriggerZone(t.name, t.center, t.halfExtents);
                }
            }

            for (const auto& p : snap.props) {
                const auto e = spawnDynamicProp(p.kind, p.position, {}, p.scale);
                m_scene.tag(e).name = p.name;
            }

            m_statusMsg = std::format("Loaded scene '{}' ({} props restored)", path.filename().string(), snap.props.size());
            m_audio.playSfx2D(m_sfxChime, 0.55f);
        } catch (const std::exception& e) {
            m_statusMsg = std::format("Load scene error: {}", e.what());
        }
    }

    // =========================================================================
    // World & Character Loading (with Async JobSystem Pre-warming!)
    // =========================================================================
    void setupStormwindDemoTriggers() {
        m_physics.clearTriggerZones();
        m_physics.addTriggerZone("Stormwind Lion Fountain", {0.0f, 1.5f, 0.0f}, {5.0f, 3.0f, 5.0f});
        m_physics.addTriggerZone("Cathedral Grand Terrace", {0.0f, 4.0f, -14.0f}, {15.0f, 4.0f, 6.5f});
        m_physics.addTriggerZone("Stormwind South Gate",    {0.0f, 3.0f, 18.5f}, {7.0f, 5.0f, 3.5f});
    }

    void dropPlayerUnderCamera() {
        const vge::Vec3 eye = (m_cameraMode == CameraMode::FreeFlyWorld) ? m_flyPos : m_lastCameraEye;
        const float maxDrop = std::max(800.0f, (m_worldBounds.max.y - m_worldBounds.min.y) + 200.0f);
        auto hit = m_collision.sampleGroundHeight(eye.x, eye.z, eye.y + 2.0f, maxDrop);
        if (!hit.hit) hit = m_collision.sampleGroundHeight(eye.x, eye.z, m_worldBounds.max.y + 50.0f, maxDrop);

        if (hit.hit) {
            m_player.position = {eye.x, hit.y, eye.z};
        } else {
            m_player.position = m_collision.findSafeSpawnPoint({eye.x, eye.z});
        }
        m_player.verticalVelocity = 0.0f;
        m_player.grounded = true;
        m_physics.setCharacterPosition(m_player.position);
        syncPlayerEntityTransform();
        m_cameraMode = CameraMode::WowPlayCharacter;
        m_statusMsg = std::format("Dropped player at ({:.1f}, {:.2f}, {:.1f})",
            m_player.position.x, m_player.position.y, m_player.position.z);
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

        // Rebuild Jolt Physics static MeshShape BVH from updated CollisionWorld!
        m_physics.rebuildStaticWorld(m_collision);

        if (!append) {
            m_player.position = world.suggestedSpawn;
            m_player.verticalVelocity = 0.0f;
            m_player.grounded = true;
            m_player.yawDeg = 180.0f;
            m_orbitYawDeg = 0.0f;
            m_orbitPitchDeg = 18.0f;
            m_physics.createCharacter(m_player.position, 0.42f, 1.75f);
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
        const float size = std::max({80.0f, (m_worldBounds.max.x - m_worldBounds.min.x) * 1.6f, (m_worldBounds.max.z - m_worldBounds.min.z) * 1.6f});
        const float h = size * 0.5f;

        const auto tex = m_assets->createCheckerTexture(256, 32, {162, 160, 150}, {126, 124, 114});
        const auto nrm = m_assets->createBevelNormalTexture(256, 64);
        const auto mat = m_assets->createMaterial("Auto_GroundPlane", {.baseColorFactor = {0.86f, 0.88f, 0.82f, 1.0f}, .roughnessFactor = 0.82f}, tex, nrm);
        const auto mesh = m_assets->createPlaneMesh("AutoGround", size, size * 0.15f);

        m_customGroundEntity = m_scene.createEntity("Auto_GroundPlane");
        m_scene.transform(m_customGroundEntity).position = {c.x, yHeight, c.z};
        m_scene.addMeshRenderer(m_customGroundEntity, {.mesh = mesh, .material = mat, .castShadow = false});

        m_collision.addTriangle({c.x - h, yHeight, c.z + h}, {c.x + h, yHeight, c.z + h}, {c.x + h, yHeight, c.z - h});
        m_collision.addTriangle({c.x - h, yHeight, c.z + h}, {c.x + h, yHeight, c.z - h}, {c.x - h, yHeight, c.z - h});
        (void)m_collision.findSafeSpawnPoint({c.x, c.z});
        m_physics.rebuildStaticWorld(m_collision);

        if (m_player.position.y < yHeight) {
            m_player.position.y = yHeight;
            m_physics.setCharacterPosition(m_player.position);
            syncPlayerEntityTransform();
        }
        m_statusMsg = std::format("Added {:.0f}m walkable ground at Y = {:.2f}", size, yHeight);
    }

    void loadStormwindPlazaDemo() {
        m_currentWorldKind = "stormwind_demo";
        m_currentWorldPath.clear();
        m_collision.clear();
        const auto world = vge::buildStormwindPlazaDemo(*m_assets, m_collision);
        replaceWorldEntity(world);
        setupStormwindDemoTriggers();
        m_currentZoneName = "Stormwind Trade District";
        m_pbrRenderer->settings().skyColor = {0.34f, 0.56f, 0.86f};
        m_pbrRenderer->settings().fogColor = {0.56f, 0.72f, 0.90f};
        m_pbrRenderer->settings().fogDensity = 0.0045f;
        m_pbrRenderer->settings().enableFog = true;
        m_statusMsg = std::format("Loaded Stormwind Demo (Jolt {} static tris, {} triggers)",
            m_physics.staticTriangleCount(), m_physics.triggerZones().size());
    }

    void loadStudioFloor() {
        m_currentWorldKind = "studio";
        m_currentWorldPath.clear();
        m_collision.clear();
        m_physics.clearTriggerZones();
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
        m_currentZoneName = "Studio Floor";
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
                m_physics.clearTriggerZones();
                m_currentWorldKind = "file";
                m_currentWorldPath = path.string();
            }

            if (ext == ".obj") {
                const std::optional<vge::Vec3> sharedOff = (append && m_hasWorldOffset)
                    ? std::optional<vge::Vec3>(m_worldAppliedOffset) : std::nullopt;
                const auto world = vge::loadObjWorld(*m_assets, m_collision, path, true, sharedOff);
                replaceWorldEntity(world, append);
            } else if (ext == ".wmo") {
                const auto world = vge::loadWowWmo(*m_assets, m_collision, path);
                replaceWorldEntity(world, append);
            } else if (ext == ".adt") {
                const auto world = vge::loadWowAdt(*m_assets, m_collision, path);
                replaceWorldEntity(world, append);
            } else if (ext == ".gltf" || ext == ".glb") {
                const auto gltf = m_assets->loadGltf(path, &m_collision);
                if (!append) {
                    for (const auto e : m_worldRoots) {
                        if (m_scene.isValid(e)) m_scene.destroyEntity(e);
                    }
                    m_worldRoots.clear();
                    m_worldName = gltf.name;
                }
                m_worldRoots.push_back(m_scene.spawnGltf(gltf, {0, 0, 0}, 1.0f));
                m_worldBounds = m_collision.bounds();
                m_physics.rebuildStaticWorld(m_collision);
                if (!append) {
                    const vge::Vec3 c = m_worldBounds.center();
                    m_player.position = m_collision.findSafeSpawnPoint({c.x, c.z});
                    m_physics.setCharacterPosition(m_player.position);
                    syncPlayerEntityTransform();
                }
            }
            m_currentZoneName = m_worldName;
            m_statusMsg = std::format("Loaded '{}' (Jolt {} tris)", m_worldName, m_physics.staticTriangleCount());
        } catch (const std::exception& e) {
            m_statusMsg = std::format("World load error: {}", e.what());
        }
    }

    // Async disk pre-warm on JobSystem worker thread -> main-thread GPU upload
    void scheduleAsyncWorldLoad(const std::filesystem::path& path) {
        m_jobs.submit(path.filename().string(), [this, path]() {
            // Warm OS page cache & verify readability off the main thread
            if (std::ifstream f(path, std::ios::binary); f) {
                std::vector<char> scratch(1024 * 1024);
                while (f.read(scratch.data(), static_cast<std::streamsize>(scratch.size()))) {}
            }
            m_jobs.enqueueMainThread([this, path]() {
                loadWorldFromPath(path);
            });
        });
    }

    void scheduleAsyncCharacterLoad(const std::filesystem::path& path) {
        m_jobs.submit(path.filename().string(), [this, path]() {
            if (std::ifstream f(path, std::ios::binary); f) {
                std::vector<char> scratch(1024 * 1024);
                while (f.read(scratch.data(), static_cast<std::streamsize>(scratch.size()))) {}
            }
            m_jobs.enqueueMainThread([this, path]() {
                loadCharacterFromPath(path, 1.0f);
            });
        });
    }

    void loadCharacterFromPath(const std::filesystem::path& path, float scale = 1.0f) {
        try {
            const std::string ext = toLowerCopy(path.extension().string());
            if (ext == ".m2") {
                const auto wow = vge::loadWowM2(*m_assets, path);
                if (m_scene.isValid(m_activeCharRoot)) m_scene.destroyEntity(m_activeCharRoot);
                m_activeCharRoot = m_scene.spawnWowCharacter(wow, m_player.position, scale);
                m_currentCharPath = path.string();
                m_player.modelYawOffsetDeg = 0.0f;
                syncPlayerEntityTransform();
                m_statusMsg = std::format("Loaded WoW M2 '{}' ({} geosets)", wow.name, wow.submeshes.size());
            } else if (ext == ".gltf" || ext == ".glb") {
                const auto gltf = m_assets->loadGltf(path);
                if (gltf.skeleton == vge::kInvalidSkeletonId) {
                    loadWorldFromPath(path);
                    return;
                }
                if (m_scene.isValid(m_activeCharRoot)) m_scene.destroyEntity(m_activeCharRoot);
                m_activeCharRoot = m_scene.spawnGltf(gltf, m_player.position, scale);
                m_currentCharPath = path.string();

                // wow.export glTF/GLB characters face +X (using `bone_*` rigs).
                // In right-handed Mat4::rotate(y), -90 deg maps +X -> +Z (engine forward),
                // whereas +90 deg mapped +X -> -Z (facing backwards!).
                // Standard glTF 2.0 characters (Blender/Mixamo) already face +Z (0 deg).
                const auto& skel = m_assets->skeleton(gltf.skeleton);
                const bool isWowExportRig = std::ranges::any_of(skel.bones, [](const vge::Bone& b) {
                    return b.name.starts_with("bone_");
                });
                m_player.modelYawOffsetDeg = isWowExportRig ? -90.0f : 0.0f;
                syncPlayerEntityTransform();
                m_statusMsg = std::format("Loaded Character '{}' ({} parts, {} anims, yaw offset {:.0f} deg)",
                    gltf.name, gltf.nodes.size(), skel.clipCount(), m_player.modelYawOffsetDeg);
            }
        } catch (const std::exception& e) {
            m_statusMsg = std::format("Character load error: {}", e.what());
        }
    }

    void applySkinTextureFromPath(const std::filesystem::path& texPath) {
        try {
            const auto texId = m_assets->loadTexture(texPath, true);
            if (!m_scene.isValid(m_activeCharRoot)) return;
            const auto geosets = m_scene.wowGeosetsOf(m_activeCharRoot);
            std::unordered_set<vge::MaterialId> updated;
            for (const auto g : geosets) {
                const auto* geo = m_scene.tryGetWowGeoset(g);
                const auto* mr  = m_scene.tryGetMeshRenderer(g);
                if (geo && mr && (geo->textureType == 1 || geo->geosetId == 0)) {
                    if (updated.insert(mr->material).second) m_assets->replaceMaterialAlbedo(mr->material, texId);
                }
            }
            if (updated.empty() && !geosets.empty()) {
                if (const auto* mr = m_scene.tryGetMeshRenderer(geosets.front())) {
                    m_assets->replaceMaterialAlbedo(mr->material, texId);
                }
            }
            m_statusMsg = std::format("Applied skin '{}'", texPath.filename().string());
        } catch (const std::exception& e) {
            m_statusMsg = std::format("Skin error: {}", e.what());
        }
    }

    void handleDroppedFile(const std::filesystem::path& path) {
        const std::string ext = toLowerCopy(path.extension().string());
        if (ext == ".vgescene" || ext == ".json") {
            m_sceneFilePath = path.string();
            loadSavedScene(path);
        } else if (ext == ".obj" || ext == ".wmo" || ext == ".adt") {
            m_worldPathInput = path.string();
            scheduleAsyncWorldLoad(path);
        } else if (ext == ".m2" || ext == ".gltf" || ext == ".glb") {
            m_charPathInput = path.string();
            scheduleAsyncCharacterLoad(path);
        } else if (ext == ".blp" || ext == ".png" || ext == ".jpg" || ext == ".jpeg") {
            m_skinPathInput = path.string();
            applySkinTextureFromPath(path);
        } else if (ext == ".wav" || ext == ".mp3" || ext == ".flac") {
            m_bgmPath = path;
            (void)m_audio.playBgm(m_bgmPath, m_bgmVolume, true);
            m_statusMsg = std::format("Playing BGM '{}'", path.filename().string());
        }
    }

    // =========================================================================
    // WoW Character Controller (Jolt CharacterVirtual + 3D Audio + Camera Wall Collision)
    // =========================================================================
    void syncPlayerEntityTransform() {
        if (!m_scene.isValid(m_activeCharRoot)) return;
        auto& tr = m_scene.transform(m_activeCharRoot);
        tr.position = m_player.position;
        tr.rotationDeg = {0.0f, m_player.yawDeg + m_player.modelYawOffsetDeg, 0.0f};
    }

    vge::Vec3 freeFlyForward() const noexcept {
        const float yawR = vge::radians(m_flyYawDeg);
        const float pitchR = vge::radians(m_flyPitchDeg);
        return {std::cos(pitchR) * std::sin(yawR), std::sin(pitchR), std::cos(pitchR) * std::cos(yawR)};
    }

    void updateWowPlayMode(float dt) {
        const bool mouseBlocked = m_imgui->wantCaptureMouse() || m_gizmoInteracting;
        const bool kbBlocked = m_imgui->wantCaptureKeyboard();

        const double scroll = window().consumeScrollDeltaY();
        if (!mouseBlocked && std::abs(scroll) > 1e-4) {
            m_thirdPersonDist = std::clamp(m_thirdPersonDist - static_cast<float>(scroll) * 0.75f, 2.0f, 32.0f);
        }

        const auto [mx, my] = window().cursorPosition();
        const bool leftDown  = !mouseBlocked && window().isMouseButtonDown(vge::MouseButton::Left);
        const bool rightDown = !mouseBlocked && window().isMouseButtonDown(vge::MouseButton::Right);

        if (leftDown || rightDown) {
            if (m_mouseDragging) {
                m_orbitYawDeg   -= static_cast<float>(mx - m_lastMouseX) * 0.30f;
                m_orbitPitchDeg  = std::clamp(m_orbitPitchDeg + static_cast<float>(my - m_lastMouseY) * 0.24f, -20.0f, 75.0f);
            }
            m_mouseDragging = true;
        } else {
            m_mouseDragging = false;
        }
        m_lastMouseX = mx;
        m_lastMouseY = my;

        const bool spaceDown = !kbBlocked && window().isKeyDown(vge::Key::Space);
        const bool lightDown = !kbBlocked && (window().isKeyDown(vge::Key::J) || window().isKeyDown(vge::Key::F));
        const bool heavyDown = !kbBlocked && window().isKeyDown(vge::Key::K);
        const bool dodgeDown = !kbBlocked && (window().isKeyDown(vge::Key::L) || window().isKeyDown(vge::Key::LeftAlt));
        const bool blockDown = !kbBlocked && window().isKeyDown(vge::Key::C);

        if (m_actionParryPulseTimer > 0.0f) {
            m_actionParryPulseTimer = std::max(0.0f, m_actionParryPulseTimer - dt);
        }

        vge::CharacterControllerInput input{};
        if (!kbBlocked) {
            input.forward       = window().isKeyDown(vge::Key::W) || window().isKeyDown(vge::Key::Up);
            input.backward      = window().isKeyDown(vge::Key::S) || window().isKeyDown(vge::Key::Down);
            input.turnLeft      = window().isKeyDown(vge::Key::A) || window().isKeyDown(vge::Key::Left);
            input.turnRight     = window().isKeyDown(vge::Key::D) || window().isKeyDown(vge::Key::Right);
            input.strafeLeft    = window().isKeyDown(vge::Key::Q);
            input.strafeRight   = window().isKeyDown(vge::Key::E);
            input.jumpPressed   = (spaceDown && !m_prevSpaceDown) || m_actionJumpRequested;
            input.attackPressed = (lightDown && !m_prevLightDown) || m_actionLightRequested;
            input.walkMode      = window().isKeyDown(vge::Key::LeftShift);
            input.rightMouseHeld = rightDown;
            input.cameraYawDeg  = m_orbitYawDeg + 180.0f;
        }

        const bool lightPressed = (lightDown && !m_prevLightDown) || m_actionLightRequested;
        const bool heavyPressed = (heavyDown && !m_prevHeavyDown) || m_actionHeavyRequested;
        const bool dodgePressed = (dodgeDown && !m_prevDodgeDown) || m_actionDodgeRequested;
        const bool blockHeld    = blockDown || (m_actionParryPulseTimer > 0.0f);

        m_actionJumpRequested = false;
        m_actionLightRequested = false;
        m_actionHeavyRequested = false;
        m_actionDodgeRequested = false;
        m_prevSpaceDown = spaceDown;
        m_prevLightDown = lightDown;
        m_prevHeavyDown = heavyDown;
        m_prevDodgeDown = dodgeDown;

        const bool wasGrounded = m_player.grounded;
        const float prevPlayerYaw = m_player.yawDeg;

        // Compute world movement vector relative to camera (when Locked-On or right-mouse steering) or player yaw
        const auto* lockedTarget = m_combat.lockedEnemy();
        bool doStrafeL = input.strafeLeft, doStrafeR = input.strafeRight;
        if (lockedTarget && !m_combat.player.isBusy()) {
            const vge::Vec3 toL = lockedTarget->position - m_player.position;
            if (toL.x * toL.x + toL.z * toL.z > 1e-4f) {
                const float lockYaw = vge::degrees(std::atan2(toL.x, toL.z));
                m_player.yawDeg = lockYaw;
                // Smoothly swing orbit camera behind player looking toward locked enemy!
                if (!leftDown && !rightDown) {
                    float targetCamYaw = lockYaw + 180.0f;
                    float diff = targetCamYaw - m_orbitYawDeg;
                    while (diff >  180.0f) diff -= 360.0f;
                    while (diff < -180.0f) diff += 360.0f;
                    m_orbitYawDeg += diff * std::min(1.0f, dt * 6.5f);
                }
            }
            doStrafeL = doStrafeL || input.turnLeft;
            doStrafeR = doStrafeR || input.turnRight;
        } else if (input.rightMouseHeld && !m_combat.player.isBusy()) {
            m_player.yawDeg = input.cameraYawDeg;
            doStrafeL = doStrafeL || input.turnLeft;
            doStrafeR = doStrafeR || input.turnRight;
        } else if (!m_combat.player.isBusy()) {
            if (input.turnLeft)  m_player.yawDeg += m_player.turnSpeedDeg * dt;
            if (input.turnRight) m_player.yawDeg -= m_player.turnSpeedDeg * dt;
        }

        const float yawR = vge::radians(m_player.yawDeg);
        const vge::Vec3 fwd{std::sin(yawR), 0.0f, std::cos(yawR)};
        const vge::Vec3 right{-std::cos(yawR), 0.0f, std::sin(yawR)};
        vge::Vec3 moveDir{};
        if (input.forward)  moveDir += fwd;
        if (input.backward) moveDir -= fwd;
        if (doStrafeL)      moveDir -= right;
        if (doStrafeR)      moveDir += right;
        const float moveLen = vge::length(moveDir);
        const vge::Vec3 normMoveDir = (moveLen > 0.01f) ? (moveDir * (1.0f / moveLen)) : vge::Vec3{};

        // Step Action Combat FSM + Input Buffer + Swept Hitboxes + Enemy AI!
        const vge::PlayerCombatInput cIn{
            .lightAttackPressed = lightPressed,
            .heavyAttackPressed = heavyPressed,
            .dodgePressed = dodgePressed,
            .blockHeld = blockHeld,
            .moveDir = normMoveDir,
        };
        m_combat.update(dt, m_player.position, m_player.yawDeg, cIn, &m_collision);

        // Compute final horizontal velocity (Hitstop = 0, Combat Lunge/Dodge overrides locomotion, Block slows down)
        vge::Vec3 desiredVel{};
        bool allowJump = input.jumpPressed;
        if (m_combat.player.hitstopTimer > 0.0f) {
            desiredVel = {};
            allowJump = false;
        } else if (m_combat.player.isBusy()) {
            desiredVel = m_combat.player.combatVelocity;
            allowJump = false;
        } else if (moveLen > 0.01f) {
            float spd = input.walkMode ? m_player.walkSpeed : m_player.runSpeed;
            if (m_combat.player.state == vge::CombatState::Block) spd *= 0.45f;
            else if (input.backward && !input.forward) spd = std::min(spd, m_player.backwardSpeed);
            desiredVel = normMoveDir * spd;
        }

        if (m_useJoltCharacter) {
            const auto physState = m_physics.updateCharacter(
                dt, desiredVel, allowJump, m_player.jumpSpeed, m_player.gravity, m_player.stepHeight
            );
            m_player.position = physState.position;
            m_player.verticalVelocity = physState.velocity.y;
            m_player.grounded = physState.grounded;

            if (m_player.position.y < m_worldBounds.min.y - 25.0f) {
                m_player.position = m_collision.safeSpawnPoint();
                m_physics.setCharacterPosition(m_player.position);
                m_player.grounded = true;
            }
        } else {
            m_player.update(dt, input, m_collision);
            m_physics.setCharacterPosition(m_player.position);
        }

        // Map Combat + Locomotion into player skeletal animation state
        if (m_combat.player.isAttacking()) {
            m_player.state = vge::CharacterLocomotionState::Attack;
        } else if (!m_player.grounded) {
            m_player.state = vge::CharacterLocomotionState::Jump;
        } else if (m_combat.player.state == vge::CombatState::Dodge) {
            m_player.state = vge::CharacterLocomotionState::Run;
        } else if (moveLen > 0.01f) {
            m_player.state = (input.walkMode || m_combat.player.state == vge::CombatState::Block || (input.backward && !input.forward))
                ? vge::CharacterLocomotionState::Walk : vge::CharacterLocomotionState::Run;
        } else {
            m_player.state = vge::CharacterLocomotionState::Idle;
        }

        // Feed active sweeping weapon blades into GPU HDR Ribbon Trails!
        if (m_combat.player.currentBlade.active) {
            const auto& b = m_combat.player.currentBlade;
            m_vfx.playerTrail.pushSample(b.base, b.tip, b.color);
        }
        for (std::size_t i = 0; i < m_combat.enemies.size(); ++i) {
            const auto& e = m_combat.enemies[i];
            if (e.currentBlade.active) {
                m_vfx.pushEnemyTrailSample(i, e.currentBlade.base, e.currentBlade.tip, e.currentBlade.color);
            }
        }

        // Dispatch Combat Feedback Events -> 3D Audio (pitch jitter), GPU Sparks, Impact Flash Light, & Jolt Crate Smash!
        processCombatEvents();

        // Sync Enemy ECS Entities (Transform + Skeletal Animations + Hitstop Freeze + Dead Tip-Over)
        syncEnemyEntities();

        // 3D Spatial Sound Effects: Jump, Land, & Footstep cadence
        if (wasGrounded && !m_player.grounded && allowJump) {
            m_audio.playSfx3D(m_sfxJump, m_player.position, 0.72f);
        } else if (!wasGrounded && m_player.grounded) {
            m_audio.playSfx3D(m_sfxLand, m_player.position, 0.80f);
            m_footstepTimer = 0.20f;
        }

        if (m_player.grounded && !m_combat.player.isBusy() &&
            (m_player.state == vge::CharacterLocomotionState::Run || m_player.state == vge::CharacterLocomotionState::Walk)) {
            m_footstepTimer -= dt;
            if (m_footstepTimer <= 0.0f) {
                m_audio.playSfx3D(m_sfxFootstep, m_player.position, 0.54f, 2.0f, 30.0f, combatPitchJitter());
                m_footstepTimer = (m_player.state == vge::CharacterLocomotionState::Run) ? 0.34f : 0.54f;
            }
        } else {
            m_footstepTimer = 0.08f;
        }

        if (!leftDown && !rightDown && !lockedTarget) {
            m_orbitYawDeg += (m_player.yawDeg - prevPlayerYaw);
        }
        syncPlayerEntityTransform();

        if (m_autoLocomotionAnim && m_scene.isValid(m_activeCharRoot)) {
            if (auto* anim = m_scene.tryGetAnimator(m_activeCharRoot)) {
                // Freeze hero skeletal animation cleanly during Hitstop!
                if (m_combat.player.hitstopTimer > 0.0f) {
                    anim->playbackSpeed = 0.0f;
                } else if (m_combat.player.state == vge::CombatState::AttackLight2) {
                    anim->playbackSpeed = 1.35f;
                } else if (m_combat.player.state == vge::CombatState::AttackLight3 || m_combat.player.state == vge::CombatState::AttackHeavy) {
                    anim->playbackSpeed = 1.15f;
                } else if (m_combat.player.state == vge::CombatState::Dodge) {
                    anim->playbackSpeed = 1.85f;
                } else if (m_combat.player.state == vge::CombatState::Block) {
                    anim->playbackSpeed = 0.35f;
                } else {
                    anim->playbackSpeed = 1.0f;
                }
                if (anim->skeleton != vge::kInvalidSkeletonId) {
                    const auto& skel = m_assets->skeleton(anim->skeleton);
                    if (const auto clip = vge::CharacterController::findClipForState(skel, m_player.state)) {
                        anim->playClip(*clip, m_combat.player.isAttacking() ? 0.08f : m_crossFadeSec);
                    }
                }
            }
        }
    }

    void processCombatEvents() {
        const float yr = vge::radians(m_player.yawDeg);
        const vge::Vec3 playerFwd{std::sin(yr), 0.0f, std::cos(yr)};
        for (const auto& ev : m_combat.frameEvents) {
            const float pitch = combatPitchJitter();
            switch (ev.kind) {
                case vge::CombatEventKind::PlayerSwingLight:
                    m_audio.playSfx3D(m_sfxWhooshLight, ev.position, 0.78f, 2.0f, 32.0f, pitch);
                    applyMeleeShockwaveToProps(m_player.position + vge::Vec3{0, 1.0f, 0}, playerFwd, 2.8f, 55.0f);
                    break;
                case vge::CombatEventKind::PlayerSwingHeavy:
                    m_audio.playSfx3D(m_sfxWhooshHeavy, ev.position, 0.88f, 2.0f, 36.0f, pitch * 0.94f);
                    applyMeleeShockwaveToProps(m_player.position + vge::Vec3{0, 1.0f, 0}, playerFwd, 3.4f, 115.0f);
                    break;
                case vge::CombatEventKind::PlayerDodge:
                    m_audio.playSfx3D(m_sfxDodge, ev.position, 0.72f, 2.0f, 28.0f, pitch);
                    m_vfx.spawnDodgeStreak(ev.position, ev.direction);
                    break;
                case vge::CombatEventKind::HitLight:
                    m_audio.playSfx3D(m_sfxHitLight, ev.position, 0.90f, 2.0f, 38.0f, pitch);
                    m_vfx.spawnHitSparks(ev.position, ev.direction * -1.0f, 20, {3.8f, 2.1f, 0.55f, 1.0f}, 7.2f, 0.14f);
                    triggerImpactLight(ev.position, {1.0f, 0.72f, 0.28f}, 18.0f, 0.09f);
                    break;
                case vge::CombatEventKind::HitHeavy:
                    m_audio.playSfx3D(m_sfxHitHeavy, ev.position, 0.96f, 2.0f, 44.0f, pitch * 0.96f);
                    m_vfx.spawnHitSparks(ev.position, ev.direction * -1.0f, 36, {4.6f, 1.35f, 0.35f, 1.0f}, 9.2f, 0.18f);
                    triggerImpactLight(ev.position, {1.0f, 0.45f, 0.18f}, 28.0f, 0.14f);
                    break;
                case vge::CombatEventKind::HitCrit:
                    m_audio.playSfx3D(m_sfxHitHeavy, ev.position, 1.00f, 2.0f, 48.0f, 1.12f);
                    m_audio.playSfx3D(m_sfxParry, ev.position, 0.65f, 2.0f, 44.0f, 0.85f);
                    m_vfx.spawnHitSparks(ev.position, ev.direction * -1.0f, 46, {1.2f, 3.2f, 5.4f, 1.0f}, 10.5f, 0.20f);
                    triggerImpactLight(ev.position, {0.35f, 0.82f, 1.0f}, 36.0f, 0.18f);
                    break;
                case vge::CombatEventKind::Parry:
                    m_audio.playSfx3D(m_sfxParry, ev.position, 1.00f, 2.0f, 48.0f, 1.0f + (pitch - 1.0f) * 0.4f);
                    m_vfx.spawnParryBurst(ev.position);
                    triggerImpactLight(ev.position, {1.0f, 0.92f, 0.42f}, 44.0f, 0.22f);
                    break;
                case vge::CombatEventKind::Block:
                    m_audio.playSfx3D(m_sfxParry, ev.position, 0.72f, 2.0f, 35.0f, 0.72f);
                    m_vfx.spawnHitSparks(ev.position, ev.direction * -1.0f, 16, {2.8f, 3.2f, 4.2f, 1.0f}, 6.0f, 0.13f);
                    break;
                case vge::CombatEventKind::EnemyWindup:
                    m_audio.playSfx3D(m_sfxChime, ev.position, 0.45f, 2.0f, 32.0f, 1.68f);
                    m_vfx.spawnWindupGlint(ev.position);
                    break;
                case vge::CombatEventKind::EnemyDefeated:
                    m_audio.playSfx3D(m_sfxHitHeavy, ev.position, 0.98f, 2.0f, 45.0f, 0.72f);
                    m_vfx.spawnHitSparks(ev.position, {0, 1, 0}, 52, {5.0f, 1.1f, 0.25f, 1.0f}, 9.5f, 0.21f);
                    triggerImpactLight(ev.position, {1.0f, 0.28f, 0.14f}, 38.0f, 0.24f);
                    break;
                case vge::CombatEventKind::PlayerHit:
                    m_audio.playSfx3D(m_sfxHitLight, ev.position, 0.92f, 2.0f, 36.0f, 0.78f);
                    m_vfx.spawnHitSparks(ev.position, ev.direction * -1.0f, 24, {4.5f, 0.45f, 0.35f, 1.0f}, 6.8f, 0.15f);
                    break;
            }
        }
    }

    void syncEnemyEntities() {
        for (const auto& e : m_combat.enemies) {
            const vge::Entity ent{e.entityId};
            if (!m_scene.isValid(ent)) continue;
            auto& tr = m_scene.transform(ent);
            tr.position = e.position;

            // Visual body tilt on HitStun / Stagger / Windup / Dead collapse!
            float pitchTilt = 0.0f;
            float rollTilt  = 0.0f;
            if (!e.isAlive()) {
                const float fall = std::clamp(e.stateTimer * 3.2f, 0.0f, 1.0f);
                pitchTilt = -88.0f * fall;
                tr.position.y += 0.28f * fall;
            } else if (e.aiState == vge::EnemyAiState::Staggered) {
                pitchTilt = -18.0f + std::sin(e.stateTimer * 12.0f) * 5.0f;
            } else if (e.aiState == vge::EnemyAiState::HitStun) {
                pitchTilt = -16.0f * (1.0f - std::clamp(e.stateTimer / 0.36f, 0.0f, 1.0f));
            } else if (e.aiState == vge::EnemyAiState::Windup) {
                pitchTilt = 10.0f;
                rollTilt = std::sin(e.stateTimer * 28.0f) * 3.5f;
            }
            tr.rotationDeg = {pitchTilt, e.yawDeg, rollTilt};

            if (auto* anim = m_scene.tryGetAnimator(ent)) {
                if (!e.isAlive() || e.hitstopTimer > 0.0f) {
                    anim->playbackSpeed = 0.0f;
                } else if (e.aiState == vge::EnemyAiState::Windup) {
                    anim->playbackSpeed = 0.35f;
                } else if (e.aiState == vge::EnemyAiState::Attack) {
                    anim->playbackSpeed = 1.65f;
                } else if (e.aiState == vge::EnemyAiState::Staggered) {
                    anim->playbackSpeed = 0.25f;
                } else {
                    anim->playbackSpeed = 1.0f;
                }

                if (anim->skeleton != vge::kInvalidSkeletonId && e.isAlive()) {
                    const auto& skel = m_assets->skeleton(anim->skeleton);
                    vge::CharacterLocomotionState loco = vge::CharacterLocomotionState::Idle;
                    if (e.aiState == vge::EnemyAiState::Chase) loco = vge::CharacterLocomotionState::Run;
                    else if (e.aiState == vge::EnemyAiState::Strafe) loco = vge::CharacterLocomotionState::Walk;
                    else if (e.aiState == vge::EnemyAiState::Attack || e.aiState == vge::EnemyAiState::Windup) loco = vge::CharacterLocomotionState::Attack;
                    if (const auto clip = vge::CharacterController::findClipForState(skel, loco)) {
                        anim->playClip(*clip, 0.14f);
                    }
                }
            }
        }
    }

    void updateFreeFlyMode(float dt) {
        const bool mouseBlocked = m_imgui->wantCaptureMouse() || m_gizmoInteracting;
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
        const vge::Vec3 fwd = freeFlyForward();
        const vge::Vec3 right = vge::normalize(vge::cross(fwd, {0.0f, 1.0f, 0.0f}));
        const float speed = m_flySpeed * (window().isKeyDown(vge::Key::LeftShift) ? 4.0f : 1.0f);
        if (window().isKeyDown(vge::Key::W) || window().isKeyDown(vge::Key::Up))    m_flyPos += fwd * (speed * dt);
        if (window().isKeyDown(vge::Key::S) || window().isKeyDown(vge::Key::Down))  m_flyPos -= fwd * (speed * dt);
        if (window().isKeyDown(vge::Key::D) || window().isKeyDown(vge::Key::Right)) m_flyPos += right * (speed * dt);
        if (window().isKeyDown(vge::Key::A) || window().isKeyDown(vge::Key::Left))  m_flyPos -= right * (speed * dt);
        if (window().isKeyDown(vge::Key::E) || window().isKeyDown(vge::Key::Space)) m_flyPos.y += speed * dt;
        if (window().isKeyDown(vge::Key::Q))                                        m_flyPos.y -= speed * dt;
    }

    void updateOrbitStudioMode(float dt) {
        const bool mouseBlocked = m_imgui->wantCaptureMouse() || m_gizmoInteracting;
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
        }
    }

    vge::CameraData computeCameraData(float dt) {
        const float aspect = renderer().swapchain().aspectRatio();
        const float dynamicFov = std::clamp(50.0f - m_combat.cameraJuice.fovKickDeg, 36.0f, 64.0f);
        const vge::Mat4 proj = vge::Mat4::perspectiveVulkan(vge::radians(dynamicFov), aspect, 0.15f, 3000.0f);

        if (m_cameraMode == CameraMode::FreeFlyWorld) {
            const vge::Vec3 fwd = freeFlyForward();
            return {.position = m_flyPos, .view = vge::Mat4::lookAt(m_flyPos, m_flyPos + fwd, {0.0f, 1.0f, 0.0f}), .proj = proj};
        }

        vge::Vec3 target = m_player.position + vge::Vec3{0.0f, 1.48f, 0.0f};
        // Frame locked enemy cinematically alongside player
        if (m_cameraMode == CameraMode::WowPlayCharacter) {
            if (const auto* le = m_combat.lockedEnemy()) {
                const vge::Vec3 enemyFocus = le->position + vge::Vec3{0.0f, 1.25f, 0.0f};
                target = target * 0.72f + enemyFocus * 0.28f;
            }
        }

        const float yawR = vge::radians(m_orbitYawDeg);
        const float pitchR = vge::radians(m_orbitPitchDeg);
        const vge::Vec3 camDir = vge::normalize({
            std::cos(pitchR) * std::sin(yawR),
            std::sin(pitchR),
            std::cos(pitchR) * std::cos(yawR),
        });

        // Camera Wall-Collision (防穿墙自动拉近) via Jolt BVH Raycast!
        float targetDist = m_thirdPersonDist;
        if (m_enableCameraCollision && m_cameraMode == CameraMode::WowPlayCharacter) {
            const auto rayHit = m_physics.raycast(target, camDir, m_thirdPersonDist, true);
            if (rayHit.hit) {
                targetDist = std::max(0.85f, rayHit.distance - 0.35f);
            }
        }
        if (dt > 0.0f) {
            if (targetDist < m_smoothedCamDist) {
                m_smoothedCamDist = targetDist;
            } else {
                m_smoothedCamDist += (targetDist - m_smoothedCamDist) * std::min(1.0f, dt * 8.0f);
            }
        }

        const vge::Vec3 shake = m_combat.cameraJuice.sampleShakeOffset();
        const vge::Vec3 eye = target + camDir * m_smoothedCamDist + shake;
        return {.position = eye, .view = vge::Mat4::lookAt(eye, target + shake * 0.5f, {0.0f, 1.0f, 0.0f}), .proj = proj};
    }

    // =========================================================================
    // Editor Panels (Toggleable with F1)
    // =========================================================================
    void drawEditorUI() {
        namespace ui = vge::ui;

        // ---- Left Panel: World, Physics, Scene IO, Character & Gizmo ----
        ui::setNextWindowPos(14.0f, 14.0f);
        ui::setNextWindowSize(355.0f, 860.0f);
        if (ui::beginWindow("VGE Engine Studio [F1 Hide]")) {
            static const std::vector<std::string> kModes{"WoW 3rd-Person Play", "Free-Fly (3000m)", "Studio Orbit"};
            int modeIdx = static_cast<int>(m_cameraMode);
            if (ui::combo("Mode [F2]", &modeIdx, kModes)) {
                m_cameraMode = static_cast<CameraMode>(modeIdx);
                if (m_cameraMode == CameraMode::FreeFlyWorld) {
                    m_flyPos = m_lastCameraEye;
                    m_flyYawDeg = m_orbitYawDeg + 180.0f;
                    m_flyPitchDeg = -m_orbitPitchDeg;
                }
            }
            if (!m_statusMsg.empty()) ui::textMuted(m_statusMsg);

            // 1. World, Terrain & Scene Serialization (.vgescene)
            if (ui::collapsingHeader("1. World & Scene JSON (.vgescene)")) {
                ui::inputText("World", m_worldPathInput);
                if (ui::button("Load Async")) scheduleAsyncWorldLoad(m_worldPathInput);
                ui::sameLine();
                if (ui::button("Stormwind")) loadStormwindPlazaDemo();
                ui::sameLine();
                if (ui::button("Studio")) loadStudioFloor();

                ui::checkbox("Append World", &m_appendWorldMode);
                ui::sameLine();
                if (ui::button("+Ground")) addOrUpdateGroundPlane(m_customGroundY);
                ui::sliderFloat("Ground Y", &m_customGroundY, m_worldBounds.min.y - 20.0f, m_worldBounds.max.y + 10.0f);

                ui::separator();
                ui::inputText("Scene File", m_sceneFilePath);
                if (ui::button("Save .vgescene")) saveCurrentScene(m_sceneFilePath);
                ui::sameLine();
                if (ui::button("Load .vgescene")) loadSavedScene(m_sceneFilePath);
            }

            // 2. Action Combat, Enemy AI & Hit-Feel Tuning
            if (ui::collapsingHeader("2. Action Combat, AI & Hit-Feel")) {
                std::uint32_t aliveEnemies = 0;
                for (const auto& e : m_combat.enemies) {
                    if (e.isAlive()) ++aliveEnemies;
                }
                ui::text(std::format("State: {} | Combo: {} | Enemies: {}/{}",
                    vge::combatStateName(m_combat.player.state), m_combat.player.comboCount, aliveEnemies, m_combat.enemies.size()));
                ui::textMuted(std::format("VFX: {} sparks | {} trail samples",
                    m_vfx.activeParticleCount(), m_vfx.playerTrail.sampleCount()));
                if (ui::button("Respawn Enemies")) spawnEnemyWave();
                ui::sameLine();
                if (ui::button("Heal Hero")) m_combat.player.resetFull();
                ui::sameLine();
                if (ui::button("Lock [Tab]")) (void)m_combat.toggleOrCycleLockOn(m_player.position);

                ui::checkbox("Training Dummies (Passive AI)", &m_combat.enemiesPassiveDummy);
                ui::checkbox("Hero God Mode", &m_combat.player.godMode);
                ui::sliderFloat("Hitstop Scale", &m_combat.cameraJuice.hitstopScale, 0.0f, 2.0f);
                ui::sliderFloat("Cam Shake Scale", &m_combat.cameraJuice.shakeScale, 0.0f, 2.0f);
            }

            // 3. Jolt Physics Props, Character & Camera Collision
            if (ui::collapsingHeader("3. Jolt Physics & Character", false)) {
                ui::textMuted(std::format("Jolt: {} static tris | {} dyn bodies | {} triggers",
                    m_physics.staticTriangleCount(), m_physics.dynamicBodyCount(), m_physics.triggerZones().size()));
                if (ui::button("+Crate [6]")) executeActionBarSlot(6);
                ui::sameLine();
                if (ui::button("+Ball")) {
                    const float yawR = vge::radians(m_player.yawDeg);
                    const vge::Vec3 fwd{std::sin(yawR), 0.0f, std::cos(yawR)};
                    spawnDynamicProp("sphere", m_player.position + fwd * 1.8f + vge::Vec3{0.0f, 1.7f, 0.0f}, fwd * 8.5f + vge::Vec3{0, 3.5f, 0});
                }
                ui::sameLine();
                if (ui::button("Clear Props")) clearSpawnedProps();

                ui::checkbox("Jolt CharacterVirtual (Push Crates)", &m_useJoltCharacter);
                ui::checkbox("Camera Wall-Collision", &m_enableCameraCollision);
                if (ui::button("Drop Under Cam [G]")) dropPlayerUnderCamera();

                ui::inputText("Char", m_charPathInput);
                if (ui::button("Load Char Async")) scheduleAsyncCharacterLoad(m_charPathInput);
                ui::sameLine();
                if (ui::button("HeroKnight")) loadCharacterFromPath(m_assetDir / "wow_demo" / "HeroKnight.m2", 1.0f);
                if (ui::sliderFloat("Facing Offset", &m_player.modelYawOffsetDeg, -180.0f, 180.0f)) {
                    syncPlayerEntityTransform();
                }
                if (ui::button("Flip Facing 180")) {
                    m_player.modelYawOffsetDeg += 180.0f;
                    if (m_player.modelYawOffsetDeg > 180.0f) m_player.modelYawOffsetDeg -= 360.0f;
                    syncPlayerEntityTransform();
                }
                ui::sameLine();
                ui::checkbox("Auto Locomotion Anims", &m_autoLocomotionAnim);
            }

            // 3. 3D Gizmo & Selected Entity Inspector
            if (ui::collapsingHeader("3. 3D Gizmo & Inspector (Click Viewport)")) {
                static const std::vector<std::string> kGizmoModes{"Translate (Move)", "Rotate", "Scale"};
                int gMode = static_cast<int>(m_gizmoState.mode);
                if (ui::combo("Gizmo Mode", &gMode, kGizmoModes)) {
                    m_gizmoState.mode = static_cast<vge::GizmoMode>(gMode);
                }
                if (m_scene.isValid(m_selectedEntity)) {
                    ui::text(std::format("Selected: {}", m_scene.tag(m_selectedEntity).name));
                    auto& tr = m_scene.transform(m_selectedEntity);
                    bool moved = ui::dragFloat3("Pos", &tr.position.x, 0.05f);
                    ui::dragFloat3("Rot", &tr.rotationDeg.x, 1.0f);
                    ui::dragFloat3("Scale", &tr.scale.x, 0.02f);
                    if (moved) {
                        if (m_selectedEntity == m_activeCharRoot) {
                            m_player.position = tr.position;
                            m_physics.setCharacterPosition(tr.position);
                        } else if (const auto* rb = m_scene.tryGetRigidBody(m_selectedEntity)) {
                            m_physics.setBodyPosition(rb->bodyId, tr.position);
                        }
                    }
                } else {
                    ui::textMuted("Left-click a crate, ball, or hero in 3D view.");
                }
            }

            // 4. Audio Engine (miniaudio 2D BGM + 3D SFX)
            if (ui::collapsingHeader("4. Audio Engine (miniaudio 3D)")) {
                ui::textMuted(std::format("Status: {} | Active Voices: {}",
                    m_audio.isReady() ? "Ready" : "Silent", m_audio.activeVoiceCount()));
                bool muted = m_audio.isMuted();
                if (ui::checkbox("Mute Audio", &muted)) m_audio.setMuted(muted);
                float mv = m_audio.masterVolume();
                if (ui::sliderFloat("Master Vol", &mv, 0.0f, 1.5f)) m_audio.setMasterVolume(mv);
                if (ui::sliderFloat("BGM Vol", &m_bgmVolume, 0.0f, 1.0f)) m_audio.setBgmVolume(m_bgmVolume);
                if (ui::button("Play BGM")) (void)m_audio.playBgm(m_bgmPath, m_bgmVolume, true);
                ui::sameLine();
                if (ui::button("Stop BGM")) m_audio.stopBgm();
                ui::sameLine();
                if (ui::button("Test Chime")) m_audio.playSfx2D(m_sfxChime, 0.7f);
            }

            // 5. Character Geosets (collapsed by default to keep panel compact)
            if (m_scene.isValid(m_activeCharRoot)) {
                const auto geosets = m_scene.wowGeosetsOf(m_activeCharRoot);
                if (!geosets.empty() && ui::collapsingHeader("5. Character Geosets", false)) {
                    for (const auto g : geosets) {
                        const auto* geo = m_scene.tryGetWowGeoset(g);
                        auto* mr = m_scene.tryGetMeshRenderer(g);
                        if (!geo || !mr) continue;
                        ui::pushId(static_cast<int>(g.id));
                        ui::checkbox(std::format("[{:04d}] {}", geo->geosetId, geo->groupName).c_str(), &mr->visible);
                        ui::popId();
                    }
                }
            }
        }
        ui::endWindow();

        // ---- Right Panel: Render, Culling, JobSystem & VMA Monitor ----
        const auto ext = renderer().swapchain().extent();
        ui::setNextWindowPos(static_cast<float>(ext.width > 340 ? ext.width - 334 : 390), 14.0f);
        ui::setNextWindowSize(320.0f, 520.0f);
        if (ui::beginWindow("VGE Render, Jobs & VMA Monitor")) {
            const float fps = m_lastDt > 1e-5f ? 1.0f / m_lastDt : 0.0f;
            ui::text(std::format("FPS: {:.1f}  ({:.2f} ms)", fps, m_lastDt * 1000.0f));
            ui::textMuted(context().deviceProperties().deviceName.data());
            ui::plotLines("Frame ms", m_frameTimes, 0.0f, 33.3f, 36.0f);

            if (ui::collapsingHeader("VMA, Culling & JobSystem")) {
                const auto st = allocator().stats();
                ui::text(std::format("Draws: {} | Culled: {}", m_pbrRenderer->lastDrawnMeshes(), m_pbrRenderer->lastCulledMeshes()));
                ui::text(std::format("VMA: {} allocs ({:.2f} MB)", st.allocationCount, static_cast<double>(st.usedBytes) / (1024.0 * 1024.0)));
                ui::textMuted(std::format("Workers: {} threads | Pending Jobs: {}", m_jobs.workerCount(), m_jobs.pendingJobCount()));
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
                ui::checkbox("Shadows (2048 PCF)", &s.enableShadows);
                ui::checkbox("Atmospheric Fog", &s.enableFog);
                ui::checkbox("ACES ToneMap", &s.enableToneMapping);
                if (m_pbrRenderer->supportsWireframe()) ui::checkbox("Wireframe", &s.wireframe);
                ui::sliderFloat("Shadow Radius", &s.shadowRadius, 8.0f, 200.0f);
                ui::sliderFloat("Fog Density", &s.fogDensity, 0.0f, 0.025f);
                ui::sliderFloat("Exposure", &s.exposure, 0.2f, 3.0f);
                ui::sliderFloat("Sun Azimuth", &s.sunAzimuthDeg, -180.0f, 180.0f);
                ui::sliderFloat("Sun Elevation", &s.sunElevationDeg, 10.0f, 88.0f);
            }
        }
        ui::endWindow();
    }

    std::filesystem::path m_shaderDir;
    std::filesystem::path m_assetDir;

    std::unique_ptr<vge::AssetManager> m_assets;
    std::unique_ptr<vge::PbrRenderer> m_pbrRenderer;
    std::unique_ptr<vge::ImGuiLayer> m_imgui;

    vge::JobSystem m_jobs;
    vge::AudioEngine m_audio;
    vge::PhysicsWorld m_physics;
    vge::CollisionWorld m_collision{4.0f};
    vge::CharacterController m_player{};
    vge::CombatSystem m_combat;
    vge::CombatVfxSystem m_vfx;
    std::vector<vge::VfxVertex> m_vfxVertices;
    vge::Scene m_scene;
    vge::Entity m_impactLightEntity = vge::kNullEntity;
    float m_impactLightTimer = 0.0f;
    float m_impactLightMaxDur = 0.12f;
    float m_impactLightPeak = 20.0f;

    vge::MeshId m_crateMesh = vge::kInvalidAssetId;
    vge::MeshId m_sphereMesh = vge::kInvalidAssetId;
    vge::MaterialId m_crateMat = vge::kInvalidAssetId;
    vge::MaterialId m_ballMat = vge::kInvalidAssetId;

    std::vector<vge::Entity> m_worldRoots;
    std::vector<vge::Entity> m_propEntities;
    vge::Entity m_customGroundEntity = vge::kNullEntity;
    vge::Entity m_activeCharRoot = vge::kNullEntity;
    vge::Entity m_selectedEntity = vge::kNullEntity;
    std::uint32_t m_propCounter = 0;

    vge::AABB m_worldBounds{};
    vge::Vec3 m_worldAppliedOffset{};
    bool m_hasWorldOffset = false;
    bool m_appendWorldMode = false;
    float m_customGroundY = 0.0f;
    std::string m_worldName = "Stormwind Trade District";
    std::string m_currentWorldKind = "stormwind_demo";
    std::string m_currentWorldPath;
    std::string m_currentCharPath;
    std::string m_sceneFilePath = "saved_scene.vgescene";

    // Audio paths & HUD state
    std::filesystem::path m_sfxFootstep, m_sfxJump, m_sfxLand, m_sfxAttack, m_sfxChime, m_bgmPath;
    std::filesystem::path m_sfxWhooshLight, m_sfxWhooshHeavy, m_sfxHitLight, m_sfxHitHeavy, m_sfxParry, m_sfxDodge;
    float m_bgmVolume = 0.28f;
    float m_footstepTimer = 0.0f;
    std::string m_currentZoneName = "Stormwind Trade District";
    std::string m_discoveryBanner;
    float m_discoveryBannerAlpha = 0.0f;

    // Camera, Gizmo & Picking state
    CameraMode m_cameraMode = CameraMode::WowPlayCharacter;
    bool m_showEditorPanels = true;
    bool m_useJoltCharacter = true;
    bool m_enableCameraCollision = true;
    float m_orbitYawDeg = 0.0f;
    float m_orbitPitchDeg = 18.0f;
    float m_thirdPersonDist = 6.2f;
    float m_smoothedCamDist = 6.2f;

    vge::Vec3 m_flyPos{0.0f, 12.0f, 22.0f};
    float m_flyYawDeg = 180.0f;
    float m_flyPitchDeg = -18.0f;
    float m_flySpeed = 24.0f;
    vge::Vec3 m_lastCameraEye{0.0f, 5.0f, 12.0f};

    vge::GizmoState m_gizmoState{};
    bool m_gizmoInteracting = false;
    bool m_mouseDragging = false;
    double m_lastMouseX = 0.0, m_lastMouseY = 0.0;
    bool m_pickMouseDown = false;
    bool m_pickCandidate = false;
    double m_pickPressX = 0.0, m_pickPressY = 0.0;

    bool m_prevSpaceDown = false, m_prevLightDown = false, m_prevHeavyDown = false, m_prevDodgeDown = false;
    bool m_prevGDown = false, m_prevTabDown = false, m_prevF1Down = false, m_prevF2Down = false;
    bool m_actionJumpRequested = false, m_actionLightRequested = false, m_actionHeavyRequested = false, m_actionDodgeRequested = false;
    float m_actionParryPulseTimer = 0.0f;
    std::array<bool, 6> m_prevKey{};

    std::string m_worldPathInput;
    std::string m_charPathInput;
    std::string m_skinPathInput;
    std::string m_statusMsg;
    bool m_autoLocomotionAnim = true;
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
