#include "stdafx.h"
#include "WorldSociety.h"
#include "ContentData.h"
#include <algorithm>
#include <iomanip>
#include <ostream>

void WorldSociety::WriteConflict(std::ostream& out) const
{
    if (!conflictEnabled)
    {
        return;
    }
    // Keep the existing save format while discarding the retired terrain state.
    out << "war_clock 0\n";
    if (legacyWarCellCount == 1)
    {
        out << "war_cell 0 0 0 0\n";
    }
    else if (legacyWarCellCount > 1)
    {
        out << "war_cells 0 " << legacyWarCellCount << " 0 0 0\n";
    }
    for (const auto& n : npcs)
    {
        out << "war_growth " << std::quoted(n.id) << ' ' << n.combatExperience << ' '
            << n.combatLevel << ' ' << n.combatPoints << ' ' << n.combatMastery << ' '
            << n.learnedAttacks << '\n';
        out << "war_unit " << std::quoted(n.id) << ' ' << n.attackPattern << ' ' << n.attackSequence
            << ' ' << n.attackDuration << ' ' << n.attackOrigin.x << ' ' << n.attackOrigin.y << ' '
            << n.attackPoint.x << ' ' << n.attackPoint.y << '\n';
        if (n.wildlifeSkill && n.wildTarget >= 0 && n.windup > 0)
        {
            out << "war_wild_skill " << std::quoted(n.id) << '\n';
        }
    }
}

bool WorldSociety::ReadConflict(const std::string& command, ContentData::Row& row)
{
    if (command.compare(0, 4, "war_") != 0)
    {
        return false;
    }
    using ContentData::Require;
    Require(conflictEnabled, "unexpected conflict save records");
    if (command == "war_clock")
    {
        Require(restoreSeen.insert(command).second, "duplicate war clock");
        row.Number(0, 2);
    }
    else if (command == "war_cell" || command == "war_cells")
    {
        const int count = legacyWarCellCount;
        const int index = row.Integer(0, count - 1);
        const int length = command == "war_cells" ? row.Integer(2, count - index) : 1;
        row.Number(0, 1);
        row.Number(0, legacyWarScarSeconds);
        row.Number(0, 3);
        const std::string duplicateCell = "duplicate war cell";
        for (int current = index; current < index + length; ++current)
        {
            Require(!restoredWarCells[current], duplicateCell);
            restoredWarCells[current] = true;
        }
    }
    else if (command == "war_growth")
    {
        const int index = NpcIndex(row.Word());
        Require(index >= 0 && restoreSeen.insert(command + std::to_string(index)).second,
                "invalid/duplicate NPC combat growth");
        auto& npc = npcs[index];
        npc.combatExperience = row.Integer(0, 1000000);
        npc.combatLevel = row.Integer(1, 20);
        npc.combatPoints = row.Integer(0, 19);
        npc.combatMastery = row.Integer(0, 1000000);
        const auto learned = row.Unsigned();
        Require(learned <= 0xffffffffULL, "invalid NPC learned attack mask");
        npc.learnedAttacks = static_cast<std::uint32_t>(learned);
    }
    else if (command == "war_unit")
    {
        const int index = NpcIndex(row.Word());
        Require(index >= 0 && restoreSeen.insert(command + std::to_string(index)).second,
                "invalid/duplicate war unit");
        auto& n = npcs[index];
        n.attackPattern = row.Integer(0, LastMagicPattern);
        Require(n.attackPattern == 0 || FindConflictAttack(n.attackPattern),
                "unknown saved attack pattern");
        n.attackSequence = row.Integer(0, 1000000000);
        n.attackDuration = row.Number(.3f, 3);
        const float width = static_cast<float>(worldWidth);
        const float height = static_cast<float>(worldHeight);
        n.attackOrigin = {row.Number(0, width), row.Number(0, height)};
        n.attackPoint = {row.Number(0, width), row.Number(0, height)};
    }
    else if (command == "war_wild_skill")
    {
        const int index = NpcIndex(row.Word());
        Require(index >= 0 && restoreSeen.insert(command + std::to_string(index)).second,
                "invalid/duplicate wildlife skill");
        npcs[index].wildlifeSkill = true;
    }
    else
    {
        Require(false, "unknown conflict save record");
    }
    return true;
}

void WorldSociety::FinishConflictRestore()
{
    if (!conflictEnabled)
    {
        return;
    }
    using ContentData::Require;
    Require(restoreSeen.count("war_clock"), "incomplete conflict save");
    Require(static_cast<int>(restoredWarCells.size()) == legacyWarCellCount &&
                std::find(restoredWarCells.begin(), restoredWarCells.end(), false) ==
                    restoredWarCells.end(),
            "missing war cell");
    for (int i = 0; i < int(npcs.size()); ++i)
    {
        Require(restoreSeen.count("war_unit" + std::to_string(i)) != 0, "missing war unit");
        auto& n = npcs[i];
        if (!restoreSeen.count("war_growth" + std::to_string(i)))
        {
            n.combatExperience = n.combatMastery = n.combatPoints = 0;
            n.combatLevel = 1;
            n.learnedAttacks = std::uint32_t(1) << BasicAttack(n);
        }
        Require(n.combatPoints <= n.combatLevel - 1,
                "NPC combat points exceed earned levels");
        Require((n.learnedAttacks & 1U) == 0, "invalid NPC idle skill");
        int learnedLessons = 0;
        for (int pattern = 1; pattern <= LastMagicPattern; ++pattern)
        {
            if (pattern != 1 && pattern != 5 &&
                (n.learnedAttacks & (std::uint32_t(1) << pattern)) != 0)
            {
                const auto lesson = std::find_if(
                    combatLessons.begin(), combatLessons.end(),
                    [&](const CombatLesson& candidate)
                    {
                        return candidate.pattern == pattern;
                    });
                Require(lesson != combatLessons.end() && lesson->level <= n.combatLevel &&
                            lesson->mastery <= n.combatMastery &&
                            (lesson->prerequisite == 0 ||
                             (n.learnedAttacks &
                              (std::uint32_t(1) << lesson->prerequisite)) != 0),
                        "NPC learned attack violates growth requirements");
                ++learnedLessons;
            }
        }
        Require(learnedLessons + n.combatPoints == n.combatLevel - 1,
                "NPC learned attacks exceed earned points");
        int requiredLevel = 1;
        while (requiredLevel < 20 &&
               n.combatExperience >= 18 * requiredLevel * (requiredLevel + 1))
        {
            ++requiredLevel;
        }
        Require(requiredLevel == n.combatLevel, "NPC combat level disagrees with experience");
        n.learnedAttacks |= std::uint32_t(1) << BasicAttack(n);
        n.signatureAttack = BasicAttack(n);
        n.weaponAttack = BasicAttack(n);
        for (int pattern = 1; pattern <= LastMagicPattern; ++pattern)
        {
            if (HasLearnedAttack(n, pattern))
            {
                n.signatureAttack = pattern;
            }
        }
        if (n.attackPattern > 0 && !HasLearnedAttack(n, n.attackPattern))
        {
            n.attackPattern = BasicAttack(n);
            n.windup = n.effectTime = 0;
            n.wildlifeSkill = false;
        }
        const float windup = n.wildTarget >= 0 && !n.wildlifeSkill ? rules.attackWindup
                                                                  : n.attackDuration;
        Require(n.windup <= windup, "invalid saved attack timing");
        Require(!n.wildlifeSkill || (n.wildTarget >= 0 && n.windup > 0 && n.attackPattern > 0),
                "invalid saved wildlife skill");
    }
}
