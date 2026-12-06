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
    return 0;
}
