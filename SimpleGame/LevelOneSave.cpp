#include "stdafx.h"
#include "LevelOne.h"
#include "ContentData.h"
#include "Platform.h"
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <set>
#include <sstream>
#include <iostream>

namespace
{
constexpr std::size_t WorldSaveByteLimit = 8 * 1024 * 1024;

std::uint32_t SaveHash(const std::string& text)
{
    std::uint32_t hash = 2166136261u;
    for (unsigned char c : text)
    {
        hash = (hash ^ c) * 16777619u;
    }
    return hash;
}
} // namespace

std::string LevelOne::SavePath() const
{
    const auto directory = std::filesystem::path(contentRoot) / "Saves";
    std::filesystem::path relative(worldFile);
    if (relative == std::filesystem::path("Levels/level1.world"))
    {
        return (directory / "world.save").string();
    }
    // This map revision changes terrain and collision. Keep the previous expedition intact.
    relative.replace_extension(relative == std::filesystem::path("Levels/level1_east_wide.world")
                                   ? ".waystones.save"
                                   : ".save");
    return (directory / relative).string();
}

bool LevelOne::SaveWorld(bool manual)
{
    PROFILE_SCOPE(WorldSave);
    if (!started || content.societyFile.empty())
    {
        return false;
    }
    try
    {
        std::ostringstream out;
        out.imbue(std::locale::classic());
        out << std::setprecision(std::numeric_limits<double>::max_digits10);
        out << "version 1\nsave_schema 16\nsave_header " << std::quoted(worldFile) << ' '
            << society.Signature() << ' ' << map.seed << ' ' << enemies.size() << '\n';
        out << "player_stats " << stats.level << ' ' << stats.experience << ' '
            << stats.totalExperience << ' ' << stats.points << ' ' << stats.strength << ' '
            << stats.vitality << ' ' << stats.resilience << ' ' << stats.allocated << ' '
            << stats.health << ' ' << stats.potions << ' ' << stats.fragments << ' ' << kills << ' '
            << pickups << ' ' << expedition << '\n';
        out << "player_motion " << player.x << ' ' << player.y << ' ' << cx << ' ' << cy << ' '
            << time << ' ' << phase << ' ' << movement << ' ' << facing << ' ' << aimX << ' '
            << aimY << ' ' << attackTime << ' ' << attackCooldown << ' ' << hurtTime << ' '
            << attackAimX << ' ' << attackAimY << ' ' << attackResolved << '\n';
        out << "skill_tree 1\n";
        for (const auto& entry : learnedSkills)
        {
            out << "skill_learned " << std::quoted(entry.first) << ' ' << entry.second << '\n';
        }
        out << "player_combo " << attackStep << ' ' << attackChainTime << '\n';
        out << "player_evade " << evadeTime << ' ' << evadeCooldown << '\n';
        if (content.maximumMana > 0)
        {
            out << "player_mana " << mana << '\n';
            out << "skill_loadout " << skillPage << ' ' << wardTime << ' ' << wardReduction
                << '\n';
            for (int slot = 0; slot < LevelData::PlayerSkillSlots; ++slot)
            {
                if (skillCooldowns[slot] > 0)
                {
                    out << "skill_cooldown " << std::quoted(content.playerSkills[slot].id) << ' '
                        << skillCooldowns[slot] << '\n';
                }
            }
            if (playerCast.slot >= 0)
            {
                const auto& cast = playerCast;
                out << "skill_cast " << std::quoted(content.playerSkills[cast.slot].id) << ' '
                    << cast.origin.x << ' ' << cast.origin.y << ' ' << cast.target.x << ' '
                    << cast.target.y << ' ' << cast.direction.x << ' ' << cast.direction.y << ' '
                    << cast.remaining << ' ' << cast.resolved << ' ' << cast.allowFriendly << ' '
                    << cast.applications << '\n';
            }
        }
        out << "population_random " << populationRandomState << '\n';
        for (const auto& title : attuned)
        {
            out << "waystone " << std::quoted(title) << '\n';
        }
        simulation.Write(out);
        society.Write(out);
        for (const auto& e : enemies)
        {
            out << "enemy_state " << std::quoted(e.type.id) << ' ' << e.x << ' ' << e.y << ' '
                << e.health << ' ' << e.dead << ' ' << e.cooldown << ' ' << e.windup << ' '
                << e.flash << ' ' << e.phase << ' ' << e.attackX << ' ' << e.attackY << ' '
                << e.movement << ' ' << e.facing << ' ' << e.strikeTime << ' ' << e.collapse << ' '
                << e.targetKind << ' ' << e.targetIndex << ' ' << e.decisionTime << ' ' << e.homeX
                << ' ' << e.homeY << ' ' << e.route.x << ' ' << e.route.y << ' ' << e.yaw << ' '
                << e.wilderness << ' ' << e.respawnRemaining;
            if (!e.type.attacks.empty())
            {
                const auto* active = e.Pattern();
                out << ' ' << std::quoted(active ? active->id : "-") << ' '
                    << std::quoted(e.nextAttack > 0 ? e.type.attacks[e.nextAttack - 1].id : "-");
            }
            out << '\n';
        }
        out << "meteor_state " << meteorState.phase << ' ' << meteorState.timer << ' '
            << meteorState.elapsed << ' ' << meteorState.spreadClock << ' '
            << meteorState.damageClock << ' ' << meteorState.impact.x << ' '
            << meteorState.impact.y << ' ' << meteorState.serial << '\n';
        for (std::size_t index = 0; index < enemies.size(); ++index)
        {
            if (enemies[index].meteor)
            {
                out << "meteor_slot " << index << ' ' << enemies[index].meteorDormant << '\n';
            }
        }
        for (const auto& fire : meteorState.fires)
        {
            out << "meteor_fire " << fire.x << ' ' << fire.y << ' ' << fire.remaining << '\n';
        }
        for (const auto& cell : meteorState.burned)
        {
            out << "meteor_burned " << cell.first << ' ' << cell.second << '\n';
        }
        for (const auto& d : drops)
        {
            if (!d.collected && !d.IsDestroyed())
            {
                out << "drop_state " << d.x << ' ' << d.y << ' ' << d.potion << '\n';
            }
        }
        std::string bytes = out.str();
        bytes += "save_checksum " + std::to_string(SaveHash(bytes)) + "\n";
        ContentData::Require(bytes.size() <= WorldSaveByteLimit, "save exceeds 8 MiB budget");
        const std::filesystem::path path(SavePath()), temporary(path.string() + ".tmp");
        std::filesystem::create_directories(path.parent_path());
        {
            std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
            ContentData::Require(static_cast<bool>(file), "cannot open temporary save");
            file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
            file.flush();
            ContentData::Require(static_cast<bool>(file), "cannot flush temporary save");
            file.close();
            ContentData::Require(!file.fail(), "cannot close temporary save");
        }
        if (std::filesystem::exists(path))
        {
            const std::string backupPath = path.string() + ".bak";
            std::filesystem::path backup(backupPath);
            if (!autosaveAllowed)
            {
                // Preserve a save that failed to load separately from rotating backups.
                int suffix = 1;
                do
                {
                    backup = backupPath + "." + std::to_string(suffix++);
                } while (std::filesystem::exists(backup));
            }
            std::string error;
            ContentData::Require(Platform::CopyFilePortable(path, backup, error),
                                 "cannot back up previous save: " + error);
        }
        std::string error;
        ContentData::Require(Platform::AtomicReplace(temporary, path, error),
                             "cannot commit save: " + error);
        autosaveAllowed = true;
        Profile::Event("world_saved",
                       "path=" + path.string() + " bytes=" + std::to_string(bytes.size()));
        if (manual)
        {
            Notify("세계를 저장했습니다. NPC·관계·사건·요청과 플레이어 진행을 함께 보존합니다.");
        }
        return true;
    }
    catch (const std::exception& e)
    {
        autosaveAllowed = false;
        Profile::Event("save_error", e.what());
        std::cerr << "World save error: " << e.what() << std::endl;
        Notify("저장 실패 · 기존 저장을 유지합니다. 콘솔을 확인하세요.");
        return false;
    }
}

bool LevelOne::RestoreWorld(bool automatic)
{
    PROFILE_SCOPE(WorldRestore);
    if (content.societyFile.empty())
    {
        return false;
    }
    const std::string path = SavePath();
    try
    {
        if (!std::filesystem::exists(path))
        {
            if (!automatic)
            {
                Notify("저장 파일이 없습니다. K로 현재 세계를 저장하세요.");
            }
            return false;
        }
        const std::string bytes = ContentData::Read(path, WorldSaveByteLimit);
        const auto footer = bytes.rfind("save_checksum ");
        ContentData::Require(footer != std::string::npos && footer > 0 && bytes[footer - 1] == '\n',
                             "missing save checksum");
        const auto expected = SaveHash(bytes.substr(0, footer));
        WorldSimulation restoredSimulation = simulation;
        restoredSimulation.BeginRestore();
        WorldSociety restoredSociety;
        restoredSociety.Load(contentRoot, content.societyFile, content, modelCache, 1,
                             simulation.Minute());
        restoredSociety.BeginRestore();
        RpgStats restoredStats;
        restoredStats.rules = content.rules;
        std::vector<Enemy> restoredEnemies;
        MeteorState restoredMeteor;
        bool hasMeteorState = false;
        std::set<int> restoredMeteorSlots;
        std::set<std::string> restoredWaystones;
        std::list<Drop> restoredDrops;
        std::array<float, 15> motion{};
        bool resolved = false;
        int restoredAttackStep = 0;
        float restoredAttackChain = 0;
        float restoredEvade = 0, restoredEvadeCooldown = 0;
        float restoredMana = -1;
        float restoredWardTime = 0, restoredWardReduction = 0;
        int restoredSkillPage = 0;
        std::map<std::string, float> restoredCooldowns;
        std::map<std::string, int> restoredLearnedSkills;
        std::string restoredSkillId;
        PlayerSkillCast restoredCast;
        int restoredKills = 0, restoredPickups = 0, restoredExpedition = 0, expectedEnemies = 0;
        std::uint32_t seed = 0, restoredPopulationRandom = 1;
        std::set<std::string> records;
        bool ended = false;
        ContentData::Rows(
            path, bytes,
            [&](const std::string& command, ContentData::Row& row)
            {
                using ContentData::Require;
                Require(!ended, "data after save checksum");
                if (command == "save_schema")
                {
                    Require(records.insert(command).second, "duplicate save schema");
                    row.Integer(9, 16);
                }
                else if (command == "waystone")
                {
                    const auto title = row.Word();
                    const bool known = std::any_of(waystones.begin(), waystones.end(),
                                                   [&](std::size_t index)
                                                   {
                                                       return props[index].title == title;
                                                   });
                    Require(known && !title.empty() && restoredWaystones.insert(title).second,
                            "unknown or duplicate waystone");
                }
                else if (command == "save_header")
                {
                    Require(records.insert(command).second, "duplicate save header");
                    Require(row.Word() == worldFile, "saved world does not match current world");
                    Require(row.Unsigned(4294967295ULL) == restoredSociety.Signature(),
                            "saved content signature mismatch");
                    seed = static_cast<std::uint32_t>(row.Unsigned(4294967295ULL));
                    Require(seed != 0, "invalid map seed");
                    expectedEnemies = row.Integer(0, 1024);
                }
                else if (command == "population_random")
                {
                    Require(records.insert(command).second, "duplicate population random state");
                    restoredPopulationRandom = std::uint32_t(row.Unsigned(4294967295ULL));
                }
                else if (command == "player_stats")
                {
                    Require(records.insert(command).second, "duplicate player stats");
                    auto& s = restoredStats;
                    s.level = row.Integer(1, s.rules.maximumLevel);
                    s.experience = row.Integer(0, 10000000);
                    s.totalExperience = row.Integer(0, 100000000);
                    s.points = row.Integer(0, 10000);
                    s.strength = row.Integer(0, 10000);
                    s.vitality = row.Integer(0, 10000);
                    s.resilience = row.Integer(0, 10000);
                    s.allocated = row.Integer(0, 30000);
                    s.health = row.Integer(0, s.MaximumHealth());
                    s.potions = row.Integer(0, 1000000);
                    s.fragments = row.Integer(0, 1000000);
                    Require(s.allocated == s.strength + s.vitality + s.resilience,
                            "invalid allocated stats");
                    restoredKills = row.Integer(0, 1000000);
                    restoredPickups = row.Integer(0, 1000000);
                    restoredExpedition = row.Integer(0, 1000000);
                }
                else if (command == "player_motion")
                {
                    Require(records.insert(command).second, "duplicate player motion");
                    for (auto& value : motion)
                    {
                        value = row.Number(-100000000, 100000000);
                    }
                    resolved = row.Integer(0, 1) != 0;
                    Require(motion[4] >= 0 && motion[6] >= 0 && motion[6] <= 1 && motion[10] >= 0 &&
                                motion[10] <= content.rules.attackDuration && motion[11] >= 0 &&
                                motion[12] >= 0,
                            "invalid player animation timers");
                }
                else if (command == "skill_tree")
                {
                    Require(records.insert(command).second, "duplicate skill tree");
                    row.Integer(1, 1);
                }
                else if (command == "skill_learned")
                {
                    const auto id = row.Word();
                    Require(!id.empty(), "empty learned skill ID");
                    Require(restoredLearnedSkills.emplace(id, row.Integer(0, 1000000)).second,
                            "duplicate learned skill");
                }
                else if (command == "player_evade")
                {
                    Require(records.insert(command).second, "duplicate evade state");
                    restoredEvade = row.Number(0, EvadeDuration);
                    restoredEvadeCooldown = row.Number(restoredEvade, EvadeDelay);
                }
                else if (command == "player_combo")
                {
                    Require(records.insert(command).second, "duplicate player combo");
                    restoredAttackStep = row.Integer(0, 2);
                    restoredAttackChain = row.Number(0, content.rules.attackCooldown + .36f);
                }
                else if (command == "player_mana")
                {
                    Require(records.insert(command).second, "duplicate mana state");
                    restoredMana = row.Number(0, 500);
                }
                else if (command == "skill_loadout")
                {
                    Require(records.insert(command).second, "duplicate skill loadout");
                    restoredSkillPage = row.Integer(0, LevelData::PlayerSkillSlots /
                                                           LevelData::PlayerSkillsPerPage - 1);
                    restoredWardTime = row.Number(0, 5);
                    restoredWardReduction = row.Number(0, .85f);
                }
                else if (command == "skill_cooldown")
                {
                    const auto id = row.Word();
                    Require(restoredCooldowns.size() < LevelData::PlayerSkillSlots,
                            "too many saved cooldowns");
                    Require(restoredCooldowns.emplace(id, row.Number(0, 60)).second,
                            "duplicate saved skill cooldown");
                }
                else if (command == "skill_cast")
                {
                    Require(records.insert(command).second, "duplicate skill cast");
                    restoredSkillId = row.Word();
                    const float width = static_cast<float>(content.width);
                    const float height = static_cast<float>(content.height);
                    restoredCast.origin = {row.Number(0, width), row.Number(0, height)};
                    restoredCast.target = {row.Number(0, width), row.Number(0, height)};
                    restoredCast.direction = {row.Number(-1, 1), row.Number(-1, 1)};
                    restoredCast.remaining = row.Number(0, 3);
                    restoredCast.resolved = row.Integer(0, 1) != 0;
                    restoredCast.allowFriendly = row.Integer(0, 1) != 0;
                    restoredCast.applications = row.HasValue() ? row.Integer(0, 5)
                                                               : int(restoredCast.resolved);
                    Require(restoredCast.resolved == (restoredCast.applications > 0),
                            "saved skill resolution count disagrees with cast");
                    const float length =
                        std::hypot(restoredCast.direction.x, restoredCast.direction.y);
                    Require(std::abs(length - 1) <= .01f, "invalid saved skill direction");
                }
                else if (command == "enemy_state")
                {
                    Require(restoredEnemies.size() < 1024, "too many saved enemies");
                    Enemy enemy(this);
                    enemy.type = content.Enemy(row.Word());
                    enemy.maximumHealth = enemy.type.health;
                    enemy.x = row.Number(0, static_cast<float>(map.Width));
                    enemy.y = row.Number(0, static_cast<float>(map.Height));
                    enemy.health = row.Integer(0, enemy.maximumHealth);
                    enemy.dead = row.Integer(0, 1) != 0;
                    Require(enemy.dead == (enemy.health == 0),
                            "inconsistent saved enemy life state");
                    enemy.cooldown = row.Number(0, 20);
                    enemy.windup = row.Number(0, 5);
                    enemy.flash = row.Number(0, 1);
                    enemy.phase = row.Number(0, 1e9f);
                    enemy.attackX = row.Number(0, static_cast<float>(map.Width));
                    enemy.attackY = row.Number(0, static_cast<float>(map.Height));
                    enemy.movement = row.Number(0, 1);
                    enemy.facing = row.Number(-1, 1);
                    enemy.strikeTime = row.Number(0, 2);
                    enemy.collapse = row.Number(0, 1);
                    enemy.targetKind = row.Integer(0, 3);
                    enemy.targetIndex = row.Integer(-1, 1023);
                    enemy.decisionTime = row.Number(-1, 1);
                    enemy.homeX = row.Number(0, static_cast<float>(map.Width));
                    enemy.homeY = row.Number(0, static_cast<float>(map.Height));
                    enemy.route.x = row.Number(0, static_cast<float>(map.Width));
                    enemy.route.y = row.Number(0, static_cast<float>(map.Height));
                    enemy.yaw = row.Number(-3.142f, 3.142f);
                    enemy.wilderness = row.Integer(0, 1) != 0;
                    enemy.respawnRemaining = row.Number(0, content.respawnSeconds);
                    if (row.HasValue())
                    {
                        const auto active = row.Word();
                        const auto next = row.Word();
                        const auto& attacks = enemy.type.attacks;
                        for (int i = 0; i < int(attacks.size()); ++i)
                        {
                            if (active == attacks[i].id)
                            {
                                enemy.attackPattern = i;
                            }
                            if (next == attacks[i].id)
                            {
                                enemy.nextAttack = i + 1;
                            }
                        }
                        if (active != "-" && !enemy.Pattern())
                        {
                            // A removed attack cannot resume as a charge or apply its damage.
                            enemy.windup = 0;
                            enemy.strikeTime = 0;
                        }
                    }
                    enemy.windup = std::min(enemy.windup, enemy.WindupDuration());
                    enemy.strikeTime = std::min(enemy.strikeTime, enemy.RecoveryDuration());
                    Require(!enemy.wilderness || content.wildernessCount > 0,
                            "unexpected saved wilderness unit");
                    Require(enemy.dead || enemy.respawnRemaining == 0,
                            "living enemy has a respawn timer");
                    if (enemy.dead && enemy.collapse >= 1)
                    {
                        enemy.SetRenderPasses(ActorPassBit(ActorPass::Ground));
                        enemy.SetTickEnabled(false);
                    }
                    restoredEnemies.push_back(enemy);
                }
                else if (command == "meteor_state")
                {
                    Require(!hasMeteorState, "duplicate meteor state");
                    hasMeteorState = true;
                    restoredMeteor.phase = row.Integer(0, 2);
                    restoredMeteor.timer = row.Number(0, 3600);
                    restoredMeteor.elapsed = row.Number(0, 13);
                    restoredMeteor.spreadClock = row.Number(0, 5);
                    restoredMeteor.damageClock = row.Number(0, 1);
                    restoredMeteor.impact = {row.Number(0, float(map.Width - 1)),
                                             row.Number(0, float(map.Height - 1))};
                    restoredMeteor.serial = static_cast<std::uint32_t>(row.Unsigned(4294967295ULL));
                }
                else if (command == "meteor_slot")
                {
                    Require(hasMeteorState && !restoredEnemies.empty(),
                            "meteor slot must follow state and enemy records");
                    const int index = row.Integer(0, int(restoredEnemies.size()) - 1);
                    Require(restoredMeteorSlots.insert(index).second,
                            "duplicate meteor slot");
                    auto& enemy = restoredEnemies[index];
                    enemy.meteor = true;
                    enemy.meteorDormant = row.Integer(0, 1) != 0;
                    Require(!enemy.wilderness && (!enemy.meteorDormant || enemy.dead),
                            "invalid meteor reserve state");
                    enemy.SetActive(!enemy.meteorDormant);
                }
                else if (command == "meteor_fire" || command == "meteor_burned")
                {
                    Require(hasMeteorState, "missing meteor state");
                    const int x = row.Integer(0, map.Width - 1);
                    const int y = row.Integer(0, map.Height - 1);
                    if (command == "meteor_fire")
                    {
                        Require(restoredMeteor.fires.size() < 96, "too many meteor fires");
                        restoredMeteor.fires.push_back({x, y, row.Number(.001f, 60)});
                    }
                    else
                    {
                        Require(restoredMeteor.burned.size() < 512, "too many burned cells");
                        Require(std::find(restoredMeteor.burned.begin(), restoredMeteor.burned.end(),
                                          std::make_pair(x, y)) == restoredMeteor.burned.end(),
                                "duplicate burned cell");
                        restoredMeteor.burned.emplace_back(x, y);
                    }
                }
                else if (command == "drop_state")
                {
                    Require(restoredDrops.size() < 10000, "too many saved drops");
                    const float x = row.Number(0, static_cast<float>(map.Width));
                    const float y = row.Number(0, static_cast<float>(map.Height));
                    const bool potion = row.Integer(0, 1) != 0;
                    restoredDrops.emplace_back(this, x, y, potion, false);
                    restoredDrops.back().SetTickEnabled(false);
                }
                else if (command == "save_checksum")
                {
                    Require(row.Unsigned(4294967295ULL) == expected, "save checksum mismatch");
                    ended = true;
                }
                else if (!restoredSimulation.ReadRow(command, row) &&
                         !restoredSociety.ReadRow(command, row))
                {
                    Require(false, "unknown save record: " + command);
                }
            });
        ContentData::Require(ended && records.size() == 4 &&
                                 restoredEnemies.size() ==
                                     static_cast<std::size_t>(expectedEnemies),
                             "incomplete world save");
        for (const auto& e : restoredEnemies)
        {
            ContentData::Require(
                e.targetKind < 2 ||
                    (e.targetIndex >= 0 &&
                     (e.targetKind == 2
                          ? e.targetIndex < static_cast<int>(restoredSociety.Npcs().size())
                          : e.targetIndex < static_cast<int>(restoredEnemies.size()))),
                "invalid creature target");
        }
        for (const auto& n : restoredSociety.Npcs())
        {
            ContentData::Require(n.wildTarget < static_cast<int>(restoredEnemies.size()),
                                 "invalid wildlife target");
        }
        ContentData::Require(records.count("population_random") != 0,
                             "missing population random state");
        ContentData::Require(!hasMeteorState || restoredMeteorSlots.size() == MeteorPoolSize,
                             "incomplete meteor creature pool");
        std::set<std::pair<int, int>> fireCells;
        for (const auto& fire : restoredMeteor.fires)
        {
            const auto cell = std::make_pair(fire.x, fire.y);
            ContentData::Require(fireCells.insert(cell).second &&
                std::find(restoredMeteor.burned.begin(), restoredMeteor.burned.end(), cell) !=
                    restoredMeteor.burned.end(), "invalid meteor fire history");
        }
        ContentData::Require(std::count_if(restoredEnemies.begin(), restoredEnemies.end(),
                                           [](const Enemy& enemy)
                                           {
                                               return enemy.wilderness;
                                           }) == content.wildernessCount,
                             "saved wilderness population does not match content");
        restoredSimulation.FinishRestore();
        ContentData::Require(restoredSimulation.Minute() == restoredSociety.Minute(),
                             "world clock mismatch");
        RandomLevelMap restoredMap;
        restoredMap.Generate(seed, content);
        ContentData::Require(restoredMap.CanStand(motion[0], motion[1]),
                             "invalid saved player position");
        ContentData::Require(motion[2] >= 0 && motion[2] < map.Width && motion[3] >= 0 &&
                                 motion[3] < map.Height,
                             "invalid saved camera position");
        for (const auto& e : restoredEnemies)
        {
            ContentData::Require(restoredMap.CanStand(e.x, e.y), "invalid saved enemy position");
        }
        for (const auto& d : restoredDrops)
        {
            ContentData::Require(restoredMap.CanStand(d.x, d.y), "invalid saved drop position");
        }
        restoredSociety.FinishRestore(restoredMap);
        restoredSociety.ReconcilePositions(restoredMap);
        ContentData::Require(restoredLearnedSkills.empty() || records.count("skill_tree"),
                             "missing skill tree header");
        ContentData::Require(restoredLearnedSkills.size() <=
                                 static_cast<std::size_t>((restoredStats.level - 1) * 3),
                             "skill point budget exceeded");
        for (int slot = 0; slot < LevelData::PlayerSkillSlots; ++slot)
        {
            const auto& skill = content.playerSkills[slot];
            if (restoredLearnedSkills.find(skill.id) == restoredLearnedSkills.end())
            {
                continue;
            }
            ContentData::Require(restoredStats.level >=
                                     2 + (slot / LevelData::PlayerSkillsPerPage) * 2,
                                 "learned skill level requirement");
            if (slot >= LevelData::PlayerSkillsPerPage)
            {
                const auto& parent = content.playerSkills[slot - LevelData::PlayerSkillsPerPage];
                const auto found = restoredLearnedSkills.find(parent.id);
                ContentData::Require(found != restoredLearnedSkills.end() && found->second >= 3,
                                     "learned skill prerequisite");
            }
        }
        for (const auto& entry : restoredLearnedSkills)
        {
            const bool known = std::any_of(content.playerSkills.begin(), content.playerSkills.end(),
                                           [&](const PlayerSkillDefinition& skill)
                                           {
                                               return skill.id == entry.first;
                                           });
            ContentData::Require(known, "unknown learned skill");
        }
        if (restoredEvade > 0)
        {
            ContentData::Require(motion[10] == 0 && restoredCast.remaining == 0 &&
                                     std::abs(std::hypot(motion[8], motion[9]) - 1) < .001f,
                                 "invalid evade motion");
        }
        // All saved records are validated before replacing the live scene.
        autosaveAllowed = false;
        if (!Generate(seed))
        {
            return false;
        }
        scene.Clear();
        lootGroup = numberGroup = minimapGroup = nullptr;
        simulation = std::move(restoredSimulation);
        society = std::move(restoredSociety);
        stats = restoredStats;
        learnedSkills = std::move(restoredLearnedSkills);
        attuned = std::move(restoredWaystones);
        enemies = std::move(restoredEnemies);
        if (hasMeteorState)
        {
            meteorState = std::move(restoredMeteor);
        }
        else
        {
            PrepareMeteorPool();
        }
        populationRandomState = restoredPopulationRandom;
        drops = std::move(restoredDrops);
        numbers.clear();
        kills = restoredKills;
        pickups = restoredPickups;
        expedition = restoredExpedition;
        player.SetPosition(motion[0], motion[1]);
        cx = motion[2];
        cy = motion[3];
        time = motion[4];
        phase = motion[5];
        movement = motion[6];
        facing = motion[7];
        aimX = motion[8];
        aimY = motion[9];
        attackTime = motion[10];
        attackCooldown = motion[11];
        hurtTime = motion[12];
        attackAimX = motion[13];
        attackAimY = motion[14];
        attackResolved = resolved;
        ResetPlayerMotion();
        evadeTime = restoredEvade;
        evadeCooldown = restoredEvadeCooldown;
        attackStep = restoredAttackStep;
        attackChainTime = restoredAttackChain;
        if (restoredMana >= 0)
        {
            mana = std::min(restoredMana, static_cast<float>(content.maximumMana));
        }
        if (content.maximumMana > 0)
        {
            skillPage = std::min(restoredSkillPage, skillPageCount - 1);
            if (stats.health > 0)
            {
                wardTime = restoredWardTime;
                wardReduction = restoredWardReduction;
            }
        }
        for (int slot = 0; slot < LevelData::PlayerSkillSlots; ++slot)
        {
            const auto& skill = content.playerSkills[slot];
            if (skill.id.empty())
            {
                continue;
            }
            const auto previousCooldown = restoredCooldowns.find(skill.id);
            if (previousCooldown != restoredCooldowns.end())
            {
                skillCooldowns[slot] = std::min(previousCooldown->second, skill.cooldown);
            }
            if (SkillLearned(skill.id) && skill.id == restoredSkillId &&
                restoredCast.remaining > 0 &&
                stats.health > 0 && attackTime <= 0)
            {
                playerCast = restoredCast;
                playerCast.slot = slot;
                playerCast.remaining = std::min(playerCast.remaining, skill.Duration());
                playerCast.applications = std::min(playerCast.applications, skill.count);
                playerVisualYaw = std::atan2(-playerCast.direction.x, -playerCast.direction.y);
                playerWasMoving = false;
            }
        }
        completed = stats.level >= content.goalLevel && stats.allocated >= content.goalAllocated &&
                    pickups >= content.goalPickups;
        CreateCitizens();
        BuildScene();
        ClearInput();
        autosaveTime = 0;
        autosaveAllowed = true;
        Profile::Event("world_restored", "path=" + path + " map_seed=" + std::to_string(seed));
        Notify("저장된 세계를 이어갑니다. 인물·세력·관계·요청·플레이어 상태를 복원했습니다.");
        return true;
    }
    catch (const std::exception& e)
    {
        autosaveAllowed = false;
        Profile::Event("restore_error", e.what());
        std::cerr << "World restore error: " << e.what() << std::endl;
        Notify("불러오기 실패 · 현재 세계를 유지하고 자동 저장을 중단합니다. 콘솔 확인 후 K로 새 "
               "저장할 수 있습니다.");
        return false;
    }
}
