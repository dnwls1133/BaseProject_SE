#include "stdafx.h"
#include "Profiler.h"
#include "LevelData.h"
#include "ContentData.h"
#include <algorithm>
#include <iterator>
#include <set>
#include <utility>

using ContentData::Require;
using ContentData::Row;

namespace
{
Color ReadColor(Row& row, bool alpha = false, float maximum = 2.f)
{
    float r = row.Number(0, maximum), g = row.Number(0, maximum), b = row.Number(0, maximum);
    return Color(r, g, b, alpha ? row.Number(0, 1) : 1);
}

PlayerSkillDefinition::Effect ReadSkillEffect(const std::string& name)
{
    using Effect = PlayerSkillDefinition::Effect;
    constexpr std::pair<const char*, Effect> names[] = {
        {"sweep", Effect::Sweep}, {"bolt", Effect::Bolt}, {"area", Effect::Area},
        {"heal", Effect::Heal}, {"pierce", Effect::Pierce}, {"nova", Effect::Nova},
        {"dash", Effect::Dash}, {"ward", Effect::Ward}, {"chain", Effect::Chain},
        {"volley", Effect::Volley}, {"drain", Effect::Drain}, {"pulse", Effect::Pulse}};
    for (const auto& entry : names)
    {
        if (name == entry.first)
        {
            return entry.second;
        }
    }
    throw std::runtime_error("unknown player skill effect: " + name);
}
} // namespace

const SkillVisual* LevelData::FindSkillVisual(int id) const
{
    const auto found = std::lower_bound(skillVisuals.begin(), skillVisuals.end(), id,
                                        [](const SkillVisual& visual, int wanted)
                                        {
                                            return visual.id < wanted;
                                        });
    return found != skillVisuals.end() && found->id == id ? &*found : nullptr;
}

const EnemyDefinition& LevelData::Enemy(const std::string& id) const
{
    auto found = std::find_if(enemies.begin(), enemies.end(),
                              [&](const EnemyDefinition& item)
                              {
                                  return item.id == id;
                              });
    Require(found != enemies.end(), sourceFile + ": unknown enemy: " + id);
    return *found;
}

const PropDefinition& LevelData::Prop(const std::string& id) const
{
    auto found = std::find_if(props.begin(), props.end(),
                              [&](const PropDefinition& item)
                              {
                                  return item.id == id;
                              });
    Require(found != props.end(), sourceFile + ": unknown prop: " + id);
    return *found;
}

void LevelData::Load(const std::string& root, const std::string& relative, const ModelCache& models)
{
    PROFILE_SCOPE(LevelLoad);
    LevelData loaded;
    std::string enemyFile, propFile, ruleFile;
    std::set<std::string> singleton;
    std::string path = ContentData::Path(root, relative);
    loaded.sourceFile = path;
    auto once = [&](const std::string& command)
    {
        Require(singleton.insert(command).second, "duplicate record: " + command);
    };
    ContentData::Load(
        path,
        [&](const std::string& command, Row& row)
        {
            if (command == "size")
            {
                once(command);
                loaded.width = row.Integer(24, MaxAxisTiles);
                loaded.height = row.Integer(24, MaxAxisTiles);
                Require(loaded.width * loaded.height <= MaxWorldTiles,
                        "world exceeds the total tile limit");
            }
            else if (command == "start")
            {
                once(command);
                loaded.startX = row.Integer(2, MaxAxisTiles - 3);
                loaded.startY = row.Integer(2, MaxAxisTiles - 3);
            }
            else if (command == "title" || command == "introduction" || command == "enemies" ||
                     command == "props" || command == "rules" || command == "simulation" ||
                     command == "society")
            {
                once(command);
                std::string value = row.Word();
                if (command == "title")
                {
                    loaded.title = value;
                }
                else if (command == "introduction")
                {
                    loaded.introduction = value;
                }
                else if (command == "society")
                {
                    loaded.societyFile = value;
                }
                else if (command == "simulation")
                {
                    loaded.simulationFile = value;
                }
                else if (command == "enemies")
                {
                    enemyFile = value;
                }
                else if (command == "props")
                {
                    propFile = value;
                }
                else
                {
                    ruleFile = value;
                }
            }
            else if (command == "goal")
            {
                once(command);
                loaded.goalLevel = row.Integer(1, 100);
                loaded.goalPickups = row.Integer(0, 10000);
                loaded.goalAllocated = row.Integer(0, 100);
            }
            else if (command == "region")
            {
                RegionDefinition region;
                region.id = row.Word();
                Require(singleton.insert("region:" + region.id).second, "duplicate region");
                region.style = row.Integer(0, 5);
                region.name = row.Word();
                region.x = row.Integer(2, MaxAxisTiles - 3);
                region.y = row.Integer(2, MaxAxisTiles - 3);
                region.radiusX = row.Integer(2, 40);
                region.radiusY = row.Integer(2, 40);
                region.floor = ReadColor(row);
                region.water = ReadColor(row);
                region.fog = ReadColor(row, true);
                int count = row.Integer(0, 16);
                for (int i = 0; i < count; ++i)
                {
                    region.population.push_back(row.Word());
                }
                loaded.regions.push_back(region);
                Require(loaded.regions.size() <= 64, "too many regions");
            }
            else if (command == "village")
            {
                const std::string id = row.Word();
                auto it = std::find_if(loaded.regions.begin(), loaded.regions.end(),
                                       [&](const RegionDefinition& r)
                                       {
                                           return r.id == id;
                                       });
                Require(it != loaded.regions.end() && singleton.insert("village:" + id).second,
                        "unknown/duplicate village: " + id);
                it->villageRadius = row.Number(6, 24);
                it->residents = row.Integer(1, 100);
            }
            else if (command == "wilderness")
            {
                once(command);
                loaded.wildernessCount = row.Integer(1, 512);
                loaded.respawnSeconds = row.Number(1, 60);
                loaded.respawnRelocation = row.Number(4, 64);
                loaded.spawnPlayerClearance = row.Number(10, 64);
                const int count = row.Integer(1, 16);
                for (int i = 0; i < count; ++i)
                {
                    loaded.wildernessSpecies.push_back(row.Word());
                }
            }
            else if (command == "patch")
            {
                TerrainPatch patch;
                patch.tile = row.Integer(0, 4);
                patch.x = row.Integer(1, MaxAxisTiles - 2);
                patch.y = row.Integer(1, MaxAxisTiles - 2);
                patch.rx = row.Integer(1, 40);
                patch.ry = row.Integer(1, 40);
                loaded.patches.push_back(patch);
            }
            else if (command == "road")
            {
                WorldRoad road;
                road.ax = row.Integer(2, MaxAxisTiles - 3);
                road.ay = row.Integer(2, MaxAxisTiles - 3);
                road.bx = row.Integer(2, MaxAxisTiles - 3);
                road.by = row.Integer(2, MaxAxisTiles - 3);
                road.radius = row.Integer(1, 4);
                loaded.roads.push_back(road);
            }
            else if (command == "place" || command == "lamp" || command == "lore")
            {
                PropPlacement prop;
                prop.id = row.Word();
                prop.x = row.Number(1, MaxAxisTiles - 2);
                prop.y = row.Number(1, MaxAxisTiles - 2);
                prop.scale = row.Number(.5f, 1.3f);
                prop.facing = static_cast<float>(row.Integer(-1, 1));
                Require(prop.facing != 0, "facing must be -1 or 1");
                if (command == "lamp")
                {
                    prop.light = ReadColor(row);
                }
                if (command == "lore")
                {
                    prop.title = row.Word();
                    prop.note = row.Word();
                    Require(!prop.title.empty() && !prop.note.empty(), "empty lore record");
                }
                loaded.placements.push_back(prop);
            }
            else if (command == "scatter")
            {
                PropScatter scatter;
                scatter.id = row.Word();
                scatter.x = row.Integer(2, MaxAxisTiles - 3);
                scatter.y = row.Integer(2, MaxAxisTiles - 3);
                scatter.rx = row.Integer(1, 96);
                scatter.ry = row.Integer(1, 96);
                scatter.count = row.Integer(1, 100);
                scatter.spacing = row.Number(1.5f, 8);
                loaded.scatter.push_back(scatter);
            }
            else
            {
                Require(false, "unknown world record: " + command);
            }
        });
    for (const char* required :
         {"size", "start", "title", "introduction", "enemies", "props", "rules", "goal"})
    {
        Require(singleton.count(required) != 0, path + ": missing " + required);
    }
    auto inside = [&](float x, float y)
    {
        return x >= 2 && y >= 2 && x < loaded.width - 2 && y < loaded.height - 2;
    };
    Require(inside(loaded.startX, loaded.startY) && !loaded.regions.empty(),
            path + ": invalid start/regions");

    std::set<std::string> ids;
    ContentData::Load(ContentData::Path(root, enemyFile),
                      [&](const std::string& command, Row& row)
                      {
                          if (command == "slam" || command == "motion" || command == "roll")
                          {
                              const auto id = row.Word();
                              auto enemy = std::find_if(loaded.enemies.begin(), loaded.enemies.end(),
                                                        [&](const auto& entry)
                                                        {
                                                            return entry.id == id;
                                                        });
                              Require(enemy != loaded.enemies.end(), "unknown attack enemy: " + id);
                              if (command == "slam")
                              {
                                  Require(enemy->slamRadius == 0, "duplicate slam: " + id);
                                  enemy->slamRadius = row.Number(enemy->range, 4);
                              }
                              else if (command == "roll")
                              {
                                  Require(enemy->tumbleRecovery == 0, "duplicate roll: " + id);
                                  Require(!enemy->strikeClip.empty() && enemy->lungeDistance > 0,
                                          "roll requires a lunge motion: " + id);
                                  enemy->tumbleRecovery = row.Number(.30f, 1.f);
                              }
                              else
                              {
                                  Require(enemy->strikeClip.empty(), "duplicate motion: " + id);
                                  enemy->strikeClip = row.Word();
                                  Require(!enemy->strikeClip.empty(), "missing strike clip: " + id);
                                  enemy->clipContact = row.Number(.1f, .9f);
                                  enemy->lungeDistance = row.Number(0, enemy->range * 2.5f);
                              }
                              return;
                          }
                          if (command == "rival")
                          {
                              const std::string a = row.Word(), b = row.Word();
                              Require(a != b, "self rival is invalid");
                              loaded.Enemy(a);
                              loaded.Enemy(b);
                              for (auto& definition : loaded.enemies)
                              {
                                  if (definition.id == a || definition.id == b)
                                  {
                                      const std::string other = definition.id == a ? b : a;
                                      Require(std::find(definition.rivals.begin(),
                                                        definition.rivals.end(),
                                                        other) == definition.rivals.end(),
                                              "duplicate rival");
                                      definition.rivals.push_back(other);
                                  }
                              }
                              return;
                          }
                          Require(command == "enemy", "enemy record required");
                          EnemyDefinition enemy;
                          enemy.id = row.Word();
                          enemy.name = row.Word();
                          enemy.modelName = row.Word();
                          Require(ids.insert(enemy.id).second, "duplicate enemy ID");
                          enemy.model = models.Find(enemy.modelName);
                          enemy.health = row.Integer(1, 100000);
                          enemy.attack = row.Integer(1, 10000);
                          enemy.defense = row.Integer(0, 10000);
                          enemy.experience = row.Integer(1, 10000);
                          enemy.speed = row.Number(.1f, 8);
                          enemy.windup = row.Number(.2f, 5);
                          enemy.cooldown = row.Number(.2f, 10);
                          enemy.range = row.Number(.5f, 2);
                          enemy.gait = row.Number(.1f, 12);
                          enemy.shadow = row.Number(20, 160);
                          enemy.barHeight = row.Number(30, 150);
                          enemy.aggro = row.Integer(2, 24);
                          loaded.enemies.push_back(enemy);
                      });
    // Optional combat tuning does not change the topology signature of existing saves.
    const auto enemyAttacks = ContentData::Path(root, enemyFile + ".patterns");
    if (std::filesystem::exists(enemyAttacks))
    {
        ContentData::Load(enemyAttacks, [&](const std::string& command, Row& row)
        {
            Require(command == "attack", "attack record required");
            const auto species = row.Word();
            auto enemy = std::find_if(loaded.enemies.begin(), loaded.enemies.end(),
                                      [&](const auto& entry) { return entry.id == species; });
            Require(enemy != loaded.enemies.end(), "unknown attack enemy: " + species);
            auto& attacks = enemy->attacks;
            EnemyAttackDefinition attack;
            attack.id = row.Word();
            Require(attack.id != "-" && attacks.size() < 8 &&
                        std::none_of(attacks.begin(), attacks.end(), [&](const auto& entry)
                        { return entry.id == attack.id; }),
                    "duplicate, reserved, or excessive enemy attack ID: " + attack.id);
            using Shape = EnemyAttackDefinition::Shape;
            const auto shape = row.Word();
            const std::pair<const char*, Shape> shapes[] = {
                {"cone", Shape::Cone}, {"line", Shape::Line}, {"ring", Shape::Ring},
                {"cross", Shape::Cross}, {"burst", Shape::Burst}, {"fan", Shape::Fan}};
            const auto found = std::find_if(std::begin(shapes), std::end(shapes),
                                            [&](const auto& entry) { return entry.first == shape; });
            Require(found != std::end(shapes), "unknown enemy attack shape: " + shape);
            attack.shape = found->second;
            attack.clip = row.Word();
            attack.minDistance = row.Number(0, float(enemy->aggro));
            attack.maxDistance = row.Number(attack.minDistance, float(enemy->aggro));
            attack.reach = row.Number(.25f, 8);
            const float minimumWidth = attack.shape == Shape::Burst ? 0.f : .1f;
            const float maximumWidth = attack.shape == Shape::Cone ? 1.55f :
                                       attack.shape == Shape::Burst ? 0.f : attack.reach - .1f;
            attack.width = row.Number(minimumWidth, maximumWidth);
            if (attack.shape != Shape::Burst)
            {
                Require(attack.maxDistance <= attack.reach, "attack cannot reach its start distance");
            }
            if (attack.shape == Shape::Ring)
            {
                Require(attack.minDistance >= attack.width, "ring starts inside its safe center");
            }
            attack.power = row.Number(.1f, 3);
            attack.windup = row.Number(.2f, 5);
            attack.recovery = row.Number(.24f, 2);
            attack.cooldown = row.Number(.2f, 10);
            attack.contact = row.Number(.1f, .9f);
            attack.color = ReadColor(row);
            attacks.push_back(std::move(attack));
        });
    }
    ids.clear();
    ContentData::Load(
        ContentData::Path(root, propFile),
        [&](const std::string& command, Row& row)
        {
            if (command == "footprint")
            {
                const std::string id = row.Word();
                loaded.Prop(id);
                const int radius = row.Integer(1, 3);
                Require(singleton.insert("footprint:" + id).second, "duplicate footprint");
                for (auto& definition : loaded.props)
                {
                    if (definition.id == id)
                    {
                        Require(definition.blocking, "footprint requires blocker");
                        definition.footprint = radius;
                    }
                }
                return;
            }
            Require(command == "prop", "prop record required");
            PropDefinition prop;
            prop.id = row.Word();
            prop.modelName = row.Word();
            prop.role = row.Word();
            Require(ids.insert(prop.id).second, "duplicate prop ID");
            prop.model = models.Find(prop.modelName);
            Require(prop.role == "static" || prop.role == "shrine" || prop.role == "brazier" ||
                        prop.role == "fungal",
                    "unknown prop role");
            prop.ground = row.Integer(0, 1) != 0;
            prop.blocking = row.Integer(0, 1) != 0;
            prop.tall = row.Integer(0, 1) != 0;
            prop.shadow = row.Number(20, 180);
            Require(!prop.ground || !prop.blocking, "ground decoration cannot block movement");
            loaded.props.push_back(prop);
        });
    ids.clear();
    std::string abilityFile = "player.abilities";
    ContentData::Load(ContentData::Path(root, ruleFile),
                      [&](const std::string& command, Row& row)
                      {
                          Require(ids.insert(command).second, "duplicate rule record");
                          auto& r = loaded.rules;
                          if (command == "growth")
                          {
                              r.maximumLevel = row.Integer(2, 100);
                              r.experienceBase = row.Integer(1, 10000);
                              r.experienceStep = row.Integer(0, 10000);
                              r.pointsPerLevel = row.Integer(1, 10);
                              r.healthBase = row.Integer(1, 10000);
                              r.healthPerLevel = row.Integer(0, 1000);
                              r.healthPerVitality = row.Integer(1, 1000);
                              r.attackBase = row.Integer(1, 10000);
                              r.attackPerLevel = row.Integer(0, 1000);
                              r.attackPerStrength = row.Integer(1, 1000);
                              r.defenseBase = row.Integer(0, 1000);
                              r.defensePerResilience = row.Integer(1, 1000);
                              r.healing = row.Integer(1, 10000);
                          }
                          else if (command == "combat")
                          {
                              r.moveSpeed = row.Number(.5f, 8);
                              r.attackMoveSpeed = row.Number(.1f, 8);
                              r.attackRange = row.Number(.5f, 2.5f);
                              r.attackDuration = row.Number(.1f, 3);
                              r.attackCooldown = row.Number(r.attackDuration, 5);
                              r.attackHitTime = row.Number(.01f, r.attackDuration);
                              r.invulnerability = row.Number(.1f, 3);
                              r.minimumPotions = row.Integer(0, 20);
                              r.exchangeCost = row.Integer(1, 100);
                              r.dropPeriod = row.Integer(1, 100);
                          }
                          else if (command == "skills")
                          {
                              abilityFile = row.Word();
                          }
                          else
                          {
                              Require(false, "unknown rules record");
                          }
                      });
    Require(ids.count("growth") && ids.count("combat"), ruleFile + ": missing rules");
    if (!abilityFile.empty())
    {
        ids.clear();
        std::set<int> npcPatterns;
        bool visualReferences = false;
        const auto abilities = ContentData::Path(root, abilityFile);
        ContentData::Load(abilities,
                          [&](const std::string& command, Row& row)
                          {
                              if (command == "mana")
                              {
                                  Require(loaded.maximumMana == 0, "duplicate mana settings");
                                  loaded.maximumMana = row.Integer(1, 500);
                                  loaded.manaRegeneration = row.Number(0, 100);
                              }
                              else if (command == "skill")
                              {
                                  const int slot = row.Integer(1, PlayerSkillSlots) - 1;
                                  auto& skill = loaded.playerSkills[slot];
                                  Require(skill.id.empty(), "duplicate player skill slot");
                                  skill.id = row.Word();
                                  Require(ids.insert(skill.id).second, "duplicate skill ID");
                                  skill.name = row.Word();
                                  using Effect = PlayerSkillDefinition::Effect;
                                  skill.effect = ReadSkillEffect(row.Word());
                                  const bool angle = skill.effect == Effect::Sweep ||
                                                     skill.effect == Effect::Volley;
                                  const bool self = skill.effect == Effect::Heal ||
                                                    skill.effect == Effect::Ward ||
                                                    skill.effect == Effect::Nova;
                                  skill.clip = row.Word();
                                  skill.mana = row.Integer(0, 500);
                                  skill.range = row.Number(self ? 0.f : .5f, 12.f);
                                  skill.size = row.Number(.1f, angle ? 1.55f : 5.f);
                                  skill.power =
                                      row.Number(.1f, skill.effect == Effect::Ward ? .85f : 5.f);
                                  skill.windup = row.Number(.08f, 2);
                                  skill.recovery = row.Number(.1f, 1);
                                  skill.cooldown = row.Number(skill.Duration(), 60);
                                  skill.color = ReadColor(row, false, 3.f);
                                  if (row.HasValue())
                                  {
                                      skill.visual = row.Integer(0, 256);
                                      visualReferences |= skill.visual != 0;
                                      const bool multiple = skill.effect == Effect::Volley ||
                                                            skill.effect == Effect::Chain ||
                                                            skill.effect == Effect::Pulse;
                                      skill.count = row.Integer(multiple ? 2 : 1, multiple ? 5 : 1);
                                  }
                              }
                              else
                              {
                                  Require(command == "npc_magic", "unknown ability record");
                                  NpcMagicDefinition magic;
                                  magic.pattern = row.Integer(8, 31);
                                  magic.role = row.Word();
                                  Require(npcPatterns.insert(magic.pattern).second,
                                          "duplicate NPC magic pattern");
                                  magic.name = row.Word();
                                  magic.range = row.Number(1, 12);
                                  magic.radius = row.Number(.3f, 5);
                                  magic.windup = row.Number(.3f, 3);
                                  magic.cooldown = row.Number(.5f, 10);
                                  magic.damage = row.Number(.1f, 3);
                                  magic.color = ReadColor(row, false, 3.f);
                                  if (row.HasValue())
                                  {
                                      magic.visual = row.Integer(0, 256);
                                      visualReferences |= magic.visual != 0;
                                  }
                                  if (row.HasValue())
                                  {
                                      magic.shape = row.Word();
                                      Require(magic.shape == "area" || magic.shape == "line" ||
                                                  magic.shape == "cone" || magic.shape == "nova",
                                              "unknown NPC magic shape");
                                  }
                                  loaded.npcMagic.push_back(magic);
                              }
                          });
        if (visualReferences)
        {
            loaded.skillVisuals = LoadSkillVisuals(root);
        }
        for (const auto& skill : loaded.playerSkills)
        {
            Require(skill.mana <= loaded.maximumMana, abilities + ": skill costs too much mana");
            Require(skill.visual == 0 || loaded.FindSkillVisual(skill.visual),
                    abilities + ": unknown player skill VFX for " + skill.id);
        }
        for (const auto& magic : loaded.npcMagic)
        {
            Require(magic.visual == 0 || loaded.FindSkillVisual(magic.visual),
                    abilities + ": unknown NPC skill VFX for " + magic.name);
        }
    }
    Require(loaded.goalLevel <= loaded.rules.maximumLevel, path + ": unreachable level goal");
    for (const auto& region : loaded.regions)
    {
        Require(inside(region.x, region.y), path + ": region outside world");
        for (const auto& id : region.population)
        {
            loaded.Enemy(id);
        }
    }
    for (const auto& id : loaded.wildernessSpecies)
    {
        loaded.Enemy(id);
    }
    bool shrine = false;
    std::set<std::string> waystoneTitles;
    for (const auto& prop : loaded.placements)
    {
        const auto& type = loaded.Prop(prop.id);
        Require(inside(prop.x, prop.y), path + ": prop outside world");
        Require(!type.blocking ||
                    std::hypot(prop.x - loaded.startX - .5f, prop.y - loaded.startY - .5f) > 3,
                path + ": blocking prop overlaps spawn");
        shrine = shrine || type.role == "shrine";
        if (type.role == "shrine" && !prop.title.empty())
        {
            Require(waystoneTitles.insert(prop.title).second,
                    path + ": duplicate waystone title " + prop.title);
        }
    }
    Require(shrine, path + ": rest shrine required");
    for (const auto& patch : loaded.patches)
    {
        Require(inside(patch.x, patch.y), path + ": patch outside world");
    }
    for (const auto& road : loaded.roads)
    {
        Require(inside(road.ax, road.ay) && inside(road.bx, road.by),
                path + ": road outside world");
    }
    for (const auto& scatter : loaded.scatter)
    {
        loaded.Prop(scatter.id);
        Require(inside(scatter.x, scatter.y), path + ": scatter outside world");
    }
    Require(loaded.placements.size() <= 1000 && loaded.scatter.size() <= 100 &&
                loaded.patches.size() <= 256 && loaded.roads.size() <= 256,
            path + ": excessive placement count");
    for (const auto& source :
         {path, ContentData::Path(root, enemyFile), ContentData::Path(root, propFile),
          ContentData::Path(root, ruleFile)})
    {
        for (unsigned char byte : ContentData::Read(source))
        {
            loaded.contentHash = (loaded.contentHash ^ byte) * 16777619u;
        }
    }
    *this = std::move(loaded);
}
