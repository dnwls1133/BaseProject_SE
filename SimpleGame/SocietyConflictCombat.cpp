#include "stdafx.h"
#include "WorldSociety.h"
#include "WorldSimulation.h"
#include "RandomLevelMap.h"
#include "Profiler.h"
#include <algorithm>
#include <cmath>

namespace
{
constexpr float LeapWindupFraction = .4f;
}

bool WorldSociety::AttackFootprint::IsDirectional() const
{
    return shape == AttackShape::Line || shape == AttackShape::Cone;
}

float WorldSociety::AttackFootprint::HalfWidthAt(float distance) const
{
    if (shape == AttackShape::Line)
    {
        return radius;
    }
    const float radialWidth = std::sqrt(std::max(0.f, range * range - distance * distance));
    return std::min(radialWidth, radius + distance * .4f);
}

Point WorldSociety::AttackFootprint::ToWorld(float distance, float lateral) const
{
    return {origin.x + forward.x * distance - forward.y * lateral,
            origin.y + forward.y * distance + forward.x * lateral};
}

bool WorldSociety::AttackFootprint::Contains(Point point) const
{
    if (!IsDirectional())
    {
        return std::hypot(point.x - center.x, point.y - center.y) <= radius;
    }
    const float x = point.x - origin.x, y = point.y - origin.y;
    const float depth = x * forward.x + y * forward.y;
    const float side = std::abs(y * forward.x - x * forward.y);
    return depth >= rear && depth <= range && side <= HalfWidthAt(depth);
}

bool WorldSociety::AttackFootprint::CanDamage(Point point, const RandomLevelMap& map) const
{
    return landed && Contains(point) && map.Visible(origin.x, origin.y, point.x, point.y);
}

WorldSociety::AttackFootprint WorldSociety::ConflictFootprint(const Npc& npc) const
{
    const auto* attack = FindConflictAttack(npc.attackPattern);
    if (!attack)
    {
        return {};
    }
    const float dx = npc.attackPoint.x - npc.attackOrigin.x;
    const float dy = npc.attackPoint.y - npc.attackOrigin.y;
    const float length = std::hypot(dx, dy);
    const Point forward = length > .001f ? Point{dx / length, dy / length}
                                        : Point{-std::sin(npc.yaw), -std::cos(npc.yaw)};
    const bool landed = npc.attackPattern != 4 ||
                        std::hypot(npc.x - npc.attackPoint.x, npc.y - npc.attackPoint.y) <=
                            Npc::LeapLandingTolerance;
    const bool magic = npc.attackPattern >= FirstMagicPattern;
    const Point center = attack->shape == AttackShape::Nova ? npc.attackOrigin : npc.attackPoint;
    AttackFootprint footprint{npc.attackOrigin, center, forward, attack->range, attack->radius,
                              magic ? 0.f : -.2f, attack->shape, landed};
    if (magic && footprint.IsDirectional())
    {
        footprint.center = footprint.ToWorld(footprint.range, 0);
    }
    return footprint;
}

bool WorldSociety::CanBeginConflictAttack(const Npc& npc, int pattern, Point goal,
                                         const RandomLevelMap& map) const
{
    const auto* attack = FindConflictAttack(pattern);
    return attack && std::hypot(goal.x - npc.x, goal.y - npc.y) <= attack->CastRange() &&
           map.Visible(npc.x, npc.y, goal.x, goal.y) &&
           (pattern != 4 || map.CanTravel(npc.x, npc.y, goal.x, goal.y));
}

int WorldSociety::ChooseConflictAttack(const Npc& npc, Point goal, const RandomLevelMap& map) const
{
    const int signature = npc.signatureAttack;
    const int cadence = npc.signatureStyle < .5f ? 3 : 4;
    const bool switchTechnique = npc.attackSequence % cadence == cadence - 1;
    if (npc.spellCount > 0)
    {
        if (switchTechnique && CanBeginConflictAttack(npc, npc.weaponAttack, goal, map))
        {
            return npc.weaponAttack;
        }
        // Rotate the spell slots independently of the scheduled weapon turns.
        const int spellTurn = npc.attackSequence - npc.attackSequence / cadence;
        for (int offset = 0; offset < npc.spellCount; ++offset)
        {
            const int pattern = npc.spellRoster[(spellTurn + offset) % npc.spellCount];
            if (CanBeginConflictAttack(npc, pattern, goal, map))
            {
                return pattern;
            }
        }
        return CanBeginConflictAttack(npc, npc.weaponAttack, goal, map) ? npc.weaponAttack
                                                                       : signature;
    }

    constexpr int alternatives[] = {1, 2, 1, 2, 1, 7, 1, 5};
    const int alternative =
        signature >= 0 && signature < FirstMagicPattern ? alternatives[signature] : 0;
    if ((switchTechnique || !CanBeginConflictAttack(npc, signature, goal, map)) &&
        CanBeginConflictAttack(npc, alternative, goal, map))
    {
        return alternative;
    }
    return signature;
}

void WorldSociety::BeginConflictAttack(Npc& npc, int pattern, Point goal)
{
    const auto* attack = FindConflictAttack(pattern);
    if (!attack)
    {
        return;
    }
    npc.attackPattern = pattern;
    npc.attackOrigin = {npc.x, npc.y};
    npc.attackPoint = goal;
    npc.attackDuration = npc.windup = attack->windup;
    npc.effectTime = 0;
    npc.lastAttack = AttackTechniqueName(npc, pattern) + " · 예고";
    if (std::hypot(goal.x - npc.x, goal.y - npc.y) > .001f)
    {
        npc.yaw = std::atan2(npc.x - goal.x, npc.y - goal.y);
        npc.facing = goal.x - goal.y < npc.x - npc.y ? -1.f : 1.f;
    }
    ++npc.attackSequence;
}

bool WorldSociety::AdvanceConflictAttack(Npc& npc, float dt, const RandomLevelMap& map) const
{
    const auto* attack = FindConflictAttack(npc.attackPattern);
    if (!attack)
    {
        npc.windup = 0;
        return false;
    }
    npc.windup = std::max(0.f, npc.windup - dt);
    if (npc.attackPattern == 4 && npc.windup < npc.attackDuration * LeapWindupFraction)
    {
        const float progress = 1 - npc.windup / (npc.attackDuration * LeapWindupFraction);
        const float x = npc.attackOrigin.x + (npc.attackPoint.x - npc.attackOrigin.x) * progress;
        const float y = npc.attackOrigin.y + (npc.attackPoint.y - npc.attackOrigin.y) * progress;
        if (map.CanTravel(npc.x, npc.y, x, y))
        {
            npc.phase += std::hypot(x - npc.x, y - npc.y) * 5;
            npc.x = x;
            npc.y = y;
        }
    }
    if (npc.windup > 0)
    {
        return false;
    }
    npc.strikeTime = .3f;
    npc.effectTime = Npc::AttackEffectSeconds;
    npc.cooldown = attack->cooldown;
    ++npc.attackAttempts;
    return true;
}

float WorldSociety::ConflictAttackDamage(const Npc& npc) const
{
    const auto* attack = FindConflictAttack(npc.attackPattern);
    const float proficiency = npc.attackPattern == npc.signatureAttack
                                  ? .96f + .12f * npc.signatureStyle
                                  : 1.f;
    return attack ? npc.attack * attack->damage * proficiency : 0.f;
}

bool WorldSociety::TickConflictActor(int index, float dt, WorldSimulation& world,
                                     const RandomLevelMap& map, Point player)
{
    if (!conflictEnabled)
    {
        return false;
    }
    PROFILE_SCOPE(ConflictCombat);
    auto& n = npcs[index];
    const bool hive = IsHive(index);
    if (n.windup > 0)
    {
        if (!AdvanceConflictAttack(n, dt, map))
        {
            return true;
        }
        int hits = 0;
        const float damage = ConflictAttackDamage(n);
        const auto footprint = ConflictFootprint(n);
        // A ranged spell's edge can extend beyond the caster's normal perception range.
        const float reach = n.attackPattern >= FirstMagicPattern
                                ? footprint.range + footprint.radius
                                : 0.f;
        for (int other : Nearby(n, reach))
        {
            if (!FactionsHostile(n.faction, npcs[other].faction) ||
                !footprint.CanDamage({npcs[other].x, npcs[other].y}, map))
            {
                continue;
            }
            const float before = npcs[other].health;
            Damage(index, other, damage, world);
            n.damageDealt += before - npcs[other].health;
            ++hits;
        }
        if ((hive || n.playerThreat) && footprint.CanDamage(player, map))
        {
            playerDamage += std::max(1, int(damage));
            ++hits;
        }
        n.attackHits += hits;
        n.attackMisses += hits == 0;
        const auto technique = AttackTechniqueName(n, n.attackPattern);
        n.lastAttack = technique + (hits ? " · 명중" : " · 회피/빗나감");
        Record("faction_attack_resolved", n.id, "area", technique,
               std::to_string(hits), "고정된 예고 위치 · 거리/시야/진영으로 실제 피해 판정");
        Profile::Add(Profile::Metric::ConflictStrikes);
        return true;
    }
    int target = -1;
    float nearest = 14;
    float targetScore = 14;
    Point goal{n.x, n.y};
    for (int other : Nearby(n))
    {
        const auto& enemy = npcs[other];
        const float distance = std::hypot(enemy.x - n.x, enemy.y - n.y);
        const float score = distance - (other == n.target ? 1.5f : 0.f);
        if (FactionsHostile(n.faction, enemy.faction) && score < targetScore &&
            map.Visible(n.x, n.y, enemy.x, enemy.y))
        {
            target = other;
            nearest = distance;
            targetScore = score;
            goal = {enemy.x, enemy.y};
        }
    }
    const float playerDistance = std::hypot(player.x - n.x, player.y - n.y);
    const bool againstPlayer = (hive || n.playerThreat) && playerDistance < nearest &&
                               map.Visible(n.x, n.y, player.x, player.y);
    if (againstPlayer)
    {
        nearest = playerDistance;
        goal = player;
    }
    const bool engagement = target >= 0 || againstPlayer;
    const bool frontline = hive || n.faction == knightFaction;
    n.target = againstPlayer ? -1 : target;
    const bool civilian = !frontline && n.combatClass == 0 &&
                          n.signatureAttack < FirstMagicPattern;
    if (engagement && (n.health < 25 || civilian))
    {
        const float dx = n.x - goal.x, dy = n.y - goal.y;
        const float length = std::max(.01f, std::hypot(dx, dy));
        n.action = Action::Flee;
        n.windup = 0;
        MoveTo(n, {n.x + dx / length * 8, n.y + dy / length * 8}, dt, map);
        return true;
    }
    if (!engagement && (!frontline || n.combatClass == 0 || IsCourier(index)))
    {
        n.action = Action::Rest;
        return false;
    }
    const int pattern = engagement ? ChooseConflictAttack(n, goal, map) : n.signatureAttack;
    if (!engagement)
    {
        // Authored settlements are objectives. Empty hostile wilderness is not a
        // settlement: arriving there must not permanently strand the entire army.
        float best = 1e10f;
        for (int objective : conflictObjectives)
        {
            const auto& region = regions[objective];
            if (!FactionsHostile(n.faction, region.owner))
            {
                continue;
            }
            const float distance = std::hypot(region.x - n.x, region.y - n.y);
            if (distance < best)
            {
                best = distance;
                goal = {region.x, region.y};
                n.destination = objective;
            }
        }
        // Soldiers return to ordinary needs when they are not under immediate threat.
        if (!hive && HasLife() &&
            (lives[index].satiation < planningRules.hunger || lives[index].fatigue > 85))
        {
            n.action = Action::Rest;
            return false;
        }
    }
    n.action = engagement ? Action::Combat : Action::Raid;
    const auto* attack = FindConflictAttack(pattern);
    const auto* signature = FindConflictAttack(n.signatureAttack);
    const float distance = std::hypot(goal.x - n.x, goal.y - n.y);
    const bool canAttack = engagement && CanBeginConflictAttack(n, pattern, goal, map);
    if (canAttack && n.cooldown <= 0)
    {
        n.wildlifeSkill = false;
        BeginConflictAttack(n, pattern, goal);
        if (conversationNpc == index)
        {
            EndConversation();
        }
        return true;
    }
    const float approach = canAttack && attack && signature
                               ? std::min(attack->CastRange(), signature->CastRange()) * .8f
                               : (engagement ? .1f : 1.f);
    if (distance > approach)
    {
        MoveTo(n, goal, dt, map);
    }
    return true;
}
