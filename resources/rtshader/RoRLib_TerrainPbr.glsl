// This file is part of Rigs of Rods, see http://www.rigsofrods.org/ (GPLv3).
//
// Terrain with any number of physically based layers. All colour, normal and roughness textures are in one array each.
// Lighting is done in the same colour space as the per-pixel lighting of everything else in the game: ground, roads and
// vehicles must match. See `TerrainPbrMaterial`.

#include "RTSLib_Lighting.glsl"

#ifdef OGRE_HLSL
#define TERRAIN_SAMPLE(array, uv, dx, dy) array.t.SampleGrad(array.s, uv, dx, dy)
#define TERRAIN_BRANCH [branch]
#else
#define TERRAIN_SAMPLE(array, uv, dx, dy) textureGrad(array, uv, dx, dy)
#define TERRAIN_BRANCH
#endif

#define TERRAIN_MIN_COVERAGE 0.0039 // 1/255
#define TERRAIN_REFLECTANCE 0.04    // Of anything that isn't metal
#define TERRAIN_MAX_HIGHLIGHT 5.0   // Of the sun in water: it may shine, but not turn whole puddles white
#define TERRAIN_BUMP_LIGHT 3.0      // How much brighter than level ground a bump can be

#ifdef TERRAIN_VARIATION
// Dave Hoskins, "Hash without Sine"
float RoR_Hash(in f32vec2 p)
{
    f32vec3 p3 = fract(f32vec3(p.x, p.y, p.x) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

// Smooth random values from 0 to 1, one per unit
float RoR_ValueNoise(in f32vec2 p)
{
    f32vec2 cell = floor(p);
    vec2 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(RoR_Hash(cell), RoR_Hash(cell + vec2(1.0, 0.0)), f.x),
               mix(RoR_Hash(cell + vec2(0.0, 1.0)), RoR_Hash(cell + vec2(1.0, 1.0)), f.x), f.y);
}
#endif

// From the top layer down: `rest` is what the layers above leave visible. Hidden layers cost nothing.
void RoR_TerrainLayer(in sampler2DArray colourTex, in sampler2DArray normalTex, in sampler2DArray ormTex,
                      in f32vec2 uv0, in float uvMul, in float layer, in float coverage,
                      inout float rest, inout vec4 colour, inout vec3 normal, inout vec3 orm)
{
    float weight = rest * coverage;
    rest -= weight;
    // Outside of the branch, neighbouring pixels may not take it
    f32vec2 dx = dFdx(uv0) * uvMul;
    f32vec2 dy = dFdy(uv0) * uvMul;
    TERRAIN_BRANCH if (weight >= TERRAIN_MIN_COVERAGE)
    {
        f32vec2 pos = uv0 * uvMul;
#ifdef TERRAIN_VARIATION
        // Hides the repetition: patches show the textures at different offsets. After Inigo Quilez, "Texture repetition"
        float patchValue = (0.6 * RoR_ValueNoise(pos * 0.83) + 0.4 * RoR_ValueNoise(pos * 2.1 + 7.3)) * 8.0;
        float index = floor(patchValue);
        f32vec3 uv1 = f32vec3(pos + sin(vec2(3.0, 7.0) * (index + layer)), layer);
        f32vec3 uv2 = f32vec3(pos + sin(vec2(3.0, 7.0) * (index + 1.0 + layer)), layer);
        vec3 colour1 = TERRAIN_SAMPLE(colourTex, uv1, dx, dy).rgb;
        vec3 colour2 = TERRAIN_SAMPLE(colourTex, uv2, dx, dy).rgb;
        float blend = smoothstep(0.25, 0.75, patchValue - index - 0.25 * dot(colour1 - colour2, vec3_splat(1.0))); // Along the pattern
        float brightness = 0.86 + 0.28 * (0.6 * RoR_ValueNoise(pos * 0.11 + layer) + 0.4 * RoR_ValueNoise(pos * 0.37));

        vec2 n = mix(TERRAIN_SAMPLE(normalTex, uv1, dx, dy).xy, TERRAIN_SAMPLE(normalTex, uv2, dx, dy).xy, blend) * 2.0 - 1.0;
        colour += vec4(mix(colour1, colour2, blend) * brightness, 1.0) * weight;
        orm += mix(TERRAIN_SAMPLE(ormTex, uv1, dx, dy).rgb, TERRAIN_SAMPLE(ormTex, uv2, dx, dy).rgb, blend) * weight;
#else
        f32vec3 uv = f32vec3(pos, layer);
        vec2 n = TERRAIN_SAMPLE(normalTex, uv, dx, dy).xy * 2.0 - 1.0;
        colour += vec4(TERRAIN_SAMPLE(colourTex, uv, dx, dy).rgb, 1.0) * weight;
        orm += TERRAIN_SAMPLE(ormTex, uv, dx, dy).rgb * weight;
#endif
        normal += vec3(n, sqrt(saturate(1.0 - dot(n, n)))) * weight;
    }
}

// The terrain's own normal map holds object space normals, X and Z run along the texture coordinates
void RoR_TerrainNormal(in sampler2D globalNormal, in f32vec2 uv, in mat3 normalMatrix, in vec3 layerNormal, out vec3 viewNormal, out vec3 groundNormal)
{
    vec3 n = normalize(texture2D(globalNormal, uv).xyz * 2.0 - 1.0);
    vec3 t = normalize(vec3(1.0, 0.0, 0.0) - n * n.x);
    vec3 b = cross(t, n);
    viewNormal = normalize(mul(normalMatrix, t * layerNormal.x + b * layerNormal.y + n * layerNormal.z));
    groundNormal = normalize(mul(normalMatrix, n)); // Without the bumps of the layers
}

// Karis 2014, "Physically Based Shading on Mobile"
vec3 RoR_EnvironmentReflectance(in vec3 f0, in float roughness, in float NoV)
{
    vec4 r = roughness * vec4(-1.0, -0.0275, -0.572, 0.022) + vec4(1.0, 0.0425, 1.04, -0.04);
    float a004 = min(r.x * r.x, exp2(-9.28 * NoV)) * r.x + r.y;
    vec2 ab = vec2(-1.04, 1.04) * a004 + r.zw;
    return f0 * ab.x + vec3_splat(ab.y);
}

#if LIGHT_COUNT > 0
void RoR_TerrainLighting(
#ifdef SHADOWLIGHT_COUNT
                in float shadowFactor[SHADOWLIGHT_COUNT],
#endif
                in vec4 colour,
                in vec3 orm,
                in vec3 normal,
                in vec3 groundNormal,
                in f32vec3 viewPos,
                in vec4 ambient,
                in f32vec4 lightPos[LIGHT_COUNT],
                in f32vec4 lightColour[LIGHT_COUNT],
                in f32vec4 attenuation[LIGHT_COUNT],
                in f32vec4 lightDir[LIGHT_COUNT],
                in f32vec4 spotParams[LIGHT_COUNT],
                out vec4 result)
{
    vec3 albedo = colour.rgb / max(colour.a, TERRAIN_MIN_COVERAGE);
    vec3 surface = orm / max(colour.a, TERRAIN_MIN_COVERAGE); // Occlusion, roughness, metal
    float roughness = clamp(surface.y, 0.045, 1.0);
    vec3 f0 = mix(vec3_splat(TERRAIN_REFLECTANCE), albedo, surface.z);

    vec3 view = -normalize(viewPos);
    float NoV = max(abs(dot(normal, view)), 0.0001);
    float a = roughness * roughness;
    float a2 = a * a;

    vec3 diffuse = ambient.rgb * surface.x;
    vec3 specular = ambient.rgb * surface.x * RoR_EnvironmentReflectance(f0, roughness, NoV);

    for (int i = 0; i < LIGHT_COUNT; ++i)
    {
        f32vec3 light = lightPos[i].xyz;
        float atten = 1.0;
        if (lightPos[i].w != 0.0)
        {
            light -= viewPos;
            float32_t dist = length(light);
            if (dist > attenuation[i].x)
            {
                continue; // Out of reach, and so are the unused entries
            }
            atten = getDistanceAttenuation(attenuation[i], dist);
        }
        light = normalize(light);
        if (spotParams[i].w != 0.0)
        {
            atten *= getAngleAttenuation(spotParams[i].xyz, lightDir[i].xyz, light);
        }
#ifdef SHADOWLIGHT_COUNT
        if (i == 0)
        {
            atten *= shadowFactor[0];
        }
#endif
        // Bumps throw shadows on each other: the lower the light, the less of them it reaches, and nothing at the horizon
        float NoL = min(saturate(dot(normal, light)), saturate(dot(groundNormal, light)) * TERRAIN_BUMP_LIGHT);
        if (NoL * atten > 0.0)
        {
            // GGX with Smith shadowing. Light colours are meant for a diffuse term without 1/pi, so it's left out here, too.
            // They may be above 1, but the diffuse light ends there, so the reflection must as well.
            f32vec3 h = normalize(view + light);
            float32_t NoH = saturate(dot(normal, h));
            float LoH = saturate(dot(light, h));
            float32_t d = (NoH * a2 - NoH) * NoH + 1.0;
            float shadowing = 0.5 / (NoL * sqrt(NoV * NoV * (1.0 - a2) + a2) + NoV * sqrt(NoL * NoL * (1.0 - a2) + a2));
            vec3 fresnel = f0 + (vec3_splat(1.0) - f0) * pow(1.0 - LoH, 5.0);
            vec3 incoming = lightColour[i].rgb * (NoL * atten);
            diffuse += incoming;
            specular += min(incoming, vec3_splat(NoL * atten)) * fresnel * min(a2 / (d * d) * shadowing, TERRAIN_MAX_HIGHLIGHT);
        }
    }
    result = vec4(albedo * (1.0 - surface.z) * saturate(diffuse) + specular, 1.0);
}
#endif
