#include "stdafx.h"
#include "LevelOne.h"
#include "WorldMonitor.h"
#include "Profiler.h"
#include "Platform.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace
{
template<typename Entries>
std::optional<std::string> OptionalId(const Entries& entries, int index)
{
    return index < 0 ? std::nullopt : std::optional<std::string>(entries[index].id);
}

bool NearVillage(float x, float y, float villageX, float villageY, float radius)
{
    const float dx = x - villageX;
    const float dy = y - villageY;
    return std::abs(dx) < radius && std::abs(dy) < radius && std::hypot(dx, dy) < radius;
}

struct ResidentStats
{
    float healthSum = 0;
    int wounded = 0, hungry = 0;
};
} // namespace

void LevelOne::PublishMonitoring(float dt)
{
    if (!started)
    {
        return;
    }
    monitorTime += dt;
    if (monitorTime < 1)
    {
        return;
    }
    monitorTime = 0;
    PROFILE_SCOPE(WorldMonitor);

    WorldMonitor::Snapshot snapshot{};
    snapshot.timestamp = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::system_clock::now().time_since_epoch())
                             .count();
    snapshot.sessionId = Platform::ProcessId();
    snapshot.contentSignature = society.Signature();
    snapshot.sequence = ++monitorSequence;
    snapshot.generation = expedition;
    snapshot.worldMinute = simulation.Minute();
    snapshot.world = worldFile;
    snapshot.paused = paused || statPanel || stats.health <= 0;
    snapshot.width = map.Width;
    snapshot.height = map.Height;
    snapshot.villageTotal = std::count_if(content.regions.begin(), content.regions.end(),
                                          [](const RegionDefinition& region)
                                          {
                                              return region.villageRadius > 0;
                                          });
    snapshot.playerX = player.x;
    snapshot.playerY = player.y;
    snapshot.playerHealth = stats.health;
    snapshot.playerLevel = stats.level;
    snapshot.disaster.stage = meteorState.phase;
    snapshot.disaster.x = meteorState.impact.x;
    snapshot.disaster.y = meteorState.impact.y;
    snapshot.disaster.burningCells = meteorState.fires.size();

    const auto& npcs = society.Npcs();
    const auto& factions = society.Factions();
    const auto& regions = society.Regions();
    const auto& lives = society.LifeStates();
    const auto& places = society.LifePlaces();
    const auto& workers = society.EconomyWorkers();
    const auto& council = society.CouncilState();
    snapshot.council.region = OptionalId(regions, council.region);
    snapshot.council.stage = council.stage;
    snapshot.council.nextMeeting = council.nextMeeting;
    snapshot.council.deadline = council.deadline;
    snapshot.council.discussionUntil = council.discussionUntil;
    for (int attendee : council.attending)
    {
        if (attendee >= 0 && attendee < static_cast<int>(npcs.size()))
        {
            snapshot.council.attendees.push_back(npcs[attendee].id);
        }
    }
    const bool hasEconomy = society.HasEconomy();
    snapshot.npcs.reserve(npcs.size());
    snapshot.regions.resize(regions.size());
    snapshot.factions.resize(factions.size());
    std::vector<ResidentStats> residents(regions.size());

    for (std::size_t i = 0; i < npcs.size(); ++i)
    {
        const auto& n = npcs[i];
        auto& row = snapshot.npcs.emplace_back();
        row.id = n.id;
        row.name = n.name;
        row.role = n.role;
        row.socialRank = society.CivicRankName(n.socialRank);
        row.occupation = n.occupation;
        row.goal = n.goal;
        row.faction = factions[n.faction].id;
        row.region = regions[n.region].id;
        row.activity = society.LifeLabel(static_cast<int>(i));
        row.targetNpc = OptionalId(npcs, n.target);
        row.alive = n.Alive();
        row.courier = society.IsCourier(static_cast<int>(i));
        row.x = n.x;
        row.y = n.y;
        row.health = n.health;
        row.food = n.food;
        row.infection = n.infection;
        row.action = static_cast<int>(n.action);
        row.wildTarget = n.wildTarget;
        row.windup = n.windup;
        row.cooldown = n.cooldown;
        row.attackAttempts = n.attackAttempts;
        row.attackHits = n.attackHits;
        row.attackMisses = n.attackMisses;
        row.damageDealt = n.damageDealt;
        row.combatClass = n.combatClass;
        row.attackPattern = n.attackPattern;
        row.combatLevel = n.combatLevel;
        row.combatExperience = n.combatExperience;
        row.combatPoints = n.combatPoints;
        row.combatMastery = n.combatMastery;
        for (int pattern = 1; pattern < 32; ++pattern)
        {
            if ((n.learnedAttacks & (std::uint32_t{1} << pattern)) != 0)
            {
                row.learnedSkills.emplace_back(society.AttackPatternName(pattern));
            }
        }
        row.pathRemaining = n.waypoint < n.path.size() ? n.path.size() - n.waypoint : 0;
        row.pathRetry = n.pathRetry;
        row.pathFailures = n.pathFailures;
        if (row.courier)
        {
            row.courierDestination = society.CourierDestination(static_cast<int>(i));
        }
        row.lastAttack = n.lastAttack;
        row.speech = n.speech;
        row.knownRegions = n.memories.size();

        auto& home = snapshot.regions[n.home];
        ++home.residentTotal;
        if (row.alive)
        {
            ++snapshot.npcAlive;
            ++snapshot.regions[n.region].localNpc;
            ++snapshot.factions[n.faction].members;
            ++home.residentAlive;
            auto& resident = residents[n.home];
            resident.healthSum += n.health / 100;
            resident.wounded += n.health < 65;
            resident.hungry += i < lives.size() && lives[i].satiation < 35 &&
                               !society.IsHive(static_cast<int>(i));
        }
        if (i < lives.size())
        {
            const auto& l = lives[i];
            const auto& plan = l.plan;
            auto& life = row.life.emplace();
            life.plan = {plan.id,
                         WorldSociety::GoalName(plan.goal),
                         WorldSociety::PlanStageName(plan.stage),
                         plan.blocked,
                         plan.outcome,
                         plan.waitingSeconds,
                         plan.steps,
                         plan.started,
                         plan.retryAt,
                         OptionalId(places, plan.avoidedPlace)};
            life.task = static_cast<int>(l.task);
            life.fatigue = l.fatigue;
            life.satiation = l.satiation;
            life.social = l.social;
            life.cargo = l.cargo;
            life.medicine = l.medicine;
            life.partner = OptionalId(npcs, l.partner);
            life.place = OptionalId(places, l.place);
            life.delivery = OptionalId(places, l.delivery);
            life.agreement = l.agreement;
            life.progress = l.progress;
            life.stalled = l.stalled;
            life.reason = l.reason;
            life.decisionTrace = l.decisionTrace;
            life.lastMemory = l.lastMemory;
            life.choices.reserve(l.choices.size());
            for (const auto& choice : l.choices)
            {
                life.choices.push_back({choice.task, places[choice.place].id, choice.score,
                                        choice.reason, OptionalId(places, choice.destination)});
            }
        }
        if (hasEconomy)
        {
            row.economy = WorldMonitor::NpcEconomy{workers[i].coins, workers[i].order};
        }
    }

    std::unordered_map<std::string_view, std::size_t> regionIndices;
    regionIndices.reserve(regions.size());
    for (std::size_t i = 0; i < regions.size(); ++i)
    {
        regionIndices.emplace(regions[i].id, i);
    }

    snapshot.monsters.reserve(enemies.size());
    for (const auto& e : enemies)
    {
        if (e.meteorDormant)
        {
            continue;
        }
        snapshot.monsters.push_back({e.type.id, e.x, e.y, e.health, e.maximumHealth, !e.dead,
                                     e.targetKind, e.targetIndex, e.wilderness,
                                     e.respawnRemaining});
        if (!e.dead)
        {
            ++snapshot.monsterAlive;
            snapshot.monsterActive += e.IsActive();
            if (!regionIndices.empty())
            {
                const auto& district = map.DistrictAt(static_cast<int>(e.x), static_cast<int>(e.y));
                const auto region = regionIndices.find(district.id);
                if (region != regionIndices.end())
                {
                    ++snapshot.regions[region->second].localMonsters;
                }
            }
        }
    }

    for (std::size_t i = 0; i < regions.size(); ++i)
    {
        const auto& region = regions[i];
        auto& row = snapshot.regions[i];
        const auto* state = simulation.FindRegion(region.id);
        const auto definition = std::find_if(content.regions.begin(), content.regions.end(),
                                             [&](const RegionDefinition& entry)
                                             {
                                                 return entry.id == region.id;
                                             });
        row.id = region.id;
        row.name = region.name;
        row.x = region.x;
        row.y = region.y;
        row.village = definition != content.regions.end() && definition->villageRadius > 0;
        row.residentTarget = row.village ? definition->residents : 0;
        row.owner = OptionalId(factions, region.owner);
        row.representative = OptionalId(npcs, region.representative);
        if (state)
        {
            row.food = state->food;
            row.infection = state->infection;
        }
        row.security = region.security;
        row.fear = region.fear;
        row.unrest = region.unrest;
        row.blood = region.blood;
        row.hive = region.hive;
        row.hospital = region.hospital;
        row.storehouse = region.storehouse;
        row.wall = region.wall;

        if (!row.village)
        {
            continue;
        }

        int threats = 0;
        const float radius = definition->villageRadius + 8;
        for (const auto& n : npcs)
        {
            if (n.Alive() && NearVillage(n.x, n.y, region.x, region.y, radius) &&
                society.FactionsHostile(n.faction, region.owner))
            {
                ++threats;
            }
        }
        for (const auto& e : enemies)
        {
            if (!e.dead && NearVillage(e.x, e.y, region.x, region.y, radius) &&
                society.WildlifeAffinity(region.owner, e.type.id) < 0)
            {
                ++threats;
            }
        }

        const auto& resident = residents[i];
        const int alive = row.residentAlive;
        const float health = alive ? resident.healthSum / alive : 0;
        const float fear = std::max(region.fear, static_cast<float>(threats) / (threats + 4.f));
        const float food = state ? static_cast<float>(state->food) : 0;
        const float infection = state ? static_cast<float>(state->infection) : 0;
        const float survival =
            row.residentTotal ? static_cast<float>(alive) / row.residentTotal : 0;
        const bool hive = region.owner >= 0 && factions[region.owner].id == "hive";
        const float score = std::clamp(hive ? .4f * region.hive + .3f * survival + .3f * (1 - fear)
                                           : .3f * food + .25f * health + .2f * region.security +
                                                 .25f * (1 - fear) - .15f * infection,
                                       0.f, 1.f);
        const bool foodShortage = !hive && (food < .3f || resident.hungry > alive / 3);
        const char* mood = !alive         ? "거점 붕괴"
                           : threats >= 3 ? (hive ? "군체 소각 위협" : "전투 공포")
                           : foodShortage ? "굶주림"
                           : score < .4f  ? "불안과 침체"
                           : hive         ? "군체 확장"
                           : score < .65f ? "긴장 속 생존"
                                          : "안정된 생활";
        row.mood = WorldMonitor::Mood{mood, score, fear, health, food, survival, resident.wounded,
                                      resident.hungry, threats};
    }

    for (std::size_t i = 0; i < factions.size(); ++i)
    {
        const auto& faction = factions[i];
        auto& row = snapshot.factions[i];
        row.id = faction.id;
        row.name = faction.name;
        row.active = faction.active;
        row.supplies = faction.supplies;
        row.support = faction.support;
        row.ideology = faction.ideology;
        row.attitudes.reserve(factions.size());
        for (std::size_t other = 0; other < factions.size(); ++other)
        {
            row.attitudes.push_back(
                society.FactionAttitude(static_cast<int>(i), static_cast<int>(other)));
        }
    }

    const auto& agreements = society.Agreements();
    snapshot.agreements.reserve(agreements.size());
    for (const auto& a : agreements)
    {
        snapshot.agreements.push_back({a.id, npcs[a.requester].id, npcs[a.supplier].id, a.kind,
                                       a.stage, a.cargo, a.payment, a.deadline});
    }
    const auto& campaigns = society.Campaigns();
    snapshot.campaigns.reserve(campaigns.size());
    for (const auto& c : campaigns)
    {
        if (c.active)
        {
            snapshot.campaigns.push_back(
                {factions[c.attacker].id, factions[c.defender].id, regions[c.region].id, c.stage});
        }
    }

    const auto& markets = society.EconomyRegions();
    snapshot.markets.reserve(markets.size());
    for (std::size_t i = 0; i < markets.size(); ++i)
    {
        const auto& market = markets[i];
        auto& row = snapshot.markets.emplace_back();
        row.id = regions[i].id;
        row.coins = market.coins;
        for (int good = 0; good < static_cast<int>(row.goods.size()); ++good)
        {
            row.goods[good] = {WorldSociety::EconomyGoodName(good),
                               society.EconomyStock(static_cast<int>(i), good, simulation),
                               market.target[good],
                               market.price[good],
                               market.produced[good],
                               market.imported[good],
                               market.exported[good]};
        }
    }

    const auto& orders = society.EconomyOrders();
    snapshot.orders.reserve(orders.size());
    for (const auto& order : orders)
    {
        const bool activeCarrier = order.stage >= 1 && order.stage <= 3 && order.carrier >= 0 &&
                                   workers[order.carrier].order == order.id;
        const auto* life = activeCarrier ? &lives[order.carrier] : nullptr;
        snapshot.orders.push_back({order.id,
                                   regions[order.source].id,
                                   regions[order.destination].id,
                                   WorldSociety::EconomyGoodName(order.good),
                                   order.units,
                                   order.stage,
                                   order.escrow,
                                   order.freight,
                                   order.relationEvent,
                                   order.replacesOrder,
                                   life ? life->cargo : 0,
                                   life ? life->plan.waitingSeconds : 0,
                                   life ? life->progress : 0,
                                   OptionalId(places, life ? life->place : -1),
                                   OptionalId(npcs, order.carrier),
                                   OptionalId(npcs, order.supplier),
                                   OptionalId(npcs, order.receiver),
                                   order.outcome});
    }

    const auto& relations = society.EconomyTradeRelations();
    snapshot.relations.reserve(relations.size());
    for (const auto& [route, relation] : relations)
    {
        const auto& review = relation.review;
        const char* stage = review.envoy < 0 ? "idle" : review.observedAt > 0 ? "returning"
                                                                            : "outbound";
        snapshot.relations.push_back({regions[route.first].id,
                                      regions[route.second].id,
                                      relation.trust,
                                      relation.restricted,
                                      society.EconomyTradeAllowed(route.first, route.second),
                                      relation.changedAt,
                                      relation.changeId,
                                      relation.reason,
                                      stage,
                                      OptionalId(npcs, review.envoy),
                                      review.eventId});
    }

    const auto& history = society.History();
    snapshot.events.reserve(history.size());
    for (const auto& event : history)
    {
        snapshot.events.push_back({event.id, event.cause, event.minute, event.text});
    }

    WorldMonitor::Publish(std::move(snapshot));
}
