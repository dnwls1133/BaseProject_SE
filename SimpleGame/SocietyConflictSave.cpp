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

void WorldSociety::FinishConflictRestore() const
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
        const auto& n = npcs[i];
        const float windup = n.wildTarget >= 0 && !n.wildlifeSkill ? rules.attackWindup
                                                                  : n.attackDuration;
        Require(n.windup <= windup, "invalid saved attack timing");
        Require(!n.wildlifeSkill || (n.wildTarget >= 0 && n.windup > 0 && n.attackPattern > 0),
                "invalid saved wildlife skill");
    }
}
