#include "stdafx.h"
#include "LevelOne.h"
#include "Profiler.h"
#include <algorithm>
#include <cmath>
#include <queue>

void LevelOne::BuildEcologyIndex()
{
    PROFILE_SCOPE(NpcPerception);
    ecologyIndex.clear();
    ecologyPathBudget = 2;
    for (std::size_t i = 0; i < enemies.size(); ++i)
    {
        const auto& e = enemies[i];
        if (!e.dead && e.IsActive())
        {
            ecologyIndex[int(e.x / 16) + int(e.y / 16) * 1024].push_back({3, int(i)});
        }
    }
    for (std::size_t i = 0; i < society.Npcs().size(); ++i)
    {
        const auto& n = society.Npcs()[i];
        if (n.Alive())
        {
            ecologyIndex[int(n.x / 16) + int(n.y / 16) * 1024].push_back({2, int(i)});
        }
    }
}

std::vector<std::pair<int, int>> LevelOne::EcologyNearby(float x, float y) const
{
    std::vector<std::pair<int, int>> result;
    // Two cells cover the maximum authored perception radius (24 tiles).
    for (int dy = -2; dy <= 2; ++dy)
    {
        for (int dx = -2; dx <= 2; ++dx)
        {
            const auto found = ecologyIndex.find(int(x / 16) + dx + (int(y / 16) + dy) * 1024);
            if (found != ecologyIndex.end())
            {
                result.insert(result.end(), found->second.begin(), found->second.end());
            }
        }
    }
    Profile::Add(Profile::Metric::EcologyCandidates, static_cast<double>(result.size()));
    return result;
}

Point LevelOne::EcologyStep(float x, float y, Point goal)
{
    if (map.CanTravel(x, y, goal.x, goal.y))
    {
        return goal;
    }
    if (ecologyPathBudget <= 0)
    {
        Profile::Add(Profile::Metric::EcologyPathDeferred);
        return {x, y};
    }
    PROFILE_SCOPE(NpcPath);
    --ecologyPathBudget;
    Profile::Add(Profile::Metric::NpcPathBuilds);
    // Local routes are bounded; they never flood the expanded world per creature.
    constexpr int width = 49, center = 24 * width + 24;
    const int ox = int(x) - 24, oy = int(y) - 24;
    const int gx = int(goal.x) - ox, gy = int(goal.y) - oy;
    if (gx < 0 || gy < 0 || gx >= width || gy >= width)
    {
        return {x, y};
    }
    std::vector<int> parent(width * width, -1);
    std::queue<int> open;
    open.push(center);
    parent[center] = center;
    const int destination = gy * width + gx;
    constexpr int offsets[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
    while (!open.empty() && parent[destination] < 0)
    {
        const int at = open.front();
        open.pop();
        for (const auto& offset : offsets)
        {
            const int nx = at % width + offset[0], ny = at / width + offset[1];
            if (nx < 0 || ny < 0 || nx >= width || ny >= width)
            {
                continue;
            }
            const int next = ny * width + nx;
            if (parent[next] >= 0 || !map.Walkable(nx + ox, ny + oy))
            {
                continue;
            }
            parent[next] = at;
            open.push(next);
        }
    }
    if (parent[destination] < 0 || destination == center)
    {
        return {int(x) + .5f, int(y) + .5f};
    }
    int next = destination;
    while (parent[next] != center)
    {
        next = parent[next];
    }
    Point step{ox + next % width + .5f, oy + next / width + .5f};
    return map.CanTravel(x, y, step.x, step.y) ? step : Point{int(x) + .5f, int(y) + .5f};
}

bool LevelOne::EnemyTarget(const Enemy& e, Point& point) const
{
    if (e.targetKind == 1 && player.IsActive() && stats.health > 0)
    {
        point = {player.x, player.y};
        return true;
    }
    if (e.targetKind == 2 && e.targetIndex >= 0 &&
        e.targetIndex < static_cast<int>(society.Npcs().size()))
    {
        const auto& n = society.Npcs()[e.targetIndex];
        if (n.Alive() && society.WildlifeAffinity(n.faction, e.type.id) < 0)
        {
            point = {n.x, n.y};
            return true;
        }
    }
    if (e.targetKind == 3 && e.targetIndex >= 0 && e.targetIndex < int(enemies.size()))
    {
        const auto& other = enemies[e.targetIndex];
        if (!other.dead && other.IsActive() && &e != &other)
        {
            point = {other.x, other.y};
            return true;
        }
    }
    return false;
}

void LevelOne::SelectEnemyTarget(Enemy& e)
{
    PROFILE_SCOPE(NpcPerception);
    const int oldKind = e.targetKind, oldIndex = e.targetIndex;
    e.targetKind = 0;
    e.targetIndex = -1;
    float best = static_cast<float>(e.type.aggro);
    auto consider = [&](int kind, int index, float x, float y)
    {
        const float distance = std::hypot(x - e.x, y - e.y);
        const float score = distance - (kind == oldKind && index == oldIndex ? .75f : 0);
        if (distance <= e.type.aggro && score < best && map.Visible(e.x, e.y, x, y))
        {
            e.targetKind = kind;
            e.targetIndex = index;
            best = score;
        }
    };
    if (player.IsActive() && stats.health > 0)
    {
        consider(1, -1, player.x, player.y);
    }
    for (const auto& candidate : EcologyNearby(e.x, e.y))
    {
        if (candidate.first == 2)
        {
            const auto& n = society.Npcs()[candidate.second];
            if (n.Alive() && society.WildlifeAffinity(n.faction, e.type.id) < 0)
            {
                consider(2, candidate.second, n.x, n.y);
            }
        }
        else
        {
            const auto& other = enemies[candidate.second];
            if (&other != &e && !other.dead &&
                std::find(e.type.rivals.begin(), e.type.rivals.end(), other.type.id) !=
                    e.type.rivals.end())
            {
                consider(3, candidate.second, other.x, other.y);
            }
        }
    }
    if (oldKind != e.targetKind || oldIndex != e.targetIndex)
    {
        Profile::Event("wildlife_target",
                       "actor_id=monster_" + std::to_string(&e - enemies.data()) +
                           " target_kind=" + std::to_string(e.targetKind) +
                           " target_index=" + std::to_string(e.targetIndex) +
                           " world_minute=" + std::to_string(simulation.Minute()) +
                           " reason=visible_hostile_or_territorial_rival");
    }
}

int EnemyAttackDefinition::LaneCount() const
{
    return shape == Shape::Cross ? 2 : shape == Shape::Fan ? 3 : 1;
}

Point EnemyAttackDefinition::LaneDirection(float yaw, int lane) const
{
    if (shape == Shape::Cross)
    {
        yaw += lane * 1.57079633f;
    }
    else if (shape == Shape::Fan)
    {
        yaw += (lane - 1) * .55f;
    }
    return {-std::sin(yaw), -std::cos(yaw)};
}

bool EnemyAttackDefinition::Contains(Point offset, float yaw) const
{
    if (shape == Shape::Cone || shape == Shape::Ring || shape == Shape::Burst)
    {
        const float distance = std::hypot(offset.x, offset.y);
        if (shape == Shape::Cone)
        {
            const auto forward = LaneDirection(yaw, 0);
            return distance <= reach &&
                   offset.x * forward.x + offset.y * forward.y >= distance * std::cos(width);
        }
        return distance <= reach && (shape != Shape::Ring || distance >= width);
    }
    const float nearEnd = shape == Shape::Cross ? -reach : 0.f;
    for (int lane = 0; lane < LaneCount(); ++lane)
    {
        const auto forward = LaneDirection(yaw, lane);
        const float along = offset.x * forward.x + offset.y * forward.y;
        const float across = offset.x * forward.y - offset.y * forward.x;
        if (nearEnd <= along && along <= reach && std::abs(across) <= width)
        {
            return true;
        }
    }
    return false;
}

void LevelOne::ResolveEnemyStrike(Enemy& e, int kind, int index, Point target)
{
    const auto* pattern = e.Pattern();
    const Point offset{target.x - e.attackX, target.y - e.attackY};
    const bool inRange = pattern ? pattern->Contains(offset, e.yaw)
                                 : std::hypot(offset.x, offset.y) <= e.AttackRadius();
    if (!inRange || !map.Visible(e.x, e.y, target.x, target.y))
    {
        return;
    }
    const int power = pattern ? std::max(1, int(std::lround(e.type.attack * pattern->power)))
                              : e.type.attack;
    if (kind == 1)
    {
        if (!DamagePlayer(power))
        {
            return;
        }
    }
    else
    {
        const std::string source = "monster_" + std::to_string(&e - enemies.data());
        if (kind == 2)
        {
            society.WildlifeDamage(source, index, float(power), simulation);
        }
        else
        {
            society.ObserveBroodConflict({e.x, e.y}, map, {player.x, player.y});
            auto& victim = enemies[index];
            const std::string victimId = "monster_" + std::to_string(index);
            const int before = victim.health;
            victim.health = std::max(0, before - std::max(1, power - victim.type.defense));
            victim.flash = .18f;
            society.WildlifeRecord(source, victimId, "먹이 영역을 둘러싼 군집 충돌 · 체력 " +
                                                       std::to_string(before) + " → " +
                                                       std::to_string(victim.health));
            if (victim.health == 0)
            {
                Kill(victim, false);
                society.WildlifeRecord(source, victimId, "군집 충돌로 변이체 사망");
            }
        }
    }
    Profile::Add(Profile::Metric::WildlifeStrikes);
}

void LevelOne::UpdateEnemy(Enemy& e, float dt)
{
    PROFILE_SCOPE(Enemies);
    Profile::Add(Profile::Metric::EnemyUpdates);
    if (e.dead)
    {
        e.collapse = std::min(1.f, e.collapse + dt / 1.6f);
        if (e.collapse >= 1)
        {
            e.SetRenderPasses(ActorPassBit(ActorPass::Ground));
            e.SetTickEnabled(false);
        }
        return;
    }
    if (!e.IsActive())
    {
        return;
    }
    e.movement *= std::exp(-dt * 10);
    e.flash = std::max(0.f, e.flash - dt);
    e.strikeTime = std::max(0.f, e.strikeTime - dt);
    e.cooldown = std::max(0.f, e.cooldown - dt);
    e.decisionTime = std::max(-.5f, e.decisionTime - dt);
    const auto* pattern = e.Pattern();
    const bool charge = !pattern && e.type.tumbleRecovery > 0;
    if ((pattern || charge) && e.strikeTime > 0)
    {
        return;
    }
    if (e.windup <= 0 && e.decisionTime <= 0)
    {
        SelectEnemyTarget(e);
        e.decisionTime = .5f;
        Point goal;
        if (!EnemyTarget(e, goal))
        {
            const float angle = time * .06f + float(&e - enemies.data()) * 2.4f;
            goal = {e.homeX + std::cos(angle) * 4, e.homeY + std::sin(angle) * 4};
        }
        e.route = EcologyStep(e.x, e.y, goal);
    }
    if (e.windup > 0)
    {
        const float previous = e.windup;
        e.windup = std::max(0.f, e.windup - dt);
        if (!pattern && e.type.lungeDistance > 0)
        {
            const float lungeTime = e.LaunchDuration();
            const float advance =
                (std::min(previous, lungeTime) - std::min(e.windup, lungeTime)) / lungeTime;
            const float distance = advance * e.type.lungeDistance;
            if (distance > 0 && charge)
            {
                const float dx = e.attackX - e.x;
                const float dy = e.attackY - e.y;
                const float left = std::hypot(dx, dy);
                if (left > .001f)
                {
                    const float fraction = std::min(1.f, distance / left);
                    const float nextX = e.x + dx * fraction;
                    const float nextY = e.y + dy * fraction;
                    if (map.CanTravel(e.x, e.y, nextX, nextY))
                    {
                        e.x = nextX;
                        e.y = nextY;
                    }
                }
            }
            else if (distance > 0)
            {
                Move(e.x, e.y, -std::sin(e.yaw) * distance, -std::cos(e.yaw) * distance);
            }
        }
        if (e.windup == 0)
        {
            if (charge)
            {
                // Damage and impact VFX share the position actually reached.
                e.attackX = e.x;
                e.attackY = e.y;
                const float dx = e.x - player.x;
                const float dy = e.y - player.y;
                if (dx * dx + dy * dy < 144.f)
                {
                    Profile::Event("wildlife_charge_landed", "species=" + e.type.id +
                                                               " x=" + std::to_string(e.x) +
                                                               " z=" + std::to_string(e.y));
                }
            }
            if (pattern || e.type.slamRadius > 0)
            {
                if (player.IsActive())
                {
                    ResolveEnemyStrike(e, 1, -1, {player.x, player.y});
                }
                for (const auto& candidate : EcologyNearby(e.attackX, e.attackY))
                {
                    const auto [kind, index] = candidate;
                    if (kind == 2)
                    {
                        const auto& npc = society.Npcs()[index];
                        if (npc.Alive() && society.WildlifeAffinity(npc.faction, e.type.id) < 0)
                        {
                            ResolveEnemyStrike(e, kind, index, {npc.x, npc.y});
                        }
                    }
                    else
                    {
                        const auto& other = enemies[index];
                        if (&other != &e && !other.dead && other.IsActive() &&
                            std::find(e.type.rivals.begin(), e.type.rivals.end(), other.type.id) !=
                                e.type.rivals.end())
                        {
                            ResolveEnemyStrike(e, kind, index, {other.x, other.y});
                        }
                    }
                }
            }
            else if (Point target; EnemyTarget(e, target))
            {
                ResolveEnemyStrike(e, e.targetKind, e.targetIndex, target);
            }
            e.cooldown = pattern ? pattern->cooldown : e.type.cooldown;
            e.strikeTime = e.RecoveryDuration();
        }
        return;
    }
    e.attackPattern = -1;
    Point target;
    const bool valid = EnemyTarget(e, target);
    const float distance = valid ? std::hypot(target.x - e.x, target.y - e.y) : 0.f;
    const bool canCharge = e.type.tumbleRecovery > 0;
    if (valid && e.cooldown <= 0)
    {
        const int attackCount = int(e.type.attacks.size()) + 1;
        for (int i = 0; i < attackCount; ++i)
        {
            const int choice = (e.nextAttack + i) % attackCount;
            const auto* candidate = choice > 0 ? &e.type.attacks[choice - 1] : nullptr;
            Point origin{e.x, e.y};
            if (candidate)
            {
                if (distance < candidate->minDistance || distance > candidate->maxDistance)
                {
                    continue;
                }
                if (candidate->shape == EnemyAttackDefinition::Shape::Burst)
                {
                    origin = target;
                }
            }
            else
            {
                const float meleeReach = e.type.range - .1f;
                if (distance >= meleeReach + (canCharge ? e.type.lungeDistance : 0.f))
                {
                    continue;
                }
                const float offset = canCharge
                                         ? std::min(e.type.lungeDistance,
                                                    std::max(0.f, distance - .35f)) /
                                               std::max(.001f, distance)
                                         : e.type.slamRadius > 0 ? 0.f : .5f;
                const Point landing{e.x + (target.x - e.x) * offset,
                                    e.y + (target.y - e.y) * offset};
                if (!canCharge || map.CanTravel(e.x, e.y, landing.x, landing.y))
                {
                    origin = landing;
                }
                else if (distance >= meleeReach)
                {
                    continue;
                }
            }
            if (!map.Visible(e.x, e.y, target.x, target.y))
            {
                break;
            }
            e.yaw = std::atan2(e.x - target.x, e.y - target.y);
            e.attackX = origin.x;
            e.attackY = origin.y;
            e.attackPattern = choice - 1;
            e.nextAttack = (choice + 1) % attackCount;
            e.windup = e.WindupDuration();
            const auto& clip = candidate ? candidate->clip : e.type.strikeClip;
            if (!clip.empty() && std::hypot(e.x - player.x, e.y - player.y) < 12)
            {
                Profile::Event("wildlife_attack_near_player",
                               "species=" + e.type.id + " clip=" + clip +
                                   " pattern=" + (candidate ? candidate->id : "legacy"));
            }
            return;
        }
    }
    Point goal = valid && map.CanTravel(e.x, e.y, target.x, target.y) ? target : e.route;
    const float dx = goal.x - e.x, dy = goal.y - e.y, length = std::hypot(dx, dy);
    if (length > .05f && e.flash <= 0)
    {
        const float step = std::min(length, e.type.speed * dt);
        const float oldX = e.x, oldY = e.y;
        Move(e.x, e.y, dx / length * step, dy / length * step);
        const float moved = std::hypot(e.x - oldX, e.y - oldY);
        e.facing = dx - dy < 0 ? -1.f : 1.f;
        e.yaw = std::atan2(-dx, -dy);
        e.phase += moved * e.type.gait;
        e.movement = moved > .001f ? 1.f : 0.f;
    }
}

bool LevelOne::UpdateCitizenWildlife(WorldSociety::Npc& n, float dt)
{
    PROFILE_SCOPE(NpcCombat);
    n.wildDecision = std::max(-.5f, n.wildDecision - dt);
    if (n.wildDecision <= 0 && n.windup <= 0)
    {
        const int previous = n.wildTarget;
        bool keepTarget = n.wildTarget >= 0 && n.wildTarget < int(enemies.size());
        if (keepTarget)
        {
            const auto& current = enemies[n.wildTarget];
            keepTarget = !current.dead && current.IsActive() &&
                         society.WildlifeAffinity(n.faction, current.type.id) < 0 &&
                         std::hypot(n.x - current.x, n.y - current.y) <= 16 &&
                         map.Visible(n.x, n.y, current.x, current.y);
        }
        if (!keepTarget)
        {
            n.wildTarget = -1;
        }
        float best = n.action == WorldSociety::Action::Combat && n.target >= 0 ? 3.f : 7.f;
        int woundedAlly = -1;
        for (const auto& candidate : EcologyNearby(n.x, n.y))
        {
            if (candidate.first != 3)
            {
                continue;
            }
            const auto& e = enemies[candidate.second];
            const float distance = std::hypot(n.x - e.x, n.y - e.y);
            if (!e.dead && e.health < e.maximumHealth && distance < 2 &&
                society.WildlifeAffinity(n.faction, e.type.id) >= 0 && e.targetKind == 0 &&
                map.Visible(n.x, n.y, e.x, e.y))
            {
                woundedAlly = candidate.second;
            }
            if (!keepTarget && !e.dead && distance < best &&
                society.WildlifeAffinity(n.faction, e.type.id) < 0 &&
                map.Visible(n.x, n.y, e.x, e.y))
            {
                best = distance;
                n.wildTarget = candidate.second;
            }
        }
        n.wildDecision = keepTarget ? 1.5f : 1.f;
        if (n.wildTarget < 0 && woundedAlly >= 0 && n.cooldown <= 0 && n.food > 2 &&
            n.traits[2] >= .45f)
        {
            auto& ally = enemies[woundedAlly];
            n.food -= 1;
            ally.health = std::min(ally.maximumHealth, ally.health + 12);
            n.cooldown = 12;
            n.speech = "이 생명도 굶주리고 있소.";
            n.speechTime = 5;
            society.WildlifeRecord(n.id, "monster_" + std::to_string(woundedAlly),
                                   "식량 1을 나누어 공존하는 변이체를 돌봄");
        }
        if (previous != n.wildTarget && n.wildTarget >= 0)
        {
            society.WildlifeRecord(n.id, "monster_" + std::to_string(n.wildTarget),
                                   "주변 변이체 위협을 인지함");
        }
    }
    if (n.wildTarget < 0 || n.wildTarget >= int(enemies.size()))
    {
        return false;
    }
    auto& e = enemies[n.wildTarget];
    const bool committedSkill = n.windup > 0 && n.wildlifeSkill;
    if (!committedSkill && (e.dead || !e.IsActive() ||
                            society.WildlifeAffinity(n.faction, e.type.id) >= 0 ||
                            std::hypot(n.x - e.x, n.y - e.y) > 16))
    {
        n.wildTarget = -1;
        n.windup = 0;
        n.wildlifeSkill = false;
        n.nextDecision = 0;
        return false;
    }
    n.target = -1;
    const auto& workers = society.EconomyWorkers();
    const auto npcIndex = static_cast<std::size_t>(&n - society.Npcs().data());
    const bool onTradeDuty = (npcIndex < workers.size() && workers[npcIndex].order != 0) ||
                             society.IsEconomyTradeEnvoy(static_cast<int>(npcIndex));
    if ((onTradeDuty && n.combatClass == 0) || n.health < 30 || n.traits[0] < .5f)
    {
        n.action = WorldSociety::Action::Flee;
        n.windup = 0;
        n.wildlifeSkill = false;
        const auto& home = society.Regions()[n.home];
        society.WildlifeMove(n, {home.x, home.y}, dt, map);
        return true;
    }
    n.action = WorldSociety::Action::Combat;
    if (committedSkill || (society.HasConflict() && n.windup <= 0))
    {
        if (committedSkill)
        {
            if (!society.AdvanceConflictAttack(n, dt, map))
            {
                return true;
            }
            n.wildlifeSkill = false;
            const auto technique = society.AttackTechniqueName(n, n.attackPattern);
            const float damage = society.ConflictAttackDamage(n);
            const auto footprint = society.ConflictFootprint(n);
            int hits = 0;
            for (const auto& candidate : EcologyNearby(n.attackPoint.x, n.attackPoint.y))
            {
                if (candidate.first != 3)
                {
                    continue;
                }
                auto& enemy = enemies[candidate.second];
                if (enemy.dead || !enemy.IsActive() ||
                    society.WildlifeAffinity(n.faction, enemy.type.id) >= 0 ||
                    !footprint.CanDamage({enemy.x, enemy.y}, map))
                {
                    continue;
                }
                const int before = enemy.health;
                enemy.health = std::max(0, before - std::max(1, int(damage) - enemy.type.defense));
                enemy.flash = .18f;
                ++hits;
                n.damageDealt += before - enemy.health;
                society.AwardCombatExperience(static_cast<int>(npcIndex),
                                               3 + (before - enemy.health) / 3,
                                               enemy.health == 0);
                SpawnNumber(enemy.x, enemy.y, .8f, "-" + std::to_string(before - enemy.health),
                            false);
                society.WildlifeRecord(n.id, "monster_" + std::to_string(candidate.second),
                                       technique + " · 체력 " + std::to_string(before) + " → " +
                                           std::to_string(enemy.health));
                if (!enemy.health)
                {
                    Kill(enemy, false);
                }
            }
            n.attackHits += hits;
            n.attackMisses += hits == 0;
            n.lastAttack = technique + (hits ? " · 명중" : " · 회피/빗나감");
            if (hits == 0)
            {
                society.WildlifeRecord(n.id, "monster_" + std::to_string(n.wildTarget),
                                       n.lastAttack);
            }
            Profile::Add(Profile::Metric::NpcStrikes);
            return true;
        }
        const Point goal{e.x, e.y};
        const int pattern = society.ChooseConflictAttack(n, goal, map);
        if (!society.CanBeginConflictAttack(n, pattern, goal, map) ||
            (n.cooldown > 0 && n.signatureAttack != pattern &&
             !society.CanBeginConflictAttack(n, n.signatureAttack, goal, map)))
        {
            society.WildlifeMove(n, goal, dt, map);
        }
        else if (n.cooldown <= 0)
        {
            n.wildlifeSkill = true;
            society.BeginConflictAttack(n, pattern, goal);
        }
        return true;
    }
    n.facing = e.x - e.y < n.x - n.y ? -1.f : 1.f;
    n.yaw = std::atan2(n.x - e.x, n.y - e.y);
    if (n.windup <= 0 && (std::hypot(n.x - e.x, n.y - e.y) > society.CombatRange() ||
                          !map.Visible(n.x, n.y, e.x, e.y)))
    {
        society.WildlifeMove(n, {e.x, e.y}, dt, map);
        return true;
    }
    if (n.windup > 0)
    {
        n.windup = std::max(0.f, n.windup - dt);
        if (n.windup == 0)
        {
            ++n.attackAttempts;
            n.cooldown = society.AttackCooldownDuration();
            n.strikeTime = .3f;
            if (std::hypot(n.x - e.x, n.y - e.y) > society.CombatRange() + .35f ||
                !map.Visible(n.x, n.y, e.x, e.y))
            {
                ++n.attackMisses;
                n.lastAttack =
                    "monster_" + std::to_string(n.wildTarget) + ": miss (range or line of sight)";
                society.WildlifeRecord(n.id, "monster_" + std::to_string(n.wildTarget),
                                       n.lastAttack);
                return true;
            }
            const int before = e.health;
            e.health = std::max(0, e.health - std::max(1, int(n.attack) - e.type.defense));
            e.flash = .18f;
            ++n.attackHits;
            n.damageDealt += before - e.health;
            society.AwardCombatExperience(static_cast<int>(npcIndex),
                                           3 + (before - e.health) / 3, e.health == 0);
            n.lastAttack = "monster_" + std::to_string(n.wildTarget) + ": hit " +
                           std::to_string(before - e.health);
            SpawnNumber(e.x, e.y, .8f, "-" + std::to_string(before - e.health), false);
            n.cooldown = society.AttackCooldownDuration();
            Profile::Add(Profile::Metric::NpcStrikes);
            society.WildlifeRecord(n.id, "monster_" + std::to_string(n.wildTarget),
                                   "변이체와 교전 · 체력 " + std::to_string(before) + " → " +
                                       std::to_string(e.health));
            if (!e.health)
            {
                Kill(e, false);
                society.WildlifeRecord(n.id, "monster_" + std::to_string(n.wildTarget),
                                       "주민이 변이체를 처치함");
            }
        }
    }
    else if (n.cooldown <= 0)
    {
        n.windup = society.AttackWindupDuration();
    }
    return true;
}
