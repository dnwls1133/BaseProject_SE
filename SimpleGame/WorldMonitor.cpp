#include "stdafx.h"

#if defined(_WIN32)
#include <winsock2.h>
#include <Windows.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include "WorldMonitor.h"
#include "Platform.h"
#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <locale>
#include <memory>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <utility>

namespace
{
std::shared_ptr<const std::string> latestSnapshot;

struct JsonString
{
    std::string_view value;
};

std::ostream& operator<<(std::ostream& out, JsonString text)
{
    constexpr char hex[] = "0123456789abcdef";
    out.put('"');
    for (unsigned char c : text.value)
    {
        if (c == '"' || c == '\\')
        {
            out.put('\\');
        }
        if (c < 32)
        {
            const char escape[] = {'\\', 'u', '0', '0', hex[c >> 4], hex[c & 15]};
            out.write(escape, sizeof(escape));
        }
        else
        {
            out.put(static_cast<char>(c));
        }
    }
    return out.put('"');
}

struct JsonNullableId
{
    const std::optional<std::string>& value;
};

std::ostream& operator<<(std::ostream& out, JsonNullableId id)
{
    if (id.value)
    {
        return out << JsonString{*id.value};
    }
    return out << "null";
}

template<typename Rows, typename Write>
void WriteArray(std::ostream& out, const Rows& rows, Write write)
{
    out.put('[');
    bool comma = false;
    for (const auto& row : rows)
    {
        if (comma)
        {
            out.put(',');
        }
        comma = true;
        write(out, row);
    }
    out.put(']');
}

void WriteLife(std::ostream& out, const WorldMonitor::Life& l)
{
    const auto& plan = l.plan;
    out << ",\"plan\":{\"id\":" << plan.id << ",\"goal\":" << JsonString{plan.goal}
        << ",\"stage\":" << JsonString{plan.stage} << ",\"blocked_reason\":"
        << JsonString{plan.blocked} << ",\"outcome\":" << JsonString{plan.outcome}
        << ",\"waiting_seconds\":" << plan.waitingSeconds << ",\"steps_completed\":" << plan.steps
        << ",\"started_minute\":" << plan.started << ",\"retry_minute\":" << plan.retryAt
        << ",\"avoided_place\":" << JsonNullableId{plan.avoidedPlace} << '}';
    out << ",\"life\":{\"task\":" << l.task << ",\"fatigue\":" << l.fatigue << ",\"satiation\":"
        << l.satiation << ",\"social_need\":" << l.social << ",\"cargo_units\":" << l.cargo
        << ",\"medicine_units\":" << l.medicine << ",\"partner\":" << JsonNullableId{l.partner}
        << ",\"place\":" << JsonNullableId{l.place}
        << ",\"delivery\":" << JsonNullableId{l.delivery}
        << ",\"agreement_id\":" << l.agreement << ",\"progress_seconds\":" << l.progress
        << ",\"stalled_seconds\":" << l.stalled << ",\"reason\":" << JsonString{l.reason}
        << ",\"candidate_scores\":" << JsonString{l.decisionTrace}
        << ",\"memory\":" << JsonString{l.lastMemory} << ",\"choices\":";
    WriteArray(out, l.choices,
               [](std::ostream& stream, const WorldMonitor::Choice& choice)
               {
                   stream << "{\"task\":" << choice.task
                          << ",\"place\":" << JsonString{choice.place}
                          << ",\"score\":" << choice.score
                          << ",\"reason\":" << JsonString{choice.reason}
                          << ",\"destination\":" << JsonNullableId{choice.destination} << '}';
               });
    out << '}';
}

void WriteNpc(std::ostream& out, const WorldMonitor::Npc& n)
{
    out << "{\"id\":" << JsonString{n.id} << ",\"name\":" << JsonString{n.name}
        << ",\"role\":" << JsonString{n.role} << ",\"goal\":" << JsonString{n.goal}
        << ",\"social_rank\":" << JsonString{n.socialRank}
        << ",\"occupation\":" << JsonString{n.occupation}
        << ",\"faction\":" << JsonString{n.faction} << ",\"region\":" << JsonString{n.region}
        << ",\"alive\":" << n.alive << ",\"x\":" << n.x << ",\"y\":" << n.y
        << ",\"health\":" << n.health << ",\"food_units\":" << n.food
        << ",\"infection\":" << n.infection << ",\"action\":" << n.action
        << ",\"activity\":" << JsonString{n.activity} << ",\"target_npc\":"
        << JsonNullableId{n.targetNpc} << ",\"target_monster\":" << n.wildTarget
        << ",\"windup_seconds\":" << n.windup << ",\"cooldown_seconds\":" << n.cooldown
        << ",\"attack_attempts\":" << n.attackAttempts << ",\"attack_hits\":" << n.attackHits
        << ",\"attack_misses\":" << n.attackMisses << ",\"damage_dealt\":" << n.damageDealt
        << ",\"combat_class\":" << n.combatClass << ",\"attack_pattern\":" << n.attackPattern
        << ",\"path_remaining_points\":" << n.pathRemaining << ",\"path_retry_seconds\":"
        << n.pathRetry << ",\"path_failure_count\":" << n.pathFailures
        << ",\"is_courier\":" << n.courier << ",\"courier_destination\":"
        << JsonString{n.courierDestination} << ",\"last_attack\":" << JsonString{n.lastAttack}
        << ",\"speech\":" << JsonString{n.speech} << ",\"known_regions\":" << n.knownRegions;
    out << ",\"combat_level\":" << n.combatLevel
        << ",\"combat_experience\":" << n.combatExperience
        << ",\"combat_skill_points\":" << n.combatPoints
        << ",\"combat_mastery\":" << n.combatMastery << ",\"learned_skills\":";
    WriteArray(out, n.learnedSkills,
               [](std::ostream& output, const std::string& skill)
               {
                   output << JsonString{skill};
               });
    if (n.life)
    {
        WriteLife(out, *n.life);
    }
    if (n.economy)
    {
        out << ",\"coins\":" << n.economy->coins << ",\"economic_order\":" << n.economy->order;
    }
    out << '}';
}

void WriteRegion(std::ostream& out, const WorldMonitor::Region& r)
{
    out << "{\"id\":" << JsonString{r.id} << ",\"name\":" << JsonString{r.name} << ",\"x\":" << r.x
        << ",\"y\":" << r.y << ",\"is_village\":" << r.village
        << ",\"resident_target\":" << r.residentTarget << ",\"resident_total\":" << r.residentTotal
        << ",\"resident_alive\":" << r.residentAlive << ",\"mood\":";
    if (r.mood)
    {
        const auto& mood = *r.mood;
        out << "{\"label\":" << JsonString{mood.label} << ",\"score_ratio\":" << mood.score
            << ",\"fear_ratio\":" << mood.fear << ",\"health_ratio\":" << mood.health
            << ",\"food_ratio\":" << mood.food << ",\"survival_ratio\":" << mood.survival
            << ",\"wounded_residents\":" << mood.wounded << ",\"hungry_residents\":" << mood.hungry
            << ",\"nearby_hostiles\":" << mood.threats << '}';
    }
    else
    {
        out << "null";
    }
    out << ",\"owner\":" << JsonNullableId{r.owner}
        << ",\"representative\":" << JsonNullableId{r.representative}
        << ",\"npc_alive\":" << r.localNpc
        << ",\"monster_alive\":" << r.localMonsters << ",\"food_ratio\":"
        << (r.food ? std::to_string(*r.food) : "null")
        << ",\"infection_ratio\":" << (r.infection ? std::to_string(*r.infection) : "null")
        << ",\"security\":" << r.security << ",\"fear\":" << r.fear << ",\"unrest\":" << r.unrest
        << ",\"blood\":" << r.blood << ",\"hive\":" << r.hive << ",\"hospital\":" << r.hospital
        << ",\"storehouse\":" << r.storehouse << ",\"wall\":" << r.wall << '}';
}

void WriteFactions(std::ostream& out, const std::vector<WorldMonitor::Faction>& factions)
{
    WriteArray(out, factions,
               [&](std::ostream& stream, const WorldMonitor::Faction& f)
               {
                   stream << "{\"id\":" << JsonString{f.id} << ",\"name\":" << JsonString{f.name}
                          << ",\"active\":" << f.active << ",\"members_alive\":" << f.members
                          << ",\"supplies_units\":" << f.supplies << ",\"support\":" << f.support
                          << ",\"ideology\":" << f.ideology << ",\"relations\":[";
                   for (std::size_t i = 0; i < f.attitudes.size(); ++i)
                   {
                       if (i > 0)
                       {
                           stream << ',';
                       }
                       stream << "{\"faction\":" << JsonString{factions[i].id}
                              << ",\"attitude\":" << f.attitudes[i] << '}';
                   }
                   stream << "]}";
               });
}

void WriteAgreement(std::ostream& out, const WorldMonitor::Agreement& a)
{
    out << "{\"id\":" << a.id << ",\"requester\":" << JsonString{a.requester} << ",\"supplier\":"
        << JsonString{a.supplier} << ",\"kind\":" << a.kind << ",\"stage\":" << a.stage
        << ",\"cargo_units\":" << a.cargo << ",\"payment_units\":" << a.payment
        << ",\"deadline_minute\":" << a.deadline << '}';
}

void WriteMonsters(std::ostream& out, const std::vector<WorldMonitor::Monster>& monsters)
{
    std::size_t index = 0;
    WriteArray(out, monsters,
               [&index](std::ostream& stream, const WorldMonitor::Monster& m)
               {
                   stream << "{\"id\":\"monster_" << index++ << "\",\"species\":"
                          << JsonString{m.species} << ",\"x\":" << m.x << ",\"y\":" << m.y
                          << ",\"health\":" << m.health << ",\"max_health\":" << m.maximumHealth
                          << ",\"alive\":" << m.alive << ",\"target_kind\":" << m.targetKind
                          << ",\"target_index\":" << m.targetIndex << ",\"wilderness\":"
                          << m.wilderness << ",\"respawn_remaining_seconds\":" << m.respawnRemaining
                          << '}';
               });
}

void WriteCampaign(std::ostream& out, const WorldMonitor::Campaign& c)
{
    out << "{\"attacker\":" << JsonString{c.attacker} << ",\"defender\":" << JsonString{c.defender}
        << ",\"region\":" << JsonString{c.region} << ",\"stage\":" << c.stage << '}';
}

void WriteMarket(std::ostream& out, const WorldMonitor::Market& m)
{
    out << "{\"id\":" << JsonString{m.id} << ",\"coins\":" << m.coins << ",\"goods\":";
    WriteArray(out, m.goods,
               [](std::ostream& stream, const WorldMonitor::Good& g)
               {
                   stream << "{\"name\":" << JsonString{g.name} << ",\"stock\":" << g.stock
                          << ",\"target\":" << g.target << ",\"price\":" << g.price
                          << ",\"produced\":" << g.produced << ",\"imported\":" << g.imported
                          << ",\"exported\":" << g.exported << '}';
               });
    out << '}';
}

void WriteOrder(std::ostream& out, const WorldMonitor::Order& o)
{
    out << "{\"id\":" << o.id << ",\"source\":" << JsonString{o.source} << ",\"destination\":"
        << JsonString{o.destination} << ",\"good\":" << JsonString{o.good}
        << ",\"units\":" << o.units << ",\"stage\":" << o.stage << ",\"escrow\":" << o.escrow
        << ",\"freight\":" << o.freight << ",\"relation_event_id\":" << o.relationEvent
        << ",\"replaces_order_id\":" << o.replacesOrder << ",\"in_transit_units\":" << o.inTransit
        << ",\"waiting_seconds\":" << o.waitingSeconds << ",\"handoff_progress_seconds\":"
        << o.handoffProgress << ",\"handoff_site\":" << JsonNullableId{o.handoffSite}
        << ",\"carrier\":" << JsonNullableId{o.carrier}
        << ",\"supplier\":" << JsonNullableId{o.supplier}
        << ",\"receiver\":" << JsonNullableId{o.receiver}
        << ",\"outcome\":" << JsonString{o.outcome} << '}';
}

void WriteRelation(std::ostream& out, const WorldMonitor::TradeRelation& r)
{
    out << "{\"source\":" << JsonString{r.source}
        << ",\"destination\":" << JsonString{r.destination}
        << ",\"trust\":" << r.trust << ",\"restricted\":" << r.restricted
        << ",\"trade_allowed\":" << r.tradeAllowed << ",\"changed_at\":" << r.changedAt
        << ",\"change_id\":" << r.changeId << ",\"reason\":" << JsonString{r.reason}
        << ",\"review_stage\":" << JsonString{r.reviewStage}
        << ",\"envoy\":" << JsonNullableId{r.envoy}
        << ",\"review_event_id\":" << r.reviewEventId << '}';
}

void WriteEvent(std::ostream& out, const WorldMonitor::Event& e)
{
    out << "{\"id\":" << e.id << ",\"cause\":" << e.cause << ",\"minute\":" << e.minute
        << ",\"text\":" << JsonString{e.text} << '}';
}

std::string SerializeSnapshot(const WorldMonitor::Snapshot& s)
{
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::fixed << std::setprecision(3) << std::boolalpha;
    out << "{\"schema_version\":1,\"session_id\":" << s.sessionId
        << ",\"behavior_model\":\"persistent_goals_v1\",\"content_signature\":"
        << s.contentSignature
        << ",\"sequence\":" << s.sequence << ",\"sampled_at_unix_ms\":" << s.timestamp
        << ",\"generation\":" << s.generation << ",\"world_minute\":" << s.worldMinute
        << ",\"world\":" << JsonString{s.world} << ",\"paused\":" << s.paused
        << ",\"news_transport\":\"physical_npc_contact\""
        << ",\"map\":{\"width\":" << s.width << ",\"height\":" << s.height << '}'
        << ",\"counts\":{\"village_total\":" << s.villageTotal
        << ",\"npc_total\":" << s.npcs.size() << ",\"npc_alive\":" << s.npcAlive
        << ",\"npc_dead\":" << s.npcs.size() - s.npcAlive
        << ",\"monster_total\":" << s.monsters.size()
        << ",\"monster_alive\":" << s.monsterAlive
        << ",\"monster_dead\":" << s.monsters.size() - s.monsterAlive
        << ",\"monster_active\":" << s.monsterActive << '}'
        << ",\"player\":{\"x\":" << s.playerX << ",\"y\":" << s.playerY
        << ",\"health\":" << s.playerHealth << ",\"level\":" << s.playerLevel << "},\"npcs\":";
    WriteArray(out, s.npcs, WriteNpc);
    out << ",\"regions\":";
    WriteArray(out, s.regions, WriteRegion);
    out << ",\"factions\":";
    WriteFactions(out, s.factions);
    out << ",\"agreements\":";
    WriteArray(out, s.agreements, WriteAgreement);
    out << ",\"monsters\":";
    WriteMonsters(out, s.monsters);
    out << ",\"campaigns\":";
    WriteArray(out, s.campaigns, WriteCampaign);
    out << ",\"council\":{\"region\":" << JsonNullableId{s.council.region}
        << ",\"stage\":" << s.council.stage
        << ",\"next_meeting_minute\":" << s.council.nextMeeting
        << ",\"deadline_minute\":" << s.council.deadline
        << ",\"discussion_until_minute\":" << s.council.discussionUntil
        << ",\"attendees\":";
    WriteArray(out, s.council.attendees,
               [](std::ostream& output, const std::string& id)
               {
                   output << JsonString{id};
               });
    out << "},\"meteor\":{\"stage\":" << s.disaster.stage << ",\"x\":" << s.disaster.x
        << ",\"y\":" << s.disaster.y << ",\"burning_cells\":" << s.disaster.burningCells
        << '}';
    out << ",\"economy\":{\"regions\":";
    WriteArray(out, s.markets, WriteMarket);
    out << ",\"orders\":";
    WriteArray(out, s.orders, WriteOrder);
    out << ",\"trade_relations\":";
    WriteArray(out, s.relations, WriteRelation);
    out << "},\"events\":";
    WriteArray(out, s.events, WriteEvent);
    out << '}';
    return out.str();
}

#if defined(_WIN32)
using SocketHandle = SOCKET;
constexpr SocketHandle InvalidSocket = INVALID_SOCKET;
#else
using SocketHandle = int;
constexpr SocketHandle InvalidSocket = -1;
#endif

class SocketRuntime
{
  public:
    SocketRuntime()
    {
#if defined(_WIN32)
        WSADATA data{};
        if (WSAStartup(MAKEWORD(2, 2), &data) != 0)
        {
            throw std::runtime_error("cannot initialize Winsock");
        }
#endif
    }

    ~SocketRuntime()
    {
#if defined(_WIN32)
        WSACleanup();
#endif
    }
};

class Socket
{
  public:
    explicit Socket(SocketHandle handle) : handle(handle)
    {
    }

    Socket(const Socket&) = delete;
    Socket& operator=(const Socket&) = delete;

    ~Socket()
    {
        if (handle != InvalidSocket)
        {
#if defined(_WIN32)
            closesocket(handle);
#else
            close(handle);
#endif
        }
    }

    const SocketHandle handle;
};

bool CloseOnExec(SocketHandle socket)
{
#if defined(_WIN32)
    return SetHandleInformation(reinterpret_cast<HANDLE>(socket), HANDLE_FLAG_INHERIT, 0) != 0;
#else
    return fcntl(socket, F_SETFD, FD_CLOEXEC) == 0;
#endif
}

bool ConfigureListener(SocketHandle socket)
{
#if defined(_WIN32)
    const int exclusive = 1;
    if (setsockopt(socket, SOL_SOCKET, SO_EXCLUSIVEADDRUSE,
                   reinterpret_cast<const char*>(&exclusive), sizeof(exclusive)) != 0)
    {
        return false;
    }
    u_long nonblocking = 1;
    return ioctlsocket(socket, FIONBIO, &nonblocking) == 0;
#else
    const int reuse = 1;
    return setsockopt(socket, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse)) == 0 &&
           fcntl(socket, F_SETFL, O_NONBLOCK) == 0;
#endif
}

bool ConfigureClient(SocketHandle socket)
{
#if defined(_WIN32)
    // Accepted Winsock sockets inherit the listener's nonblocking mode.
    u_long nonblocking = 0;
    if (ioctlsocket(socket, FIONBIO, &nonblocking) != 0)
    {
        return false;
    }
    const DWORD timeout = 250;
#else
    const timeval timeout{0, 250000};
    if (fcntl(socket, F_SETFL, 0) != 0)
    {
        return false;
    }
#if defined(__APPLE__)
    const int enabled = 1;
    if (setsockopt(socket, SOL_SOCKET, SO_NOSIGPIPE, &enabled, sizeof(enabled)) != 0)
    {
        return false;
    }
#endif
#endif
    return CloseOnExec(socket) &&
           setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO,
                      reinterpret_cast<const char*>(&timeout), sizeof(timeout)) == 0 &&
           setsockopt(socket, SOL_SOCKET, SO_SNDTIMEO,
                      reinterpret_cast<const char*>(&timeout), sizeof(timeout)) == 0;
}

bool ReadyToAccept(SocketHandle listener)
{
#if defined(_WIN32)
    fd_set readable;
    FD_ZERO(&readable);
    FD_SET(listener, &readable);
    timeval timeout{0, 200000};
    return select(0, &readable, nullptr, nullptr, &timeout) > 0;
#else
    pollfd readable{listener, POLLIN, 0};
    return poll(&readable, 1, 200) > 0 && (readable.revents & POLLIN) != 0;
#endif
}

using Clock = std::chrono::steady_clock;

bool Send(SocketHandle socket, std::string_view data, Clock::time_point deadline)
{
#if defined(__linux__)
    constexpr int flags = MSG_NOSIGNAL;
#else
    constexpr int flags = 0;
#endif
    while (!data.empty() && Clock::now() < deadline)
    {
        const auto chunk = data.size() > 16384 ? 16384 : static_cast<int>(data.size());
        const auto sent = send(socket, data.data(), chunk, flags);
        if (sent <= 0)
        {
            return false;
        }
        data.remove_prefix(static_cast<std::size_t>(sent));
    }
    return data.empty();
}

void Reply(SocketHandle socket, const char* status, const char* type, std::string_view body)
{
    const std::string header =
        std::string("HTTP/1.1 ") + status +
        "\r\nConnection: close\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff" +
        "\r\nContent-Type: " + type + "\r\nContent-Length: " + std::to_string(body.size()) +
        "\r\n\r\n";
    const auto deadline = Clock::now() + std::chrono::milliseconds(500);
    if (Send(socket, header, deadline))
    {
        Send(socket, body, deadline);
    }
}

bool IsLocalHost(std::string_view headers, std::string_view host)
{
    bool found = false;
    for (auto lineEnd = headers.find("\r\n"); lineEnd != std::string_view::npos;
         lineEnd = headers.find("\r\n"))
    {
        auto line = headers.substr(0, lineEnd);
        headers.remove_prefix(lineEnd + 2);
        if (line.empty())
        {
            break;
        }
        const auto colon = line.find(':');
        if (colon != 4 || std::tolower(static_cast<unsigned char>(line[0])) != 'h' ||
            std::tolower(static_cast<unsigned char>(line[1])) != 'o' ||
            std::tolower(static_cast<unsigned char>(line[2])) != 's' ||
            std::tolower(static_cast<unsigned char>(line[3])) != 't')
        {
            continue;
        }
        line.remove_prefix(colon + 1);
        const auto first = line.find_first_not_of(" \t");
        const auto last = line.find_last_not_of(" \t");
        if (found || first == std::string_view::npos || line.substr(first, last - first + 1) != host)
        {
            return false;
        }
        found = true;
    }
    return found;
}

class BrowserServer
{
  public:
    explicit BrowserServer(const std::filesystem::path& page)
        : listener(socket(AF_INET, SOCK_STREAM, IPPROTO_TCP))
    {
        std::ifstream in(page, std::ios::binary);
        html.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        if (html.empty())
        {
            throw std::runtime_error("cannot read Data/WorldMonitor/monitor.html");
        }
        if (listener.handle == InvalidSocket || !CloseOnExec(listener.handle) ||
            !ConfigureListener(listener.handle))
        {
            throw std::runtime_error("cannot create the monitor listening socket");
        }

        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        address.sin_port = htons(8765);
        const auto* local = reinterpret_cast<const sockaddr*>(&address);
        if (bind(listener.handle, local, sizeof(address)) != 0)
        {
            // Ask the OS for a free port when another monitor is already listening.
            address.sin_port = 0;
            if (bind(listener.handle, local, sizeof(address)) != 0)
            {
                throw std::runtime_error("cannot bind a local monitor port");
            }
        }
#if defined(_WIN32)
        int size = sizeof(address);
#else
        socklen_t size = sizeof(address);
#endif
        if (getsockname(listener.handle, reinterpret_cast<sockaddr*>(&address), &size) != 0 ||
            listen(listener.handle, 8) != 0)
        {
            throw std::runtime_error("cannot listen for the world monitor");
        }
        port = ntohs(address.sin_port);
        host = "127.0.0.1:" + std::to_string(port);
        worker = std::thread(
            [this]
            {
                Run();
            });
    }

    ~BrowserServer()
    {
        stopping.store(true);
        worker.join();
    }

    std::uint16_t Port() const
    {
        return port;
    }

  private:
    SocketRuntime network;
    Socket listener;
    std::string html, host;
    std::uint16_t port = 0;
    std::atomic<bool> stopping{false};
    std::thread worker;

    void Run()
    {
        try
        {
            while (!stopping.load())
            {
                if (!ReadyToAccept(listener.handle) || stopping.load())
                {
                    continue;
                }
                const Socket client(accept(listener.handle, nullptr, nullptr));
                if (client.handle != InvalidSocket && ConfigureClient(client.handle))
                {
                    Handle(client.handle);
                }
            }
        }
        catch (const std::exception& error)
        {
            std::cerr << "[world_monitor_server_error] " << error.what() << '\n';
        }
    }

    void Handle(SocketHandle socket) const
    {
        constexpr std::size_t maxHeader = 8192;
        constexpr const char* plain = "text/plain; charset=utf-8";
        constexpr const char* json = "application/json; charset=utf-8";
        const auto deadline = Clock::now() + std::chrono::milliseconds(500);
        std::string request;
        char buffer[1024];
        for (auto end = request.find("\r\n\r\n"); end == std::string::npos;
             end = request.find("\r\n\r\n"))
        {
            if (request.size() >= maxHeader || stopping.load() || Clock::now() >= deadline)
            {
                return;
            }
            const auto size = recv(socket, buffer, static_cast<int>(sizeof(buffer)), 0);
            if (size <= 0)
            {
                return;
            }
            request.append(buffer, static_cast<std::size_t>(size));
        }
        const std::string_view headers(request.data(), request.find("\r\n\r\n") + 4);
        const auto requestLine = headers.substr(0, headers.find("\r\n"));
        if (headers.size() > maxHeader || !IsLocalHost(headers.substr(requestLine.size() + 2), host))
        {
            Reply(socket, "400 Bad Request", plain, "Invalid monitor request");
            return;
        }
        const auto pathEnd = requestLine.find(' ', 4);
        if (requestLine.substr(0, 4) != "GET " || pathEnd == std::string_view::npos)
        {
            Reply(socket, "405 Method Not Allowed", plain, "The monitor supports GET requests");
            return;
        }
        const auto path = requestLine.substr(4, pathEnd - 4);
        if (path == "/" || path == "/monitor.html")
        {
            Reply(socket, "200 OK", "text/html; charset=utf-8", html);
        }
        else if (path == "/api/state")
        {
            const auto snapshot = std::atomic_load(&latestSnapshot);
            if (snapshot)
            {
                Reply(socket, "200 OK", json, *snapshot);
            }
            else
            {
                Reply(socket, "503 Service Unavailable", json, R"({"error":"snapshot_unavailable"})");
            }
        }
        else
        {
            Reply(socket, "404 Not Found", plain, "Not found");
        }
    }
};

std::unique_ptr<BrowserServer> browserServer;

class Writer
{
  public:
    Writer()
        : worker(
              [this]
              {
                  Run();
              })
    {
    }

    ~Writer()
    {
        {
            std::lock_guard<std::mutex> lock(mutex);
            stopping = true;
        }
        ready.notify_one();
        worker.join();
    }

    void Submit(WorldMonitor::Snapshot&& snapshot)
    {
        auto next = std::make_unique<const WorldMonitor::Snapshot>(std::move(snapshot));
        {
            std::lock_guard<std::mutex> lock(mutex);
            pending.swap(next);
        }
        ready.notify_one();
    }

  private:
    std::mutex mutex;
    std::condition_variable ready;
    std::unique_ptr<const WorldMonitor::Snapshot> pending;
    bool stopping = false;
    std::thread worker;

    void Run()
    {
        bool reported = false;
        for (;;)
        {
            std::unique_ptr<const WorldMonitor::Snapshot> snapshot;
            {
                std::unique_lock<std::mutex> lock(mutex);
                ready.wait(lock,
                           [this]
                           {
                               return stopping || pending;
                           });
                if (!pending && stopping)
                {
                    return;
                }
                snapshot.swap(pending);
            }
            try
            {
                auto json = std::make_shared<const std::string>(SerializeSnapshot(*snapshot));
                std::atomic_store(&latestSnapshot, json);

                const auto destination = Platform::ExecutableDirectory() / "Logs" / "WorldMonitor";
                std::filesystem::create_directories(destination);
                const auto temporary = destination / "snapshot.pending";
                const auto final = destination / "snapshot.json";
                {
                    std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
                    out.write(json->data(), static_cast<std::streamsize>(json->size()));
                    out.close();
                    if (!out)
                    {
                        throw std::runtime_error("snapshot write failed");
                    }
                }
                std::string error;
                if (!Platform::AtomicReplace(temporary, final, error))
                {
                    throw std::runtime_error("snapshot replacement failed: " + error);
                }
                reported = false;
            }
            catch (const std::exception& error)
            {
                // The worker never reads game state or calls the game-thread profiler.
                if (!reported)
                {
                    std::cerr << "[world_monitor_write_error] " << error.what() << '\n';
                    reported = true;
                }
            }
        }
    }
};
} // namespace

void WorldMonitor::StartBrowser(const std::filesystem::path& htmlPage)
{
    try
    {
        browserServer = std::make_unique<BrowserServer>(htmlPage);
        const auto port = browserServer->Port();
        std::cout << "[world_monitor] http://127.0.0.1:" << port << '/' << std::endl;
        if (!Platform::OpenLocalHttpPage(port))
        {
            std::cerr << "[world_monitor_browser_error] Open the monitor URL above manually.\n";
        }
    }
    catch (const std::exception& error)
    {
        std::cerr << "[world_monitor_server_error] " << error.what() << '\n';
    }
}

void WorldMonitor::StopBrowser()
{
    browserServer.reset();
}

void WorldMonitor::Publish(Snapshot snapshot)
{
    static Writer writer;
    writer.Submit(std::move(snapshot));
}
