#pragma once
#include "ModelCache.h"
#include "MeshCache3D.h"
#include "Terrain3D.h"
#include "Actor.h"
#include "Scene.h"
#include "WorldSimulation.h"
#include "WorldSociety.h"
#include <array>
#include <list>
#include <map>
#include <set>
#include <utility>
#include "RandomLevelMap.h"
#include "RpgStats.h"
#include <string>
#include <vector>

class LevelOne
{
  public:
    LevelOne();
    LevelOne(const LevelOne&) = delete;
    LevelOne& operator=(const LevelOne&) = delete;

    bool Start(const std::string& dataDirectory, const std::string& levelFile = "");

    const std::string& ContentError() const
    {
        return contentError;
    }

    bool IsExitMenuOpen() const
    {
        return paused || stats.health <= 0;
    }

    void Key(unsigned char key, bool down);
    void ClearInput();
    void Update(float dt);
    void Render(Renderer& renderer);

  private:
    struct ActivityPlace : Actor
    {
        ActivityPlace(LevelOne* owner, std::size_t index, int model)
            : owner(owner), index(index), model(model)
        {
            SetRenderPasses(ActorPassBit(ActorPass::World) | ActorPassBit(ActorPass::Overlay));
            SetRenderBounds({-120, -120, 120, 80});
            bounds3DMin = {-4, -1, -4};
            bounds3DMax = {4, 4, 4};
            SetTickEnabled(false);
        }

        LevelOne* owner;
        std::size_t index;
        int model;

        void OnRender(Renderer& r, ActorPass pass) const override
        {
            owner->DrawActivityPlace(r, *this, pass);
        }
    };

    std::vector<ActivityPlace> activityPlaces;
    void DrawActivityPlace(Renderer& renderer, const ActivityPlace& place, ActorPass pass);

    struct Citizen : Actor
    {
        Citizen(LevelOne* owner, std::size_t index) : owner(owner), index(index)
        {
            SetRenderPasses(ActorPassBit(ActorPass::Shadow) | ActorPassBit(ActorPass::World) |
                            ActorPassBit(ActorPass::Overlay));
            SetRenderBounds({-650, -450, 650, 400});
        }

        LevelOne* owner;
        std::size_t index;
        Vec3 modelBoundsMin{}, modelBoundsMax{};

      protected:
        void OnUpdate(float dt) override
        {
            owner->UpdateCitizen(*this, dt);
        }

        void OnRender(Renderer& r, ActorPass pass) const override
        {
            owner->DrawCitizen(r, *this, pass);
        }
    };

    struct Enemy : Actor
    {
        explicit Enemy(LevelOne* owner) : owner(owner)
        {
            SetRenderPasses(ActorPassBit(ActorPass::Shadow) | ActorPassBit(ActorPass::World) |
                            ActorPassBit(ActorPass::Overlay));
            SetRenderBounds({-180, -220, 180, 150});
        }

        LevelOne* owner;
        int health = 0, maximumHealth = 0;
        EnemyDefinition type;
        bool dead = false;
        bool wilderness = false;
        bool meteor = false, meteorDormant = false;
        float respawnRemaining = 0;
        int targetKind = 0, targetIndex = -1;
        float decisionTime = 0, homeX = 0, homeY = 0;
        Point route{0, 0};
        float cooldown = 0, windup = 0, flash = 0, phase = 0;
        float attackX = 0, attackY = 0;
        float movement = 0, facing = 1, strikeTime = 0, collapse = 0;
        int attackPattern = -1, nextAttack = 0;

        const EnemyAttackDefinition* Pattern() const
        {
            return attackPattern >= 0 ? &type.attacks[attackPattern] : nullptr;
        }

        float WindupDuration() const
        {
            const auto* pattern = Pattern();
            return pattern ? pattern->windup : type.windup;
        }

        float AttackRadius() const
        {
            return type.slamRadius > 0 ? type.slamRadius : type.range;
        }

        float RecoveryDuration() const
        {
            if (const auto* pattern = Pattern())
            {
                return pattern->recovery;
            }
            return type.tumbleRecovery > 0 ? type.tumbleRecovery : .24f;
        }

        float LaunchDuration() const
        {
            return WindupDuration() * (type.tumbleRecovery > 0 ? .56f : .28f);
        }

      protected:
        void OnUpdate(float dt) override
        {
            const float oldX = x, oldY = y;
            owner->UpdateEnemy(*this, dt);
            if (windup <= 0 && strikeTime <= 0 && std::hypot(x - oldX, y - oldY) > .001f)
            {
                yaw = std::atan2(oldX - x, oldY - y);
            }
        }

        void OnRender(Renderer& r, ActorPass pass) const override
        {
            owner->DrawEnemy(r, *this, pass);
        }
    };

    struct Drop : Actor
    {
        Drop(LevelOne* owner, float x, float y, bool potion, bool collected)
            : Actor(x, y), owner(owner), potion(potion), collected(collected)
        {
            SetRenderPasses(ActorPassBit(ActorPass::World));
            SetRenderBounds({-40, -50, 40, 30});
        }

        LevelOne* owner;
        bool potion;
        bool collected = false;

      protected:
        void OnRender(Renderer& r, ActorPass pass) const override
        {
            if (pass == ActorPass::World && !collected)
            {
                owner->DrawDrop(r, *this);
            }
        }
    };

    struct Prop : Actor
    {
        Prop(LevelOne* owner, float x, float y, const PropDefinition& type)
            : Actor(x, y), owner(owner), model(type.model), type(type)
        {
            SetRenderPasses(ActorPassBit(ActorPass::Shadow) | ActorPassBit(ActorPass::World));
            SetRenderBounds({-220, -220, 220, 120});
        }

        LevelOne* owner;
        ModelId model;
        int mesh3D = -1;
        PropDefinition type;
        std::vector<MeshCache3D::PlacedPart> placedParts;
        float scale = 1, facing = 1;
        Color light = Color(0, 0, 0, 0);
        std::string title, note;

      protected:
        void OnRender(Renderer& r, ActorPass pass) const override
        {
            owner->DrawProp(r, *this, pass);
        }
    };

    struct FloatingText : Actor
    {
        FloatingText(LevelOne* owner, float x, float y, float remaining, const std::string& text,
                     bool reward)
            : Actor(x, y), owner(owner), remaining(remaining), text(text), reward(reward)
        {
            SetRenderPasses(ActorPassBit(ActorPass::Overlay));
            SetRenderBounds({-40, -160, 300, 40});
        }

        LevelOne* owner;
        float remaining;
        std::string text;
        bool reward;

      protected:
        void OnUpdate(float dt) override
        {
            remaining -= dt;
            if (remaining <= 0)
            {
                Destroy();
            }
        }

        void OnRender(Renderer& r, ActorPass pass) const override
        {
            if (pass == ActorPass::Overlay)
            {
                owner->DrawNumber(r, *this);
            }
        }
    };

    ModelCache modelCache;
    MeshCache3D meshCache3D;
    int playerCombatModel = -1;
    Terrain3D terrain3D;
    Camera3D camera3D;
    RandomLevelMap map;
    LevelData content;
    WorldSimulation simulation;
    WorldSociety society;
    std::vector<Citizen> citizens;
    int talkingNpc = -1, focusedNpc = -1, journalTab = 0, journalPage = 0;
    int dialoguePage = 0, dialogueTextPage = 0, pendingDialogueOption = 0;
    std::string dialogueResponse;
    std::vector<std::pair<int, std::string>> dialogueChoices;
    void CloseConversation();
    bool journalOpen = false, autosaveAllowed = true;
    float autosaveTime = 0;
    float monitorTime = 1;
    std::uint64_t monitorSequence = 0;
    void PublishMonitoring(float dt);
    void DrawAttackEffect(Renderer& renderer, Vec3 position, float yaw, float progress, float reach,
                          Color color, float halfAngle = 1.05f, int swing = 0) const;
    void DrawGroundRing(Renderer& renderer, Point center, float radius, Color color,
                        float progress, float width) const;
    Mat4 ViewEffectQuad(Vec3 position, float width, float height, float roll = 0) const;
    void UpdateCitizen(Citizen& citizen, float dt);
    std::vector<Point> wildernessSpawns;
    std::uint32_t populationRandomState = 1;

    std::uint32_t PopulationRandom()
    {
        populationRandomState = populationRandomState * 1664525u + 1013904223u;
        return populationRandomState;
    }

    bool PlaceWildernessEnemy(Enemy& enemy, bool relocating);
    void BuildWildernessPopulation();
    std::vector<Point> PrepareWildernessSpawns(const LevelData& definition,
                                               const RandomLevelMap& terrain,
                                               const WorldSociety& population,
                                               std::uint32_t seed) const;
    void UpdateRespawns(float dt);
    void DrawCitizen(Renderer& renderer, const Citizen& citizen, ActorPass pass);
    void DrawCitizenSkill(Renderer& renderer, const WorldSociety::Npc& npc) const;
    int CitizenModel(const WorldSociety::Npc& npc) const;
    void DrawSocietyUI(Renderer& renderer);
    std::vector<std::string> TradeJournal() const;
    bool SocietyKey(unsigned char key);
    void CreateCitizens();
    bool SaveWorld(bool manual);
    bool RestoreWorld(bool automatic);
    std::string SavePath() const;
    std::string contentRoot, worldFile, contentError;
    RpgStats stats;
    std::vector<Enemy> enemies;
    std::list<Drop> drops;
    std::vector<Prop> props;
    std::vector<std::size_t> shrines, waystones;
    std::set<std::string> attuned;
    int destination = -1;
    void SelectWaystone();
    void TravelToWaystone();
    void DrawWayfinder(Renderer& renderer) const;
    std::vector<Renderer::MeshVertex> minimapOverview, minimapLocal;
    int minimapLocalX = 0, minimapLocalY = 0;
    bool minimapLocalReady = false, minimapOverviewShown = false;
    void BuildMinimapBackground();
    std::list<FloatingText> numbers;
    bool keys[256] = {};
    bool started = false, paused = false, statPanel = false, completed = false;
    CallbackActor player, terrain, hud, minimap, menus, atmosphere, disasters;
    struct MeteorPolicy
    {
        float firstDelay = 35, interval = 120, fallSeconds = 5;
        float fireSeconds = 22, spreadSeconds = 1.5f, damage = 7;
        int spawnCount = 10, fireLimit = 64;
    };
    struct FireCell
    {
        int x = 0, y = 0;
        float remaining = 0;
    };
    struct MeteorState
    {
        int phase = 0;
        float timer = 35, elapsed = 0, spreadClock = 0, damageClock = 0;
        Point impact{};
        std::uint32_t serial = 0;
        std::vector<FireCell> fires;
        std::vector<std::pair<int, int>> burned;
    };
    MeteorPolicy meteorPolicy;
    MeteorState meteorState;
    static constexpr int MeteorPoolSize = 24;
    MeteorPolicy LoadMeteorPolicy() const;
    void PrepareMeteorPool();
    void UpdateDisasters(float dt);
    void DrawDisasters(Renderer& renderer, ActorPass pass);
    bool IgniteCell(int x, int y);
    void MeteorImpact();
    Scene scene;
    Scene::Node* lootGroup = nullptr;
    Scene::Node* numberGroup = nullptr;
    Scene::Node* minimapGroup = nullptr;
    void BuildScene();
    void SpawnDrop(float x, float y, bool potion);
    void SpawnNumber(float x, float y, float remaining, const std::string& text, bool reward);
    float cx = 0, cy = 0, time = 0, phase = 0, movement = 0;
    float aimX = 0, aimY = 1, facing = 1;
    float playerVisualYaw = 0;
    float playerTransitionElapsed = 0, playerTransitionDuration = 0;
    LocomotionTransition playerTransition = LocomotionTransition::None;
    bool playerWasMoving = false;
    struct WaterStep
    {
        Point position{};
        float direction = 0;
        float remaining = 0;
    };
    std::array<WaterStep, 8> waterSteps{};
    std::size_t nextWaterStep = 0;
    float stepTravel = 0;
    float attackTime = 0, attackCooldown = 0, hurtTime = 0;
    static constexpr float EvadeDuration = .38f;
    static constexpr float EvadeDelay = 1.35f;
    float evadeTime = 0, evadeCooldown = 0;
    void BeginEvade();
    void AdvanceEvade(float dt);
    float attackChainTime = 0, hitReactionTime = 0;
    struct PlayerSkillCast
    {
        int slot = -1;
        Point origin{}, target{}, direction{};
        float remaining = 0;
        bool resolved = false, allowFriendly = false;
        int applications = 0;
        std::array<Point, 5> chain{};
        std::size_t chainLength = 0;
    };
    PlayerSkillCast playerCast;
    std::array<float, LevelData::PlayerSkillSlots> skillCooldowns{};
    float mana = 0;
    float wardTime = 0, wardReduction = 0;
    int skillPage = 0, skillPageCount = 1;
    bool skillTreeShown = false;
    std::map<std::string, int> learnedSkills;
    int AvailableSkillPoints() const;
    std::string SkillUnlockReason(int slot) const;
    void LearnPlayerSkill(int slot);
    bool SkillLearned(const std::string& id) const;
    int attackStep = 0;
    float attackAimX = 0, attackAimY = 0;
    bool attackResolved = false;
    int kills = 0, pickups = 0, expedition = 0;
    std::string notice;
    float noticeTime = 0;

    bool Generate(std::uint32_t fixedSeed = 0);
    void Move(float& x, float& y, float dx, float dy);
    struct PlayerAttackShape
    {
        float reach;
        float alignment;
    };
    PlayerAttackShape PlayerStrikeShape() const;
    void StrikeEnemy(Enemy& enemy, int power);
    void ResetPlayerSkills();
    void TryPlayerSkill(int slot);
    void UpdatePlayerSkills(float dt);
    void ResolvePlayerSkill(const PlayerSkillDefinition& skill);
    void DrawPlayerSkillEffect(Renderer& renderer);
    void DrawPlayerSkillHud(Renderer& renderer) const;
    void Attack();
    bool DamagePlayer(int power);
    void Kill(Enemy& enemy, bool playerCredit = true);
    void BuildEcologyIndex();
    std::vector<std::pair<int, int>> EcologyNearby(float x, float y) const;
    std::map<int, std::vector<std::pair<int, int>>> ecologyIndex;
    int ecologyPathBudget = 2;
    Point EcologyStep(float x, float y, Point goal);
    bool UpdateCitizenWildlife(WorldSociety::Npc& npc, float dt);
    bool EnemyTarget(const Enemy& enemy, Point& point) const;
    void SelectEnemyTarget(Enemy& enemy);
    void ResolveEnemyStrike(Enemy& enemy, int kind, int index, Point target);

    void Interact();
    const Prop* FindShrine() const;
    bool CanRead(const Prop& prop, float distance) const;
    void Notify(const std::string& text);
    void DrawUI(Renderer& renderer);
    void DrawMinimap(Renderer& renderer);
    void DrawMenus(Renderer& renderer);
    void DrawGround(Renderer& renderer);
    void DrawAtmosphere(Renderer& renderer);
    void DrawPlayer(Renderer& renderer, ActorPass pass);
    void DrawEnemy(Renderer& renderer, const Enemy& enemy, ActorPass pass);
    void DrawEnemyPattern(Renderer& renderer, const Enemy& enemy,
                          const EnemyAttackDefinition& attack, float remaining) const;
    void DrawProp(Renderer& renderer, const Prop& prop, ActorPass pass);
    void DrawDrop(Renderer& renderer, const Drop& drop);
    void DrawNumber(Renderer& renderer, const FloatingText& number);
    void UpdatePlayer(float dt);
    void ResetPlayerMotion();
    void UpdateEnemy(Enemy& enemy, float dt);
    Point Project(float x, float y, float z, Renderer& renderer) const;
};
