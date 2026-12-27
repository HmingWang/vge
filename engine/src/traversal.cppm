export module vge:traversal;

import std;
import :math;
import :physics;

export namespace vge {

enum class TraversalMode : int {
    OnFoot = 0,
    GroundMount = 1,
    FlyingMount = 2,
    Swimming = 3,
};

enum class InteriorKind : int {
    Exterior = 0,
    Castle = 1,
    Cave = 2,
    Dungeon = 3,
};

struct WaterVolumeDef {
    std::string name;
    Vec3 center{};
    Vec3 halfExtents{20.0f, 10.0f, 20.0f};
    float surfaceY = -0.5f;
};

struct InteriorZoneDef {
    std::string name;
    InteriorKind kind = InteriorKind::Castle;
    Vec3 center{};
    Vec3 halfExtents{15.0f, 10.0f, 15.0f};
    float sunDimFactor = 0.25f;
    float skyAmbientScale = 0.40f;
    Vec3 interiorFogColor{0.08f, 0.09f, 0.12f};
    float interiorFogDensity = 0.018f;
};

inline const char* traversalModeName(TraversalMode m) noexcept {
    switch (m) {
        case TraversalMode::OnFoot:      return "步行";
        case TraversalMode::GroundMount: return "墨麒麟战马";
        case TraversalMode::FlyingMount: return "苍穹应龙";
        case TraversalMode::Swimming:    return "水下游泳";
    }
    return "步行";
}

inline const char* interiorKindName(InteriorKind k) noexcept {
    switch (k) {
        case InteriorKind::Exterior: return "室外";
        case InteriorKind::Castle:   return "城堡";
        case InteriorKind::Cave:     return "地洞";
        case InteriorKind::Dungeon:  return "地下城";
    }
    return "室外";
}

inline std::optional<float> findWaterSurfaceAt(std::span<const WaterVolumeDef> volumes, const Vec3& pos) noexcept {
    for (const auto& v : volumes) {
        if (std::abs(pos.x - v.center.x) <= v.halfExtents.x &&
            std::abs(pos.z - v.center.z) <= v.halfExtents.z &&
            pos.y >= (v.center.y - v.halfExtents.y) &&
            pos.y <= (v.surfaceY + 1.5f)) {
            return v.surfaceY;
        }
    }
    return std::nullopt;
}

inline const InteriorZoneDef* findInteriorZoneAt(std::span<const InteriorZoneDef> zones, const Vec3& pos) noexcept {
    const InteriorZoneDef* best = nullptr;
    float bestVol = std::numeric_limits<float>::max();
    for (const auto& z : zones) {
        if (std::abs(pos.x - z.center.x) <= z.halfExtents.x &&
            std::abs(pos.y - z.center.y) <= z.halfExtents.y &&
            std::abs(pos.z - z.center.z) <= z.halfExtents.z) {
            const float vol = z.halfExtents.x * z.halfExtents.y * z.halfExtents.z;
            if (vol < bestVol) {
                bestVol = vol;
                best = &z;
            }
        }
    }
    return best;
}

struct TraversalInput {
    Vec3 horizMoveDir{};   // Normalized desired XZ direction (or zero)
    bool ascendHeld = false;
    bool descendHeld = false;
    bool boostOrWalkHeld = false; // Shift: walk on foot, turbo boost on FlyingMount/Swimming, gallop sprint on GroundMount
    bool jumpPressed = false;
    bool rightMouseHeld = false;
    float cameraPitchDeg = 0.0f;
    bool grounded = true;
};

struct TraversalUpdateResult {
    Vec3 desiredVelocity{};
    bool useFree3DPhysics = false;
    bool allowJump = false;
    float jumpSpeed = 8.4f;
    float stepUpHeight = 0.70f;
    bool enteredWater = false;
    bool autoDismountedInterior = false;
    bool boosting = false;
};

class TraversalController {
public:
    TraversalMode mode = TraversalMode::OnFoot;
    float groundMountSpeed = 15.5f;
    float groundMountSprintSpeed = 20.5f;
    float groundMountJump = 11.2f;
    float flyCruiseSpeed = 24.0f;
    float flyBoostSpeed = 38.0f;
    float flyVertSpeed = 14.5f;
    float swimSpeed = 6.8f;
    float swimBoostSpeed = 10.5f;
    float swimVertSpeed = 5.4f;

    float oxygen = 100.0f;
    float maxOxygen = 100.0f;
    float visualPitchDeg = 0.0f;
    float visualRollDeg = 0.0f;
    float mountAnimPhase = 0.0f;

    float activeWaterSurfaceY = -1000.0f;
    bool headUnderwater = false;
    bool cameraUnderwater = false;
    float underwaterDepth = 0.0f;
    float underwaterBlend = 0.0f;

    InteriorKind activeInteriorKind = InteriorKind::Exterior;
    std::string activeInteriorName;
    float interiorBlend = 0.0f;
    float interiorSunScale = 1.0f;
    float currentSpeedMps = 0.0f;

    bool toggleGroundMount(bool inWaterOrLowCeiling = false) noexcept {
        if (mode == TraversalMode::GroundMount) {
            mode = TraversalMode::OnFoot;
            return true;
        }
        if (inWaterOrLowCeiling || mode == TraversalMode::Swimming) {
            return false;
        }
        mode = TraversalMode::GroundMount;
        return true;
    }

    bool toggleFlyingMount(bool inTightInterior = false) noexcept {
        if (mode == TraversalMode::FlyingMount) {
            mode = TraversalMode::OnFoot;
            return true;
        }
        if (inTightInterior || mode == TraversalMode::Swimming) {
            return false;
        }
        mode = TraversalMode::FlyingMount;
        return true;
    }

    void dismount() noexcept {
        if (mode == TraversalMode::GroundMount || mode == TraversalMode::FlyingMount) {
            mode = TraversalMode::OnFoot;
        }
    }

    float riderSeatOffsetY() const noexcept {
        if (mode == TraversalMode::GroundMount) return 1.36f;
        if (mode == TraversalMode::FlyingMount) return 1.18f;
        return 0.0f;
    }

    TraversalUpdateResult computeDesiredMotion(
        float dt,
        const Vec3& playerPos,
        float playerYawDeg,
        float yawDeltaDeg,
        const TraversalInput& in,
        std::span<const WaterVolumeDef> waterVolumes,
        std::span<const InteriorZoneDef> interiors,
        const Vec3& cameraEyePos
    ) noexcept {
        dt = std::clamp(dt, 1e-4f, 0.05f);
        TraversalUpdateResult res{};

        // 1. Interior Zone Detection & Smooth Lighting Transition
        const InteriorZoneDef* interior = findInteriorZoneAt(interiors, playerPos + Vec3{0.0f, 1.0f, 0.0f});
        const float targetIntBlend = interior ? 1.0f : 0.0f;
        const float targetSunScale = interior ? interior->sunDimFactor : 1.0f;
        const float iLerp = std::min(1.0f, dt * 2.8f);
        interiorBlend += (targetIntBlend - interiorBlend) * iLerp;
        interiorSunScale += (targetSunScale - interiorSunScale) * iLerp;

        if (interior) {
            activeInteriorKind = interior->kind;
            activeInteriorName = interior->name;
            if (mode == TraversalMode::FlyingMount &&
                (interior->kind == InteriorKind::Cave || interior->kind == InteriorKind::Dungeon)) {
                mode = TraversalMode::OnFoot;
                res.autoDismountedInterior = true;
            }
        } else {
            activeInteriorKind = InteriorKind::Exterior;
            activeInteriorName.clear();
        }

        // 2. Water Submersion & Oxygen Breath Simulation
        const auto waterSurf = findWaterSurfaceAt(waterVolumes, playerPos);
        if (waterSurf) {
            activeWaterSurfaceY = *waterSurf;
            const float submersion = *waterSurf - playerPos.y;
            if (submersion > 0.85f && mode != TraversalMode::Swimming) {
                mode = TraversalMode::Swimming;
                res.enteredWater = true;
            } else if (submersion < 0.50f && mode == TraversalMode::Swimming && in.grounded && !in.descendHeld) {
                mode = TraversalMode::OnFoot;
            }
            headUnderwater = (playerPos.y + 1.55f < *waterSurf);
            underwaterDepth = std::max(0.0f, *waterSurf - playerPos.y);
        } else {
            if (mode == TraversalMode::Swimming) {
                mode = TraversalMode::OnFoot;
            }
            headUnderwater = false;
            underwaterDepth = 0.0f;
        }

        if (headUnderwater) {
            oxygen = std::max(0.0f, oxygen - 4.5f * dt);
        } else {
            oxygen = std::min(maxOxygen, oxygen + 28.0f * dt);
        }

        // Camera underwater post-processing blend
        const auto camWater = findWaterSurfaceAt(waterVolumes, cameraEyePos);
        cameraUnderwater = (camWater.has_value() && cameraEyePos.y < *camWater);
        if (cameraUnderwater && !waterSurf) {
            activeWaterSurfaceY = *camWater;
        }
        const float targetUw = cameraUnderwater ? 1.0f : 0.0f;
        underwaterBlend += (targetUw - underwaterBlend) * std::min(1.0f, dt * 7.5f);
        if (!waterSurf && !cameraUnderwater && underwaterBlend < 0.01f) {
            activeWaterSurfaceY = -1000.0f;
        }

        // 3. Mode-Specific 3D Motion, Banking & Anim Phase
        const float moveLen = length(in.horizMoveDir);
        const Vec3 hDir = (moveLen > 0.01f) ? (in.horizMoveDir * (1.0f / moveLen)) : Vec3{};
        const float yawRate = (dt > 1e-4f) ? (yawDeltaDeg / dt) : 0.0f;

        float targetPitch = 0.0f;
        float targetRoll = 0.0f;

        switch (mode) {
            case TraversalMode::OnFoot: {
                const float spd = in.boostOrWalkHeld ? 2.6f : 7.0f;
                res.desiredVelocity = hDir * spd;
                res.useFree3DPhysics = false;
                res.allowJump = in.jumpPressed;
                res.jumpSpeed = 8.4f;
                res.stepUpHeight = 0.70f;
                break;
            }
            case TraversalMode::GroundMount: {
                const float spd = in.boostOrWalkHeld ? groundMountSprintSpeed : groundMountSpeed;
                res.desiredVelocity = hDir * spd;
                res.useFree3DPhysics = false;
                res.allowJump = in.jumpPressed;
                res.jumpSpeed = groundMountJump;
                res.stepUpHeight = 1.15f;
                res.boosting = in.boostOrWalkHeld && moveLen > 0.01f;
                targetRoll = std::clamp(-yawRate * 0.09f, -14.0f, 14.0f);
                mountAnimPhase += dt * (moveLen > 0.01f ? (in.boostOrWalkHeld ? 12.5f : 9.2f) : 2.1f);
                break;
            }
            case TraversalMode::FlyingMount: {
                const float spd = in.boostOrWalkHeld ? flyBoostSpeed : flyCruiseSpeed;
                Vec3 vel = hDir * spd;
                float vy = 0.0f;
                if (in.ascendHeld)  vy += flyVertSpeed;
                if (in.descendHeld) vy -= flyVertSpeed;
                // Pitch-guided 3D flight when holding RMB & moving forward
                if (in.rightMouseHeld && moveLen > 0.01f && !in.ascendHeld && !in.descendHeld) {
                    const float pitchFactor = std::sin(radians(std::clamp(-in.cameraPitchDeg, -55.0f, 55.0f)));
                    vy += pitchFactor * spd * 0.65f;
                }
                vel.y = vy;
                res.desiredVelocity = vel;
                res.useFree3DPhysics = true;
                res.boosting = in.boostOrWalkHeld && length(vel) > 1.0f;
                targetPitch = std::clamp(-vy * 1.45f, -32.0f, 32.0f);
                targetRoll = std::clamp(-yawRate * 0.22f, -34.0f, 34.0f);
                mountAnimPhase += dt * (res.boosting ? 7.8f : (moveLen > 0.01f ? 5.2f : 3.4f));
                break;
            }
            case TraversalMode::Swimming: {
                const float spd = in.boostOrWalkHeld ? swimBoostSpeed : swimSpeed;
                Vec3 vel = hDir * spd;
                float vy = 0.0f;
                if (in.ascendHeld)  vy += swimVertSpeed;
                if (in.descendHeld) vy -= swimVertSpeed;
                if (in.rightMouseHeld && moveLen > 0.01f && !in.ascendHeld && !in.descendHeld) {
                    const float pitchFactor = std::sin(radians(std::clamp(-in.cameraPitchDeg, -60.0f, 60.0f)));
                    vy += pitchFactor * spd * 0.72f;
                }
                // Keep swimmer gently buoyant at surface unless actively diving
                if (waterSurf) {
                    const float maxSwimY = *waterSurf - 0.65f;
                    if (playerPos.y > maxSwimY && vy > 0.0f) {
                        vy = 0.0f;
                    } else if (playerPos.y < maxSwimY && !in.ascendHeld && !in.descendHeld && std::abs(vy) < 0.05f) {
                        vy = 0.25f; // gentle natural upward buoyancy
                    }
                }
                vel.y = vy;
                res.desiredVelocity = vel;
                res.useFree3DPhysics = true;
                res.boosting = in.boostOrWalkHeld && length(vel) > 0.5f;
                targetPitch = std::clamp(vy * 3.0f, -26.0f, 26.0f);
                targetRoll = std::clamp(-yawRate * 0.08f, -12.0f, 12.0f);
                mountAnimPhase += dt * (moveLen > 0.01f ? 5.8f : 1.9f);
                break;
            }
        }

        const float prK = std::min(1.0f, dt * 8.0f);
        visualPitchDeg += (targetPitch - visualPitchDeg) * prK;
        visualRollDeg  += (targetRoll  - visualRollDeg)  * prK;
        currentSpeedMps = length(res.desiredVelocity);
        (void)playerYawDeg;
        return res;
    }
};

} // namespace vge
