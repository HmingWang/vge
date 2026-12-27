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

class WuxiaEngineApp final : public vge::Application {
public:
    WuxiaEngineApp(std::filesystem::path shaderDir, std::filesystem::path assetDir)
        : vge::Application(vge::AppConfig{
            .window = {
                .title = "VGE 2.2 Engine | Vulkan 1.3 (HDR Skybox + SH9/IBL + SSGI + CSM + AgX) | Wuxia Action Studio",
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

        // Boot straight into 黑风山 · 观音禅院 (Black Wind Mountain Temple)!
        loadBlackWindTemple();

        // Boot with high-detail sculpted AAA Destined One (天命人) wielding Ruyi Golden-Banded Staff!
        m_charPathInput = (m_assetDir / "wow_demo" / "HeroKnight.m2").string();
        m_skinPathInput = (m_assetDir / "wow_demo" / "HeroHordeAlt.blp").string();
        loadDestinedOneHero();
        equipWeapon(EquippedWeaponKind::RuyiStaff);

        // Spawn destructible-looking Jolt Physics crates near the courtyard stairs
        spawnDynamicProp("crate", {-4.2f, 0.6f, 4.8f}, {});
        spawnDynamicProp("crate", {-4.2f, 1.5f, 4.8f}, {});
        spawnDynamicProp("sphere", {4.4f, 1.6f, 5.2f}, {});

        // Spawn 2-Phase Boss ("Black Wind Sovereign") + 2 Temple Guards!
        spawnBossEncounter();

        std::println("[VGE 2.0] Ready! [J]=5-Combo | [K]=Focus Heavy | [L]=Perfect Dodge | [C]=Parry | [Z]=Stance | [1-4]=Spells | [H]=Shrine | [F1]=UE5 Studio");
    }

    void onUpdate(float rawDt) override {
        m_lastDt = rawDt;
        m_frameTimes[m_frameTimeIdx] = rawDt * 1000.0f;
        m_frameTimeIdx = (m_frameTimeIdx + 1) % m_frameTimes.size();

        m_jobs.pumpMainThread(4);
        m_audio.update();

        const bool kbBlocked = m_imgui->wantCaptureKeyboard();
        if (!kbBlocked && window().isKeyDown(vge::Key::Escape)) {
            window().requestClose();
        }

        // F1 toggles Pure Game HUD vs Unreal Configuration Studio
        const bool f1Down = window().isKeyDown(vge::Key::F1);
        if (f1Down && !m_prevF1Down) m_showEditorPanels = !m_showEditorPanels;
        m_prevF1Down = f1Down;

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
                    m_statusMsg = std::format("Locked onto {}", le->name);
                    m_audio.playSfx2D(m_sfxChime, 0.35f, 1.45f);
                }
            } else {
                m_statusMsg = "Lock-On released";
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

        // [1-6] Wuxia Spell & Utility Bar hotkeys
        if (!kbBlocked) {
            checkHotkey(window().isKeyDown(vge::Key::Key1), m_prevKey[0], 1);
            checkHotkey(window().isKeyDown(vge::Key::Key2), m_prevKey[1], 2);
            checkHotkey(window().isKeyDown(vge::Key::Key3), m_prevKey[2], 3);
            checkHotkey(window().isKeyDown(vge::Key::Key4), m_prevKey[3], 4);
            checkHotkey(window().isKeyDown(vge::Key::Key5), m_prevKey[4], 5);
            checkHotkey(window().isKeyDown(vge::Key::Key6), m_prevKey[5], 6);
        }

        // Apply bullet-time slow motion (Perfect Dodge / See-Through!) to world simulation
        const float timeScale = m_combat.worldTimeScale();
        const float worldDt = rawDt * timeScale;

        m_physics.step(worldDt);
        m_scene.syncRigidBodiesFromPhysics(m_physics);

        if (m_cameraMode == CameraMode::WowPlayCharacter) {
            updatePlayMode(rawDt, worldDt);
        } else if (m_cameraMode == CameraMode::FreeFlyWorld) {
            updateFreeFlyMode(rawDt);
        } else {
            updateOrbitStudioMode(rawDt);
        }

        m_vfx.update(worldDt);
        updateDynamicTimeOfDay(rawDt);
        updateAmbientTempleEmbers(worldDt);
        updateImpactLight(rawDt);
        updateTriggerZones(rawDt);

        m_scene.update(worldDt, m_assets.get());

        // Feed dynamic chromatic aberration pulse from combat into post-process renderer
        m_pbrRenderer->settings().dynamicChromaticBoost = m_combat.cameraJuice.chromaticPulse;

        const vge::CameraData cam = computeCameraData(rawDt);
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
            .characterName = m_scene.isValid(m_activeCharRoot) ? m_scene.tag(m_activeCharRoot).name : "Destined One",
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
        if (clickedAction > 0) executeActionBarSlot(clickedAction);

        if (m_showEditorPanels) {
            drawUe5StudioUI();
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

    void loadDestinedOneHero() {
        const auto hero = vge::createDestinedOneCharacter(*m_assets);
        if (m_scene.isValid(m_activeCharRoot)) m_scene.destroyEntity(m_activeCharRoot);
        m_activeCharRoot = m_scene.spawnGltf(hero, m_player.position, 1.0f);
        m_currentCharPath.clear();
        m_player.modelYawOffsetDeg = 0.0f;
        refreshBoneNameList();
        if (m_equippedWeaponKind != EquippedWeaponKind::None) equipWeapon(m_equippedWeaponKind, m_weaponPathInput);
        syncPlayerEntityTransform();
        m_statusMsg = "Loaded AAA Destined One [天命人] (26 bones, 18 choreographed clips, spring cape & plumes)";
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
            m_statusMsg = std::format("Equipped '{}' on bone #{}", wAsset.name, boneIdx);
        } else if (kind == EquippedWeaponKind::CustomFile && !customPath.empty() && std::filesystem::exists(customPath)) {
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
                m_statusMsg = std::format("Equipped custom weapon '{}'", customPath.filename().string());
            } catch (const std::exception& e) {
                m_statusMsg = std::format("Weapon load error: {}", e.what());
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
            {"Black Wind Sovereign [黑风大王]", { 0.0f, 0.0f, -5.8f}, 560.0f, 180.0f, 24.0f, true},
            {"Temple Guard I",                 {-5.8f, 0.0f, -2.5f}, 145.0f,  85.0f, 16.0f, false},
            {"Temple Guard II",                { 5.8f, 0.0f, -2.5f}, 145.0f,  85.0f, 16.0f, false},
        }};

        for (const auto& sp : specs) {
            vge::Vec3 pos = sp.pos;
            if (m_collision.triangleCount() > 0) {
                const auto g = m_collision.sampleGroundHeight(pos.x, pos.z, pos.y + 6.0f, 20.0f);
                if (g.hit) pos.y = g.y;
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
        m_statusMsg = "Boss Encounter Ready: 黑风大王! [Tab] Lock-On | [J/K/L/C/Z] | [1-4] Spells";
    }

    // =========================================================================
    // Worlds, Triggers, Scene Serialization & Graphics Config
    // =========================================================================
    void setupBlackWindTriggers() {
        m_physics.clearTriggerZones();
        m_physics.addTriggerZone("Courtyard of Guanyin Temple", {0.0f, 2.0f, 2.0f}, {12.0f, 3.0f, 10.0f});
        m_physics.addTriggerZone("Main Sanctuary Terrace", {0.0f, 3.0f, -21.0f}, {14.0f, 3.5f, 6.0f});
        m_physics.addTriggerZone("Keeper's Shrine [土地庙]", {-13.5f, 2.0f, 9.5f}, {4.2f, 2.8f, 4.2f});
    }

    void setupStormwindTriggers() {
        m_physics.clearTriggerZones();
        m_physics.addTriggerZone("Stormwind Trade Plaza", {0.0f, 2.0f, 4.0f}, {7.5f, 3.0f, 6.5f});
        m_physics.addTriggerZone("Cathedral Steps", {0.0f, 2.0f, -10.0f}, {6.0f, 3.0f, 4.5f});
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
        m_currentZoneName = "Black Wind Temple [黑风山]";
        m_pbrRenderer->settings().applyMoodPreset(m_activeMoodPreset);
        m_statusMsg = std::format("Loaded '{}' (Jolt {} static tris)", world.name, m_physics.staticTriangleCount());
    }

    void loadStormwindPlazaDemo() {
        m_currentWorldKind = "stormwind_demo";
        m_currentWorldPath.clear();
        m_collision.clear();
        const auto world = vge::buildStormwindPlazaDemo(*m_assets, m_collision);
        replaceWorldEntity(world);
        setupStormwindTriggers();
        m_currentZoneName = "Stormwind Trade District";
        m_pbrRenderer->settings().applyMoodPreset(1);
        m_statusMsg = std::format("Loaded Stormwind Demo (Jolt {} static tris)", m_physics.staticTriangleCount());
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
        m_currentZoneName = "UE5 Look-Dev Studio";
        m_pbrRenderer->settings().enableFog = false;
        m_statusMsg = "Switched to Look-Dev Studio";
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
            m_statusMsg = std::format("Loaded '{}' (Jolt {} tris)", m_worldName, m_physics.staticTriangleCount());
        } catch (const std::exception& e) {
            m_statusMsg = std::format("World load error: {}", e.what());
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
        m_statusMsg = std::format("Added {:.0f}m ground at Y={:.2f}", size, yHeight);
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
            m_statusMsg = std::format("Saved scene '{}'", path.filename().string());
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
            m_statusMsg = std::format("Loaded scene '{}'", path.filename().string());
        } catch (const std::exception& e) {
            m_statusMsg = std::format("Load error: {}", e.what());
        }
    }

    void scheduleAsyncWorldLoad(const std::filesystem::path& path) {
        m_jobs.submit(path.filename().string(), [this, path]() {
            if (std::ifstream f(path, std::ios::binary); f) {
                std::vector<char> scratch(1024 * 1024);
                while (f.read(scratch.data(), static_cast<std::streamsize>(scratch.size()))) {}
            }
            m_jobs.enqueueMainThread([this, path]() { loadWorldFromPath(path); });
        });
    }

    void scheduleAsyncCharacterLoad(const std::filesystem::path& path) {
        m_jobs.submit(path.filename().string(), [this, path]() {
            if (std::ifstream f(path, std::ios::binary); f) {
                std::vector<char> scratch(1024 * 1024);
                while (f.read(scratch.data(), static_cast<std::streamsize>(scratch.size()))) {}
            }
            m_jobs.enqueueMainThread([this, path]() { loadCharacterFromPath(path, 1.0f); });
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
                refreshBoneNameList();
                if (m_equippedWeaponKind != EquippedWeaponKind::None) equipWeapon(m_equippedWeaponKind, m_weaponPathInput);
                syncPlayerEntityTransform();
                m_statusMsg = std::format("Loaded WoW M2 '{}'", wow.name);
            } else if (ext == ".gltf" || ext == ".glb") {
                const auto gltf = m_assets->loadGltf(path);
                if (gltf.skeleton == vge::kInvalidSkeletonId) {
                    loadWorldFromPath(path);
                    return;
                }
                if (m_scene.isValid(m_activeCharRoot)) m_scene.destroyEntity(m_activeCharRoot);
                m_activeCharRoot = m_scene.spawnGltf(gltf, m_player.position, scale);
                m_currentCharPath = path.string();
                const auto& skel = m_assets->skeleton(gltf.skeleton);
                const bool isWowExportRig = std::ranges::any_of(skel.bones, [](const vge::Bone& b) {
                    return b.name.starts_with("bone_");
                });
                m_player.modelYawOffsetDeg = isWowExportRig ? -90.0f : 0.0f;
                refreshBoneNameList();
                if (m_equippedWeaponKind != EquippedWeaponKind::None) equipWeapon(m_equippedWeaponKind, m_weaponPathInput);
                syncPlayerEntityTransform();
                m_statusMsg = std::format("Loaded Character '{}' ({} anims, yaw {:.0f}°)",
                    gltf.name, skel.clipCount(), m_player.modelYawOffsetDeg);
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
        } else if (ext == ".hdr") {
            m_hdriPathInput = path.string();
            loadHdriSkybox(path);
        } else if (ext == ".blp" || ext == ".png" || ext == ".jpg" || ext == ".jpeg") {
            m_skinPathInput = path.string();
            applySkinTextureFromPath(path);
        } else if (ext == ".wav" || ext == ".mp3" || ext == ".flac") {
            m_bgmPath = path;
            (void)m_audio.playBgm(m_bgmPath, m_bgmVolume, true);
            m_statusMsg = std::format("Playing BGM '{}'", path.filename().string());
        }
    }

    void loadHdriSkybox(const std::filesystem::path& path) {
        try {
            m_pbrRenderer->loadHdriSkybox(path);
            m_statusMsg = std::format("Loaded HDRI skybox '{}'", path.filename().string());
        } catch (const std::exception& e) {
            m_statusMsg = std::format("HDRI error: {}", e.what());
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
            m_statusMsg = std::format("Dropped player at ({:.1f}, {:.1f}, {:.1f})", hit.point.x, hit.point.y, hit.point.z);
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
        tr.position = m_player.position;
        tr.rotationDeg = {0.0f, m_player.yawDeg + m_player.modelYawOffsetDeg, 0.0f};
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

        // Step Wukong Combat FSM (rawDt so slow-motion easing runs smoothly!)
        m_combat.update(rawDt, m_player.position, m_player.yawDeg, {
            .lightAttackPressed = lightPressed,
            .heavyAttackPressed = heavyPressed,
            .dodgePressed = dodgePressed,
            .blockHeld = blockDown,
            .moveDir = normMoveDir,
        }, &m_collision);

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
            if (m_combat.player.cloudStepTimer > 0.0f) spd *= 1.45f;
            else if (m_combat.player.state == vge::CombatState::Block) spd *= 0.45f;
            else if (input.backward && !input.forward) spd = std::min(spd, m_player.backwardSpeed);
            desiredVel = normMoveDir * spd;
        }

        if (m_useJoltCharacter) {
            const auto ps = m_physics.updateCharacter(worldDt, desiredVel, allowJump, m_player.jumpSpeed, m_player.gravity, m_player.stepHeight);
            m_player.position = ps.position;
            m_player.verticalVelocity = ps.velocity.y;
            m_player.grounded = ps.grounded;
            if (m_player.position.y < m_worldBounds.min.y - 25.0f) {
                m_player.position = m_collision.safeSpawnPoint();
                m_physics.setCharacterPosition(m_player.position);
                m_player.grounded = true;
            }
        } else {
            m_player.update(worldDt, input, m_collision);
            m_physics.setCharacterPosition(m_player.position);
        }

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

            float pitchTilt = 0.0f, rollTilt = 0.0f;
            if (!e.isAlive()) {
                const float fall = std::clamp(e.stateTimer * 3.2f, 0.0f, 1.0f);
                pitchTilt = -88.0f * fall;
                tr.position.y += 0.28f * fall;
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
        const vge::Mat4 proj = vge::Mat4::perspectiveVulkan(vge::radians(dynamicFov), aspect, 0.15f, 3000.0f);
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
    // Unreal-Style Engine Configuration Studio UI (F1 Toggle)
    // =========================================================================
    void drawUe5StudioUI() {
        namespace ui = vge::ui;

        // Top Main Menu Bar (File / Mood Presets / Quality / Worlds)
        if (ui::beginMainMenuBar()) {
            if (ui::beginMenu("File")) {
                if (ui::menuItem("Save Scene (.vgescene)")) saveCurrentScene(m_sceneFilePath);
                if (ui::menuItem("Load Scene (.vgescene)")) loadSavedScene(m_sceneFilePath);
                ui::separator();
                if (ui::menuItem("Save Graphics Preset")) {
                    try { vge::saveGraphicsConfig(m_graphicsConfigPath, m_pbrRenderer->settings()); m_statusMsg = "Saved graphics config!"; }
                    catch (const std::exception& e) { m_statusMsg = e.what(); }
                }
                if (ui::menuItem("Load Graphics Preset")) {
                    try { m_pbrRenderer->settings() = vge::loadGraphicsConfig(m_graphicsConfigPath); m_statusMsg = "Loaded graphics config!"; }
                    catch (const std::exception& e) { m_statusMsg = e.what(); }
                }
                ui::endMenu();
            }
            if (ui::beginMenu("World")) {
                if (ui::menuItem("Black Wind Temple [黑风山]")) loadBlackWindTemple();
                if (ui::menuItem("Stormwind Plaza Demo")) loadStormwindPlazaDemo();
                if (ui::menuItem("UE5 Look-Dev Studio")) loadStudioFloor();
                ui::endMenu();
            }
            if (ui::beginMenu("Quality")) {
                if (ui::menuItem("Cinematic Epic (UE5)", nullptr, m_activeQualityPreset == 0)) {
                    m_activeQualityPreset = 0; m_pbrRenderer->settings().applyQualityPreset(0);
                }
                if (ui::menuItem("High", nullptr, m_activeQualityPreset == 1)) {
                    m_activeQualityPreset = 1; m_pbrRenderer->settings().applyQualityPreset(1);
                }
                if (ui::menuItem("Performance", nullptr, m_activeQualityPreset == 2)) {
                    m_activeQualityPreset = 2; m_pbrRenderer->settings().applyQualityPreset(2);
                }
                ui::endMenu();
            }
            if (ui::beginMenu("Atmosphere")) {
                static constexpr std::array<const char*, 4> kMoods{"Black Wind Dusk", "Golden Dawn", "Blood Moon Boss", "Jade Mist"};
                for (int i = 0; i < 4; ++i) {
                    if (ui::menuItem(kMoods[i], nullptr, m_activeMoodPreset == i)) {
                        m_activeMoodPreset = i; m_pbrRenderer->settings().applyMoodPreset(i);
                    }
                }
                ui::endMenu();
            }
            ui::endMainMenuBar();
        }

        // Left Tabbed Studio Configuration Window
        ui::setNextWindowPos(14.0f, 32.0f);
        ui::setNextWindowSize(392.0f, 770.0f);
        if (ui::beginWindow("VGE 2.0 Studio Config [F1 Pure Play]")) {
            if (!m_statusMsg.empty()) ui::textMuted(m_statusMsg);
            if (ui::beginTabBar("##StudioTabs")) {
                // TAB 1: UE5 Graphics, Atmosphere & Post-Processing
                if (ui::beginTabItem("Graphics")) {
                    auto& s = m_pbrRenderer->settings();
                    static const std::vector<std::string> kQual{"Cinematic Epic (UE5)", "High", "Performance"};
                    if (ui::combo("Quality Preset", &m_activeQualityPreset, kQual)) s.applyQualityPreset(m_activeQualityPreset);
                    static const std::vector<std::string> kMoods{"Black Wind Dusk (黄昏)", "Golden Dawn (破晓)", "Blood Moon (血月)", "Jade Mist (青岚)"};
                    if (ui::combo("Mood Preset", &m_activeMoodPreset, kMoods)) s.applyMoodPreset(m_activeMoodPreset);

                    if (ui::collapsingHeader("Skybox & Global Illumination (GI)", true)) {
                        static const std::vector<std::string> kSkyboxes{
                            "Black Wind Dusk (晚霞群峰)",
                            "Golden Dawn (云海破晓)",
                            "Blood Moon Night (血月星空)",
                            "Jade Mountain Mist (水墨青岚)",
                            "Custom HDRI",
                        };
                        ui::combo("Skybox Preset", &s.skyboxPreset, kSkyboxes);
                        ui::textMuted(std::format("Active: {}", m_pbrRenderer->activeSkyboxName()));
                        ui::checkbox("HDR Cubemap Skybox", &s.enableSkyboxCubemap);
                        ui::sameLine();
                        ui::checkbox("Sky Dome", &s.enableSkyDome);
                        ui::sliderFloat("Skybox Rotation", &s.skyboxRotationDeg, -180.0f, 180.0f);
                        ui::sliderFloat("Skybox Exposure", &s.skyboxExposure, 0.2f, 3.0f);
                        ui::inputText("HDRI Path", m_hdriPathInput);
                        if (ui::button("Load HDRI")) loadHdriSkybox(m_hdriPathInput);
                        ui::sameLine();
                        if (ui::button("Rebake Skybox & SH GI")) {
                            m_pbrRenderer->rebuildEnvironmentMap();
                            m_statusMsg = "Rebaked HDR cubemap + L2 SH9 GI";
                        }

                        ui::separator();
                        ui::sliderFloat("Global Illum (GI)", &s.giStrength, 0.0f, 2.5f);
                        ui::sliderFloat("IBL Specular", &s.iblStrength, 0.0f, 2.5f);
                        ui::sliderFloat("Sky Visibility", &s.skyVisibilityStrength, 0.0f, 1.0f);
                        ui::sliderFloat("Multi-Bounce GI", &s.multiBounceStrength, 0.0f, 1.5f);
                        ui::checkbox("Real-Time SSGI (Bounce)", &s.enableSsgi);
                        ui::sliderFloat("SSGI Intensity", &s.ssgiIntensity, 0.0f, 2.5f);
                        ui::sliderFloat("SSGI Radius", &s.ssgiRadius, 0.6f, 8.0f);

                        ui::separator();
                        ui::checkbox("Dynamic Day-Night Cycle", &s.enableDynamicTimeOfDay);
                        ui::sliderFloat("Time of Day (h)", &s.timeOfDayHours, 0.0f, 24.0f);
                        ui::sliderFloat("Cycle Speed", &s.timeOfDaySpeed, 0.05f, 2.0f);
                        ui::sliderFloat("Sun Azimuth", &s.sunAzimuthDeg, -180.0f, 180.0f);
                        ui::sliderFloat("Sun Elevation", &s.sunElevationDeg, 6.0f, 88.0f);
                        ui::sliderFloat("Sun Intensity", &s.sunIntensity, 0.5f, 12.0f);
                        ui::colorEdit3("Sun Color", &s.sunColor.x);
                        ui::colorEdit3("Zenith Color", &s.skyZenithColor.x);
                        ui::colorEdit3("Horizon Color", &s.skyHorizonColor.x);
                        ui::sliderFloat("Cloud Coverage", &s.cloudCoverage, 0.0f, 1.0f);
                    }
                    if (ui::collapsingHeader("CSM Shadows & SSAO", false)) {
                        ui::checkbox("3-Cascade 4K Shadow Atlas", &s.enableShadows);
                        ui::sliderFloat("Shadow Softness", &s.shadowSoftness, 0.3f, 2.5f);
                        ui::sliderFloat("Shadow Radius", &s.shadowRadius, 14.0f, 110.0f);
                        ui::checkbox("SSAO (Half-Res Bilateral)", &s.enableSsao);
                        ui::sliderFloat("SSAO Radius", &s.ssaoRadius, 0.15f, 2.0f);
                        ui::sliderFloat("SSAO Intensity", &s.ssaoIntensity, 0.0f, 2.0f);
                    }
                    if (ui::collapsingHeader("Height Fog, God-Rays & Bloom", false)) {
                        ui::checkbox("Exponential Height Fog", &s.enableFog);
                        ui::colorEdit3("Fog Color", &s.fogColor.x);
                        ui::sliderFloat("Fog Density", &s.fogDensity, 0.0f, 0.035f);
                        ui::sliderFloat("Fog Mie Scatter", &s.fogMieScatter, 0.0f, 1.6f);
                        ui::checkbox("Volumetric Sun God-Rays", &s.enableGodRays);
                        ui::sliderFloat("God-Ray Weight", &s.godRayWeight, 0.0f, 1.0f);
                        ui::checkbox("Dual-Kawase HDR Bloom", &s.enableBloom);
                        ui::sliderFloat("Bloom Threshold", &s.bloomThreshold, 0.4f, 3.0f);
                        ui::sliderFloat("Bloom Intensity", &s.bloomIntensity, 0.0f, 1.5f);
                    }
                    if (ui::collapsingHeader("Color Grading & Anti-Aliasing", false)) {
                        static const std::vector<std::string> kTm{"ACES Filmic", "AgX Cinema (UE5)", "Reinhard Extended"};
                        ui::combo("Tone Mapper", &s.toneMapper, kTm);
                        ui::checkbox("Tone Mapping", &s.enableToneMapping);
                        ui::checkbox("FXAA Anti-Aliasing", &s.enableFxaa);
                        ui::checkbox("Frustum Culling", &s.enableFrustumCulling);
                        if (m_pbrRenderer->supportsWireframe()) ui::checkbox("Wireframe", &s.wireframe);
                        ui::sliderFloat("Exposure", &s.exposure, 0.25f, 3.0f);
                        ui::sliderFloat("Contrast", &s.contrast, 0.7f, 1.5f);
                        ui::sliderFloat("Saturation", &s.saturation, 0.0f, 1.8f);
                        ui::sliderFloat("Warm / Cool Temp", &s.colorTempShift, -0.5f, 0.5f);
                        ui::sliderFloat("Vignette", &s.vignetteStrength, 0.0f, 0.8f);
                        ui::sliderFloat("Film Grain", &s.filmGrain, 0.0f, 0.06f);
                        ui::sliderFloat("Chromatic Aberr.", &s.chromaticAberration, 0.0f, 0.01f);
                    }
                    ui::separator();
                    ui::inputText("Config JSON", m_graphicsConfigPath);
                    if (ui::button("Save Preset")) {
                        try { vge::saveGraphicsConfig(m_graphicsConfigPath, s); m_statusMsg = "Saved graphics preset"; }
                        catch (const std::exception& e) { m_statusMsg = e.what(); }
                    }
                    ui::sameLine();
                    if (ui::button("Load Preset")) {
                        try { s = vge::loadGraphicsConfig(m_graphicsConfigPath); m_statusMsg = "Loaded graphics preset"; }
                        catch (const std::exception& e) { m_statusMsg = e.what(); }
                    }
                    ui::endTabItem();
                }

                // TAB 2: Wuxia Combat, Boss AI & Hit-Feel
                if (ui::beginTabItem("Combat")) {
                    ui::text(std::format("Stance: {} | Focus: {:.0f}/300 ({} Orbs)",
                        vge::stanceName(m_combat.player.stance), m_combat.player.focusPoints, m_combat.player.focusOrbs()));
                    ui::progressBar(m_combat.player.focusPoints / 300.0f, "Focus Charge");
                    if (ui::button("Smash [劈棍]")) m_combat.player.stance = vge::WuxiaStance::Smash;
                    ui::sameLine();
                    if (ui::button("Pillar [立棍]")) m_combat.player.stance = vge::WuxiaStance::Pillar;
                    ui::sameLine();
                    if (ui::button("Thrust [戳棍]")) m_combat.player.stance = vge::WuxiaStance::Thrust;

                    ui::separator();
                    if (ui::button("Respawn Boss Wave")) spawnBossEncounter();
                    ui::sameLine();
                    if (ui::button("Shrine Restore")) m_combat.restAtShrine(m_player.position);
                    if (ui::button("+3 Focus Orbs")) m_combat.player.addFocus(300.0f);
                    ui::sameLine();
                    if (ui::button("Lock [Tab]")) (void)m_combat.toggleOrCycleLockOn(m_player.position);

                    ui::checkbox("Training Dummies (Passive)", &m_combat.enemiesPassiveDummy);
                    ui::checkbox("Hero God Mode", &m_combat.player.godMode);
                    ui::sliderFloat("Hitstop Scale", &m_combat.cameraJuice.hitstopScale, 0.0f, 2.0f);
                    ui::sliderFloat("Cam Shake Scale", &m_combat.cameraJuice.shakeScale, 0.0f, 2.0f);
                    ui::endTabItem();
                }

                // TAB 3: Character, Bone-Socket Weapon & Gizmo Material Inspector
                if (ui::beginTabItem("Character")) {
                    if (ui::button("Destined One (AAA)")) loadDestinedOneHero();
                    ui::sameLine();
                    if (ui::button("HeroKnight")) loadCharacterFromPath(m_assetDir / "wow_demo" / "HeroKnight.m2", 1.0f);
                    ui::inputText("Char Path", m_charPathInput);
                    if (ui::button("Load Char Async")) scheduleAsyncCharacterLoad(m_charPathInput);
                    if (ui::sliderFloat("Facing Offset", &m_player.modelYawOffsetDeg, -180.0f, 180.0f)) syncPlayerEntityTransform();
                    if (ui::button("Flip Facing 180°")) {
                        m_player.modelYawOffsetDeg += 180.0f;
                        if (m_player.modelYawOffsetDeg > 180.0f) m_player.modelYawOffsetDeg -= 360.0f;
                        syncPlayerEntityTransform();
                    }

                    ui::separator();
                    ui::text("Bone-Socket Weapon Equip");
                    if (ui::button("Ruyi Staff [金箍棒]")) equipWeapon(EquippedWeaponKind::RuyiStaff);
                    ui::sameLine();
                    if (ui::button("Blade [轩辕剑]")) equipWeapon(EquippedWeaponKind::XuanYuanBlade);
                    ui::sameLine();
                    if (ui::button("Unequip")) equipWeapon(EquippedWeaponKind::None);
                    ui::inputText("Custom Weapon", m_weaponPathInput);
                    if (ui::button("Equip Custom .glb/.obj")) equipWeapon(EquippedWeaponKind::CustomFile, m_weaponPathInput);

                    if (!m_boneNames.empty()) {
                        if (ui::combo("Hand Bone", &m_weaponBoneIndex, m_boneNames)) syncWeaponAttachment();
                    }
                    bool wChanged = false;
                    wChanged |= ui::dragFloat3("Socket Pos", &m_weaponOffsetPos.x, 0.01f);
                    wChanged |= ui::dragFloat3("Socket Rot", &m_weaponOffsetRot.x, 1.0f);
                    wChanged |= ui::sliderFloat("Weapon Scale", &m_weaponScale, 0.2f, 2.5f);
                    if (wChanged) syncWeaponAttachment();

                    ui::separator();
                    if (m_scene.isValid(m_selectedEntity)) {
                        ui::text(std::format("Selected: {}", m_scene.tag(m_selectedEntity).name));
                        static const std::vector<std::string> kG{"Translate", "Rotate", "Scale"};
                        int gm = static_cast<int>(m_gizmoState.mode);
                        if (ui::combo("Gizmo Mode", &gm, kG)) m_gizmoState.mode = static_cast<vge::GizmoMode>(gm);
                        if (auto* mr = m_scene.tryGetMeshRenderer(m_selectedEntity)) {
                            auto& mp = m_assets->material(mr->material).params;
                            bool mc = false;
                            mc |= ui::colorEdit3("Albedo", &mp.baseColorFactor.x);
                            mc |= ui::sliderFloat("Metallic", &mp.metallicFactor, 0.0f, 1.0f);
                            mc |= ui::sliderFloat("Roughness", &mp.roughnessFactor, 0.04f, 1.0f);
                            mc |= ui::sliderFloat("Clearcoat", &mp.clearcoatFactor, 0.0f, 1.0f);
                            mc |= ui::sliderFloat("Subsurface", &mp.subsurfaceStrength, 0.0f, 1.0f);
                            mc |= ui::sliderFloat("Rim Light", &mp.rimStrength, 0.0f, 1.5f);
                            if (mc) m_assets->syncMaterialToGpu(mr->material);
                        }
                    } else {
                        ui::textMuted("Left-click hero or prop in 3D view for Gizmo.");
                    }
                    ui::endTabItem();
                }

                // TAB 4: World, Physics Props & Scene JSON
                if (ui::beginTabItem("World")) {
                    static const std::vector<std::string> kModes{"Wuxia 3rd-Person", "Free-Fly (3000m)", "Studio Orbit"};
                    int mi = static_cast<int>(m_cameraMode);
                    if (ui::combo("Camera [F2]", &mi, kModes)) m_cameraMode = static_cast<CameraMode>(mi);

                    if (ui::button("Black Wind Temple")) { loadBlackWindTemple(); spawnBossEncounter(); }
                    ui::sameLine();
                    if (ui::button("Stormwind")) loadStormwindPlazaDemo();
                    ui::sameLine();
                    if (ui::button("Studio")) loadStudioFloor();

                    ui::inputText("World Path", m_worldPathInput);
                    if (ui::button("Load Async")) scheduleAsyncWorldLoad(m_worldPathInput);
                    ui::sameLine();
                    ui::checkbox("Append", &m_appendWorldMode);
                    if (ui::button("+Ground")) addOrUpdateGroundPlane(m_customGroundY);
                    ui::sameLine();
                    if (ui::button("Drop Hero [G]")) dropPlayerUnderCamera();

                    ui::separator();
                    ui::textMuted(std::format("Jolt: {} static tris | {} dyn bodies | {} triggers",
                        m_physics.staticTriangleCount(), m_physics.dynamicBodyCount(), m_physics.triggerZones().size()));
                    if (ui::button("+Crate")) {
                        const float yr = vge::radians(m_player.yawDeg);
                        const vge::Vec3 fwd{std::sin(yr), 0, std::cos(yr)};
                        spawnDynamicProp("crate", m_player.position + fwd * 2.0f + vge::Vec3{0, 1.6f, 0}, fwd * 6.0f + vge::Vec3{0, 2.5f, 0});
                    }
                    ui::sameLine();
                    if (ui::button("+Gold Orb")) {
                        const float yr = vge::radians(m_player.yawDeg);
                        const vge::Vec3 fwd{std::sin(yr), 0, std::cos(yr)};
                        spawnDynamicProp("sphere", m_player.position + fwd * 2.0f + vge::Vec3{0, 1.6f, 0}, fwd * 8.5f + vge::Vec3{0, 3.0f, 0});
                    }
                    ui::sameLine();
                    if (ui::button("Clear Props")) clearSpawnedProps();
                    ui::checkbox("Jolt CharacterVirtual", &m_useJoltCharacter);
                    ui::checkbox("Camera Wall-Collision", &m_enableCameraCollision);

                    ui::separator();
                    ui::inputText("Scene File", m_sceneFilePath);
                    if (ui::button("Save .vgescene")) saveCurrentScene(m_sceneFilePath);
                    ui::sameLine();
                    if (ui::button("Load .vgescene")) loadSavedScene(m_sceneFilePath);
                    ui::endTabItem();
                }

                // TAB 5: Audio Mixer
                if (ui::beginTabItem("Audio")) {
                    ui::textMuted(std::format("miniaudio: {} | Active Voices: {}", m_audio.isReady() ? "Ready" : "Silent", m_audio.activeVoiceCount()));
                    bool muted = m_audio.isMuted();
                    if (ui::checkbox("Mute", &muted)) m_audio.setMuted(muted);
                    float mv = m_audio.masterVolume();
                    if (ui::sliderFloat("Master Vol", &mv, 0.0f, 1.5f)) m_audio.setMasterVolume(mv);
                    if (ui::sliderFloat("BGM Vol", &m_bgmVolume, 0.0f, 1.0f)) m_audio.setBgmVolume(m_bgmVolume);
                    if (ui::button("Play BGM")) (void)m_audio.playBgm(m_bgmPath, m_bgmVolume, true);
                    ui::sameLine();
                    if (ui::button("Stop BGM")) m_audio.stopBgm();
                    if (ui::button("Test Gong")) m_audio.playSfx2D(m_sfxRockSolid, 0.8f);
                    ui::sameLine();
                    if (ui::button("Test 定身")) m_audio.playSfx2D(m_sfxImmobilize, 0.8f);
                    ui::endTabItem();
                }
                ui::endTabBar();
            }
        }
        ui::endWindow();

        // Right Panel: Live RenderGraph, VMA & Performance Profiler
        const auto ext = renderer().swapchain().extent();
        ui::setNextWindowPos(static_cast<float>(ext.width > 340 ? ext.width - 336 : 420), 32.0f);
        ui::setNextWindowSize(322.0f, 440.0f);
        if (ui::beginWindow("VGE RenderGraph & Profiler")) {
            const float fps = m_lastDt > 1e-5f ? 1.0f / m_lastDt : 0.0f;
            ui::text(std::format("FPS: {:.1f} ({:.2f} ms) | TimeScale: {:.2f}x", fps, m_lastDt * 1000.0f, m_combat.worldTimeScale()));
            ui::textMuted(context().deviceProperties().deviceName.data());
            ui::plotLines("Frame ms", m_frameTimes, 0.0f, 33.3f, 34.0f);

            const auto st = allocator().stats();
            ui::text(std::format("Draws: {} | Culled: {} | Sparks: {}", m_pbrRenderer->lastDrawnMeshes(), m_pbrRenderer->lastCulledMeshes(), m_vfx.activeParticleCount()));
            ui::text(std::format("VMA: {} allocs ({:.2f} MB)", st.allocationCount, static_cast<double>(st.usedBytes) / (1024.0 * 1024.0)));
            ui::textMuted(std::format("Jobs: {} workers | {} pending", m_jobs.workerCount(), m_jobs.pendingJobCount()));
            ui::separator();

            const auto& rg = m_pbrRenderer->renderGraph();
            ui::textMuted(std::format("Sync2 Barriers/Frame: {} | {} Passes", rg.lastBarrierCount(), rg.passSummaries().size()));
            for (const auto& p : rg.passSummaries()) {
                ui::textMuted(std::format("  {} [R:{} W:{} B:{}]", p.name, p.readCount, p.writeCount, p.barrierCount));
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
    std::string m_worldName = "Black Wind Temple";
    std::string m_currentWorldKind = "blackwind_temple";
    std::string m_currentWorldPath, m_currentCharPath;
    std::string m_sceneFilePath = "blackwind_scene.vgescene";
    std::string m_graphicsConfigPath = "vge_graphics.json";
    int m_activeQualityPreset = 0, m_activeMoodPreset = 0;

    std::filesystem::path m_sfxFootstep, m_sfxJump, m_sfxLand, m_sfxChime, m_bgmPath;
    std::filesystem::path m_sfxWhooshLight, m_sfxWhooshHeavy, m_sfxHitLight, m_sfxHitHeavy, m_sfxParry, m_sfxDodge;
    std::filesystem::path m_sfxImmobilize, m_sfxRockSolid, m_sfxCloudStep, m_sfxGourdHeal, m_sfxPerfDodge;
    float m_bgmVolume = 0.24f, m_footstepTimer = 0.0f;
    std::string m_currentZoneName = "Black Wind Temple [黑风山]", m_discoveryBanner;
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
    bool m_prevF1Down = false, m_prevF2Down = false;
    std::array<bool, 6> m_prevKey{};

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
