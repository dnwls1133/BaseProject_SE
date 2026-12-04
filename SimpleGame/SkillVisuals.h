#pragma once

#include "Renderer.h"

struct SkillVisual
{
    enum class Form
    {
        Blade, Ring, Glyph, Beam, Chain, Fan, Volley, Comet, Pillar,
        Burst, Orbit, Gather, Rain, Shell, Cross, Cloud, Rift, Flash
    };

    enum class Anchor
    {
        Origin, Target, Path
    };

    struct Layer
    {
        Form form;
        Anchor anchor;
        bool released;
        int count;
        float start, end;
        float scale, width, lift, turn, brightness;
    };

    struct Light
    {
        Anchor anchor;
        bool released;
        float start, end;
        float intensity, radius, lift;
    };

    int id = 0;
    std::vector<Layer> layers;
    std::vector<Light> lights;
};

std::vector<SkillVisual> LoadSkillVisuals(const std::string& root);

// Phase runs from zero to one independently during windup and recovery.
void DrawSkillVisual(Renderer& renderer, const SkillVisual& visual, Point origin, Point target,
                     float radius, float phase, bool released, Color tint);
