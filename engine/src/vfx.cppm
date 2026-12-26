export module vge:vfx;

import std;
import vulkan;
import :math;

export namespace vge {

struct VfxVertex {
    Vec3 position{};
    Vec4 color{1.0f, 1.0f, 1.0f, 1.0f}; // HDR linear color (values > 1.0 bloom softly under ACES!)
    Vec2 uv{};                          // uv.x < 1.5 -> ribbon trail; uv.x >= 2.0 -> radial spark particle

    static vk::VertexInputBindingDescription bindingDescription() noexcept {
        return {
            .binding = 0,
            .stride = sizeof(VfxVertex),
            .inputRate = vk::VertexInputRate::eVertex,
        };
    }

    static std::vector<vk::VertexInputAttributeDescription> attributeDescriptions() {
        static_assert(sizeof(VfxVertex) == sizeof(Vec3) + sizeof(Vec4) + sizeof(Vec2));
        return {
            {.location = 0, .binding = 0, .format = vk::Format::eR32G32B32Sfloat,    .offset = 0u},
            {.location = 1, .binding = 0, .format = vk::Format::eR32G32B32A32Sfloat, .offset = static_cast<std::uint32_t>(sizeof(Vec3))},
            {.location = 2, .binding = 0, .format = vk::Format::eR32G32Sfloat,       .offset = static_cast<std::uint32_t>(sizeof(Vec3) + sizeof(Vec4))},
        };
    }
};

struct TrailSample {
    Vec3 base{};
    Vec3 tip{};
    Vec4 color{2.0f, 1.4f, 0.5f, 1.0f};
    float age = 0.0f;
    float maxAge = 0.22f;
};

class WeaponRibbonTrail {
public:
    explicit WeaponRibbonTrail(float defaultLifetime = 0.22f) : m_defaultLifetime(defaultLifetime) {}

    void pushSample(const Vec3& base, const Vec3& tip, const Vec4& hdrColor, float lifetime = -1.0f) {
        const float maxAge = (lifetime > 0.0f) ? lifetime : m_defaultLifetime;
        if (!m_samples.empty()) {
            // Skip duplicate micro-samples (e.g. during Hitstop)
            if (length(tip - m_samples.back().tip) < 0.015f) {
                m_samples.back().age = 0.0f;
                return;
            }
        }
        m_samples.push_back(TrailSample{.base = base, .tip = tip, .color = hdrColor, .age = 0.0f, .maxAge = maxAge});
        if (m_samples.size() > 40) {
            m_samples.erase(m_samples.begin());
        }
    }

    void update(float dt) {
        for (auto& s : m_samples) s.age += dt;
        std::erase_if(m_samples, [](const TrailSample& s) { return s.age >= s.maxAge; });
    }

    void clear() noexcept { m_samples.clear(); }
    bool empty() const noexcept { return m_samples.size() < 2; }
    std::size_t sampleCount() const noexcept { return m_samples.size(); }

    void appendTriangles(std::vector<VfxVertex>& outVerts) const {
        if (m_samples.size() < 2) return;
        const std::size_t n = m_samples.size();
        for (std::size_t i = 0; i + 1 < n; ++i) {
            const auto& s0 = m_samples[i];
            const auto& s1 = m_samples[i + 1];

            // Break disconnected swings if two consecutive samples are too far apart
            if (length(s1.base - s0.base) > 1.8f) continue;

            const float f0 = std::clamp(1.0f - (s0.age / std::max(0.01f, s0.maxAge)), 0.0f, 1.0f);
            const float f1 = std::clamp(1.0f - (s1.age / std::max(0.01f, s1.maxAge)), 0.0f, 1.0f);

            const Vec4 c0Tip{s0.color.x, s0.color.y, s0.color.z, s0.color.w * f0 * f0};
            const Vec4 c0Base{s0.color.x * 0.45f, s0.color.y * 0.45f, s0.color.z * 0.45f, s0.color.w * f0 * f0 * 0.18f};
            const Vec4 c1Tip{s1.color.x, s1.color.y, s1.color.z, s1.color.w * f1 * f1};
            const Vec4 c1Base{s1.color.x * 0.45f, s1.color.y * 0.45f, s1.color.z * 0.45f, s1.color.w * f1 * f1 * 0.18f};

            const VfxVertex v00{s0.base, c0Base, {f0, 0.0f}};
            const VfxVertex v01{s0.tip,  c0Tip,  {f0, 1.0f}};
            const VfxVertex v10{s1.base, c1Base, {f1, 0.0f}};
            const VfxVertex v11{s1.tip,  c1Tip,  {f1, 1.0f}};

            outVerts.push_back(v00);
            outVerts.push_back(v10);
            outVerts.push_back(v11);

            outVerts.push_back(v00);
            outVerts.push_back(v11);
            outVerts.push_back(v01);
        }
    }

private:
    float m_defaultLifetime = 0.22f;
    std::vector<TrailSample> m_samples;
};

struct SparkParticle {
    Vec3 position{};
    Vec3 velocity{};
    Vec4 color{3.0f, 1.8f, 0.5f, 1.0f};
    float size = 0.12f;
    float age = 0.0f;
    float maxAge = 0.35f;
    float gravity = -12.0f;
    float drag = 2.5f;
};

class CombatVfxSystem {
public:
    WeaponRibbonTrail playerTrail{0.22f};
    std::vector<WeaponRibbonTrail> enemyTrails;
    std::vector<SparkParticle> particles;

    void clear() {
        playerTrail.clear();
        enemyTrails.clear();
        particles.clear();
    }

    void pushEnemyTrailSample(std::size_t enemyIndex, const Vec3& base, const Vec3& tip, const Vec4& color) {
        if (enemyIndex >= enemyTrails.size()) {
            enemyTrails.resize(enemyIndex + 1, WeaponRibbonTrail(0.20f));
        }
        enemyTrails[enemyIndex].pushSample(base, tip, color);
    }

    void spawnHitSparks(
        const Vec3& pos,
        const Vec3& normal,
        std::uint32_t count,
        const Vec4& hdrColor,
        float baseSpeed = 6.5f,
        float baseSize = 0.14f
    ) {
        const Vec3 n = (length(normal) > 1e-3f) ? normalize(normal) : Vec3{0.0f, 1.0f, 0.0f};
        for (std::uint32_t i = 0; i < count; ++i) {
            if (particles.size() >= kMaxParticles) break;
            const float r1 = nextRand01() * 2.0f - 1.0f;
            const float r2 = nextRand01() * 2.0f - 1.0f;
            const float r3 = nextRand01() * 2.0f - 1.0f;
            Vec3 spread{r1, r2 + 0.45f, r3};
            if (length(spread) < 0.05f) spread = {0.0f, 1.0f, 0.0f};
            const Vec3 dir = normalize(n * 0.65f + normalize(spread) * 0.95f);
            const float spd = baseSpeed * (0.45f + nextRand01() * 0.95f);

            particles.push_back(SparkParticle{
                .position = pos + dir * 0.05f,
                .velocity = dir * spd,
                .color = hdrColor,
                .size = baseSize * (0.6f + nextRand01() * 0.85f),
                .age = 0.0f,
                .maxAge = 0.18f + nextRand01() * 0.28f,
                .gravity = -14.0f,
                .drag = 3.2f,
            });
        }
    }

    void spawnParryBurst(const Vec3& pos) {
        // Golden ring burst + bright white core sparks!
        constexpr int kRingCount = 24;
        for (int i = 0; i < kRingCount; ++i) {
            if (particles.size() >= kMaxParticles) break;
            const float ang = (static_cast<float>(i) / static_cast<float>(kRingCount)) * 6.2831853f;
            const Vec3 dir{std::cos(ang), 0.15f + (nextRand01() - 0.5f) * 0.35f, std::sin(ang)};
            particles.push_back(SparkParticle{
                .position = pos,
                .velocity = normalize(dir) * (7.5f + nextRand01() * 3.5f),
                .color = {5.2f, 4.1f, 1.2f, 1.0f},
                .size = 0.22f,
                .age = 0.0f,
                .maxAge = 0.34f,
                .gravity = -3.0f,
                .drag = 4.5f,
            });
        }
        spawnHitSparks(pos, {0, 1, 0}, 18, {6.0f, 5.4f, 3.2f, 1.0f}, 9.5f, 0.18f);
    }

    void spawnDodgeStreak(const Vec3& pos, const Vec3& dodgeDir) {
        spawnHitSparks(pos, dodgeDir * -1.0f, 12, {0.85f, 2.6f, 4.2f, 0.9f}, 4.5f, 0.15f);
    }

    void spawnWindupGlint(const Vec3& pos) {
        spawnHitSparks(pos, {0, 1, 0}, 14, {5.5f, 0.55f, 0.25f, 1.0f}, 3.6f, 0.19f);
    }

    void spawnGoldenShockwaveRing(const Vec3& pos, float speed = 9.0f, const Vec4& hdrColor = {5.8f, 3.6f, 0.85f, 1.0f}) {
        constexpr int kCount = 36;
        for (int i = 0; i < kCount; ++i) {
            if (particles.size() >= kMaxParticles) break;
            const float ang = (static_cast<float>(i) / static_cast<float>(kCount)) * 6.2831853f;
            const Vec3 dir{std::cos(ang), 0.06f, std::sin(ang)};
            particles.push_back(SparkParticle{
                .position = pos + Vec3{dir.x * 0.25f, 0.12f, dir.z * 0.25f},
                .velocity = dir * (speed * (0.85f + nextRand01() * 0.3f)),
                .color = hdrColor,
                .size = 0.26f,
                .age = 0.0f,
                .maxAge = 0.42f,
                .gravity = -1.2f,
                .drag = 4.2f,
            });
        }
    }

    void spawnImmobilizeRunes(const Vec3& pos) {
        constexpr int kCount = 24;
        for (int i = 0; i < kCount; ++i) {
            if (particles.size() >= kMaxParticles) break;
            const float ang = (static_cast<float>(i) / static_cast<float>(kCount)) * 6.2831853f;
            const float yOff = (nextRand01() - 0.3f) * 1.4f;
            particles.push_back(SparkParticle{
                .position = pos + Vec3{std::cos(ang) * 0.95f, yOff, std::sin(ang) * 0.95f},
                .velocity = Vec3{-std::sin(ang) * 1.4f, 0.85f, std::cos(ang) * 1.4f},
                .color = {6.0f, 4.6f, 0.95f, 1.0f},
                .size = 0.20f,
                .age = 0.0f,
                .maxAge = 0.85f,
                .gravity = 0.0f,
                .drag = 0.8f,
            });
        }
    }

    void spawnCloudStepMist(const Vec3& pos) {
        spawnHitSparks(pos, {0, 1, 0}, 32, {1.2f, 3.8f, 5.2f, 0.92f}, 4.8f, 0.34f);
    }

    void spawnGourdHealAura(const Vec3& pos) {
        for (int i = 0; i < 26; ++i) {
            if (particles.size() >= kMaxParticles) break;
            const float ang = nextRand01() * 6.2831853f;
            const float r = 0.35f + nextRand01() * 0.75f;
            particles.push_back(SparkParticle{
                .position = pos + Vec3{std::cos(ang) * r, -0.4f + nextRand01() * 0.9f, std::sin(ang) * r},
                .velocity = {0.0f, 2.2f + nextRand01() * 1.8f, 0.0f},
                .color = {0.95f, 4.6f, 1.9f, 1.0f},
                .size = 0.17f,
                .age = 0.0f,
                .maxAge = 0.72f,
                .gravity = 0.4f,
                .drag = 1.4f,
            });
        }
    }

    void spawnAmbientEmber(const Vec3& pos) {
        if (particles.size() >= kMaxParticles) return;
        particles.push_back(SparkParticle{
            .position = pos + Vec3{(nextRand01() - 0.5f) * 1.4f, 0.1f, (nextRand01() - 0.5f) * 1.4f},
            .velocity = {(nextRand01() - 0.5f) * 0.5f, 0.85f + nextRand01() * 1.1f, (nextRand01() - 0.5f) * 0.5f},
            .color = {4.2f, 1.65f, 0.35f, 0.92f},
            .size = 0.065f + nextRand01() * 0.055f,
            .age = 0.0f,
            .maxAge = 1.6f + nextRand01() * 1.2f,
            .gravity = 0.15f,
            .drag = 0.35f,
        });
    }

    void update(float dt) {
        dt = std::clamp(dt, 1e-4f, 0.05f);
        playerTrail.update(dt);
        for (auto& et : enemyTrails) et.update(dt);

        for (auto& p : particles) {
            p.age += dt;
            p.velocity.y += p.gravity * dt;
            p.velocity = p.velocity * std::max(0.0f, 1.0f - p.drag * dt);
            p.position += p.velocity * dt;
        }
        std::erase_if(particles, [](const SparkParticle& p) { return p.age >= p.maxAge; });
    }

    void buildVertices(const Vec3& camRight, const Vec3& camUp, std::vector<VfxVertex>& outVerts) const {
        outVerts.clear();
        playerTrail.appendTriangles(outVerts);
        for (const auto& et : enemyTrails) {
            et.appendTriangles(outVerts);
        }

        // Camera-facing stretched spark billboards (UV.x offset by +2.0 so fragment shader applies radial spark falloff)
        for (const auto& p : particles) {
            const float life = std::clamp(1.0f - (p.age / std::max(0.01f, p.maxAge)), 0.0f, 1.0f);
            const float sz = p.size * (0.4f + 0.6f * life);
            const Vec4 col{p.color.x * life, p.color.y * life, p.color.z * life, p.color.w * life};

            const Vec3 rx = camRight * sz;
            const Vec3 uy = camUp * sz;

            const VfxVertex v0{p.position - rx - uy, col, {2.0f, 0.0f}};
            const VfxVertex v1{p.position + rx - uy, col, {3.0f, 0.0f}};
            const VfxVertex v2{p.position + rx + uy, col, {3.0f, 1.0f}};
            const VfxVertex v3{p.position - rx + uy, col, {2.0f, 1.0f}};

            outVerts.push_back(v0);
            outVerts.push_back(v1);
            outVerts.push_back(v2);

            outVerts.push_back(v0);
            outVerts.push_back(v2);
            outVerts.push_back(v3);
        }
    }

    std::size_t activeParticleCount() const noexcept { return particles.size(); }

private:
    static constexpr std::size_t kMaxParticles = 1024;
    std::uint32_t m_rngState = 0x5A17C0DEu;

    float nextRand01() noexcept {
        // Fast deterministic xorshift32
        std::uint32_t x = m_rngState;
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        m_rngState = x;
        return static_cast<float>(x & 0x00FFFFFFu) / static_cast<float>(0x01000000u);
    }
};

} // namespace vge
