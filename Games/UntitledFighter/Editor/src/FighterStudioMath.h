// Pure kernel-parity geometry & frame-phase math for FighterStudioPanel and its
// headless tests (no ImGui, no Engine, no CseKernel link dependency).
#pragma once

#include "cse/data/CharacterData.h"
#include "cse/data/MatchBuilder.h"

#include <algorithm>
#include <cstdint>

namespace untitledfighter::studio {

enum class FramePhase : std::uint8_t { Startup, Active, Recovery };

struct SubBox {
    std::int32_t x0 = 0;
    std::int32_t y0 = 0;
    std::int32_t x1 = 0;
    std::int32_t y1 = 0;

    constexpr bool IsEmpty() const { return x1 <= x0 || y1 <= y0; }
};

struct FrameBoxSnapshot {
    FramePhase phase              = FramePhase::Startup;
    bool       hitboxActive       = false;
    bool       hasHitboxGeometry  = false;
    bool       inCancelWindow     = false;
    bool       isInvincible       = false;
    bool       wouldConnect       = false;
    std::int32_t gapSub           = 0; // defender body edge minus attacker body edge

    SubBox attackerPushbox{};
    SubBox attackerHurtbox{};
    SubBox attackerHitbox{};      // always populated when reachSub >= 0 so ghost preview works
    SubBox defenderPushbox{};
    SubBox defenderHurtbox{};
};

inline constexpr std::int32_t kSubPerPx = cse::kernel::kSubUnitsPerPixel;

inline float SubToWorldPx(std::int32_t sub) {
    return static_cast<float>(sub) / static_cast<float>(kSubPerPx);
}

inline std::int32_t MoveTotalFrames(const cse::data::Move& m) {
    const std::int32_t s = m.startup  > 0 ? m.startup  : 0;
    const std::int32_t a = m.active   > 0 ? m.active   : 0;
    const std::int32_t r = m.recovery > 0 ? m.recovery : 0;
    return std::max<std::int32_t>(1, s + a + r);
}

inline std::int32_t MoveOnHitAdvantage(const cse::data::Move& m) {
    const std::int32_t recAfterContact =
        std::max<std::int32_t>(1, m.active) + std::max<std::int32_t>(0, m.recovery) - 1;
    return m.hitstun - recAfterContact;
}

inline std::int32_t MoveOnBlockAdvantage(const cse::data::Move& m) {
    const std::int32_t recAfterContact =
        std::max<std::int32_t>(1, m.active) + std::max<std::int32_t>(0, m.recovery) - 1;
    return m.blockstunTicks - recAfterContact;
}

inline FramePhase ClassifyFrame(const cse::data::Move& m, std::int32_t frame0) {
    const std::int32_t s = m.startup > 0 ? m.startup : 0;
    const std::int32_t a = m.active  > 0 ? m.active  : 0;
    if (frame0 < s) return FramePhase::Startup;
    if (frame0 < s + a) return FramePhase::Active;
    return FramePhase::Recovery;
}

inline bool BoxesOverlap(const SubBox& a, const SubBox& b) {
    if (a.IsEmpty() || b.IsEmpty()) return false;
    return a.x0 < b.x1 && b.x0 < a.x1 && a.y0 < b.y1 && b.y0 < a.y1;
}

inline SubBox PlaceLocalBox(const SubBox& local, std::int32_t posXSub, std::int32_t posYSub, int facing) {
    if (facing >= 0) {
        return SubBox{ posXSub + local.x0, posYSub + local.y0,
                       posXSub + local.x1, posYSub + local.y1 };
    }
    return SubBox{ posXSub - local.x1, posYSub + local.y0,
                   posXSub - local.x0, posYSub + local.y1 };
}

// Evaluates exact kernel-matching 2D/3D boxes for (character, move, 0-based frame)
// using MatchBuilder's exact default body dimensions & reach formula:
//   hurtbox  = [-halfWidth, 0, +halfWidth, height)
//   hitbox   = [+halfWidth, 0, +halfWidth + reachSub + 1, height)
//   gap      = (defX - halfWidth) - (atkX + halfWidth)
// Guarantees contact iff gap <= reachSub (exact MatchBuilder contract).
inline FrameBoxSnapshot EvaluateFrameBoxes(
    const cse::data::CharacterData& character,
    const cse::data::Move& move,
    std::int32_t frame0,
    std::int32_t attackerXSub,
    std::int32_t defenderXSub,
    bool defenderCrouching = false,
    std::int32_t bodyHalfWidthSub = cse::data::kDefaultBodyHalfWidthSub,
    std::int32_t bodyHeightSub    = cse::data::kDefaultBodyHeightSub)
{
    FrameBoxSnapshot snap{};
    snap.phase = ClassifyFrame(move, frame0);
    snap.hitboxActive = (snap.phase == FramePhase::Active) &&
                        (move.reachSub != cse::data::kNoReach) &&
                        (move.reachSub >= 0);

    const std::int32_t tick1 = frame0 + 1;
    if (move.hasCancelWindow && tick1 >= move.cancelWindowOpen && tick1 <= move.cancelWindowClose) {
        snap.inCancelWindow = true;
    }
    for (const cse::data::InvincibilityWindow& w : move.invincibility) {
        if (tick1 >= w.fromTick && tick1 < w.fromTick + w.ticks) {
            snap.isInvincible = true;
            break;
        }
    }

    const int atkFacing = (defenderXSub >= attackerXSub) ? +1 : -1;
    const int defFacing = -atkFacing;

    const SubBox standBody{ -bodyHalfWidthSub, 0, bodyHalfWidthSub, bodyHeightSub };
    const SubBox crouchBody{
        -bodyHalfWidthSub, 0, bodyHalfWidthSub,
        (character.crouchHeightSub > 0 && character.crouchHeightSub <= bodyHeightSub)
            ? character.crouchHeightSub
            : bodyHeightSub
    };

    SubBox atkLocalHurt = (move.stance == cse::data::Stance::Crouching) ? crouchBody : standBody;
    if (move.hasHurtboxOverride) {
        atkLocalHurt = SubBox{
            move.hurtboxOverride.x0, move.hurtboxOverride.y0,
            move.hurtboxOverride.x1, move.hurtboxOverride.y1
        };
    }

    const SubBox defLocalHurt = defenderCrouching ? crouchBody : standBody;

    snap.attackerPushbox = PlaceLocalBox(standBody,    attackerXSub, 0, atkFacing);
    snap.attackerHurtbox = PlaceLocalBox(atkLocalHurt, attackerXSub, 0, atkFacing);
    snap.defenderPushbox = PlaceLocalBox(standBody,    defenderXSub, 0, defFacing);
    snap.defenderHurtbox = PlaceLocalBox(defLocalHurt, defenderXSub, 0, defFacing);

    if (move.reachSub != cse::data::kNoReach && move.reachSub >= 0) {
        snap.hasHitboxGeometry = true;
        const SubBox localHit{
            bodyHalfWidthSub, 0,
            bodyHalfWidthSub + move.reachSub + 1, bodyHeightSub
        };
        snap.attackerHitbox = PlaceLocalBox(localHit, attackerXSub, 0, atkFacing);
    }

    const std::int32_t centerDist = (defenderXSub >= attackerXSub)
        ? (defenderXSub - attackerXSub)
        : (attackerXSub - defenderXSub);
    snap.gapSub = centerDist - 2 * bodyHalfWidthSub;
    snap.wouldConnect = snap.hasHitboxGeometry && BoxesOverlap(snap.attackerHitbox, snap.defenderHurtbox);
    return snap;
}

} // namespace untitledfighter::studio
