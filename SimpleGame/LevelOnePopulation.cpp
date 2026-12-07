#include "stdafx.h"
#include "LevelOne.h"
#include "ContentData.h"
#include "Profiler.h"
#include <algorithm>
#include <cmath>
#include <map>
#include <random>

bool LevelOne::PlaceWildernessEnemy(Enemy& enemy, bool relocating)
{
    if (wildernessSpawns.empty())
    {
        return false;
    }
    // Candidate attempts and respawns are bounded; never flood-fill the map per death.
    const std::size_t start = PopulationRandom() % wildernessSpawns.size();
    const int attempts = relocating ? 160 : int(wildernessSpawns.size());
    for (int i = 0; i < attempts; ++i)
    {
        const Point point = wildernessSpawns[(start + i) % wildernessSpawns.size()];
        if (std::hypot(point.x - player.x, point.y - player.y) < content.spawnPlayerClearance ||
            (relocating &&
             std::hypot(point.x - enemy.x, point.y - enemy.y) < content.respawnRelocation))
        {
            continue;
        }
        bool occupied = false;
        for (const auto& other : enemies)
        {
            if (&other != &enemy && !other.dead &&
                std::hypot(point.x - other.x, point.y - other.y) < 2.5f)
            {
                occupied = true;
                break;
            }
        }
        if (!occupied)
        {
            for (const auto& npc : society.Npcs())
            {
                if (npc.Alive() && std::hypot(point.x - npc.x, point.y - npc.y) < 4)
                {
                    occupied = true;
                    break;
                }
            }
        }
        if (occupied)
        {
            continue;
        }
        enemy.SetPosition(point.x, point.y);
        enemy.homeX = point.x;
        enemy.homeY = point.y;
        enemy.route = point;
        enemy.dead = false;
        enemy.health = enemy.maximumHealth = enemy.type.health;
        enemy.respawnRemaining = enemy.collapse = enemy.windup = enemy.flash = 0;
        enemy.movement = enemy.strikeTime = enemy.yaw = 0;
        enemy.attackPattern = -1;
        enemy.targetKind = 0;
        enemy.targetIndex = -1;
        const int stagger = int(PopulationRandom() % 10);
        enemy.decisionTime = float(stagger) * .05f;
        enemy.nextAttack = stagger % (int(enemy.type.attacks.size()) + 1);
        enemy.cooldown = .5f;
        enemy.SetActive(true);
        enemy.SetVisible(true);
        enemy.SetTickEnabled(true);
        enemy.SetRenderPasses(ActorPassBit(ActorPass::Shadow) | ActorPassBit(ActorPass::World) |
                              ActorPassBit(ActorPass::Overlay));
        return true;
    }
    return false;
}

std::vector<Point> LevelOne::PrepareWildernessSpawns(const LevelData& definition,
                                                     const RandomLevelMap& terrain,
                                                     const WorldSociety& population,
                                                     std::uint32_t seed) const
{
    std::vector<Point> candidates;
    if (definition.wildernessCount == 0)
    {
        return candidates;
    }
    std::map<std::pair<int, int>, int> junctions;
    std::vector<int> components;
    const auto junction = [&](int x, int y)
    {
        const auto [it, added] = junctions.try_emplace({x, y}, int(components.size()));
        if (added)
        {
            components.push_back(it->second);
        }
        return it->second;
    };
    const auto component = [&](int id)
    {
        while (id != components[id])
        {
            components[id] = components[components[id]];
            id = components[id];
        }
        return id;
    };
    // Consecutive road records share junctions, including bends between settlement centers.
    for (const auto& road : definition.roads)
    {
        const int start = junction(road.ax, road.ay);
        const int end = junction(road.bx, road.by);
        components[component(end)] = component(start);
    }
    std::vector<int> settlements(components.size());
    for (const auto& region : definition.regions)
    {
        if (region.villageRadius > 0)
        {
            const auto it = junctions.find({region.x, region.y});
            if (it != junctions.end())
            {
                ++settlements[component(it->second)];
            }
        }
    }

    // Paint the corridor once so candidate checks do not scan every segment for every cell.
    constexpr int CorridorRadius = 24;
    std::vector<bool> betweenVillages(terrain.Width * terrain.Height);
    for (const auto& road : definition.roads)
    {
        if (settlements[component(junctions.at({road.ax, road.ay}))] < 2)
        {
            continue;
        }
        const float dx = float(road.bx - road.ax), dy = float(road.by - road.ay);
        const float length2 = dx * dx + dy * dy;
        if (length2 == 0)
        {
            continue;
        }
        const int minX = std::max(2, std::min(road.ax, road.bx) - CorridorRadius);
        const int maxX = std::min(terrain.Width - 2, std::max(road.ax, road.bx) + CorridorRadius);
        const int minY = std::max(2, std::min(road.ay, road.by) - CorridorRadius);
        const int maxY = std::min(terrain.Height - 2, std::max(road.ay, road.by) + CorridorRadius);
        for (int y = minY + minY % 2; y <= maxY; y += 2)
        {
            for (int x = minX + minX % 2; x <= maxX; x += 2)
            {
                const float px = x + .5f - road.ax, py = y + .5f - road.ay;
                const float t = std::clamp((px * dx + py * dy) / length2, 0.f, 1.f);
                const float ox = px - t * dx, oy = py - t * dy;
                if (ox * ox + oy * oy <= CorridorRadius * CorridorRadius)
                {
                    betweenVillages[y * terrain.Width + x] = true;
                }
            }
        }
    }
    for (const auto& cell : terrain.reachable)
    {
        if (!betweenVillages[cell.y * terrain.Width + cell.x])
        {
            continue;
        }
        Point point{cell.x + .5f, cell.y + .5f};
        const bool village = std::any_of(definition.regions.begin(), definition.regions.end(),
                                         [&](const RegionDefinition& region)
                                         {
                                             return region.villageRadius > 0 &&
                                                    std::hypot(point.x - region.x,
                                                               point.y - region.y) <
                                                        region.villageRadius + 4;
                                         });
        if (!village && terrain.CanStand(point.x, point.y, .4f))
        {
            candidates.push_back(point);
        }
    }
    std::mt19937 candidateRandom(seed ^ 0x53A92C17u);
    std::shuffle(candidates.begin(), candidates.end(), candidateRandom);
    std::vector<Point> selected;
    const Point start{definition.startX + .5f, definition.startY + .5f};
    for (Point point : candidates)
    {
        if (std::hypot(point.x - start.x, point.y - start.y) < definition.spawnPlayerClearance)
        {
            continue;
        }
        const bool npcNearby =
            std::any_of(population.Npcs().begin(), population.Npcs().end(),
                        [&](const WorldSociety::Npc& npc)
                        {
                            return npc.Alive() && std::hypot(point.x - npc.x, point.y - npc.y) < 4;
                        });
        const bool overlapping =
            std::any_of(selected.begin(), selected.end(),
                        [&](Point other)
                        {
                            return std::hypot(point.x - other.x, point.y - other.y) < 2.5f;
                        });
        if (!npcNearby && !overlapping)
        {
            selected.push_back(point);
            if (int(selected.size()) == definition.wildernessCount)
            {
                break;
            }
        }
    }
    ContentData::Require(int(selected.size()) == definition.wildernessCount,
                         "not enough valid inter-village monster positions");
    // Prefix is validated initial placement. The remainder is the reusable respawn pool.
    selected.insert(selected.end(), candidates.begin(), candidates.end());
    return selected;
}

void LevelOne::BuildWildernessPopulation()
{
    for (int i = 0; i < content.wildernessCount; ++i)
    {
        Enemy enemy(this);
        enemy.wilderness = true;
        enemy.type = content.Enemy(content.wildernessSpecies[i % content.wildernessSpecies.size()]);
        const Point position = wildernessSpawns[i];
        enemy.SetPosition(position.x, position.y);
        enemy.homeX = position.x;
        enemy.homeY = position.y;
        enemy.route = position;
        enemy.health = enemy.maximumHealth = enemy.type.health;
        enemy.phase = float(PopulationRandom() % 100);
        enemy.decisionTime = float(i % 10) * .05f;
        enemy.nextAttack = int(enemy.phase) % (int(enemy.type.attacks.size()) + 1);
        enemies.push_back(enemy);
    }
}

void LevelOne::UpdateRespawns(float dt)
{
    PROFILE_SCOPE(WildernessRespawn);
    int budget = 4;
    for (auto& enemy : enemies)
    {
        if (!enemy.wilderness || !enemy.dead)
        {
            continue;
        }
        enemy.respawnRemaining = std::max(0.f, enemy.respawnRemaining - dt);
        if (enemy.respawnRemaining > 0 || budget <= 0)
        {
            continue;
        }
        --budget;
        const Point previous{enemy.x, enemy.y};
        if (PlaceWildernessEnemy(enemy, true))
        {
            Profile::Add(Profile::Metric::WildernessRespawnCount);
            Profile::Event("wilderness_respawn", "species=" + enemy.type.id +
                                                     " previous_x=" + std::to_string(previous.x) +
                                                     " previous_y=" + std::to_string(previous.y) +
                                                     " x=" + std::to_string(enemy.x) +
                                                     " y=" + std::to_string(enemy.y));
        }
        else
        {
            enemy.respawnRemaining = 1;
        }
    }
}
