// This file is part of Rigs of Rods, see http://www.rigsofrods.org/ (GPLv3).
//
// Rain on ordinary materials, see `WetSurface`. This stage follows the lighting stage: that one brings LIGHT_COUNT and
// RTSLib_Lighting.glsl.

#include "RoRLib_Water.glsl"

#define WET_REFLECTANCE 0.04
#define WET_ROUGHNESS 0.35      // These materials don't tell theirs
#define PUDDLE_ROUGHNESS 0.06
#define SNOW_HEIGHT 0.03         // Only what tracks look like, the surface stays where it is

// `water`: see RoR_WaterAt()
// The lists of lights are read where they are, see FFP_Lights() in SGXLib_PerPixelLighting.glsl
void RoR_WetSurface(
#ifdef SHADOWLIGHT_COUNT
                in float shadowFactor[SHADOWLIGHT_COUNT],
#endif
#ifdef USE_FROXELS
                in FroxelLights lights,
#endif
                in f32vec4 water,
                in float lyingSnow,
                in sampler2D rainShelter,
                in f32vec4 shelterArea,
                in sampler2D snowTracks,
                in f32vec4 tracksArea,
                in vec4 ambient,
                in samplerCube skyLight,
                in f32mat4 inverseView,
                in f32vec3 surfaceNormal,
                in f32vec3 viewPos,
                inout vec4 colour)
{
    f32vec3 pos = RoR_WorldPosition(inverseView, viewPos);
    if (RoR_IsDry(water, lyingSnow, pos))
    {
        return;
    }

    f32vec3 view = -normalize(viewPos);
    f32vec3 normal = normalize(surfaceNormal);
    if (dot(normal, view) < -0.2)
    {
        normal = -normal; // Single plates seen from behind, e.g. a roof from below
    }

    // Rain falls from above: walls get some of it, ceilings none
    f32vec3 worldNormal = mul(inverseView, FULL_VEC4(normal, 0.0)).xyz;
    float up = worldNormal.y;
    float openSky = RoR_OpenSky(rainShelter, shelterArea, pos, worldNormal);
    f32vec4 waterHere = water;
    waterHere.x *= smoothstep(-0.3, 0.6, up) * openSky;
    waterHere.y *= openSky;
#ifdef WET_FOLIAGE
    up = abs(up); // Leaves are thin, what looks down has snow on top
#endif
    float snow = RoR_SnowAt(lyingSnow * openSky, water, pos, up);
    vec3 track = vec3(0.0, 0.0, 0.0);
    if (snow > 0.0)
    {
        track = RoR_SnowTrack(snowTracks, tracksArea, SNOW_HEIGHT * lyingSnow, inverseView, pos);
        snow *= 1.0 - 0.5 * track.x;
        normal = normalize(normal + mul(FULL_VEC4(track.y, 0.0, track.z, 0.0), inverseView).xyz * snow);
    }
    vec3 amount = RoR_WaterAt(waterHere, pos, up, 0.9);
    float wetness = amount.x;
    float puddle = amount.y;

    float roughness = mix(WET_ROUGHNESS, PUDDLE_ROUGHNESS, puddle);
    f32vec3 worldUp = mul(FULL_VEC4(0.0, 1.0, 0.0, 0.0), inverseView).xyz; // In view space
    normal = normalize(mix(normal, worldUp, puddle * 0.97));
    vec3 f0 = vec3_splat(WET_REFLECTANCE);
    float NoV = max(abs(dot(normal, view)), 0.0001);
    float a2 = roughness * roughness * roughness * roughness;

    vec3 reflection = RoR_SkyReflection(skyLight, inverseView, normal, view, roughness) * RoR_EnvironmentReflectance(f0, roughness, NoV);
    vec3 irradiance = ambient.rgb; // On the snow
    for (int n = 0; n < CURRENT_LIGHT_COUNT; ++n)
    {
        int i = GET_LIGHT_INDEX(n);
        f32vec3 light = light_position_view_space_array[i].xyz;
        float atten = 1.0;
        if (light_position_view_space_array[i].w != 0.0)
        {
            light -= viewPos;
            float32_t dist = length(light);
            if (dist > light_attenuation_array[i].x)
            {
                continue;
            }
            atten = getDistanceAttenuation(light_attenuation_array[i], dist);
        }
        light = normalize(light);
        if (spotlight_params_array[i].w != 0.0)
        {
            atten *= getAngleAttenuation(spotlight_params_array[i].xyz, light_direction_view_space_array[i].xyz, light);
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
            irradiance += derived_light_diffuse_colour_array[i].rgb * (NoL * atten);
            reflection += min(derived_light_diffuse_colour_array[i].rgb, vec3_splat(1.0)) * (NoL * atten) * RoR_Highlight(normal, view, light, NoL, NoV, a2, f0);
        }
    }

    colour.rgb = colour.rgb * mix(1.0 - 0.36 * wetness, 0.45, puddle) + reflection * (max(wetness, puddle) * (1.0 - amount.z));
    colour.rgb = mix(colour.rgb, RoR_SnowColour(track.x) * saturate(irradiance), snow);
}
