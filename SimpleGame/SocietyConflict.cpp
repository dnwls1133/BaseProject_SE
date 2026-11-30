#include "stdafx.h"
#include "WorldSociety.h"
#include "WorldSimulation.h"
#include "RandomLevelMap.h"
#include "LevelData.h"
#include "ContentData.h"
#include "Profiler.h"
#include <algorithm>
#include <array>
#include <cmath>

const WorldSociety::Contamination* WorldSociety::ContaminationAt(float x, float y) const
{
    if (!conflictEnabled || x < 0 || y < 0 || x >= worldWidth || y >= worldHeight)
    {
        return nullptr;
    }
    return &contamination[int(y / conflictCell) * contaminationWidth + int(x / conflictCell)];
}

WorldSociety::CellBounds WorldSociety::ContaminationBounds(Point center, float radius) const
{
    if (contaminationWidth == 0)
    {
        return {0, 0, -1, -1};
    }
    const int height = static_cast<int>(contamination.size()) / contaminationWidth;
    return {std::max(0, int(std::floor((center.x - radius) / conflictCell))),
            std::max(0, int(std::floor((center.y - radius) / conflictCell))),
            std::min(contaminationWidth - 1, int((center.x + radius) / conflictCell)),
            std::min(height - 1, int((center.y + radius) / conflictCell))};
}

bool WorldSociety::IsHive(int index) const
{
    return conflictEnabled && index >= 0 && index < int(npcs.size()) &&
           npcs[index].faction == hiveFaction;
}

bool WorldSociety::FactionsHostile(int first, int second) const
{
    const int count = static_cast<int>(diplomacy.size());
    return first >= 0 && first < count && second >= 0 && second < count && first != second &&
           (FactionAttitude(first, second) < rules.hostility ||
            FactionAttitude(second, first) < rules.hostility);
}

const char* WorldSociety::AttackPatternName(int pattern) const
{
    static const char* names[] = {"대기",      "횡베기",    "관통 찌르기", "정화 화염",
                                  "도약 습격", "포자 투사", "분쇄 강타",   "감염 포낭"};
    return names[std::clamp(pattern, 0, 7)];
}

void WorldSociety::LoadConflict(const std::string& root, const std::string& file,
                                const LevelData& level)
{
    if (file.empty())
    {
        return;
    }
    using ContentData::Require;
    const auto path = ContentData::Path(root, file);
    const auto text = ContentData::Read(path);
    for (unsigned char byte : text)
    {
        signature = (signature ^ byte) * 16777619u;
    }
    std::set<std::string> seen;
    ContentData::Rows(path, text,
                      [&](const std::string& command, ContentData::Row& row)
                      {
                          if (command == "rules")
                          {
                              Require(seen.insert(command).second, "duplicate conflict rules");
                              knightFaction = FactionIndex(row.Word());
                              hiveFaction = FactionIndex(row.Word());
                              Require(knightFaction >= 0 && hiveFaction >= 0 &&
                                          knightFaction != hiveFaction,
                                      "conflict requires distinct knight and hive factions");
                              conflictCell = row.Number(2, 8);
                              spreadRate = row.Number(.005f, .3f);
                              scarSeconds = row.Number(5, 180);
                              contaminationWidth = int(std::ceil(level.width / conflictCell));
                              contamination.resize(contaminationWidth *
                                                   int(std::ceil(level.height / conflictCell)));
                          }
                          else if (command == "attack")
                          {
                              const int pattern = row.Integer(1, 7);
                              Require(seen.insert("attack:" + std::to_string(pattern)).second,
                                      "duplicate pattern");
                              auto& a = conflictAttacks[pattern];
                              a.range = row.Number(1, 12);
                              a.radius = row.Number(.3f, 5);
                              a.windup = row.Number(.3f, 3);
                              a.cooldown = row.Number(.5f, 10);
                              a.damage = row.Number(.1f, 3);
                          }
                          else if (command == "unit")
                          {
                              const int n = NpcIndex(row.Word());
                              Require(n >= 0 && seen.insert("unit:" + npcs[n].id).second,
                                      "invalid conflict unit");
                              npcs[n].combatClass = row.Integer(0, 7);
                              npcs[n].health = row.Number(40, 100);
                          }
                          else if (command == "seed")
                          {
                              Require(!contamination.empty(), "conflict rules must precede seed");
                              const float x = row.Number(0, float(level.width - 1));
                              const float y = row.Number(0, float(level.height - 1));
                              const float radius = row.Number(1, 30);
                              for (int i = 0; i < int(contamination.size()); ++i)
                              {
                                  const float cx = (i % contaminationWidth + .5f) * conflictCell;
                                  const float cy = (i / contaminationWidth + .5f) * conflictCell;
                                  if (std::hypot(cx - x, cy - y) <= radius)
                                  {
                                      contamination[i].density = .8f;
                                  }
                              }
                          }
                          else
                          {
                              Require(false, "unknown conflict record: " + command);
                          }
                      });
    Require(seen.count("rules") != 0, "missing conflict rules");
    for (int pattern = 1; pattern <= 7; ++pattern)
    {
        Require(seen.count("attack:" + std::to_string(pattern)) != 0, "missing attack pattern");
    }
    for (const auto& n : npcs)
    {
        Require(seen.count("unit:" + n.id) != 0, "missing unit profile: " + n.id);
        Require(n.faction != hiveFaction || n.combatClass >= 4, "hive requires biological profile");
        Require(n.faction == hiveFaction || n.combatClass <= 3, "invalid human combat profile");
        Require(n.faction == knightFaction || n.combatClass != 3,
                "only the knight faction uses purification units");
    }
    diplomacy[knightFaction][hiveFaction] = diplomacy[hiveFaction][knightFaction] = -100;
    conflictObjectives.clear();
    for (const auto& region : level.regions)
    {
        if (region.villageRadius > 0)
        {
            const int objective = RegionIndex(region.id);
            Require(objective >= 0, "unknown conflict settlement: " + region.id);
            conflictObjectives.push_back(objective);
        }
    }
    if (conflictObjectives.empty())
    {
        for (const auto& faction : factions)
        {
            conflictObjectives.push_back(faction.home);
        }
    }
    conflictEnabled = true;
}

void WorldSociety::BurnContamination(Point center, float radius, int actor)
{
    int changed = 0;
    const float reach = radius + conflictCell * .5f;
    const auto bounds = ContaminationBounds(center, reach);
    for (int y = bounds.top; y <= bounds.bottom; ++y)
    {
        for (int x = bounds.left; x <= bounds.right; ++x)
        {
            auto& cell = contamination[y * contaminationWidth + x];
            const float dx = (x + .5f) * conflictCell - center.x;
            const float dy = (y + .5f) * conflictCell - center.y;
            if (cell.density > .01f && dx * dx + dy * dy <= reach * reach)
            {
                ++changed;
                cell.density = 0;
                cell.scar = scarSeconds;
                cell.fire = 3;
            }
        }
    }
    if (changed)
    {
        Record("contamination_burn", npcs[actor].id, "terrain", std::to_string(changed), "0",
               "소각으로 오염 제거 · 재확산 지연");
    }
}

void WorldSociety::PrepareConflictTopology(const RandomLevelMap& map)
{
    contaminationStand.clear();
    contaminationEdges.clear();
    contaminationRegions.clear();
    if (!conflictEnabled)
    {
        return;
    }
    PROFILE_SCOPE(ConflictTopology);
    Profile::Add(Profile::Metric::ConflictTopologyBuilds);
    contaminationStand.resize(contamination.size());
    contaminationEdges.resize(contamination.size());
    contaminationRegions.resize(regions.size());
    contaminationNext.resize(contamination.size());
    for (int i = 0; i < int(contamination.size()); ++i)
    {
        const float x = (i % contaminationWidth + .5f) * conflictCell;
        const float y = (i / contaminationWidth + .5f) * conflictCell;
        contaminationStand[i] = map.CanStand(x, y);
    }
    for (std::size_t r = 0; r < regions.size(); ++r)
    {
        const auto& region = regions[r];
        const auto bounds = ContaminationBounds({region.x, region.y}, 15);
        for (int y = bounds.top; y <= bounds.bottom; ++y)
        {
            for (int x = bounds.left; x <= bounds.right; ++x)
            {
                const float dx = (x + .5f) * conflictCell - region.x;
                const float dy = (y + .5f) * conflictCell - region.y;
                if (dx * dx + dy * dy < 15 * 15)
                {
                    contaminationRegions[r].push_back(y * contaminationWidth + x);
                }
            }
        }
    }
}

void WorldSociety::TickContamination(float dt, WorldSimulation& world, const RandomLevelMap& map)
{
    if (!conflictEnabled)
    {
        return;
    }
    PROFILE_SCOPE(ConflictField);
    conflictClock += dt;
    if (conflictClock < 1)
    {
        return;
    }
    // Fixed simulation seconds, independent of view culling and accelerated calendar time.
    conflictClock -= 1;
    if (contaminationStand.size() != contamination.size())
    {
        PrepareConflictTopology(map);
    }
    auto& next = contaminationNext;
    next = contamination;
    int dirty = 0, burning = 0;
    const std::array<int, 4> offsets{-1, 1, -contaminationWidth, contaminationWidth};
    for (int i = 0; i < int(contamination.size()); ++i)
    {
        auto& cell = next[i];
        cell.fire = std::max(0.f, cell.fire - 1);
        cell.scar = std::max(0.f, cell.scar - 1);
        if (!contaminationStand[i])
        {
            cell.density = 0;
            continue;
        }
        if (cell.scar <= 0)
        {
            float sourceDensity = contamination[i].density;
            for (int direction = 0; direction < static_cast<int>(offsets.size()); ++direction)
            {
                const int j = i + offsets[direction];
                if (j < 0 || j >= int(contamination.size()) ||
                    contamination[j].density - .45f <= sourceDensity ||
                    std::abs(j % contaminationWidth - i % contaminationWidth) > 1)
                {
                    continue;
                }
                // Cache line of travel when a neighboring cell can actually spread here.
                const auto passable = static_cast<unsigned char>(1u << direction);
                const auto checked = static_cast<unsigned char>(1u << (direction + 4));
                auto& edges = contaminationEdges[i];
                if (!(edges & checked))
                {
                    edges |= checked;
                    if (map.CanTravel((i % contaminationWidth + .5f) * conflictCell,
                                      (i / contaminationWidth + .5f) * conflictCell,
                                      (j % contaminationWidth + .5f) * conflictCell,
                                      (j / contaminationWidth + .5f) * conflictCell))
                    {
                        edges |= passable;
                    }
                }
                if (edges & passable)
                {
                    sourceDensity = contamination[j].density - .45f;
                }
            }
            cell.density = std::min(1.f, cell.density + sourceDensity * spreadRate);
        }
        dirty += cell.density > .02f;
        burning += cell.fire > 0;
    }
    contamination.swap(next);
    for (int i = 0; i < int(npcs.size()); ++i)
    {
        auto& n = npcs[i];
        if (!n.Alive())
        {
            continue;
        }
        const int cell = int(n.y / conflictCell) * contaminationWidth + int(n.x / conflictCell);
        if (cell < 0 || cell >= int(contamination.size()))
        {
            continue;
        }
        if (IsHive(i) && contamination[cell].fire > 0)
        {
            Damage(-1, i, 4, world, "정화 화염");
        }
        if (IsHive(i) && n.combatClass == 7 && contamination[cell].scar <= 0)
        {
            contamination[cell].density = std::min(1.f, contamination[cell].density + .12f);
        }
    }
    for (std::size_t r = 0; r < regions.size(); ++r)
    {
        auto& region = regions[r];
        float sum = 0;
        const auto& cells = contaminationRegions[r];
        for (int i : cells)
        {
            sum += contamination[i].density;
        }
        region.hive = cells.empty() ? 0 : sum / static_cast<float>(cells.size());
        if (world.Minute() != minute)
        {
            const auto* state = world.FindRegion(region.id);
            if (state)
            {
                world.ChangeRegion(region.id, 0, region.hive - state->infection, "contamination",
                                   "오염 지대의 실제 피복률 반영");
            }
        }
    }
    Profile::Set(Profile::Metric::ContaminatedCells, dirty);
    Profile::Set(Profile::Metric::BurningCells, burning);
}
