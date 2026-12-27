import std;
import vulkan;
import vge;

namespace {

std::string toLowerCopy(std::string s) {
    std::ranges::transform(s, s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

enum class CameraMode : int {
    WowPlayCharacter = 0, // Third-person Wuxia action cam + Jolt CharacterVirtual + Wall Collision
    FreeFlyWorld     = 1, // Free-flying world explorer (3000m)
    StudioOrbit      = 2, // Turntable orbit around active character
};

enum class EquippedWeaponKind : int {
    None          = 0,
    RuyiStaff     = 1,
    XuanYuanBlade = 2,
    CustomFile    = 3,
};

enum class ConsoleLogLevel : int {
    Info  = 0,
    Warn  = 1,
    Error = 2,
};

struct ConsoleLogEntry {
    std::string timestamp;
    ConsoleLogLevel level = ConsoleLogLevel::Info;
    std::string message;
};

class WuxiaEngineApp final : public vge::Application {
public:
    WuxiaEngineApp(std::filesystem::path shaderDir, std::filesystem::path assetDir)
        : vge::Application(vge::AppConfig{
            .window = {
                .title = "VGE 2.4 引擎 | 无缝大世界 · 坐骑飞行 · 拟真水体 · 室内建筑 · HDR全局光影",
                .width = 1600,
                .height = 960,
            },
            .context = {
                .appName = "VGE 2.0 Wuxia AAA Engine",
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

        // Apply Black Wind Dusk mood + Cinematic Epic quality right on boot!
        m_pbrRenderer->settings().applyQualityPreset(0);
        m_pbrRenderer->settings().applyMoodPreset(0);

        // Reusable prop meshes & materials
        m_crateMesh  = m_assets->createCubeMesh("PhysicsCrate");
        m_sphereMesh = m_assets->createSphereMesh("PhysicsSphere", 28, 20, 0.42f);
        const auto woodTex  = m_assets->createNoiseTexture(128, {118, 82, 48}, {154, 112, 68}, 901u, true);
        const auto bevelNrm = m_assets->createBevelNormalTexture(128, 32);
        m_crateMat = m_assets->createMaterial("Crate_LacquerWood", {
            .baseColorFactor = {0.95f, 0.88f, 0.78f, 1.0f},
            .metallicFactor = 0.08f, .roughnessFactor = 0.52f, .normalScale = 0.85f,
            .clearcoatFactor = 0.25f, .clearcoatRoughness = 0.28f,
        }, woodTex, bevelNrm);
        m_ballMat = m_assets->createMaterial("Orb_ImperialGold", {
            .baseColorFactor = {0.98f, 0.78f, 0.26f, 1.0f},
            .metallicFactor = 0.94f, .roughnessFactor = 0.16f,
            .clearcoatFactor = 0.5f, .clearcoatRoughness = 0.10f,
        });

        // Pre-build procedural Wuxia weapons (Hero, Boss, Temple Guards)
        m_ruyiStaffWeapon  = vge::createRuyiStaffAsset(*m_assets);
        m_xuanYuanWeapon   = vge::createWuxiaBladeAsset(*m_assets);
        m_bossGlaiveWeapon = vge::createBossCrescentGlaiveAsset(*m_assets);
        m_guardSpearWeapon = vge::createGuardSpearAsset(*m_assets);

        // Load audio assets via miniaudio
        const auto audioDir = m_assetDir / "audio";
        m_sfxFootstep    = audioDir / "footstep.wav";
        m_sfxJump        = audioDir / "jump.wav";
        m_sfxLand        = audioDir / "land.wav";
        m_sfxChime       = audioDir / "zone_chime.wav";
        m_sfxWhooshLight = audioDir / "whoosh_light.wav";
        m_sfxWhooshHeavy = audioDir / "whoosh_heavy.wav";
        m_sfxHitLight    = audioDir / "hit_flesh.wav";
        m_sfxHitHeavy    = audioDir / "hit_heavy.wav";
        m_sfxParry       = audioDir / "parry_clang.wav";
        m_sfxDodge       = audioDir / "dodge_dash.wav";
        m_sfxImmobilize  = audioDir / "spell_immobilize.wav";
        m_sfxRockSolid   = audioDir / "spell_rocksolid.wav";
        m_sfxCloudStep   = audioDir / "spell_cloudstep.wav";
        m_sfxGourdHeal   = audioDir / "gourd_heal.wav";
        m_sfxPerfDodge   = audioDir / "perfect_dodge.wav";
        m_bgmPath        = audioDir / "bgm_stormwind.wav";
        (void)m_audio.playBgm(m_bgmPath, m_bgmVolume, true);

        // Register & scan asset roots for the Resource Manager
        m_resources.addRoot("项目资源", m_assetDir);
        if (const char* homeEnv = std::getenv("HOME"); homeEnv && *homeEnv) {
            const std::filesystem::path wowExportDir = std::filesystem::path(homeEnv) / "wow.export";
            std::error_code ec;
            if (std::filesystem::exists(wowExportDir, ec) && !ec) {
                m_resources.addRoot("魔兽导出", wowExportDir);
            }
        }
        m_resources.scanAllRoots();
        for (const auto& ap : std::array<const std::filesystem::path*, 16>{
                 &m_sfxFootstep, &m_sfxJump, &m_sfxLand, &m_sfxChime,
                 &m_sfxWhooshLight, &m_sfxWhooshHeavy, &m_sfxHitLight, &m_sfxHitHeavy,
                 &m_sfxParry, &m_sfxDodge, &m_sfxImmobilize, &m_sfxRockSolid,
                 &m_sfxCloudStep, &m_sfxGourdHeal, &m_sfxPerfDodge, &m_bgmPath}) {
            std::error_code ec;
            if (!ap->empty() && std::filesystem::exists(*ap, ec) && !ec) {
                m_resources.markLoaded(*ap);
            }
        }

        // Dynamic combat impact flash point light
        m_impactLightEntity = m_scene.createEntity("CombatImpactLight");
        m_scene.addLight(m_impactLightEntity, {
            .type = vge::LightType::Point,
            .color = {1.0f, 0.78f, 0.32f},
            .intensity = 0.0f,
            .range = 12.0f,
            .enabled = false,
        });

        // Drag & drop ANY world, character, weapon, scene, texture, or audio from Finder
        window().setFileDropCallback([this](const std::vector<std::filesystem::path>& paths) {
            for (const auto& p : paths) handleDroppedFile(p);
        });

        // Boot straight into VGE 2.3 Seamless Open World (Castle + Cave + Dungeon + Swimming Lake + Mounts!)
        loadSeamlessOpenWorld();

        // Boot with Blood Elf Female HD (bloodelffemale_hd.glb) as default hero, fallback to Destined One!
        m_charPathInput = kDefaultBloodElfPath;
        m_skinPathInput = (m_assetDir / "wow_demo" / "HeroHordeAlt.blp").string();
        m_equippedWeaponKind = EquippedWeaponKind::RuyiStaff;
        if (!loadBloodElfHero()) {
            equipWeapon(EquippedWeaponKind::RuyiStaff);
        }

        // Spawn destructible-looking Jolt Physics crates near the Starting Highlands Plaza
        spawnDynamicProp("crate", {-4.2f, 4.8f, 4.8f}, {});
        spawnDynamicProp("crate", {-4.2f, 5.7f, 4.8f}, {});
        spawnDynamicProp("sphere", {4.4f, 5.6f, 5.2f}, {});

        // Spawn Open-World Bosses (Castle Courtyard + Crypt Vault!)
        spawnOpenWorldBosses();

        std::println("[VGE 2.3] Ready! [M]=War Steed | [V]=Sky Dragon | [Space/Ctrl]=Fly/Dive | [J/K/L/C]=Combat | [1-4]=Spells | [F1]=Studio");
        pushLog("VGE 2.4 引擎就绪：五区 UE5/Unity 布局已启动（按 F1 切换纯净游玩）", ConsoleLogLevel::Info);
    }

    void onUpdate(float rawDt) override {
        m_lastDt = rawDt;
        m_frameTimes[m_frameTimeIdx] = rawDt * 1000.0f;
        m_frameTimeIdx = (m_frameTimeIdx + 1) % m_frameTimes.size();

        m_jobs.pumpMainThread(4);
        m_audio.update();

        m_hotReloadCheckTimer += rawDt;
        if (m_hotReloadCheckTimer >= 2.0f) {
            m_hotReloadCheckTimer = 0.0f;
            const auto modIds = m_resources.detectModifiedAssets();
            if (!modIds.empty()) {
                pushLog(std::format("检测到 {} 个已加载资源在磁盘有更新（可在「内容浏览器」热重载）", modIds.size()),
                        ConsoleLogLevel::Warn);
            }
        }

        const bool kbBlocked = m_imgui->wantCaptureKeyboard();
        if (!kbBlocked && window().isKeyDown(vge::Key::Escape)) {
            window().requestClose();
        }

        // F1 toggles Pure Game HUD vs UE5/Unity Editor Layout
        const bool f1Down = window().isKeyDown(vge::Key::F1);
        if (f1Down && !m_prevF1Down) {
            m_showEditorPanels = !m_showEditorPanels;
            if (!m_showEditorPanels) m_editorPaused = false;
        }
        m_prevF1Down = f1Down;

        // F focuses camera on currently selected entity while in Editor mode
        const bool fDown = !kbBlocked && m_showEditorPanels && window().isKeyDown(vge::Key::F);
        if (fDown && !m_prevFDown && m_scene.isValid(m_selectedEntity)) {
            focusSelectedEntity();
        }
        m_prevFDown = fDown;

        // F2 switches camera mode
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

        // Tab / Middle-Mouse toggles Target Lock-On
        const bool tabDown = !kbBlocked && (window().isKeyDown(vge::Key::Tab) || window().isMouseButtonDown(vge::MouseButton::Middle));
        if (tabDown && !m_prevTabDown) {
            if (m_combat.toggleOrCycleLockOn(m_player.position)) {
                if (const auto* le = m_combat.lockedEnemy()) {
                    m_statusMsg = std::format("已锁定：{}", le->name);
                    m_audio.playSfx2D(m_sfxChime, 0.35f, 1.45f);
                }
            } else {
                m_statusMsg = "已解除锁定";
            }
        }
        m_prevTabDown = tabDown;

        // Z cycles Wuxia Stance (Smash / Pillar / Thrust)
        const bool zDown = !kbBlocked && window().isKeyDown(vge::Key::Z);
        if (zDown && !m_prevZDown) {
            m_combat.cycleStance();
            m_audio.playSfx2D(m_sfxChime, 0.40f, 1.2f);
        }
        m_prevZDown = zDown;

        // H rests at Keeper's Shrine when nearby
        const bool hDown = !kbBlocked && window().isKeyDown(vge::Key::H);
        if (hDown && !m_prevHDown && m_nearShrine) {
            m_combat.restAtShrine(m_player.position);
            spawnBossEncounter();
            processCombatEvents();
        }
        m_prevHDown = hDown;

        // G drops player under camera
        const bool gDown = !kbBlocked && window().isKeyDown(vge::Key::G);
        if (gDown && !m_prevGDown) dropPlayerUnderCamera();
        m_prevGDown = gDown;

        // M toggles Ground Mount (War Steed / 墨麒麟战马)
        const bool mDown = !kbBlocked && window().isKeyDown(vge::Key::M);
        if (mDown && !m_prevMDown) {
            const bool inWater = vge::findWaterSurfaceAt(m_waterVolumes, m_player.position).has_value()
                              && m_player.position.y < (*vge::findWaterSurfaceAt(m_waterVolumes, m_player.position) - 0.8f);
            if (m_traversal.toggleGroundMount(inWater)) {
                syncMountVisual();
                m_statusMsg = (m_traversal.mode == vge::TraversalMode::GroundMount)
                    ? "已召唤墨麒麟战马！[Shift] 疾驰 | [空格] 高跳"
                    : "已收起战马";
                m_audio.playSfx2D(m_sfxChime, 0.45f, 1.15f);
            } else {
                m_statusMsg = "游泳状态下无法召唤战马！";
            }
        }
        m_prevMDown = mDown;

        // V toggles Flying Mount (Celestial Sky Dragon / 苍穹应龙)
        const bool vDown = !kbBlocked && window().isKeyDown(vge::Key::V);
        if (vDown && !m_prevVDown) {
            const bool tightInterior = (m_traversal.activeInteriorKind == vge::InteriorKind::Cave ||
                                        m_traversal.activeInteriorKind == vge::InteriorKind::Dungeon);
            if (m_traversal.toggleFlyingMount(tightInterior)) {
                syncMountVisual();
                m_statusMsg = (m_traversal.mode == vge::TraversalMode::FlyingMount)
                    ? "已召唤苍穹应龙！[空格] 升空 | [Ctrl/X] 俯冲 | [Shift] 加速"
                    : "已收起应龙";
                m_audio.playSfx2D(m_sfxChime, 0.50f, 1.38f);
            } else {
                m_statusMsg = "洞穴、地宫或深水中无法召唤飞行坐骑！";
            }
        }
        m_prevVDown = vDown;

        // [1-6] Wuxia Spell & Utility Bar hotkeys
        if (!kbBlocked) {
            checkHotkey(window().isKeyDown(vge::Key::Key1), m_prevKey[0], 1);
            checkHotkey(window().isKeyDown(vge::Key::Key2), m_prevKey[1], 2);
            checkHotkey(window().isKeyDown(vge::Key::Key3), m_prevKey[2], 3);
            checkHotkey(window().isKeyDown(vge::Key::Key4), m_prevKey[3], 4);
            checkHotkey(window().isKeyDown(vge::Key::Key5), m_prevKey[4], 5);
            checkHotkey(window().isKeyDown(vge::Key::Key6), m_prevKey[5], 6);
        }

        // Pause / Single-Frame Step handling (PIE simulation control)
        const bool runSim = (!m_editorPaused) || m_stepOneFrame;
        const float simDt = m_stepOneFrame ? (1.0f / 60.0f) : rawDt;
        m_stepOneFrame = false;

        if (!runSim) {
            // While paused, still allow camera inspection in Free-Fly / Studio Orbit
            if (m_cameraMode == CameraMode::FreeFlyWorld) {
                updateFreeFlyMode(rawDt);
            } else if (m_cameraMode == CameraMode::StudioOrbit) {
                updateOrbitStudioMode(rawDt);
            }
            const vge::CameraData cam = computeCameraData(0.0f);
            const vge::Vec3 fwd = vge::normalize(
                (m_cameraMode == CameraMode::FreeFlyWorld)
                    ? freeFlyForward()
                    : (m_player.position + vge::Vec3{0, 1.45f, 0} - cam.position)
            );
            m_audio.updateListener(cam.position, fwd);
            return;
        }

        // Apply bullet-time slow motion (Perfect Dodge / See-Through!) to world simulation
        const float timeScale = m_combat.worldTimeScale();
        const float worldDt = simDt * timeScale;

        m_physics.step(worldDt);
        m_scene.syncRigidBodiesFromPhysics(m_physics);

        if (m_cameraMode == CameraMode::WowPlayCharacter) {
            updatePlayMode(simDt, worldDt);
        } else if (m_cameraMode == CameraMode::FreeFlyWorld) {
            updateFreeFlyMode(simDt);
        } else {
            updateOrbitStudioMode(simDt);
        }

        m_vfx.update(worldDt);
        updateDynamicTimeOfDay(simDt);
        updateAmbientTempleEmbers(worldDt);
        updateImpactLight(simDt);
        updateTriggerZones(simDt);

        m_scene.update(worldDt, m_assets.get());

        // Feed dynamic chromatic aberration pulse from combat into post-process renderer
        m_pbrRenderer->settings().dynamicChromaticBoost = m_combat.cameraJuice.chromaticPulse;

        const vge::CameraData cam = computeCameraData(simDt);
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
        auto [vpW, vpH] = vge::ui::displaySize();
        if (vpW <= 1.0f || vpH <= 1.0f) {
            auto [lw, lh] = window().logicalSize();
            vpW = lw;
            vpH = lh;
        }

        const vge::EditorLayoutRects layout = vge::computeEditorLayout({
            .displayWidth = vpW,
            .displayHeight = vpH,
            .editorActive = m_showEditorPanels,
            .showHierarchy = m_showHierarchy,
            .showInspector = m_showInspector,
            .showBottomDrawer = m_showBottomDrawer,
            .hierarchyWidth = m_hierarchyWidth,
            .inspectorWidth = m_inspectorWidth,
            .bottomHeight = m_bottomDrawerHeight,
        });

        // 3D Transform Gizmo when Editor Studio is open & entity selected
        m_gizmoInteracting = false;
        if (m_showEditorPanels && m_scene.isValid(m_selectedEntity)) {
            auto& tr = m_scene.transform(m_selectedEntity);
            const vge::Vec3 beforePos = tr.position;
            m_gizmoInteracting = vge::drawTransformGizmo3D(
                m_gizmoState, tr.position, tr.rotationDeg, tr.scale, cam, vpW, vpH
            );
            if (m_gizmoInteracting && vge::length(tr.position - beforePos) > 1e-5f) {
                if (m_selectedEntity == m_activeCharRoot) {
                    m_player.position = tr.position;
                    m_physics.setCharacterPosition(tr.position);
                } else if (const auto* rb = m_scene.tryGetRigidBody(m_selectedEntity)) {
                    m_physics.setBodyPosition(rb->bodyId, tr.position);
                }
            }
        }

        handleViewportPicking(cam, vpW, vpH);
        vge::drawCombatOverlay3D(m_combat, cam, vpW, vpH);

        const auto* boss = m_combat.activeBoss();
        const float calloutAlpha = (m_combat.calloutTimer > 0.0f)
            ? std::clamp(std::min(m_combat.calloutTimer * 2.5f, 1.0f), 0.0f, 1.0f)
            : 0.0f;

        const vge::WowHudState hudState{
            .characterName = m_scene.isValid(m_activeCharRoot) ? m_scene.tag(m_activeCharRoot).name : "天命人",
            .currentZone = m_currentZoneName,
            .discoveryBanner = m_discoveryBanner,
            .discoveryAlpha = m_discoveryBannerAlpha,
            .hpRatio = m_combat.player.hp / std::max(1.0f, m_combat.player.maxHp),
            .staminaRatio = m_combat.player.stamina / std::max(1.0f, m_combat.player.maxStamina),
            .manaRatio = m_combat.player.mana / std::max(1.0f, m_combat.player.maxMana),
            .poiseRatio = m_combat.player.poise / std::max(1.0f, m_combat.player.maxPoise),
            .focusPoints = m_combat.player.focusPoints,
            .gourdCharges = m_combat.player.gourdCharges,
            .maxGourdCharges = m_combat.player.maxGourdCharges,
            .cdImmobilize = m_combat.player.cdImmobilize,
            .cdRockSolid = m_combat.player.cdRockSolid,
            .cdCloudStep = m_combat.player.cdCloudStep,
            .stanceLabel = vge::stanceName(m_combat.player.stance),
            .cloudStepActive = m_combat.player.cloudStepTimer > 0.0f,
            .rockSolidActive = m_combat.player.isRockSolidActive(),
            .nearShrine = m_nearShrine,
            .bossName = boss ? boss->name : "",
            .bossHpRatio = boss ? (boss->hp / std::max(1.0f, boss->maxHp)) : 0.0f,
            .bossPoiseRatio = boss ? (boss->poise / std::max(1.0f, boss->maxPoise)) : 0.0f,
            .bossPhase = boss ? boss->bossPhase : 1,
            .calloutText = m_combat.calloutText,
            .calloutColor = m_combat.calloutColor,
            .calloutAlpha = calloutAlpha,
            .grounded = m_player.grounded,
            .editorPanelsVisible = m_showEditorPanels,
            .viewportRect = layout.viewport,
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
            .traversalLabel = vge::traversalModeName(m_traversal.mode),
            .speedMps = m_traversal.currentSpeedMps,
            .oxygenRatio = m_traversal.oxygen / std::max(1.0f, m_traversal.maxOxygen),
            .showOxygenBar = (m_traversal.mode == vge::TraversalMode::Swimming || m_traversal.oxygen < 99.5f),
            .interiorLabel = m_traversal.activeInteriorName.empty()
                ? std::string{}
                : vge::interiorKindName(m_traversal.activeInteriorKind),
            .chunkX = m_openWorld.currentChunkCoords().first,
            .chunkZ = m_openWorld.currentChunkCoords().second,
            .activeChunks = m_isOpenWorldActive ? static_cast<int>(m_openWorld.activeChunkCount()) : 0,
        };
        const int clickedAction = vge::drawWowGameplayHud(hudState, vpW, vpH);
        if (clickedAction > 0) executeActionBarSlot(clickedAction);

        if (m_showEditorPanels) {
            drawUe5StudioUI(layout);
        }

        // Dynamic CSM shadow atlas follows player or free-fly camera
        auto& s = m_pbrRenderer->settings();
        if (m_cameraMode == CameraMode::FreeFlyWorld) {
            s.shadowFocus = m_flyPos + freeFlyForward() * std::min(s.shadowRadius * 0.6f, 45.0f);
        } else {
            s.shadowFocus = m_player.position + vge::Vec3{0.0f, 1.0f, 0.0f};
        }

        // Build additive HDR combat VFX vertices (Weapon Ribbon Trails + Sparks + Shockwaves + Embers)
        const vge::Vec3 camRight{cam.view.at(0, 0), cam.view.at(1, 0), cam.view.at(2, 0)};
        const vge::Vec3 camUp{cam.view.at(0, 1), cam.view.at(1, 1), cam.view.at(2, 1)};
        m_vfx.buildVertices(camRight, camUp, m_vfxVertices);

        m_pbrRenderer->renderFrame(frame, m_scene, cam, m_imgui.get(), m_vfxVertices, elapsedTime());
    }

    void onResize(vk::Extent2D newExtent) override {
        if (m_pbrRenderer) m_pbrRenderer->onResize(newExtent);
    }

    void onShutdown() override {
        m_audio.stopBgm();
        m_imgui.reset();
        m_pbrRenderer.reset();
        m_assets.reset();
    }

private:
    // =========================================================================
    // Wuxia Spell Bar & Gameplay Actions
    // =========================================================================
    void checkHotkey(bool isDown, bool& prevDown, int slot) {
        if (isDown && !prevDown) executeActionBarSlot(slot);
        prevDown = isDown;
    }

    void executeActionBarSlot(int slot) {
        const float yawR = vge::radians(m_player.yawDeg);
        const vge::Vec3 fwd{std::sin(yawR), 0.0f, std::cos(yawR)};
        switch (slot) {
            case 1: // 定身法 (Immobilize)
                if (m_combat.castImmobilize(m_player.position)) processCombatEvents();
                break;
            case 2: // 铜头铁臂 (Rock Solid)
                if (m_combat.castRockSolid(m_player.position)) processCombatEvents();
                break;
            case 3: // 聚形散气 (Cloud Step)
                if (m_combat.castCloudStep(m_player.position, fwd)) processCombatEvents();
                break;
            case 4: // 玉液葫芦 (Gourd Heal)
                if (m_combat.drinkGourd(m_player.position)) processCombatEvents();
                break;
            case 5: // Cycle Wuxia Stance
                m_combat.cycleStance();
                m_audio.playSfx2D(m_sfxChime, 0.40f, 1.2f);
                break;
            case 6: // Toggle Lock-On
                (void)m_combat.toggleOrCycleLockOn(m_player.position);
                break;
            default:
                break;
        }
    }

    float combatPitchJitter() const noexcept {
        return 0.92f + 0.16f * std::fmod(elapsedTime() * 7.31f + static_cast<float>(m_combat.player.comboCount) * 0.29f, 1.0f);
    }

    void triggerImpactLight(const vge::Vec3& pos, const vge::Vec3& color, float intensity, float duration = 0.14f) {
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

    void updateAmbientTempleEmbers(float dt) {
        m_emberSpawnAccum += dt;
        if (m_emberSpawnAccum >= 0.09f) {
            m_emberSpawnAccum = 0.0f;
            static constexpr std::array<vge::Vec3, 4> kSources{{
                {-9.2f, 2.0f,  5.5f},
                { 9.2f, 2.0f,  5.5f},
                {-9.2f, 2.0f, -5.5f},
                { 9.2f, 2.0f, -5.5f},
            }};
            m_vfx.spawnAmbientEmber(kSources[m_emberIdx % kSources.size()]);
            ++m_emberIdx;
        }
        // Organic flickering brazier firelights dancing across wet courtyard flagstones & gold armor!
        const float t = elapsedTime();
        int bIdx = 0;
        for (const auto e : m_scene.entities()) {
            if (m_scene.tag(e).name == "TempleBrazierLight") {
                if (auto* l = m_scene.tryGetLight(e)) {
                    const float phase = static_cast<float>(bIdx++) * 1.73f;
                    l->intensity = 18.5f + 4.8f * std::sin(t * 7.3f + phase) + 2.4f * std::sin(t * 13.7f + phase * 2.1f);
                }
            }
        }
    }

    static constexpr const char* kDefaultBloodElfPath =
        "/Users/xminsky/wow.export/character/bloodelf/female/bloodelffemale_hd.glb";

    bool loadBloodElfHero() {
        const std::filesystem::path bloodElfPath(kDefaultBloodElfPath);
        std::error_code ec;
        if (std::filesystem::exists(bloodElfPath, ec) && !ec) {
            m_charPathInput = kDefaultBloodElfPath;
            loadCharacterFromPath(bloodElfPath, 1.0f);
            if (m_scene.isValid(m_activeCharRoot) && m_currentCharPath == kDefaultBloodElfPath) {
                m_scene.tag(m_activeCharRoot).name = "血精灵";
                pushLog("已载入默认角色：血精灵 (bloodelffemale_hd.glb)", ConsoleLogLevel::Info);
                return true;
            }
            pushLog("血精灵模型加载失败，已自动回退至天命人", ConsoleLogLevel::Warn);
        } else {
            pushLog(std::format("未找到血精灵模型「{}」，已自动回退至天命人", kDefaultBloodElfPath),
                    ConsoleLogLevel::Warn);
        }
        loadDestinedOneHero();
        return false;
    }

    void loadDestinedOneHero() {
        const auto hero = vge::createDestinedOneCharacter(*m_assets);
        if (m_scene.isValid(m_activeCharRoot)) m_scene.destroyEntity(m_activeCharRoot);
        m_activeCharRoot = m_scene.spawnGltf(hero, m_player.position, 1.0f);
        m_currentCharPath.clear();
        m_player.modelYawOffsetDeg = 0.0f;
        refreshBoneNameList();
        if (m_equippedWeaponKind != EquippedWeaponKind::None) equipWeapon(m_equippedWeaponKind, m_weaponPathInput);
        syncPlayerEntityTransform();
        m_statusMsg = "已载入天命人（26骨骼、18组动作、物理披风与翎羽）";
    }

    vge::Entity attachWeaponAssetToCharacter(vge::Entity charRoot, const vge::WuxiaWeaponAsset& wAsset, float scale = 1.0f) {
        std::uint32_t boneIdx = vge::wuxia_bone::HandR;
        if (const auto* anim = m_scene.tryGetAnimator(charRoot); anim && anim->skeleton != vge::kInvalidSkeletonId) {
            boneIdx = m_assets->skeleton(anim->skeleton).findHandBoneIndex(true);
        }
        const vge::Entity wRoot = m_scene.createEntity(wAsset.name);
        m_scene.addBoneAttachment(wRoot, {
            .targetCharacter = charRoot,
            .boneIndex = boneIdx,
            .localPosition = {0.0f, 0.0f, 0.0f},
            .localRotationDeg = {0.0f, 0.0f, 0.0f},
            .localScale = {scale, scale, scale},
            .enabled = true,
        });
        for (const auto& part : wAsset.parts) {
            const vge::Entity pe = m_scene.createEntity(part.name);
            auto& tr = m_scene.transform(pe);
            tr.parent = wRoot;
            tr.position = part.localPos;
            tr.rotationDeg = part.localRotDeg;
            tr.scale = part.localScale;
            m_scene.addMeshRenderer(pe, {.mesh = part.mesh, .material = part.material, .castShadow = true, .visible = true});
        }
        return wRoot;
    }

    // =========================================================================
    // Bone-Socket Weapon Attachment System
    // =========================================================================
    void destroyEquippedWeapon() {
        if (m_scene.isValid(m_weaponRoot)) {
            m_scene.destroyEntity(m_weaponRoot);
            m_weaponRoot = vge::kNullEntity;
        }
    }

    void refreshBoneNameList() {
        m_boneNames.clear();
        m_boneNames.push_back("(None)");
        if (!m_scene.isValid(m_activeCharRoot)) return;
        const auto* anim = m_scene.tryGetAnimator(m_activeCharRoot);
        if (!anim || anim->skeleton == vge::kInvalidSkeletonId) return;
        const auto& skel = m_assets->skeleton(anim->skeleton);
        m_boneNames.clear();
        for (std::uint32_t i = 0; i < static_cast<std::uint32_t>(skel.bones.size()); ++i) {
            m_boneNames.push_back(std::format("[{}] {}", i, skel.bones[i].name));
        }
    }

    void equipWeapon(EquippedWeaponKind kind, const std::filesystem::path& customPath = {}) {
        destroyEquippedWeapon();
        m_equippedWeaponKind = kind;
        if (kind == EquippedWeaponKind::None || !m_scene.isValid(m_activeCharRoot)) return;

        // Auto-detect right hand bone on the active character skeleton!
        std::uint32_t boneIdx = 0;
        if (const auto* anim = m_scene.tryGetAnimator(m_activeCharRoot); anim && anim->skeleton != vge::kInvalidSkeletonId) {
            boneIdx = m_assets->skeleton(anim->skeleton).findHandBoneIndex(true);
        }
        m_weaponBoneIndex = static_cast<int>(boneIdx);

        if (kind == EquippedWeaponKind::RuyiStaff || kind == EquippedWeaponKind::XuanYuanBlade) {
            const auto& wAsset = (kind == EquippedWeaponKind::RuyiStaff) ? m_ruyiStaffWeapon : m_xuanYuanWeapon;
            m_weaponRoot = m_scene.createEntity(wAsset.name);
            m_scene.addBoneAttachment(m_weaponRoot, {
                .targetCharacter = m_activeCharRoot,
                .boneIndex = boneIdx,
                .localPosition = m_weaponOffsetPos,
                .localRotationDeg = m_weaponOffsetRot,
                .localScale = {m_weaponScale, m_weaponScale, m_weaponScale},
                .enabled = true,
            });
            for (const auto& part : wAsset.parts) {
                const vge::Entity pe = m_scene.createEntity(part.name);
                auto& tr = m_scene.transform(pe);
                tr.parent = m_weaponRoot;
                tr.position = part.localPos;
                tr.rotationDeg = part.localRotDeg;
                tr.scale = part.localScale;
                m_scene.addMeshRenderer(pe, {.mesh = part.mesh, .material = part.material, .castShadow = true, .visible = true});
            }
            m_weaponHiltLocal = wAsset.hiltLocalPos;
            m_weaponTipLocal  = wAsset.tipLocalPos;
            m_statusMsg = std::format("已装备「{}」（骨骼 #{}）", wAsset.name, boneIdx);
        } else if (kind == EquippedWeaponKind::CustomFile && !customPath.empty() && std::filesystem::exists(customPath)) {
            m_resources.markLoading(customPath);
            try {
                const auto gltf = m_assets->loadGltf(customPath);
                m_weaponRoot = m_scene.spawnGltf(gltf, {0, 0, 0}, 1.0f);
                m_scene.addBoneAttachment(m_weaponRoot, {
                    .targetCharacter = m_activeCharRoot,
                    .boneIndex = boneIdx,
                    .localPosition = m_weaponOffsetPos,
                    .localRotationDeg = m_weaponOffsetRot,
                    .localScale = {m_weaponScale, m_weaponScale, m_weaponScale},
                    .enabled = true,
                });
                m_weaponHiltLocal = {0.0f, 0.0f, 0.0f};
                m_weaponTipLocal  = {0.0f, 1.45f, 0.0f};
                m_resources.markLoaded(customPath);
                m_statusMsg = std::format("已装备自定义武器「{}」", customPath.filename().string());
            } catch (const std::exception& e) {
                m_resources.markFailed(customPath, e.what());
                m_statusMsg = std::format("武器加载失败：{}", e.what());
            }
        }
    }

    void syncWeaponAttachment() {
        if (!m_scene.isValid(m_weaponRoot)) return;
        if (auto* ba = m_scene.tryGetBoneAttachment(m_weaponRoot)) {
            ba->targetCharacter = m_activeCharRoot;
            ba->boneIndex = static_cast<std::uint32_t>(std::max(0, m_weaponBoneIndex));
            ba->localPosition = m_weaponOffsetPos;
            ba->localRotationDeg = m_weaponOffsetRot;
            ba->localScale = {m_weaponScale, m_weaponScale, m_weaponScale};
        }
    }

    static vge::Vec3 transformPoint(const vge::Mat4& m, const vge::Vec3& p) noexcept {
        return {
            m.at(0, 0) * p.x + m.at(1, 0) * p.y + m.at(2, 0) * p.z + m.at(3, 0),
            m.at(0, 1) * p.x + m.at(1, 1) * p.y + m.at(2, 1) * p.z + m.at(3, 1),
            m.at(0, 2) * p.x + m.at(1, 2) * p.y + m.at(2, 2) * p.z + m.at(3, 2),
        };
    }

    // =========================================================================
    // Dynamic Physics Props & 2-Phase Boss Encounter
    // =========================================================================
    vge::Entity spawnDynamicProp(const std::string& kind, const vge::Vec3& pos, const vge::Vec3& vel, const vge::Vec3& scale = {0.85f, 0.85f, 0.85f}) {
        const std::string name = std::format("{}_{}", kind == "sphere" ? "Orb" : "Crate", ++m_propCounter);
        const vge::Entity e = m_scene.createEntity(name);
        auto& tr = m_scene.transform(e);
        tr.position = pos;
        tr.scale = scale;

        vge::PhysicsBodyId bodyId = vge::kInvalidPhysicsBody;
        if (kind == "sphere") {
            bodyId = m_physics.spawnDynamicSphere(pos, 0.42f * std::max({scale.x, scale.y, scale.z}), 8.0f, vel);
            m_scene.addMeshRenderer(e, {.mesh = m_sphereMesh, .material = m_ballMat, .castShadow = true, .visible = true});
        } else {
            bodyId = m_physics.spawnDynamicBox(pos, scale * 0.5f, 14.0f, vel);
            m_scene.addMeshRenderer(e, {.mesh = m_crateMesh, .material = m_crateMat, .castShadow = true, .visible = true});
        }
        m_scene.addRigidBody(e, {.bodyId = bodyId, .propKind = kind, .isDynamic = true});
        m_propEntities.push_back(e);
        return e;
    }

    void clearSpawnedProps() {
        for (const auto e : m_propEntities) {
            if (m_scene.isValid(e)) {
                if (const auto* rb = m_scene.tryGetRigidBody(e)) m_physics.removeBody(rb->bodyId);
                m_scene.destroyEntity(e);
            }
        }
        m_propEntities.clear();
        m_physics.clearDynamicBodies();
    }

    void clearEnemyEntities() {
        for (const auto w : m_enemyWeaponRoots) {
            if (m_scene.isValid(w)) m_scene.destroyEntity(w);
        }
        m_enemyWeaponRoots.clear();
        for (const auto& e : m_combat.enemies) {
            const vge::Entity ent{e.entityId};
            if (m_scene.isValid(ent)) m_scene.destroyEntity(ent);
        }
        m_combat.clearEnemies();
        m_vfx.enemyTrails.clear();
    }

    std::optional<float> sampleGroundHeightAt(float x, float z, float probeTopY) const {
        const auto ray = m_physics.raycast({x, probeTopY, z}, {0.0f, -1.0f, 0.0f}, 80.0f, true);
        if (ray.hit && std::abs(ray.normal.y) > 0.35f) {
            return ray.point.y;
        }
        if (m_collision.triangleCount() > 0) {
            const auto g = m_collision.sampleGroundHeight(x, z, probeTopY, 80.0f);
            if (g.hit) return g.y;
        }
        if (m_isOpenWorldActive && !vge::isTerrainHole(x, z)) {
            return vge::sampleOpenWorldHeight(x, z);
        }
        return std::nullopt;
    }

    void spawnBossEncounter() {
        clearEnemyEntities();

        struct WaveSpec {
            const char* name;
            vge::Vec3 pos;
            float hp;
            float poise;
            float dmg;
            bool isBoss;
        };
        const std::array<WaveSpec, 3> specs{{
            {"黑风大王", { 0.0f, 0.0f, -5.8f}, 560.0f, 180.0f, 24.0f, true},
            {"禅院妖将甲", {-5.8f, 0.0f, -2.5f}, 145.0f,  85.0f, 16.0f, false},
            {"禅院妖将乙", { 5.8f, 0.0f, -2.5f}, 145.0f,  85.0f, 16.0f, false},
        }};

        for (const auto& sp : specs) {
            vge::Vec3 pos = sp.pos;
            if (const auto gy = sampleGroundHeightAt(pos.x, pos.z, pos.y + 6.0f)) {
                pos.y = *gy;
            }
            const auto asset = sp.isBoss
                ? vge::createBlackWindBossCharacter(*m_assets)
                : vge::createTempleGuardCharacter(*m_assets);
            const vge::Entity root = m_scene.spawnGltf(asset, pos, 1.0f);
            m_scene.tag(root).name = sp.name;

            // Attach sculpted Glaive to Boss / Iron War Spear to Temple Guards!
            const vge::Entity wRoot = attachWeaponAssetToCharacter(
                root,
                sp.isBoss ? m_bossGlaiveWeapon : m_guardSpearWeapon,
                sp.isBoss ? 1.15f : 1.0f
            );
            m_enemyWeaponRoots.push_back(wRoot);

            m_combat.addEnemy(sp.name, root.id, pos, sp.hp, sp.poise, sp.dmg, sp.isBoss);
        }
        m_statusMsg = "首领战已就绪：黑风大王！[Tab] 锁定 | [J/K/L/C/Z] | [1-4] 法术";
    }

    // =========================================================================
    // Worlds, Triggers, Scene Serialization & Graphics Config
    // =========================================================================
    void setupBlackWindTriggers() {
        m_physics.clearTriggerZones();
        m_physics.addTriggerZone("观音禅院前庭", {0.0f, 2.0f, 2.0f}, {12.0f, 3.0f, 10.0f});
        m_physics.addTriggerZone("主殿石台", {0.0f, 3.0f, -21.0f}, {14.0f, 3.5f, 6.0f});
        m_physics.addTriggerZone("土地庙", {-13.5f, 2.0f, 9.5f}, {4.2f, 2.8f, 4.2f});
    }

    void setupStormwindTriggers() {
        m_physics.clearTriggerZones();
        m_physics.addTriggerZone("暴风城贸易广场", {0.0f, 2.0f, 4.0f}, {7.5f, 3.0f, 6.5f});
        m_physics.addTriggerZone("大教堂阶梯", {0.0f, 2.0f, -10.0f}, {6.0f, 3.0f, 4.5f});
    }

    void updateTriggerZones(float dt) {
        if (m_discoveryBannerAlpha > 0.0f) {
            m_discoveryBannerAlpha = std::max(0.0f, m_discoveryBannerAlpha - dt * 0.42f);
        }
        const auto hitZone = m_physics.zoneContaining(m_player.position + vge::Vec3{0, 0.9f, 0});
        m_nearShrine = hitZone.has_value() && hitZone->find("Shrine") != std::string::npos;
        if (hitZone && *hitZone != m_currentZoneName) {
            m_currentZoneName = *hitZone;
            m_discoveryBanner = *hitZone;
            m_discoveryBannerAlpha = 1.65f;
            m_audio.playSfx2D(m_sfxChime, 0.55f, 1.0f);
        }
    }

    void clearOpenWorldState() {
        m_openWorld.clear(m_scene, m_physics);
        for (const auto bid : m_openWorldStaticBodies) {
            m_physics.removeStaticMesh(bid);
        }
        m_openWorldStaticBodies.clear();
        m_physics.clearExtraStaticMeshes();
        m_waterVolumes.clear();
        m_interiorZones.clear();
        m_isOpenWorldActive = false;
        m_traversal.dismount();
        m_traversal.mode = vge::TraversalMode::OnFoot;
        m_traversal.underwaterBlend = 0.0f;
        m_traversal.activeWaterSurfaceY = -1000.0f;
        m_traversal.interiorBlend = 0.0f;
        m_traversal.interiorSunScale = 1.0f;
        syncMountVisual();
    }

    void destroyMountVisual() {
        if (m_scene.isValid(m_mountRig.root)) m_scene.destroyEntity(m_mountRig.root);
        m_mountRig = {};
        m_spawnedMountKind = vge::TraversalMode::OnFoot;
    }

    void syncMountVisual() {
        if (m_traversal.mode == vge::TraversalMode::GroundMount) {
            if (m_spawnedMountKind != vge::TraversalMode::GroundMount) {
                destroyMountVisual();
                m_mountRig = vge::spawnWarSteedMount(*m_assets, m_scene, m_player.position);
                m_spawnedMountKind = vge::TraversalMode::GroundMount;
            }
        } else if (m_traversal.mode == vge::TraversalMode::FlyingMount) {
            if (m_spawnedMountKind != vge::TraversalMode::FlyingMount) {
                destroyMountVisual();
                m_mountRig = vge::spawnSkyDragonMount(*m_assets, m_scene, m_player.position);
                m_spawnedMountKind = vge::TraversalMode::FlyingMount;
            }
        } else if (m_spawnedMountKind != vge::TraversalMode::OnFoot) {
            destroyMountVisual();
        }

        if (m_scene.isValid(m_mountRig.root)) {
            auto& rTr = m_scene.transform(m_mountRig.root);
            rTr.position = m_player.position;
            rTr.rotationDeg = {m_traversal.visualPitchDeg, m_player.yawDeg, m_traversal.visualRollDeg};

            const float ph = m_traversal.mountAnimPhase;
            if (m_spawnedMountKind == vge::TraversalMode::GroundMount) {
                const bool moving = m_traversal.currentSpeedMps > 0.5f;
                const float bob = moving ? std::abs(std::sin(ph)) * 0.14f : std::sin(ph) * 0.02f;
                m_scene.transform(m_mountRig.body).position.y = bob;
                if (m_mountRig.legs.size() == 4) {
                    const float amp = moving ? 36.0f : 2.0f;
                    m_scene.transform(m_mountRig.legs[0]).rotationDeg.x =  std::sin(ph) * amp;
                    m_scene.transform(m_mountRig.legs[1]).rotationDeg.x =  std::sin(ph + 0.5f) * amp;
                    m_scene.transform(m_mountRig.legs[2]).rotationDeg.x = -std::sin(ph + 0.4f) * amp;
                    m_scene.transform(m_mountRig.legs[3]).rotationDeg.x = -std::sin(ph + 0.9f) * amp;
                }
            } else if (m_spawnedMountKind == vge::TraversalMode::FlyingMount) {
                const float flap = std::sin(ph) * 32.0f;
                if (m_scene.isValid(m_mountRig.leftWing))  m_scene.transform(m_mountRig.leftWing).rotationDeg.z = -flap;
                if (m_scene.isValid(m_mountRig.rightWing)) m_scene.transform(m_mountRig.rightWing).rotationDeg.z =  flap;
            }
        }
    }

    void teleportPlayerTo(const vge::Vec3& pos, float yawDeg, const std::string& label) {
        m_player.position = pos;
        m_player.yawDeg = yawDeg;
        m_orbitYawDeg = yawDeg + 180.0f;
        m_physics.setCharacterPosition(pos);
        if (m_isOpenWorldActive) {
            m_openWorld.update(pos, *m_assets, m_scene, m_physics, 8);
        }
        syncPlayerEntityTransform();
        syncMountVisual();
        m_discoveryBanner = label;
        m_discoveryBannerAlpha = 1.65f;
        m_statusMsg = std::format("已传送至 {}", label);
    }

    void spawnOpenWorldBosses() {
        clearEnemyEntities();
        struct OwBossSpec { const char* name; vge::Vec3 pos; float hp; float poise; float dmg; bool isBoss; };
        const std::array<OwBossSpec, 4> specs{{
            {"黑曜城主", {   0.0f,  5.2f, -82.0f}, 620.0f, 190.0f, 24.0f, true},
            {"王城先锋", {  -6.0f,  5.2f, -80.0f}, 160.0f,  85.0f, 16.0f, false},
            {"玄阴古妖", {-134.0f, -9.8f, -18.0f}, 720.0f, 220.0f, 28.0f, true},
            {"溶洞守卫", { 107.2f, -8.2f, -10.0f}, 180.0f,  90.0f, 18.0f, false},
        }};
        for (const auto& sp : specs) {
            vge::Vec3 pos = sp.pos;
            if (const auto gy = sampleGroundHeightAt(pos.x, pos.z, pos.y + 2.5f)) {
                pos.y = *gy;
            }
            const auto asset = sp.isBoss
                ? vge::createBlackWindBossCharacter(*m_assets)
                : vge::createTempleGuardCharacter(*m_assets);
            const vge::Entity root = m_scene.spawnGltf(asset, pos, 1.0f);
            m_scene.tag(root).name = sp.name;
            const vge::Entity wRoot = attachWeaponAssetToCharacter(
                root,
                sp.isBoss ? m_bossGlaiveWeapon : m_guardSpearWeapon,
                sp.isBoss ? 1.15f : 1.0f
            );
            m_enemyWeaponRoots.push_back(wRoot);
            m_combat.addEnemy(sp.name, root.id, pos, sp.hp, sp.poise, sp.dmg, sp.isBoss);
        }
    }

    void loadSeamlessOpenWorld() {
        clearOpenWorldState();
        for (const auto e : m_worldRoots) {
            if (m_scene.isValid(e)) m_scene.destroyEntity(e);
        }
        m_worldRoots.clear();
        if (m_scene.isValid(m_customGroundEntity)) {
            m_scene.destroyEntity(m_customGroundEntity);
            m_customGroundEntity = vge::kNullEntity;
        }
        m_currentWorldKind = "open_world";
        m_currentWorldPath.clear();
        m_worldName = "青云大世界";
        m_collision.clear();
        m_physics.clearTriggerZones();

        m_waterVolumes = vge::openWorldWaterVolumes();
        m_interiorZones = vge::openWorldInteriorZones();

        vge::buildOpenWorldLandmarks(*m_assets, m_scene, m_collision, m_physics, m_worldRoots, m_openWorldStaticBodies);

        m_isOpenWorldActive = true;
        m_worldBounds = {{-256.0f, -20.0f, -256.0f}, {256.0f, 90.0f, 256.0f}};
        m_openWorld.update({0.0f, 4.0f, 0.0f}, *m_assets, m_scene, m_physics, 25);

        m_physics.addTriggerZone("青云启程台", {0.0f, 5.5f, 0.0f}, {16.0f, 5.0f, 16.0f});
        m_physics.addTriggerZone("黑曜王城", {0.0f, 9.0f, -92.0f}, {18.0f, 8.0f, 18.0f});
        m_physics.addTriggerZone("碧波灵湖", {0.0f, -1.0f, 72.0f}, {42.0f, 10.0f, 34.0f});
        m_physics.addTriggerZone("幽冥溶洞", {108.0f, -3.0f, -10.0f}, {24.0f, 12.0f, 16.0f});
        m_physics.addTriggerZone("玄阴地宫", {-118.0f, -4.5f, -18.0f}, {32.0f, 11.0f, 14.0f});

        m_player.position = {0.0f, 4.1f, 6.0f};
        m_player.yawDeg = 180.0f;
        m_orbitYawDeg = 0.0f;
        m_orbitPitchDeg = 16.0f;
        m_physics.createCharacter(m_player.position, 0.42f, 1.75f);
        syncPlayerEntityTransform();

        m_currentZoneName = "青云启程台";
        m_pbrRenderer->settings().applyMoodPreset(m_activeMoodPreset);
        m_pbrRenderer->settings().shadowRadius = 64.0f;
        m_statusMsg = std::format("已加载无缝大世界（{} 个区块，{} 个碰撞三角面）",
            m_openWorld.activeChunkCount(), m_physics.staticTriangleCount());
    }

    void replaceWorldEntity(const vge::WorldSceneAsset& world, bool append = false) {
        if (!append) {
            clearOpenWorldState();
            for (const auto e : m_worldRoots) {
                if (m_scene.isValid(e)) m_scene.destroyEntity(e);
            }
            m_worldRoots.clear();
            if (m_scene.isValid(m_customGroundEntity)) {
                m_scene.destroyEntity(m_customGroundEntity);
                m_customGroundEntity = vge::kNullEntity;
            }
            m_worldName = world.name;
            m_worldAppliedOffset = world.appliedOffset;
            m_hasWorldOffset = true;
        }
        m_worldRoots.push_back(m_scene.spawnWorld(world));
        m_worldBounds = m_collision.bounds();
        m_customGroundY = m_worldBounds.min.y;
        m_physics.rebuildStaticWorld(m_collision);

        if (!append) {
            const vge::Vec3 safe = m_collision.findSafeSpawnPoint({world.suggestedSpawn.x, world.suggestedSpawn.z});
            m_player.position = safe;
            m_player.yawDeg = 180.0f; // Face north (-Z) toward the Grand Temple & Boss!
            m_orbitYawDeg = 0.0f;
            m_orbitPitchDeg = 16.0f;
            m_physics.createCharacter(m_player.position, 0.42f, 1.75f);
            syncPlayerEntityTransform();
        }
    }

    void loadBlackWindTemple() {
        m_currentWorldKind = "blackwind_temple";
        m_currentWorldPath.clear();
        m_collision.clear();
        const auto world = vge::buildBlackWindTempleWorld(*m_assets, m_collision);
        replaceWorldEntity(world);
        setupBlackWindTriggers();
        m_currentZoneName = "黑风山观音禅院";
        m_pbrRenderer->settings().applyMoodPreset(m_activeMoodPreset);
        m_statusMsg = std::format("已加载「{}」（{} 个碰撞三角面）", world.name, m_physics.staticTriangleCount());
    }

    void loadStormwindPlazaDemo() {
        m_currentWorldKind = "stormwind_demo";
        m_currentWorldPath.clear();
        m_collision.clear();
        const auto world = vge::buildStormwindPlazaDemo(*m_assets, m_collision);
        replaceWorldEntity(world);
        setupStormwindTriggers();
        m_currentZoneName = "暴风城贸易广场";
        m_pbrRenderer->settings().applyMoodPreset(1);
        m_statusMsg = std::format("已加载暴风城广场示例（{} 个碰撞三角面）", m_physics.staticTriangleCount());
    }

    void loadStudioFloor() {
        m_currentWorldKind = "studio";
        m_currentWorldPath.clear();
        m_collision.clear();
        m_physics.clearTriggerZones();
        m_collision.addTriangle({-14, 0, 14}, {14, 0, 14}, {14, 0, -14});
        m_collision.addTriangle({-14, 0, 14}, {14, 0, -14}, {-14, 0, -14});
        const auto floorTex = m_assets->createCheckerTexture(256, 32, {58, 62, 72}, {44, 48, 56});
        const auto floorNrm = m_assets->createBevelNormalTexture(256, 32);
        const auto floorMat = m_assets->createMaterial("Studio_DarkSlate", {
            .metallicFactor = 0.14f, .roughnessFactor = 0.36f, .clearcoatFactor = 0.45f, .clearcoatRoughness = 0.22f
        }, floorTex, floorNrm);
        vge::WorldSceneAsset studio;
        studio.name = "UE5 Look-Dev Studio";
        studio.bounds = {{-14, 0, -14}, {14, 4, 14}};
        studio.suggestedSpawn = {0, 0, 0};
        studio.chunks.push_back({"Studio_Plane", m_assets->createPlaneMesh("StudioPlane", 28.0f, 8.0f), floorMat, false});
        studio.lights.push_back({"Studio_Key", {-3.5f, 3.0f, 3.0f}, {1.0f, 0.88f, 0.68f}, 18.0f, 16.0f});
        studio.lights.push_back({"Studio_Rim", {3.8f, 2.4f, -2.8f}, {0.38f, 0.72f, 1.0f}, 20.0f, 16.0f});
        replaceWorldEntity(studio);
        m_currentZoneName = "材质光影工作室";
        m_pbrRenderer->settings().enableFog = false;
        m_statusMsg = "已切换至材质光影工作室";
    }

    void loadWorldFromPath(const std::filesystem::path& path) {
        m_resources.markLoading(path);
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
                replaceWorldEntity(vge::loadObjWorld(*m_assets, m_collision, path, true, sharedOff), append);
            } else if (ext == ".wmo") {
                replaceWorldEntity(vge::loadWowWmo(*m_assets, m_collision, path), append);
            } else if (ext == ".adt") {
                replaceWorldEntity(vge::loadWowAdt(*m_assets, m_collision, path), append);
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
            m_resources.markLoaded(path);
            m_statusMsg = std::format("已加载「{}」（{} 个三角面）", m_worldName, m_physics.staticTriangleCount());
        } catch (const std::exception& e) {
            m_resources.markFailed(path, e.what());
            m_statusMsg = std::format("世界加载失败：{}", e.what());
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
        const auto tex = m_assets->createNoiseTexture(256, {68, 72, 66}, {98, 96, 86}, 777u, true);
        const auto nrm = m_assets->createStoneNormalTexture(256, 778u, 2.2f);
        const auto mat = m_assets->createMaterial("Auto_GroundPlane", {.roughnessFactor = 0.72f}, tex, nrm);
        m_customGroundEntity = m_scene.createEntity("Auto_GroundPlane");
        m_scene.transform(m_customGroundEntity).position = {c.x, yHeight, c.z};
        m_scene.addMeshRenderer(m_customGroundEntity, {.mesh = m_assets->createPlaneMesh("AutoGround", size, size * 0.15f), .material = mat, .castShadow = false});
        m_collision.addTriangle({c.x - h, yHeight, c.z + h}, {c.x + h, yHeight, c.z + h}, {c.x + h, yHeight, c.z - h});
        m_collision.addTriangle({c.x - h, yHeight, c.z + h}, {c.x + h, yHeight, c.z - h}, {c.x - h, yHeight, c.z - h});
        m_physics.rebuildStaticWorld(m_collision);
        if (m_player.position.y < yHeight) {
            m_player.position.y = yHeight;
            m_physics.setCharacterPosition(m_player.position);
            syncPlayerEntityTransform();
        }
        m_statusMsg = std::format("已在高度 Y={:.2f} 添加 {:.0f}米 地面", yHeight, size);
    }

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
                snap.props.push_back(std::move(sp));
            }
            for (const auto& tz : m_physics.triggerZones()) snap.triggers.push_back({tz.name, tz.center, tz.halfExtents});
            vge::saveSceneSnapshot(path, snap);
            m_resources.markLoaded(path);
            m_statusMsg = std::format("已保存场景「{}」", path.filename().string());
            m_audio.playSfx2D(m_sfxChime, 0.45f, 1.25f);
        } catch (const std::exception& e) {
            m_resources.markFailed(path, e.what());
            m_statusMsg = std::format("保存失败：{}", e.what());
        }
    }

    void loadSavedScene(const std::filesystem::path& path) {
        m_resources.markLoading(path);
        try {
            const auto snap = vge::loadSceneSnapshot(path);
            clearSpawnedProps();
            if (snap.worldKind == "file" && !snap.worldPath.empty() && std::filesystem::exists(snap.worldPath)) {
                m_appendWorldMode = false;
                loadWorldFromPath(snap.worldPath);
            } else if (snap.worldKind == "stormwind_demo") {
                loadStormwindPlazaDemo();
            } else if (snap.worldKind == "studio") {
                loadStudioFloor();
            } else {
                loadBlackWindTemple();
            }
            if (!snap.characterPath.empty() && std::filesystem::exists(snap.characterPath)) {
                loadCharacterFromPath(snap.characterPath, 1.0f);
            }
            m_player.position = snap.playerPosition;
            m_player.yawDeg = snap.playerYawDeg;
            m_player.modelYawOffsetDeg = snap.modelYawOffsetDeg;
            m_physics.setCharacterPosition(m_player.position);
            m_pbrRenderer->settings() = snap.renderSettings;
            for (const auto& p : snap.props) {
                spawnDynamicProp(p.kind, p.position, {}, p.scale);
            }
            syncPlayerEntityTransform();
            m_resources.markLoaded(path);
            m_statusMsg = std::format("已载入场景「{}」", path.filename().string());
        } catch (const std::exception& e) {
            m_resources.markFailed(path, e.what());
            m_statusMsg = std::format("载入失败：{}", e.what());
        }
    }

    void scheduleAsyncWorldLoad(const std::filesystem::path& path) {
        m_resources.preloadFileAsync(m_jobs, path, [this](const std::filesystem::path& p) {
            loadWorldFromPath(p);
        });
    }

    void scheduleAsyncCharacterLoad(const std::filesystem::path& path) {
        m_resources.preloadFileAsync(m_jobs, path, [this](const std::filesystem::path& p) {
            loadCharacterFromPath(p, 1.0f);
        });
    }

    void loadCharacterFromPath(const std::filesystem::path& path, float scale = 1.0f) {
        m_resources.markLoading(path);
        try {
            const std::string ext = toLowerCopy(path.extension().string());
            if (ext == ".m2") {
                const auto wow = vge::loadWowM2(*m_assets, path);
                if (m_scene.isValid(m_activeCharRoot)) m_scene.destroyEntity(m_activeCharRoot);
                m_activeCharRoot = m_scene.spawnWowCharacter(wow, m_player.position, scale);
                m_currentCharPath = path.string();
                m_player.modelYawOffsetDeg = 0.0f;
                refreshBoneNameList();
                if (m_equippedWeaponKind != EquippedWeaponKind::None) equipWeapon(m_equippedWeaponKind, m_weaponPathInput);
                syncPlayerEntityTransform();
                m_resources.markLoaded(path);
                m_statusMsg = std::format("已载入魔兽模型「{}」", wow.name);
            } else if (ext == ".gltf" || ext == ".glb") {
                const auto gltf = m_assets->loadGltf(path);
                if (gltf.skeleton == vge::kInvalidSkeletonId) {
                    loadWorldFromPath(path);
                    return;
                }
                if (m_scene.isValid(m_activeCharRoot)) m_scene.destroyEntity(m_activeCharRoot);
                m_activeCharRoot = m_scene.spawnGltf(gltf, m_player.position, scale);
                m_currentCharPath = path.string();
                if (toLowerCopy(path.filename().string()) == "bloodelffemale_hd.glb") {
                    m_scene.tag(m_activeCharRoot).name = "血精灵";
                }
                const auto& skel = m_assets->skeleton(gltf.skeleton);
                const bool isWowExportRig = std::ranges::any_of(skel.bones, [](const vge::Bone& b) {
                    return b.name.starts_with("bone_");
                });
                m_player.modelYawOffsetDeg = isWowExportRig ? -90.0f : 0.0f;
                refreshBoneNameList();
                if (m_equippedWeaponKind != EquippedWeaponKind::None) equipWeapon(m_equippedWeaponKind, m_weaponPathInput);
                syncPlayerEntityTransform();
                m_resources.markLoaded(path);
                m_statusMsg = std::format("已载入角色「{}」（{} 个动画，偏角 {:.0f}°）",
                    gltf.name, skel.clipCount(), m_player.modelYawOffsetDeg);
            }
        } catch (const std::exception& e) {
            m_resources.markFailed(path, e.what());
            m_statusMsg = std::format("角色加载失败：{}", e.what());
        }
    }

    void applySkinTextureFromPath(const std::filesystem::path& texPath) {
        m_resources.markLoading(texPath);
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
            m_resources.markLoaded(texPath);
            m_statusMsg = std::format("已应用贴图「{}」", texPath.filename().string());
        } catch (const std::exception& e) {
            m_resources.markFailed(texPath, e.what());
            m_statusMsg = std::format("贴图加载失败：{}", e.what());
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
        } else if (ext == ".hdr") {
            m_hdriPathInput = path.string();
            loadHdriSkybox(path);
        } else if (ext == ".blp" || ext == ".png" || ext == ".jpg" || ext == ".jpeg") {
            m_skinPathInput = path.string();
            applySkinTextureFromPath(path);
        } else if (ext == ".wav" || ext == ".mp3" || ext == ".flac") {
            m_bgmPath = path;
            (void)m_audio.playBgm(m_bgmPath, m_bgmVolume, true);
            m_statusMsg = std::format("正在播放背景音乐「{}」", path.filename().string());
        }
    }

    void loadHdriSkybox(const std::filesystem::path& path) {
        m_resources.markLoading(path);
        try {
            m_pbrRenderer->loadHdriSkybox(path);
            m_resources.markLoaded(path);
            m_statusMsg = std::format("已载入 HDRI 天空盒「{}」", path.filename().string());
        } catch (const std::exception& e) {
            m_resources.markFailed(path, e.what());
            m_statusMsg = std::format("HDRI 加载失败：{}", e.what());
        }
    }

    std::size_t hotReloadModifiedTextures() {
        std::size_t count = 0;
        const auto modified = m_resources.query(vge::ResourceType::Texture, {}, false);
        for (const auto* entry : modified) {
            if (entry->status != vge::ResourceStatus::Modified) continue;
            if (m_assets->reloadCachedTexture(entry->fullPath)) {
                m_resources.markLoaded(entry->fullPath);
                ++count;
            }
        }
        return count;
    }

    void drawResourceManagerTab() {
        namespace ui = vge::ui;
        const auto st = m_resources.computeStats(m_assets.get());
        const float budgetRatio = (st.budgetBytes > 0)
            ? static_cast<float>(static_cast<double>(st.totalGpuBytes) / static_cast<double>(st.budgetBytes))
            : 0.0f;

        ui::text(std::format("索引 {} | 已载入 {} | 待热重载 {} | 失败 {}",
            st.indexedFileCount, st.loadedEntryCount, st.modifiedEntryCount, st.failedEntryCount));
        ui::textMuted(std::format("网格 {} ({}) | 贴图 {} ({}) | 材质 {} | 骨骼 {}",
            st.assetMem.meshCount, vge::formatByteSize(st.assetMem.meshBytes),
            st.assetMem.textureCount, vge::formatByteSize(st.assetMem.textureBytes),
            st.assetMem.materialCount, st.assetMem.skeletonCount));
        const std::string budgetLabel = std::format("显存预算：{} / {}",
            vge::formatByteSize(st.totalGpuBytes), vge::formatByteSize(st.budgetBytes));
        ui::progressBar(budgetRatio, budgetLabel.c_str());

        ui::separator();
        ui::inputText("资源目录", m_resAddRootInput);
        if (ui::button("添加目录")) {
            if (!m_resAddRootInput.empty() && m_resources.addRoot("自定义", m_resAddRootInput)) {
                const std::size_t n = m_resources.scanAllRoots();
                m_statusMsg = std::format("已添加目录并扫描 {} 个资源文件", n);
            } else {
                m_statusMsg = "目录无效或已存在";
            }
        }
        ui::sameLine();
        if (ui::button("刷新扫描")) {
            const std::size_t n = m_resources.scanAllRoots();
            m_statusMsg = std::format("资源扫描完成：共 {} 个文件", n);
        }
        ui::sameLine();
        if (ui::button("热重载贴图")) {
            const std::size_t n = hotReloadModifiedTextures();
            m_statusMsg = (n > 0)
                ? std::format("已热重载 {} 张修改过的贴图", n)
                : "当前无需要热重载的已缓存贴图";
        }
        ui::sameLine();
        if (ui::button("清理缓存")) {
            const std::size_t evicted = m_assets->evictMissingTextureCacheEntries();
            const std::size_t reset = m_resources.releaseUnusedEntries();
            m_statusMsg = std::format("已清理 {} 条失效贴图缓存，重置 {} 条未使用记录", evicted, reset);
        }

        ui::separator();
        ui::inputText("搜索资源", m_resSearchInput);
        static constexpr std::array<const char*, 6> kTypeLabels{"全部", "模型", "贴图", "天空盒", "音频", "场景"};
        for (int i = 0; i < 6; ++i) {
            if (i > 0) ui::sameLine();
            ui::pushAccentButton(m_resTypeFilter == i);
            ui::pushId(9000 + i);
            if (ui::smallButton(kTypeLabels[i])) m_resTypeFilter = i;
            ui::popId();
            ui::popAccentButton();
        }
        ui::checkbox("仅显示已加载", &m_resLoadedOnly);

        const auto filterType = static_cast<vge::ResourceType>(m_resTypeFilter);
        const auto entries = m_resources.query(filterType, m_resSearchInput, m_resLoadedOnly);
        ui::textMuted(std::format("匹配 {} 项（显示前 {} 项）", entries.size(), std::min<std::size_t>(entries.size(), 120)));

        if (ui::beginChild("##ResList", 0.0f, 220.0f, true)) {
            const std::size_t showCount = std::min<std::size_t>(entries.size(), 120);
            for (std::size_t i = 0; i < showCount; ++i) {
                const auto* e = entries[i];
                ui::pushId(static_cast<int>(e->id));

                // Status badge color
                float sr = 0.62f, sg = 0.68f, sb = 0.78f;
                if (e->status == vge::ResourceStatus::Loaded)        { sr = 0.36f; sg = 0.90f; sb = 0.56f; }
                else if (e->status == vge::ResourceStatus::Modified) { sr = 1.00f; sg = 0.78f; sb = 0.25f; }
                else if (e->status == vge::ResourceStatus::Loading)  { sr = 0.40f; sg = 0.78f; sb = 1.00f; }
                else if (e->status == vge::ResourceStatus::Failed)   { sr = 1.00f; sg = 0.36f; sb = 0.34f; }

                ui::textColored(sr, sg, sb, 1.0f, std::format("[{}]", vge::resourceStatusName(e->status)));
                ui::sameLine();
                ui::text(std::format("{} ({})", e->displayName, vge::formatByteSize(e->fileSizeBytes)));
                ui::textMuted(std::format("  {} · {} · 引用 {}", e->rootLabel, e->relativePath, e->refCount));

                if (e->type == vge::ResourceType::Model) {
                    if (ui::smallButton("载入角色")) {
                        m_charPathInput = e->fullPath.string();
                        scheduleAsyncCharacterLoad(e->fullPath);
                    }
                    ui::sameLine();
                    if (ui::smallButton("载入场景")) {
                        m_worldPathInput = e->fullPath.string();
                        scheduleAsyncWorldLoad(e->fullPath);
                    }
                    ui::sameLine();
                    if (ui::smallButton("装备武器")) {
                        m_weaponPathInput = e->fullPath.string();
                        equipWeapon(EquippedWeaponKind::CustomFile, m_weaponPathInput);
                    }
                } else if (e->type == vge::ResourceType::Texture) {
                    if (ui::smallButton("应用贴图")) applySkinTextureFromPath(e->fullPath);
                    ui::sameLine();
                    if (ui::smallButton("热重载")) {
                        if (m_assets->reloadCachedTexture(e->fullPath)) {
                            m_resources.markLoaded(e->fullPath);
                            m_statusMsg = std::format("已热重载贴图「{}」", e->displayName);
                        } else {
                            m_statusMsg = "该贴图尚未在缓存中，点击「应用贴图」载入";
                        }
                    }
                } else if (e->type == vge::ResourceType::Hdri) {
                    if (ui::smallButton("设为天空盒")) {
                        m_hdriPathInput = e->fullPath.string();
                        loadHdriSkybox(e->fullPath);
                    }
                } else if (e->type == vge::ResourceType::Audio) {
                    if (ui::smallButton("试听")) m_audio.playSfx2D(e->fullPath, 0.85f);
                    ui::sameLine();
                    if (ui::smallButton("BGM")) {
                        m_bgmPath = e->fullPath;
                        (void)m_audio.playBgm(m_bgmPath, m_bgmVolume, true);
                        m_resources.markLoaded(e->fullPath);
                        m_statusMsg = std::format("正在播放背景音乐「{}」", e->displayName);
                    }
                } else if (e->type == vge::ResourceType::Scene) {
                    if (ui::smallButton("载入")) {
                        m_sceneFilePath = e->fullPath.string();
                        loadSavedScene(e->fullPath);
                    }
                }
                ui::separator();
                ui::popId();
            }
        }
        ui::endChild();

        if (ui::collapsingHeader("已加载 GPU 资源详情", false)) {
            const auto& meshes = m_assets->meshes();
            ui::textMuted(std::format("网格清单（共 {} 项，显示前 16 项）：", meshes.size()));
            const std::size_t mShow = std::min<std::size_t>(meshes.size(), 16);
            for (std::size_t i = 0; i < mShow; ++i) {
                ui::textMuted(std::format("  {} · {} 顶点 / {} 三角面",
                    meshes[i].name, meshes[i].vertexCount, meshes[i].indexCount / 3));
            }
            const auto& mats = m_assets->materials();
            ui::textMuted(std::format("材质清单（共 {} 项，显示前 16 项）：", mats.size()));
            const std::size_t matShow = std::min<std::size_t>(mats.size(), 16);
            for (std::size_t i = 0; i < matShow; ++i) {
                ui::textMuted(std::format("  {} · 金属 {:.2f} / 粗糙 {:.2f}",
                    mats[i].name, mats[i].params.metallicFactor, mats[i].params.roughnessFactor));
            }
        }
    }

    void updateDynamicTimeOfDay(float dt) {
        auto& s = m_pbrRenderer->settings();
        if (!s.enableDynamicTimeOfDay) return;
        s.timeOfDayHours = std::fmod(s.timeOfDayHours + dt * s.timeOfDaySpeed, 24.0f);
        if (s.timeOfDayHours < 0.0f) s.timeOfDayHours += 24.0f;

        const float h = s.timeOfDayHours;
        const float dayPhase = (h - 6.0f) / 12.0f; // 0=dawn(6h), 0.5=noon(12h), 1=dusk(18h)
        const float sunArc = std::sin(std::clamp(dayPhase, 0.0f, 1.0f) * vge::kPi);
        const bool isNight = (h < 5.5f || h > 18.8f);

        if (!isNight) {
            s.sunAzimuthDeg = -75.0f + dayPhase * 150.0f;
            s.sunElevationDeg = 8.0f + sunArc * 56.0f;
            s.sunIntensity = 2.6f + sunArc * 3.4f;
            const float warm = 1.0f - sunArc;
            s.sunColor = vge::lerp({1.0f, 0.94f, 0.84f}, {1.0f, 0.64f, 0.34f}, warm);
            s.skyZenithColor = vge::lerp({0.10f, 0.28f, 0.62f}, {0.07f, 0.11f, 0.26f}, warm);
            s.skyHorizonColor = vge::lerp({0.70f, 0.78f, 0.88f}, {0.86f, 0.46f, 0.26f}, warm);
            s.fogColor = vge::lerp({0.58f, 0.64f, 0.72f}, {0.46f, 0.32f, 0.26f}, warm);
            s.skyboxExposure = 0.68f + sunArc * 0.55f;
        } else {
            // Smooth moonlight cycle across the night sky
            const float nh = (h >= 18.8f) ? (h - 18.8f) : (h + 5.2f);
            const float nightArc = std::sin(std::clamp(nh / 10.7f, 0.0f, 1.0f) * vge::kPi);
            s.sunAzimuthDeg = 20.0f + (nh / 10.7f - 0.5f) * 90.0f;
            s.sunElevationDeg = 16.0f + nightArc * 34.0f;
            s.sunIntensity = 1.3f + nightArc * 0.9f;
            s.sunColor = {0.58f, 0.70f, 0.96f};
            s.skyZenithColor = {0.02f, 0.03f, 0.08f};
            s.skyHorizonColor = {0.09f, 0.12f, 0.22f};
            s.fogColor = {0.07f, 0.09f, 0.15f};
            s.skyboxExposure = 0.32f + nightArc * 0.14f;
        }
    }

    void dropPlayerUnderCamera() {
        const auto hit = m_physics.raycast(m_lastCameraEye, {0.0f, -1.0f, 0.0f}, 600.0f, true);
        if (hit.hit) {
            m_player.position = hit.point;
            m_physics.setCharacterPosition(m_player.position);
            m_player.grounded = true;
            syncPlayerEntityTransform();
            m_cameraMode = CameraMode::WowPlayCharacter;
            m_statusMsg = std::format("已将角色落至 ({:.1f}, {:.1f}, {:.1f})", hit.point.x, hit.point.y, hit.point.z);
        }
    }

    void handleViewportPicking(const vge::CameraData& cam, float vpW, float vpH) {
        const bool lDown = !m_imgui->wantCaptureMouse() && !m_gizmoInteracting && window().isMouseButtonDown(vge::MouseButton::Left);
        const auto [mx, my] = window().cursorPosition();
        if (lDown && !m_pickMouseDown) {
            m_pickCandidate = true;
            m_pickPressX = mx;
            m_pickPressY = my;
        } else if (!lDown && m_pickMouseDown && m_pickCandidate) {
            const double moved = std::hypot(mx - m_pickPressX, my - m_pickPressY);
            if (moved < 5.0) {
                const vge::WorldRay ray = vge::screenPointToWorldRay(static_cast<float>(mx), static_cast<float>(my), vpW, vpH, cam);
                float bestT = 1e30f;
                vge::Entity bestEnt = vge::kNullEntity;
                auto checkPick = [&](vge::Entity e, const vge::Vec3& center, const vge::Vec3& halfExt) {
                    if (!m_scene.isValid(e)) return;
                    if (const auto t = vge::rayIntersectAabb(ray, {center - halfExt, center + halfExt})) {
                        if (*t < bestT) { bestT = *t; bestEnt = e; }
                    }
                };
                if (m_scene.isValid(m_activeCharRoot)) {
                    checkPick(m_activeCharRoot, m_player.position + vge::Vec3{0, 0.9f, 0}, {0.55f, 0.95f, 0.55f});
                }
                for (const auto e : m_propEntities) {
                    if (!m_scene.isValid(e)) continue;
                    const auto& tr = m_scene.transform(e);
                    checkPick(e, tr.position, tr.scale * 0.55f);
                }
                m_selectedEntity = bestEnt;
            }
            m_pickCandidate = false;
        }
        m_pickMouseDown = lDown;
    }

    // =========================================================================
    // Character Controller & Combat Loop
    // =========================================================================
    void syncPlayerEntityTransform() {
        if (!m_scene.isValid(m_activeCharRoot)) return;
        auto& tr = m_scene.transform(m_activeCharRoot);
        tr.position = m_player.position + vge::Vec3{0.0f, m_traversal.riderSeatOffsetY(), 0.0f};
        tr.rotationDeg = {m_traversal.visualPitchDeg * 0.45f, m_player.yawDeg + m_player.modelYawOffsetDeg, m_traversal.visualRollDeg * 0.45f};
    }

    vge::Vec3 freeFlyForward() const noexcept {
        const float yawR = vge::radians(m_flyYawDeg);
        const float pitchR = vge::radians(m_flyPitchDeg);
        return {std::cos(pitchR) * std::sin(yawR), std::sin(pitchR), std::cos(pitchR) * std::cos(yawR)};
    }

    void updatePlayMode(float rawDt, float worldDt) {
        const bool mouseBlocked = m_imgui->wantCaptureMouse() || m_gizmoInteracting;
        const bool kbBlocked = m_imgui->wantCaptureKeyboard();

        const double scroll = window().consumeScrollDeltaY();
        if (!mouseBlocked && std::abs(scroll) > 1e-4) {
            m_thirdPersonDist = std::clamp(m_thirdPersonDist - static_cast<float>(scroll) * 0.75f, 2.2f, 32.0f);
        }

        const auto [mx, my] = window().cursorPosition();
        const bool leftDown  = !mouseBlocked && window().isMouseButtonDown(vge::MouseButton::Left);
        const bool rightDown = !mouseBlocked && window().isMouseButtonDown(vge::MouseButton::Right);
        if (leftDown || rightDown) {
            if (m_mouseDragging) {
                m_orbitYawDeg  -= static_cast<float>(mx - m_lastMouseX) * 0.30f;
                m_orbitPitchDeg = std::clamp(m_orbitPitchDeg + static_cast<float>(my - m_lastMouseY) * 0.24f, -20.0f, 72.0f);
            }
            m_mouseDragging = true;
        } else {
            m_mouseDragging = false;
        }
        m_lastMouseX = mx;
        m_lastMouseY = my;

        const bool spaceDown = !kbBlocked && window().isKeyDown(vge::Key::Space);
        const bool descendDown = !kbBlocked && (window().isKeyDown(vge::Key::LeftControl) || window().isKeyDown(vge::Key::X));
        const bool lightDown = !kbBlocked && (window().isKeyDown(vge::Key::J) || window().isKeyDown(vge::Key::F));
        const bool heavyDown = !kbBlocked && window().isKeyDown(vge::Key::K);
        const bool dodgeDown = !kbBlocked && (window().isKeyDown(vge::Key::L) || window().isKeyDown(vge::Key::LeftAlt));
        const bool blockDown = !kbBlocked && window().isKeyDown(vge::Key::C);

        vge::CharacterControllerInput input{};
        if (!kbBlocked) {
            input.forward       = window().isKeyDown(vge::Key::W) || window().isKeyDown(vge::Key::Up);
            input.backward      = window().isKeyDown(vge::Key::S) || window().isKeyDown(vge::Key::Down);
            input.turnLeft      = window().isKeyDown(vge::Key::A) || window().isKeyDown(vge::Key::Left);
            input.turnRight     = window().isKeyDown(vge::Key::D) || window().isKeyDown(vge::Key::Right);
            input.strafeLeft    = window().isKeyDown(vge::Key::Q);
            input.strafeRight   = window().isKeyDown(vge::Key::E);
            input.jumpPressed   = spaceDown && !m_prevSpaceDown;
            input.walkMode      = window().isKeyDown(vge::Key::LeftShift);
            input.rightMouseHeld = rightDown;
            input.cameraYawDeg  = m_orbitYawDeg + 180.0f;
        }
        const bool lightPressed = lightDown && !m_prevLightDown;
        const bool heavyPressed = heavyDown && !m_prevHeavyDown;
        const bool dodgePressed = dodgeDown && !m_prevDodgeDown;
        m_prevSpaceDown = spaceDown;
        m_prevLightDown = lightDown;
        m_prevHeavyDown = heavyDown;
        m_prevDodgeDown = dodgeDown;

        const bool wasGrounded = m_player.grounded;
        const float prevPlayerYaw = m_player.yawDeg;

        const auto* lockedTarget = m_combat.lockedEnemy();
        bool doStrafeL = input.strafeLeft, doStrafeR = input.strafeRight;
        if (lockedTarget && !m_combat.player.isBusy()) {
            const vge::Vec3 toL = lockedTarget->position - m_player.position;
            if (toL.x * toL.x + toL.z * toL.z > 1e-4f) {
                const float lockYaw = vge::degrees(std::atan2(toL.x, toL.z));
                m_player.yawDeg = lockYaw;
                if (!leftDown && !rightDown) {
                    float targetCamYaw = lockYaw + 180.0f;
                    float diff = targetCamYaw - m_orbitYawDeg;
                    while (diff >  180.0f) diff -= 360.0f;
                    while (diff < -180.0f) diff += 360.0f;
                    m_orbitYawDeg += diff * std::min(1.0f, rawDt * 6.5f);
                }
            }
            doStrafeL = doStrafeL || input.turnLeft;
            doStrafeR = doStrafeR || input.turnRight;
        } else if (input.rightMouseHeld && !m_combat.player.isBusy()) {
            m_player.yawDeg = input.cameraYawDeg;
            doStrafeL = doStrafeL || input.turnLeft;
            doStrafeR = doStrafeR || input.turnRight;
        } else if (!m_combat.player.isBusy()) {
            if (input.turnLeft)  m_player.yawDeg += m_player.turnSpeedDeg * rawDt;
            if (input.turnRight) m_player.yawDeg -= m_player.turnSpeedDeg * rawDt;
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

        // Step Wukong Combat FSM only when on foot or ground mount (not swimming/flying)
        const bool canCombat = (m_traversal.mode == vge::TraversalMode::OnFoot ||
                                m_traversal.mode == vge::TraversalMode::GroundMount);
        m_combat.update(rawDt, m_player.position, m_player.yawDeg, {
            .lightAttackPressed = canCombat && lightPressed,
            .heavyAttackPressed = canCombat && heavyPressed,
            .dodgePressed = canCombat && dodgePressed,
            .blockHeld = canCombat && blockDown,
            .moveDir = normMoveDir,
        }, &m_collision, [this](float x, float z, float topY) {
            return sampleGroundHeightAt(x, z, topY);
        });

        // Compute 3D Traversal Motion (On Foot / War Steed / Sky Dragon / Underwater Swimming + Seamless Interiors)
        const float rawYawDelta = m_player.yawDeg - prevPlayerYaw;
        const vge::TraversalUpdateResult travRes = m_traversal.computeDesiredMotion(
            rawDt,
            m_player.position,
            m_player.yawDeg,
            rawYawDelta,
            {
                .horizMoveDir = normMoveDir,
                .ascendHeld = spaceDown,
                .descendHeld = descendDown,
                .boostOrWalkHeld = input.walkMode,
                .jumpPressed = input.jumpPressed,
                .rightMouseHeld = rightDown,
                .cameraPitchDeg = m_orbitPitchDeg,
                .grounded = m_player.grounded,
            },
            m_waterVolumes,
            m_interiorZones,
            m_lastCameraEye
        );

        if (travRes.enteredWater) {
            m_statusMsg = "已进入水域 · 游泳模式！[空格] 上浮 | [Ctrl/X] 下潜 | 注意氧气！";
            m_audio.playSfx3D(m_sfxLand, m_player.position, 0.78f);
            syncMountVisual();
        }
        if (travRes.autoDismountedInterior) {
            m_statusMsg = "进入洞穴/地宫已自动收起飞行坐骑";
            syncMountVisual();
        }

        vge::Vec3 desiredVel = travRes.desiredVelocity;
        bool allowJump = travRes.allowJump;
        if (canCombat && m_combat.player.hitstopTimer > 0.0f) {
            desiredVel = {};
            allowJump = false;
        } else if (canCombat && m_combat.player.isBusy()) {
            desiredVel = m_combat.player.combatVelocity;
            allowJump = false;
        } else if (m_traversal.mode == vge::TraversalMode::OnFoot && m_combat.player.cloudStepTimer > 0.0f) {
            desiredVel.x *= 1.45f;
            desiredVel.z *= 1.45f;
        } else if (m_traversal.mode == vge::TraversalMode::OnFoot && m_combat.player.state == vge::CombatState::Block) {
            desiredVel.x *= 0.45f;
            desiredVel.z *= 0.45f;
        }

        if (travRes.useFree3DPhysics) {
            const auto ps = m_physics.updateCharacterFree3D(worldDt, desiredVel);
            m_player.position = ps.position;
            m_player.verticalVelocity = ps.velocity.y;
            m_player.grounded = ps.grounded;
        } else if (m_useJoltCharacter) {
            const auto ps = m_physics.updateCharacter(worldDt, desiredVel, allowJump, travRes.jumpSpeed, m_player.gravity, travRes.stepUpHeight);
            m_player.position = ps.position;
            m_player.verticalVelocity = ps.velocity.y;
            m_player.grounded = ps.grounded;
            if (!m_isOpenWorldActive && m_player.position.y < m_worldBounds.min.y - 25.0f) {
                m_player.position = m_collision.safeSpawnPoint();
                m_physics.setCharacterPosition(m_player.position);
                m_player.grounded = true;
            }
        } else {
            m_player.update(worldDt, input, m_collision);
            m_physics.setCharacterPosition(m_player.position);
        }

        // Stream seamless 64m open-world chunks around player with zero loading screens!
        if (m_isOpenWorldActive) {
            m_openWorld.update(m_player.position, *m_assets, m_scene, m_physics, 2);
        }

        // Feed underwater, interior & dynamic player wake states straight to GPU shaders!
        {
            auto& rs = m_pbrRenderer->settings();
            rs.underwaterFactor = m_traversal.underwaterBlend;
            rs.waterSurfaceY = m_traversal.activeWaterSurfaceY;
            rs.interiorBlend = m_traversal.interiorBlend;
            rs.interiorSunScale = m_traversal.interiorSunScale;

            float wakeIntensity = 0.0f;
            if (const auto wSurf = vge::findWaterSurfaceAt(m_waterVolumes, m_player.position)) {
                const float heightAbove = std::abs(m_player.position.y - *wSurf);
                if (m_traversal.mode == vge::TraversalMode::Swimming) {
                    wakeIntensity = std::clamp(0.45f + m_traversal.currentSpeedMps * 0.08f, 0.45f, 1.0f);
                } else if (heightAbove < 3.0f) {
                    wakeIntensity = std::clamp((1.0f - heightAbove / 3.0f) * (0.35f + m_traversal.currentSpeedMps * 0.04f), 0.0f, 0.85f);
                }
            }
            rs.waterWake = {m_player.position.x, m_player.position.y, m_player.position.z, wakeIntensity};
        }

        // Underwater bubbles & Sky Dragon turbo wind sparks
        m_traversalVfxTimer += rawDt;
        if (m_traversal.mode == vge::TraversalMode::Swimming && m_traversalVfxTimer >= 0.14f) {
            m_traversalVfxTimer = 0.0f;
            m_vfx.spawnHitSparks(m_player.position + vge::Vec3{0, 1.35f, 0}, {0, 1, 0}, 2, {0.35f, 1.6f, 2.2f, 1.0f}, 2.1f, 0.09f);
        } else if (m_traversal.mode == vge::TraversalMode::FlyingMount && travRes.boosting && m_traversalVfxTimer >= 0.07f) {
            m_traversalVfxTimer = 0.0f;
            m_vfx.spawnHitSparks(m_player.position + vge::Vec3{0, 0.9f, 0}, -normMoveDir, 3, {0.6f, 2.6f, 3.2f, 1.0f}, 4.8f, 0.12f);
        }

        syncMountVisual();

        if (m_combat.player.isAttacking()) m_player.state = vge::CharacterLocomotionState::Attack;
        else if (!m_player.grounded) m_player.state = vge::CharacterLocomotionState::Jump;
        else if (m_combat.player.state == vge::CombatState::Dodge) m_player.state = vge::CharacterLocomotionState::Run;
        else if (moveLen > 0.01f) m_player.state = (input.walkMode || m_combat.player.state == vge::CombatState::Block || (input.backward && !input.forward))
            ? vge::CharacterLocomotionState::Walk : vge::CharacterLocomotionState::Run;
        else m_player.state = vge::CharacterLocomotionState::Idle;

        // Drive HDR Weapon Ribbon Trail from real Bone-Socket weapon world matrix when equipped!
        if (m_combat.player.currentBlade.active) {
            const auto& b = m_combat.player.currentBlade;
            if (m_scene.isValid(m_weaponRoot)) {
                const vge::Mat4 wm = m_scene.worldMatrix(m_weaponRoot);
                const vge::Vec3 realHilt = transformPoint(wm, m_weaponHiltLocal);
                const vge::Vec3 realTip  = transformPoint(wm, m_weaponTipLocal);
                m_vfx.playerTrail.pushSample(realHilt * 0.55f + b.base * 0.45f, realTip * 0.55f + b.tip * 0.45f, b.color);
            } else {
                m_vfx.playerTrail.pushSample(b.base, b.tip, b.color);
            }
        }
        for (std::size_t i = 0; i < m_combat.enemies.size(); ++i) {
            const auto& e = m_combat.enemies[i];
            if (e.currentBlade.active) {
                m_vfx.pushEnemyTrailSample(i, e.currentBlade.base, e.currentBlade.tip, e.currentBlade.color);
            }
        }

        processCombatEvents();
        syncEnemyEntities();

        if (wasGrounded && !m_player.grounded && allowJump) m_audio.playSfx3D(m_sfxJump, m_player.position, 0.72f);
        else if (!wasGrounded && m_player.grounded) { m_audio.playSfx3D(m_sfxLand, m_player.position, 0.80f); m_footstepTimer = 0.20f; }

        if (m_player.grounded && !m_combat.player.isBusy() &&
            (m_player.state == vge::CharacterLocomotionState::Run || m_player.state == vge::CharacterLocomotionState::Walk)) {
            m_footstepTimer -= worldDt;
            if (m_footstepTimer <= 0.0f) {
                m_audio.playSfx3D(m_sfxFootstep, m_player.position, 0.52f, 2.0f, 30.0f, combatPitchJitter());
                m_footstepTimer = (m_player.state == vge::CharacterLocomotionState::Run) ? 0.34f : 0.54f;
            }
        } else {
            m_footstepTimer = 0.08f;
        }

        if (!leftDown && !rightDown && !lockedTarget) m_orbitYawDeg += (m_player.yawDeg - prevPlayerYaw);
        syncPlayerEntityTransform();

        if (m_autoLocomotionAnim && m_scene.isValid(m_activeCharRoot)) {
            if (auto* anim = m_scene.tryGetAnimator(m_activeCharRoot)) {
                // Feed real velocity & turn rate for dynamic billowing cape & phoenix plumes!
                anim->proceduralVelocity = {desiredVel.x, m_player.verticalVelocity, desiredVel.z};
                float yawDelta = m_player.yawDeg - prevPlayerYaw;
                while (yawDelta >  180.0f) yawDelta -= 360.0f;
                while (yawDelta < -180.0f) yawDelta += 360.0f;
                anim->proceduralTurnRate = (rawDt > 1e-4f) ? (yawDelta / rawDt) : 0.0f;

                if (m_spellCastAnimTimer > 0.0f) {
                    m_spellCastAnimTimer = std::max(0.0f, m_spellCastAnimTimer - rawDt);
                }

                if (m_combat.player.hitstopTimer > 0.0f) {
                    anim->playbackSpeed = 0.0f;
                } else {
                    anim->playbackSpeed = 1.0f;
                }

                if (anim->skeleton != vge::kInvalidSkeletonId) {
                    const auto& skel = m_assets->skeleton(anim->skeleton);
                    const char* wuxiaClip = nullptr;
                    bool loopClip = true;
                    float fadeSec = 0.12f;

                    if (m_spellCastAnimTimer > 0.0f) {
                        wuxiaClip = "Spell_Cast"; loopClip = false; fadeSec = 0.06f;
                    } else {
                        switch (m_combat.player.state) {
                            case vge::CombatState::AttackLight1: wuxiaClip = "Attack_Light1"; loopClip = false; fadeSec = 0.06f; break;
                            case vge::CombatState::AttackLight2: wuxiaClip = "Attack_Light2"; loopClip = false; fadeSec = 0.06f; break;
                            case vge::CombatState::AttackLight3: wuxiaClip = "Attack_Light3"; loopClip = false; fadeSec = 0.06f; break;
                            case vge::CombatState::AttackLight4: wuxiaClip = "Attack_Light4"; loopClip = false; fadeSec = 0.06f; break;
                            case vge::CombatState::AttackLight5: wuxiaClip = "Attack_Light5"; loopClip = false; fadeSec = 0.06f; break;
                            case vge::CombatState::AttackHeavy:
                                wuxiaClip = (m_combat.player.stance == vge::WuxiaStance::Pillar) ? "Attack_Heavy_Pillar"
                                          : (m_combat.player.stance == vge::WuxiaStance::Thrust) ? "Attack_Heavy_Thrust"
                                          : "Attack_Heavy_Smash";
                                loopClip = false; fadeSec = 0.07f;
                                break;
                            case vge::CombatState::Dodge:        wuxiaClip = "Dodge_Roll";    loopClip = false; fadeSec = 0.05f; break;
                            case vge::CombatState::Block:
                            case vge::CombatState::ParrySuccess:
                            case vge::CombatState::RockSolid:    wuxiaClip = "Block_Guard";   loopClip = true;  fadeSec = 0.08f; break;
                            case vge::CombatState::HitStun:      wuxiaClip = "Hit_Flinch";    loopClip = false; fadeSec = 0.05f; break;
                            case vge::CombatState::Staggered:    wuxiaClip = "Stagger_Kneel"; loopClip = true;  fadeSec = 0.10f; break;
                            case vge::CombatState::Dead:         wuxiaClip = "Death_Fall";    loopClip = false; fadeSec = 0.12f; break;
                            default:
                                if (!m_player.grounded) wuxiaClip = "Jump";
                                else if (m_player.state == vge::CharacterLocomotionState::Run) wuxiaClip = "Run";
                                else if (m_player.state == vge::CharacterLocomotionState::Walk) wuxiaClip = "Walk";
                                else wuxiaClip = "Stand";
                                fadeSec = 0.16f;
                                break;
                        }
                    }

                    // Use sculpted 18-clip choreography if present, else fall back cleanly for external WoW/glTF rigs!
                    if (!anim->playClipByName(skel, wuxiaClip, fadeSec, loopClip)) {
                        if (const auto clip = vge::CharacterController::findClipForState(skel, m_player.state)) {
                            anim->playClip(*clip, m_combat.player.isAttacking() ? 0.07f : m_crossFadeSec);
                        }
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
                    applyMeleeShockwaveToProps(m_player.position + vge::Vec3{0, 1.0f, 0}, playerFwd, 3.0f, 55.0f);
                    break;
                case vge::CombatEventKind::PlayerSwingHeavy:
                    m_audio.playSfx3D(m_sfxWhooshHeavy, ev.position, 0.90f, 2.0f, 38.0f, pitch * 0.94f);
                    applyMeleeShockwaveToProps(m_player.position + vge::Vec3{0, 1.0f, 0}, playerFwd, 4.0f, 130.0f);
                    m_vfx.spawnGoldenShockwaveRing(m_player.position + playerFwd * 1.4f, 8.2f, {5.5f, 3.2f, 0.65f, 1.0f});
                    break;
                case vge::CombatEventKind::PlayerDodge:
                    m_audio.playSfx3D(m_sfxDodge, ev.position, 0.72f, 2.0f, 28.0f, pitch);
                    m_vfx.spawnDodgeStreak(ev.position, ev.direction);
                    break;
                case vge::CombatEventKind::PerfectDodge:
                    m_audio.playSfx2D(m_sfxPerfDodge, 0.95f, 1.0f);
                    m_vfx.spawnGoldenShockwaveRing(ev.position, 10.0f, {1.2f, 4.6f, 6.2f, 1.0f});
                    triggerImpactLight(ev.position, {0.42f, 0.90f, 1.0f}, 36.0f, 0.24f);
                    break;
                case vge::CombatEventKind::SeeThrough:
                    m_audio.playSfx2D(m_sfxPerfDodge, 0.92f, 1.25f);
                    m_audio.playSfx3D(m_sfxParry, ev.position, 0.85f, 2.0f, 44.0f, 1.15f);
                    m_vfx.spawnGoldenShockwaveRing(ev.position, 10.8f, {6.0f, 1.6f, 0.45f, 1.0f});
                    triggerImpactLight(ev.position, {1.0f, 0.42f, 0.16f}, 44.0f, 0.24f);
                    break;
                case vge::CombatEventKind::HitLight:
                    m_audio.playSfx3D(m_sfxHitLight, ev.position, 0.90f, 2.0f, 38.0f, pitch);
                    m_vfx.spawnHitSparks(ev.position, ev.direction * -1.0f, 22, {4.4f, 2.4f, 0.55f, 1.0f}, 7.4f, 0.14f);
                    triggerImpactLight(ev.position, {1.0f, 0.72f, 0.28f}, 20.0f, 0.10f);
                    break;
                case vge::CombatEventKind::HitHeavy:
                    m_audio.playSfx3D(m_sfxHitHeavy, ev.position, 0.96f, 2.0f, 44.0f, pitch * 0.96f);
                    m_vfx.spawnHitSparks(ev.position, ev.direction * -1.0f, 38, {5.2f, 1.55f, 0.35f, 1.0f}, 9.5f, 0.19f);
                    triggerImpactLight(ev.position, {1.0f, 0.50f, 0.18f}, 32.0f, 0.16f);
                    break;
                case vge::CombatEventKind::HitCrit:
                    m_audio.playSfx3D(m_sfxHitHeavy, ev.position, 1.00f, 2.0f, 48.0f, 1.12f);
                    m_audio.playSfx3D(m_sfxParry, ev.position, 0.65f, 2.0f, 44.0f, 0.85f);
                    m_vfx.spawnGoldenShockwaveRing(ev.position, 11.5f, {1.4f, 3.8f, 6.2f, 1.0f});
                    triggerImpactLight(ev.position, {0.35f, 0.82f, 1.0f}, 40.0f, 0.20f);
                    break;
                case vge::CombatEventKind::Parry:
                    m_audio.playSfx3D(m_sfxParry, ev.position, 1.00f, 2.0f, 48.0f, 1.0f + (pitch - 1.0f) * 0.35f);
                    m_vfx.spawnParryBurst(ev.position);
                    triggerImpactLight(ev.position, {1.0f, 0.92f, 0.42f}, 48.0f, 0.24f);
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
                    m_vfx.spawnGoldenShockwaveRing(ev.position, 12.0f, {6.0f, 1.4f, 0.25f, 1.0f});
                    triggerImpactLight(ev.position, {1.0f, 0.32f, 0.14f}, 44.0f, 0.28f);
                    break;
                case vge::CombatEventKind::PlayerHit:
                    m_audio.playSfx3D(m_sfxHitLight, ev.position, 0.92f, 2.0f, 36.0f, 0.78f);
                    m_vfx.spawnHitSparks(ev.position, ev.direction * -1.0f, 24, {4.8f, 0.45f, 0.35f, 1.0f}, 6.8f, 0.15f);
                    break;
                case vge::CombatEventKind::SpellImmobilize:
                    m_spellCastAnimTimer = 0.52f;
                    m_audio.playSfx3D(m_sfxImmobilize, ev.position, 0.98f, 2.0f, 45.0f, 1.0f);
                    m_vfx.spawnImmobilizeRunes(ev.position);
                    triggerImpactLight(ev.position, {1.0f, 0.88f, 0.24f}, 40.0f, 0.32f);
                    break;
                case vge::CombatEventKind::SpellRockSolid:
                    m_audio.playSfx3D(m_sfxRockSolid, ev.position, 0.96f, 2.0f, 45.0f, 1.0f);
                    m_vfx.spawnGoldenShockwaveRing(ev.position, 6.5f, {6.0f, 4.2f, 0.85f, 1.0f});
                    triggerImpactLight(ev.position, {1.0f, 0.78f, 0.20f}, 36.0f, 0.28f);
                    break;
                case vge::CombatEventKind::SpellCloudStep:
                    m_spellCastAnimTimer = 0.45f;
                    m_audio.playSfx3D(m_sfxCloudStep, ev.position, 0.92f, 2.0f, 40.0f, 1.0f);
                    m_vfx.spawnCloudStepMist(ev.position);
                    triggerImpactLight(ev.position, {0.42f, 0.88f, 1.0f}, 28.0f, 0.26f);
                    break;
                case vge::CombatEventKind::GourdHeal:
                case vge::CombatEventKind::ShrineRest:
                    m_audio.playSfx2D(m_sfxGourdHeal, 0.88f, 1.0f);
                    m_vfx.spawnGourdHealAura(ev.position);
                    triggerImpactLight(ev.position, {0.35f, 1.0f, 0.56f}, 28.0f, 0.32f);
                    break;
                case vge::CombatEventKind::BossPhase2:
                    m_audio.playSfx3D(m_sfxRockSolid, ev.position, 1.00f, 2.0f, 60.0f, 0.62f);
                    m_vfx.spawnGoldenShockwaveRing(ev.position, 14.5f, {6.5f, 0.75f, 0.22f, 1.0f});
                    triggerImpactLight(ev.position, {1.0f, 0.22f, 0.14f}, 55.0f, 0.42f);
                    break;
            }
        }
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
                if (vge::dot(dir, fwd) > 0.05f) {
                    m_physics.addImpulse(rb->bodyId, (dir * 0.85f + vge::Vec3{0, 0.55f, 0}) * impulseMag);
                    m_vfx.spawnHitSparks(m_scene.transform(e).position, dir * -1.0f, 10, {3.5f, 2.1f, 0.6f, 1.0f}, 5.5f, 0.12f);
                }
            }
        }
    }

    void syncEnemyEntities() {
        for (const auto& e : m_combat.enemies) {
            const vge::Entity ent{e.entityId};
            if (!m_scene.isValid(ent)) continue;
            auto& tr = m_scene.transform(ent);
            tr.position = e.position;

            bool hasDeathClip = false;
            if (const auto* anim = m_scene.tryGetAnimator(ent); anim && anim->skeleton != vge::kInvalidSkeletonId) {
                hasDeathClip = m_assets->skeleton(anim->skeleton).findClipByName("Death_Fall").has_value();
            }

            float pitchTilt = 0.0f, rollTilt = 0.0f;
            if (!e.isAlive()) {
                if (!hasDeathClip) {
                    const float fall = std::clamp(e.stateTimer * 3.2f, 0.0f, 1.0f);
                    pitchTilt = -88.0f * fall;
                    tr.position.y += 0.28f * fall;
                }
            } else if (e.isImmobilized()) {
                rollTilt = std::sin(elapsedTime() * 45.0f) * 1.2f;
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
                anim->proceduralVelocity = (e.aiState == vge::EnemyAiState::Chase) ? vge::Vec3{0, 0, 4.0f} : vge::Vec3{};
                if (e.hitstopTimer > 0.0f || e.isImmobilized()) anim->playbackSpeed = 0.0f;
                else if (!e.isAlive()) anim->playbackSpeed = 1.0f;
                else if (e.aiState == vge::EnemyAiState::Windup) anim->playbackSpeed = 0.40f;
                else if (e.aiState == vge::EnemyAiState::Attack) anim->playbackSpeed = 1.45f;
                else anim->playbackSpeed = (e.isBoss && e.bossPhase == 2) ? 1.25f : 1.0f;

                if (anim->skeleton != vge::kInvalidSkeletonId && !e.isImmobilized()) {
                    const auto& skel = m_assets->skeleton(anim->skeleton);
                    const char* clipName = "Stand";
                    bool loopClip = true;
                    if (!e.isAlive()) { clipName = "Death_Fall"; loopClip = false; }
                    else if (e.aiState == vge::EnemyAiState::Staggered) clipName = "Stagger_Kneel";
                    else if (e.aiState == vge::EnemyAiState::HitStun) { clipName = "Hit_Flinch"; loopClip = false; }
                    else if (e.aiState == vge::EnemyAiState::Chase) clipName = "Run";
                    else if (e.aiState == vge::EnemyAiState::Strafe) clipName = "Walk";
                    else if (e.aiState == vge::EnemyAiState::Windup || e.aiState == vge::EnemyAiState::Attack) {
                        clipName = e.attackIsAoe ? "Attack_Heavy_Pillar" : "Attack_Heavy_Smash";
                        loopClip = false;
                    }
                    if (!anim->playClipByName(skel, clipName, 0.12f, loopClip)) {
                        vge::CharacterLocomotionState loco = vge::CharacterLocomotionState::Idle;
                        if (e.aiState == vge::EnemyAiState::Chase) loco = vge::CharacterLocomotionState::Run;
                        else if (e.aiState == vge::EnemyAiState::Strafe) loco = vge::CharacterLocomotionState::Walk;
                        else if (e.aiState == vge::EnemyAiState::Attack || e.aiState == vge::EnemyAiState::Windup) loco = vge::CharacterLocomotionState::Attack;
                        if (const auto clip = vge::CharacterController::findClipForState(skel, loco)) anim->playClip(*clip, 0.14f);
                    }
                }
            }
        }
    }

    void updateFreeFlyMode(float dt) {
        const bool mouseBlocked = m_imgui->wantCaptureMouse() || m_gizmoInteracting;
        const bool kbBlocked = m_imgui->wantCaptureKeyboard();
        const double scroll = window().consumeScrollDeltaY();
        if (!mouseBlocked && std::abs(scroll) > 1e-4) m_flySpeed = std::clamp(m_flySpeed * (scroll > 0 ? 1.18f : 0.85f), 2.0f, 300.0f);
        const auto [mx, my] = window().cursorPosition();
        if (!mouseBlocked && (window().isMouseButtonDown(vge::MouseButton::Right) || window().isMouseButtonDown(vge::MouseButton::Left))) {
            if (m_mouseDragging) {
                m_flyYawDeg  -= static_cast<float>(mx - m_lastMouseX) * 0.25f;
                m_flyPitchDeg = std::clamp(m_flyPitchDeg - static_cast<float>(my - m_lastMouseY) * 0.22f, -88.0f, 88.0f);
            }
            m_mouseDragging = true;
        } else m_mouseDragging = false;
        m_lastMouseX = mx; m_lastMouseY = my;
        if (kbBlocked) return;
        const vge::Vec3 fwd = freeFlyForward();
        const vge::Vec3 right = vge::normalize(vge::cross(fwd, {0, 1, 0}));
        const float spd = m_flySpeed * (window().isKeyDown(vge::Key::LeftShift) ? 4.0f : 1.0f);
        if (window().isKeyDown(vge::Key::W) || window().isKeyDown(vge::Key::Up))    m_flyPos += fwd * (spd * dt);
        if (window().isKeyDown(vge::Key::S) || window().isKeyDown(vge::Key::Down))  m_flyPos -= fwd * (spd * dt);
        if (window().isKeyDown(vge::Key::D) || window().isKeyDown(vge::Key::Right)) m_flyPos += right * (spd * dt);
        if (window().isKeyDown(vge::Key::A) || window().isKeyDown(vge::Key::Left))  m_flyPos -= right * (spd * dt);
        if (window().isKeyDown(vge::Key::E) || window().isKeyDown(vge::Key::Space)) m_flyPos.y += spd * dt;
        if (window().isKeyDown(vge::Key::Q))                                        m_flyPos.y -= spd * dt;
    }

    void updateOrbitStudioMode(float dt) {
        const bool mouseBlocked = m_imgui->wantCaptureMouse() || m_gizmoInteracting;
        const bool kbBlocked = m_imgui->wantCaptureKeyboard();
        const double scroll = window().consumeScrollDeltaY();
        if (!mouseBlocked && std::abs(scroll) > 1e-4) m_thirdPersonDist = std::clamp(m_thirdPersonDist - static_cast<float>(scroll) * 0.5f, 1.8f, 35.0f);
        const auto [mx, my] = window().cursorPosition();
        if (!mouseBlocked && (window().isMouseButtonDown(vge::MouseButton::Right) || window().isMouseButtonDown(vge::MouseButton::Left))) {
            if (m_mouseDragging) {
                m_orbitYawDeg  -= static_cast<float>(mx - m_lastMouseX) * 0.32f;
                m_orbitPitchDeg = std::clamp(m_orbitPitchDeg + static_cast<float>(my - m_lastMouseY) * 0.24f, -60.0f, 80.0f);
            }
            m_mouseDragging = true;
        } else m_mouseDragging = false;
        m_lastMouseX = mx; m_lastMouseY = my;
        if (!kbBlocked) {
            if (window().isKeyDown(vge::Key::A)) m_orbitYawDeg -= 65.0f * dt;
            if (window().isKeyDown(vge::Key::D)) m_orbitYawDeg += 65.0f * dt;
        }
    }

    vge::CameraData computeCameraData(float dt) {
        const float aspect = renderer().swapchain().aspectRatio();
        const float dynamicFov = std::clamp(50.0f - m_combat.cameraJuice.fovKickDeg, 36.0f, 66.0f);
        const vge::Mat4 proj = vge::Mat4::perspectiveVulkan(vge::radians(dynamicFov), aspect, 0.35f, 1600.0f);
        if (m_cameraMode == CameraMode::FreeFlyWorld) {
            const vge::Vec3 fwd = freeFlyForward();
            return {.position = m_flyPos, .view = vge::Mat4::lookAt(m_flyPos, m_flyPos + fwd, {0, 1, 0}), .proj = proj};
        }
        vge::Vec3 target = m_player.position + vge::Vec3{0, 1.48f, 0};
        if (m_cameraMode == CameraMode::WowPlayCharacter) {
            if (const auto* le = m_combat.lockedEnemy()) {
                target = target * 0.70f + (le->position + vge::Vec3{0, le->height * 0.65f, 0}) * 0.30f;
            }
        }
        const float yawR = vge::radians(m_orbitYawDeg);
        const float pitchR = vge::radians(m_orbitPitchDeg);
        const vge::Vec3 camDir = vge::normalize({std::cos(pitchR) * std::sin(yawR), std::sin(pitchR), std::cos(pitchR) * std::cos(yawR)});
        float targetDist = m_thirdPersonDist;
        if (m_enableCameraCollision && m_cameraMode == CameraMode::WowPlayCharacter) {
            const auto hit = m_physics.raycast(target, camDir, m_thirdPersonDist, true);
            if (hit.hit) targetDist = std::max(0.85f, hit.distance - 0.35f);
        }
        if (dt > 0.0f) {
            m_smoothedCamDist = (targetDist < m_smoothedCamDist)
                ? targetDist
                : (m_smoothedCamDist + (targetDist - m_smoothedCamDist) * std::min(1.0f, dt * 8.0f));
        }
        const vge::Vec3 shake = m_combat.cameraJuice.sampleShakeOffset();
        const vge::Vec3 eye = target + camDir * m_smoothedCamDist + shake;
        return {.position = eye, .view = vge::Mat4::lookAt(eye, target + shake * 0.5f, {0, 1, 0}), .proj = proj};
    }

    // =========================================================================
    // 虚幻风格引擎配置台 UI（按 F1 切换）
    // =========================================================================
    // =========================================================================
    // UE5 + Unity Style 5-Zone Docked IDE Editor (F1 Toggle)
    // =========================================================================
    void pushLog(std::string msg, ConsoleLogLevel level = ConsoleLogLevel::Info) {
        m_statusMsg = msg;
        const int totalSec = static_cast<int>(std::max(0.0f, elapsedTime()));
        m_consoleLogs.push_back(ConsoleLogEntry{
            .timestamp = std::format("{:02d}:{:02d}", totalSec / 60, totalSec % 60),
            .level = level,
            .message = std::move(msg),
        });
        while (m_consoleLogs.size() > 200) {
            m_consoleLogs.pop_front();
        }
    }

    void focusSelectedEntity() {
        if (!m_scene.isValid(m_selectedEntity)) return;
        const vge::Vec3 pos = m_scene.transform(m_selectedEntity).position;
        if (m_cameraMode == CameraMode::FreeFlyWorld) {
            const vge::Vec3 fwd = freeFlyForward();
            m_flyPos = pos + vge::Vec3{0.0f, 1.4f, 0.0f} - fwd * 8.0f;
            pushLog(std::format("镜头已聚焦至「{}」", m_scene.tag(m_selectedEntity).name));
        } else {
            m_cameraMode = CameraMode::StudioOrbit;
            m_orbitPitchDeg = 18.0f;
            m_thirdPersonDist = 6.5f;
            pushLog(std::format("环绕视角已聚焦至「{}」", m_scene.tag(m_selectedEntity).name));
        }
    }

    void spawnEditorPointLight() {
        const float yr = vge::radians(m_player.yawDeg);
        const vge::Vec3 fwd{std::sin(yr), 0.0f, std::cos(yr)};
        const vge::Vec3 pos = m_player.position + fwd * 3.0f + vge::Vec3{0.0f, 2.4f, 0.0f};
        const std::string name = std::format("场景点光源_{}", ++m_editorLightCounter);
        const vge::Entity le = m_scene.createEntity(name);
        m_scene.transform(le).position = pos;
        m_scene.addLight(le, {
            .type = vge::LightType::Point,
            .color = {1.0f, 0.80f, 0.42f},
            .intensity = 22.0f,
            .range = 18.0f,
            .enabled = true,
        });
        m_editorLightEntities.push_back(le);
        m_selectedEntity = le;
        pushLog(std::format("已创建「{}」", name));
    }

    bool isDeletableEntity(vge::Entity e) const noexcept {
        if (!m_scene.isValid(e)) return false;
        if (std::ranges::find(m_propEntities, e) != m_propEntities.end()) return true;
        if (std::ranges::find(m_editorLightEntities, e) != m_editorLightEntities.end()) return true;
        return false;
    }

    void deleteSelectedEntity() {
        if (!isDeletableEntity(m_selectedEntity)) {
            pushLog("仅支持删除场景道具或新建光源", ConsoleLogLevel::Warn);
            return;
        }
        const std::string name = m_scene.tag(m_selectedEntity).name;
        if (auto it = std::ranges::find(m_propEntities, m_selectedEntity); it != m_propEntities.end()) {
            m_propEntities.erase(it);
        }
        if (auto it = std::ranges::find(m_editorLightEntities, m_selectedEntity); it != m_editorLightEntities.end()) {
            m_editorLightEntities.erase(it);
        }
        m_scene.destroyEntity(m_selectedEntity);
        m_selectedEntity = vge::kNullEntity;
        pushLog(std::format("已删除「{}」", name));
    }

    void drawUe5StudioUI(const vge::EditorLayoutRects& layout) {
        namespace ui = vge::ui;
        const auto [dispW, dispH] = ui::displaySize();

        drawMainMenuBar();
        drawMainToolbar(layout.toolbar);
        if (layout.hierarchy.valid()) drawHierarchyPanel(layout.hierarchy);
        if (layout.inspector.valid()) drawInspectorPanel(layout.inspector);
        if (layout.bottomDrawer.valid()) drawBottomDrawerPanel(layout.bottomDrawer);
        drawStatusBar(layout.statusBar);

        // Live draggable splitters between docked zones
        if (layout.hierarchy.valid()) {
            ui::drawVerticalSplitter("##SplitHierarchy", layout.hierarchy.right(), layout.hierarchy.y,
                layout.hierarchy.h, &m_hierarchyWidth, 180.0f, dispW * 0.36f, false);
        }
        if (layout.inspector.valid()) {
            ui::drawVerticalSplitter("##SplitInspector", layout.inspector.x, layout.inspector.y,
                layout.inspector.h, &m_inspectorWidth, 180.0f, dispW * 0.36f, true);
        }
        if (layout.bottomDrawer.valid()) {
            ui::drawHorizontalSplitter("##SplitBottom", 0.0f, layout.bottomDrawer.y,
                dispW, &m_bottomDrawerHeight, 120.0f, std::max(140.0f, dispH * 0.50f));
        }
    }

    void drawMainMenuBar() {
        namespace ui = vge::ui;
        if (!ui::beginMainMenuBar()) return;

        if (ui::beginMenu("文件")) {
            if (ui::menuItem("保存场景 (.vgescene)##menu")) saveCurrentScene(m_sceneFilePath);
            if (ui::menuItem("载入场景 (.vgescene)##menu")) loadSavedScene(m_sceneFilePath);
            ui::separator();
            if (ui::menuItem("保存画质预设##menu")) {
                try { vge::saveGraphicsConfig(m_graphicsConfigPath, m_pbrRenderer->settings()); pushLog("已保存画质配置！"); }
                catch (const std::exception& e) { pushLog(e.what(), ConsoleLogLevel::Error); }
            }
            if (ui::menuItem("载入画质预设##menu")) {
                try { m_pbrRenderer->settings() = vge::loadGraphicsConfig(m_graphicsConfigPath); pushLog("已载入画质配置！"); }
                catch (const std::exception& e) { pushLog(e.what(), ConsoleLogLevel::Error); }
            }
            ui::separator();
            if (ui::menuItem("重新扫描资源目录##menu")) {
                const std::size_t n = m_resources.scanAllRoots();
                pushLog(std::format("资源扫描完成：共 {} 个文件", n));
            }
            if (ui::menuItem("热重载已修改贴图##menu")) {
                const std::size_t n = hotReloadModifiedTextures();
                pushLog(n > 0 ? std::format("已热重载 {} 张修改过的贴图", n) : "当前无需要热重载的已缓存贴图");
            }
            ui::endMenu();
        }
        if (ui::beginMenu("编辑")) {
            if (ui::menuItem("平移工具", nullptr, m_gizmoState.mode == vge::GizmoMode::Translate))
                m_gizmoState.mode = vge::GizmoMode::Translate;
            if (ui::menuItem("旋转工具", nullptr, m_gizmoState.mode == vge::GizmoMode::Rotate))
                m_gizmoState.mode = vge::GizmoMode::Rotate;
            if (ui::menuItem("缩放工具", nullptr, m_gizmoState.mode == vge::GizmoMode::Scale))
                m_gizmoState.mode = vge::GizmoMode::Scale;
            ui::separator();
            if (ui::menuItem("聚焦选中对象", "F")) focusSelectedEntity();
            if (ui::menuItem("落至镜头下方", "G")) dropPlayerUnderCamera();
            if (ui::menuItem("删除选中对象")) deleteSelectedEntity();
            ui::endMenu();
        }
        if (ui::beginMenu("世界")) {
            if (ui::menuItem("无缝大世界（青云）##menu")) { loadSeamlessOpenWorld(); spawnOpenWorldBosses(); }
            if (ui::menuItem("黑风山观音禅院##menu")) loadBlackWindTemple();
            if (ui::menuItem("暴风城广场示例##menu")) loadStormwindPlazaDemo();
            if (ui::menuItem("材质光影工作室##menu")) loadStudioFloor();
            ui::endMenu();
        }
        if (ui::beginMenu("创建")) {
            if (ui::menuItem("新建点光源")) spawnEditorPointLight();
            if (ui::menuItem("物理木箱")) {
                const float yr = vge::radians(m_player.yawDeg);
                const vge::Vec3 fwd{std::sin(yr), 0, std::cos(yr)};
                spawnDynamicProp("crate", m_player.position + fwd * 2.4f + vge::Vec3{0, 1.6f, 0}, fwd * 4.5f + vge::Vec3{0, 2.0f, 0});
                pushLog("已创建物理木箱");
            }
            if (ui::menuItem("鎏金物理球")) {
                const float yr = vge::radians(m_player.yawDeg);
                const vge::Vec3 fwd{std::sin(yr), 0, std::cos(yr)};
                spawnDynamicProp("sphere", m_player.position + fwd * 2.4f + vge::Vec3{0, 1.6f, 0}, fwd * 6.5f + vge::Vec3{0, 2.5f, 0});
                pushLog("已创建鎏金物理球");
            }
            if (ui::menuItem("添加自定义地面")) addOrUpdateGroundPlane(m_customGroundY);
            ui::separator();
            if (ui::menuItem("重置首领波次")) spawnBossEncounter();
            if (ui::menuItem("土地庙满状态休整")) m_combat.restAtShrine(m_player.position);
            ui::endMenu();
        }
        if (ui::beginMenu("画质")) {
            if (ui::menuItem("影视级史诗 (UE5)", nullptr, m_activeQualityPreset == 0)) {
                m_activeQualityPreset = 0; m_pbrRenderer->settings().applyQualityPreset(0);
            }
            if (ui::menuItem("高画质", nullptr, m_activeQualityPreset == 1)) {
                m_activeQualityPreset = 1; m_pbrRenderer->settings().applyQualityPreset(1);
            }
            if (ui::menuItem("性能优先", nullptr, m_activeQualityPreset == 2)) {
                m_activeQualityPreset = 2; m_pbrRenderer->settings().applyQualityPreset(2);
            }
            ui::endMenu();
        }
        if (ui::beginMenu("氛围")) {
            static constexpr std::array<const char*, 4> kMoods{"黑风晚霞", "云海破晓", "血月首领", "水墨青岚"};
            for (int i = 0; i < 4; ++i) {
                if (ui::menuItem(kMoods[i], nullptr, m_activeMoodPreset == i)) {
                    m_activeMoodPreset = i; m_pbrRenderer->settings().applyMoodPreset(i);
                }
            }
            ui::endMenu();
        }
        if (ui::beginMenu("窗口")) {
            if (ui::menuItem("场景层级 (Hierarchy)", nullptr, m_showHierarchy)) m_showHierarchy = !m_showHierarchy;
            if (ui::menuItem("属性检视器 (Inspector)", nullptr, m_showInspector)) m_showInspector = !m_showInspector;
            if (ui::menuItem("底部抽屉 (内容/控制台/性能)", nullptr, m_showBottomDrawer)) m_showBottomDrawer = !m_showBottomDrawer;
            ui::separator();
            if (ui::menuItem("重置默认布局")) {
                m_showHierarchy = true;
                m_showInspector = true;
                m_showBottomDrawer = true;
                m_hierarchyWidth = 256.0f;
                m_inspectorWidth = 332.0f;
                m_bottomDrawerHeight = 216.0f;
            }
            if (ui::menuItem("纯净游玩模式", "F1")) m_showEditorPanels = false;
            ui::endMenu();
        }

        const auto [dispW, dispH] = ui::displaySize();
        (void)dispH;
        const std::string badge = std::format("VGE 2.4  ·  {}", m_worldName);
        if (dispW > 760.0f) {
            ui::sameLine(dispW - 220.0f);
            ui::textMuted(badge);
        }
        ui::endMainMenuBar();
    }

    void drawMainToolbar(const vge::UiRect& r) {
        namespace ui = vge::ui;
        if (!ui::beginToolbar("##VgeMainToolbar", r.x, r.y, r.w, r.h)) {
            ui::endToolbar();
            return;
        }

        // Left: Transform Gizmo Tools
        ui::pushAccentButton(m_gizmoState.mode == vge::GizmoMode::Translate);
        if (ui::button("平移##tb")) m_gizmoState.mode = vge::GizmoMode::Translate;
        ui::popAccentButton();
        ui::sameLine();
        ui::pushAccentButton(m_gizmoState.mode == vge::GizmoMode::Rotate);
        if (ui::button("旋转##tb")) m_gizmoState.mode = vge::GizmoMode::Rotate;
        ui::popAccentButton();
        ui::sameLine();
        ui::pushAccentButton(m_gizmoState.mode == vge::GizmoMode::Scale);
        if (ui::button("缩放##tb")) m_gizmoState.mode = vge::GizmoMode::Scale;
        ui::popAccentButton();
        ui::sameLine();
        if (ui::button("落地[G]##tb")) dropPlayerUnderCamera();

        // Center: Play-In-Editor Controls (Unity/UE5)
        if (r.w > 780.0f) {
            ui::sameLine(std::max(240.0f, r.w * 0.5f - 108.0f));
        } else {
            ui::sameLine();
        }
        ui::pushButtonColor(0.14f, 0.52f, 0.28f, 1.0f);
        if (ui::button("▶ 游玩 (F1)##tb")) {
            m_showEditorPanels = false;
            m_editorPaused = false;
        }
        ui::popButtonColor();
        ui::sameLine();
        if (m_editorPaused) ui::pushButtonColor(0.76f, 0.52f, 0.12f, 1.0f);
        else ui::pushButtonColor(0.18f, 0.19f, 0.23f, 1.0f);
        if (ui::button(m_editorPaused ? "继续##tb" : "|| 暂停##tb")) {
            m_editorPaused = !m_editorPaused;
            pushLog(m_editorPaused ? "仿真已暂停（支持自由浏览视角与单帧步进）" : "仿真已恢复运行");
        }
        ui::popButtonColor();
        ui::sameLine();
        if (ui::button("▶| 单帧##tb")) {
            m_editorPaused = true;
            m_stepOneFrame = true;
        }

        // Right: Camera / Mount / Wireframe / Live FPS
        if (r.w > 980.0f) {
            ui::sameLine(r.w - 360.0f);
            ui::setNextItemWidth(108.0f);
            static const std::vector<std::string> kModes{"第三人称", "自由飞行", "环绕检视"};
            int mi = static_cast<int>(m_cameraMode);
            if (ui::combo("##tbCam", &mi, kModes)) m_cameraMode = static_cast<CameraMode>(mi);
            ui::sameLine();
            if (ui::button("战马##tb")) {
                if (m_traversal.toggleGroundMount(m_traversal.mode == vge::TraversalMode::Swimming)) syncMountVisual();
            }
            ui::sameLine();
            if (ui::button("应龙##tb")) {
                const bool tight = (m_traversal.activeInteriorKind == vge::InteriorKind::Cave || m_traversal.activeInteriorKind == vge::InteriorKind::Dungeon);
                if (m_traversal.toggleFlyingMount(tight)) syncMountVisual();
            }
            if (m_pbrRenderer->supportsWireframe()) {
                ui::sameLine();
                ui::pushAccentButton(m_pbrRenderer->settings().wireframe);
                if (ui::button("线框##tb")) m_pbrRenderer->settings().wireframe = !m_pbrRenderer->settings().wireframe;
                ui::popAccentButton();
            }
            ui::sameLine();
            const float fps = m_lastDt > 1e-5f ? 1.0f / m_lastDt : 0.0f;
            ui::textColored(0.95f, 0.78f, 0.30f, 1.0f, std::format("{:.0f} FPS", fps));
        }

        ui::endToolbar();
    }

    void drawHierarchyPanel(const vge::UiRect& r) {
        namespace ui = vge::ui;
        if (!ui::beginDockedPane("场景层级 (Hierarchy)##Pane", r.x, r.y, r.w, r.h, true)) {
            ui::endWindow();
            return;
        }

        ui::setNextItemWidth(-1.0f);
        ui::inputText("##HierSearch", m_hierarchySearch);

        static constexpr std::array<const char*, 5> kFilters{"全部", "角色", "光源", "道具", "世界"};
        for (int i = 0; i < 5; ++i) {
            if (i > 0) ui::sameLine();
            ui::pushAccentButton(m_hierarchyFilter == i);
            ui::pushId(8100 + i);
            if (ui::smallButton(kFilters[i])) m_hierarchyFilter = i;
            ui::popId();
            ui::popAccentButton();
        }
        ui::separator();

        auto matchesSearch = [&](std::string_view label) {
            if (m_hierarchySearch.empty()) return true;
            std::string hay(label), needle = m_hierarchySearch;
            std::ranges::transform(hay, hay.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            std::ranges::transform(needle, needle.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return hay.find(needle) != std::string::npos;
        };

        const auto [availW, availH] = ui::getContentRegionAvail();
        (void)availW;
        if (ui::beginChild("##HierTree", 0.0f, std::max(60.0f, availH - 30.0f), true)) {
            // 1. Hero & Mount
            if ((m_hierarchyFilter == 0 || m_hierarchyFilter == 1) && ui::treeNode("主角与坐骑##grp", false, false, true)) {
                if (m_scene.isValid(m_activeCharRoot)) {
                    const std::string hLabel = std::format("● {}##hero", m_scene.tag(m_activeCharRoot).name);
                    if (matchesSearch(hLabel)) {
                        ui::treeNode(hLabel.c_str(), m_selectedEntity == m_activeCharRoot, true);
                        if (ui::isItemClicked()) m_selectedEntity = m_activeCharRoot;
                    }
                }
                if (m_scene.isValid(m_weaponRoot)) {
                    const std::string wLabel = std::format("● 武器: {}##weap", m_scene.tag(m_weaponRoot).name);
                    if (matchesSearch(wLabel)) {
                        ui::treeNode(wLabel.c_str(), m_selectedEntity == m_weaponRoot, true);
                        if (ui::isItemClicked()) m_selectedEntity = m_weaponRoot;
                    }
                }
                ui::treePop();
            }

            // 2. Bosses & Enemies
            if ((m_hierarchyFilter == 0 || m_hierarchyFilter == 1) && !m_combat.enemies.empty()) {
                if (ui::treeNode("首领与敌人##grp", false, false, true)) {
                    for (const auto& e : m_combat.enemies) {
                        const vge::Entity ent{e.entityId};
                        if (!m_scene.isValid(ent)) continue;
                        const std::string label = std::format("{} ({:.0f}/{:.0f})##en{}",
                            e.name, e.hp, e.maxHp, e.id);
                        if (!matchesSearch(e.name)) continue;
                        ui::treeNode(label.c_str(), m_selectedEntity == ent, true);
                        if (ui::isItemClicked()) m_selectedEntity = ent;
                    }
                    ui::treePop();
                }
            }

            // 3. Lights
            if (m_hierarchyFilter == 0 || m_hierarchyFilter == 2) {
                if (ui::treeNode("场景光源##grp", false, false, false)) {
                    for (const auto e : m_scene.entities()) {
                        if (!m_scene.tryGetLight(e)) continue;
                        const std::string name = m_scene.tag(e).name;
                        if (!matchesSearch(name)) continue;
                        const std::string label = std::format("▲ {}##lt{}", name, e.id);
                        ui::treeNode(label.c_str(), m_selectedEntity == e, true);
                        if (ui::isItemClicked()) m_selectedEntity = e;
                    }
                    ui::treePop();
                }
            }

            // 4. Physics Props
            if ((m_hierarchyFilter == 0 || m_hierarchyFilter == 3) && !m_propEntities.empty()) {
                if (ui::treeNode("物理道具##grp", false, false, true)) {
                    for (const auto e : m_propEntities) {
                        if (!m_scene.isValid(e)) continue;
                        const std::string name = m_scene.tag(e).name;
                        if (!matchesSearch(name)) continue;
                        const std::string label = std::format("■ {}##pr{}", name, e.id);
                        ui::treeNode(label.c_str(), m_selectedEntity == e, true);
                        if (ui::isItemClicked()) m_selectedEntity = e;
                    }
                    ui::treePop();
                }
            }

            // 5. World Roots
            if ((m_hierarchyFilter == 0 || m_hierarchyFilter == 4) && !m_worldRoots.empty()) {
                if (ui::treeNode("世界与地形##grp", false, false, false)) {
                    for (const auto e : m_worldRoots) {
                        if (!m_scene.isValid(e)) continue;
                        const std::string name = m_scene.tag(e).name;
                        if (!matchesSearch(name)) continue;
                        const std::string label = std::format("◆ {}##wr{}", name, e.id);
                        ui::treeNode(label.c_str(), m_selectedEntity == e, true);
                        if (ui::isItemClicked()) m_selectedEntity = e;
                    }
                    ui::treePop();
                }
            }
        }
        ui::endChild();

        // Bottom Hierarchy quick actions
        if (ui::smallButton("+光源")) spawnEditorPointLight();
        ui::sameLine();
        if (ui::smallButton("+木箱")) {
            const float yr = vge::radians(m_player.yawDeg);
            const vge::Vec3 fwd{std::sin(yr), 0, std::cos(yr)};
            spawnDynamicProp("crate", m_player.position + fwd * 2.2f + vge::Vec3{0, 1.6f, 0}, fwd * 4.0f + vge::Vec3{0, 2.0f, 0});
        }
        ui::sameLine();
        if (ui::smallButton("+金球")) {
            const float yr = vge::radians(m_player.yawDeg);
            const vge::Vec3 fwd{std::sin(yr), 0, std::cos(yr)};
            spawnDynamicProp("sphere", m_player.position + fwd * 2.2f + vge::Vec3{0, 1.6f, 0}, fwd * 6.0f + vge::Vec3{0, 2.5f, 0});
        }
        ui::sameLine();
        if (ui::smallButton("聚焦")) focusSelectedEntity();
        ui::sameLine();
        if (ui::smallButton("删除")) deleteSelectedEntity();

        ui::endWindow();
    }

    void drawInspectorEntityTab() {
        namespace ui = vge::ui;
        if (!m_scene.isValid(m_selectedEntity)) {
            ui::textMuted("在左侧「场景层级」或 3D 视口左键点击任意对象，即可检视并编辑其组件属性。");
            ui::separator();
            if (ui::button("选中当前主角")) m_selectedEntity = m_activeCharRoot;
            ui::sameLine();
            if (ui::button("新建测试点光源")) spawnEditorPointLight();
            return;
        }

        const vge::Entity sel = m_selectedEntity;
        ui::textColored(0.95f, 0.78f, 0.30f, 1.0f, std::format("对象：{}", m_scene.tag(sel).name));
        ui::sameLine();
        ui::textMuted(std::format("(ID #{})", sel.id));
        if (ui::smallButton("聚焦 [F]")) focusSelectedEntity();
        ui::sameLine();
        if (ui::smallButton("重置变换")) {
            auto& tr = m_scene.transform(sel);
            tr.rotationDeg = {};
            tr.scale = {1.0f, 1.0f, 1.0f};
            if (sel == m_activeCharRoot) {
                m_player.yawDeg = 180.0f;
                syncPlayerEntityTransform();
            }
        }
        if (isDeletableEntity(sel)) {
            ui::sameLine();
            ui::pushButtonColor(0.58f, 0.16f, 0.16f, 1.0f);
            if (ui::smallButton("删除对象")) {
                ui::popButtonColor();
                deleteSelectedEntity();
                return;
            }
            ui::popButtonColor();
        }
        ui::separator();

        // Component: Transform (UE5 / Unity colored XYZ bars)
        if (ui::collapsingHeader("Transform 变换组件", true)) {
            auto& tr = m_scene.transform(sel);
            if (ui::drawVec3Control("位置", &tr.position.x, 0.0f, 0.05f)) {
                if (sel == m_activeCharRoot) {
                    m_player.position = tr.position;
                    m_physics.setCharacterPosition(tr.position);
                } else if (const auto* rb = m_scene.tryGetRigidBody(sel)) {
                    m_physics.setBodyPosition(rb->bodyId, tr.position);
                }
            }
            (void)ui::drawVec3Control("旋转", &tr.rotationDeg.x, 0.0f, 0.5f);
            (void)ui::drawVec3Control("缩放", &tr.scale.x, 1.0f, 0.02f);
        }

        // Component: MeshRenderer & PBR Material
        if (auto* mr = m_scene.tryGetMeshRenderer(sel)) {
            if (ui::collapsingHeader("MeshRenderer 与 PBR 材质", true)) {
                ui::checkbox("可见##mr", &mr->visible);
                ui::sameLine();
                ui::checkbox("投射阴影##mr", &mr->castShadow);
                auto& mat = m_assets->material(mr->material);
                ui::textMuted(std::format("材质：{}", mat.name));
                auto& mp = mat.params;
                bool mc = false;
                mc |= ui::colorEdit3("基础色", &mp.baseColorFactor.x);
                mc |= ui::sliderFloat("金属度", &mp.metallicFactor, 0.0f, 1.0f);
                mc |= ui::sliderFloat("粗糙度", &mp.roughnessFactor, 0.04f, 1.0f);
                mc |= ui::sliderFloat("清漆层", &mp.clearcoatFactor, 0.0f, 1.0f);
                mc |= ui::sliderFloat("次表面散射", &mp.subsurfaceStrength, 0.0f, 1.0f);
                mc |= ui::sliderFloat("边缘光", &mp.rimStrength, 0.0f, 1.5f);
                if (mc) m_assets->syncMaterialToGpu(mr->material);
            }
        }

        // Component: Light
        if (auto* lt = m_scene.tryGetLight(sel)) {
            if (ui::collapsingHeader("Light 光源组件", true)) {
                ui::checkbox("启用光源##lt", &lt->enabled);
                ui::colorEdit3("光照颜色##lt", &lt->color.x);
                ui::sliderFloat("强度##lt", &lt->intensity, 0.0f, 80.0f);
                ui::sliderFloat("影响半径##lt", &lt->range, 1.0f, 100.0f);
            }
        }

        // Component: Animator
        if (auto* anim = m_scene.tryGetAnimator(sel); anim && anim->skeleton != vge::kInvalidSkeletonId) {
            if (ui::collapsingHeader("Animator 骨骼动画", true)) {
                const auto& skel = m_assets->skeleton(anim->skeleton);
                ui::checkbox("播放中##anim", &anim->playing);
                ui::sameLine();
                ui::checkbox("循环##anim", &anim->looping);
                ui::sliderFloat("播放倍速##anim", &anim->playbackSpeed, 0.0f, 3.0f);
                if (!skel.clips.empty()) {
                    std::vector<std::string> clipNames;
                    clipNames.reserve(skel.clips.size());
                    for (const auto& c : skel.clips) clipNames.push_back(c.name);
                    int clipIdx = static_cast<int>(std::min<std::size_t>(anim->currentClip, clipNames.size() - 1));
                    if (ui::combo("动作片段##anim", &clipIdx, clipNames)) {
                        anim->playClip(static_cast<std::uint32_t>(clipIdx), 0.14f, anim->looping, true);
                    }
                }
            }
        }
    }

    void drawInspectorPanel(const vge::UiRect& r) {
        namespace ui = vge::ui;
        if (!ui::beginDockedPane("属性检视器 (Inspector)##Pane", r.x, r.y, r.w, r.h, true)) {
            ui::endWindow();
            return;
        }
        if (ui::beginTabBar("##InspectorTabs")) {
            if (ui::beginTabItem("检视")) {
                drawInspectorEntityTab();
                ui::endTabItem();
            }
            if (ui::beginTabItem("环境")) {
                auto& s = m_pbrRenderer->settings();
                static const std::vector<std::string> kQual{"影视级史诗 (UE5)", "高画质", "性能优先"};
                if (ui::combo("画质预设", &m_activeQualityPreset, kQual)) s.applyQualityPreset(m_activeQualityPreset);
                static const std::vector<std::string> kMoods{"黑风晚霞（黄昏）", "云海破晓（晨曦）", "血月星空（首领）", "水墨青岚（雾景）"};
                if (ui::combo("氛围预设", &m_activeMoodPreset, kMoods)) s.applyMoodPreset(m_activeMoodPreset);

                if (ui::collapsingHeader("天空盒与全局光照 (GI)", true)) {
                    static const std::vector<std::string> kSkyboxes{"黑风晚霞群峰", "云海破晓", "血月星空", "水墨青岚", "自定义 HDRI"};
                    ui::combo("天空盒预设", &s.skyboxPreset, kSkyboxes);
                    ui::textMuted(std::format("当前天空盒：{}", m_pbrRenderer->activeSkyboxName()));
                    ui::checkbox("HDR 立方体天空盒", &s.enableSkyboxCubemap);
                    ui::sameLine();
                    ui::checkbox("程序化穹顶", &s.enableSkyDome);
                    ui::sliderFloat("天空盒旋转", &s.skyboxRotationDeg, -180.0f, 180.0f);
                    ui::sliderFloat("天空盒曝光", &s.skyboxExposure, 0.2f, 3.0f);
                    ui::inputText("HDRI 路径", m_hdriPathInput);
                    if (ui::button("载入 HDRI")) loadHdriSkybox(m_hdriPathInput);
                    ui::sameLine();
                    if (ui::button("重烘焙天空与 SH")) {
                        m_pbrRenderer->rebuildEnvironmentMap();
                        pushLog("已重烘焙 HDR 立方体贴图与 L2 SH9 全局光照");
                    }
                    ui::separator();
                    ui::sliderFloat("全局光照 (GI)", &s.giStrength, 0.0f, 2.5f);
                    ui::sliderFloat("IBL 镜面反射", &s.iblStrength, 0.0f, 2.5f);
                    ui::sliderFloat("天光可见度", &s.skyVisibilityStrength, 0.0f, 1.0f);
                    ui::sliderFloat("多次反弹 GI", &s.multiBounceStrength, 0.0f, 1.5f);
                    ui::checkbox("实时 SSGI", &s.enableSsgi);
                    ui::sliderFloat("SSGI 强度", &s.ssgiIntensity, 0.0f, 2.5f);
                    ui::sliderFloat("SSGI 半径", &s.ssgiRadius, 0.6f, 8.0f);
                    ui::separator();
                    ui::checkbox("动态昼夜循环", &s.enableDynamicTimeOfDay);
                    ui::sliderFloat("当前时间 (h)", &s.timeOfDayHours, 0.0f, 24.0f);
                    ui::sliderFloat("昼夜流速", &s.timeOfDaySpeed, 0.05f, 2.0f);
                    ui::sliderFloat("太阳方位角", &s.sunAzimuthDeg, -180.0f, 180.0f);
                    ui::sliderFloat("太阳高度角", &s.sunElevationDeg, 6.0f, 88.0f);
                    ui::sliderFloat("太阳强度", &s.sunIntensity, 0.5f, 12.0f);
                    ui::colorEdit3("太阳颜色", &s.sunColor.x);
                    ui::colorEdit3("天顶颜色", &s.skyZenithColor.x);
                    ui::colorEdit3("地平线颜色", &s.skyHorizonColor.x);
                    ui::sliderFloat("云层覆盖率", &s.cloudCoverage, 0.0f, 1.0f);
                }
                if (ui::collapsingHeader("级联阴影 (CSM) 与 SSAO", false)) {
                    ui::checkbox("三层 4K 级联阴影", &s.enableShadows);
                    ui::sliderFloat("阴影柔和度", &s.shadowSoftness, 0.3f, 2.5f);
                    ui::sliderFloat("阴影覆盖半径", &s.shadowRadius, 14.0f, 110.0f);
                    ui::checkbox("SSAO 双边滤波", &s.enableSsao);
                    ui::sliderFloat("SSAO 半径", &s.ssaoRadius, 0.15f, 2.0f);
                    ui::sliderFloat("SSAO 强度", &s.ssaoIntensity, 0.0f, 2.0f);
                }
                if (ui::collapsingHeader("高度雾、丁达尔光与泛光", false)) {
                    ui::checkbox("指数高度雾", &s.enableFog);
                    ui::colorEdit3("雾效颜色", &s.fogColor.x);
                    ui::sliderFloat("雾气浓度", &s.fogDensity, 0.0f, 0.035f);
                    ui::sliderFloat("米氏散射", &s.fogMieScatter, 0.0f, 1.6f);
                    ui::checkbox("体积丁达尔光", &s.enableGodRays);
                    ui::sliderFloat("丁达尔光权重", &s.godRayWeight, 0.0f, 1.0f);
                    ui::checkbox("HDR 泛光", &s.enableBloom);
                    ui::sliderFloat("泛光阈值", &s.bloomThreshold, 0.4f, 3.0f);
                    ui::sliderFloat("泛光强度", &s.bloomIntensity, 0.0f, 1.5f);
                }
                if (ui::collapsingHeader("色彩分级与抗锯齿", false)) {
                    static const std::vector<std::string> kTm{"ACES 电影色调", "AgX 影院色调 (UE5)", "Reinhard 扩展"};
                    ui::combo("色调映射", &s.toneMapper, kTm);
                    ui::checkbox("启用色调映射", &s.enableToneMapping);
                    ui::checkbox("FXAA 抗锯齿", &s.enableFxaa);
                    ui::checkbox("视锥体剔除", &s.enableFrustumCulling);
                    if (m_pbrRenderer->supportsWireframe()) ui::checkbox("线框模式", &s.wireframe);
                    ui::sliderFloat("曝光度", &s.exposure, 0.25f, 3.0f);
                    ui::sliderFloat("对比度", &s.contrast, 0.7f, 1.5f);
                    ui::sliderFloat("饱和度", &s.saturation, 0.0f, 1.8f);
                    ui::sliderFloat("冷暖色温", &s.colorTempShift, -0.5f, 0.5f);
                    ui::sliderFloat("暗角强度", &s.vignetteStrength, 0.0f, 0.8f);
                    ui::sliderFloat("胶片颗粒", &s.filmGrain, 0.0f, 0.06f);
                    ui::sliderFloat("色散像差", &s.chromaticAberration, 0.0f, 0.01f);
                }
                ui::separator();
                ui::inputText("配置 JSON", m_graphicsConfigPath);
                if (ui::button("保存预设##graphics")) {
                    try { vge::saveGraphicsConfig(m_graphicsConfigPath, s); pushLog("已保存画质预设"); }
                    catch (const std::exception& e) { pushLog(e.what(), ConsoleLogLevel::Error); }
                }
                ui::sameLine();
                if (ui::button("载入预设##graphics")) {
                    try { s = vge::loadGraphicsConfig(m_graphicsConfigPath); pushLog("已载入画质预设"); }
                    catch (const std::exception& e) { pushLog(e.what(), ConsoleLogLevel::Error); }
                }
                ui::endTabItem();
            }
            if (ui::beginTabItem("角色")) {
                if (ui::button("血精灵（默认）")) (void)loadBloodElfHero();
                ui::sameLine();
                if (ui::button("天命人（精雕）")) loadDestinedOneHero();
                ui::sameLine();
                if (ui::button("魔兽骑士")) loadCharacterFromPath(m_assetDir / "wow_demo" / "HeroKnight.m2", 1.0f);
                ui::inputText("角色路径", m_charPathInput);
                if (ui::button("异步载入角色")) scheduleAsyncCharacterLoad(m_charPathInput);
                if (ui::sliderFloat("朝向偏角", &m_player.modelYawOffsetDeg, -180.0f, 180.0f)) syncPlayerEntityTransform();
                if (ui::button("翻转朝向 180°")) {
                    m_player.modelYawOffsetDeg += 180.0f;
                    if (m_player.modelYawOffsetDeg > 180.0f) m_player.modelYawOffsetDeg -= 360.0f;
                    syncPlayerEntityTransform();
                }
                ui::separator();
                ui::text("骨骼挂点武器装备");
                if (ui::button("如意金箍棒")) equipWeapon(EquippedWeaponKind::RuyiStaff);
                ui::sameLine();
                if (ui::button("轩辕剑")) equipWeapon(EquippedWeaponKind::XuanYuanBlade);
                ui::sameLine();
                if (ui::button("卸下")) equipWeapon(EquippedWeaponKind::None);
                ui::inputText("自定义武器", m_weaponPathInput);
                if (ui::button("装备自定义 .glb/.obj")) equipWeapon(EquippedWeaponKind::CustomFile, m_weaponPathInput);
                if (!m_boneNames.empty()) {
                    if (ui::combo("手持骨骼", &m_weaponBoneIndex, m_boneNames)) syncWeaponAttachment();
                }
                bool wChanged = false;
                wChanged |= ui::drawVec3Control("挂点偏移", &m_weaponOffsetPos.x, 0.0f, 0.01f);
                wChanged |= ui::drawVec3Control("挂点旋转", &m_weaponOffsetRot.x, 0.0f, 1.0f);
                wChanged |= ui::sliderFloat("武器缩放", &m_weaponScale, 0.2f, 2.5f);
                if (wChanged) syncWeaponAttachment();
                ui::endTabItem();
            }
            if (ui::beginTabItem("世界与战斗")) {
                if (ui::collapsingHeader("武侠战斗与打击感", true)) {
                    ui::text(std::format("{} | {:.0f}/300（{}豆）",
                        vge::stanceName(m_combat.player.stance), m_combat.player.focusPoints, m_combat.player.focusOrbs()));
                    ui::progressBar(m_combat.player.focusPoints / 300.0f, "蓄力棍势");
                    if (ui::button("劈棍##st")) m_combat.player.stance = vge::WuxiaStance::Smash;
                    ui::sameLine();
                    if (ui::button("立棍##st")) m_combat.player.stance = vge::WuxiaStance::Pillar;
                    ui::sameLine();
                    if (ui::button("戳棍##st")) m_combat.player.stance = vge::WuxiaStance::Thrust;
                    if (ui::button("重置首领")) spawnBossEncounter();
                    ui::sameLine();
                    if (ui::button("土地庙休整")) m_combat.restAtShrine(m_player.position);
                    ui::sameLine();
                    if (ui::button("+3豆")) m_combat.player.addFocus(300.0f);
                    ui::checkbox("木桩模式", &m_combat.enemiesPassiveDummy);
                    ui::sameLine();
                    ui::checkbox("无敌模式", &m_combat.player.godMode);
                    ui::sliderFloat("定帧倍率", &m_combat.cameraJuice.hitstopScale, 0.0f, 2.0f);
                    ui::sliderFloat("震镜倍率", &m_combat.cameraJuice.shakeScale, 0.0f, 2.0f);
                }
                if (ui::collapsingHeader("无缝世界与传送", true)) {
                    if (ui::button("无缝大世界##wd")) { loadSeamlessOpenWorld(); spawnOpenWorldBosses(); }
                    ui::sameLine();
                    if (ui::button("黑风禅院##wd")) { loadBlackWindTemple(); spawnBossEncounter(); }
                    if (ui::button("暴风城##wd")) loadStormwindPlazaDemo();
                    ui::sameLine();
                    if (ui::button("工作室##wd")) loadStudioFloor();
                    if (m_isOpenWorldActive) {
                        const auto lms = vge::openWorldLandmarks();
                        for (std::size_t i = 0; i < lms.size(); ++i) {
                            if (i % 2 == 1) ui::sameLine();
                            if (ui::smallButton(lms[i].name.c_str())) teleportPlayerTo(lms[i].teleportPos, lms[i].yawDeg, lms[i].name);
                        }
                    }
                    ui::inputText("世界路径", m_worldPathInput);
                    if (ui::button("异步载入世界")) scheduleAsyncWorldLoad(m_worldPathInput);
                    ui::sameLine();
                    ui::checkbox("追加模式", &m_appendWorldMode);
                    if (ui::button("+添加地面")) addOrUpdateGroundPlane(m_customGroundY);
                    ui::sameLine();
                    if (ui::button("落至镜头[G]")) dropPlayerUnderCamera();
                    ui::checkbox("Jolt 角色控制", &m_useJoltCharacter);
                    ui::checkbox("相机防穿墙", &m_enableCameraCollision);
                    ui::inputText("场景文件", m_sceneFilePath);
                    if (ui::button("保存 .vgescene##wd")) saveCurrentScene(m_sceneFilePath);
                    ui::sameLine();
                    if (ui::button("载入 .vgescene##wd")) loadSavedScene(m_sceneFilePath);
                }
                if (ui::collapsingHeader("音频混音台", false)) {
                    bool muted = m_audio.isMuted();
                    if (ui::checkbox("全局静音", &muted)) m_audio.setMuted(muted);
                    float mv = m_audio.masterVolume();
                    if (ui::sliderFloat("主音量", &mv, 0.0f, 1.5f)) m_audio.setMasterVolume(mv);
                    if (ui::sliderFloat("音乐音量", &m_bgmVolume, 0.0f, 1.0f)) m_audio.setBgmVolume(m_bgmVolume);
                    if (ui::button("播放 BGM")) (void)m_audio.playBgm(m_bgmPath, m_bgmVolume, true);
                    ui::sameLine();
                    if (ui::button("停止 BGM")) m_audio.stopBgm();
                    if (ui::button("试听铜头")) m_audio.playSfx2D(m_sfxRockSolid, 0.8f);
                    ui::sameLine();
                    if (ui::button("试听定身")) m_audio.playSfx2D(m_sfxImmobilize, 0.8f);
                }
                ui::endTabItem();
            }
            ui::endTabBar();
        }
        ui::endWindow();
    }

    void drawContentBrowserCardGrid() {
        namespace ui = vge::ui;
        const auto [availW, availH] = ui::getContentRegionAvail();
        (void)availH;
        const float leftTreeW = std::clamp(availW * 0.17f, 124.0f, 185.0f);

        // Left Sub-Pane: Type & Root Directory Tree (Unity Project Style)
        if (ui::beginChild("##CbLeft", leftTreeW, -1.0f, true)) {
            ui::textMuted("资源分类");
            static constexpr std::array<const char*, 6> kTypeLabels{"全部资源", "模型资产", "贴图纹理", "天空盒 HDR", "音频音效", "场景文件"};
            for (int i = 0; i < 6; ++i) {
                ui::pushId(9400 + i);
                if (ui::selectable(kTypeLabels[i], m_resTypeFilter == i)) m_resTypeFilter = i;
                ui::popId();
            }
            ui::separator();
            ui::textMuted("监控目录");
            for (const auto& rt : m_resources.roots()) {
                ui::text(std::format("◆ {}", rt.label));
            }
        }
        ui::endChild();
        ui::sameLine();

        // Right Sub-Pane: Toolbar + UE5 Card Grid
        if (ui::beginChild("##CbRight", 0.0f, -1.0f, false)) {
            ui::setNextItemWidth(180.0f);
            ui::inputText("##CbSearch", m_resSearchInput);
            ui::sameLine();
            ui::checkbox("仅已加载", &m_resLoadedOnly);
            ui::sameLine();
            if (ui::smallButton("刷新扫描")) {
                const std::size_t n = m_resources.scanAllRoots();
                pushLog(std::format("资源扫描完成：共 {} 个文件", n));
            }
            ui::sameLine();
            if (ui::smallButton("热重载贴图")) {
                const std::size_t n = hotReloadModifiedTextures();
                pushLog(n > 0 ? std::format("已热重载 {} 张贴图", n) : "暂无待热重载贴图");
            }
            ui::sameLine();
            if (ui::smallButton("清理缓存")) {
                const std::size_t ev = m_assets->evictMissingTextureCacheEntries();
                const std::size_t rs = m_resources.releaseUnusedEntries();
                pushLog(std::format("清理 {} 条失效缓存，重置 {} 条未引用记录", ev, rs));
            }
            ui::sameLine();
            const auto st = m_resources.computeStats(m_assets.get());
            ui::textMuted(std::format("显存 {}/{}",
                vge::formatByteSize(st.totalGpuBytes), vge::formatByteSize(st.budgetBytes)));

            const auto entries = m_resources.query(static_cast<vge::ResourceType>(m_resTypeFilter), m_resSearchInput, m_resLoadedOnly);
            if (ui::beginChild("##CbCards", 0.0f, -1.0f, true)) {
                const auto [gridW, gridH] = ui::getContentRegionAvail();
                (void)gridH;
                constexpr float cardW = 148.0f;
                constexpr float cardH = 86.0f;
                const int cols = std::max(1, static_cast<int>((gridW + 6.0f) / (cardW + 6.0f)));
                const std::size_t showCount = std::min<std::size_t>(entries.size(), 96);

                for (std::size_t i = 0; i < showCount; ++i) {
                    const auto* e = entries[i];
                    if (i % static_cast<std::size_t>(cols) != 0) ui::sameLine();
                    ui::pushId(static_cast<int>(e->id));
                    if (ui::beginChild("##card", cardW, cardH, true)) {
                        // Color-coded type bar (UE5 Content Browser aesthetic)
                        float cr = 0.45f, cg = 0.50f, cb = 0.58f;
                        if (e->type == vge::ResourceType::Model)        { cr = 0.24f; cg = 0.58f; cb = 0.96f; }
                        else if (e->type == vge::ResourceType::Texture) { cr = 0.22f; cg = 0.78f; cb = 0.46f; }
                        else if (e->type == vge::ResourceType::Hdri)    { cr = 0.94f; cg = 0.62f; cb = 0.16f; }
                        else if (e->type == vge::ResourceType::Audio)   { cr = 0.70f; cg = 0.40f; cb = 0.92f; }
                        else if (e->type == vge::ResourceType::Scene)   { cr = 0.92f; cg = 0.76f; cb = 0.24f; }
                        ui::drawCardHeaderBar(cr, cg, cb, 4.0f);

                        std::string shortName = e->displayName;
                        if (shortName.size() > 16) shortName = shortName.substr(0, 14) + "…";
                        ui::text(shortName);
                        if (ui::isItemHovered()) ui::setTooltip(e->relativePath);

                        float sr = 0.58f, sg = 0.64f, sb = 0.72f;
                        if (e->status == vge::ResourceStatus::Loaded)        { sr = 0.34f; sg = 0.88f; sb = 0.54f; }
                        else if (e->status == vge::ResourceStatus::Modified) { sr = 1.00f; sg = 0.76f; sb = 0.22f; }
                        else if (e->status == vge::ResourceStatus::Failed)   { sr = 1.00f; sg = 0.34f; sb = 0.32f; }
                        ui::textColored(sr, sg, sb, 1.0f, std::format("● {}", vge::resourceStatusName(e->status)));
                        ui::sameLine();
                        ui::textMuted(vge::formatByteSize(e->fileSizeBytes));

                        if (e->type == vge::ResourceType::Model) {
                            if (ui::smallButton("角色")) { m_charPathInput = e->fullPath.string(); scheduleAsyncCharacterLoad(e->fullPath); }
                            ui::sameLine();
                            if (ui::smallButton("场景")) { m_worldPathInput = e->fullPath.string(); scheduleAsyncWorldLoad(e->fullPath); }
                            ui::sameLine();
                            if (ui::smallButton("武器")) { m_weaponPathInput = e->fullPath.string(); equipWeapon(EquippedWeaponKind::CustomFile, m_weaponPathInput); }
                        } else if (e->type == vge::ResourceType::Texture) {
                            if (ui::smallButton("应用")) applySkinTextureFromPath(e->fullPath);
                            ui::sameLine();
                            if (ui::smallButton("重载")) {
                                if (m_assets->reloadCachedTexture(e->fullPath)) {
                                    m_resources.markLoaded(e->fullPath);
                                    pushLog(std::format("已热重载贴图「{}」", e->displayName));
                                }
                            }
                        } else if (e->type == vge::ResourceType::Hdri) {
                            if (ui::smallButton("设为天空盒")) { m_hdriPathInput = e->fullPath.string(); loadHdriSkybox(e->fullPath); }
                        } else if (e->type == vge::ResourceType::Audio) {
                            if (ui::smallButton("试听")) m_audio.playSfx2D(e->fullPath, 0.85f);
                            ui::sameLine();
                            if (ui::smallButton("BGM")) {
                                m_bgmPath = e->fullPath;
                                (void)m_audio.playBgm(m_bgmPath, m_bgmVolume, true);
                                m_resources.markLoaded(e->fullPath);
                                pushLog(std::format("正在播放「{}」", e->displayName));
                            }
                        } else if (e->type == vge::ResourceType::Scene) {
                            if (ui::smallButton("载入场景")) { m_sceneFilePath = e->fullPath.string(); loadSavedScene(e->fullPath); }
                        }
                    }
                    ui::endChild();
                    ui::popId();
                }
            }
            ui::endChild();
        }
        ui::endChild();
    }

    void drawBottomDrawerPanel(const vge::UiRect& r) {
        namespace ui = vge::ui;
        if (!ui::beginDockedPane("##VgeBottomDrawer", r.x, r.y, r.w, r.h, false)) {
            ui::endWindow();
            return;
        }
        if (ui::beginTabBar("##BottomTabs")) {
            if (ui::beginTabItem("内容浏览器")) {
                drawContentBrowserCardGrid();
                ui::endTabItem();
            }
            if (ui::beginTabItem("控制台")) {
                bool showInfo = (m_consoleLevelMask & 1) != 0;
                bool showWarn = (m_consoleLevelMask & 2) != 0;
                bool showErr  = (m_consoleLevelMask & 4) != 0;
                if (ui::checkbox("信息##log", &showInfo)) m_consoleLevelMask = (m_consoleLevelMask & ~1) | (showInfo ? 1 : 0);
                ui::sameLine();
                if (ui::checkbox("警告##log", &showWarn)) m_consoleLevelMask = (m_consoleLevelMask & ~2) | (showWarn ? 2 : 0);
                ui::sameLine();
                if (ui::checkbox("错误##log", &showErr))  m_consoleLevelMask = (m_consoleLevelMask & ~4) | (showErr  ? 4 : 0);
                ui::sameLine();
                ui::setNextItemWidth(180.0f);
                ui::inputText("##LogSearch", m_consoleSearch);
                ui::sameLine();
                if (ui::smallButton("清空日志")) m_consoleLogs.clear();

                if (ui::beginChild("##LogList", 0.0f, -1.0f, true)) {
                    for (const auto& entry : m_consoleLogs) {
                        const int bit = (entry.level == ConsoleLogLevel::Info) ? 1
                                      : (entry.level == ConsoleLogLevel::Warn) ? 2 : 4;
                        if ((m_consoleLevelMask & bit) == 0) continue;
                        if (!m_consoleSearch.empty() && entry.message.find(m_consoleSearch) == std::string::npos) continue;

                        if (entry.level == ConsoleLogLevel::Error) {
                            ui::textColored(1.0f, 0.36f, 0.34f, 1.0f, std::format("[{}] [错误] {}", entry.timestamp, entry.message));
                        } else if (entry.level == ConsoleLogLevel::Warn) {
                            ui::textColored(1.0f, 0.78f, 0.24f, 1.0f, std::format("[{}] [警告] {}", entry.timestamp, entry.message));
                        } else {
                            ui::textMuted(std::format("[{}] [信息] {}", entry.timestamp, entry.message));
                        }
                    }
                }
                ui::endChild();
                ui::endTabItem();
            }
            if (ui::beginTabItem("渲染与性能")) {
                const auto [availW, availH] = ui::getContentRegionAvail();
                (void)availH;
                if (ui::beginChild("##ProfLeft", std::min(340.0f, availW * 0.38f), -1.0f, true)) {
                    const float fps = m_lastDt > 1e-5f ? 1.0f / m_lastDt : 0.0f;
                    ui::text(std::format("帧率：{:.1f} ({:.2f} ms) | 倍率：{:.2f}x", fps, m_lastDt * 1000.0f, m_combat.worldTimeScale()));
                    ui::textMuted(context().deviceProperties().deviceName.data());
                    ui::plotLines("帧耗时", m_frameTimes, 0.0f, 33.3f, 44.0f);
                    const auto st = allocator().stats();
                    ui::text(std::format("绘制 {} | 剔除 {} | 火花 {}", m_pbrRenderer->lastDrawnMeshes(), m_pbrRenderer->lastCulledMeshes(), m_vfx.activeParticleCount()));
                    ui::text(std::format("VMA 显存：{} 次 ({:.2f} MB)", st.allocationCount, static_cast<double>(st.usedBytes) / (1024.0 * 1024.0)));
                }
                ui::endChild();
                ui::sameLine();
                if (ui::beginChild("##ProfRight", 0.0f, -1.0f, false)) {
                    const auto& rg = m_pbrRenderer->renderGraph();
                    ui::textMuted(std::format("RenderGraph Sync2 屏障：{} / 帧（共 {} 个通道）", rg.lastBarrierCount(), rg.passSummaries().size()));
                    if (ui::beginTable("##RgTable", 4, true, -1.0f)) {
                        ui::tableSetupColumn("通道名称", 0.0f, true);
                        ui::tableSetupColumn("读取", 54.0f, false);
                        ui::tableSetupColumn("写入", 54.0f, false);
                        ui::tableSetupColumn("屏障", 54.0f, false);
                        ui::tableHeadersRow();
                        for (const auto& p : rg.passSummaries()) {
                            ui::tableNextRow();
                            ui::tableNextColumn(); ui::text(p.name);
                            ui::tableNextColumn(); ui::textMuted(std::format("{}", p.readCount));
                            ui::tableNextColumn(); ui::textMuted(std::format("{}", p.writeCount));
                            ui::tableNextColumn(); ui::textColored(0.95f, 0.78f, 0.30f, 1.0f, std::format("{}", p.barrierCount));
                        }
                        ui::endTable();
                    }
                }
                ui::endChild();
                ui::endTabItem();
            }
            if (ui::beginTabItem("GPU 资源")) {
                const auto [availW, availH] = ui::getContentRegionAvail();
                (void)availH;
                if (ui::beginChild("##GpuMeshPane", availW * 0.5f - 4.0f, -1.0f, false)) {
                    const auto& meshes = m_assets->meshes();
                    ui::textMuted(std::format("网格资产（共 {} 项）", meshes.size()));
                    if (ui::beginTable("##MeshTbl", 3, true, -1.0f)) {
                        ui::tableSetupColumn("名称", 0.0f, true);
                        ui::tableSetupColumn("顶点", 70.0f, false);
                        ui::tableSetupColumn("三角面", 70.0f, false);
                        ui::tableHeadersRow();
                        for (const auto& m : meshes) {
                            ui::tableNextRow();
                            ui::tableNextColumn(); ui::text(m.name);
                            ui::tableNextColumn(); ui::textMuted(std::format("{}", m.vertexCount));
                            ui::tableNextColumn(); ui::textMuted(std::format("{}", m.indexCount / 3));
                        }
                        ui::endTable();
                    }
                }
                ui::endChild();
                ui::sameLine();
                if (ui::beginChild("##GpuMatPane", 0.0f, -1.0f, false)) {
                    const auto& mats = m_assets->materials();
                    ui::textMuted(std::format("材质资产（共 {} 项）", mats.size()));
                    if (ui::beginTable("##MatTbl", 3, true, -1.0f)) {
                        ui::tableSetupColumn("名称", 0.0f, true);
                        ui::tableSetupColumn("金属度", 64.0f, false);
                        ui::tableSetupColumn("粗糙度", 64.0f, false);
                        ui::tableHeadersRow();
                        for (const auto& mat : mats) {
                            ui::tableNextRow();
                            ui::tableNextColumn(); ui::text(mat.name);
                            ui::tableNextColumn(); ui::textMuted(std::format("{:.2f}", mat.params.metallicFactor));
                            ui::tableNextColumn(); ui::textMuted(std::format("{:.2f}", mat.params.roughnessFactor));
                        }
                        ui::endTable();
                    }
                }
                ui::endChild();
                ui::endTabItem();
            }
            ui::endTabBar();
        }
        ui::endWindow();
    }

    void drawStatusBar(const vge::UiRect& r) {
        namespace ui = vge::ui;
        if (!ui::beginStatusBar("##VgeStatusBar", r.x, r.y, r.w, r.h)) {
            ui::endStatusBar();
            return;
        }
        ui::textColored(0.32f, 0.88f, 0.54f, 1.0f, "●");
        ui::sameLine();
        ui::textMuted(m_statusMsg.empty() ? "就绪" : m_statusMsg);
        if (r.w > 860.0f) {
            const auto st = m_resources.computeStats(m_assets.get());
            const auto [cx, cz] = m_openWorld.currentChunkCoords();
            const std::string rightInfo = m_isOpenWorldActive
                ? std::format("网格 {} | 贴图 {} | 显存 {} | 区块 ({},{}) | F1 纯净游玩",
                    st.assetMem.meshCount, st.assetMem.textureCount, vge::formatByteSize(st.totalGpuBytes), cx, cz)
                : std::format("网格 {} | 贴图 {} | 显存 {} | F1 纯净游玩",
                    st.assetMem.meshCount, st.assetMem.textureCount, vge::formatByteSize(st.totalGpuBytes));
            ui::sameLine(std::max(360.0f, r.w - 380.0f));
            ui::textMuted(rightInfo);
        }
        ui::endStatusBar();
    }

    std::filesystem::path m_shaderDir;
    std::filesystem::path m_assetDir;

    std::unique_ptr<vge::AssetManager> m_assets;
    std::unique_ptr<vge::PbrRenderer> m_pbrRenderer;
    std::unique_ptr<vge::ImGuiLayer> m_imgui;

    vge::JobSystem m_jobs;
    vge::ResourceManager m_resources;
    std::string m_resSearchInput;
    std::string m_resAddRootInput;
    int m_resTypeFilter = 0;
    bool m_resLoadedOnly = false;
    float m_hotReloadCheckTimer = 0.0f;
    vge::AudioEngine m_audio;
    vge::PhysicsWorld m_physics;
    vge::CollisionWorld m_collision{4.0f};
    vge::CharacterController m_player{};
    vge::CombatSystem m_combat;
    vge::CombatVfxSystem m_vfx;
    std::vector<vge::VfxVertex> m_vfxVertices;
    vge::Scene m_scene;

    vge::MeshId m_crateMesh = vge::kInvalidAssetId;
    vge::MeshId m_sphereMesh = vge::kInvalidAssetId;
    vge::MaterialId m_crateMat = vge::kInvalidAssetId;
    vge::MaterialId m_ballMat = vge::kInvalidAssetId;

    vge::WuxiaWeaponAsset m_ruyiStaffWeapon{};
    vge::WuxiaWeaponAsset m_xuanYuanWeapon{};
    vge::WuxiaWeaponAsset m_bossGlaiveWeapon{};
    vge::WuxiaWeaponAsset m_guardSpearWeapon{};
    std::vector<vge::Entity> m_enemyWeaponRoots;
    float m_spellCastAnimTimer = 0.0f;
    EquippedWeaponKind m_equippedWeaponKind = EquippedWeaponKind::RuyiStaff;
    vge::Entity m_weaponRoot = vge::kNullEntity;
    int m_weaponBoneIndex = 0;
    vge::Vec3 m_weaponOffsetPos{0.0f, 0.0f, 0.0f};
    vge::Vec3 m_weaponOffsetRot{0.0f, 0.0f, 0.0f};
    float m_weaponScale = 1.0f;
    vge::Vec3 m_weaponHiltLocal{0.0f, -0.75f, 0.0f};
    vge::Vec3 m_weaponTipLocal{0.0f, 1.45f, 0.0f};
    std::vector<std::string> m_boneNames;
    std::string m_weaponPathInput;
    std::string m_hdriPathInput;

    vge::Entity m_impactLightEntity = vge::kNullEntity;
    float m_impactLightTimer = 0.0f, m_impactLightMaxDur = 0.14f, m_impactLightPeak = 20.0f;
    float m_emberSpawnAccum = 0.0f;
    std::size_t m_emberIdx = 0;

    std::vector<vge::Entity> m_worldRoots;
    std::vector<vge::Entity> m_propEntities;
    vge::Entity m_customGroundEntity = vge::kNullEntity;
    vge::Entity m_activeCharRoot = vge::kNullEntity;
    vge::Entity m_selectedEntity = vge::kNullEntity;
    std::uint32_t m_propCounter = 0;

    vge::AABB m_worldBounds{};
    vge::Vec3 m_worldAppliedOffset{};
    bool m_hasWorldOffset = false, m_appendWorldMode = false, m_nearShrine = false;
    float m_customGroundY = 0.0f;
    std::string m_worldName = "黑风山观音禅院";
    std::string m_currentWorldKind = "blackwind_temple";
    std::string m_currentWorldPath, m_currentCharPath;
    std::string m_sceneFilePath = "blackwind_scene.vgescene";
    std::string m_graphicsConfigPath = "vge_graphics.json";
    int m_activeQualityPreset = 0, m_activeMoodPreset = 0;

    std::filesystem::path m_sfxFootstep, m_sfxJump, m_sfxLand, m_sfxChime, m_bgmPath;
    std::filesystem::path m_sfxWhooshLight, m_sfxWhooshHeavy, m_sfxHitLight, m_sfxHitHeavy, m_sfxParry, m_sfxDodge;
    std::filesystem::path m_sfxImmobilize, m_sfxRockSolid, m_sfxCloudStep, m_sfxGourdHeal, m_sfxPerfDodge;
    float m_bgmVolume = 0.24f, m_footstepTimer = 0.0f;
    std::string m_currentZoneName = "黑风山观音禅院", m_discoveryBanner;
    float m_discoveryBannerAlpha = 0.0f;

    CameraMode m_cameraMode = CameraMode::WowPlayCharacter;
    bool m_showEditorPanels = true, m_useJoltCharacter = true, m_enableCameraCollision = true;
    float m_orbitYawDeg = 0.0f, m_orbitPitchDeg = 16.0f, m_thirdPersonDist = 6.8f, m_smoothedCamDist = 6.8f;
    vge::Vec3 m_flyPos{0.0f, 12.0f, 22.0f};
    float m_flyYawDeg = 180.0f, m_flyPitchDeg = -18.0f, m_flySpeed = 24.0f;
    vge::Vec3 m_lastCameraEye{0.0f, 5.0f, 14.0f};

    vge::GizmoState m_gizmoState{};
    bool m_gizmoInteracting = false, m_mouseDragging = false;
    double m_lastMouseX = 0.0, m_lastMouseY = 0.0;
    bool m_pickMouseDown = false, m_pickCandidate = false;
    double m_pickPressX = 0.0, m_pickPressY = 0.0;

    bool m_prevSpaceDown = false, m_prevLightDown = false, m_prevHeavyDown = false, m_prevDodgeDown = false;
    bool m_prevGDown = false, m_prevTabDown = false, m_prevZDown = false, m_prevHDown = false;
    bool m_prevMDown = false, m_prevVDown = false;
    bool m_prevF1Down = false, m_prevF2Down = false, m_prevFDown = false;
    bool m_showHierarchy = true, m_showInspector = true, m_showBottomDrawer = true;
    bool m_editorPaused = false, m_stepOneFrame = false;
    float m_hierarchyWidth = 256.0f, m_inspectorWidth = 332.0f, m_bottomDrawerHeight = 216.0f;
    int m_hierarchyFilter = 0, m_consoleLevelMask = 7;
    std::string m_hierarchySearch, m_consoleSearch;
    std::deque<ConsoleLogEntry> m_consoleLogs;
    std::vector<vge::Entity> m_editorLightEntities;
    std::uint32_t m_editorLightCounter = 0;
    std::array<bool, 6> m_prevKey{};

    vge::TraversalController m_traversal;
    vge::OpenWorldStreamer m_openWorld;
    bool m_isOpenWorldActive = false;
    std::vector<vge::WaterVolumeDef> m_waterVolumes;
    std::vector<vge::InteriorZoneDef> m_interiorZones;
    std::vector<vge::PhysicsBodyId> m_openWorldStaticBodies;
    vge::MountVisualRig m_mountRig{};
    vge::TraversalMode m_spawnedMountKind = vge::TraversalMode::OnFoot;
    float m_traversalVfxTimer = 0.0f;

    std::string m_worldPathInput, m_charPathInput, m_skinPathInput, m_statusMsg;
    bool m_autoLocomotionAnim = true;
    float m_crossFadeSec = 0.16f;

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
        WuxiaEngineApp app(std::move(shaderDir), std::move(assetDir));
        app.run();
        return 0;
    } catch (const std::exception& e) {
        std::println(std::cerr, "[Fatal Error] {}", e.what());
        return 1;
    }
}
