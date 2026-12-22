// This file is part of Rigs of Rods, see http://www.rigsofrods.org/ (GPLv3).
//
// Rain on ordinary materials, see `WetSurface`. This stage follows the lighting stage: that one brings LIGHT_COUNT and
// RTSLib_Lighting.glsl.

#include "RoRLib_Water.glsl"

#define WET_REFLECTANCE 0.04
#define WET_ROUGHNESS 0.35      // These materials don't tell theirs
#define PUDDLE_ROUGHNESS 0.06

// `water`: x = wetness, y = puddles, both 0 - 1
void RoR_WetSurface(
#ifdef SHADOWLIGHT_COUNT
                in float shadowFactor[SHADOWLIGHT_COUNT],
#endif
                in vec2 water,
                in samplerCube skyLight,
                in mat4 inverseView,
                in vec3 surfaceNormal,
                in f32vec3 viewPos,
                in f32vec4 lightPos[LIGHT_COUNT],
                in f32vec4 lightColour[LIGHT_COUNT],
                in f32vec4 attenuation[LIGHT_COUNT],
                in f32vec4 lightDir[LIGHT_COUNT],
                in f32vec4 spotParams[LIGHT_COUNT],
                inout vec4 colour)
{
    if (water.x + water.y <= 0.0)
    {
        return;
    }

    vec3 view = -normalize(viewPos);
    vec3 normal = normalize(surfaceNormal);
    if (dot(normal, view) < -0.2)
    {
        normal = -normal; // Single plates seen from behind, e.g. a roof from below
    }

    // Rain falls from above: walls get some of it, ceilings none
    float up = mul(inverseView, vec4(normal, 0.0)).y;
    float wetness = water.x * smoothstep(-0.3, 0.6, up);
    f32vec2 pos = mul(inverseView, vec4(viewPos, 1.0)).xz;
    float puddle = RoR_Puddle(pos, up, 0.9, water.y);

    float roughness = mix(WET_ROUGHNESS, PUDDLE_ROUGHNESS, puddle);
    vec3 worldUp = mul(vec4(0.0, 1.0, 0.0, 0.0), inverseView).xyz; // In view space
    normal = normalize(mix(normal, worldUp, puddle * 0.97));
    vec3 f0 = vec3_splat(WET_REFLECTANCE);
    float NoV = max(abs(dot(normal, view)), 0.0001);
    float a2 = roughness * roughness * roughness * roughness;

    vec3 reflection = RoR_SkyReflection(skyLight, inverseView, normal, view, roughness) * RoR_EnvironmentReflectance(f0, roughness, NoV);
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
                continue;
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
        float NoL = saturate(dot(normal, light));
        if (NoL * atten > 0.0)
        {
            reflection += min(lightColour[i].rgb, vec3_splat(1.0)) * (NoL * atten) * RoR_Highlight(normal, view, light, NoL, NoV, a2, f0);
        }
    }

    colour.rgb = colour.rgb * mix(1.0 - 0.36 * wetness, 0.45, puddle) + reflection * max(wetness, puddle);
}
