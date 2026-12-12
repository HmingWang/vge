module;

#include <entt.hpp>

module vge;

import std;
import :math;
import :skeleton;
import :asset;
import :wow_m2;
import :wow_world;
import :jolt;
import :ecs;

namespace vge {

namespace {
inline entt::entity toEntt(Entity e) noexcept {
    return static_cast<entt::entity>(e.id);
}
inline Entity fromEntt(entt::entity e) noexcept {
    return Entity{static_cast<std::uint32_t>(entt::to_integral(e))};
}
} // namespace

struct Scene::Impl {
    entt::registry registry;
};

Scene::Scene() : m_impl(std::make_unique<Impl>()) {}
Scene::~Scene() = default;
Scene::Scene(Scene&&) noexcept = default;
Scene& Scene::operator=(Scene&&) noexcept = default;

Entity Scene::createEntity(std::string name) {
    const entt::entity handle = m_impl->registry.create();
    m_impl->registry.emplace<TagComponent>(handle, TagComponent{.name = std::move(name)});
    m_impl->registry.emplace<TransformComponent>(handle);
    return fromEntt(handle);
}

void Scene::destroyEntity(Entity e) {
    if (!isValid(e)) return;

    // Also destroy children whose parent == e (e.g., all WoW geosets under a character root)
    std::vector<entt::entity> toDestroy;
    auto view = m_impl->registry.view<TransformComponent>();
    for (const auto [child, tr] : view.each()) {
        if (tr.parent == e) {
            toDestroy.push_back(child);
        }
    }
    for (const entt::entity c : toDestroy) {
        if (m_impl->registry.valid(c)) m_impl->registry.destroy(c);
    }
    if (m_impl->registry.valid(toEntt(e))) {
        m_impl->registry.destroy(toEntt(e));
    }
}

bool Scene::isValid(Entity e) const noexcept {
    return e.valid() && m_impl->registry.valid(toEntt(e));
}

std::size_t Scene::entityCount() const noexcept {
    return m_impl->registry.storage<entt::entity>().free_list();
}

std::vector<Entity> Scene::entities() const {
    std::vector<Entity> out;
    auto view = m_impl->registry.view<TagComponent>();
    out.reserve(view.size());
    for (const entt::entity e : view) {
        out.push_back(fromEntt(e));
    }
    std::ranges::sort(out, [](Entity a, Entity b) { return a.id < b.id; });
    return out;
}

TagComponent& Scene::tag(Entity e) {
    return m_impl->registry.get<TagComponent>(toEntt(e));
}
const TagComponent& Scene::tag(Entity e) const {
    return m_impl->registry.get<TagComponent>(toEntt(e));
}

TransformComponent& Scene::transform(Entity e) {
    return m_impl->registry.get<TransformComponent>(toEntt(e));
}
const TransformComponent& Scene::transform(Entity e) const {
    return m_impl->registry.get<TransformComponent>(toEntt(e));
}

Mat4 Scene::worldMatrix(Entity e) const {
    if (!isValid(e)) return Mat4::identity();
    const auto& tr = transform(e);
    if (tr.parent.valid() && isValid(tr.parent) && tr.parent != e) {
        return worldMatrix(tr.parent) * tr.localMatrix();
    }
    return tr.localMatrix();
}

MeshRendererComponent& Scene::addMeshRenderer(Entity e, const MeshRendererComponent& comp) {
    return m_impl->registry.emplace_or_replace<MeshRendererComponent>(toEntt(e), comp);
}
MeshRendererComponent* Scene::tryGetMeshRenderer(Entity e) {
    return isValid(e) ? m_impl->registry.try_get<MeshRendererComponent>(toEntt(e)) : nullptr;
}
const MeshRendererComponent* Scene::tryGetMeshRenderer(Entity e) const {
    return isValid(e) ? m_impl->registry.try_get<MeshRendererComponent>(toEntt(e)) : nullptr;
}

AnimatorComponent& Scene::addAnimator(Entity e, const AnimatorComponent& comp) {
    return m_impl->registry.emplace_or_replace<AnimatorComponent>(toEntt(e), comp);
}
AnimatorComponent* Scene::tryGetAnimator(Entity e) {
    return isValid(e) ? m_impl->registry.try_get<AnimatorComponent>(toEntt(e)) : nullptr;
}
const AnimatorComponent* Scene::tryGetAnimator(Entity e) const {
    return isValid(e) ? m_impl->registry.try_get<AnimatorComponent>(toEntt(e)) : nullptr;
}

WowGeosetComponent& Scene::addWowGeoset(Entity e, const WowGeosetComponent& comp) {
    return m_impl->registry.emplace_or_replace<WowGeosetComponent>(toEntt(e), comp);
}
WowGeosetComponent* Scene::tryGetWowGeoset(Entity e) {
    return isValid(e) ? m_impl->registry.try_get<WowGeosetComponent>(toEntt(e)) : nullptr;
}
const WowGeosetComponent* Scene::tryGetWowGeoset(Entity e) const {
    return isValid(e) ? m_impl->registry.try_get<WowGeosetComponent>(toEntt(e)) : nullptr;
}

std::vector<Entity> Scene::wowGeosetsOf(Entity characterRoot) const {
    std::vector<Entity> out;
    const auto view = m_impl->registry.view<const WowGeosetComponent>();
    for (const auto [ent, geo] : view.each()) {
        if (geo.characterRoot == characterRoot) {
            out.push_back(fromEntt(ent));
        }
    }
    std::ranges::sort(out, [&](Entity a, Entity b) {
        return m_impl->registry.get<WowGeosetComponent>(toEntt(a)).geosetId
             < m_impl->registry.get<WowGeosetComponent>(toEntt(b)).geosetId;
    });
    return out;
}

LightComponent& Scene::addLight(Entity e, const LightComponent& comp) {
    return m_impl->registry.emplace_or_replace<LightComponent>(toEntt(e), comp);
}
LightComponent* Scene::tryGetLight(Entity e) {
    return isValid(e) ? m_impl->registry.try_get<LightComponent>(toEntt(e)) : nullptr;
}
const LightComponent* Scene::tryGetLight(Entity e) const {
    return isValid(e) ? m_impl->registry.try_get<LightComponent>(toEntt(e)) : nullptr;
}

SpinComponent& Scene::addSpin(Entity e, const SpinComponent& comp) {
    return m_impl->registry.emplace_or_replace<SpinComponent>(toEntt(e), comp);
}
SpinComponent* Scene::tryGetSpin(Entity e) {
    return isValid(e) ? m_impl->registry.try_get<SpinComponent>(toEntt(e)) : nullptr;
}
const SpinComponent* Scene::tryGetSpin(Entity e) const {
    return isValid(e) ? m_impl->registry.try_get<SpinComponent>(toEntt(e)) : nullptr;
}

RigidBodyComponent& Scene::addRigidBody(Entity e, const RigidBodyComponent& comp) {
    return m_impl->registry.emplace_or_replace<RigidBodyComponent>(toEntt(e), comp);
}
RigidBodyComponent* Scene::tryGetRigidBody(Entity e) {
    return isValid(e) ? m_impl->registry.try_get<RigidBodyComponent>(toEntt(e)) : nullptr;
}
const RigidBodyComponent* Scene::tryGetRigidBody(Entity e) const {
    return isValid(e) ? m_impl->registry.try_get<RigidBodyComponent>(toEntt(e)) : nullptr;
}

void Scene::syncRigidBodiesFromPhysics(const PhysicsWorld& physics) {
    auto view = m_impl->registry.view<TransformComponent, RigidBodyComponent>();
    for (auto [ent, tr, rb] : view.each()) {
        if (!rb.isDynamic || rb.bodyId == kInvalidPhysicsBody) continue;
        Vec3 pos, rotDeg;
        if (physics.getBodyTransform(rb.bodyId, pos, rotDeg)) {
            tr.position = pos;
            tr.rotationDeg = rotDeg;
        }
    }
}

void Scene::forEachRenderable(const std::function<void(Entity, const Mat4&, const MeshRendererComponent&)>& fn) const {
    const auto view = m_impl->registry.view<const TransformComponent, const MeshRendererComponent>();
    for (const auto [ent, tr, mr] : view.each()) {
        if (mr.visible && mr.mesh != kInvalidAssetId && mr.material != kInvalidAssetId) {
            const Entity e = fromEntt(ent);
            fn(e, worldMatrix(e), mr);
        }
    }
}

void Scene::forEachAnimator(const std::function<void(Entity, const AnimatorComponent&)>& fn) const {
    const auto view = m_impl->registry.view<const AnimatorComponent>();
    for (const auto [ent, anim] : view.each()) {
        if (!anim.bonePalette.empty()) {
            fn(fromEntt(ent), anim);
        }
    }
}

void Scene::forEachLight(const std::function<void(Entity, const TransformComponent&, const LightComponent&)>& fn) const {
    const auto view = m_impl->registry.view<const TransformComponent, const LightComponent>();
    for (const auto [ent, tr, light] : view.each()) {
        if (light.enabled) {
            fn(fromEntt(ent), tr, light);
        }
    }
}

Entity Scene::spawnGltf(const GltfAsset& asset, Vec3 offset, float uniformScale) {
    if (asset.nodes.size() == 1 && asset.skeleton == kInvalidSkeletonId) {
        const auto& node = asset.nodes.front();
        Entity e = createEntity(node.name);
        auto& tr = transform(e);
        tr.position = offset + node.position * uniformScale;
        tr.rotationDeg = node.rotationDeg;
        tr.scale = node.scale * uniformScale;
        addMeshRenderer(e, MeshRendererComponent{
            .mesh = node.mesh,
            .material = node.material,
            .castShadow = true,
            .visible = true,
        });
        return e;
    }

    Entity root = createEntity(asset.name);
    auto& rootTr = transform(root);
    rootTr.position = offset;
    rootTr.scale = {uniformScale, uniformScale, uniformScale};

    if (asset.skeleton != kInvalidSkeletonId) {
        AnimatorComponent anim{};
        anim.skeleton = asset.skeleton;
        anim.currentClip = asset.defaultClip;
        anim.prevClip = asset.defaultClip;
        addAnimator(root, anim);
    }

    const bool exposeAsGeosets = (asset.skeleton != kInvalidSkeletonId) && (asset.nodes.size() > 1);
    std::uint32_t partIdx = 0;
    for (const auto& node : asset.nodes) {
        Entity child = createEntity(node.name);
        auto& tr = transform(child);
        tr.parent = root;
        // Per glTF 2.0 spec §3.7.3.1, skinned mesh node local TRS is ignored (skeleton drives world pose)
        if (node.skeleton == kInvalidSkeletonId) {
            tr.position = node.position;
            tr.rotationDeg = node.rotationDeg;
            tr.scale = node.scale;
        }
        addMeshRenderer(child, MeshRendererComponent{
            .mesh = node.mesh,
            .material = node.material,
            .skeletonEntity = (node.skeleton != kInvalidSkeletonId) ? root : kNullEntity,
            .castShadow = true,
            .visible = node.defaultVisible,
        });
        if (exposeAsGeosets) {
            // Strip redundant "<modelName>_" prefix for cleaner part labels in WoW Character Studio
            std::string shortLabel = node.name;
            const std::string prefix = asset.name + "_";
            if (shortLabel.starts_with(prefix) && shortLabel.size() > prefix.size()) {
                shortLabel = shortLabel.substr(prefix.size());
            }
            addWowGeoset(child, WowGeosetComponent{
                .characterRoot = root,
                .geosetId = partIdx++,
                .geosetGroup = 0,
                .textureType = 1,
                .groupName = std::move(shortLabel),
            });
        }
    }
    return root;
}

Entity Scene::spawnWowCharacter(const WowCharacterAsset& asset, Vec3 offset, float uniformScale) {
    Entity root = createEntity(std::format("[WoW] {}", asset.name));
    auto& rootTr = transform(root);
    rootTr.position = offset;
    rootTr.scale = {uniformScale, uniformScale, uniformScale};

    if (asset.skeleton != kInvalidSkeletonId) {
        AnimatorComponent anim{};
        anim.skeleton = asset.skeleton;
        anim.currentClip = asset.defaultClip;
        anim.prevClip = asset.defaultClip;
        addAnimator(root, anim);
    }

    for (const auto& sub : asset.submeshes) {
        Entity child = createEntity(sub.name);
        auto& tr = transform(child);
        tr.parent = root;
        addMeshRenderer(child, MeshRendererComponent{
            .mesh = sub.mesh,
            .material = sub.material,
            .skeletonEntity = (asset.skeleton != kInvalidSkeletonId) ? root : kNullEntity,
            .castShadow = true,
            .visible = sub.defaultVisible,
        });
        addWowGeoset(child, WowGeosetComponent{
            .characterRoot = root,
            .geosetId = sub.geosetId,
            .geosetGroup = sub.geosetGroup,
            .textureType = sub.textureType,
            .groupName = std::string(wowGeosetGroupName(sub.geosetId)),
        });
    }
    return root;
}

Entity Scene::spawnWorld(const WorldSceneAsset& world) {
    Entity root = createEntity(std::format("[World] {}", world.name));
    for (const auto& chunk : world.chunks) {
        Entity child = createEntity(chunk.name);
        transform(child).parent = root;
        addMeshRenderer(child, MeshRendererComponent{
            .mesh = chunk.mesh,
            .material = chunk.material,
            .castShadow = chunk.castShadow,
            .visible = true,
        });
    }
    for (const auto& l : world.lights) {
        Entity le = createEntity(l.name);
        auto& tr = transform(le);
        tr.parent = root;
        tr.position = l.position;
        addLight(le, LightComponent{
            .type = LightType::Point,
            .color = l.color,
            .intensity = l.intensity,
            .range = l.range,
            .enabled = true,
        });
    }
    return root;
}

void Scene::update(float dt, const AssetManager* assets) {
    {
        auto view = m_impl->registry.view<TransformComponent, SpinComponent>();
        for (auto [ent, tr, spin] : view.each()) {
            if (!spin.enabled) continue;
            tr.rotationDeg.x = std::fmod(tr.rotationDeg.x + spin.axis.x * spin.speedDegPerSec * dt, 360.0f);
            tr.rotationDeg.y = std::fmod(tr.rotationDeg.y + spin.axis.y * spin.speedDegPerSec * dt, 360.0f);
            tr.rotationDeg.z = std::fmod(tr.rotationDeg.z + spin.axis.z * spin.speedDegPerSec * dt, 360.0f);
        }
    }

    if (!assets) return;

    auto animView = m_impl->registry.view<AnimatorComponent>();
    for (auto [ent, anim] : animView.each()) {
        if (anim.skeleton == kInvalidSkeletonId || anim.skeleton >= assets->skeletonCount()) continue;
        const Skeleton& skel = assets->skeleton(anim.skeleton);
        if (skel.boneCount() == 0) continue;

        if (skel.clipCount() > 0) {
            if (anim.currentClip >= skel.clipCount()) anim.currentClip = 0;
            const float curDur = std::max(0.01f, skel.clips[anim.currentClip].durationSec);

            if (anim.playing) {
                anim.currentTime += dt * anim.playbackSpeed;
                if (anim.looping) {
                    anim.currentTime = std::fmod(anim.currentTime, curDur);
                    if (anim.currentTime < 0.0f) anim.currentTime += curDur;
                } else {
                    anim.currentTime = std::clamp(anim.currentTime, 0.0f, curDur);
                }

                if (anim.blendTimer < anim.blendDuration && anim.prevClip < skel.clipCount()) {
                    const float prevDur = std::max(0.01f, skel.clips[anim.prevClip].durationSec);
                    anim.prevTime = std::fmod(anim.prevTime + dt * anim.playbackSpeed, prevDur);
                    anim.blendTimer = std::min(anim.blendDuration, anim.blendTimer + dt);
                }
            }
        }

        const float blendWeight = (anim.blendDuration > 1e-4f)
            ? std::clamp(anim.blendTimer / anim.blendDuration, 0.0f, 1.0f)
            : 1.0f;

        skel.evaluatePalette(
            anim.currentClip,
            anim.currentTime,
            anim.prevClip,
            anim.prevTime,
            blendWeight,
            anim.bonePalette
        );
    }
}

} // namespace vge
