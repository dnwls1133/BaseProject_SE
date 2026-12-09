#include "stdafx.h"
#include "WorldSociety.h"
#include "ContentData.h"
#include "RandomLevelMap.h"
#include <iomanip>
#include <ostream>
#include "WorldSimulation.h"
#include "Profiler.h"
#include <algorithm>
#include <cmath>
#include <set>

bool WorldSociety::CampaignGoal(int index, Point& goal) const
{
    const auto& n = npcs[index];
    if (!n.Alive() || n.role != "guard")
    {
        return false;
    }
    for (const auto& c : campaigns)
    {
        if (!c.active || (n.faction != c.attacker && n.faction != c.defender))
        {
            continue;
        }
        if (n.health < 35 || n.food < 1)
        {
            goal = n.faction == c.attacker ? c.attackRally : c.defendRally;
        }
        else if (c.stage == 0)
        {
            goal = n.faction == c.attacker ? c.attackRally : c.defendRally;
        }
        else if (c.stage < 3)
        {
            goal = {(c.attackRally.x + c.defendRally.x) * .5f,
                    (c.attackRally.y + c.defendRally.y) * .5f};
        }
        else
        {
            const int target = c.stage == 4 ? factions[c.attacker].home : c.region;
            goal = {regions[target].x, regions[target].y};
        }
        // Stable formation slots prevent all soldiers walking onto one point.
        goal.x += float(index % 3 - 1) * 1.1f;
        goal.y += float(index % 2) * 1.1f;
        return true;
    }
    return false;
}

bool WorldSociety::CampaignOrder(int index)
{
    auto& n = npcs[index];
    Point goal;
    if (!CampaignGoal(index, goal))
    {
        return false;
    }
    // Querying an order must not erase a live combat target.
    if (n.action == Action::Combat || n.action == Action::Raid || n.action == Action::Flee ||
        n.wildTarget >= 0)
    {
        return true;
    }
    for (const auto& c : campaigns)
    {
        if (!c.active || (n.faction != c.attacker && n.faction != c.defender))
        {
            continue;
        }
        if (n.action != Action::Patrol || n.destination != c.region)
        {
            Record("campaign_order", factions[n.faction].id, n.id, "local", regions[c.region].id,
                   "병력이 집결지와 전선으로 이동");
        }
        n.action = Action::Patrol;
        n.destination = c.region;
        n.target = -1;
        return true;
    }
    return false;
}

void WorldSociety::CampaignTick(WorldSimulation& world)
{
    PROFILE_SCOPE(WarDecision);
    auto strength = [&](int faction)
    {
        float result = 0;
        for (const auto& n : npcs)
        {
            if (n.Alive() && n.faction == faction && n.role == "guard")
            {
                result += n.health / 100.f;
            }
        }
        return result;
    };
    for (auto& c : campaigns)
    {
        if (!c.active)
        {
            continue;
        }
        auto& a = factions[c.attacker];
        auto& b = factions[c.defender];
        const bool captured = c.stage == 4 ? regions[a.home].owner == c.defender
                                           : regions[c.region].owner == c.attacker;
        const bool exhausted = a.supplies < warCost || b.supplies < warCost ||
                               strength(c.attacker) < 1 || strength(c.defender) < 1;
        const bool settled =
            diplomacy[c.attacker][c.defender] >= -20 || diplomacy[c.defender][c.attacker] >= -20;
        if (!a.active || !b.active || captured || exhausted || settled)
        {
            c.active = false;
            c.until = minute + truceMinutes;
            diplomacy[c.attacker][c.defender] = -20;
            diplomacy[c.defender][c.attacker] = -20;
            Record("armistice", a.id, b.id, "war", "truce",
                   captured    ? "거점 통제권 변경 후 휴전"
                   : exhausted ? "병력·보급 손실로 철수와 휴전"
                               : "협상 또는 세력 변화로 교전 종료");
            for (auto& n : npcs)
            {
                if (n.role == "guard" && (n.faction == c.attacker || n.faction == c.defender))
                {
                    n.action = Action::Travel;
                    n.destination = n.home;
                    n.target = -1;
                    n.windup = 0;
                    n.nextDecision = minute + rules.decisionPeriod * 3;
                }
            }
            continue;
        }
        const Point front{(c.attackRally.x + c.defendRally.x) * .5f,
                          (c.attackRally.y + c.defendRally.y) * .5f};
        int readyA = 0, readyB = 0, fieldA = 0, fieldB = 0;
        for (const auto& n : npcs)
        {
            if (!n.Alive() || n.role != "guard" || n.health < 35)
            {
                continue;
            }
            if (n.faction == c.attacker)
            {
                readyA += std::hypot(n.x - c.attackRally.x, n.y - c.attackRally.y) < 12;
                fieldA += std::hypot(n.x - front.x, n.y - front.y) < 14;
            }
            if (n.faction == c.defender)
            {
                readyB += std::hypot(n.x - c.defendRally.x, n.y - c.defendRally.y) < 12;
                fieldB += std::hypot(n.x - front.x, n.y - front.y) < 14;
            }
        }
        const int previousStage = c.stage;
        if (c.stage == 0 && ((readyA >= 2 && readyB >= 1) || minute >= c.stageSince + 24))
        {
            c.stage = 1;
        }
        else if (c.stage == 1 && fieldA > 0 && fieldB > 0)
        {
            c.stage = 2;
        }
        else if (c.stage == 2 && fieldA >= 2 && fieldB == 0)
        {
            c.stage = 3;
        }
        else if (c.stage == 2 && fieldB >= 2 && fieldA == 0)
        {
            c.stage = 4;
        }
        if (c.stage != previousStage)
        {
            c.stageSince = minute;
            Record("campaign_stage", a.id, b.id, std::to_string(previousStage),
                   std::to_string(c.stage),
                   c.stage == 1   ? "집결 후 전선으로 이동"
                   : c.stage == 2 ? "양측 병력 전선 접촉"
                   : c.stage == 4 ? "수비대가 전선을 확보하고 공격 측 거점으로 반격"
                                  : "수비선 이탈을 확인하고 거점으로 진격");
        }
        const float beforeA = a.supplies, beforeB = b.supplies;
        a.supplies = std::max(0.f, a.supplies - warCost);
        b.supplies = std::max(0.f, b.supplies - warCost * .5f);
        const auto cause = Record("war_supply", a.id, b.id,
                                  std::to_string(beforeA) + "/" + std::to_string(beforeB),
                                  std::to_string(a.supplies) + "/" + std::to_string(b.supplies),
                                  "원정대와 수비대의 식량 보급 소비");
        world.ChangeRegion(regions[c.region].id, -.003, 0, a.id, "분쟁으로 지역 식량 소비", cause);
    }

    // Frontier ownership is authored knowledge. Encounter reports add further contacts.
    std::set<std::pair<int, int>> contact;
    for (const auto& frontier : frontiers)
    {
        const int a = frontier.first, b = frontier.second;
        if (FactionsHostile(a, b))
        {
            contact.emplace(std::min(a, b), std::max(a, b));
        }
    }
    for (const auto& n : npcs)
    {
        if (!n.Alive())
        {
            continue;
        }
        for (int other : Nearby(n))
        {
            const int a = n.faction, b = npcs[other].faction;
            if (a != b)
            {
                contact.emplace(std::min(a, b), std::max(a, b));
            }
        }
    }
    for (const auto& pair : contact)
    {
        int a = pair.first, b = pair.second;
        if (!factions[a].active || !factions[b].active ||
            std::min(diplomacy[a][b], diplomacy[b][a]) > warThreshold)
        {
            continue;
        }
        auto found = std::find_if(campaigns.begin(), campaigns.end(),
                                  [&](const Campaign& c)
                                  {
                                      return std::min(c.attacker, c.defender) == a &&
                                             std::max(c.attacker, c.defender) == b;
                                  });
        if (found != campaigns.end() && (found->active || minute < found->until))
        {
            continue;
        }
        // Avoid giving one small faction conflicting simultaneous expedition orders.
        if (std::any_of(campaigns.begin(), campaigns.end(),
                        [&](const Campaign& c)
                        {
                            return c.active && (c.attacker == a || c.defender == a ||
                                                c.attacker == b || c.defender == b);
                        }))
        {
            continue;
        }
        const int la = factions[a].leader, lb = factions[b].leader;
        if (la < 0 || lb < 0)
        {
            continue;
        }
        if (npcs[lb].traits[4] > npcs[la].traits[4])
        {
            std::swap(a, b);
        }
        const auto& leader = npcs[factions[a].leader];
        const auto* food = world.FindRegion(regions[factions[a].home].id);
        if (leader.traits[4] < .6f && (!food || food->food > .35))
        {
            continue;
        }
        const bool defendingWounded = std::any_of(npcs.begin(), npcs.end(),
                                                  [&](const Npc& n)
                                                  {
                                                      return n.Alive() && n.faction == a &&
                                                             n.health < 45 &&
                                                             n.region == factions[a].home;
                                                  });
        if (StoryRestraint(factions[a].leader) >= .5f && !defendingWounded)
        {
            Profile::Event("story_war_reconsidered", "leader_id=" + leader.id +
                                                         " world_minute=" + std::to_string(minute) +
                                                         " reason=credible_counterevidence");
            continue;
        }
        if (strength(a) < 2 || strength(b) < 1 || factions[a].supplies < warReserve)
        {
            continue;
        }
        int destination = -1;
        float nearest = 1e9f;
        for (std::size_t r = 0; r < regions.size(); ++r)
        {
            const float distance = std::hypot(regions[r].x - regions[factions[a].home].x,
                                              regions[r].y - regions[factions[a].home].y);
            if (regions[r].owner == b && distance < nearest)
            {
                nearest = distance;
                destination = static_cast<int>(r);
            }
        }
        if (destination < 0)
        {
            continue;
        }
        if (!CouncilWarAllowed(a, b))
        {
            continue;
        }
        Campaign c{a, b, destination, true, minute};
        c.stageSince = minute;
        c.attackRally = {regions[factions[a].home].x, regions[factions[a].home].y};
        c.defendRally = {regions[destination].x, regions[destination].y};
        for (const auto& front : frontiers)
        {
            if (regions[front.region].owner == b && ((front.first == a && front.second == b) ||
                                                     (front.first == b && front.second == a)))
            {
                c.region = destination = front.region;
                c.attackRally = front.first == a ? front.firstRally : front.secondRally;
                c.defendRally = front.first == b ? front.firstRally : front.secondRally;
                break;
            }
        }
        if (found == campaigns.end())
        {
            campaigns.push_back(c);
        }
        else
        {
            *found = c;
        }
        declarations.erase({std::min(a, b), std::max(a, b)});
        diplomacy[a][b] = std::min(diplomacy[a][b], warThreshold);
        diplomacy[b][a] = std::min(diplomacy[b][a], warThreshold);
        Record("war_declared", factions[a].id, factions[b].id, "dispute", regions[destination].id,
               "현지 접촉과 적대 관계·이념·자원 판단으로 원정 결정");
    }
    for (std::size_t i = 0; i < npcs.size(); ++i)
    {
        if (npcs[i].Alive() && npcs[i].action != Action::Combat && npcs[i].action != Action::Flee &&
            npcs[i].wildTarget < 0)
        {
            CampaignOrder(static_cast<int>(i));
        }
    }
    Profile::Set(Profile::Metric::ActiveWars,
                 static_cast<double>(std::count_if(campaigns.begin(), campaigns.end(),
                                                   [](const Campaign& c)
                                                   {
                                                       return c.active;
                                                   })));
}


const char* WorldSociety::CivicRankName(int rank)
{
    static const char* names[] = {"정착민", "전문인", "마을 대표", "세력 대표"};
    return names[std::clamp(rank, 0, 3)];
}

int WorldSociety::VillageRepresentative(int region) const
{
    return region >= 0 && region < static_cast<int>(regions.size())
               ? regions[region].representative : -1;
}

bool WorldSociety::HasCouncilOrder(int index) const
{
    return civicEnabled && council.stage > 0 &&
           std::find(council.attending.begin(), council.attending.end(), index) !=
               council.attending.end();
}

void WorldSociety::LoadCivic(const std::string& root)
{
    council.region = RegionIndex("pilgrimage");
    if (council.region < 0 || !regions[council.region].settlement)
    {
        return;
    }
    const auto path = ContentData::Path(root, "Simulation/civic.rules");
    std::set<std::string> seen;
    const std::string policy = ContentData::Read(path);
    for (unsigned char byte : policy)
    {
        signature = (signature ^ byte) * 16777619u;
    }
    ContentData::Rows(path, policy, [&](const std::string& command, ContentData::Row& row)
    {
        ContentData::Require(seen.insert(command).second, "duplicate civic rule");
        if (command == "council")
        {
            council.region = RegionIndex(row.Word());
            ContentData::Require(council.region >= 0 && regions[council.region].settlement,
                                 "council requires a settlement");
            councilPeriod = row.Integer(120, 10080);
            councilGathering = row.Integer(120, 10080);
            councilDiscussion = row.Integer(2, 120);
            councilQuorum = row.Number(.25f, 1);
            councilRadius = row.Number(3, 12);
            council.nextMeeting = minute + row.Integer(1, 1440);
        }
        else
        {
            ContentData::Require(false, "unknown civic rule");
        }
    });
    ContentData::Require(seen.count("council"), "missing civic council rule");
    civicEnabled = true;
    ElectRepresentatives();
}

void WorldSociety::ElectRepresentatives()
{
    for (auto& npc : npcs)
    {
        npc.socialRank = npc.role == "guard" || npc.role == "merchant" ||
                                 npc.role == "healer" || npc.role == "scholar" ? 1 : 0;
        if (npc.role == "refugee")
        {
            std::uint32_t identity = 2166136261u;
            for (unsigned char byte : npc.id)
            {
                identity = (identity ^ byte) * 16777619u;
            }
            const int kind = static_cast<int>(identity % 3);
            npc.occupation = kind == 0 ? "농부" : kind == 1 ? "생산 장인" : "운송 노동자";
        }
        else
        {
            npc.occupation = npc.faction == knightFaction && npc.role == "guard"
                                 ? "감염체 토벌 기사" : RoleName(npc.role);
        }
    }
    for (std::size_t region = 0; region < regions.size(); ++region)
    {
        auto& village = regions[region];
        if (!village.settlement)
        {
            continue;
        }
        int representative = village.representative;
        if (representative < 0 || !npcs[representative].Alive() ||
            npcs[representative].home != static_cast<int>(region) ||
            npcs[representative].faction != village.owner)
        {
            float best = -1e9f;
            representative = -1;
            for (std::size_t index = 0; index < npcs.size(); ++index)
            {
                const auto& npc = npcs[index];
                if (!npc.Alive() || npc.home != static_cast<int>(region) ||
                    npc.faction != village.owner)
                {
                    continue;
                }
                const float score = (npc.role == "leader" ? 10.f : 0.f) +
                                    (npc.role == "scholar" ? 3.f : 0.f) +
                                    (npc.role == "merchant" ? 2.f : 0.f) +
                                    npc.traits[2] * 2 + npc.traits[6] + npc.health * .005f;
                if (score > best)
                {
                    best = score;
                    representative = static_cast<int>(index);
                }
            }
            if (representative != village.representative)
            {
                Record("village_succession", village.id,
                       representative >= 0 ? npcs[representative].id : "-",
                       village.representative >= 0 ? npcs[village.representative].id : "-",
                       representative >= 0 ? npcs[representative].id : "-",
                       "생존 주민의 직책·신뢰 성향에 따라 마을 대표 승계");
            }
            village.representative = representative;
        }
        if (representative >= 0)
        {
            npcs[representative].socialRank = 2;
            npcs[representative].occupation = "마을 행정·회의 대표";
        }
    }
    for (const auto& faction : factions)
    {
        if (faction.active && faction.leader >= 0 && npcs[faction.leader].Alive())
        {
            npcs[faction.leader].socialRank = 3;
            npcs[faction.leader].occupation = "세력 지휘·외교";
        }
    }
}

void WorldSociety::CivicTick(const RandomLevelMap& map)
{
    if (!civicEnabled)
    {
        return;
    }
    PROFILE_SCOPE(WarDecision);
    if (councilPlace.x < 0)
    {
        const auto& region = regions[council.region];
        float best = 1e9f;
        for (int y = -12; y <= 12; ++y)
        {
            for (int x = -12; x <= 12; ++x)
            {
                const Point candidate{std::floor(region.x) + x + .5f,
                                      std::floor(region.y) + y + .5f};
                const float distance = std::hypot(candidate.x - region.x,
                                                  candidate.y - region.y);
                if (distance < best && map.CanStand(candidate.x, candidate.y))
                {
                    best = distance;
                    councilPlace = candidate;
                }
            }
        }
        if (best == 1e9f)
        {
            return;
        }
    }
    ElectRepresentatives();
    for (auto declaration = declarations.begin(); declaration != declarations.end();)
    {
        if (declaration->second < minute)
        {
            declaration = declarations.erase(declaration);
        }
        else
        {
            ++declaration;
        }
    }
    if (council.stage == 0 && minute >= council.nextMeeting)
    {
        council.attending.clear();
        for (const auto& region : regions)
        {
            if (region.settlement && region.representative >= 0)
            {
                council.attending.push_back(region.representative);
            }
        }
        for (const auto& faction : factions)
        {
            if (faction.active && faction.leader >= 0 && npcs[faction.leader].Alive() &&
                std::find(council.attending.begin(), council.attending.end(), faction.leader) ==
                    council.attending.end())
            {
                council.attending.push_back(faction.leader);
            }
        }
        council.stage = 1;
        council.deadline = minute + councilGathering;
        Record("council_summoned", regions[council.region].id, "representatives", "idle",
               std::to_string(council.attending.size()), "중앙 회의 소집·대표가 직접 이동");
    }
    const auto& center = regions[council.region];
    std::vector<int> arrived;
    for (int index : council.attending)
    {
        const auto& npc = npcs[index];
        if (npc.Alive() &&
            std::hypot(npc.x - councilPlace.x, npc.y - councilPlace.y) <= councilRadius &&
            map.Visible(npc.x, npc.y, councilPlace.x, councilPlace.y))
        {
            arrived.push_back(index);
        }
    }
    const int quorum = std::max(2, static_cast<int>(std::ceil(
                                      council.attending.size() * councilQuorum)));
    if (council.stage == 1 && static_cast<int>(arrived.size()) >= quorum)
    {
        council.stage = 2;
        council.discussionUntil = minute + councilDiscussion;
        Record("council_opened", center.id, "assembly", "gathering",
               std::to_string(arrived.size()), "실제 도착 대표로 회의 정족수 충족");
    }
    if (council.stage == 2 && minute >= council.discussionUntil)
    {
        if (static_cast<int>(arrived.size()) < quorum)
        {
            council.stage = 1;
        }
        else
        {
            for (std::size_t a = 0; a < arrived.size(); ++a)
            {
                for (std::size_t b = a + 1; b < arrived.size(); ++b)
                {
                    const int first = npcs[arrived[a]].faction;
                    const int second = npcs[arrived[b]].faction;
                    if (first == second || !FactionsHostile(first, second))
                    {
                        continue;
                    }
                    declarations[{std::min(first, second), std::max(first, second)}] =
                        minute + councilPeriod;
                    Record("council_declaration", npcs[arrived[a]].id, npcs[arrived[b]].id,
                           "dispute", "declared", "중앙 대면 회의에서 적대 세력에 선전포고");
                }
            }
            council.stage = 3;
            council.deadline = minute + councilGathering;
            Record("council_closed", center.id, "assembly", "discussion", "return",
                   "회의 종료·선전포고는 전쟁 판단과 병력 집결로 전달");
        }
    }
    if (council.stage > 0 && minute >= council.deadline)
    {
        if (council.stage == 1)
        {
            Record("council_cancelled", center.id, "assembly", "gathering", "no_quorum",
                   "대표 사망·이동 지연·부상으로 정족수 부족");
        }
        council.stage = 0;
        council.attending.clear();
        council.nextMeeting = minute + councilPeriod;
    }
}

bool WorldSociety::TickCouncilActor(int index, float dt, const RandomLevelMap& map)
{
    if (!HasCouncilOrder(index) || councilPlace.x < 0)
    {
        return false;
    }
    auto& npc = npcs[index];
    if (npc.health < 35 || npc.food < .5f || npc.playerThreat || npc.wildTarget >= 0 ||
        npc.windup > 0)
    {
        return false;
    }
    const auto& destination = regions[council.stage == 3 ? npc.home : council.region];
    Point goal = council.stage == 3 ? Point{destination.x, destination.y} : councilPlace;
    const auto slot = std::find(council.attending.begin(), council.attending.end(), index) -
                      council.attending.begin();
    const float angle = static_cast<float>(slot) * 6.2831853f /
                        std::max(1.f, static_cast<float>(council.attending.size()));
    goal.x += std::cos(angle) * (councilRadius * .55f);
    goal.y += std::sin(angle) * (councilRadius * .55f);
    if (!map.CanStand(goal.x, goal.y))
    {
        goal = council.stage == 3 ? Point{destination.x, destination.y} : councilPlace;
    }
    if (council.stage == 3 && std::hypot(npc.x - goal.x, npc.y - goal.y) < 3)
    {
        return false;
    }
    npc.action = Action::Patrol;
    npc.destination = council.stage == 3 ? npc.home : council.region;
    if (std::hypot(npc.x - goal.x, npc.y - goal.y) > .8f)
    {
        MoveTo(npc, goal, dt, map);
    }
    npc.speech = council.stage == 2 ? "중앙 회의 · 마을의 의사를 전달 중" :
                 council.stage == 3 ? "중앙 회의 결과를 마을로 운반 중" :
                                      "중앙 회의장으로 이동 중";
    npc.speechTime = 2;
    return true;
}

bool WorldSociety::CouncilWarAllowed(int first, int second) const
{
    if (!civicEnabled)
    {
        return true;
    }
    const auto found = declarations.find({std::min(first, second), std::max(first, second)});
    return found != declarations.end() && found->second >= minute;
}

void WorldSociety::WriteCivic(std::ostream& out) const
{
    if (!civicEnabled)
    {
        return;
    }
    out << "civic_council " << council.stage << ' ' << council.nextMeeting << ' '
        << council.deadline << ' ' << council.discussionUntil << '\n';
    for (int index : council.attending)
    {
        out << "civic_delegate " << std::quoted(npcs[index].id) << '\n';
    }
    for (const auto& declaration : declarations)
    {
        out << "civic_declaration " << std::quoted(factions[declaration.first.first].id) << ' '
            << std::quoted(factions[declaration.first.second].id) << ' '
            << declaration.second << '\n';
    }
    for (const auto& region : regions)
    {
        if (region.representative >= 0)
        {
            out << "civic_representative " << std::quoted(region.id) << ' '
                << std::quoted(npcs[region.representative].id) << '\n';
        }
    }
}

bool WorldSociety::ReadCivic(const std::string& command, ContentData::Row& row)
{
    if (command.compare(0, 6, "civic_") != 0)
    {
        return false;
    }
    using ContentData::Require;
    Require(civicEnabled, "unexpected civic state");
    if (command == "civic_council")
    {
        Require(restoreSeen.insert(command).second, "duplicate civic council");
        council.stage = row.Integer(0, 3);
        council.nextMeeting = row.Unsigned();
        council.deadline = row.Unsigned();
        council.discussionUntil = row.Unsigned();
    }
    else if (command == "civic_delegate")
    {
        const int index = NpcIndex(row.Word());
        Require(index >= 0 && restoreSeen.insert(command + std::to_string(index)).second,
                "invalid/duplicate council delegate");
        council.attending.push_back(index);
    }
    else if (command == "civic_declaration")
    {
        const int first = FactionIndex(row.Word()), second = FactionIndex(row.Word());
        Require(first >= 0 && second >= 0 && first != second, "invalid war declaration");
        const auto pair = std::make_pair(std::min(first, second), std::max(first, second));
        Require(declarations.emplace(pair, row.Unsigned()).second, "duplicate war declaration");
    }
    else if (command == "civic_representative")
    {
        const int region = RegionIndex(row.Word()), npc = NpcIndex(row.Word());
        Require(region >= 0 && npc >= 0 && regions[region].settlement && npcs[npc].home == region,
                "invalid village representative");
        Require(restoreSeen.insert(command + std::to_string(region)).second,
                "duplicate village representative");
        regions[region].representative = npc;
    }
    else
    {
        Require(false, "unknown civic state");
    }
    return true;
}

void WorldSociety::FinishCivicRestore()
{
    if (!civicEnabled)
    {
        return;
    }
    if (!restoreSeen.count("civic_council"))
    {
        council.stage = 0;
        council.attending.clear();
        council.nextMeeting = minute + 24;
    }
    ContentData::Require(council.stage > 0 || council.attending.empty(),
                         "idle council has delegates");
    ElectRepresentatives();
}


bool WorldSociety::CivicHostility(int first, int second) const
{
    const auto& attacker = npcs[first];
    const auto& victim = npcs[second];
    if (!FactionsHostile(attacker.faction, victim.faction))
    {
        return false;
    }
    if (!civicEnabled)
    {
        return true;
    }
    // Delegates keep safe conduct while gathering and debating. Wildlife and
    // player attacks still use their normal damage paths.
    if ((council.stage == 1 || council.stage == 2) &&
        (HasCouncilOrder(first) || HasCouncilOrder(second)))
    {
        return false;
    }
    if (attacker.faction == hiveFaction || victim.faction == hiveFaction)
    {
        return true;
    }
    return std::any_of(campaigns.begin(), campaigns.end(), [&](const Campaign& campaign)
    {
        return campaign.active &&
               ((campaign.attacker == attacker.faction && campaign.defender == victim.faction) ||
                (campaign.defender == attacker.faction && campaign.attacker == victim.faction));
    });
}
