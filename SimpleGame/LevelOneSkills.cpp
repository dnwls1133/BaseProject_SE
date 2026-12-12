#include "stdafx.h"
#include "LevelOne.h"
#include "Profiler.h"
#include <algorithm>
#include <cmath>

namespace
{
using Effect = PlayerSkillDefinition::Effect;

std::string FitSkillLabel(Renderer& renderer, std::string text, float width, int size)
{
    while (!text.empty() && renderer.TextWidth(text, size) > width)
    {
        std::size_t cut = text.size() - 1;
        while (cut > 0 && (static_cast<unsigned char>(text[cut]) & 0xc0) == 0x80)
        {
            --cut;
        }
        text.resize(cut);
    }
    return text;
}

Point SkillEndpoint(const RandomLevelMap& map, Point origin, Point direction, float range,
                    bool checkClearance)
{
    Point last = origin;
    const int steps = std::max(1, static_cast<int>(std::ceil(range * 8)));
    for (int step = 1; step <= steps; ++step)
    {
        const float distance = range * (float(step) / steps);
        const Point next{origin.x + direction.x * distance, origin.y + direction.y * distance};
        const bool clear = checkClearance
                               ? map.CanStand(next.x, next.y)
                               : map.Walkable(static_cast<int>(std::floor(next.x)),
                                              static_cast<int>(std::floor(next.y)));
        if (!clear)
        {
            break;
        }
        last = next;
    }
    return last;
}

Vec3 AboveGround(Point point, float height)
{
    return {point.x, Terrain3D::Height(point.x, point.y) + height, point.y};
}

bool Aimed(Effect effect)
{
    return effect != Effect::Heal && effect != Effect::Ward && effect != Effect::Nova;
}

bool GroundTarget(Effect effect)
{
    return effect == Effect::Area || effect == Effect::Pulse || effect == Effect::Dash;
}

bool LineAttack(Effect effect)
{
    return effect == Effect::Bolt || effect == Effect::Pierce || effect == Effect::Chain ||
           effect == Effect::Volley || effect == Effect::Drain;
}

float DistanceSquared(Point a, Point b)
{
    const float x = a.x - b.x;
    const float y = a.y - b.y;
    return x * x + y * y;
}

Point Along(Point origin, Point direction, float amount)
{
    return {origin.x + direction.x * amount, origin.y + direction.y * amount};
}
} // namespace

bool LevelOne::SkillLearned(const std::string& id) const
{
    return learnedSkills.find(id) != learnedSkills.end();
}

int LevelOne::AvailableSkillPoints() const
{
    return std::max(0, (stats.level - 1) * 3 - static_cast<int>(learnedSkills.size()));
}

std::string LevelOne::SkillUnlockReason(int slot) const
{
    const auto& skill = content.playerSkills[slot];
    if (skill.id.empty())
    {
        return "빈 기술";
    }
    if (SkillLearned(skill.id))
    {
        return "배움 완료";
    }
    const int requiredLevel = 2 + (slot / LevelData::PlayerSkillsPerPage) * 2;
    if (stats.level < requiredLevel)
    {
        return "레벨 " + std::to_string(requiredLevel) + " 필요";
    }
    if (slot >= LevelData::PlayerSkillsPerPage)
    {
        const auto& parent = content.playerSkills[slot - LevelData::PlayerSkillsPerPage];
        const auto previous = learnedSkills.find(parent.id);
        if (previous == learnedSkills.end())
        {
            return "선행 " + parent.name;
        }
        if (previous->second < 3)
        {
            return "선행 숙련 " + std::to_string(previous->second) + "/3";
        }
    }
    return AvailableSkillPoints() > 0 ? "" : "기술 포인트 부족";
}

void LevelOne::LearnPlayerSkill(int slot)
{
    const auto reason = SkillUnlockReason(slot);
    if (!reason.empty())
    {
        Notify(reason);
        return;
    }
    const auto& skill = content.playerSkills[slot];
    learnedSkills.emplace(skill.id, 0);
    Profile::Event("player_skill_learned",
                   "skill=" + skill.id + " points_remaining=" +
                       std::to_string(AvailableSkillPoints()));
    Notify(skill.name + " 습득 · T로 기술 트리를 닫고 사용하세요.");
}

void LevelOne::ResetPlayerSkills()
{
    mana = static_cast<float>(content.maximumMana);
    skillCooldowns.fill(0);
    playerCast = {};
    wardTime = wardReduction = 0;
    skillPage = 0;
    skillTreeShown = false;
    skillPageCount = 1;
    for (int slot = 0; slot < LevelData::PlayerSkillSlots; ++slot)
    {
        if (!content.playerSkills[slot].id.empty())
        {
            skillPageCount = slot / LevelData::PlayerSkillsPerPage + 1;
        }
    }
}

void LevelOne::TryPlayerSkill(int slot)
{
    const auto& skill = content.playerSkills[slot];
    if (skill.id.empty() || playerCast.slot >= 0 || attackTime > 0 || evadeTime > 0)
    {
        return;
    }
    if (!SkillLearned(skill.id))
    {
        Notify("아직 배우지 않은 기술입니다. [T] 기술 트리에서 확인하세요.");
        return;
    }
    if (skillCooldowns[slot] > 0)
    {
        Notify(skill.name + " · 재사용 대기 중");
        return;
    }
    if (mana < skill.mana)
    {
        Notify(skill.name + " · 마력이 부족합니다.");
        return;
    }
    if (skill.effect == Effect::Heal && stats.health >= stats.MaximumHealth())
    {
        Notify("체력이 가득 차 있습니다.");
        return;
    }

    const Point origin{player.x, player.y};
    const Point direction{aimX, aimY};
    Point target = origin;
    if (Aimed(skill.effect))
    {
        target = skill.effect == Effect::Sweep
                     ? Along(origin, direction, skill.range)
                     : SkillEndpoint(map, origin, direction, skill.range,
                                     skill.effect == Effect::Dash);
        if (skill.effect != Effect::Sweep && DistanceSquared(target, origin) < .01f)
        {
            Notify("마법을 시전할 방향이 막혀 있습니다.");
            return;
        }
    }

    mana -= static_cast<float>(skill.mana);
    skillCooldowns[slot] = skill.cooldown;
    playerCast = {slot, origin, target, direction, skill.Duration(), false, keys['x']};
    playerVisualYaw = std::atan2(-direction.x, -direction.y);
    playerTransition = LocomotionTransition::None;
    playerWasMoving = false;
    attackChainTime = 0;
    Profile::Event("player_skill_started",
                   "skill=" + skill.id + " mana=" + std::to_string(static_cast<int>(mana)));
}

void LevelOne::UpdatePlayerSkills(float dt)
{
    if (content.maximumMana <= 0)
    {
        return;
    }
    mana = std::min(static_cast<float>(content.maximumMana), mana + content.manaRegeneration * dt);
    wardTime = std::max(0.f, wardTime - dt);
    for (auto& cooldown : skillCooldowns)
    {
        cooldown = std::max(0.f, cooldown - dt);
    }
    if (playerCast.slot < 0)
    {
        return;
    }

    const auto& skill = content.playerSkills[playerCast.slot];
    playerCast.remaining = std::max(0.f, playerCast.remaining - dt);
    if (playerCast.remaining <= skill.recovery)
    {
        const float after = 1.f - playerCast.remaining / skill.recovery;
        const int wanted = skill.effect == Effect::Pulse
                               ? 1 + std::min(skill.count - 1, int(after * skill.count))
                               : 1;
        while (playerCast.applications < wanted)
        {
            ++playerCast.applications;
            playerCast.resolved = true;
            ResolvePlayerSkill(skill);
        }
    }
    if (playerCast.remaining <= 0)
    {
        playerCast = {};
    }
}

void LevelOne::ResolvePlayerSkill(const PlayerSkillDefinition& skill)
{
    PROFILE_SCOPE(Combat);
    if (playerCast.applications == 1)
    {
        auto& mastery = learnedSkills.at(skill.id);
        mastery = std::min(1000000, mastery + 1);
        Profile::Event("player_skill_mastery",
                       "skill=" + skill.id + " uses=" + std::to_string(mastery));
    }
    if (skill.effect == Effect::Ward)
    {
        wardTime = skill.size;
        wardReduction = skill.power;
        Profile::Event("player_skill_resolved", "skill=" + skill.id + " ward=1");
        return;
    }
    if (skill.effect == Effect::Heal)
    {
        const int power = std::max(1, int(std::lround(stats.rules.healing * skill.power)));
        const int amount = std::min(stats.MaximumHealth() - stats.health, power);
        stats.health += amount;
        if (amount > 0)
        {
            SpawnNumber(player.x, player.y, .9f, "+" + std::to_string(amount) + " 회복", true);
        }
        Profile::Event("player_skill_resolved",
                       "skill=" + skill.id + " healing=" + std::to_string(amount));
        return;
    }

    const int power = std::max(1, int(std::lround(stats.Attack() * skill.power)));
    const Point origin = playerCast.origin;
    const Point direction = playerCast.direction;
    if (skill.effect == Effect::Dash)
    {
        const Point landing = playerCast.target;
        if (map.CanTravel(player.x, player.y, landing.x, landing.y))
        {
            player.SetPosition(landing.x, landing.y);
        }
        playerCast.target = {player.x, player.y};
    }

    struct Target
    {
        Point at;
        int index;
        bool citizen;
        bool struck = false;
    };
    std::vector<Target> targets;
    const float margin = skill.effect == Effect::Chain ? skill.count * skill.size
                                                       : skill.size;
    const float query = skill.range + margin + .4f;
    const auto add = [&](Point at, int index, bool citizen)
    {
        if (DistanceSquared(at, origin) <= query * query)
        {
            targets.push_back({at, index, citizen});
        }
    };
    if (playerCast.allowFriendly || society.HasConflict())
    {
        for (int i = 0; i < static_cast<int>(society.Npcs().size()); ++i)
        {
            const auto& npc = society.Npcs()[i];
            if (npc.Alive() && (playerCast.allowFriendly || society.IsHive(i)))
            {
                add({npc.x, npc.y}, i, true);
            }
        }
    }
    for (int i = 0; i < static_cast<int>(enemies.size()); ++i)
    {
        const auto& enemy = enemies[i];
        if (enemy.IsActive() && !enemy.dead)
        {
            add({enemy.x, enemy.y}, i, false);
        }
    }

    int hits = 0;
    int healthStolen = 0;
    auto damage = [&](Target& target)
    {
        float dealt = 0;
        if (target.citizen)
        {
            const float before = society.Npcs()[target.index].health;
            society.PlayerAttack(target.index, power, simulation);
            dealt = before - society.Npcs()[target.index].health;
        }
        else
        {
            auto& enemy = enemies[target.index];
            const int before = enemy.health;
            StrikeEnemy(enemy, power);
            dealt = static_cast<float>(before - enemy.health);
        }
        target.struck = true;
        ++hits;
        if (skill.effect == Effect::Drain)
        {
            healthStolen += std::max(0, int(dealt * .5f));
        }
    };
    const auto visible = [&](Point from, Point to)
    {
        return map.Visible(from.x, from.y, to.x, to.y);
    };
    if (LineAttack(skill.effect))
    {
        auto ray = [&](Point heading, float extent, float width, bool piercing)
        {
            Target* closest = nullptr;
            for (auto& target : targets)
            {
                const float dx = target.at.x - origin.x;
                const float dy = target.at.y - origin.y;
                const float depth = dx * heading.x + dy * heading.y;
                const float lateral = dx * heading.y - dy * heading.x;
                if (target.struck || depth < 0.f || depth > extent ||
                    std::abs(lateral) > width || !visible(origin, target.at))
                {
                    continue;
                }
                if (piercing)
                {
                    damage(target);
                }
                else
                {
                    closest = &target;
                    extent = depth;
                }
            }
            if (closest)
            {
                damage(*closest);
            }
            return closest;
        };
        if (skill.effect == Effect::Volley)
        {
            for (int i = 0; i < skill.count; ++i)
            {
                const float angle = skill.size * (2.f * i / (skill.count - 1) - 1.f);
                const float c = std::cos(angle);
                const float s = std::sin(angle);
                const Point heading{direction.x * c - direction.y * s,
                                    direction.x * s + direction.y * c};
                ray(heading, skill.range, .34f, false);
            }
        }
        else
        {
            const float extent = std::sqrt(DistanceSquared(origin, playerCast.target));
            const float width = skill.effect == Effect::Chain ? .65f : skill.size;
            Target* struck = ray(direction, extent, width, skill.effect == Effect::Pierce);
            if (struck)
            {
                playerCast.target = struck->at;
                if (skill.effect == Effect::Chain)
                {
                    playerCast.chain[playerCast.chainLength++] = struck->at;
                }
            }
            for (int jump = 1; struck && skill.effect == Effect::Chain && jump < skill.count;
                 ++jump)
            {
                Target* next = nullptr;
                float distance = skill.size * skill.size;
                for (auto& target : targets)
                {
                    const float candidate = DistanceSquared(struck->at, target.at);
                    if (!target.struck && candidate < distance && visible(struck->at, target.at))
                    {
                        next = &target;
                        distance = candidate;
                    }
                }
                if (next)
                {
                    damage(*next);
                    playerCast.chain[playerCast.chainLength++] = next->at;
                }
                struck = next;
            }
        }
    }
    else
    {
        const bool sweep = skill.effect == Effect::Sweep;
        const Point center = GroundTarget(skill.effect) ? playerCast.target : origin;
        const float radius = sweep ? skill.range : skill.size;
        const float facing = std::cos(skill.size);
        for (auto& target : targets)
        {
            const float distance = DistanceSquared(target.at, center);
            const float depth = (target.at.x - center.x) * direction.x +
                                (target.at.y - center.y) * direction.y;
            if (distance <= radius * radius &&
                (!sweep || depth >= std::sqrt(distance) * facing) && visible(center, target.at))
            {
                damage(target);
            }
        }
    }
    if (healthStolen > 0)
    {
        const int recovered = std::min(healthStolen, stats.MaximumHealth() - stats.health);
        stats.health += recovered;
        if (recovered > 0)
        {
            SpawnNumber(player.x, player.y, .85f, "+" + std::to_string(recovered) + " 흡수", true);
        }
    }
    Profile::Event("player_skill_resolved", "skill=" + skill.id + " hits=" + std::to_string(hits));
}

void LevelOne::DrawPlayerSkillEffect(Renderer& r)
{
    const auto& skill = content.playerSkills[playerCast.slot];
    const Point origin = playerCast.origin;
    const Point target = playerCast.target;
    const Point direction = playerCast.direction;
    const float elapsed = skill.Duration() - playerCast.remaining;
    const float charge = std::clamp(elapsed / skill.windup, 0.f, 1.f);
    const float impact = std::clamp((elapsed - skill.windup) / skill.recovery, 0.f, 1.f);
    const bool released = playerCast.resolved;
    if (const auto* visual = content.FindSkillVisual(skill.visual))
    {
        const float radius = skill.effect == Effect::Sweep ? skill.range
                             : skill.effect == Effect::Ward ? 1.4f
                             : skill.effect == Effect::Chain || skill.effect == Effect::Volley
                                 ? .55f
                                 : skill.size;
        if (!released && GroundTarget(skill.effect))
        {
            Color outline = skill.color;
            outline.a = .34f + .42f * charge;
            DrawGroundRing(r, target, skill.size, outline, 1.f, .05f);
        }
        DrawSkillVisual(r, *visual, origin, target, radius, released ? impact : charge, released,
                        skill.color);
        if (released && skill.effect == Effect::Chain)
        {
            Color arc = skill.color;
            arc.a = .72f * (1 - impact);
            const Vec3 view = camera3D.eye - camera3D.target;
            for (std::size_t i = 1; i < playerCast.chainLength; ++i)
            {
                const Vec3 from = AboveGround(playerCast.chain[i - 1], .94f);
                const Vec3 to = AboveGround(playerCast.chain[i], .94f);
                const Vec3 delta = to - from;
                const Vec3 cross = Cross(delta, view);
                if (Dot(cross, cross) < .00001f)
                {
                    continue;
                }
                const Vec3 side = Normalize(cross) * .48f;
                Mat4 bolt = Mat4::Translation(from + delta * .5f);
                bolt.m[0] = side.x;
                bolt.m[1] = side.y;
                bolt.m[2] = side.z;
                bolt.m[4] = delta.x * 1.12f;
                bolt.m[5] = delta.y * 1.12f;
                bolt.m[6] = delta.z * 1.12f;
                r.Effect3D(WorldEffect::Arc, bolt, arc, impact, 3);
            }
        }
        return;
    }
    const float yaw = std::atan2(-direction.x, -direction.y);
    Color light = skill.color;
    constexpr float pi = 3.1415927f;

    if (skill.effect == Effect::Sweep)
    {
        const float phase = released ? .45f + impact * .55f : charge * .45f;
        DrawAttackEffect(r, AboveGround(origin, 0), yaw, phase, skill.range, light, skill.size);
        return;
    }

    if (!released)
    {
        const Point hand{origin.x + direction.x * .45f, origin.y + direction.y * .45f};
        const Vec3 glow = AboveGround(hand, 1.05f);
        const float size = .32f + .42f * charge;
        light.a = .32f + charge * .55f;
        r.Effect3D(WorldEffect::Plume, ViewEffectQuad(glow, size, size), light, charge);
        if (skill.effect == Effect::Area)
        {
            DrawGroundRing(r, target, skill.size, light, 1, .06f);
            light.a *= .5f;
            DrawGroundRing(r, target, skill.size * .84f, light, charge, .035f);
        }
        return;
    }

    light.a = 1 - impact;
    if (skill.effect == Effect::Bolt)
    {
        const Vec3 start = AboveGround(origin, 1.17f);
        const Vec3 tip = AboveGround(target, .93f);
        const Vec3 delta = tip - start;
        const Vec3 right = Normalize(Cross(delta, camera3D.eye - camera3D.target)) * .36f;
        const Vec3 length = delta * 1.16f;
        Mat4 beam = Mat4::Translation(start + delta * .45f);
        beam.m[0] = right.x;
        beam.m[1] = right.y;
        beam.m[2] = right.z;
        beam.m[4] = length.x;
        beam.m[5] = length.y;
        beam.m[6] = length.z;
        r.Effect3D(WorldEffect::Spark, beam, light, impact);
        r.Effect3D(WorldEffect::Plume, ViewEffectQuad(tip, .86f, .65f), light, impact);
        return;
    }

    const Point center = skill.effect == Effect::Heal ? origin : target;
    DrawGroundRing(r, center, skill.size, light, impact, .11f);
    light.a *= .65f;
    const float spread = skill.size * (.36f + .39f * impact);
    for (int i = 0; i < 6; ++i)
    {
        const float angle = i * pi / 3 + impact;
        const Point point{center.x + std::cos(angle) * spread, center.y + std::sin(angle) * spread};
        const float rise = skill.effect == Effect::Heal ? .24f + .97f * impact
                                                       : .16f + .67f * std::sin(pi * impact);
        r.Effect3D(WorldEffect::Spark, ViewEffectQuad(AboveGround(point, rise), .16f, .61f),
                   light, impact);
    }
}

void LevelOne::DrawPlayerSkillHud(Renderer& r) const
{
    if (content.maximumMana <= 0 || r.Width() < 330 || r.Height() < 390)
    {
        return;
    }

    constexpr int perPage = LevelData::PlayerSkillsPerPage;
    const int first = skillPage * perPage;
    const float width = std::min(r.Width() - 36.f, float(perPage) * 143 + 12);
    const float top = r.Height() - 137.f;
    const float left = (r.Width() - width) * .5f;
    if (skillTreeShown)
    {
        r.Panel(left, top - 48, width, 44);
        r.Text(left + 8, top - 31, "기술 트리 · 남은 포인트 " +
                   std::to_string(AvailableSkillPoints()) + " · 1~6 습득 · T 닫기",
               Color(.96f, .81f, .53f), 13);
        r.Text(left + 8, top - 13, "각 열은 성장 가지 · 다음 단계는 선행 기술 3회 사용 · 습득 비용 1",
               Color(.77f, .80f, .80f), 12);
    }
    const float step = (width - 14) / perPage;
    const Color ink(.94f, .92f, .86f), muted(.72f, .75f, .73f), blue(.52f, .70f, 1.f);
    r.Panel(left, top, width, 81);
    const std::string label = "마력 " + std::to_string(static_cast<int>(mana)) + " / " +
                              std::to_string(content.maximumMana);
    r.Text(left + 8, top + 20, label, blue, 13);
    const std::string page = "[T] 트리 · [ ] 기술 " + std::to_string(skillPage + 1) + " / " +
                             std::to_string(skillPageCount);
    const float pageX = left + width - 10.f - r.TextWidth(page, 13);
    r.Text(pageX, top + 20, page, muted, 13);
    const float barX = left + 20 + r.TextWidth(label, 13);
    const float barWidth = std::max(0.f, pageX - 10 - barX);
    r.Rect(barX, top + 12, barWidth, 5, Color(.13f, .17f, .26f));
    if (content.maximumMana > 0)
    {
        r.Rect(barX, top + 12, barWidth * mana / content.maximumMana, 5, blue);
    }
    float x = left + 7;
    for (int local = 0; local < perPage; ++local)
    {
        const int slot = first + local;
        const auto& skill = content.playerSkills[slot];
        if (skill.id.empty())
        {
            x += step;
            continue;
        }
        const float cooldown = skillCooldowns[slot];
        const bool casting = playerCast.slot == slot;
        const bool learned = SkillLearned(skill.id);
        const bool ready = learned && cooldown <= 0 && mana >= skill.mana;
        const Color availability = casting || ready ? ink : muted;
        const Color accent = casting ? Color(.9f, .74f, .45f)
                            : skill.mana > 0 ? blue
                                             : Color(.83f, .63f, .44f);
        r.Rect(x, top + 30, step - 4, 42, Color(.085f, .10f, .12f));
        r.Rect(x, top + 30, 2, 42, accent);
        const std::string key = std::to_string(local + 1);
        const std::string title = key + " " + skill.name;
        r.Text(x + 5, top + 46, FitSkillLabel(r, title, step - 10, 13), availability, 13);
        const std::string unlock = SkillUnlockReason(slot);
        std::string state = !learned ? "미습득 · T 확인"
                            : casting ? "시전 중"
                            : cooldown > 0 ? std::to_string(int(std::ceil(cooldown))) + "초"
                            : !ready ? "마력 부족"
                            : skill.mana != 0 ? "MP " + std::to_string(skill.mana) : "사용 가능";
        if (skillTreeShown)
        {
            state = learned ? "숙련 " + std::to_string(learnedSkills.at(skill.id)) + "회"
                            : unlock.empty() ? "1 포인트로 배우기" : unlock;
        }
        r.Text(x + 5, top + 64, FitSkillLabel(r, state, step - 10, 12), availability, 12);
        x += step;
    }
}
