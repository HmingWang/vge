export module vge:physics;

import std;
import :math;
import :skeleton;

export namespace vge {

struct CollisionTriangle {
    Vec3 a{};
    Vec3 b{};
    Vec3 c{};
    Vec3 normal{0.0f, 1.0f, 0.0f};
    float minX = 0.0f, maxX = 0.0f;
    float minY = 0.0f, maxY = 0.0f;
    float minZ = 0.0f, maxZ = 0.0f;
};

struct RaycastHit {
    bool hit = false;
    float y = 0.0f;
    Vec3 normal{0.0f, 1.0f, 0.0f};
};

// Fast 2D XZ spatial-hash collision acceleration structure for large WoW worlds (WMO / ADT / OBJ / glTF)
class CollisionWorld {
public:
    explicit CollisionWorld(float cellSize = 4.0f) : m_cellSize(cellSize) {}

    void clear() {
        m_triangles.clear();
        m_largeTriangles.clear();
        m_grid.clear();
        m_bounds = AABB{};
        m_safeSpawn = {0.0f, 0.0f, 0.0f};
        m_hasSafeSpawn = false;
    }

    std::size_t triangleCount() const noexcept { return m_triangles.size(); }
    const std::vector<CollisionTriangle>& triangles() const noexcept { return m_triangles; }
    const AABB& bounds() const noexcept { return m_bounds; }

    void addTriangle(const Vec3& a, const Vec3& b, const Vec3& c) {
        const Vec3 e1 = b - a;
        const Vec3 e2 = c - a;
        const Vec3 cr = cross(e1, e2);
        const float len = length(cr);
        if (len <= 1e-6f) return;

        Vec3 n = cr * (1.0f / len);
        // Ensure upward-facing floor normals are consistently +Y for double-sided ground/bridge meshes
        if (std::abs(n.y) > 0.45f && n.y < 0.0f) {
            n = -n;
        }

        CollisionTriangle tri{
            .a = a, .b = b, .c = c,
            .normal = n,
            .minX = std::min({a.x, b.x, c.x}),
            .maxX = std::max({a.x, b.x, c.x}),
            .minY = std::min({a.y, b.y, c.y}),
            .maxY = std::max({a.y, b.y, c.y}),
            .minZ = std::min({a.z, b.z, c.z}),
            .maxZ = std::max({a.z, b.z, c.z}),
        };

        m_bounds.expand(a);
        m_bounds.expand(b);
        m_bounds.expand(c);

        const std::uint32_t triIdx = static_cast<std::uint32_t>(m_triangles.size());
        m_triangles.push_back(tri);

        const int cx0 = cellCoord(tri.minX);
        const int cx1 = cellCoord(tri.maxX);
        const int cz0 = cellCoord(tri.minZ);
        const int cz1 = cellCoord(tri.maxZ);

        // Guard against single gigantic triangles flooding the hash grid
        if ((cx1 - cx0) <= 64 && (cz1 - cz0) <= 64) {
            for (int cz = cz0; cz <= cz1; ++cz) {
                for (int cx = cx0; cx <= cx1; ++cx) {
                    m_grid[packCell(cx, cz)].push_back(triIdx);
                }
            }
        } else {
            m_largeTriangles.push_back(triIdx);
        }
    }

    void addMeshTriangles(std::span<const Vec3> positions, std::span<const std::uint32_t> indices, const Mat4& transform = Mat4::identity()) {
        auto xform = [&](const Vec3& p) noexcept -> Vec3 {
            return {
                transform.at(0, 0) * p.x + transform.at(1, 0) * p.y + transform.at(2, 0) * p.z + transform.at(3, 0),
                transform.at(0, 1) * p.x + transform.at(1, 1) * p.y + transform.at(2, 1) * p.z + transform.at(3, 1),
                transform.at(0, 2) * p.x + transform.at(1, 2) * p.y + transform.at(2, 2) * p.z + transform.at(3, 2),
            };
        };
        for (std::size_t i = 0; i + 2 < indices.size(); i += 3) {
            const auto i0 = indices[i + 0];
            const auto i1 = indices[i + 1];
            const auto i2 = indices[i + 2];
            if (i0 < positions.size() && i1 < positions.size() && i2 < positions.size()) {
                addTriangle(xform(positions[i0]), xform(positions[i1]), xform(positions[i2]));
            }
        }
    }

    // Finds a guaranteed walkable spawn point near `preferredXZ` (spiral search + walkable triangle fallback)
    Vec3 findSafeSpawnPoint(Vec2 preferredXZ = {0.0f, 0.0f}) {
        if (m_triangles.empty()) {
            m_safeSpawn = {preferredXZ.x, 0.0f, preferredXZ.y};
            m_hasSafeSpawn = true;
            return m_safeSpawn;
        }

        const float spanX = std::max(1.0f, m_bounds.max.x - m_bounds.min.x);
        const float spanY = std::max(1.0f, m_bounds.max.y - m_bounds.min.y);
        const float spanZ = std::max(1.0f, m_bounds.max.z - m_bounds.min.z);
        const float maxRadius = std::max(spanX, spanZ) * 0.55f;
        const float probeTop = m_bounds.max.y + 50.0f;
        const float maxDrop = spanY + 120.0f;

        // 1. Try preferredXZ directly first
        if (const auto h = sampleGroundHeight(preferredXZ.x, preferredXZ.y, probeTop, maxDrop, 0.60f); h.hit) {
            m_safeSpawn = {preferredXZ.x, h.y, preferredXZ.y};
            m_hasSafeSpawn = true;
            return m_safeSpawn;
        }

        // 2. Concentric spiral search outward from preferredXZ
        for (float r = 2.0f; r <= maxRadius; r = (r < 20.0f ? r + 3.0f : r * 1.35f)) {
            constexpr int kAngles = 16;
            for (int a = 0; a < kAngles; ++a) {
                const float ang = (2.0f * kPi * static_cast<float>(a)) / static_cast<float>(kAngles);
                const float sx = preferredXZ.x + std::cos(ang) * r;
                const float sz = preferredXZ.y + std::sin(ang) * r;
                if (const auto h = sampleGroundHeight(sx, sz, probeTop, maxDrop, 0.60f); h.hit) {
                    m_safeSpawn = {sx, h.y, sz};
                    m_hasSafeSpawn = true;
                    return m_safeSpawn;
                }
            }
        }

        // 3. Guaranteed fallback: pick the walkable floor triangle closest to preferredXZ
        float bestDistSq = std::numeric_limits<float>::max();
        Vec3 bestPos{preferredXZ.x, m_bounds.max.y, preferredXZ.y};
        bool foundAny = false;
        for (const auto& tri : m_triangles) {
            if (tri.normal.y < 0.55f) continue;
            const Vec3 c = (tri.a + tri.b + tri.c) * (1.0f / 3.0f);
            const float dx = c.x - preferredXZ.x;
            const float dz = c.z - preferredXZ.y;
            const float d2 = dx * dx + dz * dz;
            if (d2 < bestDistSq) {
                bestDistSq = d2;
                bestPos = {c.x, c.y + 0.05f, c.z};
                foundAny = true;
            }
        }
        if (!foundAny) {
            const auto& tri = m_triangles.front();
            bestPos = (tri.a + tri.b + tri.c) * (1.0f / 3.0f);
        }
        m_safeSpawn = bestPos;
        m_hasSafeSpawn = true;
        return m_safeSpawn;
    }

    Vec3 safeSpawnPoint() const noexcept {
        return m_hasSafeSpawn ? m_safeSpawn : Vec3{0.0f, 0.0f, 0.0f};
    }

    // Finds the highest walkable floor triangle at (x, z) below `probeTopY`
    RaycastHit sampleGroundHeight(float x, float z, float probeTopY, float maxDropDist = 200.0f, float minNormalY = 0.48f) const {
        RaycastHit best{};
        best.y = probeTopY - maxDropDist;

        auto testTri = [&](const CollisionTriangle& tri) {
            if (tri.normal.y < minNormalY) return;
            if (x < tri.minX - 1e-4f || x > tri.maxX + 1e-4f || z < tri.minZ - 1e-4f || z > tri.maxZ + 1e-4f) return;
            if (tri.minY > probeTopY + 1e-3f || tri.maxY < best.y) return;

            // 2D barycentric test in XZ plane
            const float x0 = tri.a.x, z0 = tri.a.z;
            const float x1 = tri.b.x, z1 = tri.b.z;
            const float x2 = tri.c.x, z2 = tri.c.z;

            const float denom = (z1 - z2) * (x0 - x2) + (x2 - x1) * (z0 - z2);
            if (std::abs(denom) < 1e-7f) return;
            const float inv = 1.0f / denom;
            const float u = ((z1 - z2) * (x - x2) + (x2 - x1) * (z - z2)) * inv;
            const float v = ((z2 - z0) * (x - x2) + (x0 - x2) * (z - z2)) * inv;
            const float w = 1.0f - u - v;
            if (u < -1e-4f || v < -1e-4f || w < -1e-4f) return;

            const float hitY = u * tri.a.y + v * tri.b.y + w * tri.c.y;
            if (hitY <= probeTopY + 1e-3f && hitY > best.y) {
                best.hit = true;
                best.y = hitY;
                best.normal = tri.normal;
            }
        };

        const auto key = packCell(cellCoord(x), cellCoord(z));
        if (auto it = m_grid.find(key); it != m_grid.end()) {
            for (const std::uint32_t idx : it->second) {
                testTri(m_triangles[idx]);
            }
        }
        for (const std::uint32_t idx : m_largeTriangles) {
            testTri(m_triangles[idx]);
        }
        return best;
    }

    // Horizontal cylinder-vs-wall pushout so the player smoothly slides along walls & pillars
    Vec3 resolveHorizontalWalls(Vec3 feetPos, float radius = 0.42f, float stepHeight = 0.65f, float bodyHeight = 1.75f) const {
        const float yMin = feetPos.y + stepHeight;
        const float yMax = feetPos.y + bodyHeight;

        const int cx0 = cellCoord(feetPos.x - radius);
        const int cx1 = cellCoord(feetPos.x + radius);
        const int cz0 = cellCoord(feetPos.z - radius);
        const int cz1 = cellCoord(feetPos.z + radius);

        auto testWall = [&](const CollisionTriangle& tri) {
            // Only collide horizontally with steep/vertical wall surfaces
            if (std::abs(tri.normal.y) >= 0.55f) return;
            if (tri.maxY < yMin || tri.minY > yMax) return;
            if (feetPos.x + radius < tri.minX || feetPos.x - radius > tri.maxX) return;
            if (feetPos.z + radius < tri.minZ || feetPos.z - radius > tri.maxZ) return;

            // Closest point on triangle to character torso center
            const Vec3 center{feetPos.x, (yMin + yMax) * 0.5f, feetPos.z};
            const Vec3 closest = closestPointOnTriangle(center, tri.a, tri.b, tri.c);
            const float dx = feetPos.x - closest.x;
            const float dz = feetPos.z - closest.z;
            const float distSq = dx * dx + dz * dz;
            if (distSq < radius * radius && distSq > 1e-8f) {
                const float dist = std::sqrt(distSq);
                const float push = radius - dist;
                feetPos.x += (dx / dist) * push;
                feetPos.z += (dz / dist) * push;
            }
        };

        for (int iter = 0; iter < 2; ++iter) {
            for (int cz = cz0; cz <= cz1; ++cz) {
                for (int cx = cx0; cx <= cx1; ++cx) {
                    if (auto it = m_grid.find(packCell(cx, cz)); it != m_grid.end()) {
                        for (const std::uint32_t idx : it->second) {
                            testWall(m_triangles[idx]);
                        }
                    }
                }
            }
        }
        return feetPos;
    }

private:
    int cellCoord(float v) const noexcept {
        return static_cast<int>(std::floor(v / m_cellSize));
    }

    static std::int64_t packCell(int cx, int cz) noexcept {
        return (static_cast<std::int64_t>(cx) << 32) ^ static_cast<std::uint32_t>(cz);
    }

    static Vec3 closestPointOnTriangle(const Vec3& p, const Vec3& a, const Vec3& b, const Vec3& c) noexcept {
        const Vec3 ab = b - a;
        const Vec3 ac = c - a;
        const Vec3 ap = p - a;
        const float d1 = dot(ab, ap);
        const float d2 = dot(ac, ap);
        if (d1 <= 0.0f && d2 <= 0.0f) return a;

        const Vec3 bp = p - b;
        const float d3 = dot(ab, bp);
        const float d4 = dot(ac, bp);
        if (d3 >= 0.0f && d4 <= d3) return b;

        const float vc = d1 * d4 - d3 * d2;
        if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) {
            const float v = d1 / std::max(1e-6f, d1 - d3);
            return a + ab * v;
        }

        const Vec3 cp = p - c;
        const float d5 = dot(ab, cp);
        const float d6 = dot(ac, cp);
        if (d6 >= 0.0f && d5 <= d6) return c;

        const float vb = d5 * d2 - d1 * d6;
        if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) {
            const float w = d2 / std::max(1e-6f, d2 - d6);
            return a + ac * w;
        }

        const float va = d3 * d6 - d5 * d4;
        if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f) {
            const float w = (d4 - d3) / std::max(1e-6f, (d4 - d3) + (d5 - d6));
            return b + (c - b) * w;
        }

        const float denom = 1.0f / std::max(1e-6f, va + vb + vc);
        const float v = vb * denom;
        const float w = vc * denom;
        return a + ab * v + ac * w;
    }

    float m_cellSize = 4.0f;
    std::vector<CollisionTriangle> m_triangles;
    std::vector<std::uint32_t> m_largeTriangles;
    std::unordered_map<std::int64_t, std::vector<std::uint32_t>> m_grid;
    AABB m_bounds{};
    Vec3 m_safeSpawn{0.0f, 0.0f, 0.0f};
    bool m_hasSafeSpawn = false;
};

// WoW-style Third-Person Character Locomotion & Animation State
enum class CharacterLocomotionState {
    Idle,
    Walk,
    Run,
    Jump,
    Attack,
};

struct CharacterControllerInput {
    bool forward = false;
    bool backward = false;
    bool turnLeft = false;
    bool turnRight = false;
    bool strafeLeft = false;
    bool strafeRight = false;
    bool jumpPressed = false;
    bool attackPressed = false;
    bool walkMode = false;
    bool rightMouseHeld = false;
    float cameraYawDeg = 0.0f;
};

struct CharacterController {
    Vec3 position{0.0f, 0.0f, 0.0f};
    float yawDeg = 0.0f;           // Character facing yaw (0 = +Z)
    float verticalVelocity = 0.0f;
    bool grounded = true;

    float runSpeed = 7.0f;         // WoW standard run speed is 7 yds/sec (~6.4-7 m/s)!
    float walkSpeed = 2.6f;
    float backwardSpeed = 4.2f;
    float turnSpeedDeg = 165.0f;
    float jumpSpeed = 8.4f;
    float gravity = -22.0f;
    float stepHeight = 0.70f;
    float colliderRadius = 0.42f;
    float modelYawOffsetDeg = 0.0f; // Adjustable if an imported model faces +X instead of +Z

    float attackTimer = 0.0f;
    CharacterLocomotionState state = CharacterLocomotionState::Idle;

    void teleportToGround(const CollisionWorld& world, float x, float z, float searchFromY = 500.0f) {
        const float maxDrop = std::max(600.0f, (world.bounds().max.y - world.bounds().min.y) + 200.0f);
        const auto hit = world.sampleGroundHeight(x, z, searchFromY, maxDrop);
        if (hit.hit) {
            position = {x, hit.y, z};
        } else {
            position = world.safeSpawnPoint();
        }
        verticalVelocity = 0.0f;
        grounded = true;
    }

    void update(float dt, const CharacterControllerInput& in, const CollisionWorld& world) {
        dt = std::min(dt, 0.05f);

        // In WoW: holding Right Mouse turns character toward camera yaw, and A/D become strafe!
        bool doStrafeLeft = in.strafeLeft;
        bool doStrafeRight = in.strafeRight;
        if (in.rightMouseHeld) {
            yawDeg = in.cameraYawDeg;
            doStrafeLeft = doStrafeLeft || in.turnLeft;
            doStrafeRight = doStrafeRight || in.turnRight;
        } else {
            if (in.turnLeft)  yawDeg += turnSpeedDeg * dt;
            if (in.turnRight) yawDeg -= turnSpeedDeg * dt;
        }

        const float yawRad = radians(yawDeg);
        const Vec3 fwd{std::sin(yawRad), 0.0f, std::cos(yawRad)};
        const Vec3 right{-std::cos(yawRad), 0.0f, std::sin(yawRad)};

        Vec3 moveDir{0.0f, 0.0f, 0.0f};
        if (in.forward)      moveDir += fwd;
        if (in.backward)     moveDir -= fwd;
        if (doStrafeLeft)    moveDir -= right;
        if (doStrafeRight)   moveDir += right;

        const float moveLen = length(moveDir);
        const bool isMoving = moveLen > 0.01f;
        float speed = in.walkMode ? walkSpeed : runSpeed;
        if (in.backward && !in.forward) speed = std::min(speed, backwardSpeed);

        if (isMoving) {
            moveDir = moveDir * (1.0f / moveLen);
            position.x += moveDir.x * speed * dt;
            position.z += moveDir.z * speed * dt;
            position = world.resolveHorizontalWalls(position, colliderRadius, stepHeight);
        }

        // Jump & Gravity
        if (in.jumpPressed && grounded) {
            verticalVelocity = jumpSpeed;
            grounded = false;
        }

        verticalVelocity += gravity * dt;
        const float nextY = position.y + verticalVelocity * dt;

        // Ground & stair snapping
        const float probeTop = position.y + (grounded ? stepHeight : 0.35f);
        const auto groundHit = world.sampleGroundHeight(position.x, position.z, probeTop, 250.0f);

        if (groundHit.hit && verticalVelocity <= 0.0f && nextY <= groundHit.y + 0.04f) {
            position.y = groundHit.y;
            verticalVelocity = 0.0f;
            grounded = true;
        } else if (groundHit.hit && grounded && (position.y - groundHit.y) <= stepHeight && verticalVelocity <= 0.0f) {
            // Smoothly walk down stairs/slopes without bouncing
            position.y = groundHit.y;
            verticalVelocity = 0.0f;
            grounded = true;
        } else {
            position.y = nextY;
            grounded = false;
            // Safety floor catch if walking off the edge of a tile
            if (position.y < world.bounds().min.y - 25.0f) {
                position = world.safeSpawnPoint();
                verticalVelocity = 0.0f;
                grounded = true;
            }
        }

        // Attack timer
        if (in.attackPressed && attackTimer <= 0.0f) {
            attackTimer = 0.85f;
        }
        if (attackTimer > 0.0f) {
            attackTimer = std::max(0.0f, attackTimer - dt);
        }

        // Derive animation locomotion state
        if (!grounded) {
            state = CharacterLocomotionState::Jump;
        } else if (attackTimer > 0.0f) {
            state = CharacterLocomotionState::Attack;
        } else if (isMoving) {
            state = (in.walkMode || (in.backward && !in.forward))
                ? CharacterLocomotionState::Walk
                : CharacterLocomotionState::Run;
        } else {
            state = CharacterLocomotionState::Idle;
        }
    }

    // Finds best matching clip index in any WoW M2 or wow.export glTF skeleton for the current state
    static std::optional<std::uint32_t> findClipForState(const Skeleton& skel, CharacterLocomotionState st) {
        auto findByNames = [&](std::initializer_list<std::string_view> prefixes) -> std::optional<std::uint32_t> {
            for (const auto prefix : prefixes) {
                for (std::uint32_t i = 0; i < static_cast<std::uint32_t>(skel.clips.size()); ++i) {
                    const auto& n = skel.clips[i].name;
                    if (n.starts_with(prefix)) return i;
                }
            }
            return std::nullopt;
        };

        switch (st) {
            case CharacterLocomotionState::Idle:
                return findByNames({"Stand (ID 0", "Stand [0]", "Stand ", "Stand"});
            case CharacterLocomotionState::Walk:
                return findByNames({"Walk (ID 4", "Walk [4]", "Walk ", "Walk", "Run (ID 5", "Run [5]", "Run"});
            case CharacterLocomotionState::Run:
                return findByNames({"Run (ID 5", "Run [5]", "Run ", "Run", "Sprint", "Walk (ID 4", "Walk [4]", "Walk"});
            case CharacterLocomotionState::Jump:
                return findByNames({"Jump (ID 38", "JumpStart", "Jump [37]", "Jump [38]", "Fall", "Jump"});
            case CharacterLocomotionState::Attack:
                return findByNames({"Attack1H", "Attack2H", "AttackUnarmed", "Attack"});
        }
        return std::nullopt;
    }
};

} // namespace vge
