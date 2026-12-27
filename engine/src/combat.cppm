export module vge:combat;

import std;
import :math;
import :physics;

export namespace vge {

enum class WuxiaStance : std::uint8_t {
    Smash  = 0, // 劈棍势 - Crushing vertical slam, 2x poise break
    Pillar = 1, // 立棍势 - 360° circular sweep, crowd control
    Thrust = 2, // 戳棍势 - Piercing long-range lance thrust, high crit
};

inline const char* stanceName(WuxiaStance s) noexcept {
    switch (s) {
        case WuxiaStance::Smash:  return "劈棍势";
        case WuxiaStance::Pillar: return "立棍势";
        case WuxiaStance::Thrust: return "戳棍势";
    }
    return "劈棍势";
}

enum class CombatState : std::uint8_t {
    Idle = 0,
    Move,
    AttackLight1,
    AttackLight2,
    AttackLight3,
    AttackLight4,
    AttackLight5,
    AttackHeavy,
    Dodge,
    Block,
    ParrySuccess,
    RockSolid,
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
    PerfectDodge,
    SeeThrough,
    HitLight,
    HitHeavy,
    HitCrit,
    Parry,
    Block,
    PlayerHit,
    EnemyWindup,
    EnemyDefeated,
    SpellImmobilize,
    SpellRockSolid,
    SpellCloudStep,
    GourdHeal,
    BossPhase2,
    ShrineRest,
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
    float swingStartDeg  = -78.0f;
    float swingEndDeg    =  78.0f;
    float swingHeight    =  1.15f;
    float bladeLength    =  1.65f;
    Vec4  trailColor     = {2.4f, 1.65f, 0.58f, 0.96f};
    bool  isHeavy        = false;
};

inline constexpr AttackMoveDef kMoveLight1{
    .name = "Staff Sweep I",
    .startupSec = 0.11f, .activeEndSec = 0.26f, .cancelStartSec = 0.27f, .totalSec = 0.44f,
    .damage = 20.0f, .poiseDamage = 26.0f, .staminaCost = 10.0f,
    .hitstopSec = 0.048f, .shakeTrauma = 0.26f, .fovKickDeg = 1.5f,
    .knockbackSpeed = 3.8f, .lungeSpeed = 4.8f,
    .hitRange = 2.85f, .hitRadius = 0.65f, .arcHalfDeg = 72.0f,
    .swingStartDeg = -90.0f, .swingEndDeg = 78.0f, .swingHeight = 1.18f, .bladeLength = 1.85f,
    .trailColor = {2.8f, 1.95f, 0.65f, 0.96f}, .isHeavy = false,
};

inline constexpr AttackMoveDef kMoveLight2{
    .name = "Reverse Arc II",
    .startupSec = 0.10f, .activeEndSec = 0.25f, .cancelStartSec = 0.26f, .totalSec = 0.44f,
    .damage = 24.0f, .poiseDamage = 30.0f, .staminaCost = 11.0f,
    .hitstopSec = 0.056f, .shakeTrauma = 0.34f, .fovKickDeg = 2.0f,
    .knockbackSpeed = 4.8f, .lungeSpeed = 5.6f,
    .hitRange = 2.95f, .hitRadius = 0.68f, .arcHalfDeg = 82.0f,
    .swingStartDeg = 92.0f, .swingEndDeg = -88.0f, .swingHeight = 1.14f, .bladeLength = 1.95f,
    .trailColor = {3.4f, 1.45f, 0.42f, 0.98f}, .isHeavy = false,
};

inline constexpr AttackMoveDef kMoveLight3{
    .name = "Cloud Whirl III",
    .startupSec = 0.12f, .activeEndSec = 0.28f, .cancelStartSec = 0.30f, .totalSec = 0.48f,
    .damage = 30.0f, .poiseDamage = 38.0f, .staminaCost = 13.0f,
    .hitstopSec = 0.068f, .shakeTrauma = 0.42f, .fovKickDeg = 2.8f,
    .knockbackSpeed = 6.2f, .lungeSpeed = 6.4f,
    .hitRange = 3.15f, .hitRadius = 0.72f, .arcHalfDeg = 105.0f,
    .swingStartDeg = -135.0f, .swingEndDeg = 135.0f, .swingHeight = 1.22f, .bladeLength = 2.05f,
    .trailColor = {4.2f, 1.15f, 0.30f, 1.0f}, .isHeavy = false,
};

inline constexpr AttackMoveDef kMoveLight4{
    .name = "Twin Dragon Spin IV",
    .startupSec = 0.11f, .activeEndSec = 0.29f, .cancelStartSec = 0.31f, .totalSec = 0.50f,
    .damage = 36.0f, .poiseDamage = 44.0f, .staminaCost = 15.0f,
    .hitstopSec = 0.075f, .shakeTrauma = 0.50f, .fovKickDeg = 3.2f,
    .knockbackSpeed = 7.4f, .lungeSpeed = 6.8f,
    .hitRange = 3.30f, .hitRadius = 0.76f, .arcHalfDeg = 125.0f,
    .swingStartDeg = 150.0f, .swingEndDeg = -150.0f, .swingHeight = 1.20f, .bladeLength = 2.15f,
    .trailColor = {4.8f, 1.55f, 0.28f, 1.0f}, .isHeavy = false,
};

inline constexpr AttackMoveDef kMoveLight5{
    .name = "Heaven-Sundering Finisher V",
    .startupSec = 0.16f, .activeEndSec = 0.36f, .cancelStartSec = 0.40f, .totalSec = 0.62f,
    .damage = 54.0f, .poiseDamage = 68.0f, .staminaCost = 20.0f,
    .hitstopSec = 0.105f, .shakeTrauma = 0.70f, .fovKickDeg = 4.8f,
    .knockbackSpeed = 10.5f, .lungeSpeed = 7.8f,
    .hitRange = 3.60f, .hitRadius = 0.85f, .arcHalfDeg = 115.0f,
    .swingStartDeg = -125.0f, .swingEndDeg = 125.0f, .swingHeight = 1.32f, .bladeLength = 2.35f,
    .trailColor = {6.0f, 2.25f, 0.40f, 1.0f}, .isHeavy = true,
};

inline constexpr AttackMoveDef kMoveHeavySmash{
    .name = "Smash Break [劈棍重击]",
    .startupSec = 0.22f, .activeEndSec = 0.42f, .cancelStartSec = 0.46f, .totalSec = 0.68f,
    .damage = 58.0f, .poiseDamage = 96.0f, .staminaCost = 24.0f,
    .hitstopSec = 0.115f, .shakeTrauma = 0.80f, .fovKickDeg = 5.4f,
    .knockbackSpeed = 11.8f, .lungeSpeed = 8.2f,
    .hitRange = 3.55f, .hitRadius = 0.88f, .arcHalfDeg = 85.0f,
    .swingStartDeg = -95.0f, .swingEndDeg = 95.0f, .swingHeight = 1.35f, .bladeLength = 2.30f,
    .trailColor = {6.2f, 2.4f, 0.35f, 1.0f}, .isHeavy = true,
};

inline constexpr AttackMoveDef kMoveHeavyPillar{
    .name = "Pillar Tempest [立棍横扫]",
    .startupSec = 0.20f, .activeEndSec = 0.44f, .cancelStartSec = 0.48f, .totalSec = 0.70f,
    .damage = 52.0f, .poiseDamage = 84.0f, .staminaCost = 24.0f,
    .hitstopSec = 0.100f, .shakeTrauma = 0.72f, .fovKickDeg = 4.6f,
    .knockbackSpeed = 13.0f, .lungeSpeed = 4.2f,
    .hitRange = 4.05f, .hitRadius = 0.95f, .arcHalfDeg = 180.0f,
    .swingStartDeg = -180.0f, .swingEndDeg = 180.0f, .swingHeight = 1.15f, .bladeLength = 2.45f,
    .trailColor = {5.8f, 0.95f, 0.35f, 1.0f}, .isHeavy = true,
};

inline constexpr AttackMoveDef kMoveHeavyThrust{
    .name = "Thrust Pierce [戳棍穿云]",
    .startupSec = 0.16f, .activeEndSec = 0.36f, .cancelStartSec = 0.40f, .totalSec = 0.60f,
    .damage = 64.0f, .poiseDamage = 78.0f, .staminaCost = 22.0f,
    .hitstopSec = 0.110f, .shakeTrauma = 0.68f, .fovKickDeg = 5.8f,
    .knockbackSpeed = 9.5f, .lungeSpeed = 10.5f,
    .hitRange = 4.85f, .hitRadius = 0.80f, .arcHalfDeg = 55.0f,
    .swingStartDeg = -18.0f, .swingEndDeg = 18.0f, .swingHeight = 1.25f, .bladeLength = 3.10f,
    .trailColor = {1.15f, 3.2f, 6.2f, 1.0f}, .isHeavy = true,
};

inline const AttackMoveDef* moveDefForState(CombatState s, WuxiaStance stance = WuxiaStance::Smash) noexcept {
    switch (s) {
        case CombatState::AttackLight1: return &kMoveLight1;
        case CombatState::AttackLight2: return &kMoveLight2;
        case CombatState::AttackLight3: return &kMoveLight3;
        case CombatState::AttackLight4: return &kMoveLight4;
        case CombatState::AttackLight5: return &kMoveLight5;
        case CombatState::AttackHeavy:
            if (stance == WuxiaStance::Pillar) return &kMoveHeavyPillar;
            if (stance == WuxiaStance::Thrust) return &kMoveHeavyThrust;
            return &kMoveHeavySmash;
        default:
            return nullptr;
    }
}

inline const char* combatStateName(CombatState s) noexcept {
    switch (s) {
        case CombatState::Idle:         return "待机";
        case CombatState::Move:         return "移动";
        case CombatState::AttackLight1: return "轻击 · 一式";
        case CombatState::AttackLight2: return "轻击 · 二式";
        case CombatState::AttackLight3: return "轻击 · 旋风";
        case CombatState::AttackLight4: return "轻击 · 双龙";
        case CombatState::AttackLight5: return "轻击 · 终式";
        case CombatState::AttackHeavy:  return "蓄力重击";
        case CombatState::Dodge:        return "闪避（无敌帧）";
        case CombatState::Block:        return "格挡 / 弹反";
        case CombatState::ParrySuccess: return "完美弹反！";
        case CombatState::RockSolid:    return "铜头铁臂";
        case CombatState::HitStun:      return "受击硬直";
        case CombatState::Staggered:    return "破防失衡";
        case CombatState::Dead:         return "已战败";
    }
    return "待机";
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
    float chromaticPulse = 0.0f;
    float shakeScale = 1.0f;
    float hitstopScale = 1.0f;

    void addTrauma(float amount) noexcept {
        trauma = std::clamp(trauma + amount, 0.0f, 1.0f);
    }

    void addFovKick(float deg) noexcept {
        fovKickDeg = std::clamp(fovKickDeg + deg, -6.0f, 12.0f);
    }

    void addChromaticPulse(float amount) noexcept {
        chromaticPulse = std::clamp(chromaticPulse + amount, 0.0f, 0.015f);
    }

    void update(float dt) noexcept {
        time += dt;
        trauma = std::max(0.0f, trauma - dt * 1.95f);
        fovKickDeg += (0.0f - fovKickDeg) * std::min(1.0f, dt * 10.5f);
        chromaticPulse = std::max(0.0f, chromaticPulse - dt * 0.025f);
    }

    Vec3 sampleShakeOffset() const noexcept {
        const float mag = trauma * trauma * 0.38f * shakeScale;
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
    Vec4 color{2.4f, 1.6f, 0.5f, 1.0f};
};

struct PlayerCombatInput {
    bool lightAttackPressed = false;
    bool heavyAttackPressed = false;
    bool dodgePressed = false;
    bool blockHeld = false;
    Vec3 moveDir{};
};

struct PlayerCombatState {
    CombatState state = CombatState::Idle;
    WuxiaStance stance = WuxiaStance::Smash;
    float stateTimer = 0.0f;

    // Vitality & Wuxia Resources
    float hp = 120.0f;
    float maxHp = 120.0f;
    float stamina = 100.0f;
    float maxStamina = 100.0f;
    float mana = 100.0f;
    float maxMana = 100.0f;
    float poise = 100.0f;
    float maxPoise = 100.0f;
    float focusPoints = 0.0f; // 0..300 (3 Golden Orbs!)
    float maxFocusPoints = 300.0f;
    int gourdCharges = 5;
    int maxGourdCharges = 5;
    bool godMode = false;

    // Spells Cooldowns & Active Buffs
    float cdImmobilize = 0.0f;
    float cdRockSolid  = 0.0f;
    float cdCloudStep  = 0.0f;
    float rockSolidTimer = 0.0f;
    float cloudStepTimer = 0.0f;
    bool  cloudUnveilReady = false;
    int   activeHeavyOrbs = 0; // Orbs consumed by current heavy swing
    bool  seeThroughActive = false;

    // Input Buffer (prevents dropped inputs during animations)
    BufferedAction bufferedAction = BufferedAction::None;
    float bufferTimer = 0.0f;

    // Action Windows
    float invincibleTimer = 0.0f;
    float perfectDodgeWindowTimer = 0.0f;
    float parryWindowTimer = 0.0f;
    float hitstopTimer = 0.0f;
    float hitFlashTimer = 0.0f;
    float staminaRegenDelay = 0.0f;
    bool prevBlockHeld = false;

    // Combo Tracking
    std::uint32_t comboCount = 0;
    float comboResetTimer = 0.0f;
    float comboBannerPulse = 0.0f;

    // Active Motion & Blade Segment
    Vec3 combatVelocity{};
    Vec3 dodgeDir{0.0f, 0.0f, 1.0f};
    std::vector<std::uint32_t> hitIdsThisSwing;
    BladeSegment currentBlade{};

    int focusOrbs() const noexcept {
        return std::clamp(static_cast<int>(focusPoints / 100.0f), 0, 3);
    }

    void addFocus(float amount) noexcept {
        focusPoints = std::clamp(focusPoints + amount, 0.0f, maxFocusPoints);
    }

    bool isAttacking() const noexcept { return moveDefForState(state, stance) != nullptr; }
    bool isBusy() const noexcept {
        return isAttacking() || state == CombatState::Dodge || state == CombatState::HitStun
            || state == CombatState::Staggered || state == CombatState::ParrySuccess
            || state == CombatState::RockSolid || state == CombatState::Dead;
    }
    bool isInvincible() const noexcept {
        return invincibleTimer > 0.0f || cloudStepTimer > 0.0f
            || state == CombatState::ParrySuccess || seeThroughActive;
    }
    bool isPerfectParryActive() const noexcept {
        return state == CombatState::Block && parryWindowTimer > 0.0f;
    }
    bool isRockSolidActive() const noexcept {
        return rockSolidTimer > 0.0f || state == CombatState::RockSolid;
    }

    void resetFull() noexcept {
        state = CombatState::Idle;
        stateTimer = 0.0f;
        hp = maxHp;
        stamina = maxStamina;
        mana = maxMana;
        poise = maxPoise;
        gourdCharges = maxGourdCharges;
        cdImmobilize = 0.0f;
        cdRockSolid = 0.0f;
        cdCloudStep = 0.0f;
        rockSolidTimer = 0.0f;
        cloudStepTimer = 0.0f;
        cloudUnveilReady = false;
        bufferedAction = BufferedAction::None;
        bufferTimer = 0.0f;
        invincibleTimer = 0.0f;
        perfectDodgeWindowTimer = 0.0f;
        parryWindowTimer = 0.0f;
        hitstopTimer = 0.0f;
        hitFlashTimer = 0.0f;
        seeThroughActive = false;
        activeHeavyOrbs = 0;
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
    std::uint32_t entityId = std::numeric_limits<std::uint32_t>::max();

    Vec3 position{};
    Vec3 homePosition{};
    float yawDeg = 0.0f;
    float radius = 0.55f;
    float height = 1.85f;

    float hp = 120.0f;
    float maxHp = 120.0f;
    float poise = 80.0f;
    float maxPoise = 80.0f;

    bool isBoss = false;
    int bossPhase = 1;
    bool attackIsAoe = false;

    EnemyAiState aiState = EnemyAiState::Idle;
    float stateTimer = 0.0f;
    float hitstopTimer = 0.0f;
    float hitFlashTimer = 0.0f;
    float immobilizeTimer = 0.0f; // Golden freeze spell [1]!
    float attackCooldown = 0.0f;
    float strafeSign = 1.0f;
    float windupDuration = 0.62f;
    float attackDamage = 18.0f;
    bool hasAttackToken = false;
    bool hitPlayerThisSwing = false;
    bool trainingDummy = false;

    Vec3 knockbackVelocity{};
    float verticalVelocity = 0.0f;
    bool grounded = true;
    BladeSegment currentBlade{};

    bool isAlive() const noexcept { return aiState != EnemyAiState::Dead && hp > 0.0f; }
    bool isTelegraphing() const noexcept { return aiState == EnemyAiState::Windup && immobilizeTimer <= 0.0f; }
    bool isImmobilized() const noexcept { return immobilizeTimer > 0.0f && isAlive(); }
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
    const float eased = 1.0f - std::pow(1.0f - t, 3.0f);
    const float localDeg = startDeg + (endDeg - startDeg) * eased;
    const float worldYaw = radians(actorYawDeg + localDeg);
    const Vec3 dir{std::sin(worldYaw), 0.0f, std::cos(worldYaw)};
    const float verticalTilt = std::sin(t * 3.14159265f) * 0.30f;
    const Vec3 hilt = actorPos + Vec3{0.0f, height, 0.0f} + dir * 0.45f;
    const Vec3 tip  = hilt + Vec3{dir.x * bladeLength, verticalTilt - 0.10f, dir.z * bladeLength};
    return BladeSegment{.active = true, .base = hilt, .tip = tip, .color = color};
}

class CombatSystem {
public:
    PlayerCombatState player;
    CameraJuice cameraJuice;
    std::vector<EnemyActor> enemies;
    std::vector<FloatingDamageNumber> damageNumbers;
    std::vector<CombatEvent> frameEvents;

    std::string calloutText;
    Vec4 calloutColor{1.0f, 0.88f, 0.32f, 1.0f};
    float calloutTimer = 0.0f;
    float calloutDuration = 1.25f;

    std::uint32_t lockedEnemyId = 0;
    bool enemiesPassiveDummy = false;
    std::uint32_t maxAttackTokens = 1;

    float worldTimeScale() const noexcept { return m_worldTimeScale; }

    void triggerCallout(std::string text, const Vec4& color = {1.0f, 0.88f, 0.32f, 1.0f}, float duration = 1.25f) {
        calloutText = std::move(text);
        calloutColor = color;
        calloutDuration = std::max(0.2f, duration);
        calloutTimer = calloutDuration;
    }

    void triggerSlowMo(float scale = 0.25f, float duration = 0.50f) noexcept {
        m_worldTimeScale = std::clamp(scale, 0.12f, 1.0f);
        m_slowMoTimer = std::max(m_slowMoTimer, duration);
    }

    void cycleStance() noexcept {
        player.stance = static_cast<WuxiaStance>((static_cast<int>(player.stance) + 1) % 3);
        triggerCallout(stanceName(player.stance), {1.0f, 0.86f, 0.42f, 1.0f}, 0.85f);
    }

    // ---- Wuxia Mystical Spells & Gourd ----
    bool castImmobilize(const Vec3& playerPos, float range = 18.0f) {
        if (player.state == CombatState::Dead || player.cdImmobilize > 0.0f || player.mana < 25.0f) return false;
        EnemyActor* target = nullptr;
        if (lockedEnemyId != 0) {
            if (auto* le = findEnemy(lockedEnemyId); le && le->isAlive() && length(le->position - playerPos) <= range) {
                target = le;
            }
        }
        if (!target) {
            float bestD = range;
            for (auto& e : enemies) {
                if (!e.isAlive()) continue;
                const float d = length(e.position - playerPos);
                if (d < bestD) { bestD = d; target = &e; }
            }
        }
        if (!target) return false;

        player.mana -= 25.0f;
        player.cdImmobilize = 9.0f;
        target->immobilizeTimer = 4.5f;
        target->hasAttackToken = false;
        target->currentBlade.active = false;
        cameraJuice.addTrauma(0.32f);
        cameraJuice.addChromaticPulse(0.004f);
        triggerCallout("定身法！", {1.0f, 0.88f, 0.25f, 1.0f}, 1.15f);
        spawnDamageText(target->position + Vec3{0, target->height + 0.3f, 0}, "定身法！", {1.0f, 0.90f, 0.25f, 1.0f}, true);
        frameEvents.push_back({CombatEventKind::SpellImmobilize, target->position + Vec3{0, 1.1f, 0}, {0, 1, 0}, 0.0f, target->id});
        return true;
    }

    bool castRockSolid(const Vec3& playerPos) {
        if (player.state == CombatState::Dead || player.cdRockSolid > 0.0f || player.mana < 20.0f) return false;
        player.mana -= 20.0f;
        player.cdRockSolid = 7.0f;
        player.rockSolidTimer = 0.85f;
        player.state = CombatState::RockSolid;
        player.stateTimer = 0.0f;
        cameraJuice.addTrauma(0.28f);
        triggerCallout("铜头铁臂", {1.0f, 0.78f, 0.24f, 1.0f}, 0.95f);
        frameEvents.push_back({CombatEventKind::SpellRockSolid, playerPos + Vec3{0, 1.1f, 0}, {0, 1, 0}, 0.0f, 0});
        return true;
    }

    bool castCloudStep(const Vec3& playerPos, const Vec3& forwardDir) {
        if (player.state == CombatState::Dead || player.cdCloudStep > 0.0f || player.mana < 25.0f) return false;
        player.mana -= 25.0f;
        player.cdCloudStep = 10.0f;
        player.cloudStepTimer = 2.4f;
        player.cloudUnveilReady = true;
        player.invincibleTimer = std::max(player.invincibleTimer, 0.55f);
        player.dodgeDir = (length(forwardDir) > 0.05f) ? normalize(forwardDir) : Vec3{0, 0, 1};
        cameraJuice.addFovKick(3.2f);
        cameraJuice.addChromaticPulse(0.005f);
        triggerCallout("聚形散气", {0.42f, 0.92f, 1.0f, 1.0f}, 1.05f);
        frameEvents.push_back({CombatEventKind::SpellCloudStep, playerPos + Vec3{0, 1.0f, 0}, player.dodgeDir, 0.0f, 0});
        return true;
    }

    bool drinkGourd(const Vec3& playerPos) {
        if (player.state == CombatState::Dead || player.gourdCharges <= 0 || player.hp >= player.maxHp - 0.5f) return false;
        --player.gourdCharges;
        const float healAmt = std::min(player.maxHp - player.hp, player.maxHp * 0.55f);
        player.hp += healAmt;
        spawnDamageText(playerPos + Vec3{0, 1.85f, 0}, std::format("玉液葫芦 +{:.0f}", healAmt), {0.35f, 1.0f, 0.58f, 1.0f}, true);
        frameEvents.push_back({CombatEventKind::GourdHeal, playerPos + Vec3{0, 1.0f, 0}, {0, 1, 0}, healAmt, 0});
        return true;
    }

    void restAtShrine(const Vec3& playerPos) {
        player.resetFull();
        triggerCallout("土地庙已休整", {1.0f, 0.88f, 0.40f, 1.0f}, 1.6f);
        frameEvents.push_back({CombatEventKind::ShrineRest, playerPos + Vec3{0, 1.0f, 0}, {0, 1, 0}, 0.0f, 0});
    }

    std::uint32_t addEnemy(
        std::string name,
        std::uint32_t ecsEntityId,
        const Vec3& pos,
        float maxHp = 120.0f,
        float maxPoise = 80.0f,
        float damage = 18.0f,
        bool isBoss = false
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
        e.isBoss = isBoss;
        e.bossPhase = 1;
        e.radius = isBoss ? 0.78f : 0.55f;
        e.height = isBoss ? 2.45f : 1.85f;
        e.strafeSign = (id % 2 == 0) ? 1.0f : -1.0f;
        e.attackCooldown = isBoss ? 0.85f : (0.6f + 0.35f * static_cast<float>(id % 3));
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

    const EnemyActor* activeBoss() const noexcept {
        for (const auto& e : enemies) {
            if (e.isBoss && e.isAlive()) return &e;
        }
        return nullptr;
    }

    bool toggleOrCycleLockOn(const Vec3& playerPos, float maxDist = 26.0f) noexcept {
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
            .velocity = {0.0f, isCrit ? 2.6f : 1.75f, 0.0f},
            .text = std::move(text),
            .color = color,
            .age = 0.0f,
            .lifetime = isCrit ? 1.25f : 0.9f,
            .isCrit = isCrit,
        });
    }

    using GroundHeightSampler = std::function<std::optional<float>(float x, float z, float probeTopY)>;

    void update(
        float dt,
        Vec3& playerPos,
        float& playerYawDeg,
        const PlayerCombatInput& input,
        const CollisionWorld* collision = nullptr,
        const GroundHeightSampler& groundSampler = {}
    ) {
        const float rawDt = std::clamp(dt, 1e-4f, 0.05f);
        frameEvents.clear();

        // Update bullet-time slow-motion smoothly in real time
        if (m_slowMoTimer > 0.0f) {
            m_slowMoTimer = std::max(0.0f, m_slowMoTimer - rawDt);
        } else {
            m_worldTimeScale += (1.0f - m_worldTimeScale) * std::min(1.0f, rawDt * 8.0f);
        }
        const float effDt = rawDt * m_worldTimeScale;

        cameraJuice.update(rawDt);
        if (calloutTimer > 0.0f) calloutTimer = std::max(0.0f, calloutTimer - rawDt);

        for (auto& dn : damageNumbers) {
            dn.age += rawDt;
            dn.worldPos += dn.velocity * rawDt;
            dn.velocity.y *= std::max(0.0f, 1.0f - rawDt * 2.2f);
        }
        std::erase_if(damageNumbers, [](const FloatingDamageNumber& d) { return d.age >= d.lifetime; });

        if (lockedEnemyId != 0) {
            const auto* le = lockedEnemy();
            if (!le || length(le->position - playerPos) > 32.0f) {
                lockedEnemyId = 0;
            }
        }

        // Player acts slightly crisper during slow-mo so Perfect Dodge counter feels godlike!
        const float playerDt = (m_slowMoTimer > 0.0f) ? (rawDt * std::max(0.55f, m_worldTimeScale)) : effDt;
        updatePlayerFsm(playerDt, playerPos, playerYawDeg, input);
        evaluatePlayerHits(playerPos, playerYawDeg);
        updateEnemies(effDt, playerPos, playerYawDeg, collision, groundSampler);
    }

private:
    std::uint32_t m_nextEnemyId = 0;
    float m_worldTimeScale = 1.0f;
    float m_slowMoTimer = 0.0f;

    void startMove(CombatState nextState, const Vec3& playerPos, float& playerYawDeg, const Vec3& moveDir) {
        const auto* def = moveDefForState(nextState, player.stance);
        if (!def || player.stamina < 4.0f) return;

        // Check See-Through Counter (识破) when triggering Heavy Attack near an attacking enemy!
        player.seeThroughActive = false;
        player.activeHeavyOrbs = 0;
        if (nextState == CombatState::AttackHeavy) {
            const bool fromLight = (player.state == CombatState::AttackLight1 || player.state == CombatState::AttackLight2 ||
                                    player.state == CombatState::AttackLight3 || player.state == CombatState::AttackLight4);
            if (fromLight) {
                for (const auto& e : enemies) {
                    if (!e.isAlive() || e.isImmobilized()) continue;
                    const bool attackingSoon = (e.aiState == EnemyAiState::Attack) ||
                        (e.aiState == EnemyAiState::Windup && e.stateTimer >= e.windupDuration * 0.45f);
                    if (attackingSoon && length(e.position - playerPos) <= 4.2f) {
                        player.seeThroughActive = true;
                        player.invincibleTimer = std::max(player.invincibleTimer, 0.45f);
                        player.addFocus(45.0f);
                        triggerSlowMo(0.28f, 0.40f);
                        cameraJuice.addChromaticPulse(0.008f);
                        triggerCallout("识破反击！", {1.0f, 0.42f, 0.18f, 1.0f}, 1.15f);
                        frameEvents.push_back({CombatEventKind::SeeThrough, playerPos + Vec3{0, 1.2f, 0}, {0, 1, 0}, 0.0f, e.id});
                        break;
                    }
                }
            }
            // Consume Focus Orbs (0..3) for massive Wukong Heavy Smash/Pillar/Thrust scaling!
            player.activeHeavyOrbs = player.focusOrbs();
            if (player.activeHeavyOrbs > 0) {
                player.focusPoints = std::max(0.0f, player.focusPoints - static_cast<float>(player.activeHeavyOrbs) * 100.0f);
                cameraJuice.addChromaticPulse(0.003f * static_cast<float>(player.activeHeavyOrbs));
            }
        }

        player.state = nextState;
        player.stateTimer = 0.0f;
        player.stamina = std::max(0.0f, player.stamina - def->staminaCost);
        player.staminaRegenDelay = 0.50f;
        player.hitIdsThisSwing.clear();
        player.bufferedAction = BufferedAction::None;
        player.bufferTimer = 0.0f;

        const EnemyActor* aimTarget = lockedEnemy();
        if (!aimTarget) {
            float bestD = 5.4f;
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
        if (player.stamina < 10.0f) return;
        player.state = CombatState::Dodge;
        player.stateTimer = 0.0f;
        player.stamina = std::max(0.0f, player.stamina - 20.0f);
        player.staminaRegenDelay = 0.42f;
        player.invincibleTimer = 0.34f;
        player.perfectDodgeWindowTimer = 0.22f;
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

        // Check immediate Perfect Dodge against an enemy mid-swing or imminent impact
        for (const auto& e : enemies) {
            if (!e.isAlive() || e.isImmobilized()) continue;
            const bool threat = (e.aiState == EnemyAiState::Attack) ||
                (e.aiState == EnemyAiState::Windup && e.stateTimer >= e.windupDuration - 0.18f);
            if (threat && length(e.position - playerPos) <= 4.0f) {
                triggerPerfectDodge(playerPos);
                break;
            }
        }

        frameEvents.push_back(CombatEvent{
            .kind = CombatEventKind::PlayerDodge,
            .position = playerPos + Vec3{0.0f, 0.6f, 0.0f},
            .direction = player.dodgeDir,
        });
    }

    void triggerPerfectDodge(const Vec3& playerPos) {
        if (m_slowMoTimer > 0.05f) return;
        player.addFocus(55.0f);
        player.stamina = std::min(player.maxStamina, player.stamina + 25.0f);
        triggerSlowMo(0.24f, 0.55f);
        cameraJuice.addFovKick(3.8f);
        cameraJuice.addChromaticPulse(0.008f);
        triggerCallout("完美闪身！", {0.42f, 0.96f, 1.0f, 1.0f}, 1.05f);
        spawnDamageText(playerPos + Vec3{0, 1.9f, 0}, "完美闪身！+棍势", {0.42f, 0.96f, 1.0f, 1.0f}, true);
        frameEvents.push_back({CombatEventKind::PerfectDodge, playerPos + Vec3{0, 1.0f, 0}, player.dodgeDir, 0.0f, 0});
    }

    void updatePlayerFsm(float dt, const Vec3& playerPos, float& playerYawDeg, const PlayerCombatInput& input) {
        player.hitFlashTimer = std::max(0.0f, player.hitFlashTimer - dt);
        player.comboBannerPulse = std::max(0.0f, player.comboBannerPulse - dt * 3.5f);
        player.cdImmobilize = std::max(0.0f, player.cdImmobilize - dt);
        player.cdRockSolid  = std::max(0.0f, player.cdRockSolid - dt);
        player.cdCloudStep  = std::max(0.0f, player.cdCloudStep - dt);
        player.rockSolidTimer = std::max(0.0f, player.rockSolidTimer - dt);
        player.cloudStepTimer = std::max(0.0f, player.cloudStepTimer - dt);
        if (player.cloudStepTimer <= 0.0f) player.cloudUnveilReady = false;

        if (player.comboResetTimer > 0.0f) {
            player.comboResetTimer -= dt;
            if (player.comboResetTimer <= 0.0f) player.comboCount = 0;
        }

        // Gentle mana regen so spells are fun & frequent
        player.mana = std::min(player.maxMana, player.mana + 3.2f * dt);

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

        if (player.hitstopTimer > 0.0f) {
            player.hitstopTimer = std::max(0.0f, player.hitstopTimer - dt);
            player.combatVelocity = {};
            return;
        }

        player.invincibleTimer = std::max(0.0f, player.invincibleTimer - dt);
        player.perfectDodgeWindowTimer = std::max(0.0f, player.perfectDodgeWindowTimer - dt);
        player.parryWindowTimer = std::max(0.0f, player.parryWindowTimer - dt);
        player.staminaRegenDelay = std::max(0.0f, player.staminaRegenDelay - dt);

        if (player.staminaRegenDelay <= 0.0f && !player.isAttacking() && player.state != CombatState::Dodge) {
            const float rate = (player.state == CombatState::Block) ? 10.0f : 36.0f;
            player.stamina = std::min(player.maxStamina, player.stamina + rate * dt);
        }
        if (player.state != CombatState::HitStun && player.state != CombatState::Staggered) {
            player.poise = std::min(player.maxPoise, player.poise + 24.0f * dt);
        }

        player.stateTimer += dt;
        player.combatVelocity = {};
        player.currentBlade.active = false;

        if (player.state == CombatState::Dead) {
            if (player.stateTimer >= 2.8f) player.resetFull();
            player.prevBlockHeld = input.blockHeld;
            return;
        }

        if (player.state == CombatState::RockSolid) {
            if (player.stateTimer >= 0.85f || player.rockSolidTimer <= 0.0f) {
                player.state = CombatState::Idle;
                player.stateTimer = 0.0f;
            }
            player.prevBlockHeld = input.blockHeld;
            return;
        }

        if (const auto* def = moveDefForState(player.state, player.stance)) {
            if (player.stateTimer < def->activeEndSec) {
                const float yr = radians(playerYawDeg);
                const float factor = 1.0f - (player.stateTimer / std::max(0.01f, def->activeEndSec));
                player.combatVelocity = Vec3{std::sin(yr), 0.0f, std::cos(yr)} * (def->lungeSpeed * factor);
            }

            if (player.stateTimer >= def->startupSec && player.stateTimer <= def->activeEndSec) {
                const float phase = (player.stateTimer - def->startupSec) / std::max(0.01f, def->activeEndSec - def->startupSec);
                Vec4 col = def->trailColor;
                if (player.state == CombatState::AttackHeavy && player.activeHeavyOrbs > 0) {
                    const float boost = 1.0f + 0.35f * static_cast<float>(player.activeHeavyOrbs);
                    col = {col.x * boost, col.y * boost, col.z * boost, col.w};
                }
                player.currentBlade = computeBladeArc(
                    playerPos, playerYawDeg, phase,
                    def->swingStartDeg, def->swingEndDeg,
                    def->swingHeight, def->bladeLength, col
                );
            }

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
                    else if (player.state == CombatState::AttackLight3) next = CombatState::AttackLight4;
                    else if (player.state == CombatState::AttackLight4) next = CombatState::AttackLight5;
                    startMove(next, playerPos, playerYawDeg, input.moveDir);
                    player.prevBlockHeld = input.blockHeld;
                    return;
                }
            }

            if (player.stateTimer >= def->totalSec) {
                player.state = CombatState::Idle;
                player.stateTimer = 0.0f;
                player.seeThroughActive = false;
                player.activeHeavyOrbs = 0;
            }
            player.prevBlockHeld = input.blockHeld;
            return;
        }

        if (player.state == CombatState::Dodge) {
            constexpr float kDodgeDuration = 0.42f;
            const float t = std::clamp(player.stateTimer / kDodgeDuration, 0.0f, 1.0f);
            const float speed = 14.2f * (1.0f - t * 0.72f);
            player.combatVelocity = player.dodgeDir * speed;
            if (player.stateTimer >= 0.30f && player.bufferedAction == BufferedAction::LightAttack) {
                startMove(CombatState::AttackLight1, playerPos, playerYawDeg, input.moveDir);
            } else if (player.stateTimer >= 0.30f && player.bufferedAction == BufferedAction::HeavyAttack) {
                startMove(CombatState::AttackHeavy, playerPos, playerYawDeg, input.moveDir);
            } else if (player.stateTimer >= kDodgeDuration) {
                player.state = CombatState::Idle;
                player.stateTimer = 0.0f;
            }
            player.prevBlockHeld = input.blockHeld;
            return;
        }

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
        const auto* def = moveDefForState(player.state, player.stance);
        if (!def) return;

        const float yawR = radians(playerYawDeg);
        const Vec3 fwd{std::sin(yawR), 0.0f, std::cos(yawR)};
        const float minDot = std::cos(radians(def->arcHalfDeg));

        for (auto& e : enemies) {
            if (!e.isAlive()) continue;
            if (std::find(player.hitIdsThisSwing.begin(), player.hitIdsThisSwing.end(), e.id) != player.hitIdsThisSwing.end()) {
                continue;
            }

            const Vec3 toEnemy = e.position - playerPos;
            const Vec3 horiz{toEnemy.x, 0.0f, toEnemy.z};
            const float dist = length(horiz);
            if (std::abs(toEnemy.y) > 2.6f) continue;

            const Vec3 enemyCenter = e.position + Vec3{0.0f, e.height * 0.56f, 0.0f};
            const Vec3 ab = player.currentBlade.tip - player.currentBlade.base;
            const float abLenSq = std::max(1e-5f, dot(ab, ab));
            const float projT = std::clamp(dot(enemyCenter - player.currentBlade.base, ab) / abLenSq, 0.0f, 1.0f);
            const Vec3 closest = player.currentBlade.base + ab * projT;
            const float bladeDist = length(enemyCenter - closest);

            const bool inArc = (dist <= def->hitRange + e.radius) &&
                               (def->arcHalfDeg >= 179.0f || dist < 0.85f || dot(horiz * (1.0f / std::max(1e-4f, dist)), fwd) >= minDot);
            const bool bladeTouch = bladeDist <= (def->hitRadius + e.radius);
            if (!inArc && !bladeTouch) continue;

            player.hitIdsThisSwing.push_back(e.id);
            ++player.comboCount;
            player.comboResetTimer = 3.5f;
            player.comboBannerPulse = 1.0f;

            // Charge Focus Points on light hits
            if (!def->isHeavy) {
                player.addFocus(22.0f);
            }

            // Compute Wukong damage multipliers: Focus Orbs + Cloud Step Unveiling + See-Through + Immobilize Shatter + Stagger Crit!
            float focusMult = 1.0f;
            if (player.state == CombatState::AttackHeavy && player.activeHeavyOrbs > 0) {
                static constexpr std::array<float, 4> kOrbMult{1.0f, 1.55f, 2.20f, 3.00f};
                focusMult = kOrbMult[std::clamp(player.activeHeavyOrbs, 0, 3)];
            }
            const bool isUnveil = player.cloudUnveilReady;
            if (isUnveil) {
                player.cloudUnveilReady = false;
                player.cloudStepTimer = 0.0f;
            }
            const bool isShatter = e.isImmobilized() && def->isHeavy;
            if (isShatter) e.immobilizeTimer = 0.0f;

            const bool isStaggerCrit = (e.aiState == EnemyAiState::Staggered);
            const float comboMult = 1.0f + std::min(0.65f, static_cast<float>(player.comboCount - 1) * 0.07f);
            const float finalDmg = def->damage * comboMult * focusMult
                                 * (isStaggerCrit ? 1.75f : 1.0f)
                                 * (isUnveil ? 2.1f : 1.0f)
                                 * (player.seeThroughActive ? 1.6f : 1.0f)
                                 * (isShatter ? 1.45f : 1.0f);
            const float finalPoise = def->poiseDamage * focusMult * (isShatter ? 1.8f : 1.0f);

            e.hp = std::max(0.0f, e.hp - finalDmg);
            e.poise = std::max(0.0f, e.poise - finalPoise);
            e.hitFlashTimer = 0.24f;

            // Boss Phase 2 Transition at 50% HP!
            if (e.isBoss && e.bossPhase == 1 && e.hp > 0.0f && e.hp <= e.maxHp * 0.50f) {
                e.bossPhase = 2;
                e.poise = e.maxPoise;
                e.attackDamage *= 1.25f;
                e.windupDuration = 0.50f;
                cameraJuice.addTrauma(0.88f);
                cameraJuice.addChromaticPulse(0.010f);
                triggerCallout("二阶段 · 狂暴！", {1.0f, 0.28f, 0.20f, 1.0f}, 2.0f);
                frameEvents.push_back({CombatEventKind::BossPhase2, e.position + Vec3{0, 1.2f, 0}, {0, 1, 0}, 0.0f, e.id});
            }

            const float stopSec = def->hitstopSec * cameraJuice.hitstopScale *
                ((isStaggerCrit || isUnveil || player.activeHeavyOrbs >= 2) ? 1.38f : 1.0f);
            player.hitstopTimer = std::max(player.hitstopTimer, stopSec);
            e.hitstopTimer = std::max(e.hitstopTimer, stopSec);

            cameraJuice.addTrauma(def->shakeTrauma * ((isStaggerCrit || player.activeHeavyOrbs >= 2) ? 1.35f : 1.0f));
            cameraJuice.addFovKick(def->fovKickDeg * (player.activeHeavyOrbs >= 2 ? 1.35f : 1.0f));
            if (def->isHeavy || isStaggerCrit) {
                cameraJuice.addChromaticPulse(0.0045f);
            }

            const Vec3 kbDir = (dist > 0.05f) ? normalize(horiz) : fwd;
            e.knockbackVelocity = kbDir * (def->knockbackSpeed * (e.isBoss ? 0.52f : 1.0f) * (isStaggerCrit ? 1.35f : 1.0f));
            const Vec3 impactPos = enemyCenter - kbDir * (e.radius * 0.5f);

            if (e.hp <= 0.0f) {
                e.aiState = EnemyAiState::Dead;
                e.stateTimer = 0.0f;
                e.hasAttackToken = false;
                e.currentBlade.active = false;
                if (e.isBoss) {
                    triggerSlowMo(0.22f, 0.85f);
                    triggerCallout("强敌已降伏！", {1.0f, 0.88f, 0.30f, 1.0f}, 3.2f);
                }
                spawnDamageText(impactPos + Vec3{0, 0.7f, 0}, std::format("-{:.0f} 击杀！", finalDmg), {1.0f, 0.32f, 0.22f, 1.0f}, true);
                frameEvents.push_back({CombatEventKind::EnemyDefeated, impactPos, kbDir, finalDmg, e.id});
            } else if (e.poise <= 0.0f) {
                e.aiState = EnemyAiState::Staggered;
                e.stateTimer = 0.0f;
                e.poise = e.maxPoise;
                e.hasAttackToken = false;
                e.currentBlade.active = false;
                spawnDamageText(impactPos + Vec3{0, 0.7f, 0}, std::format("破防！-{:.0f}", finalDmg), {0.35f, 0.88f, 1.0f, 1.0f}, true);
                frameEvents.push_back({CombatEventKind::HitCrit, impactPos, kbDir, finalDmg, e.id});
            } else {
                if (!e.isImmobilized() && (e.aiState != EnemyAiState::Windup || def->isHeavy)) {
                    e.aiState = EnemyAiState::HitStun;
                    e.stateTimer = 0.0f;
                    e.hasAttackToken = false;
                    e.currentBlade.active = false;
                }
                const bool critStyle = isStaggerCrit || isUnveil || isShatter || def->isHeavy || player.seeThroughActive;
                std::string label = isShatter ? std::format("碎定 -{:.0f}！", finalDmg)
                                  : isUnveil  ? std::format("破隐暴击 -{:.0f}！", finalDmg)
                                  : isStaggerCrit ? std::format("破防处决 -{:.0f}！", finalDmg)
                                  : std::format("-{:.0f}", finalDmg);
                spawnDamageText(
                    impactPos + Vec3{0, 0.55f, 0},
                    std::move(label),
                    critStyle ? Vec4{1.0f, 0.58f, 0.18f, 1.0f} : Vec4{1.0f, 0.94f, 0.55f, 1.0f},
                    critStyle
                );
                frameEvents.push_back({
                    critStyle ? CombatEventKind::HitHeavy : CombatEventKind::HitLight,
                    impactPos, kbDir, finalDmg, e.id
                });
            }
        }
    }

    void groundEnemy(
        EnemyActor& e,
        float dt,
        const CollisionWorld* collision,
        const GroundHeightSampler& groundSampler
    ) {
        if (!groundSampler && (!collision || collision->triangleCount() == 0)) {
            return; // No world geometry supplied (e.g. flat headless unit tests)
        }
        const float probeTopY = e.position.y + 1.35f;
        std::optional<float> groundY;
        if (groundSampler) {
            groundY = groundSampler(e.position.x, e.position.z, probeTopY);
        }
        if (!groundY && collision && collision->triangleCount() > 0) {
            const auto g = collision->sampleGroundHeight(e.position.x, e.position.z, probeTopY, 60.0f);
            if (g.hit) groundY = g.y;
        }

        if (groundY) {
            const float gy = *groundY;
            if (e.grounded && e.position.y >= gy - 1.35f && e.position.y <= gy + 1.10f) {
                e.position.y = gy;
                e.verticalVelocity = 0.0f;
                e.grounded = true;
            } else if (e.position.y > gy + 0.02f) {
                e.verticalVelocity = std::max(-35.0f, e.verticalVelocity - 22.0f * dt);
                e.position.y += e.verticalVelocity * dt;
                if (e.position.y <= gy) {
                    e.position.y = gy;
                    e.verticalVelocity = 0.0f;
                    e.grounded = true;
                } else {
                    e.grounded = false;
                }
            } else {
                e.position.y = gy;
                e.verticalVelocity = 0.0f;
                e.grounded = true;
            }
        } else {
            e.verticalVelocity = std::max(-35.0f, e.verticalVelocity - 22.0f * dt);
            e.position.y = std::max(-40.0f, e.position.y + e.verticalVelocity * dt);
            e.grounded = (e.position.y <= -40.0f);
            if (e.grounded) e.verticalVelocity = 0.0f;
        }
    }

    void updateEnemies(
        float dt,
        const Vec3& playerPos,
        float playerYawDeg,
        const CollisionWorld* collision,
        const GroundHeightSampler& groundSampler
    ) {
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
                groundEnemy(e, dt, collision, groundSampler);
                continue;
            }
            if (e.immobilizeTimer > 0.0f) {
                e.immobilizeTimer = std::max(0.0f, e.immobilizeTimer - dt);
                groundEnemy(e, dt, collision, groundSampler);
                continue; // Frozen solid in golden runes!
            }
            if (e.hitstopTimer > 0.0f) {
                e.hitstopTimer = std::max(0.0f, e.hitstopTimer - dt);
                groundEnemy(e, dt, collision, groundSampler);
                continue;
            }

            e.stateTimer += dt;
            e.attackCooldown = std::max(0.0f, e.attackCooldown - dt);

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

            Vec3 sep{};
            for (std::size_t j = 0; j < enemies.size(); ++j) {
                if (j == idx || !enemies[j].isAlive()) continue;
                const Vec3 d = e.position - enemies[j].position;
                const Vec3 dh{d.x, 0.0f, d.z};
                const float dl = length(dh);
                const float minSep = e.radius + enemies[j].radius + 0.75f;
                if (dl > 1e-3f && dl < minSep) {
                    sep += dh * ((minSep - dl) / dl) * 2.6f;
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
                const float engageDist = e.isBoss ? 24.0f : 18.0f;
                const float desiredDist = e.isBoss ? 3.8f : 3.2f;
                switch (e.aiState) {
                    case EnemyAiState::Idle:
                        if (distToP < engageDist) {
                            e.aiState = EnemyAiState::Chase;
                            e.stateTimer = 0.0f;
                        }
                        break;

                    case EnemyAiState::Chase:
                        facePlayer();
                        if (distToP > desiredDist) {
                            const float chaseSpd = (e.isBoss && e.bossPhase == 2) ? 5.2f : 3.9f;
                            moveDelta += (dirToP * chaseSpd + sep) * dt;
                        } else {
                            e.aiState = EnemyAiState::Strafe;
                            e.stateTimer = 0.0f;
                        }
                        break;

                    case EnemyAiState::Strafe:
                        facePlayer();
                        if (distToP > desiredDist + 2.2f) {
                            e.aiState = EnemyAiState::Chase;
                            e.stateTimer = 0.0f;
                            break;
                        }
                        {
                            const Vec3 tangent{-dirToP.z * e.strafeSign, 0.0f, dirToP.x * e.strafeSign};
                            const float radialPush = (distToP < desiredDist - 0.9f) ? -1.4f : ((distToP > desiredDist + 0.5f) ? 1.4f : 0.0f);
                            moveDelta += (tangent * 2.0f + dirToP * radialPush + sep) * dt;
                        }
                        if (e.attackCooldown <= 0.0f && distToP <= desiredDist + 0.8f && activeTokens < maxAttackTokens) {
                            e.hasAttackToken = true;
                            ++activeTokens;
                            e.aiState = EnemyAiState::Windup;
                            e.stateTimer = 0.0f;
                            e.hitPlayerThisSwing = false;
                            e.attackIsAoe = e.isBoss && e.bossPhase == 2 && ((static_cast<int>(e.hp) % 2) == 0);
                            frameEvents.push_back({
                                CombatEventKind::EnemyWindup,
                                e.position + Vec3{0.0f, e.height * 0.82f, 0.0f},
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
                        const float dur = e.attackIsAoe ? 0.34f : 0.28f;
                        const float phase = std::clamp(e.stateTimer / dur, 0.0f, 1.0f);
                        const float yr = radians(e.yawDeg);
                        const Vec3 efwd{std::sin(yr), 0.0f, std::cos(yr)};
                        moveDelta += efwd * ((e.isBoss ? 5.6f : 4.2f) * (1.0f - phase) * dt);

                        const float startDeg = e.attackIsAoe ? -180.0f : -85.0f;
                        const float endDeg   = e.attackIsAoe ?  180.0f :  85.0f;
                        e.currentBlade = computeBladeArc(
                            e.position, e.yawDeg, phase,
                            startDeg, endDeg, e.height * 0.62f,
                            e.isBoss ? 2.45f : 1.75f,
                            e.bossPhase == 2 ? Vec4{5.2f, 0.45f, 0.18f, 1.0f} : Vec4{3.8f, 0.35f, 0.22f, 0.95f}
                        );

                        if (!e.hitPlayerThisSwing && phase >= 0.15f && phase <= 0.85f) {
                            const float reach = e.isBoss ? (e.attackIsAoe ? 4.2f : 3.3f) : 2.65f;
                            const bool arcOk = e.attackIsAoe || dot(dirToP, efwd) >= 0.25f;
                            if (distToP <= reach && arcOk && std::abs(toPlayer.y) < 2.1f) {
                                e.hitPlayerThisSwing = true;
                                resolveEnemyHitOnPlayer(e, playerPos, playerYawDeg, dirToP);
                            }
                        }

                        if (e.stateTimer >= dur) {
                            e.aiState = EnemyAiState::Recover;
                            e.stateTimer = 0.0f;
                            e.hasAttackToken = false;
                        }
                        break;
                    }

                    case EnemyAiState::Recover:
                        facePlayer();
                        if (e.stateTimer >= (e.bossPhase == 2 ? 0.56f : 0.72f)) {
                            e.attackCooldown = (e.bossPhase == 2) ? 0.92f : 1.25f;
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
                e.position = collision->resolveHorizontalWalls(e.position, e.radius, 0.70f, e.height);
            }
            groundEnemy(e, dt, collision, groundSampler);
        }
    }

    void resolveEnemyHitOnPlayer(EnemyActor& attacker, const Vec3& playerPos, float playerYawDeg, const Vec3& dirToPlayer) {
        const Vec3 hitSpot = playerPos + Vec3{0.0f, 1.2f, 0.0f};

        // 1. Rock Solid (铜头铁臂) -> Deflects ANY blow + massive posture break!
        if (player.isRockSolidActive()) {
            player.rockSolidTimer = 0.0f;
            player.state = CombatState::ParrySuccess;
            player.stateTimer = 0.0f;
            player.addFocus(60.0f);
            player.stamina = std::min(player.maxStamina, player.stamina + 35.0f);
            player.hitstopTimer = 0.13f * cameraJuice.hitstopScale;

            attacker.aiState = EnemyAiState::Staggered;
            attacker.stateTimer = 0.0f;
            attacker.hasAttackToken = false;
            attacker.hitstopTimer = 0.13f * cameraJuice.hitstopScale;
            attacker.knockbackVelocity = (dirToPlayer * -1.0f) * 8.2f;
            attacker.poise = 0.0f;

            cameraJuice.addTrauma(0.78f);
            cameraJuice.addFovKick(5.2f);
            cameraJuice.addChromaticPulse(0.008f);
            triggerCallout("铜头弹反！", {1.0f, 0.86f, 0.22f, 1.0f}, 1.25f);
            spawnDamageText(hitSpot + Vec3{0, 0.65f, 0}, "铜头弹反！+60棍势", {1.0f, 0.88f, 0.25f, 1.0f}, true);
            frameEvents.push_back({CombatEventKind::Parry, hitSpot, dirToPlayer * -1.0f, 0.0f, attacker.id});
            return;
        }

        // 2. Dodge I-Frames -> Trigger Perfect Dodge Slow-Mo!
        if (player.isInvincible()) {
            if (player.perfectDodgeWindowTimer > 0.0f) {
                triggerPerfectDodge(playerPos);
            } else {
                spawnDamageText(hitSpot + Vec3{0, 0.5f, 0}, "闪避！", {0.42f, 0.95f, 1.0f, 1.0f}, false);
            }
            return;
        }

        // 3. Perfect Parry Window -> Sekiro-style Deflect + Attacker Stagger!
        if (player.isPerfectParryActive()) {
            player.state = CombatState::ParrySuccess;
            player.stateTimer = 0.0f;
            player.addFocus(45.0f);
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
            cameraJuice.addChromaticPulse(0.006f);
            triggerCallout("完美弹反！", {1.0f, 0.88f, 0.28f, 1.0f}, 1.05f);
            spawnDamageText(hitSpot + Vec3{0, 0.65f, 0}, "完美弹反！", {1.0f, 0.88f, 0.25f, 1.0f}, true);
            frameEvents.push_back({CombatEventKind::Parry, hitSpot, dirToPlayer * -1.0f, 0.0f, attacker.id});
            return;
        }

        // 4. Regular Block -> Absorbs ~82% HP damage at Stamina cost
        if (player.state == CombatState::Block && player.stamina >= 15.0f) {
            player.stamina = std::max(0.0f, player.stamina - 20.0f);
            player.staminaRegenDelay = 0.7f;
            const float chip = player.godMode ? 0.0f : attacker.attackDamage * 0.18f;
            player.hp = std::max(1.0f, player.hp - chip);
            player.hitstopTimer = 0.045f * cameraJuice.hitstopScale;
            cameraJuice.addTrauma(0.30f);
            spawnDamageText(hitSpot + Vec3{0, 0.5f, 0}, "格挡", {0.72f, 0.86f, 1.0f, 1.0f}, false);
            frameEvents.push_back({CombatEventKind::Block, hitSpot, dirToPlayer, chip, attacker.id});
            return;
        }

        // 5. Clean Hit on Player
        const float dmg = player.godMode ? 0.0f : attacker.attackDamage;
        player.hp = std::max(0.0f, player.hp - dmg);
        player.poise = std::max(0.0f, player.poise - 45.0f);
        player.hitFlashTimer = 0.30f;
        player.hitstopTimer = 0.06f * cameraJuice.hitstopScale;
        player.comboCount = 0;
        cameraJuice.addTrauma(0.55f);
        cameraJuice.addChromaticPulse(0.005f);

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
