// This file is part of Rigs of Rods, see http://www.rigsofrods.org/ (GPLv3).
//
// Terrain with any number of physically based layers. All colour, normal and roughness textures are in one array each.
// Lighting is done in the same colour space as the per-pixel lighting of everything else in the game: ground, roads and
// vehicles must match. See `TerrainPbrMaterial`.

#include "RTSLib_Lighting.glsl"
#include "RoRLib_Water.glsl"
#include "RoRLib_LightLimit.glsl"
#include "RoRLib_SkyShare.glsl"
#ifdef GROUND_PATCHES
#include "RoRLib_GroundSurface.glsl"
#endif

#ifdef OGRE_HLSL
#define TERRAIN_SAMPLE(array, uv, dx, dy) array.t.SampleGrad(array.s, uv, dx, dy)
#define TERRAIN_BRANCH [branch]
#else
#define TERRAIN_SAMPLE(array, uv, dx, dy) textureGrad(array, uv, dx, dy)
#define TERRAIN_BRANCH
#endif

#define TERRAIN_MIN_COVERAGE 0.0039 // 1/255
#define TERRAIN_REFLECTANCE 0.04    // Of anything that isn't metal
#define TERRAIN_BUMP_LIGHT 3.0      // How much brighter than level ground a bump can be

// The terrain editor compares two sets of textures: left of the line is the first one. `border` is X / distance in view space
void RoR_TerrainSide(in f32vec3 viewPos, in float border, out float side)
{
    side = (viewPos.x < -viewPos.z * border) ? 0.0 : 1.0;
}

// `ground`: repetitions, position in the arrays, variation
void RoR_TerrainPick(in float side, in float uvMul1, in float layer1, in float variation1,
                     in float uvMul2, in float layer2, in float variation2, out f32vec3 ground)
{
    ground = (side < 0.5) ? f32vec3(uvMul1, layer1, variation1) : f32vec3(uvMul2, layer2, variation2);
}

// `variation`: 0 for a texture which must stay as it is, like one picture of the whole map. Otherwise 1
// From the top layer down: `rest` is what the layers above leave visible. Hidden layers cost nothing.
void RoR_TerrainLayer(in sampler2DArray colourTex, in sampler2DArray normalTex, in sampler2DArray ormTex,
                      in f32vec2 uv0, in float uvMul, in float layer, in float variation, in float coverage,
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
        // In steps of a quarter, so that slabs and furrows go on from one patch to the next
        f32vec3 uv1 = f32vec3(pos + floor(sin(vec2(3.0, 7.0) * (index + layer)) * 4.0 + 0.5) * 0.25 * variation, layer);
        f32vec3 uv2 = f32vec3(pos + floor(sin(vec2(3.0, 7.0) * (index + 1.0 + layer)) * 4.0 + 0.5) * 0.25 * variation, layer);
        vec3 colour1 = TERRAIN_SAMPLE(colourTex, uv1, dx, dy).rgb;
        vec3 colour2 = TERRAIN_SAMPLE(colourTex, uv2, dx, dy).rgb;
        float blend = smoothstep(0.25, 0.75, patchValue - index - 0.25 * dot(colour1 - colour2, vec3_splat(1.0))); // Along the pattern
        float brightness = mix(1.0, 0.86 + 0.28 * (0.6 * RoR_ValueNoise(pos * 0.11 + layer) + 0.4 * RoR_ValueNoise(pos * 0.37)), variation);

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

#ifdef GROUND_PATCHES
// Leaves out the pixels which the other one, terrain or patch, has. See RoRLib_GroundSurface.glsl
void RoR_TerrainSelect(in f32vec4 isPatch, in f32vec4 area, in f32vec4 bounds, in sampler2D deformation,
#ifdef TERRAIN_SKY
                       in sampler2D snowTracks, in f32vec4 tracksArea, in float snowHeight,
#endif
                       in f32mat4 inverseView, in f32vec3 viewPos, out f32vec4 shape)
{
    f32vec2 pos = RoR_WorldPosition(inverseView, viewPos).xz;
    float snowTrack = 0.0;
#ifdef TERRAIN_SKY
    if (snowHeight > 0.004)
    {
        snowTrack = max(RoR_TrackAt(snowTracks, tracksArea, pos) - 0.012, 0.0);
    }
#endif
    shape = RoR_GroundShape(deformation, area, pos);
    RoR_GroundSelect(isPatch, area, bounds, pos, shape.x, snowTrack);
}

void RoR_TerrainTracks(in f32vec4 shape, in f32mat4 inverseView, in f32vec3 viewPos,
                       inout vec4 colour, inout vec3 orm, inout f32vec3 normal, inout f32vec3 groundNormal, out float mapUp)
{
    mapUp = mul(inverseView, FULL_VEC4(groundNormal, 0.0)).y; // Vertical part of the normal, without the tracks
    f32vec2 pos = RoR_WorldPosition(inverseView, viewPos).xz;
    float coverage = max(colour.a, TERRAIN_MIN_COVERAGE);
    colour.rgb = RoR_GroundColour(colour.rgb / coverage, shape, pos) * coverage;
    orm.x *= RoR_GroundOcclusion(shape.x);
    orm.y = mix(orm.y, 0.8 * coverage, saturate(shape.w));
    float pressed = max(shape.w, saturate(-shape.x * 25.0)); // The bumps of the layer are gone, too
    normal = RoR_GroundNormal(mix(normal, groundNormal, 0.6 * pressed), shape, inverseView);
    groundNormal = RoR_GroundNormal(groundNormal, shape, inverseView);
}
#endif

#ifdef TERRAIN_SKY
// `water`: see RoR_WaterAt(). Damp ground is darker and glossier, puddles lie in the hollows of level ground, snow covers it.
void RoR_TerrainWater(in f32vec4 water, in float lyingSnow, in sampler2D rainShelter, in f32vec4 shelterArea,
                      in sampler2D snowTracks, in f32vec4 tracksArea, in float snowHeight, in f32vec3 groundNormal, in f32vec3 viewPos, in f32mat4 inverseView,
#ifdef GROUND_PATCHES
                      in f32vec4 isPatch, in f32vec4 shape, in float mapUp,
#endif
                      inout vec4 colour, inout vec3 orm, inout f32vec3 normal)
{
    f32vec3 pos = RoR_WorldPosition(inverseView, viewPos);
    TERRAIN_BRANCH if (!RoR_IsDry(water, lyingSnow, pos))
    {
        float coverage = max(colour.a, TERRAIN_MIN_COVERAGE);
        float occlusion = orm.x / coverage;
        float roughness = orm.y / coverage;
        f32vec3 worldNormal = mul(inverseView, FULL_VEC4(groundNormal, 0.0)).xyz;
        float openSky = RoR_OpenSky(rainShelter, shelterArea, pos, worldNormal);
        f32vec4 waterHere = water;
        waterHere.xy *= openSky;
#ifdef GROUND_PATCHES
        // Water collects in the tracks first
        vec3 amount = RoR_WaterAt(waterHere, pos + f32vec3(0.0, shape.x, 0.0), worldNormal.y, occlusion - 5.0 * saturate(-shape.x));
#else
        vec3 amount = RoR_WaterAt(waterHere, pos, worldNormal.y, occlusion);
#endif
        float puddle = amount.y;

        // Water fills the pores: the rougher the ground, the darker it gets. It only shines above the sea.
        colour.rgb *= mix(1.0 - 0.45 * amount.x * roughness, 0.45, puddle);
        roughness = mix(roughness * (1.0 - 0.5 * amount.x * (1.0 - amount.z)), 0.06, puddle);
        orm = vec3(mix(occlusion, 1.0, puddle), roughness, orm.z / coverage * (1.0 - puddle)) * coverage;
        normal = normalize(mix(normal, groundNormal, puddle * 0.97));

#ifdef GROUND_PATCHES
        float snow = RoR_SnowAt(lyingSnow * openSky, water, pos, mapUp); // Old tracks get snowed in, their steep walls as well
#else
        float snow = RoR_SnowAt(lyingSnow * openSky, water, pos, worldNormal.y);
#endif
        vec3 track = vec3(0.0, 0.0, 0.0);
        TERRAIN_BRANCH if (snow > 0.0)
        {
            // A bit deeper than the snow was raised, see RoRLib_SnowHeight.glsl
#ifdef GROUND_PATCHES
            if (isPatch.x > 0.5)
            {
                track = RoR_SnowShape(snowTracks, tracksArea, snowHeight, pos.xz);
            }
            else
#endif
            {
                track = RoR_SnowTrack(snowTracks, tracksArea, max(1.25 * snowHeight, 0.03 * lyingSnow), inverseView, pos);
            }
            snow *= 1.0 - 0.5 * track.x;
        }
        colour.rgb = mix(colour.rgb, RoR_SnowColour(track.x) * coverage, snow);
        orm = mix(orm, vec3(1.0 - 0.3 * track.x, 0.75, 0.0) * coverage, snow);
        normal = normalize(mix(normal, groundNormal, snow * 0.8));
        normal = normalize(normal + mul(FULL_VEC4(track.y, 0.0, track.z, 0.0), inverseView).xyz * snow);
    }
}
#endif

#ifndef USE_FROXELS // See RoRLib_LightReach.glsl
#define CURRENT_LIGHT_COUNT LIGHT_COUNT
#define GET_LIGHT_INDEX(n) n
#endif

#if LIGHT_COUNT > 0
// The lists of lights are read where they are, see FFP_Lights() in SGXLib_PerPixelLighting.glsl
void RoR_TerrainLighting(
#ifdef SHADOWLIGHT_COUNT
                in float shadowFactor[SHADOWLIGHT_COUNT],
#endif
#ifdef USE_FROXELS
                in FroxelLights lights,
#endif
#ifdef TERRAIN_SKY
                in samplerCube skyLight,
                in f32mat4 inverseView,
#endif
                in vec4 colour,
                in vec3 orm,
                in f32vec3 normal,
                in f32vec3 groundNormal,
                in f32vec3 viewPos,
                in vec4 ambient,
                out vec4 result,
                out float skyShare)
{
    vec3 albedo = colour.rgb / max(colour.a, TERRAIN_MIN_COVERAGE);
    vec3 surface = orm / max(colour.a, TERRAIN_MIN_COVERAGE); // Occlusion, roughness, metal
    float roughness = clamp(surface.y, 0.045, 1.0);
    vec3 f0 = mix(vec3_splat(TERRAIN_REFLECTANCE), albedo, surface.z);

    f32vec3 view = -normalize(viewPos);
    float NoV = max(abs(dot(normal, view)), 0.0001);
    float a = roughness * roughness;
    float a2 = a * a;

    vec3 diffuse = ambient.rgb * surface.x;
#ifdef TERRAIN_SKY
    vec3 surroundings = RoR_SkyReflection(skyLight, inverseView, normal, view, roughness);
#else
    vec3 surroundings = ambient.rgb;
#endif
    vec3 specular = surroundings * surface.x * RoR_EnvironmentReflectance(f0, roughness, NoV);
    vec3 diffuseColour = albedo * (1.0 - surface.z);
    vec3 fromSky = diffuseColour * diffuse + specular;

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
        // Bumps throw shadows on each other: the lower the light, the less of them it reaches, and nothing at the horizon
        float NoL = min(saturate(dot(normal, light)), saturate(dot(groundNormal, light)) * TERRAIN_BUMP_LIGHT);
        if (NoL * atten > 0.0)
        {
            // Light colours may be above 1, but the diffuse light ends there, so the reflection must as well.
            vec3 incoming = light_diffuse_colour_power_scaled_array[i].rgb * (NoL * atten);
            diffuse += incoming;
            specular += min(incoming, vec3_splat(NoL * atten)) * RoR_Highlight(normal, view, light, NoL, NoV, a2, f0);
        }
    }
    skyShare = RoR_PackSkyShare(fromSky, diffuseColour * diffuse + specular);
    result = vec4(diffuseColour * RoR_LimitLight(diffuse, light_diffuse_colour_power_scaled_array[0].a) + specular, 1.0);
}
#endif
