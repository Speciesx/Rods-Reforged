// This file is part of Rigs of Rods, see http://www.rigsofrods.org/ (GPLv3).
//
// Puddles and reflections, shared by the physically based ground and wet surfaces. Needs OgreUnifiedShader.h.

#ifndef RORLIB_WATER
#define RORLIB_WATER

#define MAX_HIGHLIGHT 5.0   // Of the sun in water: it may shine, but not turn whole puddles white
#define SHELTER_PIXELS 1024.0 // See `RainShelter`
#define SNOW_COLOUR vec3(0.88, 0.91, 0.95)
#define SKY_BLUR 5.0        // Mipmap for the roughest surface: 4 x 4 pixels per face

// For OGRE, `vec` and `mat` have half precision on Direct3D 11. A kilometer from the origin that's a grid of one meter.
#ifdef OGRE_HLSL
#define f32mat4 float4x4
#define FULL_VEC4 float4
#else
#define f32mat4 mat4
#define FULL_VEC4 vec4
#endif

// Dave Hoskins, "Hash without Sine"
float RoR_Hash(in f32vec2 p)
{
    f32vec3 p3 = fract(FULL_VEC4(p.x, p.y, p.x, 0.0).xyz * 0.1031); // With `f32vec3`, that would be no constructor on Vulkan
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

// World position of a pixel, in meters
f32vec3 RoR_WorldPosition(in f32mat4 inverseView, in f32vec3 viewPos)
{
    return mul(inverseView, FULL_VEC4(viewPos, 1.0)).xyz;
}

// Whether there is no water and no snow at `pos`, a quick test
bool RoR_IsDry(in f32vec4 water, in float snow, in f32vec3 pos)
{
    return water.x + water.y + snow <= 0.0 && pos.y > water.z + water.w;
}

// 1 = open sky, 0 = something is above. `area`: centre (X, Z), 1 / size and base of a `HeightMap` with `pixels` per side.
// `tolerance`: how much higher something must be to be above the surface and not a part of it.
float RoR_IsOpen(in sampler2D heights, in f32vec4 area, in float pixels, in f32vec3 pos, in float tolerance)
{
    f32vec2 uv = (pos.xz - area.xy) * area.z + 0.5;
    f32vec2 fromCentre = abs(uv - 0.5);
    if (max(fromCentre.x, fromCentre.y) > 0.495)
    {
        return 1.0;
    }
    f32vec2 texel = uv * pixels - 0.5;
    f32vec2 corner = (floor(texel) + 0.5) / pixels;
    f32vec2 f = fract(texel);
    float32_t height = pos.y - area.w + tolerance;
    float next = 1.0 / pixels;
    float a = (texture2DLod(heights, corner, 0.0).x <= height) ? 1.0 : 0.0;
    float b = (texture2DLod(heights, corner + vec2(next, 0.0), 0.0).x <= height) ? 1.0 : 0.0;
    float c = (texture2DLod(heights, corner + vec2(0.0, next), 0.0).x <= height) ? 1.0 : 0.0;
    float d = (texture2DLod(heights, corner + vec2(next, next), 0.0).x <= height) ? 1.0 : 0.0;
    return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);
}

// The same for the ground, roads and terrain objects. `area`: see `RainShelter::GetArea()`
float RoR_OpenSky(in sampler2D rainShelter, in f32vec4 area, in f32vec3 pos, in f32vec3 worldNormal)
{
    // Next to a wall, not right under the edge of its roof
    f32vec3 beside = pos + FULL_VEC4(worldNormal.x, 0.0, worldNormal.z, 0.0).xyz * 0.5;
    return RoR_IsOpen(rainShelter, area, SHELTER_PIXELS, beside, mix(1.4, 0.4, saturate(worldNormal.y))); // Steep surfaces must not shelter themselves
}

// How much of the surface is under snow. It stays where it's not too steep, and not where the waves are.
float RoR_SnowAt(in float snow, in f32vec4 water, in f32vec3 pos, in float up)
{
    float pattern = 0.6 * RoR_ValueNoise(pos.xz * 0.35) + 0.4 * RoR_ValueNoise(pos.xz * 1.7 + 5.1);
    float amount = snow * 1.4 * smoothstep(0.6, 0.85, up) * smoothstep(0.0, 0.3, pos.y - water.z - water.w);
    return smoothstep(pattern, pattern + 0.35, amount);
}

// How much the snow is pressed down, 0 - 1. The texture repeats itself. `area`: see `SnowTracks::GetArea()`
float RoR_TrackAt(in sampler2D snowTracks, in f32vec4 area, in f32vec2 pos)
{
    return texture2DLod(snowTracks, fract(pos * area.z), 0.0).x;
}

// Tracks in the snow, `depth` meters deep. Returns x = pressed, yz = the slope of the snow there.
// Looks along the view into the snow for where it meets the ground of the track.
vec3 RoR_SnowTrack(in sampler2D snowTracks, in f32vec4 area, in float depth, in f32mat4 inverseView, in f32vec3 pos)
{
    f32vec2 fromCentre = abs(pos.xz - area.xy) * area.z;
    float near = 1.0 - smoothstep(0.4, 0.46, max(fromCentre.x, fromCentre.y));
    if (near <= 0.0)
    {
        return vec3(0.0, 0.0, 0.0);
    }
    f32vec3 view = pos - mul(inverseView, FULL_VEC4(0.0, 0.0, 0.0, 1.0)).xyz;
    int steps = int(clamp(depth * 80.0, 8.0, 24.0)); // Deep tracks need smaller ones
    float down = 1.0 / float(steps);
    f32vec2 stepAlong = view.xz * (depth * down / max(-view.y, 0.12 * length(view)));
    f32vec2 p = pos.xz + (RoR_ValueNoise(pos.xz * 11.0) - 0.5) * 0.05; // Crumbled edges
    float level = 0.0;
    for (int i = 0; i < steps; ++i)
    {
        if (RoR_TrackAt(snowTracks, area, p) > level)
        {
            level += down;
            p += stepAlong;
        }
    }
    float e = 0.1; // One point of the map
    float dx = RoR_TrackAt(snowTracks, area, p + vec2(e, 0.0)) - RoR_TrackAt(snowTracks, area, p - vec2(e, 0.0));
    float dz = RoR_TrackAt(snowTracks, area, p + vec2(0.0, e)) - RoR_TrackAt(snowTracks, area, p - vec2(0.0, e));
    return vec3(RoR_TrackAt(snowTracks, area, p), dx * depth / (2.0 * e), dz * depth / (2.0 * e)) * near;
}

// The same where the shape is real, see RoRLib_Ground.glsl. `height`: meters, of the untouched snow
vec3 RoR_SnowShape(in sampler2D snowTracks, in f32vec4 area, in float height, in f32vec2 pos)
{
    float e = 0.1; // One point of the map
    float dx = RoR_TrackAt(snowTracks, area, pos + vec2(e, 0.0)) - RoR_TrackAt(snowTracks, area, pos - vec2(e, 0.0));
    float dz = RoR_TrackAt(snowTracks, area, pos + vec2(0.0, e)) - RoR_TrackAt(snowTracks, area, pos - vec2(0.0, e));
    return vec3(RoR_TrackAt(snowTracks, area, pos), dx * height / (2.0 * e), dz * height / (2.0 * e));
}

// Pressed snow is thinner and darker
vec3 RoR_SnowColour(in float pressed)
{
    return SNOW_COLOUR * (1.0 - 0.22 * pressed);
}

// Returns x = wetness, y = puddle, z = under the surface of the sea, all 0 - 1.
// `water`: x = wetness and y = puddles from the rain, z = height of the sea, w = how far above it the waves wet the shore.
// `up` is the vertical part of the normal. Everything uses the same pattern, so a puddle goes on where the road meets the ground.
vec3 RoR_WaterAt(in f32vec4 water, in f32vec3 pos, in float up, in float occlusion)
{
    float height = 0.55 * RoR_ValueNoise(pos.xz * 0.13) + 0.25 * RoR_ValueNoise(pos.xz * 0.61 + 3.7) + 0.2 * occlusion;
    float level = mix(0.3, 0.52, water.y) * smoothstep(0.96, 0.998, up); // Runs off from 16 to 4 degrees
    float puddle = smoothstep(0.0, 0.05, level - height + 0.025) * saturate(water.y * 10.0);

    float32_t aboveSea = pos.y - water.z;
    float reach = water.w * (0.5 + 0.5 * RoR_ValueNoise(pos.xz * 0.7));
    float shore = 1.0 - smoothstep(0.5 * reach, reach, aboveSea);
    float submerged = saturate(0.5 - 10.0 * aboveSea);
    return vec3(max(water.x, shore), puddle * (1.0 - submerged), submerged);
}

// What a surface reflects of the sky. The mipmaps are blurred like a rough surface does it.
vec3 RoR_SkyReflection(in samplerCube skyLight, in f32mat4 inverseView, in f32vec3 normal, in f32vec3 view, in float roughness)
{
    f32vec3 dir = mix(reflect(-view, normal), normal, roughness * roughness * roughness * roughness);
    dir = mul(inverseView, FULL_VEC4(dir, 0.0)).xyz;
    dir.y = max(dir.y, 0.02); // There is only sky, no ground
    return textureCubeLod(skyLight, normalize(vec3(dir.x, dir.y, -dir.z)), SKY_BLUR * roughness * (2.0 - roughness)).rgb;
}

// Karis 2014, "Physically Based Shading on Mobile"
vec3 RoR_EnvironmentReflectance(in vec3 f0, in float roughness, in float NoV)
{
    vec4 r = roughness * vec4(-1.0, -0.0275, -0.572, 0.022) + vec4(1.0, 0.0425, 1.04, -0.04);
    float a004 = min(r.x * r.x, exp2(-9.28 * NoV)) * r.x + r.y;
    vec2 ab = vec2(-1.04, 1.04) * a004 + r.zw;
    return f0 * ab.x + vec3_splat(ab.y);
}

// GGX with Smith shadowing. Light colours are meant for a diffuse term without 1/pi, so it's left out here, too.
vec3 RoR_Highlight(in f32vec3 normal, in f32vec3 view, in f32vec3 light, in float NoL, in float NoV, in float a2, in vec3 f0)
{
    f32vec3 h = normalize(view + light);
    float32_t NoH = saturate(dot(normal, h));
    float LoH = saturate(dot(light, h));
    float32_t d = (NoH * a2 - NoH) * NoH + 1.0;
    float shadowing = 0.5 / (NoL * sqrt(NoV * NoV * (1.0 - a2) + a2) + NoV * sqrt(NoL * NoL * (1.0 - a2) + a2));
    vec3 fresnel = f0 + (vec3_splat(1.0) - f0) * pow(1.0 - LoH, 5.0);
    return fresnel * min(a2 / (d * d) * shadowing, MAX_HIGHLIGHT);
}

#endif
