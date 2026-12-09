#include "stdafx.h"
#include "WorldSociety.h"
#include "WorldSimulation.h"
#include "RandomLevelMap.h"
#include "Profiler.h"
#include <algorithm>
#include <cmath>

namespace
{
void ResetReviewPath(WorldSociety::Npc& npc)
{
    npc.path.clear();
    npc.waypoint = 0;
    npc.pathCell = -1;
    npc.pathRetry = 0;
}
} // namespace

const WorldSociety::Memory* WorldSociety::LatestEconomyTradeReport(int source, int buyer,
                                                                  int& observer) const
{
    const Memory* latest = nullptr;
    observer = -1;
    for (std::size_t i = 0; i < npcs.size(); ++i)
    {
        const auto& npc = npcs[i];
        if (!npc.Alive() || npc.home != buyer || npc.region != buyer ||
            npc.faction != regions[buyer].owner ||
            (npc.role != "merchant" && npc.role != "leader"))
        {
            continue;
        }
        for (const auto& report : npc.memories)
        {
            if (report.region == source && report.source >= 0 && report.confidence >= .55f &&
                report.learned <= minute && minute - report.learned <= rules.messageLifetime &&
                (!latest || report.learned > latest->learned ||
                 (report.learned == latest->learned && report.confidence > latest->confidence)))
            {
                latest = &report;
                observer = int(i);
            }
        }
    }
    return latest;
}

void WorldSociety::EvaluateEconomyTradeRelations(WorldSimulation& world)
{
    for (auto& [route, relation] : economyTradeRelations)
    {
        const auto [source, destination] = route;
        const auto& buyer = regions[destination];
        const int sellerOwner = regions[source].owner;
        auto& review = relation.review;
        const bool hostile = buyer.owner < 0 || sellerOwner < 0 ||
                             FactionsHostile(sellerOwner, buyer.owner);
        if (review.envoy >= 0)
        {
            const auto& envoy = npcs[review.envoy];
            if (hostile || !envoy.Alive() || envoy.faction != buyer.owner ||
                minute >= review.deadline)
            {
                Record("economy_trade_review_cancelled", envoy.id, buyer.id, "travelling",
                       "cancelled", "대표 부재·소속 변경·적대 또는 재검 기한 경과", review.eventId);
                FinishEconomyTradeReview(relation);
            }
            continue;
        }
        if (hostile)
        {
            continue;
        }
        if (relation.restricted)
        {
            if (minute - relation.changedAt < relation.holdMinutes || minute < review.retryAt ||
                std::any_of(economyTradeRelations.begin(), economyTradeRelations.end(),
                            [&](const auto& entry)
                            {
                                return entry.first.second == destination &&
                                       entry.second.review.envoy >= 0;
                            }))
            {
                continue;
            }
            int requested = 0;
            for (int good = 0; good < 3; ++good)
            {
                if (economyRegions[destination].target[good] -
                        EconomyStock(destination, good, world) >= 1)
                {
                    requested |= 1 << good;
                }
            }
            const int envoy = requested ? EconomyRepresentative(destination, -1, 0, true) : -1;
            if (envoy < 0 || npcs[envoy].food < 2)
            {
                continue;
            }
            review.envoy = envoy;
            review.requestedGoods = requested;
            review.deadline = minute + economyRules.lifetime;
            review.eventId =
                Record("economy_trade_review_departed", npcs[envoy].id, regions[source].id,
                       "restricted", "travelling", "부족 물자의 교역 재검을 위해 대표 파견",
                       relation.changeId);
            ResetReviewPath(npcs[envoy]);
            continue;
        }

        int observer = -1;
        const auto* latest = LatestEconomyTradeReport(source, destination, observer);
        const bool unsafe = latest && latest->learned >= relation.changedAt &&
                            latest->infection >= relation.restrictInfection;
        if (unsafe || relation.trust <= relation.restrictTrust)
        {
            relation.restricted = true;
            relation.changedAt = minute;
            relation.reason =
                unsafe ? npcs[observer].name + "이 확보한 현지 오염 소식으로 반입 제한"
                       : "현지 인계 불발로 마을 간 거래 신뢰 하락";
            relation.changeId =
                Record("economy_trade_restricted", buyer.id, regions[source].id, "open",
                       "restricted", relation.reason);
        }
    }
}

bool WorldSociety::IsEconomyTradeEnvoy(int index) const
{
    return index >= 0 &&
           std::any_of(economyTradeRelations.begin(), economyTradeRelations.end(),
                       [&](const auto& entry)
                       {
                           return entry.second.review.envoy == index;
                       });
}

void WorldSociety::FinishEconomyTradeReview(EconomyTradeRelation& relation)
{
    const int envoy = relation.review.envoy;
    auto& npc = npcs[envoy];
    ResetReviewPath(npc);
    pathRequests.erase(std::remove_if(pathRequests.begin(), pathRequests.end(),
                                      [&](const auto& pending)
                                      {
                                          return pending.first == envoy;
                                      }),
                       pathRequests.end());
    if (npc.action == Action::Travel)
    {
        npc.action = Action::Rest;
    }
    relation.review = {};
    if (relation.restricted)
    {
        relation.review.retryAt = minute + std::max<std::uint64_t>(120, relation.holdMinutes);
    }
}

bool WorldSociety::TickEconomyTradeReview(int index, float dt, WorldSimulation& world,
                                          const RandomLevelMap& map)
{
    const auto found = std::find_if(economyTradeRelations.begin(), economyTradeRelations.end(),
                                    [&](const auto& entry)
                                    {
                                        return entry.second.review.envoy == index;
                                    });
    if (found == economyTradeRelations.end())
    {
        return false;
    }
    PROFILE_SCOPE(EconomyTransfer);
    auto& [route, relation] = *found;
    const auto [source, destination] = route;
    auto& review = relation.review;
    auto& envoy = npcs[index];
    const bool returning = review.observedAt > 0;
    const int meetingRegion = returning ? destination : source;
    const int sellerOwner = regions[source].owner;
    const int buyerOwner = regions[destination].owner;
    if (sellerOwner < 0 || buyerOwner < 0 || envoy.faction != buyerOwner ||
        FactionsHostile(sellerOwner, buyerOwner) || minute >= review.deadline)
    {
        // The market tick releases the assignment and records the reason.
        return true;
    }
    const bool atRegion = envoy.region == meetingRegion;
    if (atRegion && minute >= review.nextContactAt &&
        (review.contact < 0 || !CanRepresentEconomy(review.contact, meetingRegion, index, 0, true)))
    {
        review.contact = EconomyRepresentative(meetingRegion, index, 0, true);
        review.nextContactAt = minute + rules.decisionPeriod;
    }
    const int partner =
        atRegion && review.contact >= 0 &&
                CanRepresentEconomy(review.contact, meetingRegion, index, 0, true)
            ? review.contact
            : -1;
    envoy.destination = meetingRegion;
    envoy.action = Action::Travel;
    if (partner < 0)
    {
        const Point market = places[economyRegions[meetingRegion].market].position;
        SetPlanStage(index, PlanStage::Moving, "재검 회담 장소인 시장으로 이동");
        MoveTo(envoy, market, dt, map);
        return true;
    }
    auto& local = npcs[partner];
    if (std::hypot(envoy.x - local.x, envoy.y - local.y) > 1.8f ||
        !map.Visible(envoy.x, envoy.y, local.x, local.y))
    {
        SetPlanStage(index, PlanStage::Moving,
                     returning ? "구매 마을 대표에게 재검 결과를 전달하러 이동"
                               : "공급 마을 대표에게 교역 재검을 제안하러 이동");
        MoveTo(envoy, {local.x, local.y}, dt, map);
        return true;
    }

    envoy.yaw = std::atan2(envoy.x - local.x, envoy.y - local.y);
    local.yaw = std::atan2(local.x - envoy.x, local.y - envoy.y);
    envoy.speech = returning ? "현장에서 확인한 결과를 가져왔소."
                            : "물자 반입을 다시 논의하고 싶소.";
    envoy.speechTime = 4;
    if (!returning)
    {
        const auto* observed = world.FindRegion(regions[source].id);
        if (!observed)
        {
            return true;
        }
        review.observedAt = minute;
        review.observedFood = static_cast<float>(observed->food);
        review.observedInfection = static_cast<float>(observed->infection);
        if (review.observedInfection <= relation.reopenInfection &&
            PersonalRegard(partner, index) >= -25)
        {
            for (int good = 0; good < 3; ++good)
            {
                if ((review.requestedGoods & (1 << good)) &&
                    EconomyExportableStock(source, good, world) >= 1)
                {
                    review.offeredGood = good;
                    break;
                }
            }
        }
        review.eventId =
            Record("economy_trade_review_inspected", envoy.id, local.id, "in_person",
                   review.offeredGood >= 0 ? "offer" : "declined",
                   "공급 마을에서 오염과 비축 확인 · 오염률=" +
                       std::to_string(review.observedInfection),
                   review.eventId);
        local.speech = review.offeredGood >= 0 ? "지금 내줄 수 있는 물자가 있소."
                                              : "아직은 물자를 내주기 어렵소.";
        local.speechTime = 4;
        envoy.destination = destination;
        review.contact = -1;
        review.nextContactAt = 0;
        ResetReviewPath(envoy);
        return true;
    }

    auto existing = std::find_if(local.memories.begin(), local.memories.end(),
                                 [&](const Memory& memory)
                                 {
                                     return memory.region == source;
                                 });
    const bool fresh = minute - review.observedAt <= rules.messageLifetime;
    int observer = -1;
    const auto* latest = LatestEconomyTradeReport(source, destination, observer);
    const bool newerRisk = latest && latest->learned > review.observedAt &&
                           latest->infection > relation.reopenInfection;
    if (fresh && (existing == local.memories.end() || existing->learned <= review.observedAt))
    {
        const Memory report{source, index, review.observedFood, review.observedInfection,
                            1.f, review.observedAt};
        if (existing == local.memories.end())
        {
            local.memories.push_back(report);
        }
        else
        {
            *existing = report;
        }
    }
    const int good = review.offeredGood;
    const bool needed = good >= 0 &&
                        economyRegions[destination].target[good] -
                                EconomyStock(destination, good, world) >= 1;
    if (fresh && !newerRisk && needed && PersonalRegard(partner, index) >= -25)
    {
        relation.restricted = false;
        relation.changedAt = minute;
        relation.trust = std::max(relation.trust, relation.restrictTrust + 5);
        relation.reason = local.name + "이 대면으로 재검 결과를 받고 반입을 승인";
        relation.changeId =
            Record("economy_trade_reopened", regions[destination].id, regions[source].id,
                   "restricted", "open", relation.reason, review.eventId);
        local.speech = "그 물자는 다시 받겠소.";
    }
    else
    {
        Record("economy_trade_review_reported", envoy.id, local.id, "returning", "restricted",
               "현장 보고를 받았으나 안전·거래 조건이 남아 반입 제한 유지", review.eventId);
        local.speech = "지금은 반입을 보류하겠소.";
    }
    local.speechTime = 4;
    FinishEconomyTradeReview(relation);
    return true;
}

const EconomyTradeRelation* WorldSociety::EconomyTradeRestriction(int source, int destination) const
{
    const auto found = economyTradeRelations.find({source, destination});
    return found != economyTradeRelations.end() && found->second.restricted ? &found->second
                                                                           : nullptr;
}

bool WorldSociety::EconomyTradeAllowed(int source, int destination) const
{
    const int seller = regions[source].owner, buyer = regions[destination].owner;
    return seller >= 0 && buyer >= 0 && !FactionsHostile(seller, buyer) &&
           !EconomyTradeRestriction(source, destination);
}

void WorldSociety::ChangeEconomyTradeTrust(int source, int destination, float amount)
{
    const auto found = economyTradeRelations.find({source, destination});
    if (found != economyTradeRelations.end())
    {
        auto& trust = found->second.trust;
        trust = std::clamp(trust + amount, -100.f, 100.f);
    }
}

bool WorldSociety::EconomyParticipantBusy(int index, std::uint64_t except) const
{
    if (IsEconomyTradeEnvoy(index))
    {
        return true;
    }
    for (const auto& order : economyOrders)
    {
        if (order.id == except || order.stage < 1 || order.stage > 2)
        {
            continue;
        }
        if (order.carrier == index || order.receiver == index ||
            (order.stage == 1 && order.supplier == index))
        {
            return true;
        }
    }
    return false;
}

int WorldSociety::EconomyRepresentative(int region, int except, std::uint64_t order,
                                       bool localDelegate) const
{
    int chosen = -1;
    float best = -1e9f;
    for (std::size_t i = 0; i < npcs.size(); ++i)
    {
        const auto& npc = npcs[i];
        if (!CanRepresentEconomy(int(i), region, except, order, localDelegate))
        {
            continue;
        }
        const float score = (npc.socialRank >= 2 ? 7.f
                             : npc.role == "merchant" ? 5.f
                             : npc.role == "leader" ? 4.f
                                                    : 0.f) -
                            std::hypot(npc.x - regions[region].x, npc.y - regions[region].y) * .05f;
        if (score > best)
        {
            best = score;
            chosen = int(i);
        }
    }
    return chosen;
}

bool WorldSociety::CanRepresentEconomy(int index, int region, int except, std::uint64_t order,
                                      bool localDelegate) const
{
    const auto& npc = npcs[index];
    const auto& life = lives[index];
    if (localDelegate &&
        (npc.home != region || (npc.role != "merchant" && npc.role != "leader" &&
                                npc.socialRank < 2) ||
         npc.windup > 0 || index == conversationNpc))
    {
        return false;
    }
    return !HasCouncilOrder(index) && index != except && npc.Alive() && npc.region == region &&
           npc.faction == regions[region].owner && !IsHive(index) && !IsCourier(index) &&
           npc.role != "guard" && npc.action != Action::Combat && npc.action != Action::Flee &&
           npc.action != Action::Escort && npc.wildTarget < 0 && !npc.playerThreat &&
           npc.health >= 35 && life.satiation >= 20 && life.fatigue <= 90 && !life.agreement &&
           life.cargo <= 0 && !economyWorkers[index].order && !EconomyParticipantBusy(index, order);
}

bool WorldSociety::EconomicContact(int index, const EconomyOrder& order,
                                   const RandomLevelMap& map) const
{
    const int partner = order.stage == 1 ? order.supplier : order.receiver;
    if (partner < 0 || !npcs[partner].Alive())
    {
        return false;
    }
    const auto& npc = npcs[index];
    const auto& other = npcs[partner];
    return other.action != Action::Combat && other.action != Action::Flee &&
           other.action != Action::Escort && other.wildTarget < 0 && !other.playerThreat &&
           other.windup <= 0 && !lives[partner].agreement &&
           std::hypot(npc.x - other.x, npc.y - other.y) <= 1.8f &&
           map.Visible(npc.x, npc.y, other.x, other.y);
}

bool WorldSociety::EconomicService(int index, float dt, const RandomLevelMap& map)
{
    if (!HasEconomy() || lives[index].agreement || economyWorkers[index].order ||
        lives[index].satiation < 15 || lives[index].fatigue > 95)
    {
        return false;
    }
    PROFILE_SCOPE(EconomyTransfer);
    for (const auto& order : economyOrders)
    {
        if (!((order.stage == 1 && order.supplier == index) ||
              (order.stage == 2 && order.receiver == index)) ||
            order.carrier < 0)
        {
            continue;
        }
        const auto& carrier = npcs[order.carrier];
        const auto& delivery = lives[order.carrier];
        if (!carrier.Alive() || delivery.place < 0)
        {
            continue;
        }
        const auto& site = places[delivery.place];
        if (std::hypot(carrier.x - site.position.x, carrier.y - site.position.y) >
            planningRules.serviceRange)
        {
            continue;
        }
        auto& npc = npcs[index];
        Point goal = delivery.slot >= 0 ? site.slots[delivery.slot] : site.position;
        if (std::hypot(npc.x - goal.x, npc.y - goal.y) > 1.25f ||
            !map.Visible(npc.x, npc.y, goal.x, goal.y))
        {
            SetPlanStage(index, PlanStage::Moving,
                         carrier.name + "와 약속한 물자 인계 장소로 이동");
            MoveTo(npc, goal, dt, map);
        }
        else
        {
            npc.yaw = std::atan2(npc.x - carrier.x, npc.y - carrier.y);
            SetPlanStage(index, PlanStage::Waiting, carrier.name + "와 화물 확인·인계");
        }
        return true;
    }
    return false;
}
