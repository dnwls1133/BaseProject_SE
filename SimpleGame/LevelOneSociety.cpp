#include "stdafx.h"
#include "LevelOne.h"
#include "ContentData.h"
#include <algorithm>
#include <cmath>

namespace
{
std::vector<std::string> WrapJournal(Renderer& renderer, const std::vector<std::string>& input,
                                     float width, int size = 18)
{
    std::vector<std::string> output;
    for (const auto& text : input)
    {
        std::string line;
        float advance = 0;
        for (std::size_t at = 0; at < text.size();)
        {
            const auto lead = static_cast<unsigned char>(text[at]);
            const std::size_t bytes =
                std::min(text.size() - at, static_cast<std::size_t>(lead < 128   ? 1
                                                                    : lead < 224 ? 2
                                                                    : lead < 240 ? 3
                                                                                 : 4));
            const float next = renderer.TextWidth(text.substr(at, bytes), size) - 4;
            if (advance + next > width && !line.empty())
            {
                output.push_back(line);
                line.clear();
                advance = 0;
            }
            line.append(text, at, bytes);
            at += bytes;
            advance += next;
        }
        output.push_back(line);
    }
    return output;
}
} // namespace

int LevelOne::CitizenModel(const WorldSociety::Npc& npc) const
{
    if (society.Factions()[npc.faction].id == "hive")
    {
        const char* model = npc.role == "leader"   ? "ResourceHiveLord"
                            : npc.combatClass == 4 ? "ResourceHound"
                            : npc.combatClass == 5 ? "ResourceSpitter"
                            : npc.combatClass == 7 ? "ResourceSeeder"
                                                   : "Brute";
        return meshCache3D.Find(model);
    }
    const char* model =
        npc.role == "guard" || npc.role == "leader" ? "ResourceWarden"
        : npc.role == "healer"                      ? "ResourceHealer"
        : society.IsCourier(int(&npc - society.Npcs().data())) || npc.role == "merchant"
            ? "ResourceMerchant"
        : npc.role == "scholar" ? "ResourceScholar"
                                : "ResourceCivilian";
    return meshCache3D.Find(model);
}

void LevelOne::CreateCitizens()
{
    activityPlaces.clear();
    for (std::size_t i = 0; i < society.LifePlaces().size(); ++i)
    {
        const auto& place = society.LifePlaces()[i];
        const int model = meshCache3D.Find(place.model);
        ContentData::Require(model >= 0, "unknown activity 3D model: " + place.model);
        activityPlaces.emplace_back(this, i, model);
        activityPlaces.back().SetPosition(place.position.x, place.position.y);
        Vec3 minimum, maximum;
        meshCache3D.Bounds(model, minimum, maximum);
        if (place.kind == "rest")
        {
            minimum = minimum - Vec3{5, 0, 5};
            maximum = maximum + Vec3{5, 0, 5};
        }
        activityPlaces.back().bounds3DMin = minimum;
        activityPlaces.back().bounds3DMax = maximum;
    }
    citizens.clear();
    citizens.reserve(society.Npcs().size());
    for (std::size_t i = 0; i < society.Npcs().size(); ++i)
    {
        citizens.emplace_back(this, i);
        citizens.back().SetPosition(society.Npcs()[i].x, society.Npcs()[i].y);
        auto& citizen = citizens.back();
        meshCache3D.Bounds(CitizenModel(society.Npcs()[i]), citizen.modelBoundsMin,
                           citizen.modelBoundsMax);
        citizen.bounds3DMin = citizen.modelBoundsMin;
        citizen.bounds3DMax = citizen.modelBoundsMax;
    }
}

void LevelOne::UpdateCitizen(Citizen& citizen, float dt)
{
    society.TickActor(citizen.index, dt, simulation, map, {player.x, player.y},
                      [this](WorldSociety::Npc& npc, float step)
                      {
                          return UpdateCitizenWildlife(npc, step);
                      });
    const auto& npc = society.Npcs()[citizen.index];
    citizen.SetPosition(npc.x, npc.y);
    citizen.bounds3DMin = citizen.modelBoundsMin;
    citizen.bounds3DMax = citizen.modelBoundsMax;
    if (npc.Alive() && npc.ShowingSkill())
    {
        const auto footprint = society.ConflictFootprint(npc);
        const auto* spell = society.NpcMagic(npc.attackPattern);
        const float visualPad = spell && spell->visual > 0 ? footprint.radius * 2.5f : 0.f;
        const float originReach =
            visualPad + (footprint.IsDirectional() ? footprint.range + footprint.radius : .8f);
        const float targetReach =
            visualPad + (footprint.IsDirectional() ? .5f : footprint.radius + .5f);
        citizen.bounds3DMin.x = std::min({citizen.bounds3DMin.x,
                                         footprint.origin.x - npc.x - originReach,
                                         footprint.center.x - npc.x - targetReach});
        citizen.bounds3DMin.y = std::min(citizen.bounds3DMin.y, -2.f - visualPad);
        citizen.bounds3DMin.z = std::min({citizen.bounds3DMin.z,
                                         footprint.origin.y - npc.y - originReach,
                                         footprint.center.y - npc.y - targetReach});
        citizen.bounds3DMax.x = std::max({citizen.bounds3DMax.x,
                                         footprint.origin.x - npc.x + originReach,
                                         footprint.center.x - npc.x + targetReach});
        citizen.bounds3DMax.y = std::max(citizen.bounds3DMax.y, 4.f + visualPad);
        citizen.bounds3DMax.z = std::max({citizen.bounds3DMax.z,
                                         footprint.origin.y - npc.y + originReach,
                                         footprint.center.y - npc.y + targetReach});
    }
    if (!npc.Alive() && npc.collapse >= 1)
    {
        citizen.SetRenderPasses(ActorPassBit(ActorPass::Ground));
        citizen.SetTickEnabled(false);
    }
}

void LevelOne::DrawCitizenSkill(Renderer& r, const WorldSociety::Npc& npc) const
{
    constexpr float pi = 3.1415927f;
    const int pattern = npc.attackPattern;
    const auto* spell = society.NpcMagic(pattern);
    if (!spell && (pattern < 1 || pattern > 7))
    {
        return;
    }
    const auto area = society.ConflictFootprint(npc);
    const Color colors[] = {
        Color(0, 0, 0),         Color(1.27f, .87f, .40f), Color(.53f, .92f, 1.35f),
        Color(1.55f, .42f, .09f), Color(.90f, 1.19f, .39f), Color(.43f, 1.38f, .28f),
        Color(1.39f, .24f, .20f), Color(1.12f, .40f, 1.40f)
    };
    Color glow = spell ? spell->spellColor : colors[pattern];
    const float accent = npc.signatureStyle - .5f;
    glow.r *= 1 + accent * .24f;
    glow.b *= 1 - accent * .24f;
    const bool windingUp = npc.windup > 0;
    const float progress = windingUp ? std::clamp(1 - npc.windup / npc.attackDuration, 0.f, 1.f)
                                     : 1.f;
    const float remaining = std::clamp(npc.effectTime / WorldSociety::Npc::AttackEffectSeconds,
                                       0.f, 1.f);
    const float impact = 1 - remaining;
    auto atHeight = [](Point point, float lift)
    {
        return Vec3{point.x, Terrain3D::Height(point.x, point.y) + lift, point.y};
    };
    auto sprite = [&](WorldEffect kind, Vec3 point, float width, float height, float alpha,
                      float phase = 0.f, float roll = 0.f)
    {
        Color tint = glow;
        tint.a = alpha;
        r.Effect3D(kind, ViewEffectQuad(point, width, height, roll), tint, phase);
    };
    auto ring = [&](Point center, float radius, float alpha, float phase, float width)
    {
        Color tint = glow;
        tint.a = alpha;
        DrawGroundRing(r, center, radius, tint, phase, width);
    };
    auto orbit = [](Point center, float radius, float angle)
    {
        return Point{center.x + std::cos(angle) * radius, center.y + std::sin(angle) * radius};
    };

    const auto* visual = spell ? content.FindSkillVisual(spell->visual) : nullptr;
    if (windingUp && area.IsDirectional())
    {
        // Sample the same side limits used for damage, including the far cap.
        constexpr int samples = 8;
        const float strength = .43f + .47f * progress;
        for (int i = 0; i < samples; ++i)
        {
            const float depth = area.rear + (area.range - area.rear) * float(i) / (samples - 1);
            const float width = area.HalfWidthAt(depth);
            sprite(WorldEffect::Spark, atHeight(area.ToWorld(depth, width), .075f), .18f, .22f,
                   strength);
            if (width > .01f)
            {
                sprite(WorldEffect::Spark, atHeight(area.ToWorld(depth, -width), .075f), .18f,
                       .22f, strength);
            }
        }
        sprite(WorldEffect::Spark, atHeight(area.ToWorld(area.rear, 0), .075f), .18f, .22f,
               strength);
        if (area.shape == WorldSociety::AttackShape::Line)
        {
            sprite(WorldEffect::Spark, atHeight(area.ToWorld(area.range, 0), .075f), .18f, .22f,
                   strength);
        }
    }
    else if (windingUp && (!spell || visual))
    {
        ring(area.center, area.radius, .57f + .35f * progress, 1, .066f);
    }

    if (visual)
    {
        DrawSkillVisual(r, *visual, area.origin, area.center, area.radius,
                        windingUp ? progress : impact, !windingUp, glow);
        return;
    }
    if (!windingUp && (spell || pattern == 3 || pattern >= 5))
    {
        const float energy = remaining * remaining * 1.05f;
        r.EffectLight3D(atHeight(area.center, .7f),
                        Color(glow.r * energy, glow.g * energy, glow.b * energy),
                        std::clamp(area.radius * 1.8f, 2.2f, 6.f));
    }
    if (spell)
    {
        if (windingUp)
        {
            if (!area.IsDirectional())
            {
                ring(area.center, area.radius, .53f + .37f * progress, 1, .075f);
                ring(area.center, area.radius * .53f, .36f + .40f * progress, 1, .056f);
            }
            for (int i = 0; i < 4; ++i)
            {
                const float angle = npc.yaw + progress * pi * .6f + i * pi * .5f;
                const Point mark = orbit(area.center, area.radius * .73f, angle);
                sprite(WorldEffect::Spark, atHeight(mark, .14f), .18f, .33f,
                       .57f + .39f * progress, progress, angle);
            }
            sprite(WorldEffect::Plume, atHeight(area.ToWorld(.36f, .23f), 1),
                   .37f + .24f * progress, .48f + .37f * progress, .76f, progress);
        }
        else
        {
            if (!area.IsDirectional())
            {
                ring(area.center, area.radius, remaining, impact, .12f);
            }
            sprite(WorldEffect::Plume, atHeight(area.center, .72f + .36f * impact),
                   area.radius * 1.24f, 1.83f, remaining, impact);
            for (int i = 0; i < 6; ++i)
            {
                const float angle = npc.yaw + i * pi / 3;
                const float spread = area.radius * (.22f + .59f * impact);
                const Point shard = orbit(area.center, spread, angle);
                sprite(WorldEffect::Spark, atHeight(shard, .27f + 1.2f * impact), .20f,
                       .78f, remaining, impact, std::cos(angle) * .62f);
            }
        }
        return;
    }

    switch (pattern)
    {
    case 1:
    {
        const float yaw = std::atan2(-area.forward.x, -area.forward.y);
        const bool reverse = npc.signatureStyle < .5f;
        const float width = 2 * area.range / .80f;
        glow.a = windingUp ? std::clamp((progress - .54f) * 1.55f, 0.f, .69f) : remaining;
        const Mat4 sweep = Mat4::Translation(atHeight(area.origin, .84f)) *
                           Mat4::Rotation({0, 1, 0}, yaw + pi) *
                           Mat4::Rotation({0, 0, 1}, reverse ? -.17f : .17f) *
                           Mat4::Rotation({1, 0, 0}, pi * .5f) * Mat4::Scale({width, width, 1});
        const float phase = windingUp ? progress * .22f : .22f + .78f * std::min(1.f, impact * 3);
        r.Effect3D(WorldEffect::Sweep, sweep, glow, phase, reverse ? -.80f : .80f);
        break;
    }
    case 2:
    {
        const float depth = windingUp ? area.range * progress * .86f : area.range;
        const float yaw = std::atan2(-area.forward.x, -area.forward.y);
        if (depth > .15f)
        {
            const Mat4 thrust = Mat4::Translation(atHeight(area.ToWorld(depth * .5f, 0), .78f)) *
                                Mat4::Rotation({0, 1, 0}, yaw + pi) *
                                Mat4::Rotation({1, 0, 0}, pi * .5f) *
                                Mat4::Scale({area.radius * 1.13f, depth * 1.22f, 1});
            glow.a = windingUp ? .38f * progress : remaining;
            r.Effect3D(WorldEffect::Spark, thrust, glow, windingUp ? .2f : impact);
        }
        sprite(WorldEffect::Spark, atHeight(area.ToWorld(depth, 0), .8f), .34f, .69f,
               windingUp ? .45f + .3f * progress : remaining, 0, .39f);
        break;
    }
    case 3:
    {
        if (windingUp)
        {
            const Point ignition = area.ToWorld(.37f, .22f);
            sprite(WorldEffect::Plume, atHeight(ignition, .95f), .58f + .40f * progress,
                   .49f + .86f * progress, .50f + .37f * progress, progress, -.23f);
        }
        else
        {
            for (int i = 1; i <= 6; ++i)
            {
                const float depth = area.range * (float(i) / 7);
                const float width = area.HalfWidthAt(depth);
                const float side = (i % 2 == 0 ? -.36f : .36f) + accent * .2f;
                const Point flame = area.ToWorld(depth, side * width);
                const Vec3 fire = atHeight(flame, .36f + .53f * impact);
                const float strength = remaining * (.69f + .24f * std::sin(time * 24 + i));
                sprite(WorldEffect::Plume, fire, width * .98f, 1.12f, strength, impact, -.24f);
                sprite(WorldEffect::Spark, fire, .24f, .96f, strength, impact, -.37f);
            }
        }
        break;
    }
    case 4:
    {
        if (windingUp)
        {
            const float travel = std::clamp((progress - .6f) / .4f, 0.f, 1.f);
            const Point current{npc.x, npc.y};
            const float jumpHeight = .40f + 1.06f * std::sin(travel * pi);
            for (int i = 0; i < 3; ++i)
            {
                const float trail = float(i) * .30f;
                const Point point{current.x - area.forward.x * trail,
                                  current.y - area.forward.y * trail};
                sprite(WorldEffect::Spark, atHeight(point, jumpHeight - trail * .44f), .22f, .64f,
                       (.41f + .40f * progress) / (1 + i), travel, -.76f);
            }
        }
        else
        {
            const Point landing{npc.x, npc.y};
            const float radius = area.landed ? area.radius : .46f;
            ring(area.landed ? area.center : landing, radius, remaining, impact, .12f);
            for (int i = 0; i < 5; ++i)
            {
                const float angle = npc.yaw + i * 1.26f;
                const Point dust = orbit(landing, radius * (.22f + .55f * impact), angle);
                sprite(WorldEffect::Plume, atHeight(dust, .22f + .38f * impact), .79f, .59f,
                       remaining * .74f, impact);
            }
        }
        break;
    }
    case 5:
    case 7:
    {
        const bool cyst = pattern == 7;
        if (windingUp)
        {
            const float release = cyst ? .47f : .61f;
            const float flight = std::clamp((progress - release) / (1 - release), 0.f, 1.f);
            const Point shot{area.origin.x + (area.center.x - area.origin.x) * flight,
                             area.origin.y + (area.center.y - area.origin.y) * flight};
            const float loft = .79f * (1 - flight) + std::sin(flight * pi) * (cyst ? 2.f : .86f);
            const float charge = .52f + .48f * std::min(1.f, progress / release);
            const float bulb = (cyst ? 1.04f : .54f) * charge;
            sprite(WorldEffect::Plume, atHeight(shot, loft), bulb, bulb, .73f * charge, flight);
            for (int i = 0; i < 3; ++i)
            {
                const float angle = npc.yaw + flight * 7 + i * 2.1f;
                const float lag = std::min(flight * area.range, (i + 1) * .29f);
                const Point speck = cyst ? orbit(shot, bulb * .43f, angle)
                                         : Point{shot.x - area.forward.x * lag,
                                                 shot.y - area.forward.y * lag};
                sprite(WorldEffect::Spark, atHeight(speck, loft + .12f * std::sin(angle)), .16f,
                       cyst ? .31f : .51f, charge * (.88f - i * .17f), flight, -.47f);
            }
        }
        else
        {
            ring(area.center, area.radius, remaining, impact, cyst ? .14f : .071f);
            if (cyst)
            {
                sprite(WorldEffect::Plume, atHeight(area.center, .38f + impact * .78f), .70f,
                       .58f, remaining * .53f, impact);
            }
            for (int i = 0; i < 6; ++i)
            {
                const float angle = npc.yaw + i * pi / 3 + accent;
                const float radius = area.radius * (cyst ? .26f + .39f * impact
                                                         : .14f + .74f * impact);
                const float lift = cyst ? .33f + impact * .47f
                                        : .14f + .70f * std::sin(impact * pi);
                const Point spark = orbit(area.center, radius, angle);
                sprite(WorldEffect::Spark, atHeight(spark, lift), cyst ? .14f : .12f,
                       cyst ? .62f : .37f, remaining, impact, std::cos(angle) * .57f);
            }
        }
        break;
    }
    case 6:
    {
        if (windingUp)
        {
            ring(area.center, area.radius * (1 - .65f * progress), .72f * progress, 1, .09f);
            sprite(WorldEffect::Spark, atHeight(area.origin, 1.10f + .31f * progress), .26f,
                   .50f + .47f * progress, progress, 0, -.45f);
        }
        else
        {
            ring(area.center, area.radius, remaining, impact, .145f);
            ring(area.center, area.radius * .65f, remaining * .62f, impact, .095f);
            for (int i = 0; i < 8; ++i)
            {
                const float angle = npc.yaw + i * pi / 4;
                const float radius = area.radius * (.26f + .58f * impact);
                const Point spike = orbit(area.center, radius, angle);
                const float height = .26f + .70f * std::sin(impact * pi);
                sprite(WorldEffect::Spark, atHeight(spike, height), .21f, 1.16f, remaining, impact,
                       std::cos(angle) * .28f);
            }
        }
        break;
    }
    }
}

void LevelOne::DrawCitizen(Renderer& r, const Citizen& citizen, ActorPass pass)
{
    const auto& npc = society.Npcs()[citizen.index];
    const auto& faction = society.Factions()[npc.faction];
    Point p = Project(npc.x, npc.y, 0, r);
    if (pass == ActorPass::Shadow)
    {
        return;
    }
    if (pass == ActorPass::World || pass == ActorPass::Ground)
    {
        Pose3D pose;
        pose.phase = npc.phase;
        pose.movement = npc.movement;
        pose.speed = npc.speed * npc.movement;
        pose.distance = npc.phase / 5;
        pose.time = time + static_cast<float>(citizen.index) * .73f;
        pose.flash = npc.flash * 3;
        pose.collapse = npc.collapse;
        const bool usesConflictAttack = npc.ShowingSkill();
        const float windupDuration = usesConflictAttack ? npc.attackDuration
                                                        : society.AttackWindupDuration();
        pose.attack =
            npc.windup > 0 ? .01f + .44f * (1 - std::min(1.f, npc.windup / windupDuration))
            : npc.strikeTime > 0 ? .45f + .55f * (1 - npc.strikeTime / .3f)
                                 : 0;
        pose.attackStyle = usesConflictAttack ? npc.attackPattern : 0;
        pose.activity = society.LifeActivity(static_cast<int>(citizen.index));
        const auto* order = society.ActiveEconomyOrder(static_cast<int>(citizen.index));
        const auto* life = society.HasLife() ? &society.LifeStates()[citizen.index] : nullptr;
        const bool hasCargo = npc.Alive() &&
                              (society.StoryCargo(static_cast<int>(citizen.index)) > 0 ||
                               (life && life->cargo > 0));
        float cargoLift = 1;
        const bool handingOff = order && life && life->progress > 0 &&
                                life->plan.stage == WorldSociety::PlanStage::Working &&
                                npc.action != WorldSociety::Action::Flee;
        if (npc.Alive() && pose.attack <= 0 && pose.flash <= .01f)
        {
            if (handingOff)
            {
                pose.actionPhase = std::clamp(life->progress / EconomyOrder::HandoffSeconds,
                                              0.f, 1.f);
                pose.actionClip = order->stage == 1 ? "CarryLift" : "CarrySetDown";
                if (order->stage >= 2)
                {
                    const float descent =
                        std::clamp((pose.actionPhase - .10f) / .78f, 0.f, 1.f);
                    cargoLift = 1 - descent * descent * (3 - 2 * descent);
                }
            }
            else if (hasCargo)
            {
                pose.actionClip = npc.movement > .02f ? "CarryWalk" : "CarryIdle";
                pose.actionPhase = -1;
            }
            else if (life && npc.movement < .04f && !society.IsHive(int(citizen.index)) &&
                     (pose.activity == 1 ||
                      (pose.activity != 0 && life->task == WorldSociety::LifeTask::Meet) ||
                      (life->task == WorldSociety::LifeTask::Patrol && npc.wildTarget < 0 &&
                       npc.action != WorldSociety::Action::Combat &&
                       npc.action != WorldSociety::Action::Flee)))
            {
                pose.actionClip = "Duty";
                pose.actionPhase = -1;
            }
        }
        Vec3 position{npc.x, Terrain3D::Height(npc.x, npc.y), npc.y};
        meshCache3D.Draw(r, CitizenModel(npc), position, npc.yaw, .94f, pose);
        if (!society.IsHive(int(citizen.index)))
        {
            meshCache3D.Draw(r, static_cast<int>(faction.emblem), position, npc.yaw, .94f, pose);
        }
        if (usesConflictAttack && npc.Alive())
        {
            DrawCitizenSkill(r, npc);
        }
        if (npc.Alive() && pose.attack > 0 && !usesConflictAttack)
        {
            DrawAttackEffect(r, position, npc.yaw, pose.attack, society.CombatRange(),
                             faction.color);
        }
        if (hasCargo)
        {
            const int good = order ? order->good : 0;
            const Color goods[] = {Color(.57f, .43f, .22f), Color(.62f, .18f, .23f),
                                   Color(.32f, .40f, .44f)};
            const Color cargoColor = order && order->stage == 3 ? Color(.86f, .57f, .25f)
                                                                : goods[good];
            constexpr float scale = .94f * 1.15f;
            const float distance = (.50f - .02f * cargoLift) * scale;
            const float bottom = (.57f + .42f * cargoLift) * scale - .16f;
            meshCache3D.Draw(r, meshCache3D.Find("ResourceCrate"),
                             {npc.x - std::sin(npc.yaw) * distance, position.y + bottom,
                              npc.y - std::cos(npc.yaw) * distance},
                             npc.yaw, .65f, {}, cargoColor);
        }
    }
    else if (pass == ActorPass::Overlay && npc.Alive())
    {
        const float distance = std::hypot(npc.x - player.x, npc.y - player.y);
        const bool selected = int(citizen.index) == talkingNpc;
        const bool fighting = npc.action == WorldSociety::Action::Combat || npc.wildTarget >= 0;
        const bool focused = int(citizen.index) == focusedNpc && talkingNpc < 0 && !journalOpen;
        const bool showing = npc.ShowingSkill();
        const bool showingMagic = showing && society.NpcMagic(npc.attackPattern);
        if (focused && !fighting && !paused && !statPanel)
        {
            if (const auto* order = society.ActiveEconomyOrder(int(citizen.index)))
            {
                const auto& life = society.LifeStates()[citizen.index];
                const bool waiting = life.plan.stage == WorldSociety::PlanStage::Waiting;
                const bool working = life.plan.stage == WorldSociety::PlanStage::Working;
                const char* stage = "화물 반송";
                if (order->stage == 2)
                {
                    stage = waiting ? "시장 인계 대기" : working ? "시장에 납품 중" : "화물 운송";
                }
                else if (order->stage == 1)
                {
                    stage = waiting ? "창고 인계 대기" : working ? "창고에서 적재 중" : "창고로 이동";
                }
                const std::string label =
                    std::string(stage) + " · " + WorldSociety::EconomyGoodName(order->good);
                const float width = r.TextWidth(label, 14);
                r.Rect(p.x - width * .5f - 6, p.y + 33, width + 12, 24,
                       Color(.035f, .04f, .045f, .93f));
                r.Text(p.x - width * .5f, p.y + 50, label, Color(.94f, .82f, .54f), 14);
            }
        }
        if (distance > 12 || (!selected && !focused && !fighting && !showingMagic))
        {
            return;
        }
        const float barY = Project(npc.x, npc.y, 90, r).y - 8;
        r.Rect(p.x - 25, barY, 50, 5, Color(.08f, .07f, .06f));
        r.Rect(p.x - 24, barY + 1, 48.f * npc.health / 100, 3, faction.color);
        if (focused || selected || showingMagic)
        {
            const std::string label = npc.name + " · " + society.CivicRankName(npc.socialRank) +
                                      " · " + npc.occupation;
            std::string skill;
            if (npc.signatureAttack > 0)
            {
                const int displayed = showing ? npc.attackPattern : npc.signatureAttack;
                skill = society.AttackPatternName(displayed);
                if (showing)
                {
                    skill += npc.windup > 0 ? (showingMagic ? " · 시전" : " · 준비") : " · 발동";
                }
                else
                {
                    skill = (society.NpcMagic(displayed) ? "대표 주문 " : "대표 기술 ") + skill;
                }
            }
            const float nameWidth = r.TextWidth(label, 17);
            const float skillWidth = skill.empty() ? 0 : r.TextWidth(skill, 14);
            const float width = std::max(nameWidth, skillWidth);
            const float extra = skill.empty() ? 0 : 19.f;
            r.Rect(p.x - width * .5f - 8, barY - 31 - extra, width + 16, 27 + extra,
                   Color(.035f, .04f, .045f, .93f));
            r.Text(p.x - nameWidth * .5f, barY - 10 - extra, label, Color(.94f, .9f, .78f), 17);
            if (!skill.empty())
            {
                r.Text(p.x - skillWidth * .5f, barY - 10, skill, Color(.92f, .73f, .44f), 14);
            }
            if (focused)
            {
                r.Text(p.x - 36, p.y + 28, "[F] 대화", Color(.96f, .86f, .6f), 17);
            }
        }
    }
}

void LevelOne::CloseConversation()
{
    society.EndConversation();
    talkingNpc = -1;
    pendingDialogueOption = 0;
    dialogueResponse.clear();
    dialogueChoices.clear();
    dialoguePage = dialogueTextPage = 0;
    ClearInput();
}

bool LevelOne::SocietyKey(unsigned char key)
{
    if (key == 'k' || key == 'l')
    {
        CloseConversation();
        if (key == 'k')
        {
            SaveWorld(true);
        }
        else
        {
            RestoreWorld(false);
        }
        return true;
    }
    if (talkingNpc >= 0 && (key == 'f' || key == '0' || key == 27))
    {
        CloseConversation();
        return true;
    }
    if (journalOpen && (key == 'j' || key == 27))
    {
        journalOpen = false;
        ClearInput();
        return true;
    }
    if (paused || statPanel || stats.health <= 0)
    {
        return false;
    }
    if (key == 'j')
    {
        CloseConversation();
        journalOpen = true;
        journalPage = 0;
        return true;
    }
    if (journalOpen)
    {
        if (key >= '1' && key <= '8')
        {
            journalTab = key - '1';
            journalPage = 0;
        }
        if (key == '[')
        {
            journalPage = std::max(0, journalPage - 1);
        }
        if (key == ']')
        {
            ++journalPage;
        }
        if (key == 'h')
        {
            society.ToggleQuestHold();
        }
        ClearInput();
        return true;
    }
    if (key == 'f')
    {
        float nearest = 3.5f;
        int target = -1;
        for (std::size_t i = 0; i < society.Npcs().size(); ++i)
        {
            const auto& npc = society.Npcs()[i];
            const float distance = std::hypot(npc.x - player.x, npc.y - player.y);
            if (npc.Alive() && distance < nearest && map.Visible(player.x, player.y, npc.x, npc.y))
            {
                target = int(i);
                nearest = distance;
            }
        }
        if (target >= 0 && society.BeginConversation(target))
        {
            talkingNpc = target;
            dialoguePage = dialogueTextPage = pendingDialogueOption = 0;
            dialogueResponse = society.Dialogue(target)[1];
            dialogueChoices = society.ConversationChoices(target);
            noticeTime = 0;
        }
        else
        {
            Notify(target < 0 ? "대화할 주민 가까이에서 F를 누르세요."
                              : "상대는 지금 전투나 다른 약속을 처리하고 있습니다.");
        }
        ClearInput();
        return true;
    }
    if (talkingNpc < 0)
    {
        return false;
    }
    if (!society.IsConversationActive(talkingNpc))
    {
        CloseConversation();
        return true;
    }
    if (key == 'u')
    {
        dialogueTextPage = std::max(0, dialogueTextPage - 1);
    }
    if (key == 'o')
    {
        ++dialogueTextPage;
    }
    if (!pendingDialogueOption)
    {
        if (key == '[')
        {
            dialoguePage = std::max(0, dialoguePage - 1);
        }
        if (key == ']')
        {
            dialoguePage = std::min(int((dialogueChoices.size() - 1) / 3), dialoguePage + 1);
        }
        if (key >= '1' && key <= '3')
        {
            const int choice = dialoguePage * 3 + key - '1';
            if (choice < int(dialogueChoices.size()))
            {
                const int option = dialogueChoices[choice].first;
                dialogueTextPage = 0;
                if (option == 7 || option == 13)
                {
                    dialogueResponse = society.Interact(talkingNpc, option, simulation, stats);
                }
                else
                {
                    const auto& npc = society.Npcs()[talkingNpc];
                    const bool refusedTrade =
                        option == 2 && (npc.food < 3 || npc.playerRelation[0] < -30);
                    pendingDialogueOption = refusedTrade ? 0 : option;
                    dialogueResponse = society.ConversationTerms(talkingNpc, option);
                    if (option == 2 && !refusedTrade && stats.fragments < 1)
                    {
                        pendingDialogueOption = 0;
                        dialogueResponse += " 하지만 지금은 파편이 부족합니다.";
                    }
                    if (option == 8 && stats.potions < 1)
                    {
                        pendingDialogueOption = 0;
                        dialogueResponse =
                            "치료하려면 회복약 1개가 필요합니다. 지금은 회복약이 없습니다.";
                    }
                }
            }
        }
    }
    else if (key == '1' || key == '2')
    {
        if (key == '1')
        {
            // Commit once. Interact rechecks inventory and the live world conditions.
            dialogueResponse =
                society.Interact(talkingNpc, pendingDialogueOption, simulation, stats);
        }
        else
        {
            dialogueResponse = "지금은 보류하겠습니다.";
        }
        pendingDialogueOption = 0;
        dialoguePage = dialogueTextPage = 0;
        dialogueChoices = society.ConversationChoices(talkingNpc);
    }
    ClearInput();
    return true;
}

void LevelOne::DrawSocietyUI(Renderer& r)
{
    if ((!journalOpen && talkingNpc < 0) || paused || statPanel || stats.health <= 0)
    {
        return;
    }
    const float width = std::min(820.f, r.Width() - 40.f);
    const float height = std::min(570.f, r.Height() - 60.f);
    const float x = (r.Width() - width) * .5f, y = (r.Height() - height) * .5f;
    const Color ink(.94f, .92f, .85f), gold(.92f, .77f, .49f);
    r.Rect(x - 2, y - 2, width + 4, height + 4, Color(.035f, .04f, .045f, .98f));
    r.Panel(x, y, width, height);
    if (talkingNpc >= 0)
    {
        const auto& npc = society.Npcs()[talkingNpc];
        const auto& faction = society.Factions()[npc.faction];
        r.Text(x + 24, y + 36,
               npc.name + " · " + society.CivicRankName(npc.socialRank) + " · " + npc.occupation,
               gold, 22);
        r.Text(x + 24, y + 64, "현재: " + society.LifeLabel(talkingNpc), ink, 17);
        auto lines = WrapJournal(r, {dialogueResponse}, width - 48);
        const int perPage = std::max(1, int((height - 290) / 28));
        const int pages = std::max(1, (int(lines.size()) + perPage - 1) / perPage);
        dialogueTextPage = std::clamp(dialogueTextPage, 0, pages - 1);
        for (int i = 0; i < perPage && dialogueTextPage * perPage + i < int(lines.size()); ++i)
        {
            r.Text(x + 24, y + 104 + i * 28.f, lines[dialogueTextPage * perPage + i], ink, 18);
        }
        if (pages > 1)
        {
            r.Text(x + 24, y + height - 202,
                   "U/O 대사 페이지 " + std::to_string(dialogueTextPage + 1) + "/" +
                       std::to_string(pages),
                   gold, 16);
        }
        const float optionsTop = y + height - 174;
        if (pendingDialogueOption)
        {
            r.Text(x + 24, optionsTop, "[1] 이 조건으로 진행한다", gold, 18);
            r.Text(x + 24, optionsTop + 42, "[2] 보류하고 다른 이야기를 한다", ink, 18);
        }
        else
        {
            for (int i = 0; i < 3 && dialoguePage * 3 + i < int(dialogueChoices.size()); ++i)
            {
                r.Text(x + 24, optionsTop + i * 42.f,
                       "[" + std::to_string(i + 1) + "] " +
                           dialogueChoices[dialoguePage * 3 + i].second,
                       ink, 18);
            }
        }
        r.Text(x + 24, y + height - 24,
               "F / Esc 닫기" +
                   std::string(!pendingDialogueOption && dialogueChoices.size() > 3
                                   ? " · [ / ] 다른 화제"
                                   : "") +
                   " · 세계는 계속 진행",
               gold, 16);
        return;
    }
    const std::string tabs = "[1] 세력 [2] 주민 [3] 요청 [4] 기록 [5] 서사 [6] 인물 [7] 생활 [8] 교역";
    r.WrappedText(x + 22, y + 35, width - 44, tabs, gold, 16);
    auto lines = WrapJournal(r, journalTab == 7 ? TradeJournal() : society.Journal(journalTab),
                             width - 48);
    const int perPage = std::max(1, int((height - 112) / 28));
    const int pages = std::max(1, (int(lines.size()) + perPage - 1) / perPage);
    journalPage = std::clamp(journalPage, 0, pages - 1);
    for (int i = 0; i < perPage && journalPage * perPage + i < int(lines.size()); ++i)
    {
        r.Text(x + 24, y + 76 + i * 28.f, lines[journalPage * perPage + i], ink, 18);
    }
    r.Text(x + 24, y + height - 24,
           "[ / ] " + std::to_string(journalPage + 1) + " / " + std::to_string(pages) +
               " · H 요청 보류/재개 · J 닫기",
           gold, 17);
}

std::vector<std::string> LevelOne::TradeJournal() const
{
    const auto& routes = society.EconomyTradeRelations();
    const auto& regions = society.Regions();
    const auto& npcs = society.Npcs();
    const auto& orders = society.EconomyOrders();
    std::vector<std::string> lines;
    if (routes.empty())
    {
        return {"방향별 반입 협정을 쓰는 거점이 없습니다."};
    }

    lines.emplace_back("교역 현황 · 공급처 → 구매처 · M 전체 지도의 주황 표시는 제한된 구매 거점");
    for (const auto& [route, relation] : routes)
    {
        const auto [source, buyer] = route;
        const bool open = society.EconomyTradeAllowed(source, buyer);
        lines.push_back(regions[source].name + " → " + regions[buyer].name +
                        (open ? " · 허용" : " · 제한"));
        if (relation.restricted)
        {
            const auto& review = relation.review;
            lines.push_back("원인 · " + relation.reason);
            if (review.envoy >= 0)
            {
                lines.push_back("다음 행동 · " + npcs[review.envoy].name +
                                (review.observedAt > 0 ? " 귀환 보고" : " 공급처 현장 재검"));
            }
            else
            {
                lines.emplace_back("다음 행동 · 대체 공급 또는 반입 재검 대기");
            }
        }
        else if (!open)
        {
            lines.emplace_back("교전 또는 거점 통제 상실 · 안전 회복 대기");
        }
        else if (relation.changeId > 0)
        {
            lines.push_back(relation.reason);
        }

        const auto matchesRoute = [&](const EconomyOrder& order)
        {
            return order.source == source && order.destination == buyer;
        };
        auto latest = std::find_if(orders.rbegin(), orders.rend(),
                                   [&](const EconomyOrder& order)
                                   {
                                       return matchesRoute(order) && order.stage < 4;
                                   });
        if (latest == orders.rend())
        {
            latest = std::find_if(orders.rbegin(), orders.rend(), matchesRoute);
        }
        if (latest != orders.rend())
        {
            const char* stages[] = {"수락 대기", "창고 인수", "시장 납품", "출발 창고 반송",
                                    "납품 완료", "종료"};
            std::string line = "주문 #" + std::to_string(latest->id) + " · " +
                               WorldSociety::EconomyGoodName(latest->good) + " · " +
                               stages[latest->stage];
            if (latest->carrier >= 0)
            {
                line += " · " + npcs[latest->carrier].name;
            }
            lines.push_back(line);
            if (!latest->outcome.empty())
            {
                lines.push_back(latest->outcome);
            }
        }
        else if (open)
        {
            lines.emplace_back("다음 행동 · 재고 부족 시 주문 게시");
        }
    }
    return lines;
}

void LevelOne::DrawActivityPlace(Renderer& r, const ActivityPlace& actor, ActorPass pass)
{
    const auto& place = society.LifePlaces()[actor.index];
    if (pass == ActorPass::World)
    {
        Pose3D pose;
        pose.time = time;
        const int copies = place.kind == "rest" ? place.capacity : 1;
        for (int i = 0; i < copies; ++i)
        {
            Point position{actor.x, actor.y};
            if (copies > 1 && i < int(place.slots.size()))
            {
                position = place.slots[i];
            }
            const float yaw = 0;
            meshCache3D.Draw(r, actor.model,
                             {position.x, Terrain3D::Height(position.x, position.y), position.y},
                             yaw, 1, pose);
        }
        if (society.HasEconomy() && (place.kind == "warehouse" || place.kind == "market"))
        {
            for (int good = 0; good < 3; ++good)
            {
                const int stacks = std::min(
                    4, int(std::ceil(society.EconomyStock(place.region, good, simulation) / 10)));
                const Color color = good == 1   ? Color(.62f, .18f, .23f)
                                    : good == 2 ? Color(.32f, .40f, .44f)
                                                : Color(.57f, .43f, .22f);
                for (int item = 0; item < stacks; ++item)
                {
                    const Vec3 position{actor.x + (good - 1) * .55f,
                                        Terrain3D::Height(actor.x, actor.y) + .2f + item * .23f,
                                        actor.y + .8f};
                    meshCache3D.Draw(r,
                                     meshCache3D.Find(good == 1   ? "Potion"
                                                      : good == 2 ? "ResourceBarrel"
                                                                  : "ResourceCrate"),
                                     position, 0, good == 1 ? .7f : .45f, {}, color);
                }
            }
        }
        if (place.kind == "clinic")
        {
            int bottles = std::min(4, static_cast<int>(place.medicine));
            for (int i = 0; i < bottles; ++i)
            {
                meshCache3D.Draw(r, static_cast<int>(ModelId::Potion),
                                 {actor.x + .5f, Terrain3D::Height(actor.x, actor.y) + .15f,
                                  actor.y - .45f + i * .3f},
                                 0, .65f);
            }
        }
    }
    else if (talkingNpc < 0 && !journalOpen &&
             std::hypot(actor.x - player.x, actor.y - player.y) < 2)
    {
        Point p = Project(actor.x, actor.y, 68, r);
        const float progress = society.EconomyProgress(int(actor.index));
        if (progress > 0)
        {
            r.Rect(p.x - 28, p.y + 7, 56, 5, Color(.08f, .07f, .06f));
            r.Rect(p.x - 28, p.y + 7, 56 * progress, 5, Color(.65f, .52f, .27f));
        }
        r.Text(p.x - r.TextWidth(place.name, 12) * .5f, p.y, place.name, Color(.72f, .67f, .48f),
               12);
    }
}
