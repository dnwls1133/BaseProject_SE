#include "stdafx.h"
#include "LevelOne.h"
#include "ContentData.h"
#include "Profiler.h"
#include <algorithm>
#include <cmath>
#include <set>

LevelOne::MeteorPolicy LevelOne::LoadMeteorPolicy() const
{
    MeteorPolicy policy;
    std::set<std::string> seen;
    ContentData::Load(ContentData::Path(contentRoot, "Simulation/meteor.rules"),
                      [&](const std::string& command, ContentData::Row& row)
                      {
                          ContentData::Require(seen.insert(command).second,
                                               "duplicate meteor policy");
                          if (command == "schedule")
                          {
                              policy.firstDelay = row.Number(10, 3600);
                              policy.interval = row.Number(60, 3600);
                              policy.fallSeconds = row.Number(2, 12);
                          }
                          else if (command == "fire")
                          {
                              policy.fireSeconds = row.Number(5, 60);
                              policy.spreadSeconds = row.Number(.5f, 5);
                              policy.damage = row.Number(1, 15);
                              policy.fireLimit = row.Integer(8, 96);
                          }
                          else if (command == "brood")
                          {
                              policy.spawnCount = row.Integer(1, MeteorPoolSize);
                          }
                          else
                          {
                              ContentData::Require(false, "unknown meteor policy");
                          }
                      });
    ContentData::Require(seen.count("schedule") && seen.count("fire") && seen.count("brood"),
                         "meteor policy requires schedule, fire and brood");
    return policy;
}

void LevelOne::PrepareMeteorPool()
{
    if (std::any_of(enemies.begin(), enemies.end(),
                    [](const Enemy& enemy)
                    {
                        return enemy.meteor;
                    }))
    {
        return;
    }
    for (int index = 0; index < MeteorPoolSize; ++index)
    {
        Enemy enemy(this);
        enemy.type = content.enemies[index % content.enemies.size()];
        enemy.meteor = enemy.meteorDormant = enemy.dead = true;
        enemy.maximumHealth = enemy.type.health;
        enemy.SetPosition(player.x, player.y);
        enemy.homeX = enemy.x;
        enemy.homeY = enemy.y;
        enemy.route = {enemy.x, enemy.y};
        enemy.SetActive(false);
        enemies.push_back(enemy);
    }
}

bool LevelOne::IgniteCell(int x, int y)
{
    const auto cell = std::make_pair(x, y);
    if (meteorState.fires.size() >= static_cast<std::size_t>(meteorPolicy.fireLimit) ||
        meteorState.burned.size() >= 512 || map.Tile(x, y) == 2 ||
        !map.CanStand(x + .5f, y + .5f) ||
        std::hypot(x + .5f - meteorState.impact.x, y + .5f - meteorState.impact.y) > 14 ||
        std::find(meteorState.burned.begin(), meteorState.burned.end(), cell) !=
            meteorState.burned.end())
    {
        return false;
    }
    meteorState.burned.push_back(cell);
    meteorState.fires.push_back({x, y, meteorPolicy.fireSeconds});
    return true;
}

void LevelOne::MeteorImpact()
{
    const Point center = meteorState.impact;
    for (int y = -2; y <= 2; ++y)
    {
        for (int x = -2; x <= 2; ++x)
        {
            if (x * x + y * y <= 5)
            {
                IgniteCell(int(center.x) + x, int(center.y) + y);
            }
        }
    }
    int spawned = 0;
    for (auto& enemy : enemies)
    {
        if (!enemy.meteor || (!enemy.meteorDormant && !enemy.dead) ||
            spawned >= meteorPolicy.spawnCount)
        {
            continue;
        }
        bool placed = false;
        for (int attempt = 0; attempt < 16 && !placed; ++attempt)
        {
            const float angle = float(PopulationRandom() % 6283) * .001f;
            const float radius = 5.f + float(PopulationRandom() % 40) * .1f;
            Point point{center.x + std::cos(angle) * radius, center.y + std::sin(angle) * radius};
            if (!map.CanStand(point.x, point.y, .4f) ||
                std::hypot(point.x - player.x, point.y - player.y) < 5)
            {
                continue;
            }
            const bool occupied =
                std::any_of(enemies.begin(), enemies.end(),
                            [&](const Enemy& other)
                            {
                                return other.IsActive() && !other.dead &&
                                       std::hypot(other.x - point.x, other.y - point.y) < 1.2f;
                            });
            if (occupied)
            {
                continue;
            }
            enemy.SetPosition(point.x, point.y);
            enemy.homeX = point.x;
            enemy.homeY = point.y;
            enemy.route = point;
            enemy.dead = enemy.meteorDormant = false;
            enemy.health = enemy.maximumHealth;
            enemy.collapse = enemy.windup = enemy.strikeTime = enemy.flash = 0;
            enemy.attackPattern = -1;
            enemy.targetKind = 0;
            enemy.targetIndex = -1;
            enemy.cooldown = .8f;
            enemy.decisionTime = .1f * spawned;
            enemy.SetActive(true);
            enemy.SetVisible(true);
            enemy.SetTickEnabled(true);
            enemy.SetRenderPasses(ActorPassBit(ActorPass::Shadow) | ActorPassBit(ActorPass::World) |
                                  ActorPassBit(ActorPass::Overlay));
            ++spawned;
            placed = true;
        }
    }
    Notify("핏빛 운석 착탄! 화재가 번지고 변이체 " + std::to_string(spawned) +
           "마리가 출현했습니다.");
    Profile::Event("meteor_impact", "serial=" + std::to_string(meteorState.serial) +
                                        " x=" + std::to_string(center.x) +
                                        " y=" + std::to_string(center.y) +
                                        " spawned=" + std::to_string(spawned));
}

void LevelOne::UpdateDisasters(float dt)
{
    PROFILE_SCOPE(WorldSimulation);
    if (meteorState.phase == 0)
    {
        meteorState.timer = std::max(0.f, meteorState.timer - dt);
        if (meteorState.timer == 0 && meteorState.fires.empty())
        {
            for (int attempt = 0; attempt < 32; ++attempt)
            {
                const float angle = float(PopulationRandom() % 6283) * .001f;
                const float distance = 9.f + float(attempt % 5);
                const Point target{player.x + std::cos(angle) * distance,
                                   player.y + std::sin(angle) * distance};
                const bool occupied = std::any_of(
                    society.Npcs().begin(), society.Npcs().end(),
                    [&](const WorldSociety::Npc& npc)
                    {
                        return npc.Alive() && std::hypot(npc.x - target.x, npc.y - target.y) < 3;
                    });
                if (occupied || !map.CanStand(target.x, target.y, 1) ||
                    map.Tile(int(target.x), int(target.y)) == 2)
                {
                    continue;
                }
                meteorState.impact = target;
                meteorState.phase = 1;
                meteorState.elapsed = 0;
                meteorState.burned.clear();
                ++meteorState.serial;
                Notify("하늘에서 핏빛 운석이 떨어집니다. 붉은 착탄 예고에서 벗어나세요!");
                Profile::Event("meteor_falling", "serial=" + std::to_string(meteorState.serial));
                break;
            }
            if (meteorState.phase == 0)
            {
                meteorState.timer = 5;
            }
        }
    }
    else
    {
        meteorState.elapsed += dt;
        if (meteorState.phase == 1 && meteorState.elapsed >= meteorPolicy.fallSeconds)
        {
            meteorState.phase = 2;
            meteorState.elapsed = 0;
            MeteorImpact();
        }
        else if (meteorState.phase == 2 && meteorState.elapsed >= 3)
        {
            meteorState.phase = 0;
            meteorState.timer = meteorPolicy.interval;
        }
    }
    for (auto& fire : meteorState.fires)
    {
        fire.remaining -= dt;
    }
    meteorState.fires.erase(std::remove_if(meteorState.fires.begin(), meteorState.fires.end(),
                                           [](const FireCell& fire)
                                           {
                                               return fire.remaining <= 0;
                                           }),
                            meteorState.fires.end());
    meteorState.spreadClock += dt;
    if (meteorState.spreadClock >= meteorPolicy.spreadSeconds)
    {
        meteorState.spreadClock = 0;
        const std::size_t count = meteorState.fires.size();
        int added = 0;
        constexpr int dx[] = {1, 0, -1, 0}, dy[] = {0, 1, 0, -1};
        for (std::size_t index = 0; index < count && added < 8; ++index)
        {
            const FireCell fire = meteorState.fires[index];
            const int direction = int(PopulationRandom() % 4);
            added += IgniteCell(fire.x + dx[direction], fire.y + dy[direction]);
        }
        if (added > 0)
        {
            Profile::Event("meteor_fire_spread",
                           "new_cells=" + std::to_string(added) +
                               " active_cells=" + std::to_string(meteorState.fires.size()));
        }
    }
    meteorState.damageClock += dt;
    if (meteorState.damageClock < 1)
    {
        return;
    }
    meteorState.damageClock = 0;
    const auto burning = [&](float x, float y)
    {
        return std::any_of(meteorState.fires.begin(), meteorState.fires.end(),
                           [&](const FireCell& cell)
                           {
                               return int(std::floor(x)) == cell.x && int(std::floor(y)) == cell.y;
                           });
    };
    if (burning(player.x, player.y))
    {
        DamagePlayer(int(meteorPolicy.damage));
    }
    for (std::size_t index = 0; index < society.Npcs().size(); ++index)
    {
        const auto& npc = society.Npcs()[index];
        if (npc.Alive() && burning(npc.x, npc.y))
        {
            society.WildlifeDamage("운석 화재", int(index), meteorPolicy.damage, simulation);
        }
    }
    for (auto& enemy : enemies)
    {
        if (enemy.IsActive() && !enemy.dead && burning(enemy.x, enemy.y))
        {
            enemy.health = std::max(0, enemy.health - int(meteorPolicy.damage));
            enemy.flash = .18f;
            if (enemy.health == 0)
            {
                Kill(enemy, false);
            }
        }
    }
}

void LevelOne::DrawDisasters(Renderer& renderer, ActorPass pass)
{
    const Vec3 ground{meteorState.impact.x,
                      Terrain3D::Height(meteorState.impact.x, meteorState.impact.y),
                      meteorState.impact.y};
    if (meteorState.phase == 1)
    {
        const float progress = std::clamp(meteorState.elapsed / meteorPolicy.fallSeconds, 0.f, 1.f);
        const float remaining = 1.f - progress;
        const Vec3 position = ground + Vec3{remaining * 9, remaining * 32, -remaining * 5};
        if (pass == ActorPass::World)
        {
            meshCache3D.Draw(renderer, meshCache3D.Find("ResourceRock"), position, time * 2.3f,
                             1.4f, {}, Color(.64f, .22f, .13f));
        }
        else if (pass == ActorPass::Effects)
        {
            DrawGroundRing(renderer, meteorState.impact, 3.1f, Color(1.6f, .18f, .08f, .8f),
                           progress, .06f);
            for (int index = 0; index < 7; ++index)
            {
                const float behind = float(index) * .65f;
                const Vec3 plume = position + Vec3{behind * .3f, behind, -behind * .18f};
                renderer.Effect3D(WorldEffect::Plume,
                                  ViewEffectQuad(plume, 2.2f + index * .23f, 3.5f, time + index),
                                  Color(2.1f, .37f + index * .02f, .07f, .85f - index * .08f),
                                  progress);
            }
            renderer.Effect3D(WorldEffect::Flare, ViewEffectQuad(position, 3.4f, 3.4f),
                              Color(2.6f, 1.1f, .18f, .9f), progress);
            renderer.EffectLight3D(position, Color(3, .8f, .16f), 8);
        }
    }
    if (pass != ActorPass::Effects)
    {
        return;
    }
    if (meteorState.phase == 2)
    {
        const float phase = meteorState.elapsed / 3;
        DrawGroundRing(renderer, meteorState.impact, 6.5f, Color(2.3f, .7f, .12f, 1 - phase), phase,
                       .14f);
        renderer.Effect3D(WorldEffect::Flare, ViewEffectQuad(ground + Vec3{0, 1, 0}, 8, 8),
                          Color(2.4f, .48f, .11f, 1 - phase), phase);
    }
    for (const auto& fire : meteorState.fires)
    {
        const Vec3 position{fire.x + .5f, Terrain3D::Height(fire.x + .5f, fire.y + .5f),
                            fire.y + .5f};
        if (!renderer.Camera().Visible(position - Vec3{2, 1, 2}, position + Vec3{2, 4, 2}))
        {
            continue;
        }
        const float flicker = .86f + .14f * std::sin(time * 9 + fire.x * 3.f + fire.y);
        const float alpha = std::min(1.f, fire.remaining / 3);
        renderer.Effect3D(WorldEffect::Plume,
                          ViewEffectQuad(position + Vec3{0, .9f, 0}, 1.35f, 2.4f * flicker),
                          Color(1.8f, .41f, .05f, .84f * alpha), time * .2f);
        renderer.Effect3D(WorldEffect::Spark,
                          ViewEffectQuad(position + Vec3{.17f, 1.2f * flicker, 0}, .19f, .8f),
                          Color(2.2f, 1.05f, .17f, alpha), time * .3f);
        if ((fire.x + fire.y) % 4 == 0)
        {
            renderer.EffectLight3D(position + Vec3{0, .8f, 0},
                                   Color(1.2f * alpha, .27f * alpha, .03f), 3.5f);
        }
    }
}
