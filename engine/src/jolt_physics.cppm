export module vge:jolt;

import std;
import :math;
import :physics;

export namespace vge {

using PhysicsBodyId = std::uint32_t;
inline constexpr PhysicsBodyId kInvalidPhysicsBody = std::numeric_limits<std::uint32_t>::max();

struct PhysicsRayHit {
    bool hit = false;
    float distance = 0.0f;
    Vec3 point{};
    Vec3 normal{0.0f, 1.0f, 0.0f};
    PhysicsBodyId bodyId = kInvalidPhysicsBody;
};

struct PhysicsCharacterState {
    Vec3 position{};
    Vec3 velocity{};
    bool grounded = false;
};

struct TriggerZoneDef {
    std::string name;
    Vec3 center{};
    Vec3 halfExtents{2.0f, 2.0f, 2.0f};
    PhysicsBodyId sensorBodyId = kInvalidPhysicsBody;
};

// Production Jolt Physics v5.3.0 wrapper (PIMPL-isolated for clean C++23 modules):
// - Static triangle MeshShape for WoW worlds (OBJ / WMO / ADT / glTF)
// - Dynamic Rigid Bodies (Boxes / Spheres) that bounce, stack, and interact with player
// - Jolt CharacterVirtual capsule controller with stair stepping & rigid-body pushing
// - Sensor Trigger Volumes for zone discovery / gameplay events
// - High-speed BVH 3D Raycasting for Camera Wall-Collision & 3D Viewport Picking
class PhysicsWorld {
public:
    PhysicsWorld();
    ~PhysicsWorld();

    PhysicsWorld(const PhysicsWorld&) = delete;
    PhysicsWorld& operator=(const PhysicsWorld&) = delete;

    // Static world geometry (replaces previous static MeshShape)
    void rebuildStaticWorld(const CollisionWorld& collisionWorld);
    // Incremental per-chunk static collision meshes for seamless open-world streaming
    PhysicsBodyId addStaticMesh(std::span<const CollisionTriangle> triangles);
    void removeStaticMesh(PhysicsBodyId bodyId);
    void clearExtraStaticMeshes();

    // Dynamic rigid bodies
    PhysicsBodyId spawnDynamicBox(const Vec3& position, const Vec3& halfExtents, float mass = 12.0f, const Vec3& linearVelocity = {});
    PhysicsBodyId spawnDynamicSphere(const Vec3& position, float radius, float mass = 8.0f, const Vec3& linearVelocity = {});
    void removeBody(PhysicsBodyId bodyId);
    void clearDynamicBodies();

    bool getBodyTransform(PhysicsBodyId bodyId, Vec3& outPos, Vec3& outEulerDeg) const;
    void setBodyPosition(PhysicsBodyId bodyId, const Vec3& pos);
    void addImpulse(PhysicsBodyId bodyId, const Vec3& impulse);

    // Jolt CharacterVirtual capsule controller (feet position convention)
    void createCharacter(const Vec3& feetPos, float radius = 0.42f, float totalHeight = 1.75f);
    void setCharacterPosition(const Vec3& feetPos);
    PhysicsCharacterState updateCharacter(float dt, const Vec3& desiredHorizVel, bool jumpPressed, float jumpSpeed = 8.4f, float gravity = -22.0f, float stepUpHeight = 0.70f);
    // Full 3D collision-aware movement (Flying Mount & Underwater Swimming)
    PhysicsCharacterState updateCharacterFree3D(float dt, const Vec3& desiredVel3D);

    // Sensor trigger zones
    void clearTriggerZones();
    void addTriggerZone(std::string name, const Vec3& center, const Vec3& halfExtents);
    const std::vector<TriggerZoneDef>& triggerZones() const noexcept;
    std::optional<std::string> zoneContaining(const Vec3& point) const;

    // 3D BVH Raycast (used for Camera Wall-Collision & 3D Mouse Picking)
    PhysicsRayHit raycast(const Vec3& origin, const Vec3& directionNormalized, float maxDistance, bool staticOnly = false) const;

    // Advance Jolt simulation
    void step(float dt);

    std::uint32_t dynamicBodyCount() const noexcept;
    std::size_t staticTriangleCount() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace vge
