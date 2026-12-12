#include "stdafx.h"
#include "Profiler.h"
#include "LevelOne.h"
#include "ContentData.h"
#include <iostream>
#include "Scene.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <random>

namespace
{
constexpr int LocalMinimapSpan = 48;
constexpr float MinimapSize = 168;
constexpr float MinimapPadding = 12;
constexpr float MinimapHeaderHeight = 32;
constexpr float MinimapWidth = MinimapSize + MinimapPadding * 2;
constexpr float MinimapHeight = MinimapHeaderHeight + MinimapSize + 30;
constexpr float PlayerAttackAlignment = .15f;
constexpr float PlayerHitDuration = .27f;
constexpr int PlayerComboLength = 3;
constexpr const char* PlayerAttackClips[PlayerComboLength] = {
    "PilgrimCleave", "PilgrimBackhand", "PilgrimOverhead"};
constexpr float LoreReadDistance = 2.4f;
constexpr float Pi = 3.1415927f;
constexpr float SweepRadius = .78f;
constexpr float RingOuterRadius = .88f;
constexpr float StepSpacing = .64f;
constexpr float WaterStepLifetime = .48f;

std::string PositionLabel(int x, int y)
{
    return "X " + std::to_string(x) + "  Y " + std::to_string(y);
}
} // namespace

LevelOne::LevelOne()
{
    player.update = [this](float dt)
    {
        UpdatePlayer(dt);
    };
    player.draw = [this](Renderer& r, ActorPass pass)
    {
        DrawPlayer(r, pass);
    };
    terrain.draw = [this](Renderer& r, ActorPass pass)
    {
        if (pass == ActorPass::Ground)
        {
            DrawGround(r);
        }
    };
    atmosphere.draw = [this](Renderer& r, ActorPass pass)
    {
        if (pass == ActorPass::Effects)
        {
            DrawAtmosphere(r);
        }
    };
    disasters.update = [this](float dt) { UpdateDisasters(dt); };
    disasters.draw = [this](Renderer& r, ActorPass pass) { DrawDisasters(r, pass); };
    hud.draw = [this](Renderer& r, ActorPass pass)
    {
        if (pass == ActorPass::UI)
        {
            DrawUI(r);
        }
    };
    minimap.draw = [this](Renderer& r, ActorPass pass)
    {
        if (pass == ActorPass::UI)
        {
            DrawMinimap(r);
        }
    };
    menus.draw = [this](Renderer& r, ActorPass pass)
    {
        if (pass == ActorPass::UI)
        {
            DrawMenus(r);
        }
    };
}

void LevelOne::ClearInput()
{
    for (bool& key : keys)
    {
        key = false;
    }
}

void LevelOne::Notify(const std::string& text)
{
    notice = text;
    noticeTime = 4;
}

bool LevelOne::Start(const std::string& dataDirectory, const std::string& levelFile)
{
    try
    {
        std::string entry = levelFile;
        if (entry.empty())
        {
            ContentData::Load(ContentData::Path(dataDirectory, "world.catalog"),
                              [&](const std::string& command, ContentData::Row& row)
                              {
                                  ContentData::Require(command == "entry" && entry.empty(),
                                                       "one world entry required");
                                  entry = row.Word();
                              });
            ContentData::Require(!entry.empty(), "world.catalog: missing entry");
        }
        if (started && contentRoot == dataDirectory && worldFile == entry)
        {
            return true;
        }
        modelCache.Initialize(dataDirectory);
        meshCache3D.Load(dataDirectory);
        playerCombatModel = meshCache3D.Find("ResourceDuelist");
        for (const char* clip : {"EvadeStep", "BrakeStep"})
        {
            ContentData::Require(meshCache3D.HasClip(playerCombatModel, clip),
                                 std::string("Missing player motion: ") + clip);
        }
        for (const char* clip : PlayerAttackClips)
        {
            ContentData::Require(meshCache3D.HasClip(playerCombatModel, clip),
                                 std::string("Data/Resources: missing player attack clip ") + clip);
        }
        contentRoot = dataDirectory;
        worldFile = entry;
        attuned.clear();
        if (!Generate())
        {
            return false;
        }
        started = true;
        std::error_code pathError;
        const auto dataPath = std::filesystem::absolute(dataDirectory, pathError);
        if (levelFile.empty())
        {
            const auto catalog = pathError ? std::filesystem::path(dataDirectory) / "world.catalog"
                                           : dataPath / "world.catalog";
            std::cout << "[World] Catalog: " << catalog.generic_u8string() << '\n';
        }
        const auto loaded = pathError ? std::filesystem::path(content.sourceFile) : dataPath / entry;
        std::cout << "[World] Loaded: " << loaded.generic_u8string()
                  << " (" << map.Width << " x " << map.Height << ")\n";
        Notify(content.introduction);
        RestoreWorld(true);
        return true;
    }
    catch (const std::exception& error)
    {
        contentError = error.what();
        Profile::Event("content_error", contentError);
        std::cerr << "Content load error: " << contentError << std::endl;
        return false;
    }
}

bool LevelOne::Generate(std::uint32_t fixedSeed)
{
    PROFILE_SCOPE(WorldGenerate);
    // Read and resolve a complete candidate before invalidating any scene references.
    LevelData nextContent;
    RandomLevelMap nextMap;
    std::vector<Point> nextWildernessSpawns;
    WorldSimulation nextSimulation = simulation;
    WorldSociety nextSociety = society;
    MeteorPolicy nextMeteor;
    auto ticks = std::chrono::high_resolution_clock::now().time_since_epoch().count();
    auto seed =
        static_cast<std::uint32_t>(ticks) ^ static_cast<std::uint32_t>((expedition + 1) * 7919);
    if (fixedSeed != 0)
    {
        seed = fixedSeed;
    }
    if (seed == 0)
    {
        seed = 1;
    }
    Profile::Event("world_generate", worldFile + " seed=" + std::to_string(seed));
    try
    {
        nextContent.Load(contentRoot, worldFile, modelCache);
        nextMeteor = LoadMeteorPolicy();
        for (const auto& enemy : nextContent.enemies)
        {
            ContentData::Require(
                enemy.strikeClip.empty() ||
                    meshCache3D.HasClip(static_cast<int>(enemy.model), enemy.strikeClip),
                "Data/Resources: missing " + enemy.id + " attack clip " + enemy.strikeClip);
            for (const auto& attack : enemy.attacks)
            {
                ContentData::Require(meshCache3D.HasClip(static_cast<int>(enemy.model), attack.clip),
                                     "Data/Resources: missing " + enemy.id + " attack clip " +
                                         attack.clip + " for " + attack.id);
            }
        }
        for (const auto& skill : nextContent.playerSkills)
        {
            ContentData::Require(skill.id.empty() ||
                                     meshCache3D.HasClip(playerCombatModel, skill.clip),
                                 "Data/Resources: missing skill animation " + skill.clip);
        }
        ContentData::Require(stats.level <= nextContent.rules.maximumLevel,
                             "growth limit below current level");
        nextSimulation.Load(contentRoot, nextContent.simulationFile, nextContent.regions,
                            nextContent.sourceFile);
        nextMap.Generate(seed, nextContent);
        ContentData::Require(nextContent.societyFile.empty() || !nextContent.simulationFile.empty(),
                             "society requires a world simulation file");
        nextSociety.Load(contentRoot, nextContent.societyFile, nextContent, modelCache,
                         seed ^ 0x8734u, nextSimulation.Minute());
        nextSociety.ReconcilePositions(nextMap);
        nextWildernessSpawns = PrepareWildernessSpawns(nextContent, nextMap, nextSociety, seed);
        for (const auto& place : nextSociety.LifePlaces())
        {
            ContentData::Require(meshCache3D.Find(place.model) >= 0,
                                 "unknown activity model: " + place.model);
        }
    }
    catch (const std::exception& error)
    {
        contentError = error.what();
        std::cerr << "Content load error: " << contentError << std::endl;
        Notify("외부 데이터 로딩 실패 · 기존 월드를 유지합니다. 콘솔의 파일명과 행을 확인하세요.");
        Profile::Event("content_error", contentError);
        return false;
    }
    contentError.clear();
    scene.Clear();
    lootGroup = numberGroup = minimapGroup = nullptr;
    content = std::move(nextContent);
    map = std::move(nextMap);
    simulation = std::move(nextSimulation);
    society = std::move(nextSociety);
    meteorPolicy = nextMeteor;
    meteorState = {};
    meteorState.timer = meteorPolicy.firstDelay;
    terrain3D.Reset(meshCache3D.Surfaces(), !society.HasConflict());
    society.ResetWildlifeTargets();
    BuildMinimapBackground();
    stats.rules = content.rules;
    completed = stats.level >= content.goalLevel && stats.allocated >= content.goalAllocated &&
                pickups >= content.goalPickups;
    ++expedition;
    std::mt19937 random(seed ^ 0xBAADF00Du);
    player.x = cx = content.startX + .5f;
    player.y = cy = content.startY + .5f;
    enemies.clear();
    drops.clear();
    props.clear();
    shrines.clear();
    waystones.clear();
    destination = -1;
    numbers.clear();
    attackTime = attackCooldown = hurtTime = 0;
    phase = movement = 0;
    ResetPlayerMotion();
    ResetPlayerSkills();
    paused = statPanel = false;
    stats.health = stats.MaximumHealth();
    stats.potions = std::max(stats.potions, stats.rules.minimumPotions);
    ClearInput();

    std::vector<RandomLevelMap::Cell> candidates = map.reachable;
    std::shuffle(candidates.begin(), candidates.end(), random);
    for (const auto& district : map.districts)
    {
        std::size_t count = 0;
        for (const auto& cell : candidates)
        {
            if (count >= district.population.size())
            {
                break;
            }
            float x = cell.x + .5f, y = cell.y + .5f;
            if (std::abs(cell.x - district.center.x) > district.radiusX - 1 ||
                std::abs(cell.y - district.center.y) > district.radiusY - 1 ||
                std::hypot(x - player.x, y - player.y) < 10 || !map.CanStand(x, y, .35f))
            {
                continue;
            }
            bool free = std::all_of(enemies.begin(), enemies.end(),
                                    [&](const Enemy& other)
                                    {
                                        return std::hypot(x - other.x, y - other.y) >= 3;
                                    });
            for (const auto& place : society.LifePlaces())
            {
                if (std::hypot(x - place.position.x, y - place.position.y) < 9)
                {
                    free = false;
                    break;
                }
            }
            if (!free)
            {
                continue;
            }
            Enemy enemy(this);
            enemy.type = content.Enemy(district.population[count]);
            enemy.SetPosition(x, y);
            enemy.homeX = x;
            enemy.homeY = y;
            enemy.route = {x, y};
            enemy.decisionTime = static_cast<float>(enemies.size() % 10) * .05f;
            enemy.maximumHealth = enemy.health = enemy.type.health;
            enemy.phase = static_cast<float>(random() % 100);
            enemy.nextAttack = int(enemy.phase) % (int(enemy.type.attacks.size()) + 1);
            enemies.push_back(enemy);
            ++count;
        }
    }
    wildernessSpawns = std::move(nextWildernessSpawns);
    populationRandomState = seed ^ 0x53A92C17u;
    BuildWildernessPopulation();
    PrepareMeteorPool();
    // Keep the teaching item on valid ground even when the authored start changes.
    for (const auto& cell : map.reachable)
    {
        if (std::hypot(cell.x + .5f - player.x, cell.y + .5f - player.y) <= 1.5f &&
            map.CanStand(cell.x + .5f, cell.y + .5f))
        {
            SpawnDrop(cell.x + .5f, cell.y + .5f, true);
            break;
        }
    }
    for (const auto& placement : map.placements)
    {
        const auto& type = content.Prop(placement.id);
        props.emplace_back(this, placement.x, placement.y, type);
        auto& prop = props.back();
        prop.scale = placement.scale;
        prop.facing = placement.facing;
        prop.light = placement.light;
        prop.title = placement.title;
        prop.note = placement.note;
        if (type.role == "shrine")
        {
            shrines.push_back(props.size() - 1);
            if (!prop.title.empty())
            {
                waystones.push_back(props.size() - 1);
            }
        }
        prop.mesh3D = meshCache3D.PropModel(prop.type.id, int(prop.model));
        prop.placedParts =
            meshCache3D.Place(prop.mesh3D, {prop.x, Terrain3D::Height(prop.x, prop.y), prop.y},
                              prop.facing < 0 ? 3.14159f : 0, prop.scale);
        Vec3 minimum, maximum;
        meshCache3D.Bounds(prop.mesh3D, minimum, maximum);
        const float extentX = std::max(std::abs(minimum.x), std::abs(maximum.x)) * prop.scale;
        const float extentZ = std::max(std::abs(minimum.z), std::abs(maximum.z)) * prop.scale;
        prop.bounds3DMin = {-extentX, minimum.y * prop.scale - 1, -extentZ};
        prop.bounds3DMax = {extentX, maximum.y * prop.scale + 1, extentZ};
        if (type.ground)
        {
            prop.SetRenderPasses(ActorPassBit(ActorPass::Ground));
        }
        if (!prop.note.empty())
        {
            prop.SetRenderPasses(prop.RenderPasses() | ActorPassBit(ActorPass::Overlay));
        }
    }
    for (auto it = attuned.begin(); it != attuned.end();)
    {
        const bool present = std::any_of(waystones.begin(), waystones.end(),
                                         [&](std::size_t index)
                                         {
                                             return props[index].title == *it;
                                         });
        if (present)
        {
            ++it;
        }
        else
        {
            it = attuned.erase(it);
        }
    }
    CreateCitizens();
    CloseConversation();
    focusedNpc = -1;
    journalOpen = false;
    BuildScene();
    return true;
}

void LevelOne::Key(unsigned char key, bool down)
{
    if (key >= 'A' && key <= 'Z')
    {
        key += 32;
    }
    bool previous = keys[key];
    keys[key] = down;
    if (!down || previous)
    {
        return;
    }

    if (SocietyKey(key))
    {
        return;
    }

    if (stats.health <= 0)
    {
        if (key == 'r')
        {
            if (!Generate())
            {
                return;
            }
            Notify("다시 일어섰습니다. 획득한 경험치와 능력치는 유지됩니다.");
        }
        return;
    }
    if (key == 27)
    {
        if (skillTreeShown)
        {
            skillTreeShown = false;
        }
        else if (statPanel)
        {
            statPanel = false;
        }
        else
        {
            paused = !paused;
        }
        ClearInput();
        return;
    }
    if (paused || !player.IsActive())
    {
        return;
    }

    if (key == '\t')
    {
        statPanel = !statPanel;
        ClearInput();
        return;
    }
    if (statPanel)
    {
        if (key >= '1' && key <= '3')
        {
            if (stats.Allocate(key - '0'))
            {
                Notify("능력치를 올렸습니다. 전투 수치에 즉시 적용됩니다.");
            }
            else
            {
                Notify("남은 능력치 포인트가 없습니다. 경험치를 더 모으세요.");
            }
        }
        return;
    }
    if (key == 'c' && !skillTreeShown)
    {
        BeginEvade();
        return;
    }
    if (key == 't')
    {
        skillTreeShown = !skillTreeShown;
        Notify(skillTreeShown ? "기술 트리 · [ ] 단계 이동 · 1~6 배우기 · T 닫기"
                              : "기술 시전 · 1~6 사용 · [ ] 페이지 이동");
        return;
    }
    if (key == '[' || key == ']')
    {
        skillPage = (skillPage + (key == ']' ? 1 : skillPageCount - 1)) % skillPageCount;
        return;
    }
    if (key >= '1' && key < '1' + LevelData::PlayerSkillsPerPage)
    {
        const int slot = skillPage * LevelData::PlayerSkillsPerPage + key - '1';
        if (skillTreeShown)
        {
            LearnPlayerSkill(slot);
        }
        else
        {
            TryPlayerSkill(slot);
        }
        return;
    }
    if (key == 'g' && !skillTreeShown)
    {
        SelectWaystone();
    }
    else if (key == 'v' && !skillTreeShown)
    {
        TravelToWaystone();
    }
    else if (key == 'e')
    {
        Interact();
    }
    else if (key == 'm')
    {
        minimapOverviewShown = !minimapOverviewShown;
    }
    else if (key == 'q')
    {
        if (stats.Heal())
        {
            Notify("성혈 회복약 사용 · 체력 " + std::to_string(stats.rules.healing) + " 회복");
        }
        else
        {
            Notify(stats.potions == 0 ? "회복약이 없습니다." : "체력이 가득 차 있습니다.");
        }
    }
    else if (key == 'r')
    {
        const Prop* shrine = FindShrine();
        bool atShrine = shrine && std::hypot(player.x - shrine->x, player.y - shrine->y) <= 3;
        bool cleared = std::all_of(enemies.begin(), enemies.end(),
                                   [](const Enemy& e)
                                   {
                                       return !e.IsActive() || e.dead;
                                   });
        if (atShrine || cleared)
        {
            if (!Generate())
            {
                return;
            }
            Notify("새 지형이 생성되었습니다. 경험치·능력치·소지품은 유지됩니다.");
        }
        else
        {
            Notify("새 사냥터는 시작 제단 근처 또는 모든 적 처치 후에 생성할 수 있습니다.");
        }
    }
}

void LevelOne::Move(float& x, float& y, float dx, float dy)
{
    if (map.CanStand(x + dx, y))
    {
        x += dx;
    }
    if (map.CanStand(x, y + dy))
    {
        y += dy;
    }
}

void LevelOne::Kill(Enemy& enemy, bool playerCredit)
{
    if (!enemy.IsActive() || enemy.dead)
    {
        return;
    }
    enemy.dead = true;
    enemy.respawnRemaining = enemy.wilderness ? content.respawnSeconds : 0;
    enemy.health = 0;
    enemy.windup = 0;
    enemy.strikeTime = 0;
    enemy.attackPattern = -1;
    society.MonsterKilled(map.DistrictAt(static_cast<int>(enemy.x), static_cast<int>(enemy.y)).id,
                          playerCredit);
    if (!playerCredit)
    {
        return;
    }
    ++kills;
    int reward = enemy.type.experience;
    int levels = stats.AddExperience(reward);
    SpawnDrop(enemy.x, enemy.y, (kills - 1) % stats.rules.dropPeriod == 0);
    SpawnNumber(enemy.x, enemy.y, 1.6f, "+" + std::to_string(reward) + " 경험치", true);
    if (levels > 0)
    {
        Notify("레벨 " + std::to_string(stats.level) + " 달성! [T] 기술 포인트 +" +
               std::to_string(levels * 3) + " · [Tab] 능력치 배분");
    }
}

LevelOne::PlayerAttackShape LevelOne::PlayerStrikeShape() const
{
    return attackStep == 2 ? PlayerAttackShape{stats.rules.attackRange * 1.16f, .78f}
                           : PlayerAttackShape{stats.rules.attackRange, PlayerAttackAlignment};
}

void LevelOne::Attack()
{
    const auto shape = PlayerStrikeShape();
    // Hive units are ordinary hostiles; X is still required to attack inhabitants.
    if (keys['x'] || society.HasConflict())
    {
        for (std::size_t i = 0; i < society.Npcs().size(); ++i)
        {
            const auto& npc = society.Npcs()[i];
            if (!keys['x'] && !society.IsHive(int(i)))
            {
                continue;
            }
            const float dx = npc.x - player.x, dy = npc.y - player.y;
            const float distance = std::hypot(dx, dy);
            const float alignment =
                distance > .01f ? (dx * attackAimX + dy * attackAimY) / distance : 1;
            if (npc.Alive() && distance <= shape.reach && alignment >= shape.alignment &&
                map.Visible(player.x, player.y, npc.x, npc.y))
            {
                society.PlayerAttack(static_cast<int>(i), stats.Attack(), simulation);
            }
        }
    }
    PROFILE_SCOPE(Combat);
    for (auto& enemy : enemies)
    {
        if (!enemy.IsActive() || enemy.dead)
        {
            continue;
        }
        float dx = enemy.x - player.x, dy = enemy.y - player.y;
        float distance = std::hypot(dx, dy);
        float alignment = distance > .01f ? (dx * attackAimX + dy * attackAimY) / distance : 1;
        if (distance <= shape.reach && alignment >= shape.alignment &&
            map.Visible(player.x, player.y, enemy.x, enemy.y))
        {
            StrikeEnemy(enemy, stats.Attack());
        }
    }
}

void LevelOne::StrikeEnemy(Enemy& enemy, int power)
{
    const int damage = std::max(1, power - enemy.type.defense);
    enemy.health = std::max(0, enemy.health - damage);
    enemy.flash = .18f;
    enemy.cooldown = std::max(enemy.cooldown, .4f);
    SpawnNumber(enemy.x, enemy.y, .8f, std::to_string(damage), false);
    if (enemy.health == 0)
    {
        Kill(enemy);
    }
}

bool LevelOne::DamagePlayer(int power)
{
    const bool evading = evadeTime > .12f && evadeTime < .33f;
    if (power <= 0 || hurtTime > 0 || stats.health <= 0 || evading)
    {
        return false;
    }
    const int incoming = std::max(1, power - stats.Defense());
    const float multiplier = wardTime > 0 ? 1 - wardReduction : 1.f;
    const int damage = std::max(1, static_cast<int>(std::lround(incoming * multiplier)));
    stats.health = std::max(0, stats.health - damage);
    if (stats.health == 0)
    {
        playerCast = {};
        evadeTime = 0;
        wardTime = wardReduction = 0;
    }
    hurtTime = stats.rules.invulnerability;
    hitReactionTime = PlayerHitDuration;
    SpawnNumber(player.x, player.y, .8f, "-" + std::to_string(damage), false);
    return true;
}

void LevelOne::Interact()
{
    Drop* nearest = nullptr;
    float best = 1.8f;
    for (auto& drop : drops)
    {
        float distance = std::hypot(drop.x - player.x, drop.y - player.y);
        if (drop.IsActive() && !drop.collected && distance < best &&
            map.Visible(player.x, player.y, drop.x, drop.y))
        {
            best = distance;
            nearest = &drop;
        }
    }
    if (nearest)
    {
        nearest->collected = true;
        nearest->Destroy();
        ++pickups;
        if (nearest->potion)
        {
            ++stats.potions;
            Notify("성혈 회복약 획득 · [Q]로 사용");
        }
        else
        {
            ++stats.fragments;
            Notify("성혈 파편 획득 · 제단에서 " + std::to_string(stats.rules.exchangeCost) +
                   "개로 회복약을 교환합니다.");
        }
        return;
    }
    const Prop* record = nullptr;
    float recordDistance = LoreReadDistance;
    for (const auto& prop : props)
    {
        if (prop.note.empty())
        {
            continue;
        }
        const float distance = std::hypot(player.x - prop.x, player.y - prop.y);
        if (distance <= recordDistance && CanRead(prop, distance))
        {
            record = &prop;
            recordDistance = distance;
        }
    }
    if (record && record->type.role != "shrine")
    {
        Notify(record->title + " · " + record->note);
        noticeTime = 12;
        return;
    }
    const Prop* shrine = record ? record : FindShrine();
    if (shrine && std::hypot(player.x - shrine->x, player.y - shrine->y) <= 3)
    {
        stats.health = stats.MaximumHealth();
        if (stats.fragments >= stats.rules.exchangeCost)
        {
            stats.fragments -= stats.rules.exchangeCost;
            ++stats.potions;
            Notify("제단에서 휴식 · 파편 " + std::to_string(stats.rules.exchangeCost) +
                   "개를 회복약으로 교환했습니다.");
        }
        else
        {
            Notify("제단에서 체력을 회복했습니다. [R] 새 사냥터 생성");
        }
        if (record)
        {
            const bool first = attuned.insert(shrine->title).second;
            Notify(shrine->title + (first ? " 개방 · " : " · ") + shrine->note + "\n" + notice);
            noticeTime = 7;
        }
    }
}

bool LevelOne::CanRead(const Prop& prop, float distance) const
{
    if (distance > LoreReadDistance)
    {
        return false;
    }
    // A blocking table is read from its walkable edge.
    const float inset = prop.type.blocking && distance > 0 ? std::min(1.f, .8f / distance) : 0;
    return map.Visible(player.x, player.y, prop.x + (player.x - prop.x) * inset,
                       prop.y + (player.y - prop.y) * inset);
}

const LevelOne::Prop* LevelOne::FindShrine() const
{
    const Prop* nearest = nullptr;
    float best = 1000000.f;
    for (const std::size_t index : shrines)
    {
        const auto& prop = props[index];
        if (prop.IsActive())
        {
            float distance = std::hypot(prop.x - player.x, prop.y - player.y);
            if (distance < best)
            {
                nearest = &prop;
                best = distance;
            }
        }
    }
    return nearest;
}

void LevelOne::SelectWaystone()
{
    if (waystones.empty())
    {
        return;
    }
    if (destination < 0)
    {
        std::stable_sort(waystones.begin(), waystones.end(),
                         [&](std::size_t a, std::size_t b)
                         {
                             return std::hypot(props[a].x - player.x, props[a].y - player.y) <
                                    std::hypot(props[b].x - player.x, props[b].y - player.y);
                         });
    }
    if (++destination >= int(waystones.size()))
    {
        destination = -1;
    }
}

void LevelOne::TravelToWaystone()
{
    if (destination < 0)
    {
        Notify("[G]로 목적지를 먼저 선택하세요.");
        return;
    }
    const auto& target = props[waystones[destination]];
    const Prop* source = nullptr;
    float closest = LoreReadDistance;
    for (const auto index : waystones)
    {
        const auto& stone = props[index];
        const float distance = std::hypot(player.x - stone.x, player.y - stone.y);
        if (distance <= closest && stone.IsActive() && attuned.count(stone.title) &&
            CanRead(stone, distance))
        {
            source = &stone;
            closest = distance;
        }
    }
    if (!source)
    {
        Notify("개방한 제단 옆에서만 이동할 수 있습니다.");
        return;
    }
    if (source == &target || !target.IsActive() || !attuned.count(target.title))
    {
        Notify("직접 찾아가 [E]로 개방한 다른 제단을 선택하세요.");
        return;
    }
    if (attackTime > 0 || hurtTime > 0 || playerCast.slot >= 0 || attackCooldown > 0 ||
        evadeTime > 0)
    {
        Notify("전투 동작이 끝난 뒤 이동하세요.");
        return;
    }
    const auto nearby = [&](float x, float y)
    {
        return std::hypot(player.x - x, player.y - y) < 6 ||
               std::hypot(target.x - x, target.y - y) < 6;
    };
    for (const auto& enemy : enemies)
    {
        if (enemy.IsActive() && !enemy.dead && !enemy.meteorDormant && nearby(enemy.x, enemy.y))
        {
            Notify("제단 주변에 괴물이 있습니다.");
            return;
        }
    }
    for (int i = 0; i < int(society.Npcs().size()); ++i)
    {
        const auto& npc = society.Npcs()[i];
        if (npc.Alive() && society.IsHive(i) && nearby(npc.x, npc.y))
        {
            Notify("군체가 제단을 위협하고 있습니다.");
            return;
        }
    }
    for (const auto& fire : meteorState.fires)
    {
        if (nearby(fire.x + .5f, fire.y + .5f))
        {
            Notify("제단 주변이 불타고 있습니다.");
            return;
        }
    }
    if (!map.CanStand(target.x, target.y))
    {
        Notify("도착 지점이 막혀 있습니다.");
        return;
    }
    player.SetPosition(target.x, target.y);
    cx = player.x;
    cy = player.y;
    movement = 0;
    focusedNpc = -1;
    ResetPlayerMotion();
    Notify(target.title + " 도착 · " + target.note);
    Profile::Event("waystone_travel", target.title);
    destination = -1;
}

void LevelOne::DrawWayfinder(Renderer& r) const
{
    if (waystones.empty() || skillTreeShown)
    {
        return;
    }
    const Color amber(.98f, .79f, .48f), teal(.5f, .92f, .86f);
    const float x = (348 + minimap.x) * .5f;
    const std::string count = std::to_string(attuned.size()) + "/" +
                              std::to_string(waystones.size());
    std::string label = "기억의 제단  " + count + "   [G] 길 찾기";
    Color tint = amber;
    if (destination >= 0)
    {
        const auto& target = props[waystones[destination]];
        const float dx = target.x - player.x, dy = target.y - player.y;
        const int sector = int(std::floor(std::atan2(dy, dx) * 4 / Pi + 8.5f)) % 8;
        static constexpr const char* directions[] = {"동", "남동", "남", "남서",
                                                      "서", "북서", "북", "북동"};
        const bool open = attuned.count(target.title) != 0;
        tint = open ? teal : amber;
        const float distance = std::hypot(dx, dy);
        if (distance <= LoreReadDistance)
        {
            label = target.title + (open ? "   [G] 다음 제단" : "   [E] 개방");
        }
        else
        {
            label = target.title + "   " + directions[sector] + " " +
                    std::to_string(int(distance)) + (open ? "   [V] 이동" : "   미개방");
        }
    }
    const float width = r.TextWidth(label, 16);
    if (width + 40 <= minimap.x - 348)
    {
        r.Panel(x - width * .5f - 14, 16, width + 28, 34);
        r.Text(x - width * .5f, 39, label, tint, 16);
    }
    else if (destination >= 0 && width + 48 < r.Width())
    {
        r.Panel(18, 124, width + 28, 32);
        r.Text(32, 146, label, tint, 16);
    }
}

void LevelOne::Update(float dt)
{
    if (paused || statPanel || stats.health <= 0)
    {
        PublishMonitoring(dt);
        return;
    }
    time += dt;
    noticeTime -= dt;
    simulation.Update(dt);
    society.Update(dt, simulation, map, {player.x, player.y});
    UpdateRespawns(dt);
    BuildEcologyIndex();
    scene.Update(dt);
    focusedNpc = -1;
    float nearestNpcDistance = 3.5f;
    for (std::size_t i = 0; i < society.Npcs().size(); ++i)
    {
        const auto& npc = society.Npcs()[i];
        const float distance = std::hypot(npc.x - player.x, npc.y - player.y);
        if (npc.Alive() && distance < nearestNpcDistance &&
            map.Visible(player.x, player.y, npc.x, npc.y))
        {
            focusedNpc = int(i);
            nearestNpcDistance = distance;
        }
    }
    if (talkingNpc >= 0 && (!society.IsConversationActive(talkingNpc) || stats.health <= 0))
    {
        CloseConversation();
        Notify("대화가 끝났습니다. 상대는 자신의 행동을 이어갑니다.");
    }
    PublishMonitoring(dt);
    DamagePlayer(society.TakePlayerDamage());
    autosaveTime += dt;
    if (autosaveAllowed && autosaveTime >= 60)
    {
        SaveWorld(false);
        autosaveTime = 0;
    }
    numbers.remove_if(
        [](const FloatingText& number)
        {
            return number.IsDestroyed();
        });
    drops.remove_if(
        [](const Drop& drop)
        {
            return drop.IsDestroyed();
        });

    cx += (player.x - cx) * (1 - std::exp(-dt * 6));
    cy += (player.y - cy) * (1 - std::exp(-dt * 6));

    if (!completed && stats.level >= content.goalLevel &&
        stats.allocated >= content.goalAllocated && pickups >= content.goalPickups)
    {
        completed = true;
        Notify("현재 지역 목표 달성! 전투와 성장을 계속하거나 제단에서 새 사냥터를 만드세요.");
    }
}

Point LevelOne::Project(float x, float y, float z, Renderer& r) const
{
    const Vec3 p = r.Project3D({x, Terrain3D::Height(x, y) + z / 42.f, y});
    return {p.x, p.y};
}

void LevelOne::Render(Renderer& r)
{
    Profile::Set(Profile::Metric::MapWidth, map.Width);
    Profile::Set(Profile::Metric::MapHeight, map.Height);
    Profile::Set(Profile::Metric::EnemyCount, double(enemies.size()));
    Profile::Set(Profile::Metric::PropCount, double(props.size()));
    Profile::Set(Profile::Metric::DropCount, double(drops.size()));
    Profile::Set(Profile::Metric::NumberCount, double(numbers.size()));
    Profile::Set(Profile::Metric::Paused, paused || statPanel || stats.health <= 0 ? 1 : 0);
    simulation.RecordMetrics(
        map.DistrictAt(static_cast<int>(player.x), static_cast<int>(player.y)).id);
    minimap.SetVisible(r.Width() >= 560 && r.Height() >= 430);
    minimap.SetPosition(r.Width() - MinimapWidth - 18, 16);
    minimapGroup->SetClipRect(
        {minimap.x, minimap.y, minimap.x + MinimapWidth, minimap.y + MinimapHeight});
    camera3D.Update({cx, Terrain3D::Height(cx, cy) + .6f, cy}, r.Width(), r.Height());
    const float sun = std::sin((float(simulation.Minute() % 1440) - 360) * Pi / 720);
    camera3D.daylight = std::clamp(.5f + sun * .85f, 0.f, 1.f);
    camera3D.twilight = std::max(0.f, 1.f - std::abs(sun) * 2.8f);
    r.UseWorld3D(camera3D);
    scene.Render(r, time, {0, 0});
}

void LevelOne::DrawGround(Renderer& r)
{
    terrain3D.Draw(r, map);
}

void LevelOne::DrawAtmosphere(Renderer& r)
{
    for (const auto& step : waterSteps)
    {
        if (step.remaining <= 0)
        {
            continue;
        }
        const float remaining = step.remaining / WaterStepLifetime;
        const float progress = 1 - remaining;
        DrawGroundRing(r, step.position, .34f, Color(.42f, .81f, .94f, .46f * remaining),
                       progress, .09f);
        if (progress < .36f)
        {
            const float rise = progress / .36f;
            for (float side : {-1.f, 1.f})
            {
                const Vec3 spray{step.position.x + side * std::cos(step.direction) * rise * .13f,
                                 Terrain3D::Height(step.position.x, step.position.y) + .09f +
                                     .22f * std::sin(rise * Pi),
                                 step.position.y - side * std::sin(step.direction) * rise * .13f};
                r.Effect3D(WorldEffect::Spark, ViewEffectQuad(spray, .06f, .17f, side * .35f),
                           Color(.46f, .77f, .90f, .58f * (1 - rise)));
            }
        }
    }
}

void LevelOne::DrawGroundRing(Renderer& r, Point center, float radius, Color color,
                              float progress, float width) const
{
    const float x = center.x, z = center.y;
    const float diameter = 2 * radius / RingOuterRadius;
    const float slopeX = Terrain3D::Height(x + .5f, z) - Terrain3D::Height(x - .5f, z);
    const float slopeZ = Terrain3D::Height(x, z + .5f) - Terrain3D::Height(x, z - .5f);
    Mat4 quad = Mat4::Translation({x, Terrain3D::Height(x, z) + .065f, z});
    // Keep the horizontal hit radius while following the local terrain tangent.
    quad.m[0] = diameter;
    quad.m[1] = diameter * slopeX;
    quad.m[5] = diameter * slopeZ;
    quad.m[6] = diameter;
    quad.m[9] = -1;
    quad.m[10] = 0;
    r.Effect3D(WorldEffect::Ring, quad, color, progress, width);
}

Mat4 LevelOne::ViewEffectQuad(Vec3 position, float width, float height, float roll) const
{
    return Mat4::Translation(position) * Mat4::Rotation({1, 0, 0}, -Camera3D::Elevation) *
           Mat4::Rotation({0, 0, 1}, roll) * Mat4::Scale({width, height, 1});
}

void LevelOne::DrawPlayer(Renderer& r, ActorPass pass)
{
    if (pass != ActorPass::World)
    {
        return;
    }
    Pose3D pose;
    pose.phase = phase;
    pose.movement = movement;
    pose.speed = stats.rules.moveSpeed * movement;
    pose.distance = phase / 4;
    pose.time = time;
    pose.flash = hitReactionTime / PlayerHitDuration;
    if (attackTime <= 0 && pose.flash <= .01f && playerTransitionDuration > 0)
    {
        pose.transition = playerTransition;
        pose.transitionPhase = std::clamp(playerTransitionElapsed / playerTransitionDuration,
                                          0.f, 1.f);
    }
    if (evadeTime > 0)
    {
        pose.actionClip = "EvadeStep";
        pose.actionPhase = 1 - evadeTime / EvadeDuration;
        pose.transition = LocomotionTransition::None;
    }
    else if (playerCast.slot >= 0)
    {
        const auto& skill = content.playerSkills[playerCast.slot];
        const float elapsed = skill.Duration() - playerCast.remaining;
        const bool melee = skill.clip.compare(0, 7, "Pilgrim") == 0 ||
                           skill.clip == "RitePierce" || skill.clip == "RiteDash";
        const float contact = melee ? 19.f / 31.f : .5f;
        pose.actionClip = skill.clip.c_str();
        pose.actionPhase = elapsed < skill.windup
                               ? contact * elapsed / skill.windup
                               : contact + (1 - contact) * (elapsed - skill.windup) /
                                               skill.recovery;
        pose.attack = .01f + .99f * (elapsed / skill.Duration());
        pose.transition = LocomotionTransition::None;
    }
    else if (attackTime > 0)
    {
        const float elapsed = stats.rules.attackDuration - attackTime;
        pose.attack = elapsed < stats.rules.attackHitTime
                          ? .01f + .44f * elapsed / std::max(.001f, stats.rules.attackHitTime)
                          : .45f + .55f * (elapsed - stats.rules.attackHitTime) /
                                       std::max(.001f, stats.rules.attackDuration -
                                                           stats.rules.attackHitTime);
        constexpr float bladeContact = 19.f / 31.f;
        pose.actionClip = PlayerAttackClips[attackStep];
        pose.actionPhase = pose.attack < .45f ? pose.attack / .45f * bladeContact
                                             : bladeContact + (pose.attack - .45f) / .55f *
                                                                  (1 - bladeContact);
    }
    else if (hitReactionTime > 0)
    {
        pose.actionClip = "Hit";
        pose.actionPhase = 1 - hitReactionTime / PlayerHitDuration;
    }
    else if (pose.transition == LocomotionTransition::StopRun)
    {
        pose.actionClip = "BrakeStep";
        pose.actionPhase = pose.transitionPhase;
    }
    const Color ring = evadeTime > .12f && evadeTime < .33f
                           ? Color(.39f, 1.19f, 1.21f, .79f)
                           : Color(.98f, .76f, .38f, .42f);
    DrawGroundRing(r, {player.x, player.y}, .52f, ring, 1, .05f);
    meshCache3D.Draw(
        r, playerCombatModel, {player.x, Terrain3D::Height(player.x, player.y), player.y},
        attackTime > 0 ? std::atan2(-attackAimX, -attackAimY) : playerVisualYaw, 1, pose);
    if (attackTime > 0)
    {
        const auto shape = PlayerStrikeShape();
        const Color color = attackStep == 2   ? Color(1.45f, .44f, .16f)
                            : attackStep == 1 ? Color(.82f, .95f, 1.27f)
                                              : Color(1.32f, .83f, .42f);
        DrawAttackEffect(r, {player.x, Terrain3D::Height(player.x, player.y), player.y},
                         std::atan2(-attackAimX, -attackAimY), pose.attack, shape.reach,
                         color, std::acos(shape.alignment), attackStep);
    }
    if (playerCast.slot >= 0)
    {
        DrawPlayerSkillEffect(r);
    }
    if (wardTime > 0)
    {
        const float alpha = std::min(.38f, wardTime * .55f);
        DrawGroundRing(r, {player.x, player.y}, .94f, Color(.43f, .74f, 1.27f, alpha),
                       1, .065f);
    }
}

void LevelOne::DrawAttackEffect(Renderer& r, Vec3 position, float yaw, float progress, float reach,
                                Color color, float halfAngle, int swing) const
{
    if (progress < .31f || progress >= .92f)
    {
        return;
    }
    const float sweep = std::min(1.f, (progress - .31f) / .32f);
    color.a *= std::min(1.f, (.92f - progress) / .31f);
    const float flash = std::max(0.f, 1.f - std::abs(progress - .48f) / .16f);
    if (flash > 0)
    {
        const float energy = flash * color.a * .60f;
        const Vec3 point = position + Vec3{-std::sin(yaw) * reach * .63f, .85f,
                                           -std::cos(yaw) * reach * .63f};
        r.EffectLight3D(point, Color(color.r * energy, color.g * energy, color.b * energy),
                        2.7f);
    }
    const float diameter = 2 * reach / SweepRadius;
    if (swing == 2)
    {
        const Mat4 vertical = Mat4::Translation(position + Vec3{0, .76f, 0}) *
                              Mat4::Rotation({0, 1, 0}, yaw + Pi * .5f) *
                              Mat4::Rotation({0, 0, 1}, -.74f) *
                              Mat4::Scale({diameter, 3.45f, 1});
        constexpr float verticalHalfAngle = .91f;
        r.Effect3D(WorldEffect::Sweep, vertical, color, sweep, verticalHalfAngle);
        const float tipAngle = (sweep * 2 - 1) * verticalHalfAngle;
        const Vec3 tip = vertical.Transform({std::sin(tipAngle) * SweepRadius * .5f,
                                             std::cos(tipAngle) * SweepRadius * .5f, 0});
        Color glint = color;
        glint.a *= .64f * std::min(1.f, sweep * 4);
        r.Effect3D(WorldEffect::Spark, ViewEffectQuad(tip, .19f, .47f, -.27f), glint);
        if (progress >= .45f)
        {
            const float impact = (progress - .45f) / .47f;
            const Point contact{position.x - std::sin(yaw) * reach * .83f,
                                position.z - std::cos(yaw) * reach * .83f};
            color.a *= .62f;
            DrawGroundRing(r, contact, .62f, color, impact, .13f);
        }
        return;
    }
    const bool backhand = swing == 1;
    const Mat4 horizontal = Mat4::Translation(position + Vec3{0, backhand ? 1.15f : .99f, 0}) *
                            Mat4::Rotation({0, 1, 0}, yaw + Pi) *
                            Mat4::Rotation({0, 0, 1}, backhand ? -.20f : .17f) *
                            Mat4::Rotation({1, 0, 0}, Pi * .5f) *
                            Mat4::Scale({diameter, diameter, 1});
    r.Effect3D(WorldEffect::Sweep, horizontal, color, sweep, backhand ? -halfAngle : halfAngle);
}

void LevelOne::DrawEnemyPattern(Renderer& r, const Enemy& enemy,
                               const EnemyAttackDefinition& attack, float remaining) const
{
    if (enemy.dead || (enemy.windup <= 0 && remaining <= 0))
    {
        return;
    }
    const bool striking = enemy.windup <= 0;
    const float progress = striking ? 1 - remaining : 1 - enemy.windup / attack.windup;
    const Point center{enemy.attackX, enemy.attackY};
    Color tint = attack.color;
    tint.a = striking ? remaining : .46f + .48f * progress;
    if (striking && (attack.shape == EnemyAttackDefinition::Shape::Burst ||
                     attack.shape == EnemyAttackDefinition::Shape::Ring ||
                     attack.shape == EnemyAttackDefinition::Shape::Cross))
    {
        const float energy = remaining * remaining * 1.25f;
        const Vec3 point{center.x, Terrain3D::Height(center.x, center.y) + .52f, center.y};
        r.EffectLight3D(point, Color(tint.r * energy, tint.g * energy, tint.b * energy),
                        std::clamp(attack.reach * 1.5f, 2.8f, 6.4f));
    }
    const float thickness = striking ? .13f : .08f;
    auto edge = [&](Point first, Point last)
    {
        const float dx = last.x - first.x, dz = last.y - first.y;
        const float length = std::hypot(dx, dz);
        if (length < .001f)
        {
            return;
        }
        const int segments = std::max(1, int(std::ceil(length / 1.15f)));
        const float step = 1.f / segments;
        float startHeight = Terrain3D::Height(first.x, first.y);
        for (int i = 0; i < segments; ++i)
        {
            const float end = (i + 1) * step, middle = end - step * .5f;
            const float endHeight = Terrain3D::Height(first.x + dx * end, first.y + dz * end);
            Mat4 quad = Mat4::Translation({first.x + dx * middle,
                                          (startHeight + endHeight) * .5f + .10f,
                                          first.y + dz * middle});
            quad.m[0] = dz * thickness / length;
            quad.m[2] = -dx * thickness / length;
            quad.m[4] = dx * step * 1.04f;
            quad.m[5] = (endHeight - startHeight) * 1.04f;
            quad.m[6] = dz * step * 1.04f;
            quad.m[9] = -1;
            quad.m[10] = 0;
            r.Effect3D(WorldEffect::TelegraphEdge, quad, tint, progress);
            startHeight = endHeight;
        }
    };
    auto arcPoint = [&](float angle, float radius)
    {
        return Point{center.x - std::sin(angle) * radius, center.y - std::cos(angle) * radius};
    };
    auto arc = [&](float start, float end, float radius, int segments)
    {
        Point previous = arcPoint(start, radius);
        for (int i = 1; i <= segments; ++i)
        {
            const Point next = arcPoint(start + (end - start) * i / segments, radius);
            edge(previous, next);
            previous = next;
        }
    };

    using Shape = EnemyAttackDefinition::Shape;
    if (attack.shape == Shape::Cone)
    {
        const float left = enemy.yaw - attack.width, right = enemy.yaw + attack.width;
        edge(center, arcPoint(left, attack.reach));
        edge(center, arcPoint(right, attack.reach));
        arc(left, right, attack.reach, 12);
        if (striking)
        {
            DrawAttackEffect(r, {center.x, Terrain3D::Height(center.x, center.y), center.y},
                             enemy.yaw, .45f + progress * .55f, attack.reach, tint, attack.width);
        }
        return;
    }
    if (attack.shape == Shape::Ring || attack.shape == Shape::Burst)
    {
        arc(0, 2 * Pi, attack.reach, 24);
        if (attack.shape == Shape::Ring)
        {
            arc(0, 2 * Pi, attack.width, 16);
        }
        else if (!striking)
        {
            const float travel = std::clamp((progress - .35f) / .65f, 0.f, 1.f);
            const float x = enemy.x + (center.x - enemy.x) * travel;
            const float z = enemy.y + (center.y - enemy.y) * travel;
            const float lift = .35f + .7f * std::sin(travel * Pi);
            const Vec3 point{x, Terrain3D::Height(x, z) + lift, z};
            r.Effect3D(WorldEffect::Flare, ViewEffectQuad(point, .46f, .46f), tint,
                       progress, 6);
        }
        if (striking)
        {
            const float inner = attack.shape == Shape::Ring ? attack.width : 0.f;
            const float radius = inner + (attack.reach - inner) * (.25f + progress * .75f);
            DrawGroundRing(r, center, radius, tint, 1, .09f);
            if (attack.shape == Shape::Burst)
            {
                const Vec3 point{center.x, Terrain3D::Height(center.x, center.y) + .40f, center.y};
                r.Effect3D(WorldEffect::Plume, ViewEffectQuad(point, attack.reach * 2, .85f),
                           tint, progress);
            }
        }
        return;
    }
    auto lanePoint = [&](Point forward, float distance, float across)
    {
        return Point{center.x + forward.x * distance + forward.y * across,
                     center.y + forward.y * distance - forward.x * across};
    };
    const float far = attack.reach, width = attack.width;
    if (attack.shape == Shape::Cross)
    {
        const auto forward = attack.LaneDirection(enemy.yaw, 0);
        const Point corners[] = {{-far, -width}, {-width, -width}, {-width, -far},
                                 {width, -far}, {width, -width}, {far, -width},
                                 {far, width}, {width, width}, {width, far},
                                 {-width, far}, {-width, width}, {-far, width}};
        Point previous = lanePoint(forward, corners[11].x, corners[11].y);
        for (const auto& corner : corners)
        {
            const Point next = lanePoint(forward, corner.x, corner.y);
            edge(previous, next);
            previous = next;
        }
        return;
    }
    for (int lane = 0; lane < attack.LaneCount(); ++lane)
    {
        const auto forward = attack.LaneDirection(enemy.yaw, lane);
        const Point nearLeft = lanePoint(forward, 0, -width);
        const Point nearRight = lanePoint(forward, 0, width);
        const Point farLeft = lanePoint(forward, far, -width);
        const Point farRight = lanePoint(forward, far, width);
        edge(nearLeft, nearRight);
        edge(nearRight, farRight);
        edge(farRight, farLeft);
        edge(farLeft, nearLeft);
    }
}

void LevelOne::DrawEnemy(Renderer& r, const Enemy& enemy, ActorPass pass)
{
    if (pass == ActorPass::Shadow)
    {
        return;
    }
    if (pass == ActorPass::World || pass == ActorPass::Ground)
    {
        Pose3D pose;
        pose.phase = enemy.phase;
        pose.movement = enemy.dead ? 0 : enemy.movement;
        pose.speed = enemy.type.speed * pose.movement;
        pose.distance = enemy.phase / enemy.type.gait;
        pose.time = time;
        pose.flash = enemy.flash * 4;
        pose.collapse = enemy.collapse;
        const auto* pattern = enemy.Pattern();
        const auto& clip = pattern ? pattern->clip : enemy.type.strikeClip;
        const float recovery = enemy.RecoveryDuration();
        constexpr float impactDuration = .24f;
        const float recoveryPhase = 1 - std::clamp(enemy.strikeTime / recovery, 0.f, 1.f);
        if (enemy.windup > 0)
        {
            const float progress = 1 - enemy.windup / enemy.WindupDuration();
            pose.attack = .01f + .44f * progress;
        }
        else if (enemy.strikeTime > 0)
        {
            pose.attack = .45f + .55f * recoveryPhase;
        }
        if (!clip.empty() && pose.attack > 0)
        {
            const float contact = pattern ? pattern->contact : enemy.type.clipContact;
            pose.actionClip = clip.c_str();
            pose.actionPhase = enemy.windup > 0
                                   ? contact * (1 - enemy.windup / enemy.WindupDuration())
                                   : contact + (1 - contact) * recoveryPhase;
        }
        else if (pose.attack <= 0 && enemy.flash > 0 && !enemy.dead)
        {
            pose.actionClip = "Hit";
            pose.actionPhase = 1 - enemy.flash / .18f;
        }
        const float yaw = enemy.yaw;
        const Vec3 position{enemy.x, Terrain3D::Height(enemy.x, enemy.y), enemy.y};
        meshCache3D.Draw(r, static_cast<int>(enemy.type.model), position, yaw,
                         enemy.type.model == ModelId::Brute ? 1.25f : 1, pose);
        if (enemy.flash > 0)
        {
            const float remaining = std::min(1.f, enemy.flash / .18f);
            const float age = 1 - remaining;
            for (int i = 0; i < 4; ++i)
            {
                const float angle = i * Pi * .5f + yaw;
                const float spread = .24f + age * .38f;
                const Vec3 hit = position + Vec3{std::cos(angle) * spread,
                                                 .86f + age * (.17f + .12f * i),
                                                 std::sin(angle) * spread};
                r.Effect3D(WorldEffect::Spark,
                           ViewEffectQuad(hit, .09f, .25f, std::cos(angle) * .52f),
                           Color(1.18f, .22f, .13f, .8f * remaining));
            }
        }
        const bool slam = enemy.type.slamRadius > 0;
        const bool pounce = enemy.type.model == ModelId::Crawler;
        const Point center{enemy.attackX, enemy.attackY};
        const float radius = enemy.AttackRadius();
        const float remaining =
            enemy.strikeTime > 0
                ? std::clamp(1 - (recovery - enemy.strikeTime) / impactDuration, 0.f, 1.f)
                : 0.f;
        if (pattern)
        {
            DrawEnemyPattern(r, enemy, *pattern, remaining);
            return;
        }
        Color tint = slam     ? Color(1.4f, .48f, .12f)
                     : pounce ? Color(1.02f, .32f, .95f)
                              : Color(1.16f, .25f, .12f);
        const float flightDuration = enemy.LaunchDuration();
        if (!enemy.dead && enemy.type.tumbleRecovery > 0 && enemy.windup > 0 &&
            enemy.windup < flightDuration)
        {
            const float flight = 1 - enemy.windup / flightDuration;
            const Vec3 trail{position.x + std::sin(yaw) * .38f,
                             position.y + .28f + .43f * std::sin(flight * Pi),
                             position.z + std::cos(yaw) * .38f};
            Color streak = tint;
            streak.a = .46f * std::sin(flight * Pi);
            r.Effect3D(WorldEffect::Spark, ViewEffectQuad(trail, .12f, .56f, .86f), streak,
                       flight);
        }
        if (!enemy.dead && (enemy.windup > 0 || (slam && remaining > 0)))
        {
            tint.a = enemy.windup > 0 ? 1.f - .44f * enemy.windup / enemy.WindupDuration()
                                      : .57f * remaining;
            DrawGroundRing(r, center, radius, tint, 1, .055f);
        }
        if (!enemy.dead && !enemy.type.strikeClip.empty() && remaining > 0)
        {
            const float impact = 1 - remaining;
            tint.a = remaining;
            if (slam || pounce || enemy.type.tumbleRecovery > 0)
            {
                const float impactRadius = radius * (slam ? 1.f : .70f);
                DrawGroundRing(r, center, impactRadius, tint, impact, .11f);
                const float energy = remaining * remaining * (slam ? .98f : .58f);
                const Vec3 light{center.x, Terrain3D::Height(center.x, center.y) + .43f,
                                 center.y};
                r.EffectLight3D(light, Color(tint.r * energy, tint.g * energy, tint.b * energy),
                                2.f + impactRadius);
                if (enemy.type.tumbleRecovery > 0)
                {
                    const Vec3 dust{center.x, Terrain3D::Height(center.x, center.y) + .18f,
                                    center.y};
                    r.Effect3D(WorldEffect::Plume,
                               ViewEffectQuad(dust, impactRadius * (1 + impact), .52f),
                               Color(.51f, .35f, .25f, .46f * remaining), impact);
                }
            }
            else
            {
                DrawAttackEffect(r, position + Vec3{0, -.24f, 0}, yaw, pose.attack,
                                 radius * .86f, tint, .91f);
            }
            const int sparks = slam ? 7 : 4;
            const float spread = radius * (.23f + .60f * impact);
            for (int i = 0; i < sparks; ++i)
            {
                const float angle = pounce ? yaw + Pi + (i - 1.5f) * .45f
                                            : yaw + i * 2 * Pi / sparks;
                const float x = center.x + std::sin(angle) * spread;
                const float z = center.y + std::cos(angle) * spread;
                const float lift = (slam ? .60f : .29f) * std::sin(impact * Pi);
                const Vec3 point{x, Terrain3D::Height(x, z) + .18f + lift, z};
                r.Effect3D(WorldEffect::Spark,
                           ViewEffectQuad(point, slam ? .16f : .10f, slam ? .54f : .31f,
                                          std::sin(angle) * .72f),
                           tint);
            }
        }
    }
    else if (pass == ActorPass::Overlay && !enemy.dead &&
             std::hypot(enemy.x - player.x, enemy.y - player.y) < 8 &&
             (enemy.health < enemy.maximumHealth || enemy.windup > 0))
    {
        Point p = Project(enemy.x, enemy.y, enemy.type.barHeight, r);
        r.Rect(p.x - 25, p.y, 50, 5, Color(.06f, .07f, .07f));
        r.Rect(p.x - 24, p.y + 1, 48.f * enemy.health / enemy.maximumHealth, 3,
               Color(.72f, .16f, .17f));
        r.Text(p.x - r.TextWidth(enemy.type.name, 13) * .5f, p.y - 5, enemy.type.name,
               Color(.8f, .73f, .62f), 13);
    }
}

void LevelOne::DrawProp(Renderer& r, const Prop& prop, ActorPass pass)
{
    if (pass == ActorPass::Overlay)
    {
        if (!journalOpen && talkingNpc < 0 && !paused && !statPanel && stats.health > 0 &&
            CanRead(prop, std::hypot(player.x - prop.x, player.y - prop.y)))
        {
            const Point p = Project(prop.x, prop.y, 70, r);
            const std::string label = "[E] " + prop.title;
            const float width = r.TextWidth(label, 16);
            r.Panel(p.x - width * .5f - 8, p.y - 22, width + 16, 26);
            r.Text(p.x - width * .5f, p.y - 4, label, Color(.94f, .83f, .60f), 16);
        }
        return;
    }
    if (pass != ActorPass::World && pass != ActorPass::Ground)
    {
        return;
    }
    Color tint(1, 1, 1);
    Point p = Project(prop.x, prop.y, 0, r), hero = Project(player.x, player.y, 45, r);
    if (prop.type.tall && prop.y >= player.y && hero.y < p.y &&
        std::abs(hero.x - p.x) < prop.bounds3DMax.x * camera3D.pixelsPerUnit + 16 &&
        hero.y > Project(prop.x, prop.y, prop.bounds3DMax.y * 42, r).y - 20)
    {
        tint.a = .30f;
    }
    Pose3D pose;
    pose.time = time;
    if (!prop.placedParts.empty())
    {
        meshCache3D.DrawPlaced(r, prop.placedParts, tint);
    }
    else
    {
        meshCache3D.Draw(r, prop.mesh3D, {prop.x, Terrain3D::Height(prop.x, prop.y), prop.y},
                         prop.facing < 0 ? 3.14159f : 0, prop.scale, pose, tint);
    }
    if (prop.type.role == "shrine" && !prop.title.empty())
    {
        const bool open = attuned.count(prop.title) != 0;
        const Color light = open ? Color(.32f, 1.24f, 1.19f) : Color(1.5f, .85f, .32f);
        const Vec3 base{prop.x, Terrain3D::Height(prop.x, prop.y), prop.y};
        r.Light3D(base + Vec3{0, 1.6f, 0}, light);
        DrawGroundRing(r, {prop.x, prop.y}, 1.12f, Color(light.r, light.g, light.b, .42f),
                       1, .045f);
        const float pulse = .54f + .09f * std::sin(time * 2.4f);
        r.Effect3D(WorldEffect::Flare, ViewEffectQuad(base + Vec3{0, 2.1f, 0}, pulse, pulse),
                   Color(light.r, light.g, light.b, .82f));
    }
    else if (prop.light.a > 0 || prop.type.role == "brazier" || prop.type.role == "shrine")
    {
        r.Light3D({prop.x, Terrain3D::Height(prop.x, prop.y) + 1.8f, prop.y},
                  prop.light.a > 0 ? prop.light : Color(1.5f, .45f, .12f));
    }
}

void LevelOne::DrawDrop(Renderer& r, const Drop& drop)
{
    Pose3D pose;
    pose.time = time;
    meshCache3D.Draw(
        r, static_cast<int>(drop.potion ? ModelId::Potion : ModelId::Fragment),
        {drop.x, Terrain3D::Height(drop.x, drop.y) + .15f + std::sin(time * 2) * .08f, drop.y},
        time * .7f, 1, pose);
}

void LevelOne::DrawNumber(Renderer& r, const FloatingText& number)
{
    Point p = Project(number.x, number.y, 65 + (1.6f - number.remaining) * 15, r);
    r.Text(p.x - 20, p.y, number.text,
           number.reward ? Color(.83f, .72f, .39f) : Color(.95f, .72f, .62f), 17);
}

void LevelOne::DrawUI(Renderer& r)
{
    const Color ink(.93f, .92f, .85f), muted(.75f, .78f, .73f), gold(.89f, .74f, .48f);
    r.Panel(18, 16, 330, 107);
    r.Rect(18, 27, 3, 26, Color(.79f, .30f, .19f));
    r.Text(32, 45, map.RegionName(int(player.x), int(player.y)), gold, 21);
    const auto minute = simulation.Minute();
    const auto clockLabel = std::to_string(minute / 1440 + 1) + "일  " +
                            std::to_string(minute / 60 % 24) + (minute % 60 < 10 ? ":0" : ":") +
                            std::to_string(minute % 60);
    r.Text(330 - r.TextWidth(clockLabel, 14), 44, clockLabel, muted, 14);
    r.Text(32, 73,
           "Lv." + std::to_string(stats.level) + "  체력 " + std::to_string(stats.health) + " / " +
               std::to_string(stats.MaximumHealth()),
           ink, 18);
    if (!minimap.IsVisible())
    {
        const auto position = PositionLabel(static_cast<int>(player.x), static_cast<int>(player.y));
        r.Text(std::min(330.f, r.Width() - 12.f) - r.TextWidth(position, 14), 73, position, gold, 14);
    }
    r.Rect(32, 84, 298, 10, Color(.13f, .07f, .07f));
    const float healthWidth = 298.f * std::max(0, stats.health) / stats.MaximumHealth();
    r.Rect(32, 84, healthWidth, 10, Color(.63f, .105f, .14f));
    r.Rect(32, 84, healthWidth, 2, Color(.97f, .42f, .28f));
    for (int segment = 1; segment < 10; ++segment)
    {
        r.Rect(32 + 29.8f * segment, 84, 1, 10, Color(.08f, .04f, .04f, .5f));
    }
    const float experience = stats.level >= stats.rules.maximumLevel
                                 ? 1.f
                                 : float(stats.experience) / stats.RequiredExperience();
    r.Rect(32, 104, 298, 4, Color(.12f, .13f, .12f));
    r.Rect(32, 104, 298 * experience, 4, gold);
    r.Rect(32, 113, 298 * (1 - evadeCooldown / EvadeDelay), 3, Color(.43f, .8f, .78f));
    if (minimap.IsVisible())
    {
        r.Text(264, 73, evadeCooldown > 0 ? "회복 중" : "C 회피", muted, 14);
    }
    if (talkingNpc >= 0 || journalOpen || paused || statPanel || stats.health <= 0)
    {
        return;
    }
    DrawPlayerSkillHud(r);
    DrawWayfinder(r);
    if (noticeTime > 0)
    {
        const float available = minimap.IsVisible() ? minimap.x - 30 : r.Width() - 36.f;
        const float width = std::min(620.f, available);
        const float top = destination >= 0 && r.Width() < 900 ? 162.f : 132.f;
        r.Panel(18, top, width, 84);
        r.WrappedText(32, top + 24, width - 28, notice, ink, 16);
    }
    const float strip = std::min(870.f, r.Width() - 36.f);
    const float left = (r.Width() - strip) * .5f;
    r.Panel(left, r.Height() - 52.f, strip, 38);
    const std::string stock = "Q 회복약 " + std::to_string(stats.potions) + "   파편 " +
                              std::to_string(stats.fragments) + "   Tab 능력치 " +
                              std::to_string(stats.points);
    r.Text(left + 12, r.Height() - 27.f, stock, gold, 15);
    const std::string controls = strip >= 780
                                     ? "WASD 이동   Space 공격   E 조사   F 대화   J 기록   "
                                       "K 저장   L 불러오기"
                                     : "E 조사   F 대화   J 기록";
    const float right = left + strip - r.TextWidth(controls, 14) - 12;
    if (right > left + 24 + r.TextWidth(stock, 15))
    {
        r.Text(right, r.Height() - 27.f, controls, muted, 14);
    }
}

namespace
{
void BuildMinimapTerrain(const RandomLevelMap& map, std::vector<Renderer::MeshVertex>& mesh,
                         int left, int top, int width, int height, int stride, float cellSize)
{
    Profile::Add(Profile::Metric::MinimapCacheBuild);
    Profile::Add(Profile::Metric::MinimapTiles, double(width) * height);
    mesh.clear();
    const int columns = (width + stride - 1) / stride;
    std::vector<int> row(columns);
    for (int y = 0; y < height; y += stride)
    {
        const int endY = std::min(y + stride, height);
        for (int col = 0; col < columns; ++col)
        {
            const int x = col * stride, endX = std::min(x + stride, width);
            int tile = map.Tile(left + (x + endX - 1) / 2, top + (y + endY - 1) / 2);
            // Preserve narrow roads when sampling the overview.
            for (int sy = y; stride > 1 && tile != 4 && sy < endY; ++sy)
            {
                for (int sx = x; sx < endX; ++sx)
                {
                    if (map.Tile(left + sx, top + sy) == 4)
                    {
                        tile = 4;
                        break;
                    }
                }
            }
            row[col] = tile;
        }
        int col = 0;
        while (col < columns)
        {
            const int tile = row[col];
            if (tile == 0)
            {
                ++col;
                continue;
            }
            const int begin = col++;
            while (col < columns && row[col] == tile)
            {
                ++col;
            }
            const Color color = tile == 2   ? Color(.19f, .39f, .44f)
                                : tile == 4 ? Color(.57f, .45f, .29f)
                                : tile == 1 ? Color(.42f, .43f, .38f)
                                            : Color(.24f, .30f, .23f);
            const float x0 = begin * stride * cellSize;
            const float x1 = std::min(col * stride, width) * cellSize;
            const float y0 = y * cellSize, y1 = endY * cellSize;
            for (Point point : {Point{x0, y0}, Point{x1, y0}, Point{x1, y1},
                                Point{x0, y0}, Point{x1, y1}, Point{x0, y1}})
            {
                mesh.push_back({point.x, point.y, color.r, color.g, color.b, color.a, 0, 0, 0});
            }
        }
    }
}
} // namespace

void LevelOne::BuildMinimapBackground()
{
    const int longestSide = std::max(map.Width, map.Height);
    const int stride = longestSide > 512 ? (longestSide + 255) / 256 : 1;
    BuildMinimapTerrain(map, minimapOverview, 0, 0, map.Width, map.Height, stride,
                        MinimapSize / longestSide);
    minimapLocalReady = false;
}

void LevelOne::DrawMinimap(Renderer& r)
{
    PROFILE_SCOPE(Minimap);
    const Color gold(1.f, .83f, .32f), ink(.89f, .91f, .85f);
    const Color dark(.06f, .08f, .07f);
    const float mapX = minimap.x + MinimapPadding, mapY = minimap.y + MinimapHeaderHeight;
    const int playerX = static_cast<int>(player.x), playerY = static_cast<int>(player.y);
    r.Panel(minimap.x, minimap.y, MinimapWidth, MinimapHeight);
    r.Text(mapX, minimap.y + 22, minimapOverviewShown ? "전체 지도" : "주변 지도", ink, 16);
    const std::string toggle = minimapOverviewShown ? "[M] 주변" : "[M] 전체";
    r.Text(mapX + MinimapSize - r.TextWidth(toggle, 13), minimap.y + 22, toggle, ink, 13);
    r.Rect(mapX, mapY, MinimapSize, MinimapSize, dark);

    Point origin{mapX, mapY};
    int left = 0, top = 0;
    const float scale = MinimapSize /
                        (minimapOverviewShown ? std::max(map.Width, map.Height) : LocalMinimapSpan);
    if (minimapOverviewShown)
    {
        origin.x += (MinimapSize - map.Width * scale) * .5f;
        origin.y += (MinimapSize - map.Height * scale) * .5f;
        r.AppendMesh(minimapOverview, origin);
        Profile::Set(Profile::Metric::MinimapCacheVertices, double(minimapOverview.size()));
    }
    else
    {
        left = playerX - LocalMinimapSpan / 2;
        top = playerY - LocalMinimapSpan / 2;
        if (!minimapLocalReady || left != minimapLocalX || top != minimapLocalY)
        {
            BuildMinimapTerrain(map, minimapLocal, left, top, LocalMinimapSpan, LocalMinimapSpan, 1,
                                scale);
            minimapLocalX = left;
            minimapLocalY = top;
            minimapLocalReady = true;
        }
        r.AppendMesh(minimapLocal, origin);
        Profile::Set(Profile::Metric::MinimapCacheVertices, double(minimapLocal.size()));
    }

    const auto project = [&](float x, float y)
    {
        return Point{origin.x + (x - left) * scale, origin.y + (y - top) * scale};
    };
    const auto dot = [&](float x, float y, float radius, Color color)
    {
        const Point p = project(x, y);
        if (p.x - radius >= mapX && p.x + radius <= mapX + MinimapSize &&
            p.y - radius >= mapY && p.y + radius <= mapY + MinimapSize)
        {
            r.Rect(p.x - radius, p.y - radius, radius * 2, radius * 2, color);
        }
    };
    if (minimapOverviewShown)
    {
        const auto& routes = society.EconomyTradeRelations();
        const auto& regions = society.Regions();
        for (const auto& district : map.districts)
        {
            if (district.villageRadius > 0)
            {
                const bool restricted = std::any_of(routes.begin(), routes.end(),
                                                    [&](const auto& entry)
                                                    {
                                                        const auto [source, buyer] = entry.first;
                                                        return regions[buyer].id == district.id &&
                                                               !society.EconomyTradeAllowed(source,
                                                                                            buyer);
                                                    });
                dot(district.x + .5f, district.y + .5f, 2.5f,
                    restricted ? Color(1.f, .44f, .16f) : ink);
            }
        }
    }
    else
    {
        for (const auto& enemy : enemies)
        {
            if (enemy.IsVisible() && !enemy.dead)
            {
                dot(enemy.x, enemy.y, 1.5f, Color(.97f, .26f, .23f));
            }
        }
        for (const auto& npc : society.Npcs())
        {
            if (npc.Alive())
            {
                dot(npc.x, npc.y, 1.5f, society.Factions()[npc.faction].color);
            }
        }
        if (const Prop* shrine = FindShrine())
        {
            dot(shrine->x, shrine->y, 3.f, Color(.33f, .93f, .87f));
        }
    }
    for (int i = 0; i < int(waystones.size()); ++i)
    {
        const auto& stone = props[waystones[i]];
        const Color tint = attuned.count(stone.title) ? Color(.27f, 1.f, .88f)
                                                     : Color(.94f, .64f, .32f);
        dot(stone.x, stone.y, 2.5f, dark);
        dot(stone.x, stone.y, 1.6f, tint);
    }
    if (destination >= 0)
    {
        const auto& stone = props[waystones[destination]];
        const Point p = project(stone.x, stone.y);
        const Point hero = project(player.x, player.y);
        const float dx = p.x - hero.x, dy = p.y - hero.y;
        const float size = std::max(std::abs(dx), std::abs(dy));
        const float t = minimapOverviewShown ? 1.f : std::min(1.f, 72.f / std::max(1.f, size));
        const Point mark{hero.x + dx * t, hero.y + dy * t};
        const float radius = 5 + std::sin(time * 3);
        r.Line({mark.x - radius, mark.y}, {mark.x + radius, mark.y}, 2, gold);
        r.Line({mark.x, mark.y - radius}, {mark.x, mark.y + radius}, 2, gold);
    }
    if (player.IsVisible())
    {
        const Point p = project(player.x, player.y);
        const auto diamond = [&](float radius, Color color)
        {
            r.Quad({p.x, p.y - radius}, {p.x + radius, p.y}, {p.x, p.y + radius},
                   {p.x - radius, p.y}, color);
        };
        diamond(8, dark);
        diamond(6, gold);
    }
    r.Text(mapX, mapY + MinimapSize + 20, "내 위치  " + PositionLabel(playerX, playerY), gold, 15);
}

void LevelOne::DrawMenus(Renderer& r)
{
    DrawSocietyUI(r);
    const Color ink(.88f, .87f, .79f), muted(.60f, .65f, .61f), gold(.78f, .64f, .39f);
    if (statPanel)
    {
        r.Rect(0, 0, static_cast<float>(r.Width()), static_cast<float>(r.Height()),
               Color(0, 0, 0, .75f));
        float width = std::min(700.f, r.Width() - 40.f), x = (r.Width() - width) / 2, y = 160;
        r.Panel(x, y, width, 354);
        r.Text(x + 24, y + 43, "능력치 배분  ·  남은 포인트 " + std::to_string(stats.points), gold,
               23);
        r.Text(x + 24, y + 87,
               "레벨업 " + std::to_string(stats.rules.pointsPerLevel) + "포인트 · 체력 +" +
                   std::to_string(stats.rules.healthPerLevel) + " / 공격 +" +
                   std::to_string(stats.rules.attackPerLevel),
               muted, 18);
        r.Text(x + 24, y + 140,
               "[1] 힘 " + std::to_string(stats.strength) + "   → 공격력 +" +
                   std::to_string(stats.rules.attackPerStrength),
               ink, 22);
        r.Text(x + 24, y + 195,
               "[2] 생명 " + std::to_string(stats.vitality) + "   → 최대 체력 +" +
                   std::to_string(stats.rules.healthPerVitality),
               ink, 22);
        r.Text(x + 24, y + 250,
               "[3] 저항 " + std::to_string(stats.resilience) + "   → 방어력 +" +
                   std::to_string(stats.rules.defensePerResilience),
               ink, 22);
        r.Text(x + 24, y + 316, "[Tab / ESC] 돌아가기 · 능력치 창에서는 전투가 멈춥니다.", muted,
               17);
    }
    if (IsExitMenuOpen())
    {
        r.Rect(0, 0, static_cast<float>(r.Width()), static_cast<float>(r.Height()),
               Color(0, 0, 0, .78f));
        r.Panel(50, 160, std::min(740.f, r.Width() - 100.f), 252);
        r.Text(76, 210, stats.health <= 0 ? "육체가 무너졌습니다" : content.title, gold, 25);
        r.WrappedText(76, 260, r.Width() - 152.f,
                      stats.health <= 0
                          ? "[R] 재도전 · 획득한 경험치와 능력치는 유지되고 맵은 새로 생성됩니다."
                          : "[ESC] 계속 · 시작 제단에서 E 회복 / R 새 사냥터",
                      ink, 19);
        r.Text(76, 315, stats.health <= 0 ? "[X] 게임 종료" : "[K] 저장    [X] 게임 종료",
               ink, 18);
        r.Text(76, 355, modelCache.Status(), muted, 16);
    }
}

void LevelOne::BeginEvade()
{
    if (evadeCooldown > 0 || attackTime > 0 || playerCast.slot >= 0 || hitReactionTime > 0 ||
        journalOpen || talkingNpc >= 0)
    {
        return;
    }
    const float dx = float(keys['d']) - float(keys['a']);
    const float dy = (float(keys['s']) - float(keys['w'])) / std::sin(Camera3D::Elevation);
    const float length = std::hypot(dx, dy);
    if (length > 0)
    {
        aimX = dx / length;
        aimY = dy / length;
    }
    playerVisualYaw = std::atan2(-aimX, -aimY);
    playerTransition = LocomotionTransition::None;
    playerTransitionDuration = 0;
    evadeTime = EvadeDuration;
    evadeCooldown = EvadeDelay;
    attackChainTime = 0;
    Profile::Event("player_evade", "clip=EvadeStep");
}

void LevelOne::AdvanceEvade(float dt)
{
    const float start = 1 - evadeTime / EvadeDuration;
    evadeTime = std::max(0.f, evadeTime - dt);
    const float end = 1 - evadeTime / EvadeDuration;
    const float distance = 1.1f * (std::cos(Pi * start) - std::cos(Pi * end));
    const int steps = std::max(1, int(std::ceil(distance / .12f)));
    for (int i = 0; i < steps; ++i)
    {
        Move(player.x, player.y, aimX * distance / steps, aimY * distance / steps);
    }
    movement = 0;
    playerWasMoving = false;
}

void LevelOne::UpdatePlayer(float dt)
{
    PROFILE_SCOPE(Player);
    hurtTime = std::max(0.f, hurtTime - dt);
    hitReactionTime = std::max(0.f, hitReactionTime - dt);
    attackCooldown = std::max(0.f, attackCooldown - dt);
    evadeCooldown = std::max(0.f, evadeCooldown - dt);
    attackChainTime = std::max(0.f, attackChainTime - dt);
    const bool usingSkill = playerCast.slot >= 0;
    UpdatePlayerSkills(dt);
    if (usingSkill)
    {
        movement *= std::exp(-dt * 12);
        return;
    }
    for (auto& step : waterSteps)
    {
        step.remaining = std::max(0.f, step.remaining - dt);
    }
    if (evadeTime > 0)
    {
        AdvanceEvade(dt);
        return;
    }
    float sx = (keys['d'] ? 1.f : 0) - (keys['a'] ? 1.f : 0);
    float sy = (keys['s'] ? 1.f : 0) - (keys['w'] ? 1.f : 0);
    const float dx = sx, dy = sy / std::sin(Camera3D::Elevation);
    const float length = std::hypot(dx, dy);
    float oldX = player.x, oldY = player.y;
    const float previousYaw = std::atan2(-aimX, -aimY);
    if (length > 0)
    {
        aimX = dx / length;
        aimY = dy / length;
        if (sx != 0)
        {
            facing = sx > 0 ? 1.f : -1.f;
        }
    }
    if (keys[' '] && attackCooldown <= 0)
    {
        attackStep = attackChainTime > 0 ? (attackStep + 1) % PlayerComboLength : 0;
        attackChainTime = stats.rules.attackCooldown + .35f;
        attackTime = stats.rules.attackDuration;
        attackCooldown = stats.rules.attackCooldown;
        attackResolved = false;
        attackAimX = aimX;
        attackAimY = aimY;
        Profile::Event("player_attack_started", std::string("clip=") + PlayerAttackClips[attackStep]);
    }
    if (length > 0)
    {
        float speed = attackTime > 0 ? stats.rules.attackMoveSpeed : stats.rules.moveSpeed;
        Move(player.x, player.y, aimX * speed * dt, aimY * speed * dt);
    }
    else if (attackTime <= 0 && hitReactionTime <= 0 && movement > .05f &&
             (playerWasMoving || playerTransition == LocomotionTransition::StopRun))
    {
        // Integrate the short braking tail without re-entering the run cycle.
        const float glide = .13f * movement * (1 - std::exp(-12 * dt));
        Move(player.x, player.y, aimX * glide, aimY * glide);
    }
    float moved = std::hypot(player.x - oldX, player.y - oldY);
    const bool moving = length > 0 && moved > .001f;
    movement += ((moving ? 1.f : 0.f) - movement) * (1 - std::exp(-dt * 12));
    phase += moved * 4;
    if (moving)
    {
        const float oldTravel = stepTravel;
        stepTravel += moved;
        if (stepTravel >= StepSpacing)
        {
            stepTravel = std::fmod(stepTravel, StepSpacing);
            const float t = std::clamp((StepSpacing - oldTravel) / moved, 0.f, 1.f);
            const float stepX = player.x - oldX, stepZ = player.y - oldY;
            const float side = (nextWaterStep % 2 == 0 ? -.10f : .10f) / moved;
            const Point foot{oldX + stepX * t - stepZ * side, oldY + stepZ * t + stepX * side};
            if (map.Tile(int(std::floor(foot.x)), int(std::floor(foot.y))) == 2)
            {
                waterSteps[nextWaterStep] = {foot, std::atan2(-stepX, -stepZ), WaterStepLifetime};
                nextWaterStep = (nextWaterStep + 1) % waterSteps.size();
            }
        }
    }
    if (attackTime > 0)
    {
        playerVisualYaw = std::atan2(-attackAimX, -attackAimY);
        playerTransition = LocomotionTransition::None;
        attackTime = std::max(0.f, attackTime - dt);
        if (!attackResolved && attackTime <= stats.rules.attackDuration - stats.rules.attackHitTime)
        {
            attackResolved = true;
            Attack();
        }
    }
    else
    {
        constexpr float turn = 6.2831853f;
        const float desiredYaw = std::atan2(-aimX, -aimY);
        const float inputTurn = std::remainder(desiredYaw - previousYaw, turn);
        const float visualTurn = std::remainder(desiredYaw - playerVisualYaw, turn);
        playerVisualYaw =
            std::remainder(playerVisualYaw + std::clamp(visualTurn, -dt * 11, dt * 11), turn);
        playerTransitionElapsed += dt;
        if (playerTransitionElapsed >= playerTransitionDuration)
        {
            playerTransition = LocomotionTransition::None;
        }
        if (std::abs(inputTurn) >= 1.f && std::abs(inputTurn) <= 2.25f && length > 0)
        {
            playerTransition = inputTurn > 0 ? LocomotionTransition::TurnLeft
                                             : LocomotionTransition::TurnRight;
            playerTransitionDuration = .26f;
            playerTransitionElapsed = 0;
        }
        else if (moving != playerWasMoving)
        {
            playerTransition = moving ? LocomotionTransition::StartRun
                                      : LocomotionTransition::StopRun;
            playerTransitionDuration = moving ? .29f : .24f;
            playerTransitionElapsed = 0;
        }
    }
    playerWasMoving = moving;
}

void LevelOne::ResetPlayerMotion()
{
    evadeTime = evadeCooldown = 0;
    playerVisualYaw = attackTime > 0 ? std::atan2(-attackAimX, -attackAimY)
                                    : std::atan2(-aimX, -aimY);
    playerTransition = LocomotionTransition::None;
    playerTransitionElapsed = playerTransitionDuration = 0;
    playerWasMoving = movement > .5f;
    waterSteps = {};
    nextWaterStep = 0;
    stepTravel = 0;
    attackStep = 0;
    attackChainTime = hitReactionTime = 0;
}

void LevelOne::BuildScene()
{
    auto& world = scene.CreateGroup(scene.Root(), "World");
    auto& ground = scene.CreateGroup(world, "Terrain");
    auto& statics = scene.CreateGroup(world, "Static sectors");
    auto& characters = scene.CreateGroup(world, "Characters");
    lootGroup = &scene.CreateGroup(world, "Loot");
    numberGroup = &scene.CreateGroup(world, "Floating text");
    auto& effects = scene.CreateGroup(world, "Atmosphere");
    auto& ui = scene.CreateGroup(scene.Root(), "UI", true);
    auto& hudGroup = scene.CreateGroup(ui, "HUD");
    minimapGroup = &scene.CreateGroup(ui, "Minimap clip");
    auto& menuGroup = scene.CreateGroup(ui, "Menus");

    atmosphere.SetTickEnabled(false);
    atmosphere.SetRenderPasses(ActorPassBit(ActorPass::Effects));
    scene.Attach(atmosphere, effects);
    disasters.SetTickEnabled(true);
    disasters.ClearRenderBounds();
    disasters.SetRenderPasses(ActorPassBit(ActorPass::World) | ActorPassBit(ActorPass::Effects));
    scene.Attach(disasters, effects);
    terrain.SetTickEnabled(false);
    hud.SetTickEnabled(false);
    minimap.SetTickEnabled(false);
    menus.SetTickEnabled(false);
    terrain.SetRenderPasses(ActorPassBit(ActorPass::Ground));
    player.SetRenderPasses(ActorPassBit(ActorPass::Shadow) | ActorPassBit(ActorPass::World));
    player.SetRenderBounds({-160, -180, 160, 100});
    hud.SetRenderPasses(ActorPassBit(ActorPass::UI));
    minimap.SetRenderPasses(ActorPassBit(ActorPass::UI));
    minimap.SetRenderBounds({0, 0, MinimapWidth, MinimapHeight});
    menus.SetRenderPasses(ActorPassBit(ActorPass::UI));
    scene.Attach(terrain, ground);
    // Player inputs precede one Actor-owned movement/combat update per inhabitant.
    scene.Attach(player, characters);
    for (auto& place : activityPlaces)
    {
        scene.Attach(place, statics);
    }
    for (auto& citizen : citizens)
    {
        scene.Attach(citizen, characters);
    }
    for (auto& enemy : enemies)
    {
        Vec3 minimum, maximum;
        meshCache3D.Bounds(int(enemy.type.model), minimum, maximum);
        const float scale = enemy.type.model == ModelId::Brute ? 1.25f : 1.f;
        enemy.bounds3DMin = minimum * scale;
        enemy.bounds3DMax = maximum * scale;
        const float extentOffset = enemy.type.tumbleRecovery > 0
                                       ? enemy.type.lungeDistance
                                       : (enemy.type.slamRadius > 0 ? 0 : enemy.type.range * .5f);
        float effectExtent = enemy.AttackRadius() + extentOffset;
        for (const auto& attack : enemy.type.attacks)
        {
            const float extent = attack.shape == EnemyAttackDefinition::Shape::Burst
                                     ? attack.maxDistance + attack.reach
                                     : attack.reach + attack.width;
            effectExtent = std::max(effectExtent, extent + .15f);
        }
        enemy.bounds3DMin.y = std::min(enemy.bounds3DMin.y, -2.f);
        enemy.bounds3DMin.x = std::min(enemy.bounds3DMin.x, -effectExtent);
        enemy.bounds3DMin.z = std::min(enemy.bounds3DMin.z, -effectExtent);
        enemy.bounds3DMax.x = std::max(enemy.bounds3DMax.x, effectExtent);
        enemy.bounds3DMax.z = std::max(enemy.bounds3DMax.z, effectExtent);
        scene.Attach(enemy, characters);
    }
    for (auto& drop : drops)
    {
        scene.Attach(drop, *lootGroup);
    }
    scene.Attach(hud, hudGroup);
    scene.Attach(minimap, *minimapGroup);
    scene.Attach(menus, menuGroup);

    std::unordered_map<int, Scene::Node*> sectors;
    for (auto& prop : props)
    {
        int key = static_cast<int>(prop.x / 8) + static_cast<int>(prop.y / 8) * 128;
        auto& sector = sectors[key];
        if (!sector)
        {
            sector = &scene.CreateGroup(statics, "Sector " + std::to_string(key));
        }
        prop.SetTickEnabled(false);
        scene.Attach(prop, *sector);
    }
}

void LevelOne::SpawnDrop(float x, float y, bool potion)
{
    drops.emplace_back(this, x, y, potion, false);
    drops.back().SetTickEnabled(false);
    if (lootGroup)
    {
        scene.Attach(drops.back(), *lootGroup);
    }
}

void LevelOne::SpawnNumber(float x, float y, float remaining, const std::string& text, bool reward)
{
    numbers.emplace_back(this, x, y, remaining, text, reward);
    scene.Attach(numbers.back(), *numberGroup);
}
