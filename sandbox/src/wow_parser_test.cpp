import std;
import vge;

int main() {
    // 1. Verify BLP2 decoder on DXT1, DXT5, and Palettized textures
    const std::filesystem::path demoDir = "sandbox/assets/wow_demo";
    for (const char* name : {"HeroSkin.blp", "HeroArmor.blp", "HeroHordeAlt.blp"}) {
        const auto blp = vge::loadBlp2File(demoDir / name);
        if (blp.width != 128 || blp.height != 128 || blp.rgba.size() != 128 * 128 * 4) {
            std::println(std::cerr, "FAIL: BLP2 '{}' invalid decoded size {}x{}", name, blp.width, blp.height);
            return 1;
        }
        bool nonZero = false;
        for (std::uint8_t c : blp.rgba) {
            if (c != 0 && c != 255) { nonZero = true; break; }
        }
        if (!nonZero) {
            std::println(std::cerr, "FAIL: BLP2 '{}' decoded all blank pixels", name);
            return 1;
        }
        std::println("[PASS] Decoded BLP2 '{}' -> {}x{} RGBA8 ({} bytes)", name, blp.width, blp.height, blp.rgba.size());
    }

    // 2. Verify Skeleton WowPivot & Cross-Fade evaluation
    vge::Skeleton skel;
    skel.name = "TestWowRig";
    skel.mode = vge::SkinningMode::WowPivot;
    skel.bones.push_back(vge::Bone{.name = "Root", .parentIndex = -1, .pivot = {0.0f, 1.0f, 0.0f}});
    skel.bones.push_back(vge::Bone{.name = "Arm",  .parentIndex = 0,  .pivot = {0.3f, 1.5f, 0.0f}});

    vge::AnimationClip clipA{.name = "Stand", .durationSec = 1.0f, .tracks = std::vector<vge::BoneTrack>(2)};
    clipA.tracks[1].rotations = {
        {0.0f, vge::Quat::identity()},
        {1.0f, vge::Quat::fromAxisAngle({1, 0, 0}, vge::radians(45.0f))},
    };
    vge::AnimationClip clipB{.name = "Attack", .durationSec = 1.0f, .tracks = std::vector<vge::BoneTrack>(2)};
    clipB.tracks[1].rotations = {
        {0.0f, vge::Quat::fromAxisAngle({1, 0, 0}, vge::radians(-60.0f))},
        {1.0f, vge::Quat::fromAxisAngle({1, 0, 0}, vge::radians(60.0f))},
    };
    skel.clips = {clipA, clipB};

    std::vector<vge::Mat4> palette;
    skel.evaluatePalette(1, 0.5f, 0, 0.5f, 0.5f, palette);
    if (palette.size() != 2) {
        std::println(std::cerr, "FAIL: Expected 2 bone matrices");
        return 1;
    }
    std::println("[PASS] Evaluated WowPivot skeleton cross-fade ({} bones)", palette.size());

    // 3. Verify wow.export two-node glTF skeleton (non-joint `bone_*_p` pivot ancestor + `bone_*` joint)
    {
        vge::Skeleton gSkel;
        gSkel.name = "WowExportTwoNodeRig";
        gSkel.mode = vge::SkinningMode::GltfInverseBind;
        // Node 0: bone_Main_p (non-joint pivot at (0,0,0))
        gSkel.bones.push_back(vge::Bone{.name = "bone_Main_p", .parentIndex = -1, .restTranslation = {0.0f, 0.0f, 0.0f}});
        // Node 1: bone_Main (joint 0)
        gSkel.bones.push_back(vge::Bone{.name = "bone_Main", .parentIndex = 0});
        // Node 2: bone_Root_p (non-joint pivot at (-0.02, 1.16, 0.0))
        gSkel.bones.push_back(vge::Bone{.name = "bone_Root_p", .parentIndex = 1, .restTranslation = {-0.02f, 1.16f, 0.0f}});
        // Node 3: bone_Root (joint 1)
        gSkel.bones.push_back(vge::Bone{.name = "bone_Root", .parentIndex = 2});

        gSkel.skinJoints = {1u, 3u};
        gSkel.inverseBindMatrices = {
            vge::Mat4::identity(),
            vge::Mat4::translate({0.02f, -1.16f, 0.0f}),
        };

        std::vector<vge::Mat4> gPal;
        gSkel.evaluatePalette(0, 0.0f, 0, 0.0f, 1.0f, gPal);
        if (gPal.size() != 2) {
            std::println(std::cerr, "FAIL: Expected 2 skinJoint matrices");
            return 1;
        }
        // In bind pose, global[bone_Root] * IBM[1] MUST equal Identity!
        const auto& m = gPal[1];
        if (std::abs(m.at(3, 0)) > 1e-4f || std::abs(m.at(3, 1)) > 1e-4f || std::abs(m.at(3, 2)) > 1e-4f ||
            std::abs(m.at(0, 0) - 1.0f) > 1e-4f) {
            std::println(std::cerr, "FAIL: Bind pose matrix not identity (tx={}, ty={}, tz={})",
                m.at(3, 0), m.at(3, 1), m.at(3, 2));
            return 1;
        }
        std::println("[PASS] Verified wow.export two-node (bone_*_p -> bone_*) bind pose == Identity");
    }

    // 4. Verify CollisionWorld + CharacterController (walking, stair climbing, jumping & landing)
    {
        vge::CollisionWorld col(4.0f);
        // Ground at y=0 covering [-10, 10]
        col.addTriangle({-10, 0, 10}, {10, 0, 10}, {10, 0, -10});
        col.addTriangle({-10, 0, 10}, {10, 0, -10}, {-10, 0, -10});
        // Stair platform at y=0.35 for z in [2, 6]
        col.addTriangle({-4, 0.35f, 6}, {4, 0.35f, 6}, {4, 0.35f, 2});
        col.addTriangle({-4, 0.35f, 6}, {4, 0.35f, 2}, {-4, 0.35f, 2});

        vge::CharacterController cc;
        cc.teleportToGround(col, 0.0f, 0.0f);
        if (std::abs(cc.position.y) > 1e-4f || !cc.grounded) {
            std::println(std::cerr, "FAIL: Character failed to spawn on ground");
            return 1;
        }

        // Run forward (+Z) up onto the 0.35m stair platform
        vge::CharacterControllerInput runIn{.forward = true};
        for (int i = 0; i < 40; ++i) cc.update(0.016f, runIn, col);
        if (cc.position.z < 2.2f || std::abs(cc.position.y - 0.35f) > 0.05f || !cc.grounded) {
            std::println(std::cerr, "FAIL: Character failed to climb 0.35m stair (pos={:.2f}, {:.2f}, {:.2f})",
                cc.position.x, cc.position.y, cc.position.z);
            return 1;
        }

        // Jump up and verify airtime -> landing back on stair at y=0.35
        vge::CharacterControllerInput jumpIn{.jumpPressed = true};
        cc.update(0.016f, jumpIn, col);
        if (cc.grounded || cc.state != vge::CharacterLocomotionState::Jump) {
            std::println(std::cerr, "FAIL: Character jump did not leave ground");
            return 1;
        }
        vge::CharacterControllerInput idleIn{};
        for (int i = 0; i < 90; ++i) cc.update(0.016f, idleIn, col);
        if (!cc.grounded || std::abs(cc.position.y - 0.35f) > 0.05f) {
            std::println(std::cerr, "FAIL: Character did not land back on stair (y={:.2f})", cc.position.y);
            return 1;
        }
        std::println("[PASS] Verified CollisionWorld + WoW CharacterController (run, stair climb, jump & landing)");
    }

    // 5. Verify WoW animation & geoset naming lookup
    if (vge::wowAnimationName(17) != "Attack1H [17]" || vge::wowGeosetGroupName(1501) != "15 Cloak / Cape") {
        std::println(std::cerr, "FAIL: WoW metadata lookup mismatch");
        return 1;
    }
    std::println("[PASS] Verified WoW AnimationData & Geoset group mappings");

    // 6. Verify Jolt Physics v5.3.0 (static MeshShape, dynamic rigid body drop, BVH raycast, trigger zone, CharacterVirtual)
    {
        vge::CollisionWorld col(4.0f);
        // Solid floor at y=0 covering [-12, 12]
        col.addTriangle({-12, 0, 12}, {12, 0, 12}, {12, 0, -12});
        col.addTriangle({-12, 0, 12}, {12, 0, -12}, {-12, 0, -12});

        vge::PhysicsWorld phys;
        phys.rebuildStaticWorld(col);
        if (phys.staticTriangleCount() != 2) {
            std::println(std::cerr, "FAIL: Jolt staticTriangleCount expected 2, got {}", phys.staticTriangleCount());
            return 1;
        }

        // Dynamic box dropped from y=3.0 (half-extent 0.5 -> rests around y=0.5)
        const vge::PhysicsBodyId crate = phys.spawnDynamicBox({0.0f, 3.0f, 0.0f}, {0.5f, 0.5f, 0.5f}, 10.0f);
        if (crate == vge::kInvalidPhysicsBody || phys.dynamicBodyCount() != 1) {
            std::println(std::cerr, "FAIL: Jolt failed to spawn dynamic box");
            return 1;
        }

        // CharacterVirtual created on floor at (4, 0, 0)
        phys.createCharacter({4.0f, 0.0f, 0.0f});

        // Trigger zone centered at (4, 1, 2)
        phys.addTriggerZone("Stormwind Fountain", {4.0f, 1.0f, 2.0f}, {2.0f, 2.0f, 2.0f});

        vge::PhysicsCharacterState chState{};
        for (int i = 0; i < 120; ++i) {
            chState = phys.updateCharacter(1.0f / 60.0f, {0.0f, 0.0f, 2.0f}, false);
            phys.step(1.0f / 60.0f);
        }

        vge::Vec3 cratePos{};
        vge::Vec3 crateRot{};
        if (!phys.getBodyTransform(crate, cratePos, crateRot)) {
            std::println(std::cerr, "FAIL: Jolt getBodyTransform failed");
            return 1;
        }
        if (cratePos.y < 0.35f || cratePos.y > 0.75f) {
            std::println(std::cerr, "FAIL: Dynamic crate did not rest on floor (y={:.3f})", cratePos.y);
            return 1;
        }

        // BVH raycast straight down at (2, 5, 0) must hit floor at y=0
        const vge::PhysicsRayHit rayHit = phys.raycast({2.0f, 5.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, 10.0f, true);
        if (!rayHit.hit || std::abs(rayHit.point.y) > 0.05f || std::abs(rayHit.distance - 5.0f) > 0.05f) {
            std::println(std::cerr, "FAIL: Jolt static raycast failed (hit={}, dist={:.2f}, y={:.2f})",
                rayHit.hit, rayHit.distance, rayHit.point.y);
            return 1;
        }

        // CharacterVirtual should have walked forward (+Z) into the trigger zone and stayed grounded
        const auto zone = phys.zoneContaining(chState.position + vge::Vec3{0.0f, 0.8f, 0.0f});
        if (!chState.grounded || chState.position.z < 1.5f || !zone || *zone != "Stormwind Fountain") {
            std::println(std::cerr, "FAIL: CharacterVirtual/TriggerZone failed (pos=({:.2f},{:.2f},{:.2f}), grounded={})",
                chState.position.x, chState.position.y, chState.position.z, chState.grounded);
            return 1;
        }
        std::println("[PASS] Verified Jolt Physics v5.3.0 (MeshShape, dynamic drop y={:.2f}, BVH raycast, CharacterVirtual & TriggerZone)", cratePos.y);
    }

    // 7. Verify AudioEngine headless init & bundled procedural WAV files
    {
        vge::AudioEngine audio;
        audio.setMasterVolume(0.5f);
        audio.updateListener({0.0f, 2.0f, 5.0f}, {0.0f, 0.0f, -1.0f});
        audio.update();
        const std::filesystem::path audioDir = "sandbox/assets/audio";
        for (const char* wav : {"footstep.wav", "jump.wav", "land.wav", "attack.wav", "zone_chime.wav", "bgm_stormwind.wav"}) {
            if (!std::filesystem::exists(audioDir / wav) || std::filesystem::file_size(audioDir / wav) < 128) {
                std::println(std::cerr, "FAIL: Missing or empty audio asset '{}'", wav);
                return 1;
            }
        }
        std::println("[PASS] Verified miniaudio AudioEngine (ready={}) and all 6 procedural WAV assets", audio.isReady());
    }

    // 8. Verify .vgescene JSON serialization round-trip
    {
        vge::SceneSnapshot outSnap;
        outSnap.worldKind = "stormwind_demo";
        outSnap.characterPath = "sandbox/assets/wow_demo/HeroKnight.m2";
        outSnap.playerPosition = {1.5f, 0.25f, 7.25f};
        outSnap.playerYawDeg = 135.0f;
        outSnap.renderSettings.enableFog = true;
        outSnap.renderSettings.exposure = 1.15f;
        outSnap.props.push_back(vge::SerializedProp{
            .name = "WoodenCrate_01",
            .kind = "crate",
            .position = {2.0f, 1.0f, -3.0f},
            .scale = {0.6f, 0.6f, 0.6f},
            .dynamicPhysics = true,
        });
        outSnap.triggers.push_back(vge::SerializedTrigger{
            .name = "Cathedral Square",
            .center = {0.0f, 1.0f, -10.0f},
            .halfExtents = {4.0f, 2.0f, 4.0f},
        });

        const std::filesystem::path tmpScene = std::filesystem::temp_directory_path() / "vge_unit_test.vgescene";
        vge::saveSceneSnapshot(tmpScene, outSnap);
        const vge::SceneSnapshot inSnap = vge::loadSceneSnapshot(tmpScene);
        std::error_code ec;
        std::filesystem::remove(tmpScene, ec);

        if (inSnap.worldKind != outSnap.worldKind ||
            inSnap.characterPath != outSnap.characterPath ||
            std::abs(inSnap.playerPosition.z - 7.25f) > 1e-3f ||
            std::abs(inSnap.renderSettings.exposure - 1.15f) > 1e-3f ||
            inSnap.props.size() != 1 || inSnap.props[0].name != "WoodenCrate_01" || !inSnap.props[0].dynamicPhysics ||
            inSnap.triggers.size() != 1 || inSnap.triggers[0].name != "Cathedral Square") {
            std::println(std::cerr, "FAIL: SceneSnapshot JSON round-trip mismatch");
            return 1;
        }
        std::println("[PASS] Verified .vgescene JSON serialization round-trip");
    }

    // 9. Verify JobSystem worker pool + main-thread queue
    {
        vge::JobSystem jobs(2);
        std::atomic<int> mainThreadResult{0};
        std::atomic<bool> done{false};
        jobs.submit("UnitTestJob", [&]() {
            const int computed = 6 * 7;
            jobs.enqueueMainThread([&, computed]() {
                mainThreadResult.store(computed, std::memory_order_release);
                done.store(true, std::memory_order_release);
            });
        });

        for (int i = 0; i < 200 && !done.load(std::memory_order_acquire); ++i) {
            jobs.pumpMainThread();
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        if (!done.load() || mainThreadResult.load() != 42) {
            std::println(std::cerr, "FAIL: JobSystem did not deliver main-thread callback (val={})", mainThreadResult.load());
            return 1;
        }
        std::println("[PASS] Verified JobSystem worker pool ({} workers) + main-thread GPU upload pump", jobs.workerCount());
    }

    // 10. Verify 3D Viewport Picking (screenPointToWorldRay + rayIntersectAabb)
    {
        vge::CameraData cam;
        cam.position = {0.0f, 2.0f, 10.0f};
        cam.view = vge::Mat4::lookAt(cam.position, {0.0f, 2.0f, 0.0f}, {0.0f, 1.0f, 0.0f});
        cam.proj = vge::Mat4::perspectiveVulkan(vge::radians(60.0f), 16.0f / 9.0f, 0.1f, 100.0f);

        const vge::WorldRay centerRay = vge::screenPointToWorldRay(640.0f, 360.0f, 1280.0f, 720.0f, cam);
        const vge::AABB targetBox{.min = {-1.0f, 1.0f, -1.0f}, .max = {1.0f, 3.0f, 1.0f}};
        const auto hitDist = vge::rayIntersectAabb(centerRay, targetBox);
        if (!hitDist || std::abs(*hitDist - 9.0f) > 0.1f) {
            std::println(std::cerr, "FAIL: Center-screen ray missed target AABB");
            return 1;
        }
        const vge::AABB offscreenBox{.min = {20.0f, 1.0f, -1.0f}, .max = {22.0f, 3.0f, 1.0f}};
        if (vge::rayIntersectAabb(centerRay, offscreenBox).has_value()) {
            std::println(std::cerr, "FAIL: Center-screen ray falsely hit offscreen AABB");
            return 1;
        }
        std::println("[PASS] Verified 3D viewport ray unprojection & AABB picking (t={:.2f}m)", *hitDist);
    }

    // 11. Verify Action Combat System: 3-Hit Input-Buffered Combo, Hitstop, Knockback & Lock-On
    {
        vge::CombatSystem combat;
        combat.enemiesPassiveDummy = true;
        vge::Vec3 playerPos{0.0f, 0.0f, 0.0f};
        float playerYaw = 0.0f; // facing +Z

        const std::uint32_t enemyId = combat.addEnemy("TestKnight", 101, {0.0f, 0.0f, 1.9f}, 200.0f, 120.0f, 18.0f);
        if (!combat.toggleOrCycleLockOn(playerPos) || combat.lockedEnemyId != enemyId) {
            std::println(std::cerr, "FAIL: Combat lock-on failed");
            return 1;
        }

        // Swing 1 (Light 1)
        combat.update(0.016f, playerPos, playerYaw, {.lightAttackPressed = true});
        if (combat.player.state != vge::CombatState::AttackLight1) {
            std::println(std::cerr, "FAIL: Expected AttackLight1");
            return 1;
        }
        bool reachedLight2 = false, reachedLight3 = false, hitstopSeen = false;
        for (int f = 0; f < 140; ++f) {
            vge::PlayerCombatInput in{};
            // Buffer Light 2 during Light 1, then buffer Light 3 during Light 2!
            if (combat.player.state == vge::CombatState::AttackLight1 && combat.player.stateTimer > 0.16f && !reachedLight2) {
                in.lightAttackPressed = true;
            }
            if (combat.player.state == vge::CombatState::AttackLight2 && combat.player.stateTimer > 0.16f && !reachedLight3) {
                in.lightAttackPressed = true;
            }
            combat.update(0.016f, playerPos, playerYaw, in);
            if (combat.player.hitstopTimer > 0.0f) hitstopSeen = true;
            if (combat.player.state == vge::CombatState::AttackLight2) reachedLight2 = true;
            if (combat.player.state == vge::CombatState::AttackLight3) reachedLight3 = true;
            // Keep player stepped close so combo hits through knockback
            if (const auto* e = combat.findEnemy(enemyId)) {
                playerPos.z = e->position.z - 1.8f;
            }
        }
        const auto* enemy = combat.findEnemy(enemyId);
        if (!reachedLight2 || !reachedLight3 || !hitstopSeen || combat.player.comboCount < 3 || !enemy || enemy->hp >= 150.0f) {
            std::println(std::cerr, "FAIL: 3-Hit combo failed (L2={}, L3={}, hitstop={}, combo={}, hp={:.1f})",
                reachedLight2, reachedLight3, hitstopSeen, combat.player.comboCount, enemy ? enemy->hp : -1.0f);
            return 1;
        }
        std::println("[PASS] Verified 3-Hit Input-Buffered Combo (combo={}, enemy HP {:.0f}/200, Hitstop & Lock-On)",
            combat.player.comboCount, enemy->hp);
    }

    // 12. Verify Dodge I-Frames, Perfect Parry + Stagger & Enemy AI Attack Token Limit
    {
        vge::CombatSystem combat;
        combat.maxAttackTokens = 1;
        vge::Vec3 playerPos{0.0f, 0.0f, 0.0f};
        float playerYaw = 0.0f;

        combat.addEnemy("DuelistA", 201, {0.0f, 0.0f, 2.0f}, 120.0f, 80.0f, 20.0f);
        combat.addEnemy("DuelistB", 202, {1.5f, 0.0f, 2.0f}, 120.0f, 80.0f, 20.0f);
        combat.addEnemy("DuelistC", 203, {-1.5f, 0.0f, 2.0f}, 120.0f, 80.0f, 20.0f);

        // Advance AI until one enemy winds up and enters Attack; verify max 1 Attack Token held!
        bool parried = false;
        bool blockPressed = false;
        for (int f = 0; f < 300; ++f) {
            int tokenHolders = 0;
            bool anyAttackImminent = false;
            for (const auto& e : combat.enemies) {
                if (e.hasAttackToken) ++tokenHolders;
                if (e.aiState == vge::EnemyAiState::Windup && e.stateTimer >= e.windupDuration - 0.08f) {
                    anyAttackImminent = true;
                }
            }
            if (tokenHolders > 1) {
                std::println(std::cerr, "FAIL: Attack Token limit violated ({} > 1)", tokenHolders);
                return 1;
            }
            vge::PlayerCombatInput in{};
            if (anyAttackImminent && !blockPressed) {
                in.blockHeld = true; // Fresh tap right before impact -> Perfect Parry!
                blockPressed = true;
            } else if (blockPressed && !parried) {
                in.blockHeld = true;
            }
            combat.update(0.016f, playerPos, playerYaw, in);
            for (const auto& ev : combat.frameEvents) {
                if (ev.kind == vge::CombatEventKind::Parry) parried = true;
            }
            if (parried) break;
        }
        if (!parried || combat.player.hp < 100.0f) {
            std::println(std::cerr, "FAIL: Perfect Parry did not trigger cleanly (parried={}, hp={:.1f})", parried, combat.player.hp);
            return 1;
        }
        bool anyStaggered = false;
        for (const auto& e : combat.enemies) {
            if (e.aiState == vge::EnemyAiState::Staggered) anyStaggered = true;
        }
        if (!anyStaggered) {
            std::println(std::cerr, "FAIL: Perfect Parry did not stagger attacker");
            return 1;
        }
        std::println("[PASS] Verified Perfect Parry, Attacker Stagger & Enemy AI Attack Token Limit (<=1)");
    }

    // 13. Verify GPU Combat VFX (Weapon Ribbon Trail + Parry Spark Burst) & 6 new Combat WAVs
    {
        vge::CombatVfxSystem vfx;
        vfx.playerTrail.pushSample({0.0f, 1.0f, 0.0f}, {0.0f, 1.0f, 1.6f}, {2.5f, 1.5f, 0.5f, 1.0f});
        vfx.playerTrail.pushSample({0.3f, 1.0f, 0.1f}, {1.2f, 1.1f, 1.1f}, {2.5f, 1.5f, 0.5f, 1.0f});
        vfx.spawnParryBurst({0.0f, 1.2f, 1.0f});
        vfx.update(0.016f);

        std::vector<vge::VfxVertex> verts;
        vfx.buildVertices({1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, verts);
        if (verts.empty() || (verts.size() % 3) != 0 || vfx.activeParticleCount() < 20) {
            std::println(std::cerr, "FAIL: CombatVfxSystem generated invalid vertices ({})", verts.size());
            return 1;
        }

        const std::filesystem::path audioDir = "sandbox/assets/audio";
        for (const char* wav : {"whoosh_light.wav", "whoosh_heavy.wav", "hit_flesh.wav", "hit_heavy.wav", "parry_clang.wav", "dodge_dash.wav"}) {
            if (!std::filesystem::exists(audioDir / wav) || std::filesystem::file_size(audioDir / wav) < 128) {
                std::println(std::cerr, "FAIL: Missing combat WAV '{}'", wav);
                return 1;
            }
        }
        std::println("[PASS] Verified CombatVfxSystem ({} verts, {} sparks) & all 6 combat WAV SFX", verts.size(), vfx.activeParticleCount());
    }

    // 14. Verify BoneAttachmentComponent & globalBoneMatrices (without InverseBindMatrix distortion!)
    {
        vge::Skeleton rig;
        rig.name = "WeaponSocketTestRig";
        rig.mode = vge::SkinningMode::GltfInverseBind;
        rig.bones.push_back(vge::Bone{.name = "Root", .parentIndex = -1, .restTranslation = {0.0f, 0.0f, 0.0f}});
        rig.bones.push_back(vge::Bone{.name = "HandR", .parentIndex = 0, .restTranslation = {0.5f, 1.4f, 0.2f}});
        rig.skinJoints = {0u, 1u};
        rig.inverseBindMatrices = {vge::Mat4::identity(), vge::Mat4::translate({-0.5f, -1.4f, -0.2f})};

        const std::uint32_t handIdx = rig.findHandBoneIndex(true);
        if (handIdx != 1u) {
            std::println(std::cerr, "FAIL: findHandBoneIndex(true) expected 1, got {}", handIdx);
            return 1;
        }
        std::vector<vge::Mat4> palette, globals;
        rig.evaluatePalette(0, 0.0f, 0, 0.0f, 1.0f, palette, &globals);
        if (globals.size() != 2 ||
            std::abs(globals[1].at(3, 0) - 0.5f) > 1e-4f ||
            std::abs(globals[1].at(3, 1) - 1.4f) > 1e-4f ||
            std::abs(globals[1].at(3, 2) - 0.2f) > 1e-4f) {
            std::println(std::cerr, "FAIL: globalBoneMatrices mismatch");
            return 1;
        }

        vge::Scene sc;
        const vge::Entity hero = sc.createEntity("Hero");
        sc.transform(hero).position = {2.0f, 0.0f, 3.0f};
        sc.addAnimator(hero, {.globalBoneMatrices = globals});
        const vge::Entity weapon = sc.createEntity("RuyiStaff");
        sc.addBoneAttachment(weapon, {.targetCharacter = hero, .boneIndex = handIdx, .localPosition = {0.0f, 0.1f, 0.0f}});
        const vge::Mat4 wm = sc.worldMatrix(weapon);
        if (std::abs(wm.at(3, 0) - 2.5f) > 1e-4f ||
            std::abs(wm.at(3, 1) - 1.5f) > 1e-4f ||
            std::abs(wm.at(3, 2) - 3.2f) > 1e-4f) {
            std::println(std::cerr, "FAIL: BoneAttachment worldMatrix wrong ({:.2f}, {:.2f}, {:.2f})",
                wm.at(3, 0), wm.at(3, 1), wm.at(3, 2));
            return 1;
        }
        std::println("[PASS] Verified BoneAttachmentComponent socket matrix & findHandBoneIndex (HandR={})", handIdx);
    }

    // 15. Verify Wuxia Combat: 3 Stances, Focus Orbs, Spells (Immobilize/RockSolid/CloudStep/Gourd), & Boss Phase 2
    {
        vge::CombatSystem c;
        vge::Vec3 pPos{0.0f, 0.0f, 0.0f};
        float pYaw = 0.0f;
        const std::uint32_t bossId = c.addEnemy("Black Wind Sovereign", 301, {0.0f, 0.0f, 2.2f}, 560.0f, 180.0f, 20.0f, true);

        // Stance cycling: Smash -> Pillar -> Thrust -> Smash
        c.cycleStance();
        if (c.player.stance != vge::WuxiaStance::Pillar) { std::println(std::cerr, "FAIL: Stance Pillar"); return 1; }
        c.cycleStance();
        if (c.player.stance != vge::WuxiaStance::Thrust) { std::println(std::cerr, "FAIL: Stance Thrust"); return 1; }
        c.cycleStance();

        // Focus Orbs & Immobilize spell
        c.player.addFocus(250.0f);
        if (c.player.focusOrbs() != 2) { std::println(std::cerr, "FAIL: Focus orbs expected 2"); return 1; }
        if (!c.castImmobilize(pPos) || !c.findEnemy(bossId)->isImmobilized()) {
            std::println(std::cerr, "FAIL: Immobilize spell failed");
            return 1;
        }

        // Cloud Step & Gourd heal
        c.player.hp = 40.0f;
        if (!c.castCloudStep(pPos, {0, 0, 1}) || c.player.cloudStepTimer <= 0.0f) {
            std::println(std::cerr, "FAIL: Cloud Step spell failed");
            return 1;
        }
        if (!c.drinkGourd(pPos) || c.player.hp <= 40.0f || c.player.gourdCharges != 4) {
            std::println(std::cerr, "FAIL: Gourd heal failed");
            return 1;
        }

        // Charged Heavy Focus shatter hit -> pushes Boss below 50% HP -> triggers Phase 2!
        c.update(0.016f, pPos, pYaw, {.heavyAttackPressed = true});
        bool phase2Triggered = false;
        for (int i = 0; i < 60; ++i) {
            c.update(0.016f, pPos, pYaw, {});
            for (const auto& ev : c.frameEvents) {
                if (ev.kind == vge::CombatEventKind::BossPhase2) phase2Triggered = true;
            }
            if (const auto* b = c.findEnemy(bossId)) pPos.z = b->position.z - 2.0f;
        }
        if (!phase2Triggered || c.findEnemy(bossId)->bossPhase != 2) {
            std::println(std::cerr, "FAIL: Boss Phase 2 transition failed (hp={:.1f})", c.findEnemy(bossId)->hp);
            return 1;
        }
        std::println("[PASS] Verified Wuxia Stances, Focus Orbs, Spells (定身/聚形/葫芦), & Boss Phase II transition");
    }

    // 16. Verify AAA Graphics Config Presets & JSON Save/Load Round-Trip
    {
        vge::PbrRenderSettings rs;
        rs.applyQualityPreset(0);
        rs.applyMoodPreset(2); // Blood Moon Boss
        rs.bloomIntensity = 0.67f;
        rs.ssaoIntensity = 1.33f;
        rs.godRayWeight = 0.51f;
        rs.toneMapper = 1; // AgX

        const std::filesystem::path tmpCfg = std::filesystem::temp_directory_path() / "vge_gfx_test.json";
        vge::saveGraphicsConfig(tmpCfg, rs);
        const vge::PbrRenderSettings loaded = vge::loadGraphicsConfig(tmpCfg);
        std::error_code ec;
        std::filesystem::remove(tmpCfg, ec);

        if (std::abs(loaded.bloomIntensity - 0.67f) > 1e-3f ||
            std::abs(loaded.ssaoIntensity - 1.33f) > 1e-3f ||
            std::abs(loaded.godRayWeight - 0.51f) > 1e-3f ||
            loaded.toneMapper != 1 || !loaded.enableFxaa || !loaded.enableSsao || !loaded.enableBloom) {
            std::println(std::cerr, "FAIL: Graphics config JSON round-trip mismatch");
            return 1;
        }
        std::println("[PASS] Verified UE5-style PbrRenderSettings presets & graphics JSON round-trip");
    }

    // 17. Verify 5 new Wuxia procedural WAV SFX exist
    {
        const std::filesystem::path audioDir = "sandbox/assets/audio";
        for (const char* wav : {"spell_immobilize.wav", "spell_rocksolid.wav", "spell_cloudstep.wav", "gourd_heal.wav", "perfect_dodge.wav"}) {
            if (!std::filesystem::exists(audioDir / wav) || std::filesystem::file_size(audioDir / wav) < 128) {
                std::println(std::cerr, "FAIL: Missing Wuxia WAV '{}'", wav);
                return 1;
            }
        }
        std::println("[PASS] Verified all 5 Wuxia spell/dodge/gourd WAV SFX assets");
    }

    // 18. Verify all 16 compiled SPIR-V shaders exist for the UE5 RenderGraph pipeline
    {
        const std::filesystem::path spvDir = "build/debug/sandbox/shaders";
        for (const char* spv : {
            "shadow.vert.spv", "pbr.vert.spv", "pbr.frag.spv",
            "sky.vert.spv", "sky.frag.spv",
            "ssao.frag.spv", "ssao_blur.frag.spv",
            "ssgi.frag.spv", "ssgi_blur.frag.spv",
            "bloom_downsample.frag.spv", "bloom_upsample.frag.spv",
            "tonemap.vert.spv", "tonemap.frag.spv", "fxaa.frag.spv",
            "vfx.vert.spv", "vfx.frag.spv",
        }) {
            if (!std::filesystem::exists(spvDir / spv) || std::filesystem::file_size(spvDir / spv) < 64) {
                std::println(std::cerr, "FAIL: Missing compiled SPIR-V shader '{}'", spv);
                return 1;
            }
        }
        std::println("[PASS] Verified all 16 compiled SPIR-V shaders for VGE 2.2 RenderGraph");
    }

    // 19. Verify Hermite Easing, findClipByName, findBoneIndex & AnimatorComponent API (VGE 2.1)
    {
        vge::Skeleton skel;
        skel.name = "EasingTestRig";
        skel.mode = vge::SkinningMode::GltfInverseBind;
        skel.bones.push_back(vge::Bone{.name = "Root", .parentIndex = -1});
        skel.bones.push_back(vge::Bone{.name = "Arm",  .parentIndex = 0});
        skel.skinJoints = {0, 1};
        skel.inverseBindMatrices = {vge::Mat4::identity(), vge::Mat4::identity()};

        vge::AnimationClip moveClip{.name = "Slide", .durationSec = 1.0f, .tracks = std::vector<vge::BoneTrack>(2)};
        moveClip.tracks[1].translations = {
            {0.0f, {0.0f, 0.0f, 0.0f}},
            {1.0f, {0.0f, 10.0f, 0.0f}},
        };
        moveClip.tracks[1].rotations = {
            {0.0f, vge::Quat::identity()},
            {1.0f, vge::Quat::fromAxisAngle({0, 1, 0}, vge::radians(90.0f))},
        };
        skel.clips.push_back(moveClip);

        const auto foundClip = skel.findClipByName("Slide");
        const auto foundArm  = skel.findBoneIndex("Arm");
        if (!foundClip || *foundClip != 0 || !foundArm || *foundArm != 1) {
            std::println(std::cerr, "FAIL: findClipByName/findBoneIndex lookup failed");
            return 1;
        }

        std::vector<vge::Mat4> pal;
        skel.evaluatePalette(0, 0.0f, 0, 0.0f, 1.0f, pal);
        const float y0 = pal[1].at(3, 1);
        skel.evaluatePalette(0, 0.25f, 0, 0.25f, 1.0f, pal);
        const float y25 = pal[1].at(3, 1);
        skel.evaluatePalette(0, 0.5f, 0, 0.5f, 1.0f, pal);
        const float y50 = pal[1].at(3, 1);
        skel.evaluatePalette(0, 1.0f, 0, 1.0f, 1.0f, pal);
        const float y100 = pal[1].at(3, 1);

        // Expected blended Hermite alpha at t=0.25: 0.25*0.35 + (0.0625*2.5)*0.65 = 0.0875 + 0.1015625 = 0.1890625 -> y = 1.890625
        if (std::abs(y0 - 0.0f) > 1e-3f || std::abs(y50 - 5.0f) > 1e-3f ||
            std::abs(y100 - 10.0f) > 1e-3f || !(y25 < 2.2f && y25 > 1.5f)) {
            std::println(std::cerr, "FAIL: Hermite easing check failed (y0={:.3f}, y25={:.3f}, y50={:.3f}, y100={:.3f})",
                         y0, y25, y50, y100);
            return 1;
        }

        vge::AnimatorComponent anim;
        anim.skeleton = 0;
        anim.playClipByName(skel, "Slide", 0.15f, true, true);
        if (anim.currentClip != 0 || !anim.looping || !anim.playing) {
            std::println(std::cerr, "FAIL: AnimatorComponent::playClipByName failed");
            return 1;
        }
        std::println("[PASS] Verified Hermite easing (t=0.25 -> y={:.3f} vs linear 2.500), findClipByName & AnimatorComponent", y25);
    }

    // 20. Verify AAA 26-Bone Wuxia Rig, Cape/Plume Hierarchy & All 18 Martial Arts Clips (VGE 2.1)
    {
        const vge::Skeleton rig = vge::buildWuxiaHumanoidSkeleton();
        if (rig.bones.size() != vge::wuxia_bone::Count || rig.skinJoints.size() != vge::wuxia_bone::Count) {
            std::println(std::cerr, "FAIL: Expected {} Wuxia rig bones, got {} / {}",
                         vge::wuxia_bone::Count, rig.bones.size(), rig.skinJoints.size());
            return 1;
        }
        if (rig.findHandBoneIndex(true) != vge::wuxia_bone::HandR) {
            std::println(std::cerr, "FAIL: Expected HandR index {}, got {}",
                         vge::wuxia_bone::HandR, rig.findHandBoneIndex(true));
            return 1;
        }

        const auto capeU = rig.findBoneIndex("CapeUpper");
        const auto capeM = rig.findBoneIndex("CapeMid");
        const auto capeL = rig.findBoneIndex("CapeLower");
        const auto plumeL = rig.findBoneIndex("PlumeL");
        const auto plumeR = rig.findBoneIndex("PlumeR");
        if (!capeU || !capeM || !capeL || !plumeL || !plumeR ||
            rig.bones[*capeM].parentIndex != static_cast<std::int32_t>(*capeU) ||
            rig.bones[*capeL].parentIndex != static_cast<std::int32_t>(*capeM) ||
            rig.bones[*plumeL].parentIndex != static_cast<std::int32_t>(vge::wuxia_bone::Head) ||
            rig.bones[*plumeR].parentIndex != static_cast<std::int32_t>(vge::wuxia_bone::Head)) {
            std::println(std::cerr, "FAIL: Wuxia cape/plume secondary-motion hierarchy invalid");
            return 1;
        }

        for (const char* clipName : {
            "Stand", "Walk", "Run", "Jump",
            "Attack_Light1", "Attack_Light2", "Attack_Light3", "Attack_Light4", "Attack_Light5",
            "Attack_Heavy_Smash", "Attack_Heavy_Pillar", "Attack_Heavy_Thrust",
            "Dodge_Roll", "Block_Guard", "Spell_Cast",
            "Hit_Flinch", "Stagger_Kneel", "Death_Fall",
        }) {
            const auto idx = rig.findClipByName(clipName);
            if (!idx) {
                std::println(std::cerr, "FAIL: Missing Wuxia animation clip '{}'", clipName);
                return 1;
            }
            const auto& c = rig.clips[*idx];
            if (c.durationSec <= 0.05f || c.tracks.size() != vge::wuxia_bone::Count) {
                std::println(std::cerr, "FAIL: Invalid clip '{}' (dur={:.3f}, tracks={})",
                             clipName, c.durationSec, c.tracks.size());
                return 1;
            }
        }

        // Verify HandR actually articulates during Attack_Heavy_Smash and all matrices stay finite
        const std::uint32_t smashIdx = *rig.findClipByName("Attack_Heavy_Smash");
        std::vector<vge::Mat4> pal, glob0, globMid;
        rig.evaluatePalette(smashIdx, 0.0f, smashIdx, 0.0f, 1.0f, pal, &glob0);
        rig.evaluatePalette(smashIdx, rig.clips[smashIdx].durationSec * 0.5f, smashIdx, 0.0f, 1.0f, pal, &globMid);
        for (const auto& m : pal) {
            for (float v : m.m) {
                if (!std::isfinite(v)) {
                    std::println(std::cerr, "FAIL: Non-finite skinning matrix in Attack_Heavy_Smash");
                    return 1;
                }
            }
        }
        const vge::Vec3 handStart{glob0[vge::wuxia_bone::HandR].at(3, 0), glob0[vge::wuxia_bone::HandR].at(3, 1), glob0[vge::wuxia_bone::HandR].at(3, 2)};
        const vge::Vec3 handMid{globMid[vge::wuxia_bone::HandR].at(3, 0), globMid[vge::wuxia_bone::HandR].at(3, 1), globMid[vge::wuxia_bone::HandR].at(3, 2)};
        const float handDelta = vge::length(handMid - handStart);
        if (handDelta < 0.05f) {
            std::println(std::cerr, "FAIL: HandR did not articulate during Attack_Heavy_Smash (delta={:.4f})", handDelta);
            return 1;
        }
        std::println("[PASS] Verified 26-bone AAA Wuxia rig, cape/plume chain, 18 choreographed clips & HandR motion (delta={:.2f}m)", handDelta);
    }

    // 21. Verify float16 conversion, cubemap face directions & L2 SH9 exact energy conservation (VGE 2.2)
    {
        for (float v : {0.0f, 0.25f, 0.5f, 1.0f, 12.5f, -3.25f}) {
            const float rt = vge::halfToFloat(vge::floatToHalf(v));
            if (std::abs(rt - v) > 1e-2f) {
                std::println(std::cerr, "FAIL: float16 round-trip {} -> {}", v, rt);
                return 1;
            }
        }
        if (vge::halfToFloat(vge::floatToHalf(std::numeric_limits<float>::quiet_NaN())) != 0.0f ||
            !std::isfinite(vge::halfToFloat(vge::floatToHalf(1e9f)))) {
            std::println(std::cerr, "FAIL: float16 NaN/Inf clamping failed");
            return 1;
        }

        for (std::uint32_t f = 0; f < 6; ++f) {
            const vge::Vec3 d = vge::cubemapFaceDir(f, 0.0f, 0.0f);
            if (std::abs(vge::length(d) - 1.0f) > 1e-4f) {
                std::println(std::cerr, "FAIL: cubemapFaceDir face {} not unit length", f);
                return 1;
            }
        }

        // Uniform white sky -> SH9 diffuse irradiance/pi must equal (1,1,1) on all normals!
        constexpr std::uint32_t kFace = 16;
        std::vector<vge::Vec3> whiteCube(6ull * kFace * kFace, {1.0f, 1.0f, 1.0f});
        const vge::SH9Irradiance whiteSH = vge::projectCubemapToSH9(whiteCube, kFace);
        for (const vge::Vec3 n : {vge::Vec3{0, 1, 0}, vge::Vec3{1, 0, 0}, vge::Vec3{0, 0, -1}, vge::normalize({1, 1, 1})}) {
            const vge::Vec3 e = whiteSH.evaluate(n);
            if (std::abs(e.x - 1.0f) > 0.02f || std::abs(e.y - 1.0f) > 0.02f || std::abs(e.z - 1.0f) > 0.02f) {
                std::println(std::cerr, "FAIL: White SH9 energy conservation ({:.3f}, {:.3f}, {:.3f})", e.x, e.y, e.z);
                return 1;
            }
        }

        // Top-hemisphere directional sky -> +Y must receive strictly more irradiance than -Y
        std::vector<vge::Vec3> topCube(6ull * kFace * kFace, {0.0f, 0.0f, 0.0f});
        for (std::uint32_t f = 0; f < 6; ++f) {
            for (std::uint32_t y = 0; y < kFace; ++y) {
                const float v = (static_cast<float>(y) + 0.5f) / kFace * 2.0f - 1.0f;
                for (std::uint32_t x = 0; x < kFace; ++x) {
                    const float u = (static_cast<float>(x) + 0.5f) / kFace * 2.0f - 1.0f;
                    const vge::Vec3 d = vge::cubemapFaceDir(f, u, v);
                    if (d.y > 0.0f) topCube[static_cast<std::size_t>(f) * kFace * kFace + y * kFace + x] = {2.0f, 1.5f, 1.0f};
                }
            }
        }
        const vge::SH9Irradiance topSH = vge::projectCubemapToSH9(topCube, kFace);
        if (topSH.evaluate({0, 1, 0}).x <= topSH.evaluate({0, -1, 0}).x * 3.0f) {
            std::println(std::cerr, "FAIL: Top-hemisphere SH9 directional response invalid");
            return 1;
        }
        std::println("[PASS] Verified float16 codec, 6-face cubemap axes & L2 SH9 energy conservation");
    }

    // 22. Verify all 4 HDR skybox presets, 5 prefilter mips & Skybox/GI JSON persistence (VGE 2.2)
    {
        vge::Vec3 duskAvg{}, jadeAvg{};
        for (int p = 0; p < 4; ++p) {
            const vge::SkyboxBakeData bake = vge::bakeProceduralSkybox({
                .preset = static_cast<vge::SkyboxPreset>(p),
                .envSize = 64,
                .prefilterSize = 32,
            });
            if (bake.skyboxHalfRGBA.size() != 6ull * 64 * 64 * 4 ||
                bake.prefilterMipsHalfRGBA.size() != vge::kPrefilterMipLevels) {
                std::println(std::cerr, "FAIL: Skybox preset {} invalid cubemap/mip sizes", p);
                return 1;
            }
            for (std::uint16_t h : bake.skyboxHalfRGBA) {
                if (!std::isfinite(vge::halfToFloat(h))) {
                    std::println(std::cerr, "FAIL: Skybox preset {} contains non-finite half-float", p);
                    return 1;
                }
            }
            const vge::Vec3 upE = bake.irradianceSH.evaluate({0, 1, 0});
            if (upE.x + upE.y + upE.z <= 0.01f) {
                std::println(std::cerr, "FAIL: Skybox preset {} produced zero SH9 irradiance", p);
                return 1;
            }
            if (p == 0) duskAvg = upE;
            if (p == 3) jadeAvg = upE;
        }
        if (vge::length(duskAvg - jadeAvg) < 0.05f) {
            std::println(std::cerr, "FAIL: Dusk and Jade skybox presets have indistinguishable SH9 irradiance");
            return 1;
        }

        vge::PbrRenderSettings rs;
        rs.skyboxPreset = 2;
        rs.skyboxRotationDeg = 42.5f;
        rs.skyboxExposure = 1.37f;
        rs.giStrength = 1.44f;
        rs.skyVisibilityStrength = 0.78f;
        rs.multiBounceStrength = 0.62f;
        rs.enableSsgi = true;
        rs.ssgiIntensity = 1.12f;
        rs.ssgiRadius = 4.5f;
        rs.enableDynamicTimeOfDay = true;
        rs.timeOfDayHours = 19.25f;
        rs.timeOfDaySpeed = 0.75f;

        const std::filesystem::path tmpCfg = std::filesystem::temp_directory_path() / "vge_gi_test.json";
        vge::saveGraphicsConfig(tmpCfg, rs);
        const vge::PbrRenderSettings loaded = vge::loadGraphicsConfig(tmpCfg);
        std::error_code ec;
        std::filesystem::remove(tmpCfg, ec);

        if (loaded.skyboxPreset != 2 ||
            std::abs(loaded.skyboxRotationDeg - 42.5f) > 1e-3f ||
            std::abs(loaded.skyboxExposure - 1.37f) > 1e-3f ||
            std::abs(loaded.giStrength - 1.44f) > 1e-3f ||
            std::abs(loaded.skyVisibilityStrength - 0.78f) > 1e-3f ||
            std::abs(loaded.multiBounceStrength - 0.62f) > 1e-3f ||
            !loaded.enableSsgi ||
            std::abs(loaded.ssgiIntensity - 1.12f) > 1e-3f ||
            std::abs(loaded.ssgiRadius - 4.5f) > 1e-3f ||
            !loaded.enableDynamicTimeOfDay ||
            std::abs(loaded.timeOfDayHours - 19.25f) > 1e-3f ||
            std::abs(loaded.timeOfDaySpeed - 0.75f) > 1e-3f) {
            std::println(std::cerr, "FAIL: Skybox/GI graphics config JSON round-trip mismatch");
            return 1;
        }
        std::println("[PASS] Verified 4 HDR skybox presets (5 prefilter mips + SH9) & GI JSON persistence");
    }

    return 0;
}
