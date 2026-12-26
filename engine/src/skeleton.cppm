export module vge:skeleton;

import std;
import :math;

export namespace vge {

using SkeletonId = std::uint32_t;
inline constexpr SkeletonId kInvalidSkeletonId = std::numeric_limits<std::uint32_t>::max();

enum class SkinningMode : std::uint8_t {
    GltfInverseBind, // outPalette[j] = global[skinJoints[j]] * inverseBindMatrices[j]
    WowPivot,        // local[i] = T(pivot) * T(t) * R(r) * S(s) * T(-pivot); outPalette[i] = global[i]
};

struct Bone {
    std::string name;
    std::int32_t parentIndex = -1;
    Vec3 pivot{0.0f, 0.0f, 0.0f};
    Vec3 restTranslation{0.0f, 0.0f, 0.0f};
    Quat restRotation = Quat::identity();
    Vec3 restScale{1.0f, 1.0f, 1.0f};
    bool hasRestMatrix = false;
    Mat4 restMatrix = Mat4::identity();
    Mat4 inverseBindMatrix = Mat4::identity();
};

template <typename T>
struct Keyframe {
    float timeSec = 0.0f;
    T value{};
};

struct BoneTrack {
    std::vector<Keyframe<Vec3>> translations;
    std::vector<Keyframe<Quat>> rotations;
    std::vector<Keyframe<Vec3>> scales;

    bool empty() const noexcept {
        return translations.empty() && rotations.empty() && scales.empty();
    }
};

struct AnimationClip {
    std::string name = "Unnamed";
    std::uint32_t wowAnimId = 0;
    std::uint32_t wowSubAnimId = 0;
    float durationSec = 1.0f;
    std::vector<BoneTrack> tracks; // Indexed by node index in Skeleton::bones
};

struct Skeleton {
    std::string name;
    SkinningMode mode = SkinningMode::GltfInverseBind;
    std::vector<Bone> bones; // Full hierarchy (includes non-joint ancestor pivot nodes like wow.export bone_*_p)
    std::vector<std::uint32_t> skinJoints;     // For GltfInverseBind: maps shader joint index -> index in `bones`
    std::vector<Mat4> inverseBindMatrices;     // Parallel to `skinJoints`
    std::vector<AnimationClip> clips;

    std::size_t boneCount() const noexcept {
        return (mode == SkinningMode::GltfInverseBind && !skinJoints.empty())
            ? skinJoints.size()
            : bones.size();
    }
    std::size_t nodeCount() const noexcept { return bones.size(); }
    std::size_t clipCount() const noexcept { return clips.size(); }

    // Finds a natural idle/Stand animation clip index (or 0 if none found)
    std::uint32_t findDefaultStandClip() const noexcept {
        if (clips.empty()) return 0;
        std::optional<std::uint32_t> fallbackStand;
        for (std::uint32_t i = 0; i < static_cast<std::uint32_t>(clips.size()); ++i) {
            const auto& n = clips[i].name;
            if (n.starts_with("Stand (ID 0") || n.starts_with("Stand [0]")) {
                return i;
            }
            if (!fallbackStand && (n == "Stand" || n.starts_with("Stand ") || n.starts_with("Stand["))) {
                fallbackStand = i;
            }
        }
        return fallbackStand.value_or(0u);
    }

    std::optional<std::uint32_t> findClipByName(std::string_view name) const noexcept {
        for (std::uint32_t i = 0; i < static_cast<std::uint32_t>(clips.size()); ++i) {
            if (clips[i].name == name) return i;
        }
        for (std::uint32_t i = 0; i < static_cast<std::uint32_t>(clips.size()); ++i) {
            if (clips[i].name.starts_with(name)) return i;
        }
        return std::nullopt;
    }

    std::optional<std::uint32_t> findBoneIndex(std::string_view name) const noexcept {
        for (std::uint32_t i = 0; i < static_cast<std::uint32_t>(bones.size()); ++i) {
            if (bones[i].name == name) return i;
        }
        return std::nullopt;
    }

    // Smart lookup for right/left hand socket bone (works with WoW M2, wow.export, Mixamo, and custom rigs)
    std::uint32_t findHandBoneIndex(bool rightHand = true) const noexcept {
        if (bones.empty()) return 0;
        auto toLower = [](std::string_view sv) {
            std::string s(sv);
            for (char& ch : s) {
                if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
            }
            return s;
        };

        const std::vector<std::string_view> exactPriority = rightHand
            ? std::vector<std::string_view>{"att_handright", "handright", "righthand", "hand_r", "hand.r", "handr", "palmr", "weapon_r", "r_hand", "rhand", "right_wrist", "wrist_r", "rightarm", "arm_r"}
            : std::vector<std::string_view>{"att_handleft", "handleft", "lefthand", "hand_l", "hand.l", "handl", "palml", "weapon_l", "l_hand", "lhand", "left_wrist", "wrist_l", "leftarm", "arm_l"};

        for (std::string_view key : exactPriority) {
            for (std::uint32_t i = 0; i < static_cast<std::uint32_t>(bones.size()); ++i) {
                const std::string lower = toLower(bones[i].name);
                if (lower.find(key) != std::string::npos) {
                    // Prefer joint over *_p pivot node in wow.export rigs
                    if (lower.ends_with("_p") && i + 1 < static_cast<std::uint32_t>(bones.size())) {
                        const std::string nextLower = toLower(bones[i + 1].name);
                        if (nextLower == lower.substr(0, lower.size() - 2)) return i + 1;
                    }
                    return i;
                }
            }
        }
        // Fallback: pick any "hand" or "weapon" bone
        for (std::uint32_t i = 0; i < static_cast<std::uint32_t>(bones.size()); ++i) {
            const std::string lower = toLower(bones[i].name);
            if (lower.find("hand") != std::string::npos || lower.find("weapon") != std::string::npos) {
                return i;
            }
        }
        return static_cast<std::uint32_t>(std::min<std::size_t>(bones.size() - 1, bones.size() > 2 ? 2 : 0));
    }

    // Samples TRS for a single skeleton node at `timeSec` within `clipIndex`
    void sampleNodeTRS(
        std::size_t nodeIdx,
        std::size_t clipIndex,
        float timeSec,
        Vec3& outT,
        Quat& outR,
        Vec3& outS,
        bool& outAnimated
    ) const noexcept {
        const Bone& bone = bones[nodeIdx];
        outT = (mode == SkinningMode::WowPivot) ? Vec3{0.0f, 0.0f, 0.0f} : bone.restTranslation;
        outR = (mode == SkinningMode::WowPivot) ? Quat::identity() : bone.restRotation;
        outS = (mode == SkinningMode::WowPivot) ? Vec3{1.0f, 1.0f, 1.0f} : bone.restScale;
        outAnimated = false;

        if (clipIndex >= clips.size()) return;
        const auto& clip = clips[clipIndex];
        if (nodeIdx >= clip.tracks.size()) return;
        const auto& track = clip.tracks[nodeIdx];

        if (!track.translations.empty()) {
            outT = sampleVec3(track.translations, timeSec);
            outAnimated = true;
        }
        if (!track.rotations.empty()) {
            outR = sampleQuat(track.rotations, timeSec);
            outAnimated = true;
        }
        if (!track.scales.empty()) {
            outS = sampleVec3(track.scales, timeSec);
            outAnimated = true;
        }
    }

    // Evaluates bone skinning matrices with optional cross-fade blending between two clips
    void evaluatePalette(
        std::size_t currentClip,
        float currentTimeSec,
        std::size_t prevClip,
        float prevTimeSec,
        float blendWeight, // 0 = prevClip, 1 = currentClip
        std::vector<Mat4>& outPalette,
        std::vector<Mat4>* outGlobalMatrices = nullptr
    ) const {
        const std::size_t n = bones.size();
        if (n == 0) {
            outPalette.clear();
            return;
        }

        std::vector<Mat4> globals(n, Mat4::identity());
        std::vector<bool> computed(n, false);

        const bool doBlend = (blendWeight < 0.999f) && (prevClip < clips.size()) && (prevClip != currentClip);

        auto computeGlobal = [&](auto&& self, std::size_t idx) -> const Mat4& {
            if (computed[idx]) return globals[idx];

            Vec3 t, s;
            Quat r;
            bool animated = false;
            sampleNodeTRS(idx, currentClip, currentTimeSec, t, r, s, animated);

            if (doBlend) {
                Vec3 pt, ps;
                Quat pr;
                bool prevAnimated = false;
                sampleNodeTRS(idx, prevClip, prevTimeSec, pt, pr, ps, prevAnimated);
                if (animated || prevAnimated) {
                    t = lerp(pt, t, blendWeight);
                    r = Quat::slerp(pr, r, blendWeight);
                    s = lerp(ps, s, blendWeight);
                    animated = true;
                }
            }

            const Bone& bone = bones[idx];
            Mat4 local = Mat4::identity();
            if (mode == SkinningMode::WowPivot) {
                local = Mat4::translate(bone.pivot)
                      * Mat4::translate(t)
                      * Mat4::fromQuaternion(r)
                      * Mat4::scale(s)
                      * Mat4::translate(-bone.pivot);
            } else if (bone.hasRestMatrix && !animated) {
                local = bone.restMatrix;
            } else {
                local = Mat4::fromTRS(t, r, s);
            }

            if (bone.parentIndex >= 0 && static_cast<std::size_t>(bone.parentIndex) < n &&
                static_cast<std::size_t>(bone.parentIndex) != idx) {
                globals[idx] = self(self, static_cast<std::size_t>(bone.parentIndex)) * local;
            } else {
                globals[idx] = local;
            }
            computed[idx] = true;
            return globals[idx];
        };

        for (std::size_t i = 0; i < n; ++i) {
            (void)computeGlobal(computeGlobal, i);
        }

        if (outGlobalMatrices) {
            *outGlobalMatrices = globals;
        }

        if (mode == SkinningMode::GltfInverseBind && !skinJoints.empty()) {
            const std::size_t jCount = skinJoints.size();
            outPalette.resize(jCount);
            for (std::size_t j = 0; j < jCount; ++j) {
                const std::uint32_t nodeIdx = skinJoints[j];
                const Mat4& ibm = (j < inverseBindMatrices.size()) ? inverseBindMatrices[j] : Mat4::identity();
                outPalette[j] = (nodeIdx < n) ? (globals[nodeIdx] * ibm) : Mat4::identity();
            }
        } else {
            outPalette.resize(n);
            for (std::size_t i = 0; i < n; ++i) {
                outPalette[i] = (mode == SkinningMode::WowPivot) ? globals[i] : (globals[i] * bones[i].inverseBindMatrix);
            }
        }
    }

private:
    static Vec3 sampleVec3(std::span<const Keyframe<Vec3>> keys, float timeSec) noexcept {
        if (keys.size() == 1 || timeSec <= keys.front().timeSec) return keys.front().value;
        if (timeSec >= keys.back().timeSec) return keys.back().value;

        auto it = std::ranges::lower_bound(keys, timeSec, {}, &Keyframe<Vec3>::timeSec);
        if (it == keys.begin()) return it->value;
        const auto& k1 = *it;
        const auto& k0 = *(it - 1);
        const float span = std::max(1e-6f, k1.timeSec - k0.timeSec);
        const float t = std::clamp((timeSec - k0.timeSec) / span, 0.0f, 1.0f);
        // Smooth Hermite ease blended with linear for snappy yet fluid martial-arts motion
        const float smoothT = t * t * (3.0f - 2.0f * t);
        const float alpha = t * 0.35f + smoothT * 0.65f;
        return lerp(k0.value, k1.value, alpha);
    }

    static Quat sampleQuat(std::span<const Keyframe<Quat>> keys, float timeSec) noexcept {
        if (keys.size() == 1 || timeSec <= keys.front().timeSec) return keys.front().value;
        if (timeSec >= keys.back().timeSec) return keys.back().value;

        auto it = std::ranges::lower_bound(keys, timeSec, {}, &Keyframe<Quat>::timeSec);
        if (it == keys.begin()) return it->value;
        const auto& k1 = *it;
        const auto& k0 = *(it - 1);
        const float span = std::max(1e-6f, k1.timeSec - k0.timeSec);
        const float t = std::clamp((timeSec - k0.timeSec) / span, 0.0f, 1.0f);
        const float smoothT = t * t * (3.0f - 2.0f * t);
        const float alpha = t * 0.35f + smoothT * 0.65f;
        return Quat::slerp(k0.value, k1.value, alpha);
    }
};

// Official World of Warcraft AnimationData ID -> human-readable name mapping
inline std::string wowAnimationName(std::uint32_t animId, std::uint32_t subAnimId = 0) {
    std::string_view base = "Anim";
    switch (animId) {
        case 0:   base = "Stand"; break;
        case 1:   base = "Death"; break;
        case 2:   base = "Spell"; break;
        case 3:   base = "Stop"; break;
        case 4:   base = "Walk"; break;
        case 5:   base = "Run"; break;
        case 6:   base = "Dead"; break;
        case 7:   base = "Rise"; break;
        case 8:   base = "StandWound"; break;
        case 9:   base = "CombatWound"; break;
        case 10:  base = "CombatCritical"; break;
        case 11:  base = "ShuffleLeft"; break;
        case 12:  base = "ShuffleRight"; break;
        case 13:  base = "WalkBackwards"; break;
        case 14:  base = "Stun"; break;
        case 15:  base = "HandsClosed"; break;
        case 16:  base = "AttackUnarmed"; break;
        case 17:  base = "Attack1H"; break;
        case 18:  base = "Attack2H"; break;
        case 19:  base = "Attack2HL"; break;
        case 20:  base = "ParryUnarmed"; break;
        case 21:  base = "Parry1H"; break;
        case 22:  base = "Parry2H"; break;
        case 24:  base = "ShieldBlock"; break;
        case 25:  base = "ReadyUnarmed"; break;
        case 26:  base = "Ready1H"; break;
        case 27:  base = "Ready2H"; break;
        case 29:  base = "ReadyBow"; break;
        case 37:  base = "JumpStart"; break;
        case 38:  base = "Jump"; break;
        case 39:  base = "JumpEnd"; break;
        case 40:  base = "Fall"; break;
        case 41:  base = "SwimIdle"; break;
        case 42:  base = "Swim"; break;
        case 46:  base = "AttackBow"; break;
        case 51:  base = "ReadySpellDirected"; break;
        case 52:  base = "ReadySpellOmni"; break;
        case 53:  base = "SpellCastDirected"; break;
        case 54:  base = "SpellCastOmni"; break;
        case 55:  base = "BattleRoar"; break;
        case 60:  base = "EmoteTalk"; break;
        case 61:  base = "EmoteEat"; break;
        case 66:  base = "EmoteBow"; break;
        case 67:  base = "EmoteWave"; break;
        case 68:  base = "EmoteCheer"; break;
        case 69:  base = "EmoteDance"; break;
        case 70:  base = "EmoteLaugh"; break;
        case 74:  base = "EmoteRoar"; break;
        case 82:  base = "EmoteFlex"; break;
        case 91:  base = "Mount"; break;
        case 96:  base = "SitGroundDown"; break;
        case 97:  base = "SitGround"; break;
        case 109: base = "CombatAbility2HBig01"; break;
        case 113: base = "EmoteSalute"; break;
        case 119: base = "StealthStand"; break;
        case 120: base = "StealthWalk"; break;
        case 124: base = "ChannelCastDirected"; break;
        case 125: base = "ChannelCastOmni"; break;
        case 143: base = "Sprint"; break;
        default:  base = "Sequence"; break;
    }
    if (subAnimId > 0) {
        return std::format("{} #{} [{}]", base, subAnimId, animId);
    }
    return std::format("{} [{}]", base, animId);
}

// Official World of Warcraft Geoset Group (submeshId / 100) -> human-readable name
inline std::string_view wowGeosetGroupName(std::uint32_t submeshId) noexcept {
    if (submeshId == 0) return "00 Base Body";
    switch (submeshId / 100) {
        case 0:  return "00 Hair / Head";
        case 1:  return "01 Facial1 / Beard";
        case 2:  return "02 Facial2 / Mustache";
        case 3:  return "03 Facial3 / Sideburns";
        case 4:  return "04 Gloves / Bracers";
        case 5:  return "05 Boots";
        case 6:  return "06 Tail / Hair Accessory";
        case 7:  return "07 Ears";
        case 8:  return "08 Sleeves / Wristbands";
        case 9:  return "09 Kneepads / Legcuffs";
        case 10: return "10 Chest / Shirt";
        case 11: return "11 Pants / Skirt";
        case 12: return "12 Tabard";
        case 13: return "13 Trousers / Robe";
        case 14: return "14 Loincloth";
        case 15: return "15 Cloak / Cape";
        case 16: return "16 Facial Jewelry";
        case 17: return "17 Eyeglow";
        case 18: return "18 Belt";
        case 19: return "19 Bones / Tail";
        case 20: return "20 Toes / Feet";
        case 22: return "22 Torso";
        case 23: return "23 Hands";
        default: return "Other Geoset";
    }
}

} // namespace vge
