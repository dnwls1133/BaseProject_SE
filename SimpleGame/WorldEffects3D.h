#pragma once

namespace WorldEffects3D
{
inline constexpr char Vertex[] = R"GLSL(#version 330 core
layout(location = 0) in vec3 position;
layout(location = 3) in mat4 model;
layout(location = 7) in vec4 tint;
layout(location = 8) in float effectKind;
layout(location = 9) in vec4 instanceClip;
layout(location = 13) in vec3 effectParameters;

uniform mat4 viewProjection;

out vec2 localPosition;
flat out vec4 color;
flat out vec4 clipBounds;
flat out vec2 parameters;
flat out int kind;

void main()
{
    localPosition = position.xy * 2.0;
    color = tint;
    clipBounds = instanceClip;
    parameters = effectParameters.xy;
    kind = int(effectKind);
    gl_Position = viewProjection * model * vec4(position, 1.0);
}
)GLSL";

inline constexpr char Fragment[] = R"GLSL(#version 330 core
in vec2 localPosition;
flat in vec4 color;
flat in vec4 clipBounds;
flat in vec2 parameters;
flat in int kind;

uniform float time;
out vec4 outputColor;

// The columns are one screen pixel in each direction expressed in quad coordinates.
float pixelSpan(mat2 localPixel, vec2 gradient)
{
    vec2 span = abs(gradient * localPixel);
    return max(span.x + span.y, .001);
}

float lineCoverage(float offset, float halfWidth, float span)
{
    float pixelScale = 1.0 / span;
    float peak = min(2.0 * halfWidth * pixelScale, 1.0);
    return clamp((halfWidth - abs(offset)) * pixelScale + .5, 0.0, peak);
}

float softBand(float offset, float solidWidth, float falloff)
{
    return 1.0 - smoothstep(solidWidth, solidWidth + falloff, abs(offset));
}

void main()
{
    vec2 p = localPosition;
    // Derivatives must be evaluated before clipping or any per-effect branching.
    mat2 localPixel = mat2(dFdx(p), dFdy(p));
    float radius = length(p);
    if (any(lessThan(gl_FragCoord.xy, clipBounds.xy)) ||
        any(greaterThanEqual(gl_FragCoord.xy, clipBounds.zw)))
    {
        discard;
    }

    float phase = clamp(parameters.x, 0.0, 1.0);
    if (kind < 2 && radius >= 1.0)
    {
        discard;
    }

    float halo = 0.0;
    float core = 0.0;
    if (kind == 0)
    {
        float direction = parameters.y < 0.0 ? -1.0 : 1.0;
        float angle = atan(p.x, p.y + .00001);
        angle *= direction;
        float halfAngle = clamp(abs(parameters.y), .12, 1.57);
        float front = mix(-halfAngle, halfAngle, phase);
        vec2 angleGradient = direction * vec2(p.y, -p.x) / max(dot(p, p), .05);
        float angularSpan = min(pixelSpan(localPixel, angleGradient), .36);
        float frontFade = max(.055, angularSpan * .5);
        float trail = smoothstep(-halfAngle - frontFade, -halfAngle + .19, angle) *
                      (1.0 - smoothstep(front - frontFade * .25, front + frontFade, angle));
        float tip = 1.0 - smoothstep(.015, .35, abs(angle - front));
        float bend = angle * 2.5;
        float stroke = radius - (.78 + .045 * sin(bend));
        vec2 radialGradient = p / max(radius, .001);
        float span = pixelSpan(localPixel, radialGradient - .1125 * cos(bend) * angleGradient);
        float blade = lineCoverage(stroke, .013 + .018 * tip, span);
        float body = softBand(stroke + .045, .030, .100 + .025 * tip);
        float wake = lineCoverage(stroke + .115 + .014 * sin(angle * 4.0), .010, span);
        halo = trail * (body * (.42 + .22 * tip) + wake * .25);
        core = trail * blade * (.55 + tip * 1.08);
    }
    else if (kind == 1)
    {
        float width = clamp(parameters.y, .035, .25);
        float stroke = radius - mix(.18, .88, phase);
        float span = pixelSpan(localPixel, p / max(radius, .001));
        float shoulder = softBand(stroke, width * .55, width * .45 + .076);
        float echo = lineCoverage(stroke + .12 * phase, width * .22, span);
        halo = shoulder * .48 + echo * .26 * phase;
        core = lineCoverage(stroke, width * .36, span) * .94;
    }
    else if (kind == 2)
    {
        float headDistance = length(vec2(p.x, (p.y - .48) * 2.0));
        float tail = smoothstep(-1.0, .52, p.y) * (1.0 - smoothstep(.49, .87, p.y));
        float span = pixelSpan(localPixel, vec2(1.0, 0.0));
        float streak = lineCoverage(p.x, mix(.022, .12, tail), span) * tail;
        float head = softBand(headDistance, .025, .225);
        halo = softBand(headDistance, .10, .53) * .65 +
               tail * softBand(p.x, .09, .34) * .42;
        core = max(head * 1.12, streak * .92) * mix(1.0, .68, phase);
    }
    else if (kind == 3)
    {
        float roll = p.y * 4.5 + phase * 5.0 - time * .45;
        vec2 drift = p + vec2(.10 * sin(roll), .07 * cos(roll * .61));
        float billow = softBand(length(drift), .08, .84);
        float lobe = softBand(length((drift - vec2(.20, .24)) * vec2(1.5, 1.2)), .09, .68);
        float detail = 1.0 - smoothstep(.5, 2.2, pixelSpan(localPixel, vec2(8.0, 5.0)));
        float mottling = .84 + .16 * detail * sin(p.x * 8.0 + sin(p.y * 5.0 - time));
        float envelope = 1.0 - smoothstep(.83, 1.0, max(abs(p.x), abs(p.y)));
        halo = envelope * (billow * billow * .59 + lobe * .19) * mottling;
    }
    else if (kind == 4)
    {
        float rate = 4.0 + clamp(abs(parameters.y), 1.0, 12.0);
        float travel = p.y * rate - phase * 8.0;
        float detail = 1.0 - smoothstep(.55, 2.1, pixelSpan(localPixel, vec2(0.0, rate)));
        float pulse = sin(travel);
        float stroke = p.x - .032 * pulse;
        float span = pixelSpan(localPixel, vec2(1.0, -.032 * rate * cos(travel)));
        float tips = 1.0 - smoothstep(.76, 1.0, abs(p.y));
        float sheath = softBand(stroke, .21, .56);
        float filaments = softBand(abs(stroke) - (.28 + .045 * pulse), .022, .091);
        halo = tips * (sheath * .64 + filaments * (.20 + .08 * pulse * detail));
        core = tips * lineCoverage(stroke, .11, span) * (1.22 + .20 * pulse * detail);
    }
    else if (kind == 5)
    {
        float rate = 4.0 + clamp(abs(parameters.y), 1.0, 12.0);
        float travel = p.y * rate - phase * 8.0;
        float segment = fract(travel * .16);
        float zigzag = 1.0 - 4.0 * abs(segment - .5);
        float arc = .31 * zigzag + .066 * sin(travel * 2.1);
        float slope = rate * (.1984 * sign(.5 - segment) + .1386 * cos(travel * 2.1));
        float stroke = p.x - arc;
        float span = pixelSpan(localPixel, vec2(1.0, -slope));
        float forkDirection = 1.0 - 2.0 * mod(floor(travel * .16), 2.0);
        float fork = stroke - forkDirection * .96 * segment * (1.0 - segment);
        float forkSlope = slope + forkDirection * .1536 * rate * (1.0 - 2.0 * segment);
        float forkSpan = pixelSpan(localPixel, vec2(1.0, -forkSlope));
        float forkFade = smoothstep(.06, .23, segment) *
                         (1.0 - smoothstep(.64, .94, segment));
        float tips = 1.0 - smoothstep(.76, 1.0, abs(p.y));
        float sides = 1.0 - smoothstep(.84, 1.0, abs(p.x));
        halo = tips * sides * (softBand(stroke, .13, .46) * .63 +
                                forkFade * softBand(fork, .035, .14) * .35);
        core = tips * sides * (lineCoverage(stroke, .072, span) * 1.34 +
                                forkFade * lineCoverage(fork, .028, forkSpan) * .60);
    }
    else if (kind == 6)
    {
        float sectors = floor(clamp(abs(parameters.y), 3.0, 12.0) + .5);
        float angle = atan(p.y, p.x + .00001);
        float spacing = 6.283185 / sectors;
        float sector = mod(angle + spacing * .5, spacing) - spacing * .5;
        float polygon = radius * cos(sector);
        float star = radius * cos(sector * 1.68);
        float stroke = min(abs(polygon - .56), abs(star - .36));
        stroke = min(stroke, abs(radius - .88));
        float span = pixelSpan(localPixel, p / max(radius, .001));
        float tickAngle = sector * sectors;
        float tickSpan = pixelSpan(localPixel, vec2(-p.y, p.x) * sectors /
                                               max(dot(p, p), .05));
        float ticks = lineCoverage(sin(tickAngle), .13, tickSpan) *
                      softBand(radius - .73, .038, .043);
        halo = softBand(stroke, .019, .066) * .64 + ticks * .45;
        float ripple = sin(radius * 23.0 - phase * 9.0);
        float detail = 1.0 - smoothstep(.55, 2.1, span * 23.0);
        core = lineCoverage(stroke, .013, span) * (.88 + .17 * ripple * detail);
    }
    else if (kind == 7)
    {
        float ridge = p.x - .16 * p.y;
        float shape = abs(p.y) + 1.54 * abs(ridge);
        float side = sign(ridge);
        vec2 faceGradient = vec2(1.54 * side, sign(p.y) - .2464 * side);
        float edge = max(pixelSpan(localPixel, faceGradient) * .5, .015);
        float body = 1.0 - smoothstep(.82 - edge, .82 + edge, shape);
        float facet = mix(.33, .68, smoothstep(-.08, .08, ridge));
        float luminousEdge = softBand(shape - .72, .015, .085);
        float span = pixelSpan(localPixel, vec2(1.0, -.16));
        float tipLight = smoothstep(-.54, .60, p.y);
        float glow = softBand(shape, .32, .67) * .32;
        halo = glow + body * (facet + luminousEdge * .19) * (.67 + .33 * tipLight);
        core = body * lineCoverage(ridge, .036, span) * (.66 + .48 * tipLight) *
               mix(1.0, .76, phase);
    }
    else if (kind == 8)
    {
        float rays = floor(clamp(abs(parameters.y), 3.0, 12.0) + .5);
        float angle = atan(p.y, p.x + .00001);
        float rayPhase = angle * rays * .5 + phase * .58;
        float angularSpan = pixelSpan(localPixel, vec2(-p.y, p.x) * rays * .5 /
                                                  max(dot(p, p), .05));
        float detail = 1.0 - smoothstep(.4, 1.4, angularSpan);
        float spikes = softBand(sin(rayPhase), .06, .39) * detail *
                       smoothstep(.12, .32, radius);
        float envelope = softBand(radius, .08, .91);
        halo = envelope * (envelope * .52 + spikes * .79);
        core = softBand(radius, .02, .28) * mix(1.24, .83, phase);
    }
    else if (kind == 9)
    {
        float curvature = sqrt(max(.001, 1.0 - p.x * p.x));
        float arc = .12 + .75 * curvature;
        float rim = p.y - arc;
        float span = pixelSpan(localPixel, vec2(.75 * p.x / curvature, 1.0));
        float inner = smoothstep(-.82, .10, p.y) * (1.0 - smoothstep(-.055, .01, rim));
        float veinPhase = p.x * 12.0 + p.y * 4.5 + phase * 7.0;
        float veinSpan = pixelSpan(localPixel, vec2(12.0, 4.5));
        float veins = lineCoverage(sin(veinPhase), .11, veinSpan);
        float side = 1.0 - smoothstep(.86, .99, abs(p.x));
        float innerRim = lineCoverage(rim + .095, .012, span);
        halo = side * (softBand(rim, .020, .089) * .61 + innerRim * .29 +
                       inner * (.14 + veins * .37));
        core = side * lineCoverage(rim, .015, span) * .96;
    }
    else if (kind == 10)
    {
        float ripple = p.y * 15.0;
        float bend = p.y * 7.0 + sin(ripple) * .51;
        float fault = p.x - sin(bend) * .34;
        float slope = cos(bend) * .34 * (7.0 + cos(ripple) * 7.65);
        float span = pixelSpan(localPixel, vec2(1.0, -slope));
        float tips = 1.0 - smoothstep(.68, 1.0, abs(p.y));
        float offshoot = p.x + p.y * .53 - .15 * sin(p.y * 14.0);
        float sides = 1.0 - smoothstep(.84, 1.0, abs(p.x));
        float intensity = .86 + .17 * sin(p.y * 19.0 - phase * 5.0);
        halo = tips * sides * (softBand(fault, .15, .39) * .63 +
                               softBand(offshoot, .04, .12) * .41);
        core = tips * sides * lineCoverage(fault, .061, span) * intensity;
    }
    else if (kind == 11)
    {
        float lateral = abs(p.x);
        halo = (1.0 - smoothstep(.40, 1.0, lateral)) * .60;
        core = 1.0 - smoothstep(.25, .70, lateral);
    }

    float strength = clamp(color.a, 0.0, 1.0);
    if (kind < 2)
    {
        strength *= 1.0 - smoothstep(.88, 1.0, radius);
    }
    if ((halo + core) * strength < .001)
    {
        discard;
    }
    vec3 coreColor = color.rgb + min(color.rgb * 1.4, vec3(1.0)) * .30;
    if (kind != 11)
    {
        float peak = max(coreColor.r, max(coreColor.g, coreColor.b));
        coreColor = mix(coreColor, vec3(peak), .26);
    }
    vec3 emission = color.rgb * halo + coreColor * core;
    outputColor = vec4(min(emission * strength, vec3(3.0)), 0.0);
}
)GLSL";
} // namespace WorldEffects3D
