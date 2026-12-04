#include "stdafx.h"
#include "SkillVisuals.h"
#include "ContentData.h"
#include "Terrain3D.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <map>
#include <string_view>
#include <utility>

namespace
{
using Form = SkillVisual::Form;
using Anchor = SkillVisual::Anchor;
using Layer = SkillVisual::Layer;
using Light = SkillVisual::Light;

constexpr float Pi = 3.14159265f;
constexpr float Tau = 2.f * Pi;
constexpr std::size_t MaxLayers = 8;
constexpr int MaxQuadsPerPhase = 48;
constexpr int MaxLightsPerPhase = 2;

constexpr std::array<std::string_view, 18> FormNames{
    "blade", "ring", "glyph", "beam", "chain", "fan", "volley", "comet", "pillar",
    "burst", "orbit", "gather", "rain", "shell", "cross", "cloud", "rift", "flash"};
constexpr std::array<std::string_view, 3> AnchorNames{"origin", "target", "path"};

template <typename Enum, std::size_t Count>
Enum ParseName(const std::string& name, const std::array<std::string_view, Count>& names)
{
    const auto match = std::find(names.begin(), names.end(), std::string_view(name));
    ContentData::Require(match != names.end(), "unknown skill effect value: " + name);
    return static_cast<Enum>(match - names.begin());
}

int QuadCount(const Layer& layer)
{
    switch (layer.form)
    {
    case Form::Glyph:
    case Form::Flash:
        return 1;
    case Form::Cross:
        return 2 * layer.count;
    default:
        return layer.count;
    }
}

Vec3 AtHeight(Vec3 ground, float lift)
{
    ground.y = Terrain3D::Height(ground.x, ground.z) + lift;
    return ground;
}

float SmoothUnit(float value)
{
    const float t = std::clamp(value, 0.f, 1.f);
    return t * t * (3.f - 2.f * t);
}

Mat4 Quad(Vec3 center, Vec3 right, Vec3 up)
{
    Mat4 transform = Mat4::Translation(center);
    transform.m[0] = right.x;
    transform.m[1] = right.y;
    transform.m[2] = right.z;
    transform.m[4] = up.x;
    transform.m[5] = up.y;
    transform.m[6] = up.z;
    return transform;
}

Mat4 GroundQuad(Vec3 center, Vec3 forward, float width, float length, float lift, float turn)
{
    forward = Mat4::Rotation({0, 1, 0}, turn).Transform(forward);
    Vec3 right{forward.z, 0, -forward.x};
    const float slopeX = Terrain3D::Height(center.x + .5f, center.z) -
                         Terrain3D::Height(center.x - .5f, center.z);
    const float slopeZ = Terrain3D::Height(center.x, center.z + .5f) -
                         Terrain3D::Height(center.x, center.z - .5f);
    right.y = right.x * slopeX + right.z * slopeZ;
    forward.y = forward.x * slopeX + forward.z * slopeZ;
    return Quad(AtHeight(center, lift), right * width, forward * length);
}

struct ViewAxes
{
    Vec3 normal, right, up;

    Mat4 Billboard(Vec3 center, float width, float height, float roll = 0.f) const
    {
        const float cosine = std::cos(roll);
        const float sine = std::sin(roll);
        return Quad(center, (right * cosine + up * sine) * width,
                    (up * cosine - right * sine) * height);
    }

    Mat4 Ribbon(Vec3 start, Vec3 end, float width) const
    {
        const Vec3 delta = end - start;
        const Vec3 lateral = Cross(delta, normal);
        const Vec3 axis = Dot(lateral, lateral) > .000001f ? Normalize(lateral) : right;
        return Quad(start + delta * .5f, axis * width, delta * 1.18f);
    }

    Mat4 Streak(Vec3 tip, Vec3 movement, float width, float length, float headOffset) const
    {
        const Vec3 direction = movement - normal * Dot(movement, normal);
        const float lengthSquared = Dot(direction, direction);
        const Vec3 axis = lengthSquared > .000001f ? Normalize(direction) : up;
        const float span = std::clamp(std::sqrt(lengthSquared) + length, length, length * 2.8f);
        return Quad(tip - axis * (span * headOffset), Cross(axis, normal) * width, axis * span);
    }
};

struct CastGeometry
{
    Vec3 origin, target, forward, side;
    ViewAxes view;
    float distance, radius;

    Vec3 Path(float depth, float lateral = 0.f) const
    {
        return origin + (target - origin) * depth + side * lateral;
    }

    Vec3 Center(Anchor anchor) const
    {
        switch (anchor)
        {
        case Anchor::Origin:
            return origin;
        case Anchor::Target:
            return target;
        case Anchor::Path:
            return Path(.5f);
        }
        return origin;
    }

    Vec3 Radial(Vec3 center, float angle, float reach) const
    {
        return center + (forward * std::cos(angle) + side * std::sin(angle)) * reach;
    }
};

// A layer and particle index seed stable offsets for the whole cast.
float Scatter(std::uint32_t seed, int index)
{
    std::uint32_t value = seed + static_cast<std::uint32_t>(index) * 0x9e3779b9u;
    value = (value ^ (value >> 16)) * 0x7feb352du;
    value = (value ^ (value >> 15)) * 0x846ca68bu;
    return static_cast<float>((value ^ (value >> 16)) >> 16) / 65535.f;
}

float ParticleAge(float phase, float lane, float variance, float stagger)
{
    const float birth = lane * stagger * (.55f + .45f * variance);
    return (phase - birth) / (1.f - birth);
}

void DrawLayer(Renderer& renderer, const Layer& layer, const CastGeometry& cast,
               std::uint32_t seed, float phase, Color tint)
{
    const Vec3 center = cast.Center(layer.anchor);
    const float span = cast.radius * layer.scale;
    const float width = layer.width;
    const float lift = layer.lift;
    const float turn = layer.turn;
    const float windup = .43f + .57f * phase;
    const float release = 1.f - phase * phase;
    const float initialFade = layer.start > 0.f ? std::min(1.f, phase * 8.f) : 1.f;
    tint.a *= layer.brightness * (layer.released ? release : windup) * initialFade;

    if (layer.form == Form::Glyph)
    {
        const float diameter = span * (layer.released ? 1.95f + .30f * phase : 2.15f);
        const Mat4 glyph = GroundQuad(center, cast.forward, diameter, diameter, .09f + lift,
                                      turn * (.3f + phase));
        renderer.Effect3D(WorldEffect::Sigil, glyph, tint, phase, float(layer.count));
        return;
    }
    if (layer.form == Form::Flash)
    {
        const float size = span * (.65f + 1.1f * phase);
        const Mat4 flash = cast.view.Billboard(AtHeight(center, lift), size, size * width, turn);
        renderer.Effect3D(WorldEffect::Flare, flash, tint, phase, float(layer.count));
        return;
    }

    for (int index = 0; index < layer.count; ++index)
    {
        const float lane = float(index) / float(layer.count);
        const float spread = layer.count > 1 ? float(index) / (layer.count - 1) * 2.f - 1.f : 0.f;
        const float offset = Scatter(seed, index * 3);
        const float angle = Tau * lane + turn * (.2f + phase);
        const float stagger = std::clamp(phase * 1.32f - lane * .32f, 0.f, 1.f);

        switch (layer.form)
        {
        case Form::Blade:
        {
            const float direction = layer.turn < 0.f ? -1.f : 1.f;
            const float diameter = span * (2.54f - lane * .43f);
            const float yaw = spread * turn * .64f + turn * .18f;
            const Vec3 forward = Mat4::Rotation({0, 1, 0}, yaw).Transform(cast.forward);
            const Vec3 lateral{forward.z, 0.f, -forward.x};
            const float tilt = lift * (.72f + .25f * spread);
            const Vec3 plane = forward * std::cos(tilt) + Vec3{0, std::sin(tilt), 0};
            const Vec3 position = AtHeight(center, .65f + lane * .46f);
            const float bladePhase = layer.released ? .46f + stagger * .54f : phase * .47f;
            renderer.Effect3D(WorldEffect::Sweep,
                              Quad(position, lateral * diameter, plane * diameter), tint,
                              bladePhase, direction * width);
            break;
        }
        case Form::Ring:
        {
            const float diameter = 2.28f * span * (1.f - lane * .5f);
            const float ringPhase = layer.released ? stagger : 1.f - phase * .33f;
            const Mat4 ring = GroundQuad(center, cast.forward, diameter, diameter,
                                         .073f + lift + lane * .13f, turn);
            renderer.Effect3D(WorldEffect::Ring, ring, tint, ringPhase, width);
            break;
        }
        case Form::Beam:
        case Form::Chain:
        {
            if (cast.distance <= .01f)
            {
                break;
            }
            const bool chain = layer.form == Form::Chain;
            const float from = chain ? lane : .045f;
            const float to = chain ? float(index + 1) / layer.count : 1.f;
            const float drift = turn * (.36f + span * .30f);
            const float sideStart = chain ? std::sin(from * Tau * 2.f) * drift : spread * drift;
            const float sideEnd = chain ? std::sin(to * Tau * 2.f) * drift :
                                          spread * drift * (layer.turn < 0 ? -.78f : 1.25f);
            const Vec3 start = AtHeight(cast.Path(from, sideStart), lift + .06f);
            const Vec3 end = AtHeight(cast.Path(to, sideEnd), lift);
            const bool reverse = chain && turn < 0.f;
            const Mat4 ribbon = cast.view.Ribbon(reverse ? end : start, reverse ? start : end,
                                                 width * std::max(.45f, span));
            renderer.Effect3D(chain ? WorldEffect::Arc : WorldEffect::Beam, ribbon, tint,
                              stagger, 3.f + std::abs(turn));
            break;
        }
        case Form::Volley:
        case Form::Comet:
        {
            const float age = ParticleAge(phase, lane, offset, .29f);
            if (cast.distance <= .01f || age < 0.f)
            {
                break;
            }

            const bool comet = layer.form == Form::Comet;
            const float speed = 1.09f + .17f * offset;
            const float to = std::min(1.f, .035f + age * speed);
            const float taper = 1.f - .55f * SmoothUnit((age - .64f) / .36f);
            const float tail = (comet ? .31f : .20f) * (.69f + .36f * offset) * taper;
            const float from = std::max(0.f, to - tail);
            const float drift = spread * turn * (.36f + span * .30f);
            const auto pointAt = [&](float depth)
            {
                const float arch = std::sin(Pi * depth);
                const float side = drift * (.68f * depth + .56f * arch);
                const float height = lift + (comet ? arch * (1.1f + .65f * offset) : .06f * arch);
                return AtHeight(cast.Path(depth, side), height);
            };
            const Vec3 tip = pointAt(to);
            const float thickness = width * std::max(.45f, span) * (.58f + .30f * offset) * taper;
            const float length = .10f + .53f * cast.distance * (to - from);
            const Mat4 ribbon = cast.view.Streak(tip, tip - pointAt(from), thickness, length, .24f);
            Color streak = tint;
            streak.a *= (.48f + .52f * SmoothUnit(age * 12.f)) * (.64f + .36f * taper);
            renderer.Effect3D(WorldEffect::Spark, ribbon, streak, age);
            break;
        }
        case Form::Fan:
        case Form::Cross:
        case Form::Rift:
        {
            const bool fan = layer.form == Form::Fan;
            const float age = ParticleAge(phase, lane, offset, .18f);
            if (fan && layer.released && age < 0.f)
            {
                break;
            }
            const int branches = layer.form == Form::Cross ? 2 : 1;
            for (int branch = 0; branch < branches; ++branch)
            {
                const float yaw = fan ? spread * turn : angle + branch * Pi * .5f;
                const bool traveling = fan && layer.released;
                const float travel = traveling ? .12f + .88f * SmoothUnit(age) :
                                                 .38f + .62f * stagger;
                const float reach = span * travel;
                const float trail = traveling ? std::min(reach, span * (.27f + .25f * offset)) :
                                                reach;
                const Vec3 forward = cast.forward * std::cos(yaw) + cast.side * std::sin(yaw);
                const float headOffset = traveling ? .24f : .5f;
                const Vec3 midpoint = fan ? center + forward * (reach - trail * headOffset) :
                                             center;
                const Mat4 line = GroundQuad(midpoint, forward, span * width,
                                             fan ? trail : 2.f * reach, .095f + lift, 0.f);
                const WorldEffect mask = layer.form == Form::Rift ? WorldEffect::Fault :
                                         fan ? WorldEffect::Spark : WorldEffect::Beam;
                renderer.Effect3D(mask, line, tint, stagger, 3.f + std::abs(turn));
            }
            break;
        }
        case Form::Pillar:
        {
            const float reach = layer.count == 1 ? 0.f : span * (.30f + .60f * offset);
            const Vec3 point = cast.Radial(center, angle + offset * .5f, reach);
            const float height = .36f + stagger * lift + offset * .24f;
            const float length = lift * (.42f + stagger * .67f);
            const Mat4 column = cast.view.Billboard(AtHeight(point, height), width * span,
                                                    std::max(.20f, length), spread * turn * .19f);
            renderer.Effect3D(WorldEffect::Arc, column, tint, stagger, 3.f + std::abs(turn));
            break;
        }
        case Form::Rain:
        {
            const float age = ParticleAge(phase, lane, offset, .32f);
            if (age < 0.f)
            {
                break;
            }
            const float spacing = Scatter(seed, index * 3 + 1);
            const float reach = layer.count == 1 ? 0.f : span * (.19f + .71f * std::sqrt(spacing));
            const float yaw = Tau * lane + turn * .2f + .53f * (offset - .5f);
            const Vec3 fall = cast.side * (turn * .065f) + cast.forward * ((spacing - .5f) * .16f);
            const Vec3 point = cast.Radial(center, yaw, reach) + fall * age;
            const float fallHeight = lift * (1.05f + .24f * offset);
            const float height = .13f + fallHeight * (1.f - age * age);
            const Vec3 direction = fall + Vec3{0.f, -fallHeight * (.23f + 2.f * age), 0.f};
            const float scale = (.66f + .65f * spacing) * (1.f - .30f * SmoothUnit(age));
            const Mat4 shard = cast.view.Streak(AtHeight(point, height), direction * .14f,
                                                width * span * scale, (.18f + .21f * lift) * scale,
                                                .11f);
            Color falling = tint;
            falling.a *= (.46f + .54f * SmoothUnit(age * 11.f)) *
                          (1.f - .72f * SmoothUnit((age - .72f) / .28f));
            renderer.Effect3D(WorldEffect::Shard, shard, falling, age);
            break;
        }
        case Form::Burst:
        case Form::Orbit:
        case Form::Gather:
        case Form::Cloud:
        {
            const bool gather = layer.form == Form::Gather;
            const bool burst = layer.form == Form::Burst;
            const bool cloud = layer.form == Form::Cloud;
            const float age = ParticleAge(phase, lane, offset, burst ? .13f : .27f);
            if (age < 0.f)
            {
                break;
            }

            const float variation = Scatter(seed, index * 3 + 1);
            const float roll = Scatter(seed, index * 3 + 2) - .5f;
            const float initialYaw = Tau * lane + turn * .2f + roll * .58f;
            const float reach = layer.count == 1 ? 0.f : span * (.59f + .41f * offset);
            const auto pointAt = [&](float time)
            {
                const float outward = time * (2.f - time);
                const float radial = gather ? 1.f - .92f * outward :
                                     burst ? .10f + .90f * outward :
                                     cloud ? .37f + .66f * outward : .83f + .17f * time;
                const float yaw = initialYaw + turn * time * (burst ? .31f : .80f + .35f * offset);
                const float rise = burst ? 4.f * time * (1.f - time) * (.55f + .45f * variation) :
                                           time * (.68f + .32f * variation);
                Vec3 point = cast.Radial(center, yaw, reach * radial);
                point.y += .14f + .23f * variation + lift * (.15f + .85f * rise);
                return point;
            };

            const Vec3 local = pointAt(age);
            const Vec3 tip = AtHeight(local, local.y);
            const float grow = SmoothUnit(age * 8.f);
            const float fade = 1.f - SmoothUnit((age - (cloud ? .34f : .53f)) /
                                              (cloud ? .66f : .47f));
            const float size = span * width * (.64f + .70f * variation);
            Color particleTint = tint;
            particleTint.a *= (.45f + .55f * grow) * fade * (.72f + .28f * offset);
            if (cloud)
            {
                const float spreadSize = size * (.72f + .83f * SmoothUnit(age));
                particleTint.a *= .68f;
                const Mat4 plume = cast.view.Billboard(tip, spreadSize, spreadSize * 1.3f,
                                                       roll + turn * age * .20f);
                renderer.Effect3D(WorldEffect::Plume, plume, particleTint, age);
                break;
            }

            const bool shard = burst && variation > .39f;
            const float shrink = (.62f + .38f * grow) * (1.f - .57f * SmoothUnit(age));
            const Vec3 movement = pointAt(std::min(1.f, age + .04f)) -
                                  pointAt(std::max(0.f, age - .11f));
            const float thickness = size * shrink * (shard ? 1.f : .68f);
            const float length = size * shrink * (shard ? 2.04f : 1.27f);
            const Mat4 particle = cast.view.Streak(tip, movement, thickness, length,
                                                   shard ? .10f : .24f);
            renderer.Effect3D(shard ? WorldEffect::Shard : WorldEffect::Spark, particle,
                              particleTint, age);
            break;
        }
        case Form::Shell:
        {
            const float extent = span * (1.65f + .35f * phase) * (1.f - lane * .42f);
            const Vec3 horizontal = cast.view.right;
            const Vec3 right = Mat4::Rotation({0, 1, 0}, angle * .5f).Transform(horizontal);
            const Mat4 shell = Quad(AtHeight(center, .22f + lift + lane * .27f), right * extent,
                                    {0, extent * width, 0});
            renderer.Effect3D(WorldEffect::Shell, shell, tint, phase);
            break;
        }
        case Form::Glyph:
        case Form::Flash:
            break;
        }
    }
}

void DrawLight(Renderer& renderer, const Light& light, const CastGeometry& cast,
               float progress, Color tint)
{
    const float remaining = 1.f - progress;
    const float approach = 1.f - remaining * remaining;
    const Vec3 center = light.anchor == Anchor::Path ? cast.Path(approach) :
                                                        cast.Center(light.anchor);
    const float flash = SmoothUnit(progress * 11.f);
    const float ignition = light.start == 0.f ? .66f + .34f * flash : flash;
    const float pulse = light.released ? ignition * (1.f - SmoothUnit(progress)) :
                                         SmoothUnit(progress) * progress;
    const float energy = light.intensity * pulse * std::clamp(tint.a, 0.f, 1.f);
    renderer.EffectLight3D(AtHeight(center, light.lift),
                           {tint.r * energy, tint.g * energy, tint.b * energy, 1.f},
                           light.radius);
}
} // namespace

std::vector<SkillVisual> LoadSkillVisuals(const std::string& root)
{
    using ContentData::Require;
    const std::string path = ContentData::Path(root, "skill_effects.vfx");
    std::map<int, SkillVisual> visuals;
    ContentData::Load(path,
                      [&](const std::string& command, ContentData::Row& row)
                      {
                          Require(command == "layer" || command == "light",
                                  "unknown skill effect record: " + command);
                          const int id = row.Integer(1, 1024);
                          const std::string stage = row.Word();
                          Require(stage == "windup" || stage == "release",
                                  "skill effect stage must be windup or release");
                          auto& visual = visuals[id];
                          visual.id = id;
                          if (command == "light")
                          {
                              const bool released = stage == "release";
                              const auto count = std::count_if(
                                  visual.lights.begin(), visual.lights.end(),
                                  [released](const Light& light)
                                  {
                                      return light.released == released;
                                  });
                              Require(count < MaxLightsPerPhase,
                                      "too many lights for skill effect " + std::to_string(id));
                              Light light{};
                              light.anchor = ParseName<Anchor>(row.Word(), AnchorNames);
                              light.released = released;
                              light.start = row.Number(0.f, 1.f);
                              light.end = row.Number(0.f, 1.f);
                              Require(light.start < light.end,
                                      "skill effect light must end after it starts");
                              light.intensity = row.Number(.01f, 4.f);
                              light.radius = row.Number(.5f, 10.f);
                              light.lift = row.Number(0.f, 6.f);
                              visual.lights.push_back(light);
                              return;
                          }

                          Require(visual.layers.size() < MaxLayers,
                                  "too many layers for skill effect " + std::to_string(id));

                          Layer layer{};
                          layer.form = ParseName<Form>(row.Word(), FormNames);
                          layer.anchor = ParseName<Anchor>(row.Word(), AnchorNames);
                          layer.released = stage == "release";
                          layer.count = row.Integer(1, 16);
                          layer.start = row.Number(0.f, 1.f);
                          layer.end = row.Number(0.f, 1.f);
                          Require(layer.start < layer.end,
                                  "skill effect layer ends before it starts");
                          layer.scale = row.Number(.05f, 4.f);
                          layer.width = row.Number(.01f, 2.f);
                          layer.lift = row.Number(0.f, 6.f);
                          layer.turn = row.Number(-Tau, Tau);
                          layer.brightness = row.Number(.01f, 1.f);
                          visual.layers.push_back(layer);
                      });

    Require(!visuals.empty(), path + ": missing skill effects");
    std::vector<SkillVisual> result;
    result.reserve(visuals.size());
    for (auto& entry : visuals)
    {
        SkillVisual& visual = entry.second;
        int instances[2] = {};
        for (const auto& layer : visual.layers)
        {
            instances[layer.released] += QuadCount(layer);
        }
        const std::string label = path + ": skill effect " + std::to_string(visual.id);
        Require(instances[0] > 0 && instances[1] > 0, label + " needs both stages");
        Require(instances[0] <= MaxQuadsPerPhase && instances[1] <= MaxQuadsPerPhase,
                label + " exceeds the stage instance limit");
        result.push_back(std::move(visual));
    }
    return result;
}

void DrawSkillVisual(Renderer& renderer, const SkillVisual& visual, Point origin, Point target,
                     float radius, float phase, bool released, Color tint)
{
    const auto& camera = renderer.Camera();
    const Vec3 normal = Normalize(camera.eye - camera.target);
    const Vec3 right = Normalize(Cross({0, 1, 0}, normal));
    CastGeometry cast{{origin.x, 0, origin.y}, {target.x, 0, target.y}, {}, {},
                      {normal, right, Cross(normal, right)}, 0.f,
                      std::clamp(radius, .15f, 16.f)};
    const Vec3 delta = cast.target - cast.origin;
    cast.distance = std::sqrt(Dot(delta, delta));
    cast.forward = cast.distance > .01f ? delta * (1.f / cast.distance) : Vec3{0, 0, 1};
    cast.side = {cast.forward.z, 0, -cast.forward.x};

    std::uint32_t seed = static_cast<std::uint32_t>(visual.id) * 0x85ebca6bu;
    for (const auto& layer : visual.layers)
    {
        if (layer.released == released && phase >= layer.start && phase < layer.end)
        {
            const float progress = (phase - layer.start) / (layer.end - layer.start);
            DrawLayer(renderer, layer, cast, seed, progress, tint);
        }
        seed += 0x9e3779b9u;
    }

    for (const auto& light : visual.lights)
    {
        if (light.released == released && phase >= light.start && phase < light.end)
        {
            const float progress = (phase - light.start) / (light.end - light.start);
            DrawLight(renderer, light, cast, progress, tint);
        }
    }
}
