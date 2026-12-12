#pragma once

namespace WorldShaders3D
{
inline constexpr char Vertex[] = R"GLSL(#version 330 core
layout(location = 0) in vec3 position;
layout(location = 1) in vec3 normal;
layout(location = 2) in vec4 surface;
layout(location = 3) in mat4 model;
layout(location = 7) in vec4 tint;
layout(location = 8) in float instanceMaterial;
layout(location = 9) in vec4 instanceClip;
layout(location = 10) in vec3 uvLayer;
layout(location = 11) in vec4 joints;
layout(location = 12) in vec4 weights;
layout(location = 13) in vec3 animation;
layout(location = 14) in vec2 materialResponse;

uniform mat4 viewProjection;
uniform mat4 lightMatrix;
uniform float time;
uniform samplerBuffer skinPalette;

out vec3 textureCoord;
out vec2 response;
out vec3 worldPosition;
out vec3 worldNormal;
out vec4 color;
out vec4 shadowPosition;
flat out vec4 clipBounds;
flat out int material;

mat4 bone(float index)
{
    int at = int(index) * 4;
    return mat4(texelFetch(skinPalette, at), texelFetch(skinPalette, at + 1),
                texelFetch(skinPalette, at + 2), texelFetch(skinPalette, at + 3));
}

vec3 transformNormal(mat3 basis, vec3 direction)
{
    // The final normalization cancels the determinant magnitude of the inverse transpose.
    vec3 x = cross(basis[1], basis[2]);
    vec3 y = cross(basis[2], basis[0]);
    vec3 z = cross(basis[0], basis[1]);
    float orientation = dot(basis[0], x) < 0.0 ? -1.0 : 1.0;
    return (mat3(x, y, z) * direction) * orientation;
}

void main()
{
    vec3 localPosition = position;
    vec3 localNormal = normal;
    if (animation.x >= 0.0)
    {
        mat4 skin = mat4(0.0);
        bool interpolatePose = animation.z > 0.0 && animation.x != animation.y;
        for (int i = 0; i < 4; ++i)
        {
            if (weights[i] > .00001)
            {
                mat4 joint = bone(animation.x + joints[i]);
                if (interpolatePose)
                {
                    joint = joint * (1.0 - animation.z) +
                            bone(animation.y + joints[i]) * animation.z;
                }
                skin += joint * weights[i];
            }
        }
        localPosition = (skin * vec4(position, 1.0)).xyz;
        localNormal = transformNormal(mat3(skin), normal);
    }
    textureCoord = uvLayer;
    response = materialResponse;
    clipBounds = instanceClip;
    material = int(instanceMaterial < 0.0 ? surface.w : instanceMaterial);
    vec4 world = model * vec4(localPosition, 1.0);
    if (material == 6)
    {
        float gust = sin(dot(world.xz, vec2(.86, .44)) - time * 2.3);
        world.x += uvLayer.y * (.055 * gust + .022 * sin(world.z * 3.8 - time * 4.1));
    }
    if (material == 8)
    {
        response.x = position.y + .5;
        world.x += sin(time * 5.0 + world.z * 4.0) * max(position.y, 0.0) * .12;
        world.y += sin(time * 7.0 + world.x * 3.0) * max(position.y, 0.0) * .16;
    }
    worldPosition = world.xyz;
    worldNormal = normalize(transformNormal(mat3(model), localNormal));
    color = vec4(surface.rgb, 1.0) * tint;
    shadowPosition = lightMatrix * world;
    gl_Position = viewProjection * world;
}
)GLSL";

inline constexpr char ShadowVertex[] = R"GLSL(#version 330 core
layout(location = 0) in vec3 position;
layout(location = 2) in vec4 surface;
layout(location = 3) in mat4 model;
layout(location = 7) in vec4 tint;
layout(location = 8) in float instanceMaterial;
layout(location = 11) in vec4 joints;
layout(location = 12) in vec4 weights;
layout(location = 13) in vec3 animation;
uniform mat4 viewProjection;
uniform samplerBuffer skinPalette;
out vec4 color;
flat out int material;

mat4 bone(float index)
{
    int at = int(index) * 4;
    return mat4(texelFetch(skinPalette, at), texelFetch(skinPalette, at + 1),
                texelFetch(skinPalette, at + 2), texelFetch(skinPalette, at + 3));
}

void main()
{
    vec3 localPosition = position;
    if (animation.x >= 0.0)
    {
        mat4 skin = mat4(0.0);
        bool interpolatePose = animation.z > 0.0 && animation.x != animation.y;
        for (int i = 0; i < 4; ++i)
        {
            if (weights[i] > .00001)
            {
                mat4 joint = bone(animation.x + joints[i]);
                if (interpolatePose)
                {
                    joint = joint * (1.0 - animation.z) +
                            bone(animation.y + joints[i]) * animation.z;
                }
                skin += joint * weights[i];
            }
        }
        localPosition = (skin * vec4(position, 1.0)).xyz;
    }
    material = int(instanceMaterial < 0.0 ? surface.w : instanceMaterial);
    vec4 world = model * vec4(localPosition, 1.0);
    color = vec4(surface.rgb, 1.0) * tint;
    gl_Position = viewProjection * world;
}
)GLSL";

inline constexpr char Shadow[] = R"GLSL(#version 330 core
in vec4 color;
flat in int material;

void main()
{
    if (material == 6 || material == 7 || material == 8 || material == 11 || color.a < .8)
    {
        discard;
    }
}
)GLSL";

inline constexpr char Fragment[] = R"GLSL(#version 330 core
in vec3 worldPosition;
in vec3 worldNormal;
in vec4 color;
in vec4 shadowPosition;
flat in vec4 clipBounds;
flat in int material;

uniform sampler2DShadow shadowMap;
uniform sampler2DArray baseColorMaps;
uniform sampler2DArray normalMaps;
uniform sampler2DArray roughnessMaps;
in vec3 textureCoord;
in vec2 response;
uniform vec3 viewDirection;
uniform vec4 sunHalf;
uniform vec3 focus;
uniform vec2 dayCycle;
uniform int lampCount;
uniform vec4 lampPosition[8];
uniform vec3 lampColor[8];
uniform float time;
out vec4 outputColor;

float noise(vec3 p)
{
    return fract(sin(dot(floor(p), vec3(12.9, 78.2, 37.7))) * 43758.5);
}

vec3 fresnelSchlick(vec3 f0, float cosine)
{
    float grazing = 1.0 - clamp(cosine, 0.0, 1.0);
    float grazing2 = grazing * grazing;
    return f0 + (1.0 - f0) * grazing2 * grazing2 * grazing;
}

vec3 ggxSpecular(vec3 n, vec3 halfVector, float vh, float nv, float nl, vec3 f0, vec2 ggx)
{
    float nh = max(dot(n, halfVector), 0.0);
    float denominator = 1.0 + nh * nh * (ggx.x - 1.0);
    float distribution = ggx.x / (3.14159 * denominator * denominator);
    float visibility = .25 / ((nv * (1.0 - ggx.y) + ggx.y) * (nl * (1.0 - ggx.y) + ggx.y));
    return fresnelSchlick(f0, vh) * min(distribution * visibility * nl, 3.0);
}

vec3 skyReflection(vec3 ray, vec3 light, float roughness)
{
    float horizon = 1.0 - smoothstep(.02, .68 + .29 * roughness, abs(ray.y));
    vec3 sky = mix(vec3(.20, .30, .40), vec3(.57, .63, .60), horizon);
    sky = mix(vec3(.115, .105, .088), sky, smoothstep(-.48, .10, ray.y));
    float glow = max(dot(ray, light), 0.0);
    glow *= glow;
    return sky + vec3(.40, .29, .15) * glow * glow * (1.0 - .68 * roughness);
}

float shoreDistance(vec2 uv, int mask)
{
    vec4 edges = vec4(uv.x, 1.0 - uv.x, uv.y, 1.0 - uv.y);
    edges *= edges;
    // Match Terrain3D's cardinal and diagonal order. All distances above one tile can be clamped.
    bvec4 sides = notEqual(ivec4(mask) & ivec4(1, 2, 4, 8), ivec4(0));
    bvec4 corners = notEqual(ivec4(mask) & ivec4(16, 32, 64, 128), ivec4(0));
    vec4 distance2 = min(mix(vec4(1.0), edges, sides),
                         mix(vec4(1.0), edges.xyxy + edges.zzww, corners));
    return sqrt(min(min(distance2.x, distance2.y), min(distance2.z, distance2.w)));
}

void main()
{
    vec3 pixelSpan = fwidth(worldPosition);
    if (any(lessThan(gl_FragCoord.xy, clipBounds.xy)) ||
        any(greaterThanEqual(gl_FragCoord.xy, clipBounds.zw)))
    {
        discard;
    }
    // Dithered occluders retain depth correctness without painter sorting.
    if (color.a < .99 && fract(dot(floor(gl_FragCoord.xy), vec2(.754877, .56984))) > color.a)
    {
        discard;
    }

    bool textured = textureCoord.z >= 0.0;
    vec3 resourceBase = color.rgb;
    if (textured)
    {
        resourceBase *= texture(baseColorMaps, textureCoord).rgb;
    }
    float distanceToHero = length(worldPosition.xz - focus.xz);
    float fog = smoothstep(7.0, 27.0, distanceToHero) * .31;
    vec3 fogColor = mix(vec3(.093, .148, .21), vec3(.27, .34, .35), dayCycle.x);
    fogColor += vec3(.16, .055, .02) * dayCycle.y;
    if (material == 8 || material == 11)
    {
        float pulse = .5 + .5 * sin(time * 5.0 + worldPosition.y * 4.0);
        vec3 emission = resourceBase * (1.62 + .33 * pulse);
        if (material == 8)
        {
            float height = clamp(response.x, 0.0, 1.0);
            float flicker = .90 + .10 * sin(time * 9.0 - worldPosition.y * 12.0 + worldPosition.x);
            float core = (1.0 - smoothstep(.28, .91, height)) * (.72 + .28 * pulse);
            vec3 heat = mix(vec3(2.20, 1.85, 1.50), vec3(2.75, 4.70, 6.15), core);
            emission = resourceBase * heat * flicker;
        }
        outputColor = vec4(mix(emission, fogColor, fog), 1.0);
        return;
    }

    bool water = material == 7;
    vec3 geometricNormal = normalize(gl_FrontFacing ? worldNormal : -worldNormal);
    vec3 n = geometricNormal;
    const float defaultRoughness[13] = float[13](.84, .81, .94, .82, .96, .75, .84, .22,
                                               .90, .48, .94, .90, .41);
    float roughness = defaultRoughness[clamp(material, 0, 12)];
    float metallic = material == 12 ? .75 : 0.0;
    if (textured)
    {
        roughness = clamp(texture(roughnessMaps, textureCoord).r * response.y, .20, 1.0);
        metallic = clamp(response.x, 0.0, 1.0);
        vec3 dp1 = dFdx(worldPosition), dp2 = dFdy(worldPosition);
        vec2 duv1 = dFdx(textureCoord.xy), duv2 = dFdy(textureCoord.xy);
        float determinant = duv1.x * duv2.y - duv1.y * duv2.x;
        vec3 tangent = (dp1 * duv2.y - dp2 * duv1.y) * sign(determinant);
        tangent -= n * dot(n, tangent);
        float tangentLength2 = dot(tangent, tangent);
        if (abs(determinant) > 1e-7 && tangentLength2 > 1e-12)
        {
            tangent *= inversesqrt(tangentLength2);
            vec3 bitangent = cross(n, tangent) * sign(determinant);
            vec3 detail = textureGrad(normalMaps, textureCoord, duv1, duv2).xyz * 2.0 - 1.0;
            // Mips average normal directions. Broaden highlights as that detail falls below a pixel.
            float normalVariation = 1.0 - min(dot(detail, detail), 1.0);
            roughness += .44 * normalVariation * (1.0 - roughness);
            n = normalize(mat3(tangent, bitangent, n) * detail);
        }
    }

    vec2 ground = worldPosition.xz;
    float footprint = length(pixelSpan.xz);
    vec3 base = resourceBase;
    float damp = 0.0;
    float shallow = 0.0;
    float caustic = 0.0;
    float foam = 0.0;
    if (water)
    {
        // World-space phases carry the ripples across tile and terrain chunk boundaries.
        vec3 phase = vec3(dot(ground, vec2(2.05, .63)) - time * 1.33,
                          dot(ground, vec2(-1.66, 3.08)) + time * 1.71,
                          dot(ground, vec2(5.91, -4.07)) - time * 2.08);
        vec3 detailFade = 1.0 - smoothstep(vec3(.30), vec3(.95), footprint * vec3(2.15, 3.5, 7.2));
        vec3 wave = sin(phase) * detailFade;
        vec2 slope = wave.x * vec2(.17, .045) + wave.y * vec2(-.065, .145) +
                     wave.z * vec2(.060, -.043);
        n = normalize(geometricNormal + vec3(slope.x, 0.0, slope.y));
        roughness += .065 * (1.0 - detailFade.z) + .04 * abs(wave.x + wave.y);

        float distanceToBank = shoreDistance(textureCoord.xy, int(response.x + .5));
        shallow = 1.0 - smoothstep(.045, .82, distanceToBank);
        float current = wave.x + wave.y * .88 + wave.z * .31;
        float foamWidth = .091 + .040 * wave.x + .024 * wave.z;
        float softEdge = max(.02, footprint * .68);
        foam = (1.0 - smoothstep(foamWidth - softEdge, foamWidth + softEdge, distanceToBank)) *
               (.18 + .82 * smoothstep(-.53, .60, wave.y + wave.z * .7));
        caustic = (1.0 - smoothstep(.032, .22, abs(current))) *
                  detailFade.z * (.07 + .93 * shallow);
        base = mix(resourceBase * .59, resourceBase * 1.24 + vec3(.027, .045, .033), shallow) *
               (.94 + .10 * wave.x);
    }
    else
    {
        float grainFrequency = material == 4 ? 32.0 : 10.0;
        float grainFade = 1.0 - smoothstep(.2, .8, length(pixelSpan) * grainFrequency);
        base *= .95 + .08 * (noise(worldPosition * grainFrequency) - .5) * grainFade;
        if ((material == 1 || material == 5) && !textured)
        {
            vec2 plane = abs(n.y) > .5 ? ground :
                         (abs(n.x) > .5 ? worldPosition.zy : worldPosition.xy);
            vec2 grout = abs(fract(plane * 1.5) - .5);
            float filterWidth = max(pixelSpan.x, max(pixelSpan.y, pixelSpan.z)) * 1.5;
            float mortar = smoothstep(.025, .045 + filterWidth, min(grout.x, grout.y));
            base *= mix(.70, 1.0, mortar);
        }
        if (material == 3 && !textured)
        {
            float grain = worldPosition.y * 24.0 + sin(worldPosition.x * 3.0);
            float grainWidth = pixelSpan.y * 24.0 + pixelSpan.x * 3.0;
            base *= .92 + .08 * sin(grain) * (1.0 - smoothstep(.3, 1.5, grainWidth));
        }
        if (material == 1 || material == 2 || material == 5)
        {
            float patches = sin(dot(ground, vec2(.58, .36))) +
                            sin(dot(ground, vec2(-.45, .76))) +
                            .42 * sin(dot(ground, vec2(1.66, -.83)));
            damp = smoothstep(.30, 1.52, patches) * smoothstep(.32, .84, geometricNormal.y);
            damp *= material == 2 ? .54 : .90;
            roughness = mix(roughness, min(.27, roughness), damp);
            base *= mix(vec3(1.0), vec3(.86, .91, .90), damp);
        }
    }

    vec3 lightDirection = normalize(vec3(-.55, 1.0, -.35));
    float sunNl = max(dot(n, lightDirection), 0.0);
    // The light projection is orthographic, with a constant homogeneous w of one.
    vec3 sc = shadowPosition.xyz * .5 + .5;
    float visibility = 1.0;
    if ((water || sunNl > 0.0) &&
        all(greaterThan(sc, vec3(0.0))) && all(lessThan(sc, vec3(1.0))))
    {
        float bias = max(.00012, .00065 * (1.0 - max(dot(geometricNormal, lightDirection), 0.0)));
        vec2 stepSize = vec2(.7 / 2048.0);
        float depth = sc.z - bias;
        float filtered = texture(shadowMap, vec3(sc.xy + vec2(-stepSize.x, -stepSize.y), depth));
        filtered += texture(shadowMap, vec3(sc.xy + vec2(stepSize.x, -stepSize.y), depth));
        filtered += texture(shadowMap, vec3(sc.xy + vec2(-stepSize.x, stepSize.y), depth));
        filtered += texture(shadowMap, vec3(sc.xy + stepSize, depth));
        visibility = .22 + .78 * filtered * .25;
    }

    vec3 view = viewDirection;
    float nv = max(dot(n, view), .001);
    vec3 f0 = mix(vec3(.04 + .035 * damp), clamp(base, vec3(0.0), vec3(1.0)), metallic);
    if (water || material == 9)
    {
        f0 = water ? vec3(.052) : vec3(.065, .047, .042);
    }
    float alpha = roughness * roughness;
    float geometryRoughness = roughness + 1.0;
    vec2 ggx = vec2(alpha * alpha, geometryRoughness * geometryRoughness * .125);
    vec3 sunTint = mix(vec3(.39, .55, .79), vec3(1.02, .92, .75), dayCycle.x);
    sunTint += vec3(.38, .078, -.098) * dayCycle.y;
    // Slow, world-anchored cloud shadows. Keep local lamps independent.
    vec2 drift = ground * .19 + vec2(-.054, .031) * time;
    float cloud = sin(drift.x + sin(drift.y)) + .57 * sin(drift.y * 1.83 - drift.x * .68);
    vec3 directSun = sunTint * visibility * mix(1.0, .76, smoothstep(.12, 1.38, cloud));
    float skyWeight = .5 + .5 * geometricNormal.y;
    vec3 ambient = mix(vec3(.34, .319, .295), vec3(.48, .54, .59), skyWeight);
    ambient *= mix(vec3(.68, .82, 1.04), vec3(.97, 1.0, .98), dayCycle.x);
    vec3 lighting = ambient + directSun * sunNl;
    vec3 specular = directSun * ggxSpecular(n, sunHalf.xyz, sunHalf.w, nv, sunNl, f0, ggx);
    if (color.a < .99)
    {
        lighting += vec3(.10, .12, .12);
    }
    float lampSpecularWeight = 1.0 - smoothstep(.62, .82, roughness);
    for (int i = 0; i < lampCount; ++i)
    {
        vec3 d = lampPosition[i].xyz - worldPosition;
        float distance2 = dot(d, d);
        float reach2 = distance2 * lampPosition[i].w;
        if (reach2 < 1.0)
        {
            vec3 direction = d * inversesqrt(max(distance2, .0001));
            float falloff = 1.0 - smoothstep(.25, 1.0, reach2);
            vec3 incident = lampColor[i] * falloff / (1.0 + distance2 * .32);
            float nl = max(dot(n, direction), 0.0);
            lighting += incident * nl;
            if (nl > 0.0 && lampSpecularWeight > 0.0)
            {
                vec3 halfVector = view + direction;
                halfVector *= inversesqrt(max(dot(halfVector, halfVector), .00001));
                specular += incident *
                            ggxSpecular(n, halfVector, dot(view, halfVector), nv, nl, f0, ggx) *
                            lampSpecularWeight;
            }
        }
    }

    vec3 sky = skyReflection(reflect(-view, n), lightDirection, roughness);
    vec3 fresnel = fresnelSchlick(f0, nv);
    vec3 result = base * lighting * (1.0 - .20 * metallic);
    if (water)
    {
        float reflected = .12 + .14 * (1.0 - shallow) + .65 * fresnel.r;
        result += vec3(.081, .158, .126) * caustic * (.34 + .66 * visibility);
        result = mix(result, sky * (.80 + .20 * visibility), reflected) + specular * 1.36;
        vec3 scattered = mix(vec3(.22, .28, .25), vec3(.54, .64, .58), sunNl * visibility);
        result = mix(result, scattered + specular * .28, foam * .73);
    }
    else
    {
        vec3 environment = sky * fresnel * (.15 + .57 * (1.0 - roughness) + .19 * damp);
        result += environment + specular * .75;
        if (material == 4)
        {
            float rim = 1.0 - nv;
            result += base * .09 * rim * rim;
        }
    }
    if (material == 9)
    {
        float veins = sin(worldPosition.x * 5.0 + sin(worldPosition.z * 3.0)) *
                      sin(worldPosition.z * 4.0 + time * .3);
        result *= .82 + .18 * smoothstep(-.2, .4, veins);
    }
    // Cool edge light separates silhouettes from warm stone, even in shade.
    float edge = 1.0 - clamp(dot(geometricNormal, view), 0.0, 1.0);
    float backlight = max(0.0, dot(geometricNormal, vec3(.48, .52, -.70)));
    result += vec3(.12, .19, .24) * edge * edge * backlight;
    outputColor = vec4(mix(result, fogColor, fog), 1.0);
}
)GLSL";
} // namespace WorldShaders3D
