export module vge:ecs;

import std;
import :math;
import :skeleton;
import :asset;
import :wow_m2;
import :wow_world;
import :jolt;

export namespace vge {

struct Entity {
    std::uint32_t id = std::numeric_limits<std::uint32_t>::max();
    bool valid() const noexcept { return id != std::numeric_limits<std::uint32_t>::max(); }
    bool operator==(const Entity&) const = default;
};

inline constexpr Entity kNullEntity{};

struct TagComponent {
    std::string name = "Entity";
};

struct TransformComponent {
    Vec3 position{0.0f, 0.0f, 0.0f};
    Vec3 rotationDeg{0.0f, 0.0f, 0.0f};
    Vec3 scale{1.0f, 1.0f, 1.0f};
    Entity parent = kNullEntity;

    Mat4 localMatrix() const noexcept {
        return Mat4::translate(position)
             * Mat4::rotateEulerXYZ(rotationDeg)
             * Mat4::scale(scale);
    }

    Mat4 worldMatrix() const noexcept { return localMatrix(); }
};

struct MeshRendererComponent {
    MeshId mesh = kInvalidAssetId;
    MaterialId material = kInvalidAssetId;
    Entity skeletonEntity = kNullEntity; // Entity owning AnimatorComponent (for skinned meshes)
    bool castShadow = true;
    bool visible = true;
    bool isWater = false;
};

struct AnimatorComponent {
    SkeletonId skeleton = kInvalidSkeletonId;
    std::uint32_t currentClip = 0;
    std::uint32_t prevClip = 0;
    float currentTime = 0.0f;
    float prevTime = 0.0f;
    float blendTimer = 1.0f;
    float blendDuration = 0.2f;
    float playbackSpeed = 1.0f;
    bool playing = true;
    bool looping = true;
    std::vector<Mat4> bonePalette;        // Skinning palette (globals * IBM for glTF)
    std::vector<Mat4> globalBoneMatrices; // Pure model-space bone transforms (for Bone Socket weapon attachment!)

    // Procedural secondary motion (spring cape, swaying phoenix plumes, torso banking)
    Vec3 proceduralVelocity{};
    float proceduralTurnRate = 0.0f; // deg/s yaw rate
    float proceduralTime = 0.0f;
    float capePitchSpring = 0.0f;
    float capeRollSpring = 0.0f;
    float torsoLeanSpring = 0.0f;

    void playClip(std::uint32_t clipIndex, float crossFadeSec = 0.2f) noexcept {
        if (clipIndex == currentClip) return;
        prevClip = currentClip;
        prevTime = currentTime;
        currentClip = clipIndex;
        currentTime = 0.0f;
        blendDuration = std::max(0.0f, crossFadeSec);
        blendTimer = (blendDuration > 1e-4f) ? 0.0f : 1.0f;
    }

    void playClip(std::uint32_t clipIndex, float crossFadeSec, bool loop, bool forceRestart = false) noexcept {
        looping = loop;
        if (clipIndex == currentClip && !forceRestart) return;
        prevClip = currentClip;
        prevTime = currentTime;
        currentClip = clipIndex;
        currentTime = 0.0f;
        blendDuration = std::max(0.0f, crossFadeSec);
        blendTimer = (blendDuration > 1e-4f) ? 0.0f : 1.0f;
    }

    bool playClipByName(const Skeleton& skel, std::string_view name, float crossFadeSec = 0.12f, bool loop = true, bool forceRestart = false) noexcept {
        if (const auto idx = skel.findClipByName(name)) {
            playClip(*idx, crossFadeSec, loop, forceRestart);
            return true;
        }
        return false;
    }
};

struct WowGeosetComponent {
    Entity characterRoot = kNullEntity;
    std::uint32_t geosetId = 0;
    std::uint32_t geosetGroup = 0;
    std::uint32_t textureType = 0;
    std::string groupName;
};

enum class LightType : std::uint32_t {
    Directional = 0,
    Point = 1,
};

struct LightComponent {
    LightType type = LightType::Point;
    Vec3 color{1.0f, 1.0f, 1.0f};
    float intensity = 3.0f;
    float range = 10.0f;
    bool enabled = true;
};

struct SpinComponent {
    Vec3 axis{0.0f, 1.0f, 0.0f};
    float speedDegPerSec = 35.0f;
    bool enabled = true;
};

struct RigidBodyComponent {
    PhysicsBodyId bodyId = kInvalidPhysicsBody;
    std::string propKind = "crate"; // "crate" or "sphere" for scene serialization
    bool isDynamic = true;
};

struct BoneAttachmentComponent {
    Entity targetCharacter = kNullEntity;
    std::uint32_t boneIndex = 0;
    Vec3 localPosition{0.0f, 0.0f, 0.0f};
    Vec3 localRotationDeg{0.0f, 0.0f, 0.0f};
    Vec3 localScale{1.0f, 1.0f, 1.0f};
    bool enabled = true;
};

// Backed by EnTT (entt::registry) via PIMPL to keep C++23 module builds clean and fast.
class Scene {
public:
    Scene();
    ~Scene();

    Scene(const Scene&) = delete;
    Scene& operator=(const Scene&) = delete;
    Scene(Scene&&) noexcept;
    Scene& operator=(Scene&&) noexcept;

    Entity createEntity(std::string name = "Entity");
    void destroyEntity(Entity e);
    bool isValid(Entity e) const noexcept;
    std::size_t entityCount() const noexcept;
    std::vector<Entity> entities() const;

    // Component management (stored in EnTT sparse sets)
    TagComponent& tag(Entity e);
    const TagComponent& tag(Entity e) const;

    TransformComponent& transform(Entity e);
    const TransformComponent& transform(Entity e) const;
    Mat4 worldMatrix(Entity e) const;

    MeshRendererComponent& addMeshRenderer(Entity e, const MeshRendererComponent& comp);
    MeshRendererComponent* tryGetMeshRenderer(Entity e);
    const MeshRendererComponent* tryGetMeshRenderer(Entity e) const;

    AnimatorComponent& addAnimator(Entity e, const AnimatorComponent& comp);
    AnimatorComponent* tryGetAnimator(Entity e);
    const AnimatorComponent* tryGetAnimator(Entity e) const;

    WowGeosetComponent& addWowGeoset(Entity e, const WowGeosetComponent& comp);
    WowGeosetComponent* tryGetWowGeoset(Entity e);
    const WowGeosetComponent* tryGetWowGeoset(Entity e) const;
    std::vector<Entity> wowGeosetsOf(Entity characterRoot) const;

    LightComponent& addLight(Entity e, const LightComponent& comp);
    LightComponent* tryGetLight(Entity e);
    const LightComponent* tryGetLight(Entity e) const;

    SpinComponent& addSpin(Entity e, const SpinComponent& comp);
    SpinComponent* tryGetSpin(Entity e);
    const SpinComponent* tryGetSpin(Entity e) const;

    RigidBodyComponent& addRigidBody(Entity e, const RigidBodyComponent& comp);
    RigidBodyComponent* tryGetRigidBody(Entity e);
    const RigidBodyComponent* tryGetRigidBody(Entity e) const;
    void syncRigidBodiesFromPhysics(const PhysicsWorld& physics);

    BoneAttachmentComponent& addBoneAttachment(Entity e, const BoneAttachmentComponent& comp);
    BoneAttachmentComponent* tryGetBoneAttachment(Entity e);
    const BoneAttachmentComponent* tryGetBoneAttachment(Entity e) const;
    Mat4 boneWorldMatrix(Entity character, std::uint32_t boneIndex) const;

    // Fast EnTT view iteration helpers
    void forEachRenderable(const std::function<void(Entity, const Mat4&, const MeshRendererComponent&)>& fn) const;
    void forEachAnimator(const std::function<void(Entity, const AnimatorComponent&)>& fn) const;
    void forEachLight(const std::function<void(Entity, const TransformComponent&, const LightComponent&)>& fn) const;

    // Spawns all nodes from a loaded glTF 2.0 asset (creates shared Animator root if skinned)
    Entity spawnGltf(const GltfAsset& asset, Vec3 offset = {0.0f, 0.0f, 0.0f}, float uniformScale = 1.0f);

    // Spawns a World of Warcraft M2 character (root entity with Animator + child entities per Geoset)
    Entity spawnWowCharacter(const WowCharacterAsset& asset, Vec3 offset = {0.0f, 0.0f, 0.0f}, float uniformScale = 1.0f);

    // Spawns a loaded World/Terrain/WMO/OBJ scene (all chunks + lights parented under one root for easy swapping)
    Entity spawnWorld(const WorldSceneAsset& world);

    // Advances ECS systems (SpinComponent + skeletal animations + cross-fade blending)
    void update(float dt, const AssetManager* assets = nullptr);

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace vge
