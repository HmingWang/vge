export module vge:combat;

import std;
import :math;
import :physics;

export namespace vge {

enum class CombatState : std::uint8_t {
    Idle = 0,
    Move,
    AttackLight1,
    AttackLight2,
    AttackLight3,
    AttackHeavy,
    Dodge,
    Block,
    ParrySuccess,
    HitStun,
    Staggered,
    Dead,
};

enum class BufferedAction : std::uint8_t {
    None = 0,
    LightAttack,
    HeavyAttack,
    Dodge,
};

enum class EnemyAiState : std::uint8_t {
    Idle = 0,
    Chase,
    Strafe,
    Windup,
    Attack,
    Recover,
    HitStun,
    Staggered,
    Dead,
};

enum class CombatEventKind : std::uint8_t {
    PlayerSwingLight = 0,
    PlayerSwingHeavy,
    PlayerDodge,
    HitLight,
    HitHeavy,
    HitCrit,
    Parry,
    Block,
    PlayerHit,
    EnemyWindup,
    EnemyDefeated,
};

struct CombatEvent {
    CombatEventKind kind = CombatEventKind::HitLight;
    Vec3 position{};
    Vec3 direction{0.0f, 0.0f, 1.0f};
    float damage = 0.0f;
    std::uint32_t targetId = 0;
};

struct AttackMoveDef {
    const char* name = "Light1";
    float startupSec     = 0.12f;
    float activeEndSec   = 0.28f;
    float cancelStartSec = 0.30f;
    float totalSec       = 0.48f;
    float damage         = 22.0f;
    float poiseDamage    = 28.0f;
    float staminaCost    = 14.0f;
    float hitstopSec     = 0.055f;
    float shakeTrauma    = 0.32f;
    float fovKickDeg     = 1.8f;
    float knockbackSpeed = 4.5f;
    float lungeSpeed     = 5.2f;
    float hitRange       = 2.65f;
    float hitRadius      = 0.65f;
    float arcHalfDeg     = 68.0f;
    // Weapon arc in local actor space (degrees around +Y from forward)
    float swingStartDeg  = -78.0f;
    float swingEndDeg    =  78.0f;
    float swingHeight    =  1.15f;
    float bladeLength    =  1.65f;
    Vec4  trailColor     = {2.1f, 1.55f, 0.65f, 0.95f};
    bool  isHeavy        = false;
};

inline constexpr AttackMoveDef kMoveLight1{
    .name = "Slash I",
    .startupSec = 0.11f, .activeEndSec = 0.26f, .cancelStartSec = 0.27f, .totalSec = 0.44f,
    .damage = 20.0f, .poiseDamage = 26.0f, .staminaCost = 12.0f,
    .hitstopSec = 0.050f, .shakeTrauma = 0.28f, .fovKickDeg = 1.6f,
    .knockbackSpeed = 4.2f, .lungeSpeed = 4.8f,
    .hitRange = 2.6f, .hitRadius = 0.62f, .arcHalfDeg = 70.0f,
    .swingStartDeg = -85.0f, .swingEndDeg = 75.0f, .swingHeight = 1.18f, .bladeLength = 1.65f,
    .trailColor = {2.2f, 1.65f, 0.72f, 0.95f}, .isHeavy = false,
};

inline constexpr AttackMoveDef kMoveLight2{
    .name = "Reverse Cleave II",
    .startupSec = 0.10f, .activeEndSec = 0.25f, .cancelStartSec = 0.26f, .totalSec = 0.44f,
    .damage = 26.0f, .poiseDamage = 32.0f, .staminaCost = 14.0f,
    .hitstopSec = 0.060f, .shakeTrauma = 0.36f, .fovKickDeg = 2.2f,
    .knockbackSpeed = 5.2f, .lungeSpeed = 5.8f,
    .hitRange = 2.75f, .hitRadius = 0.66f, .arcHalfDeg = 78.0f,
    .swingStartDeg = 88.0f, .swingEndDeg = -82.0f, .swingHeight = 1.12f, .bladeLength = 1.75f,
    .trailColor = {2.8f, 1.25f, 0.42f, 0.98f}, .isHeavy = false,
};

inline constexpr AttackMoveDef kMoveLight3{
    .name = "Crimson Finisher III",
    .startupSec = 0.15f, .activeEndSec = 0.34f, .cancelStartSec = 0.38f, .totalSec = 0.58f,
    .damage = 44.0f, .poiseDamage = 56.0f, .staminaCost = 20.0f,
    .hitstopSec = 0.095f, .shakeTrauma = 0.62f, .fovKickDeg = 4.2f,
    .knockbackSpeed = 9.5f, .lungeSpeed = 7.4f,
    .hitRange = 3.05f, .hitRadius = 0.75f, .arcHalfDeg = 95.0f,
    .swingStartDeg = -115.0f, .swingEndDeg = 115.0f, .swingHeight = 1.22f, .bladeLength = 1.95f,
    .trailColor = {4.2f, 0.95f, 0.28f, 1.0f}, .isHeavy = true,
};

inline constexpr AttackMoveDef kMoveHeavy{
    .name = "Azure Guard-Breaker",
    .startupSec = 0.22f, .activeEndSec = 0.42f, .cancelStartSec = 0.46f, .totalSec = 0.68f,
    .damage = 54.0f, .poiseDamage = 85.0f, .staminaCost = 26.0f,
    .hitstopSec = 0.110f, .shakeTrauma = 0.72f, .fovKickDeg = 5.0f,
    .knockbackSpeed = 11.2f, .lungeSpeed = 7.8f,
    .hitRange = 3.15f, .hitRadius = 0.80f, .arcHalfDeg = 85.0f,
    .swingStartDeg = -95.0f, .swingEndDeg = 95.0f, .swingHeight = 1.28f, .bladeLength = 2.05f,
    .trailColor = {1.15f, 2.25f, 4.6f, 1.0f}, .isHeavy = true,
};

inline const AttackMoveDef* moveDefForState(CombatState s) noexcept {
    switch (s) {
        case CombatState::AttackLight1: return &kMoveLight1;
        case CombatState::AttackLight2: return &kMoveLight2;
        case CombatState::AttackLight3: return &kMoveLight3;
        case CombatState::AttackHeavy:  return &kMoveHeavy;
        default:                        return nullptr;
    }
}

inline const char* combatStateName(CombatState s) noexcept {
    switch (s) {
        case CombatState::Idle:         return "Idle";
        case CombatState::Move:         return "Move";
        case CombatState::AttackLight1: return "Light 1";
        case CombatState::AttackLight2: return "Light 2";
        case CombatState::AttackLight3: return "Finisher 3";
        case CombatState::AttackHeavy:  return "Heavy Break";
        case CombatState::Dodge:        return "Dodge (I-Frame)";
        case CombatState::Block:        return "Guard / Parry";
        case CombatState::ParrySuccess: return "PERFECT PARRY!";
        case CombatState::HitStun:      return "HitStun";
        case CombatState::Staggered:    return "Staggered";
        case CombatState::Dead:         return "Defeated";
    }
    return "Idle";
}

struct FloatingDamageNumber {
    Vec3 worldPos{};
    Vec3 velocity{0.0f, 1.8f, 0.0f};
    std::string text;
    Vec4 color{1.0f, 0.92f, 0.35f, 1.0f};
    float age = 0.0f;
    float lifetime = 0.95f;
    bool isCrit = false;
};

struct CameraJuice {
    float trauma = 0.0f;
    float time = 0.0f;
    float fovKickDeg = 0.0f;
    float shakeScale = 1.0f;
    float hitstopScale = 1.0f;

    void addTrauma(float amount) noexcept {
        trauma = std::clamp(trauma + amount, 0.0f, 1.0f);
    }

    void addFovKick(float deg) noexcept {
        fovKickDeg = std::clamp(fovKickDeg + deg, -6.0f, 10.0f);
    }

    void update(float dt) noexcept {
        time += dt;
        trauma = std::max(0.0f, trauma - dt * 1.95f);
        fovKickDeg += (0.0f - fovKickDeg) * std::min(1.0f, dt * 11.0f);
    }

    Vec3 sampleShakeOffset() const noexcept {
        const float mag = trauma * trauma * 0.36f * shakeScale;
        if (mag < 1e-4f) return {};
        return {
            std::sin(time * 61.3f) * mag,
            std::cos(time * 73.7f) * mag * 0.85f,
            std::sin(time * 47.9f + 1.3f) * mag * 0.55f,
        };
    }
};

struct BladeSegment {
    bool active = false;
    Vec3 base{};
    Vec3 tip{};
    Vec4 color{2.0f, 1.5f, 0.6f, 1.0f};
};

struct PlayerCombatInput {
    bool lightAttackPressed = false;
    bool heavyAttackPressed = false;
    bool dodgePressed = false;
    bool blockHeld = false;
    Vec3 moveDir{}; // normalized world horizontal direction (or zero)
};

struct PlayerCombatState {
    CombatState state = CombatState::Idle;
    float stateTimer = 0.0f;

    // Stats
    float hp = 100.0f;
    float maxHp = 100.0f;
    float stamina = 100.0f;
    float maxStamina = 100.0f;
    float poise = 100.0f;
    float maxPoise = 100.0f;
    bool godMode = false;

    // Input Buffer (prevents dropped inputs during animations!)
    BufferedAction bufferedAction = BufferedAction::None;
    float bufferTimer = 0.0f;

    // Action Windows
    float invincibleTimer = 0.0f;  // I-Frames during dodge
    float parryWindowTimer = 0.0f; // Perfect Parry window on block start
    float hitstopTimer = 0.0f;
    float hitFlashTimer = 0.0f;
    float staminaRegenDelay = 0.0f;
    bool prevBlockHeld = false;

    // Combo Tracking
    std::uint32_t comboCount = 0;
    float comboResetTimer = 0.0f;
    float comboBannerPulse = 0.0f;

    // Active Movement Impulse from Lunge / Dodge / Knockback
    Vec3 combatVelocity{};
    Vec3 dodgeDir{0.0f, 0.0f, 1.0f};
    std::vector<std::uint32_t> hitIdsThisSwing;
    BladeSegment currentBlade{};

    bool isAttacking() const noexcept { return moveDefForState(state) != nullptr; }
    bool isBusy() const noexcept {
        return isAttacking() || state == CombatState::Dodge || state == CombatState::HitStun
            || state == CombatState::Staggered || state == CombatState::ParrySuccess || state == CombatState::Dead;
    }
    bool isInvincible() const noexcept { return invincibleTimer > 0.0f || state == CombatState::ParrySuccess; }
    bool isPerfectParryActive() const noexcept { return state == CombatState::Block && parryWindowTimer > 0.0f; }

    void resetFull() noexcept {
        state = CombatState::Idle;
        stateTimer = 0.0f;
        hp = maxHp;
        stamina = maxStamina;
        poise = maxPoise;
        bufferedAction = BufferedAction::None;
        bufferTimer = 0.0f;
        invincibleTimer = 0.0f;
        parryWindowTimer = 0.0f;
        hitstopTimer = 0.0f;
        hitFlashTimer = 0.0f;
        comboCount = 0;
        comboResetTimer = 0.0f;
        combatVelocity = {};
        hitIdsThisSwing.clear();
        currentBlade.active = false;
    }
};

struct EnemyActor {
    std::uint32_t id = 0;
    std::string name = "Enemy";
    std::uint32_t entityId = std::numeric_limits<std::uint32_t>::max(); // Links back to ECS entity

    Vec3 position{};
    Vec3 homePosition{};
    float yawDeg = 0.0f;
    float radius = 0.55f;
    float height = 1.85f;

    float hp = 120.0f;
    float maxHp = 120.0f;
    float poise = 80.0f;
    float maxPoise = 80.0f;

    EnemyAiState aiState = EnemyAiState::Idle;
    float stateTimer = 0.0f;
    float hitstopTimer = 0.0f;
    float hitFlashTimer = 0.0f;
    float attackCooldown = 0.0f;
    float strafeSign = 1.0f;
    float windupDuration = 0.62f;
    float attackDamage = 18.0f;
    bool hasAttackToken = false;
    bool hitPlayerThisSwing = false;
    bool trainingDummy = false;

    Vec3 knockbackVelocity{};
    BladeSegment currentBlade{};

    bool isAlive() const noexcept { return aiState != EnemyAiState::Dead && hp > 0.0f; }
    bool isTelegraphing() const noexcept { return aiState == EnemyAiState::Windup; }
};

inline BladeSegment computeBladeArc(
    const Vec3& actorPos,
    float actorYawDeg,
    float phase01,
    float startDeg,
    float endDeg,
    float height,
    float bladeLength,
    const Vec4& color
) noexcept {
    const float t = std::clamp(phase01, 0.0f, 1.0f);
    // Ease-out quintic whip curve for snappy sword feel
    const float eased = 1.0f - std::pow(1.0f - t, 3.0f);
    const float localDeg = startDeg + (endDeg - startDeg) * eased;
    const float worldYaw = radians(actorYawDeg + localDeg);
    const Vec3 dir{std::sin(worldYaw), 0.0f, std::cos(worldYaw)};
    const float verticalTilt = std::sin(t * 3.14159265f) * 0.28f;
    const Vec3 hilt = actorPos + Vec3{0.0f, height, 0.0f} + dir * 0.45f;
    const Vec3 tip  = hilt + Vec3{dir.x * bladeLength, verticalTilt - 0.12f, dir.z * bladeLength};
    return BladeSegment{.active = true, .base = hilt, .tip = tip, .color = color};
}

class CombatSystem {
public:
    PlayerCombatState player;
    CameraJuice cameraJuice;
    std::vector<EnemyActor> enemies;
    std::vector<FloatingDamageNumber> damageNumbers;
    std::vector<CombatEvent> frameEvents;

    std::uint32_t lockedEnemyId = 0; // 0 = no lock-on
    bool enemiesPassiveDummy = false;
    std::uint32_t maxAttackTokens = 1;

    std::uint32_t addEnemy(
        std::string name,
        std::uint32_t ecsEntityId,
        const Vec3& pos,
        float maxHp = 120.0f,
        float maxPoise = 80.0f,
        float damage = 18.0f
    ) {
        const std::uint32_t id = ++m_nextEnemyId;
        EnemyActor e;
        e.id = id;
        e.name = std::move(name);
        e.entityId = ecsEntityId;
        e.position = pos;
        e.homePosition = pos;
        e.hp = maxHp;
        e.maxHp = maxHp;
        e.poise = maxPoise;
        e.maxPoise = maxPoise;
        e.attackDamage = damage;
        e.strafeSign = (id % 2 == 0) ? 1.0f : -1.0f;
        e.attackCooldown = 0.6f + 0.35f * static_cast<float>(id % 3);
        enemies.push_back(std::move(e));
        return id;
    }

    void clearEnemies() {
        enemies.clear();
        lockedEnemyId = 0;
    }

    EnemyActor* findEnemy(std::uint32_t id) noexcept {
        for (auto& e : enemies) {
            if (e.id == id) return &e;
        }
        return nullptr;
    }

    const EnemyActor* findEnemy(std::uint32_t id) const noexcept {
        for (const auto& e : enemies) {
            if (e.id == id) return &e;
        }
        return nullptr;
    }

    const EnemyActor* lockedEnemy() const noexcept {
        if (lockedEnemyId == 0) return nullptr;
        const auto* e = findEnemy(lockedEnemyId);
        return (e && e->isAlive()) ? e : nullptr;
    }

    // Cycles or toggles lock-on to nearest living enemy within maxDist
    bool toggleOrCycleLockOn(const Vec3& playerPos, float maxDist = 22.0f) noexcept {
        std::vector<std::pair<float, std::uint32_t>> candidates;
        for (const auto& e : enemies) {
            if (!e.isAlive()) continue;
            const float d = length(e.position - playerPos);
            if (d <= maxDist) candidates.emplace_back(d, e.id);
        }
        if (candidates.empty()) {
            lockedEnemyId = 0;
            return false;
        }
        std::sort(candidates.begin(), candidates.end(), [](const auto& a, const auto& b) {
            return a.first < b.first;
        });

        if (lockedEnemyId == 0) {
            lockedEnemyId = candidates.front().second;
            return true;
        }
        // If already locked on, unlock if only 1 enemy, else cycle to next -> then unlock
        for (std::size_t i = 0; i < candidates.size(); ++i) {
            if (candidates[i].second == lockedEnemyId) {
                if (i + 1 < candidates.size()) {
                    lockedEnemyId = candidates[i + 1].second;
                    return true;
                }
                lockedEnemyId = 0;
                return false;
            }
        }
        lockedEnemyId = candidates.front().second;
        return true;
    }

    void spawnDamageText(const Vec3& worldPos, std::string text, const Vec4& color, bool isCrit = false) {
        damageNumbers.push_back(FloatingDamageNumber{
            .worldPos = worldPos,
            .velocity = {0.0f, isCrit ? 2.5f : 1.7f, 0.0f},
            .text = std::move(text),
            .color = color,
            .age = 0.0f,
            .lifetime = isCrit ? 1.2f : 0.9f,
            .isCrit = isCrit,
        });
    }

    // Main per-frame combat update (returns desired horizontal override velocity for player)
    void update(
        float dt,
        Vec3& playerPos,
        float& playerYawDeg,
        const PlayerCombatInput& input,
        const CollisionWorld* collision = nullptr
    ) {
        dt = std::clamp(dt, 1e-4f, 0.05f);
        frameEvents.clear();
        cameraJuice.update(dt);

        // Update floating damage numbers
        for (auto& dn : damageNumbers) {
            dn.age += dt;
            dn.worldPos += dn.velocity * dt;
            dn.velocity.y *= std::max(0.0f, 1.0f - dt * 2.2f);
        }
        std::erase_if(damageNumbers, [](const FloatingDamageNumber& d) { return d.age >= d.lifetime; });

        // Drop lock-on if target died or moved too far
        if (lockedEnemyId != 0) {
            const auto* le = lockedEnemy();
            if (!le || length(le->position - playerPos) > 28.0f) {
                lockedEnemyId = 0;
            }
        }

        // 1. Update Player Combat FSM (with Hitstop freeze!)
        updatePlayerFsm(dt, playerPos, playerYawDeg, input);

        // 2. Check Player Weapon Swept Hitbox vs Living Enemies
        evaluatePlayerHits(playerPos, playerYawDeg);

        // 3. Update Enemy AI, Attack Tokens, Telegraphing, & Enemy Hits vs Player
        updateEnemies(dt, playerPos, playerYawDeg, collision);
    }

private:
    std::uint32_t m_nextEnemyId = 0;

    void startMove(CombatState nextState, const Vec3& playerPos, float& playerYawDeg, const Vec3& moveDir) {
        const auto* def = moveDefForState(nextState);
        if (!def) return;
        if (player.stamina < 4.0f) return;

        player.state = nextState;
        player.stateTimer = 0.0f;
        player.stamina = std::max(0.0f, player.stamina - def->staminaCost);
        player.staminaRegenDelay = 0.55f;
        player.hitIdsThisSwing.clear();
        player.bufferedAction = BufferedAction::None;
        player.bufferTimer = 0.0f;

        // Soft aim-assist toward locked enemy or closest nearby enemy within 4.5m!
        const EnemyActor* aimTarget = lockedEnemy();
        if (!aimTarget) {
            float bestD = 4.6f;
            for (const auto& e : enemies) {
                if (!e.isAlive()) continue;
                const float d = length(e.position - playerPos);
                if (d < bestD) { bestD = d; aimTarget = &e; }
            }
        }
        if (aimTarget) {
            const Vec3 toE = aimTarget->position - playerPos;
            if (toE.x * toE.x + toE.z * toE.z > 1e-4f) {
                playerYawDeg = degrees(std::atan2(toE.x, toE.z));
            }
        } else if (length(moveDir) > 0.1f) {
            playerYawDeg = degrees(std::atan2(moveDir.x, moveDir.z));
        }

        frameEvents.push_back(CombatEvent{
            .kind = def->isHeavy ? CombatEventKind::PlayerSwingHeavy : CombatEventKind::PlayerSwingLight,
            .position = playerPos + Vec3{0.0f, 1.2f, 0.0f},
        });
    }

    void startDodge(const Vec3& playerPos, float& playerYawDeg, const Vec3& moveDir) {
        if (player.stamina < 12.0f) return;
        player.state = CombatState::Dodge;
        player.stateTimer = 0.0f;
        player.stamina = std::max(0.0f, player.stamina - 22.0f);
        player.staminaRegenDelay = 0.45f;
        player.invincibleTimer = 0.30f; // Crisp 300ms I-Frames!
        player.bufferedAction = BufferedAction::None;
        player.bufferTimer = 0.0f;
        player.currentBlade.active = false;

        if (length(moveDir) > 0.1f) {
            player.dodgeDir = normalize(Vec3{moveDir.x, 0.0f, moveDir.z});
            playerYawDeg = degrees(std::atan2(player.dodgeDir.x, player.dodgeDir.z));
        } else {
            const float yr = radians(playerYawDeg);
            player.dodgeDir = {std::sin(yr), 0.0f, std::cos(yr)};
        }

        frameEvents.push_back(CombatEvent{
            .kind = CombatEventKind::PlayerDodge,
            .position = playerPos + Vec3{0.0f, 0.6f, 0.0f},
            .direction = player.dodgeDir,
        });
    }

    void updatePlayerFsm(float dt, const Vec3& playerPos, float& playerYawDeg, const PlayerCombatInput& input) {
        // Decay timers that run even during hitstop
        player.hitFlashTimer = std::max(0.0f, player.hitFlashTimer - dt);
        player.comboBannerPulse = std::max(0.0f, player.comboBannerPulse - dt * 3.5f);
        if (player.comboResetTimer > 0.0f) {
            player.comboResetTimer -= dt;
            if (player.comboResetTimer <= 0.0f) player.comboCount = 0;
        }

        // Record Input Buffer even during hitstop! (feels super responsive)
        if (input.dodgePressed) {
            player.bufferedAction = BufferedAction::Dodge;
            player.bufferTimer = 0.22f;
        } else if (input.heavyAttackPressed) {
            player.bufferedAction = BufferedAction::HeavyAttack;
            player.bufferTimer = 0.22f;
        } else if (input.lightAttackPressed) {
            player.bufferedAction = BufferedAction::LightAttack;
            player.bufferTimer = 0.22f;
        } else if (player.bufferTimer > 0.0f) {
            player.bufferTimer -= dt;
            if (player.bufferTimer <= 0.0f) player.bufferedAction = BufferedAction::None;
        }

        // Hitstop freezes actor combat animation & motion for tactile impact!
        if (player.hitstopTimer > 0.0f) {
            player.hitstopTimer = std::max(0.0f, player.hitstopTimer - dt);
            player.combatVelocity = {};
            return;
        }

        player.invincibleTimer = std::max(0.0f, player.invincibleTimer - dt);
        player.parryWindowTimer = std::max(0.0f, player.parryWindowTimer - dt);
        player.staminaRegenDelay = std::max(0.0f, player.staminaRegenDelay - dt);

        // Stamina & Poise regen when idle/moving
        if (player.staminaRegenDelay <= 0.0f && !player.isAttacking() && player.state != CombatState::Dodge) {
            const float rate = (player.state == CombatState::Block) ? 8.0f : 32.0f;
            player.stamina = std::min(player.maxStamina, player.stamina + rate * dt);
        }
        if (player.state != CombatState::HitStun && player.state != CombatState::Staggered) {
            player.poise = std::min(player.maxPoise, player.poise + 22.0f * dt);
        }

        player.stateTimer += dt;
        player.combatVelocity = {};
        player.currentBlade.active = false;

        if (player.state == CombatState::Dead) {
            // Auto-revive after 2.5s in sandbox so player never gets stuck!
            if (player.stateTimer >= 2.5f) {
                player.resetFull();
            }
            player.prevBlockHeld = input.blockHeld;
            return;
        }

        // Handle active Attack states (Startup -> Active -> Cancel/Combo -> Recovery)
        if (const auto* def = moveDefForState(player.state)) {
            // Forward lunge during startup + early active phase
            if (player.stateTimer < def->activeEndSec) {
                const float yr = radians(playerYawDeg);
                const float factor = 1.0f - (player.stateTimer / std::max(0.01f, def->activeEndSec));
                player.combatVelocity = Vec3{std::sin(yr), 0.0f, std::cos(yr)} * (def->lungeSpeed * factor);
            }

            // Compute active sweeping blade segment for trail + hit detection!
            if (player.stateTimer >= def->startupSec && player.stateTimer <= def->activeEndSec) {
                const float phase = (player.stateTimer - def->startupSec) / std::max(0.01f, def->activeEndSec - def->startupSec);
                player.currentBlade = computeBladeArc(
                    playerPos, playerYawDeg, phase,
                    def->swingStartDeg, def->swingEndDeg,
                    def->swingHeight, def->bladeLength, def->trailColor
                );
            }

            // Cancel window: Dodge cancels earliest, Light chains 1 -> 2 -> 3, Heavy branches!
            if (player.stateTimer >= def->cancelStartSec && player.bufferedAction != BufferedAction::None) {
                if (player.bufferedAction == BufferedAction::Dodge) {
                    startDodge(playerPos, playerYawDeg, input.moveDir);
                    player.prevBlockHeld = input.blockHeld;
                    return;
                }
                if (player.bufferedAction == BufferedAction::HeavyAttack) {
                    startMove(CombatState::AttackHeavy, playerPos, playerYawDeg, input.moveDir);
                    player.prevBlockHeld = input.blockHeld;
                    return;
                }
                if (player.bufferedAction == BufferedAction::LightAttack) {
                    CombatState next = CombatState::AttackLight1;
                    if (player.state == CombatState::AttackLight1) next = CombatState::AttackLight2;
                    else if (player.state == CombatState::AttackLight2) next = CombatState::AttackLight3;
                    startMove(next, playerPos, playerYawDeg, input.moveDir);
                    player.prevBlockHeld = input.blockHeld;
                    return;
                }
            }

            if (player.stateTimer >= def->totalSec) {
                player.state = CombatState::Idle;
                player.stateTimer = 0.0f;
            }
            player.prevBlockHeld = input.blockHeld;
            return;
        }

        // Dodge Roll State
        if (player.state == CombatState::Dodge) {
            constexpr float kDodgeDuration = 0.42f;
            const float t = std::clamp(player.stateTimer / kDodgeDuration, 0.0f, 1.0f);
            const float speed = 13.5f * (1.0f - t * 0.72f);
            player.combatVelocity = player.dodgeDir * speed;
            if (player.stateTimer >= 0.34f && player.bufferedAction == BufferedAction::LightAttack) {
                startMove(CombatState::AttackLight1, playerPos, playerYawDeg, input.moveDir);
            } else if (player.stateTimer >= kDodgeDuration) {
                player.state = CombatState::Idle;
                player.stateTimer = 0.0f;
            }
            player.prevBlockHeld = input.blockHeld;
            return;
        }

        // Parry Success / HitStun / Staggered recovery
        if (player.state == CombatState::ParrySuccess) {
            if (player.stateTimer >= 0.22f) {
                player.state = CombatState::Idle;
                player.stateTimer = 0.0f;
            }
            player.prevBlockHeld = input.blockHeld;
            return;
        }
        if (player.state == CombatState::HitStun || player.state == CombatState::Staggered) {
            const float dur = (player.state == CombatState::Staggered) ? 0.65f : 0.28f;
            if (player.stateTimer >= dur) {
                player.state = CombatState::Idle;
                player.stateTimer = 0.0f;
            }
            player.prevBlockHeld = input.blockHeld;
            return;
        }

        // Neutral states (Idle / Move / Block): dispatch buffered or fresh actions!
        if (player.bufferedAction == BufferedAction::Dodge) {
            startDodge(playerPos, playerYawDeg, input.moveDir);
        } else if (player.bufferedAction == BufferedAction::HeavyAttack) {
            startMove(CombatState::AttackHeavy, playerPos, playerYawDeg, input.moveDir);
        } else if (player.bufferedAction == BufferedAction::LightAttack) {
            startMove(CombatState::AttackLight1, playerPos, playerYawDeg, input.moveDir);
        } else if (input.blockHeld) {
            if (player.state != CombatState::Block) {
                player.state = CombatState::Block;
                player.stateTimer = 0.0f;
                // Fresh tap opens 240ms Perfect Parry window!
                if (!player.prevBlockHeld) {
                    player.parryWindowTimer = 0.24f;
                }
            }
        } else {
            player.state = (length(input.moveDir) > 0.05f) ? CombatState::Move : CombatState::Idle;
        }

        player.prevBlockHeld = input.blockHeld;
    }

    void evaluatePlayerHits(const Vec3& playerPos, float playerYawDeg) {
        if (!player.currentBlade.active) return;
        const auto* def = moveDefForState(player.state);
        if (!def) return;

        const float yawR = radians(playerYawDeg);
        const Vec3 fwd{std::sin(yawR), 0.0f, std::cos(yawR)};
        const float minDot = std::cos(radians(def->arcHalfDeg));

        for (auto& e : enemies) {
            if (!e.isAlive()) continue;
            if (std::find(player.hitIdsThisSwing.begin(), player.hitIdsThisSwing.end(), e.id) != player.hitIdsThisSwing.end()) {
                continue;
            }

            // Combined swept blade-segment distance + melee arc check (zero tunneling!)
            const Vec3 toEnemy = e.position - playerPos;
            const Vec3 horiz{toEnemy.x, 0.0f, toEnemy.z};
            const float dist = length(horiz);
            const float verticalDiff = std::abs(toEnemy.y);
            if (verticalDiff > 2.2f) continue;

            // Check distance from enemy center to active weapon blade segment
            const Vec3 enemyCenter = e.position + Vec3{0.0f, 1.05f, 0.0f};
            const Vec3 ab = player.currentBlade.tip - player.currentBlade.base;
            const float abLenSq = std::max(1e-5f, dot(ab, ab));
            const float projT = std::clamp(dot(enemyCenter - player.currentBlade.base, ab) / abLenSq, 0.0f, 1.0f);
            const Vec3 closest = player.currentBlade.base + ab * projT;
            const float bladeDist = length(enemyCenter - closest);

            const bool inArc = (dist <= def->hitRange + e.radius) &&
                               (dist < 0.75f || dot(horiz * (1.0f / std::max(1e-4f, dist)), fwd) >= minDot);
            const bool bladeTouch = bladeDist <= (def->hitRadius + e.radius);

            if (!inArc && !bladeTouch) continue;

            // HIT CONFIRMED!
            player.hitIdsThisSwing.push_back(e.id);
            ++player.comboCount;
            player.comboResetTimer = 3.2f;
            player.comboBannerPulse = 1.0f;

            const bool isStaggerCrit = (e.aiState == EnemyAiState::Staggered);
            const float comboMult = 1.0f + std::min(0.6f, static_cast<float>(player.comboCount - 1) * 0.08f);
            const float finalDmg = def->damage * comboMult * (isStaggerCrit ? 1.75f : 1.0f);

            e.hp = std::max(0.0f, e.hp - finalDmg);
            e.poise = std::max(0.0f, e.poise - def->poiseDamage);
            e.hitFlashTimer = 0.22f;

            // Hitstop (freeze BOTH attacker & defender for meaty impact!)
            const float stopSec = def->hitstopSec * cameraJuice.hitstopScale * (isStaggerCrit ? 1.35f : 1.0f);
            player.hitstopTimer = std::max(player.hitstopTimer, stopSec);
            e.hitstopTimer = std::max(e.hitstopTimer, stopSec);

            // Camera Shake + FOV Kick
            cameraJuice.addTrauma(def->shakeTrauma * (isStaggerCrit ? 1.35f : 1.0f));
            cameraJuice.addFovKick(def->fovKickDeg);

            // Physical Knockback direction
            const Vec3 kbDir = (dist > 0.05f) ? normalize(horiz) : fwd;
            e.knockbackVelocity = kbDir * (def->knockbackSpeed * (isStaggerCrit ? 1.35f : 1.0f));

            const Vec3 impactPos = enemyCenter - kbDir * (e.radius * 0.5f);

            if (e.hp <= 0.0f) {
                e.aiState = EnemyAiState::Dead;
                e.stateTimer = 0.0f;
                e.hasAttackToken = false;
                e.currentBlade.active = false;
                spawnDamageText(impactPos + Vec3{0, 0.7f, 0}, std::format("-{:.0f} KO!", finalDmg), {1.0f, 0.35f, 0.22f, 1.0f}, true);
                frameEvents.push_back({CombatEventKind::EnemyDefeated, impactPos, kbDir, finalDmg, e.id});
            } else if (e.poise <= 0.0f) {
                e.aiState = EnemyAiState::Staggered;
                e.stateTimer = 0.0f;
                e.poise = e.maxPoise;
                e.hasAttackToken = false;
                e.currentBlade.active = false;
                spawnDamageText(impactPos + Vec3{0, 0.7f, 0}, std::format("BREAK! -{:.0f}", finalDmg), {0.35f, 0.85f, 1.0f, 1.0f}, true);
                frameEvents.push_back({CombatEventKind::HitCrit, impactPos, kbDir, finalDmg, e.id});
            } else {
                if (e.aiState != EnemyAiState::Windup || def->isHeavy) {
                    e.aiState = EnemyAiState::HitStun;
                    e.stateTimer = 0.0f;
                    e.hasAttackToken = false;
                    e.currentBlade.active = false;
                }
                const bool critStyle = isStaggerCrit || def->isHeavy;
                spawnDamageText(
                    impactPos + Vec3{0, 0.55f, 0},
                    isStaggerCrit ? std::format("CRIT -{:.0f}!", finalDmg) : std::format("-{:.0f}", finalDmg),
                    critStyle ? Vec4{1.0f, 0.55f, 0.18f, 1.0f} : Vec4{1.0f, 0.94f, 0.55f, 1.0f},
                    critStyle
                );
                frameEvents.push_back({
                    critStyle ? CombatEventKind::HitHeavy : CombatEventKind::HitLight,
                    impactPos, kbDir, finalDmg, e.id
                });
            }
        }
    }

    void updateEnemies(float dt, const Vec3& playerPos, float playerYawDeg, const CollisionWorld* collision) {
        std::uint32_t activeTokens = 0;
        for (const auto& e : enemies) {
            if (e.isAlive() && e.hasAttackToken) ++activeTokens;
        }

        for (std::size_t idx = 0; idx < enemies.size(); ++idx) {
            auto& e = enemies[idx];
            e.hitFlashTimer = std::max(0.0f, e.hitFlashTimer - dt);
            e.currentBlade.active = false;

            if (!e.isAlive()) {
                e.stateTimer += dt;
                continue;
            }

            if (e.hitstopTimer > 0.0f) {
                e.hitstopTimer = std::max(0.0f, e.hitstopTimer - dt);
                continue;
            }

            e.stateTimer += dt;
            e.attackCooldown = std::max(0.0f, e.attackCooldown - dt);

            // Apply damped knockback velocity
            Vec3 moveDelta = e.knockbackVelocity * dt;
            e.knockbackVelocity = e.knockbackVelocity * std::max(0.0f, 1.0f - dt * 8.5f);

            const Vec3 toPlayer = playerPos - e.position;
            const Vec3 horizToP{toPlayer.x, 0.0f, toPlayer.z};
            const float distToP = length(horizToP);
            const Vec3 dirToP = (distToP > 1e-3f) ? (horizToP * (1.0f / distToP)) : Vec3{0, 0, 1};

            auto facePlayer = [&]() {
                if (distToP > 0.05f) {
                    const float targetYaw = degrees(std::atan2(dirToP.x, dirToP.z));
                    float diff = targetYaw - e.yawDeg;
                    while (diff >  180.0f) diff -= 360.0f;
                    while (diff < -180.0f) diff += 360.0f;
                    e.yawDeg += diff * std::min(1.0f, dt * 8.0f);
                }
            };

            // Soft separation from other enemies so they never overlap into one mesh
            Vec3 sep{};
            for (std::size_t j = 0; j < enemies.size(); ++j) {
                if (j == idx || !enemies[j].isAlive()) continue;
                const Vec3 d = e.position - enemies[j].position;
                const Vec3 dh{d.x, 0.0f, d.z};
                const float dl = length(dh);
                if (dl > 1e-3f && dl < 1.85f) {
                    sep += dh * ((1.85f - dl) / dl) * 2.4f;
                }
            }

            if (enemiesPassiveDummy || e.trainingDummy) {
                if (e.aiState == EnemyAiState::HitStun && e.stateTimer >= 0.35f) {
                    e.aiState = EnemyAiState::Idle;
                    e.stateTimer = 0.0f;
                } else if (e.aiState == EnemyAiState::Staggered && e.stateTimer >= 1.8f) {
                    e.aiState = EnemyAiState::Idle;
                    e.stateTimer = 0.0f;
                }
            } else {
                switch (e.aiState) {
                    case EnemyAiState::Idle:
                        if (distToP < 18.0f) {
                            e.aiState = EnemyAiState::Chase;
                            e.stateTimer = 0.0f;
                        }
                        break;

                    case EnemyAiState::Chase:
                        facePlayer();
                        if (distToP > 3.2f) {
                            moveDelta += (dirToP * 3.8f + sep) * dt;
                        } else {
                            e.aiState = EnemyAiState::Strafe;
                            e.stateTimer = 0.0f;
                        }
                        break;

                    case EnemyAiState::Strafe:
                        facePlayer();
                        if (distToP > 5.2f) {
                            e.aiState = EnemyAiState::Chase;
                            e.stateTimer = 0.0f;
                            break;
                        }
                        {
                            const Vec3 tangent{-dirToP.z * e.strafeSign, 0.0f, dirToP.x * e.strafeSign};
                            const float radialPush = (distToP < 2.3f) ? -1.4f : ((distToP > 3.6f) ? 1.4f : 0.0f);
                            moveDelta += (tangent * 1.9f + dirToP * radialPush + sep) * dt;
                        }
                        // Request an Attack Token when ready!
                        if (e.attackCooldown <= 0.0f && distToP <= 3.6f && activeTokens < maxAttackTokens) {
                            e.hasAttackToken = true;
                            ++activeTokens;
                            e.aiState = EnemyAiState::Windup;
                            e.stateTimer = 0.0f;
                            e.hitPlayerThisSwing = false;
                            frameEvents.push_back({
                                CombatEventKind::EnemyWindup,
                                e.position + Vec3{0.0f, 1.55f, 0.0f},
                                dirToP, 0.0f, e.id
                            });
                        }
                        break;

                    case EnemyAiState::Windup:
                        facePlayer();
                        if (e.stateTimer >= e.windupDuration) {
                            e.aiState = EnemyAiState::Attack;
                            e.stateTimer = 0.0f;
                        }
                        break;

                    case EnemyAiState::Attack: {
                        constexpr float kEnemyAttackDur = 0.28f;
                        const float phase = std::clamp(e.stateTimer / kEnemyAttackDur, 0.0f, 1.0f);
                        // Slight forward lunge
                        const float yr = radians(e.yawDeg);
                        const Vec3 efwd{std::sin(yr), 0.0f, std::cos(yr)};
                        moveDelta += efwd * (4.2f * (1.0f - phase) * dt);

                        e.currentBlade = computeBladeArc(
                            e.position, e.yawDeg, phase,
                            -85.0f, 85.0f, 1.15f, 1.75f,
                            {3.8f, 0.35f, 0.22f, 0.95f}
                        );

                        if (!e.hitPlayerThisSwing && phase >= 0.15f && phase <= 0.85f) {
                            if (distToP <= 2.65f && dot(dirToP, efwd) >= 0.25f && std::abs(toPlayer.y) < 1.8f) {
                                e.hitPlayerThisSwing = true;
                                resolveEnemyHitOnPlayer(e, playerPos, playerYawDeg, dirToP);
                            }
                        }

                        if (e.stateTimer >= kEnemyAttackDur) {
                            e.aiState = EnemyAiState::Recover;
                            e.stateTimer = 0.0f;
                            e.hasAttackToken = false;
                        }
                        break;
                    }

                    case EnemyAiState::Recover:
                        facePlayer();
                        if (e.stateTimer >= 0.72f) {
                            e.attackCooldown = 1.25f;
                            e.strafeSign = -e.strafeSign;
                            e.aiState = EnemyAiState::Strafe;
                            e.stateTimer = 0.0f;
                        }
                        break;

                    case EnemyAiState::HitStun:
                        if (e.stateTimer >= 0.36f) {
                            e.aiState = EnemyAiState::Strafe;
                            e.stateTimer = 0.0f;
                            e.attackCooldown = std::max(e.attackCooldown, 0.65f);
                        }
                        break;

                    case EnemyAiState::Staggered:
                        if (e.stateTimer >= 1.85f) {
                            e.aiState = EnemyAiState::Strafe;
                            e.stateTimer = 0.0f;
                            e.attackCooldown = 0.85f;
                        }
                        break;

                    case EnemyAiState::Dead:
                        break;
                }
            }

            e.position.x += moveDelta.x;
            e.position.z += moveDelta.z;
            if (collision && collision->triangleCount() > 0) {
                const auto ground = collision->sampleGroundHeight(e.position.x, e.position.z, e.position.y + 1.2f, 5.2f);
                if (ground.hit) {
                    e.position.y = ground.y;
                }
            }
        }
    }

    void resolveEnemyHitOnPlayer(EnemyActor& attacker, const Vec3& playerPos, float playerYawDeg, const Vec3& dirToPlayer) {
        const Vec3 hitSpot = playerPos + Vec3{0.0f, 1.2f, 0.0f};

        // 1. Dodge I-Frames -> Clean Evasion!
        if (player.isInvincible()) {
            spawnDamageText(hitSpot + Vec3{0, 0.5f, 0}, "DODGE!", {0.42f, 0.95f, 1.0f, 1.0f}, false);
            return;
        }

        // 2. Perfect Parry Window -> Sekiro-style Deflect + Attacker Stagger!
        if (player.isPerfectParryActive()) {
            player.state = CombatState::ParrySuccess;
            player.stateTimer = 0.0f;
            player.stamina = std::min(player.maxStamina, player.stamina + 28.0f);
            player.hitstopTimer = 0.11f * cameraJuice.hitstopScale;

            attacker.aiState = EnemyAiState::Staggered;
            attacker.stateTimer = 0.0f;
            attacker.hasAttackToken = false;
            attacker.hitstopTimer = 0.11f * cameraJuice.hitstopScale;
            attacker.knockbackVelocity = (dirToPlayer * -1.0f) * 6.5f;
            attacker.poise = 0.0f;

            cameraJuice.addTrauma(0.68f);
            cameraJuice.addFovKick(4.5f);
            spawnDamageText(hitSpot + Vec3{0, 0.65f, 0}, "PERFECT PARRY!", {1.0f, 0.88f, 0.25f, 1.0f}, true);
            frameEvents.push_back({CombatEventKind::Parry, hitSpot, dirToPlayer * -1.0f, 0.0f, attacker.id});
            return;
        }

        // 3. Regular Block -> Absorbs 80% HP damage at Stamina cost
        if (player.state == CombatState::Block && player.stamina >= 15.0f) {
            player.stamina = std::max(0.0f, player.stamina - 20.0f);
            player.staminaRegenDelay = 0.7f;
            const float chip = player.godMode ? 0.0f : attacker.attackDamage * 0.18f;
            player.hp = std::max(1.0f, player.hp - chip);
            player.hitstopTimer = 0.045f * cameraJuice.hitstopScale;
            cameraJuice.addTrauma(0.30f);
            spawnDamageText(hitSpot + Vec3{0, 0.5f, 0}, "BLOCKED", {0.72f, 0.86f, 1.0f, 1.0f}, false);
            frameEvents.push_back({CombatEventKind::Block, hitSpot, dirToPlayer, chip, attacker.id});
            return;
        }

        // 4. Clean Hit on Player
        const float dmg = player.godMode ? 0.0f : attacker.attackDamage;
        player.hp = std::max(0.0f, player.hp - dmg);
        player.poise = std::max(0.0f, player.poise - 45.0f);
        player.hitFlashTimer = 0.30f;
        player.hitstopTimer = 0.06f * cameraJuice.hitstopScale;
        player.comboCount = 0;
        cameraJuice.addTrauma(0.55f);

        if (player.hp <= 0.0f) {
            player.state = CombatState::Dead;
            player.stateTimer = 0.0f;
        } else if (player.poise <= 0.0f) {
            player.state = CombatState::Staggered;
            player.stateTimer = 0.0f;
            player.poise = player.maxPoise;
        } else {
            player.state = CombatState::HitStun;
            player.stateTimer = 0.0f;
        }
        (void)playerYawDeg;

        spawnDamageText(hitSpot + Vec3{0, 0.55f, 0}, std::format("-{:.0f}", dmg), {1.0f, 0.25f, 0.25f, 1.0f}, false);
        frameEvents.push_back({CombatEventKind::PlayerHit, hitSpot, dirToPlayer, dmg, attacker.id});
    }
};

} // namespace vge
