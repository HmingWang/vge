module;

#include <Jolt/Jolt.h>
#include <Jolt/RegisterTypes.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Core/JobSystemThreadPool.h>
#include <Jolt/Physics/PhysicsSettings.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyActivationListener.h>
#include <Jolt/Physics/Character/CharacterVirtual.h>

module vge;

import std;
import :math;
import :physics;
import :jolt;

namespace vge {

namespace {

namespace Layers {
static constexpr JPH::ObjectLayer NON_MOVING = 0;
static constexpr JPH::ObjectLayer MOVING     = 1;
static constexpr JPH::ObjectLayer SENSOR     = 2;
static constexpr JPH::ObjectLayer NUM_LAYERS = 3;
} // namespace Layers

namespace BroadPhaseLayers {
static constexpr JPH::BroadPhaseLayer NON_MOVING(0);
static constexpr JPH::BroadPhaseLayer MOVING(1);
static constexpr JPH::uint NUM_LAYERS = 2;
} // namespace BroadPhaseLayers

class BPLayerInterfaceImpl final : public JPH::BroadPhaseLayerInterface {
public:
    BPLayerInterfaceImpl() {
        m_map[Layers::NON_MOVING] = BroadPhaseLayers::NON_MOVING;
        m_map[Layers::MOVING]     = BroadPhaseLayers::MOVING;
        m_map[Layers::SENSOR]     = BroadPhaseLayers::NON_MOVING;
    }
    JPH::uint GetNumBroadPhaseLayers() const override { return BroadPhaseLayers::NUM_LAYERS; }
    JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer inLayer) const override { return m_map[inLayer]; }
#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
    const char* GetBroadPhaseLayerName(JPH::BroadPhaseLayer inLayer) const override {
        return (inLayer == BroadPhaseLayers::NON_MOVING) ? "NON_MOVING" : "MOVING";
    }
#endif
private:
    JPH::BroadPhaseLayer m_map[Layers::NUM_LAYERS];
};

class ObjectVsBroadPhaseLayerFilterImpl final : public JPH::ObjectVsBroadPhaseLayerFilter {
public:
    bool ShouldCollide(JPH::ObjectLayer inLayer1, JPH::BroadPhaseLayer inLayer2) const override {
        switch (inLayer1) {
            case Layers::NON_MOVING: return inLayer2 == BroadPhaseLayers::MOVING;
            case Layers::MOVING:     return true;
            case Layers::SENSOR:     return inLayer2 == BroadPhaseLayers::MOVING;
            default:                 return false;
        }
    }
};

class ObjectLayerPairFilterImpl final : public JPH::ObjectLayerPairFilter {
public:
    bool ShouldCollide(JPH::ObjectLayer inObj1, JPH::ObjectLayer inObj2) const override {
        switch (inObj1) {
            case Layers::NON_MOVING: return inObj2 == Layers::MOVING;
            case Layers::MOVING:     return true;
            case Layers::SENSOR:     return inObj2 == Layers::MOVING;
            default:                 return false;
        }
    }
};

class StaticOnlyObjectLayerFilter final : public JPH::ObjectLayerFilter {
public:
    bool ShouldCollide(JPH::ObjectLayer inLayer) const override {
        return inLayer == Layers::NON_MOVING;
    }
};

class NonSensorObjectLayerFilter final : public JPH::ObjectLayerFilter {
public:
    bool ShouldCollide(JPH::ObjectLayer inLayer) const override {
        return inLayer == Layers::NON_MOVING || inLayer == Layers::MOVING;
    }
};

inline JPH::Vec3 toJph(const Vec3& v) noexcept { return JPH::Vec3(v.x, v.y, v.z); }
inline JPH::RVec3 toJphR(const Vec3& v) noexcept { return JPH::RVec3(v.x, v.y, v.z); }
inline Vec3 fromJph(const JPH::Vec3& v) noexcept { return {v.GetX(), v.GetY(), v.GetZ()}; }

inline Vec3 quatToEulerDeg(const JPH::Quat& q) noexcept {
    const float qx = q.GetX(), qy = q.GetY(), qz = q.GetZ(), qw = q.GetW();
    const float sinr = 2.0f * (qw * qx + qy * qz);
    const float cosr = 1.0f - 2.0f * (qx * qx + qy * qy);
    const float sinp = std::clamp(2.0f * (qw * qy - qz * qx), -1.0f, 1.0f);
    const float siny = 2.0f * (qw * qz + qx * qy);
    const float cosy = 1.0f - 2.0f * (qy * qy + qz * qz);
    return {
        degrees(std::atan2(sinr, cosr)),
        degrees(std::asin(sinp)),
        degrees(std::atan2(siny, cosy)),
    };
}

void ensureJoltGlobalsInitialized() {
    static std::once_flag once;
    std::call_once(once, []() {
        JPH::RegisterDefaultAllocator();
        JPH::Factory::sInstance = new JPH::Factory();
        JPH::RegisterTypes();
    });
}

} // namespace

struct PhysicsWorld::Impl {
    struct JoltInitGuard {
        JoltInitGuard() { ensureJoltGlobalsInitialized(); }
    } initGuard;

    BPLayerInterfaceImpl bpLayerInterface;
    ObjectVsBroadPhaseLayerFilterImpl objVsBpFilter;
    ObjectLayerPairFilterImpl objPairFilter;

    JPH::TempAllocatorImpl tempAllocator{32 * 1024 * 1024};
    JPH::JobSystemThreadPool jobSystem{
        JPH::cMaxPhysicsJobs,
        JPH::cMaxPhysicsBarriers,
        std::max(1, static_cast<int>(std::thread::hardware_concurrency()) - 1)
    };
    JPH::PhysicsSystem physicsSystem;

    JPH::BodyID staticWorldBody{};
    std::size_t staticTriCount = 0;

    std::vector<JPH::BodyID> extraStaticBodies;
    std::unordered_map<std::uint32_t, std::size_t> extraStaticTriCounts;
    std::size_t extraStaticTriTotal = 0;

    std::vector<JPH::BodyID> dynamicBodies;
    std::vector<TriggerZoneDef> triggers;

    JPH::Ref<JPH::CharacterVirtual> character;
    float charHalfHeight = 0.875f;
    bool hasCharacter = false;

    Impl() {
        ensureJoltGlobalsInitialized();
        constexpr JPH::uint cMaxBodies = 4096;
        constexpr JPH::uint cNumBodyMutexes = 0;
        constexpr JPH::uint cMaxBodyPairs = 4096;
        constexpr JPH::uint cMaxContactConstraints = 2048;

        physicsSystem.Init(
            cMaxBodies,
            cNumBodyMutexes,
            cMaxBodyPairs,
            cMaxContactConstraints,
            bpLayerInterface,
            objVsBpFilter,
            objPairFilter
        );
        physicsSystem.SetGravity(JPH::Vec3(0.0f, -22.0f, 0.0f));
    }

    ~Impl() {
        auto& bi = physicsSystem.GetBodyInterface();
        for (const auto& id : dynamicBodies) {
            if (!id.IsInvalid()) {
                bi.RemoveBody(id);
                bi.DestroyBody(id);
            }
        }
        for (const auto& tz : triggers) {
            if (tz.sensorBodyId != kInvalidPhysicsBody) {
                JPH::BodyID bid(tz.sensorBodyId);
                bi.RemoveBody(bid);
                bi.DestroyBody(bid);
            }
        }
        for (const auto& bid : extraStaticBodies) {
            if (!bid.IsInvalid()) {
                bi.RemoveBody(bid);
                bi.DestroyBody(bid);
            }
        }
        if (!staticWorldBody.IsInvalid()) {
            bi.RemoveBody(staticWorldBody);
            bi.DestroyBody(staticWorldBody);
        }
    }
};

PhysicsWorld::PhysicsWorld() : m_impl(std::make_unique<Impl>()) {}
PhysicsWorld::~PhysicsWorld() = default;

void PhysicsWorld::rebuildStaticWorld(const CollisionWorld& collisionWorld) {
    auto& bi = m_impl->physicsSystem.GetBodyInterface();
    if (!m_impl->staticWorldBody.IsInvalid()) {
        bi.RemoveBody(m_impl->staticWorldBody);
        bi.DestroyBody(m_impl->staticWorldBody);
        m_impl->staticWorldBody = JPH::BodyID();
        m_impl->staticTriCount = 0;
    }

    const auto& tris = collisionWorld.triangles();
    if (tris.empty()) return;

    JPH::TriangleList jphTris;
    jphTris.reserve(tris.size());
    for (const auto& t : tris) {
        jphTris.emplace_back(
            JPH::Float3(t.a.x, t.a.y, t.a.z),
            JPH::Float3(t.b.x, t.b.y, t.b.z),
            JPH::Float3(t.c.x, t.c.y, t.c.z)
        );
    }

    JPH::MeshShapeSettings meshSettings(std::move(jphTris));
    auto shapeResult = meshSettings.Create();
    if (shapeResult.HasError()) {
        std::println(std::cerr, "[VGE Jolt] Failed to build MeshShape: {}", shapeResult.GetError().c_str());
        return;
    }

    JPH::BodyCreationSettings bodySettings(
        shapeResult.Get(),
        JPH::RVec3::sZero(),
        JPH::Quat::sIdentity(),
        JPH::EMotionType::Static,
        Layers::NON_MOVING
    );
    m_impl->staticWorldBody = bi.CreateAndAddBody(bodySettings, JPH::EActivation::DontActivate);
    m_impl->staticTriCount = tris.size();
    m_impl->physicsSystem.OptimizeBroadPhase();
}

PhysicsBodyId PhysicsWorld::addStaticMesh(std::span<const CollisionTriangle> triangles) {
    if (triangles.empty()) return kInvalidPhysicsBody;

    JPH::TriangleList jphTris;
    jphTris.reserve(triangles.size());
    for (const auto& t : triangles) {
        jphTris.emplace_back(
            JPH::Float3(t.a.x, t.a.y, t.a.z),
            JPH::Float3(t.b.x, t.b.y, t.b.z),
            JPH::Float3(t.c.x, t.c.y, t.c.z)
        );
    }

    JPH::MeshShapeSettings meshSettings(std::move(jphTris));
    auto shapeResult = meshSettings.Create();
    if (shapeResult.HasError()) {
        std::println(std::cerr, "[VGE Jolt] Failed to build chunk MeshShape: {}", shapeResult.GetError().c_str());
        return kInvalidPhysicsBody;
    }

    auto& bi = m_impl->physicsSystem.GetBodyInterface();
    JPH::BodyCreationSettings bodySettings(
        shapeResult.Get(),
        JPH::RVec3::sZero(),
        JPH::Quat::sIdentity(),
        JPH::EMotionType::Static,
        Layers::NON_MOVING
    );
    const JPH::BodyID id = bi.CreateAndAddBody(bodySettings, JPH::EActivation::DontActivate);
    if (id.IsInvalid()) return kInvalidPhysicsBody;

    const PhysicsBodyId raw = id.GetIndexAndSequenceNumber();
    m_impl->extraStaticBodies.push_back(id);
    m_impl->extraStaticTriCounts[raw] = triangles.size();
    m_impl->extraStaticTriTotal += triangles.size();
    return raw;
}

void PhysicsWorld::removeStaticMesh(PhysicsBodyId bodyId) {
    if (bodyId == kInvalidPhysicsBody) return;
    JPH::BodyID bid(bodyId);
    auto& bi = m_impl->physicsSystem.GetBodyInterface();
    if (bi.IsAdded(bid)) {
        bi.RemoveBody(bid);
        bi.DestroyBody(bid);
    }
    if (auto it = m_impl->extraStaticTriCounts.find(bodyId); it != m_impl->extraStaticTriCounts.end()) {
        m_impl->extraStaticTriTotal = (m_impl->extraStaticTriTotal >= it->second)
            ? (m_impl->extraStaticTriTotal - it->second)
            : 0;
        m_impl->extraStaticTriCounts.erase(it);
    }
    std::erase(m_impl->extraStaticBodies, bid);
}

void PhysicsWorld::clearExtraStaticMeshes() {
    auto& bi = m_impl->physicsSystem.GetBodyInterface();
    for (const auto& bid : m_impl->extraStaticBodies) {
        if (!bid.IsInvalid() && bi.IsAdded(bid)) {
            bi.RemoveBody(bid);
            bi.DestroyBody(bid);
        }
    }
    m_impl->extraStaticBodies.clear();
    m_impl->extraStaticTriCounts.clear();
    m_impl->extraStaticTriTotal = 0;
}

PhysicsBodyId PhysicsWorld::spawnDynamicBox(const Vec3& position, const Vec3& halfExtents, float mass, const Vec3& linearVelocity) {
    auto& bi = m_impl->physicsSystem.GetBodyInterface();
    auto shape = new JPH::BoxShape(toJph(halfExtents));
    JPH::BodyCreationSettings bcs(
        shape,
        toJphR(position),
        JPH::Quat::sIdentity(),
        JPH::EMotionType::Dynamic,
        Layers::MOVING
    );
    bcs.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
    bcs.mMassPropertiesOverride.mMass = std::max(0.5f, mass);
    bcs.mFriction = 0.65f;
    bcs.mRestitution = 0.22f;
    bcs.mLinearVelocity = toJph(linearVelocity);

    const JPH::BodyID id = bi.CreateAndAddBody(bcs, JPH::EActivation::Activate);
    if (id.IsInvalid()) return kInvalidPhysicsBody;
    m_impl->dynamicBodies.push_back(id);
    return id.GetIndexAndSequenceNumber();
}

PhysicsBodyId PhysicsWorld::spawnDynamicSphere(const Vec3& position, float radius, float mass, const Vec3& linearVelocity) {
    auto& bi = m_impl->physicsSystem.GetBodyInterface();
    auto shape = new JPH::SphereShape(std::max(0.08f, radius));
    JPH::BodyCreationSettings bcs(
        shape,
        toJphR(position),
        JPH::Quat::sIdentity(),
        JPH::EMotionType::Dynamic,
        Layers::MOVING
    );
    bcs.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
    bcs.mMassPropertiesOverride.mMass = std::max(0.5f, mass);
    bcs.mFriction = 0.55f;
    bcs.mRestitution = 0.58f;
    bcs.mLinearVelocity = toJph(linearVelocity);

    const JPH::BodyID id = bi.CreateAndAddBody(bcs, JPH::EActivation::Activate);
    if (id.IsInvalid()) return kInvalidPhysicsBody;
    m_impl->dynamicBodies.push_back(id);
    return id.GetIndexAndSequenceNumber();
}

void PhysicsWorld::removeBody(PhysicsBodyId bodyId) {
    if (bodyId == kInvalidPhysicsBody) return;
    JPH::BodyID bid(bodyId);
    auto& bi = m_impl->physicsSystem.GetBodyInterface();
    if (bi.IsAdded(bid)) {
        bi.RemoveBody(bid);
        bi.DestroyBody(bid);
    }
    std::erase(m_impl->dynamicBodies, bid);
}

void PhysicsWorld::clearDynamicBodies() {
    auto& bi = m_impl->physicsSystem.GetBodyInterface();
    for (const auto& bid : m_impl->dynamicBodies) {
        if (!bid.IsInvalid() && bi.IsAdded(bid)) {
            bi.RemoveBody(bid);
            bi.DestroyBody(bid);
        }
    }
    m_impl->dynamicBodies.clear();
}

bool PhysicsWorld::getBodyTransform(PhysicsBodyId bodyId, Vec3& outPos, Vec3& outEulerDeg) const {
    if (bodyId == kInvalidPhysicsBody) return false;
    JPH::BodyID bid(bodyId);
    const auto& bi = m_impl->physicsSystem.GetBodyInterface();
    if (!bi.IsAdded(bid)) return false;

    JPH::RVec3 pos;
    JPH::Quat rot;
    bi.GetPositionAndRotation(bid, pos, rot);
    outPos = fromJph(pos);
    outEulerDeg = quatToEulerDeg(rot);
    return true;
}

void PhysicsWorld::setBodyPosition(PhysicsBodyId bodyId, const Vec3& pos) {
    if (bodyId == kInvalidPhysicsBody) return;
    JPH::BodyID bid(bodyId);
    auto& bi = m_impl->physicsSystem.GetBodyInterface();
    if (bi.IsAdded(bid)) {
        bi.SetPosition(bid, toJphR(pos), JPH::EActivation::Activate);
        bi.SetLinearVelocity(bid, JPH::Vec3::sZero());
    }
}

void PhysicsWorld::addImpulse(PhysicsBodyId bodyId, const Vec3& impulse) {
    if (bodyId == kInvalidPhysicsBody) return;
    JPH::BodyID bid(bodyId);
    auto& bi = m_impl->physicsSystem.GetBodyInterface();
    if (bi.IsAdded(bid)) {
        bi.AddImpulse(bid, toJph(impulse));
    }
}

void PhysicsWorld::createCharacter(const Vec3& feetPos, float radius, float totalHeight) {
    const float cylinderHalfHeight = std::max(0.1f, (totalHeight - 2.0f * radius) * 0.5f);
    m_impl->charHalfHeight = cylinderHalfHeight + radius;

    // Shift capsule up so CharacterVirtual position represents exact feet position!
    auto capsule = new JPH::CapsuleShape(cylinderHalfHeight, radius);
    auto standingShape = JPH::RotatedTranslatedShapeSettings(
        JPH::Vec3(0.0f, m_impl->charHalfHeight, 0.0f),
        JPH::Quat::sIdentity(),
        capsule
    ).Create().Get();

    JPH::Ref<JPH::CharacterVirtualSettings> settings = new JPH::CharacterVirtualSettings();
    settings->mMaxSlopeAngle = JPH::DegreesToRadians(52.0f);
    settings->mMaxStrength = 180.0f; // Strong enough to push crates & spheres!
    settings->mShape = standingShape;
    settings->mBackFaceMode = JPH::EBackFaceMode::CollideWithBackFaces;
    settings->mCharacterPadding = 0.02f;
    settings->mPenetrationRecoverySpeed = 1.0f;
    settings->mPredictiveContactDistance = 0.1f;

    m_impl->character = new JPH::CharacterVirtual(
        settings,
        toJphR(feetPos),
        JPH::Quat::sIdentity(),
        0,
        &m_impl->physicsSystem
    );
    m_impl->hasCharacter = true;
}

void PhysicsWorld::setCharacterPosition(const Vec3& feetPos) {
    if (!m_impl->hasCharacter) {
        createCharacter(feetPos);
        return;
    }
    m_impl->character->SetPosition(toJphR(feetPos));
    m_impl->character->SetLinearVelocity(JPH::Vec3::sZero());
}

PhysicsCharacterState PhysicsWorld::updateCharacter(
    float dt,
    const Vec3& desiredHorizVel,
    bool jumpPressed,
    float jumpSpeed,
    float gravity,
    float stepUpHeight
) {
    if (!m_impl->hasCharacter) {
        createCharacter({0.0f, 0.0f, 0.0f});
    }
    dt = std::clamp(dt, 1e-4f, 0.05f);

    auto& ch = *m_impl->character;
    ch.UpdateGroundVelocity();

    const bool onGround = (ch.GetGroundState() == JPH::CharacterVirtual::EGroundState::OnGround);
    JPH::Vec3 curVel = ch.GetLinearVelocity();
    float vy = onGround ? 0.0f : curVel.GetY();
    if (onGround && jumpPressed) {
        vy = jumpSpeed;
    } else {
        vy += gravity * dt;
    }

    ch.SetLinearVelocity(JPH::Vec3(desiredHorizVel.x, vy, desiredHorizVel.z));

    JPH::CharacterVirtual::ExtendedUpdateSettings extSettings{};
    extSettings.mStickToFloorStepDown = JPH::Vec3(0.0f, -0.55f, 0.0f);
    extSettings.mWalkStairsStepUp = JPH::Vec3(0.0f, stepUpHeight, 0.0f);
    extSettings.mWalkStairsMinStepForward = 0.02f;
    extSettings.mWalkStairsStepForwardTest = 0.25f;

    const auto bpFilter = m_impl->physicsSystem.GetDefaultBroadPhaseLayerFilter(Layers::MOVING);
    const NonSensorObjectLayerFilter objFilter;
    const JPH::BodyFilter bodyFilter;
    const JPH::ShapeFilter shapeFilter;

    ch.ExtendedUpdate(
        dt,
        JPH::Vec3(0.0f, gravity, 0.0f),
        extSettings,
        bpFilter,
        objFilter,
        bodyFilter,
        shapeFilter,
        m_impl->tempAllocator
    );

    return PhysicsCharacterState{
        .position = fromJph(ch.GetPosition()),
        .velocity = fromJph(ch.GetLinearVelocity()),
        .grounded = (ch.GetGroundState() == JPH::CharacterVirtual::EGroundState::OnGround),
    };
}

PhysicsCharacterState PhysicsWorld::updateCharacterFree3D(float dt, const Vec3& desiredVel3D) {
    if (!m_impl->hasCharacter) {
        createCharacter({0.0f, 0.0f, 0.0f});
    }
    dt = std::clamp(dt, 1e-4f, 0.05f);

    auto& ch = *m_impl->character;
    ch.SetLinearVelocity(toJph(desiredVel3D));

    JPH::CharacterVirtual::ExtendedUpdateSettings extSettings{};
    extSettings.mStickToFloorStepDown = JPH::Vec3::sZero();
    extSettings.mWalkStairsStepUp = JPH::Vec3::sZero();

    const auto bpFilter = m_impl->physicsSystem.GetDefaultBroadPhaseLayerFilter(Layers::MOVING);
    const NonSensorObjectLayerFilter objFilter;
    const JPH::BodyFilter bodyFilter;
    const JPH::ShapeFilter shapeFilter;

    ch.ExtendedUpdate(
        dt,
        JPH::Vec3::sZero(),
        extSettings,
        bpFilter,
        objFilter,
        bodyFilter,
        shapeFilter,
        m_impl->tempAllocator
    );

    return PhysicsCharacterState{
        .position = fromJph(ch.GetPosition()),
        .velocity = fromJph(ch.GetLinearVelocity()),
        .grounded = (ch.GetGroundState() == JPH::CharacterVirtual::EGroundState::OnGround),
    };
}

void PhysicsWorld::clearTriggerZones() {
    auto& bi = m_impl->physicsSystem.GetBodyInterface();
    for (const auto& tz : m_impl->triggers) {
        if (tz.sensorBodyId != kInvalidPhysicsBody) {
            JPH::BodyID bid(tz.sensorBodyId);
            if (bi.IsAdded(bid)) {
                bi.RemoveBody(bid);
                bi.DestroyBody(bid);
            }
        }
    }
    m_impl->triggers.clear();
}

void PhysicsWorld::addTriggerZone(std::string name, const Vec3& center, const Vec3& halfExtents) {
    auto& bi = m_impl->physicsSystem.GetBodyInterface();
    auto shape = new JPH::BoxShape(toJph(halfExtents));
    JPH::BodyCreationSettings bcs(
        shape,
        toJphR(center),
        JPH::Quat::sIdentity(),
        JPH::EMotionType::Static,
        Layers::SENSOR
    );
    bcs.mIsSensor = true;
    const JPH::BodyID id = bi.CreateAndAddBody(bcs, JPH::EActivation::DontActivate);
    m_impl->triggers.push_back(TriggerZoneDef{
        .name = std::move(name),
        .center = center,
        .halfExtents = halfExtents,
        .sensorBodyId = id.IsInvalid() ? kInvalidPhysicsBody : id.GetIndexAndSequenceNumber(),
    });
}

const std::vector<TriggerZoneDef>& PhysicsWorld::triggerZones() const noexcept {
    return m_impl->triggers;
}

std::optional<std::string> PhysicsWorld::zoneContaining(const Vec3& point) const {
    for (const auto& tz : m_impl->triggers) {
        if (std::abs(point.x - tz.center.x) <= tz.halfExtents.x &&
            std::abs(point.y - tz.center.y) <= tz.halfExtents.y &&
            std::abs(point.z - tz.center.z) <= tz.halfExtents.z) {
            return tz.name;
        }
    }
    return std::nullopt;
}

PhysicsRayHit PhysicsWorld::raycast(const Vec3& origin, const Vec3& directionNormalized, float maxDistance, bool staticOnly) const {
    PhysicsRayHit out{};
    const JPH::RRayCast ray{toJphR(origin), toJph(directionNormalized * maxDistance)};
    JPH::RayCastResult hitResult;

    const JPH::BroadPhaseLayerFilter bpFilter;
    const StaticOnlyObjectLayerFilter staticFilter;
    const NonSensorObjectLayerFilter nonSensorFilter;
    const JPH::ObjectLayerFilter& objFilter = staticOnly
        ? static_cast<const JPH::ObjectLayerFilter&>(staticFilter)
        : static_cast<const JPH::ObjectLayerFilter&>(nonSensorFilter);

    if (m_impl->physicsSystem.GetNarrowPhaseQuery().CastRay(ray, hitResult, bpFilter, objFilter)) {
        out.hit = true;
        out.distance = hitResult.mFraction * maxDistance;
        out.point = origin + directionNormalized * out.distance;
        out.bodyId = hitResult.mBodyID.GetIndexAndSequenceNumber();

        JPH::BodyLockRead lock(m_impl->physicsSystem.GetBodyLockInterface(), hitResult.mBodyID);
        if (lock.Succeeded()) {
            const JPH::Vec3 n = lock.GetBody().GetWorldSpaceSurfaceNormal(hitResult.mSubShapeID2, toJphR(out.point));
            out.normal = fromJph(n);
        }
    }
    return out;
}

void PhysicsWorld::step(float dt) {
    dt = std::clamp(dt, 1e-4f, 0.05f);
    m_impl->physicsSystem.Update(dt, 1, &m_impl->tempAllocator, &m_impl->jobSystem);
}

std::uint32_t PhysicsWorld::dynamicBodyCount() const noexcept {
    return static_cast<std::uint32_t>(m_impl->dynamicBodies.size());
}

std::size_t PhysicsWorld::staticTriangleCount() const noexcept {
    return m_impl->staticTriCount + m_impl->extraStaticTriTotal;
}

} // namespace vge
