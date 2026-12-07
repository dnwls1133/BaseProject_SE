#include "stdafx.h"
#include "WorldSociety.h"
#include "LevelData.h"
#include "ContentData.h"
#include "Profiler.h"
#include <algorithm>
#include <cmath>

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
    if (pattern >= 0 && pattern < FirstMagicPattern)
    {
        return names[pattern];
    }
    const auto* spell = FindConflictAttack(pattern);
    return spell ? spell->spellName.c_str() : names[0];
}

const WorldSociety::ConflictAttack* WorldSociety::NpcMagic(int pattern) const
{
    return pattern >= FirstMagicPattern ? FindConflictAttack(pattern) : nullptr;
}

const WorldSociety::ConflictAttack* WorldSociety::FindConflictAttack(int pattern) const
{
    if (pattern <= 0 || pattern > LastMagicPattern)
    {
        return nullptr;
    }
    const auto& attack = conflictAttacks[pattern];
    return pattern < FirstMagicPattern || !attack.spellName.empty() ? &attack : nullptr;
}

std::string WorldSociety::AttackTechniqueName(const Npc& npc, int pattern) const
{
    if (pattern > 0 && pattern == npc.signatureAttack)
    {
        return npc.name + "의 " + AttackPatternName(pattern);
    }
    return AttackPatternName(pattern);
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
                              // The former terrain grid dimensions still define legacy saves.
                              const float cellSize = row.Number(2, 8);
                              row.Number(.005f, .3f);
                              legacyWarScarSeconds = row.Number(5, 180);
                              legacyWarCellCount = int(std::ceil(level.width / cellSize)) *
                                                   int(std::ceil(level.height / cellSize));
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
                              if (pattern <= 3)
                              {
                                  a.shape = pattern == 2 ? AttackShape::Line : AttackShape::Cone;
                              }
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
                              Require(seen.count("rules"), "conflict rules must precede seed");
                              row.Number(0, float(level.width - 1));
                              row.Number(0, float(level.height - 1));
                              row.Number(1, 30);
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
    std::map<std::string, std::vector<int>> spellsByRole;
    for (const auto& spell : level.npcMagic)
    {
        Require(spell.pattern >= FirstMagicPattern && spell.pattern <= LastMagicPattern,
                "invalid npc magic pattern");
        const auto shape = spell.shape == "line" ? AttackShape::Line
                           : spell.shape == "cone" ? AttackShape::Cone
                           : spell.shape == "nova" ? AttackShape::Nova
                                                   : AttackShape::Area;
        conflictAttacks[spell.pattern] = {spell.range, spell.radius, spell.windup, spell.cooldown,
                                         spell.damage, spell.name, spell.color, spell.visual, shape};
        spellsByRole[spell.role].push_back(spell.pattern);
    }
    for (auto& entry : spellsByRole)
    {
        std::sort(entry.second.begin(), entry.second.end());
    }
    for (auto& n : npcs)
    {
        Require(seen.count("unit:" + n.id) != 0, "missing unit profile: " + n.id);
        Require(n.faction != hiveFaction || n.combatClass >= 4, "hive requires biological profile");
        Require(n.faction == hiveFaction || n.combatClass <= 3, "invalid human combat profile");
        Require(n.faction == knightFaction || n.combatClass != 3,
                "only the knight faction uses purification units");

        std::uint32_t identity = 2166136261u;
        for (unsigned char byte : n.id)
        {
            identity = (identity ^ byte) * 16777619u;
        }
        n.signatureStyle = float(identity & 0xffffu) / 65535.f;
        n.signatureAttack = n.combatClass;
        if (n.signatureAttack == 0)
        {
            const bool measured = n.role == "healer" || n.role == "scholar" ||
                                  n.traits[3] + n.signatureStyle * .3f > n.traits[0];
            n.signatureAttack = measured ? 2 : 1;
        }
        const auto spells = spellsByRole.find(n.role);
        if (n.combatClass <= 2 && spells != spellsByRole.end())
        {
            const auto& patterns = spells->second;
            const int start = static_cast<int>(identity % patterns.size());
            n.spellCount = std::min(static_cast<int>(patterns.size()),
                                    2 + static_cast<int>((identity >> 16) % 3));
            for (int slot = 0; slot < n.spellCount; ++slot)
            {
                n.spellRoster[slot] = patterns[(start + slot) % patterns.size()];
            }
            n.weaponAttack = n.signatureAttack;
            n.signatureAttack = n.spellRoster.front();
        }
    }
    const auto progressPath = ContentData::Path(root, "npc_progression.rules");
    ContentData::Load(progressPath,
                      [&](const std::string& command, ContentData::Row& row)
                      {
                          Require(command == "lesson", "unknown NPC progression record");
                          const std::string faction = row.Word();
                          CombatLesson lesson;
                          lesson.faction = FactionIndex(faction);
                          lesson.pattern = row.Integer(1, LastMagicPattern);
                          lesson.level = row.Integer(2, 20);
                          lesson.mastery = row.Integer(0, 1000000);
                          lesson.prerequisite = row.Integer(0, LastMagicPattern);
                          Require(FindConflictAttack(lesson.pattern), "unknown NPC lesson pattern");
                          if (lesson.faction >= 0)
                          {
                              Require(std::none_of(combatLessons.begin(), combatLessons.end(),
                                                   [&](const CombatLesson& prior)
                                                   {
                                                       return prior.faction == lesson.faction &&
                                                              prior.pattern == lesson.pattern;
                                                   }), "duplicate NPC faction lesson");
                              combatLessons.push_back(lesson);
                          }
                      });
    for (auto& npc : npcs)
    {
        npc.learnedAttacks = std::uint32_t(1) << BasicAttack(npc);
        npc.signatureAttack = BasicAttack(npc);
        npc.weaponAttack = BasicAttack(npc);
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

int WorldSociety::BasicAttack(const Npc& npc) const
{
    return npc.faction == hiveFaction ? 5 : 1;
}

bool WorldSociety::HasLearnedAttack(const Npc& npc, int pattern) const
{
    if (pattern == BasicAttack(npc))
    {
        return true;
    }
    if (pattern <= 0 || pattern > LastMagicPattern ||
        (npc.learnedAttacks & (std::uint32_t(1) << pattern)) == 0)
    {
        return false;
    }
    return std::any_of(combatLessons.begin(), combatLessons.end(),
                       [&](const CombatLesson& lesson)
                       {
                           return lesson.faction == npc.faction && lesson.pattern == pattern;
                       });
}

void WorldSociety::LearnCombatTechniques(Npc& npc)
{
    // Stable identity orders eligible branches without a global random reroll.
    const std::size_t start = combatLessons.empty() ? 0 :
        static_cast<std::size_t>(npc.signatureStyle * 65535) % combatLessons.size();
    for (std::size_t offset = 0; offset < combatLessons.size() && npc.combatPoints > 0; ++offset)
    {
        const auto& lesson = combatLessons[(start + offset) % combatLessons.size()];
        if (lesson.faction != npc.faction || lesson.level > npc.combatLevel ||
            lesson.mastery > npc.combatMastery || HasLearnedAttack(npc, lesson.pattern) ||
            (lesson.prerequisite > 0 && !HasLearnedAttack(npc, lesson.prerequisite)))
        {
            continue;
        }
        npc.learnedAttacks |= std::uint32_t(1) << lesson.pattern;
        --npc.combatPoints;
        npc.signatureAttack = lesson.pattern;
        Record("npc_skill_learned", npc.id, factions[npc.faction].id, "locked",
               AttackPatternName(lesson.pattern), "전투 레벨·명중 숙련·선행 기술로 자동 배분");
    }
}

void WorldSociety::AwardCombatExperience(int index, int amount, bool victory)
{
    if (!conflictEnabled || index < 0 || index >= static_cast<int>(npcs.size()) || amount <= 0)
    {
        return;
    }
    auto& npc = npcs[index];
    if (!npc.Alive())
    {
        return;
    }
    npc.combatMastery = std::min(1000000, npc.combatMastery + 1);
    npc.combatExperience = std::min(1000000, npc.combatExperience + amount + (victory ? 24 : 0));
    const int previous = npc.combatLevel;
    while (npc.combatLevel < 20 &&
           npc.combatExperience >= 18 * npc.combatLevel * (npc.combatLevel + 1))
    {
        ++npc.combatLevel;
        ++npc.combatPoints;
    }
    if (npc.combatLevel != previous)
    {
        Record("npc_combat_level", npc.id, npc.id, std::to_string(previous),
               std::to_string(npc.combatLevel), "실제 타격·처치 경험으로 전투 성장");
    }
    LearnCombatTechniques(npc);
    Profile::Event("npc_combat_experience",
                   "npc=" + npc.id + " xp=" + std::to_string(npc.combatExperience) +
                   " mastery_hits=" + std::to_string(npc.combatMastery));
}
