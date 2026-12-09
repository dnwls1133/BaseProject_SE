#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace WorldMonitor
{
// These records own all values needed by the writer. No game state is shared with it.
struct Choice
{
    int task;
    std::string place;
    float score;
    std::string reason;
    std::optional<std::string> destination;
};

struct Plan
{
    std::uint64_t id;
    std::string goal, stage, blocked, outcome;
    float waitingSeconds;
    int steps;
    std::uint64_t started, retryAt;
    std::optional<std::string> avoidedPlace;
};

struct Life
{
    Plan plan;
    int task;
    float fatigue, satiation, social, cargo, medicine;
    std::optional<std::string> partner, place, delivery;
    std::uint64_t agreement;
    float progress, stalled;
    std::string reason, decisionTrace, lastMemory;
    std::vector<Choice> choices;
};

struct NpcEconomy
{
    float coins;
    std::uint64_t order;
};

struct Npc
{
    std::string id, name, role, goal, faction, region, activity;
    std::string socialRank, occupation;
    std::optional<std::string> targetNpc;
    bool alive, courier;
    float x, y, health, food, infection;
    int action, wildTarget;
    float windup, cooldown;
    std::uint64_t attackAttempts, attackHits, attackMisses;
    float damageDealt;
    int combatClass, attackPattern;
    int combatLevel = 1, combatExperience = 0, combatPoints = 0, combatMastery = 0;
    std::vector<std::string> learnedSkills;
    std::size_t pathRemaining;
    float pathRetry;
    int pathFailures;
    std::string courierDestination, lastAttack, speech;
    std::size_t knownRegions;
    std::optional<Life> life;
    std::optional<NpcEconomy> economy;
};

struct Mood
{
    std::string label;
    float score, fear, health, food, survival;
    int wounded, hungry, threats;
};

struct Region
{
    std::string id, name;
    float x, y;
    bool village;
    int residentTarget, residentTotal, residentAlive;
    std::optional<Mood> mood;
    std::optional<std::string> owner;
    std::optional<std::string> representative;
    int localNpc, localMonsters;
    std::optional<double> food, infection;
    float security, fear, unrest, blood, hive, hospital, storehouse, wall;
};

struct Faction
{
    std::string id, name;
    bool active;
    int members;
    float supplies, support, ideology;
    std::vector<float> attitudes;
};

struct Agreement
{
    std::uint64_t id;
    std::string requester, supplier;
    int kind, stage;
    float cargo, payment;
    std::uint64_t deadline;
};

struct Monster
{
    std::string species;
    float x, y;
    int health, maximumHealth;
    bool alive;
    int targetKind, targetIndex;
    bool wilderness;
    float respawnRemaining;
};

struct Campaign
{
    std::string attacker, defender, region;
    int stage;
};

struct Good
{
    std::string name;
    float stock, target, price, produced, imported, exported;
};

struct Market
{
    std::string id;
    float coins;
    std::array<Good, 3> goods;
};

struct Order
{
    std::uint64_t id;
    std::string source, destination, good;
    float units;
    int stage;
    float escrow, freight;
    std::uint64_t relationEvent, replacesOrder;
    float inTransit, waitingSeconds, handoffProgress;
    std::optional<std::string> handoffSite, carrier, supplier, receiver;
    std::string outcome;
};

struct TradeRelation
{
    std::string source, destination;
    float trust;
    bool restricted, tradeAllowed;
    std::uint64_t changedAt, changeId;
    std::string reason, reviewStage;
    std::optional<std::string> envoy;
    std::uint64_t reviewEventId;
};

struct Event
{
    std::uint64_t id, cause, minute;
    std::string text;
};

struct Council
{
    std::optional<std::string> region;
    int stage = 0;
    std::uint64_t nextMeeting = 0, deadline = 0, discussionUntil = 0;
    std::vector<std::string> attendees;
};

struct Disaster
{
    int stage = 0;
    float x = 0, y = 0;
    std::size_t burningCells = 0;
};

struct Snapshot
{
    std::uint64_t sessionId, sequence, worldMinute;
    std::uint32_t contentSignature;
    std::int64_t timestamp;
    int generation, width, height;
    std::string world;
    bool paused;
    std::size_t villageTotal, npcAlive, monsterAlive, monsterActive;
    float playerX, playerY;
    int playerHealth, playerLevel;
    Council council;
    Disaster disaster;
    std::vector<Npc> npcs;
    std::vector<Region> regions;
    std::vector<Faction> factions;
    std::vector<Agreement> agreements;
    std::vector<Monster> monsters;
    std::vector<Campaign> campaigns;
    std::vector<Market> markets;
    std::vector<Order> orders;
    std::vector<TradeRelation> relations;
    std::vector<Event> events;
};

void StartBrowser(const std::filesystem::path& htmlPage);
void StopBrowser();

// The worker serializes the newest pending snapshot and publishes it to HTTP and disk.
void Publish(Snapshot snapshot);
} // namespace WorldMonitor
