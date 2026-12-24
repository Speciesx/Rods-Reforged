// This file is part of Rigs of Rods, see http://www.rigsofrods.org/ (GPLv3).
//
// Tracks in soft ground, the pixels. See RoRLib_Ground.glsl.

#ifndef RORLIB_GROUND_SURFACE
#define RORLIB_GROUND_SURFACE

#include "RoRLib_Ground.glsl"

#define GROUND_DIRT vec3(0.19, 0.135, 0.09)

// The terrain has no pixels where the patches show a track. `snowTrack`: above 0 if there is one in the snow
void RoR_GroundSelect(in f32vec4 isPatch, in f32vec4 area, in f32vec4 bounds, in f32vec2 pos, in float32_t height, in float snowTrack)
{
    float fade = RoR_GroundFade(area, bounds, pos);
    bool isMoved = abs(height) * fade > GROUND_MIN_HEIGHT || snowTrack > 0.0;
    if ((isPatch.x > 0.5) ? fade <= 0.0 : (fade > 0.0 && isMoved))
    {
        discard;
    }
}

// In a rut there is less light from the sky
float RoR_GroundOcclusion(in float32_t height)
{
    return 1.0 - 0.45 * saturate(-height * 2.5);
}

// Earth instead of what grew on it, and a bit darker: it's damp below the surface
vec3 RoR_GroundColour(in vec3 colour, in f32vec4 shape, in f32vec2 pos)
{
    float crumbs = 0.75 + 0.3 * RoR_ValueNoise(pos * 9.0) + 0.2 * RoR_ValueNoise(pos * 27.0);
    colour *= 1.0 - 0.18 * saturate(-shape.x * 12.0);
    return mix(colour, GROUND_DIRT * crumbs, 0.85 * saturate(shape.w));
}

// In view space
f32vec3 RoR_GroundNormal(in f32vec3 normal, in f32vec4 shape, in f32mat4 inverseView)
{
    return normalize(normal + mul(FULL_VEC4(-shape.y, 0.0, -shape.z, 0.0), inverseView).xyz);
}

// For OGRE's material of the terrain
void RoR_GroundSurface(in f32vec4 isPatch, in f32vec4 area, in f32vec4 bounds, in sampler2D deformation, in f32mat4 inverseView,
                       in f32vec3 viewPos, inout vec3 normal, inout vec4 colour)
{
    f32vec2 pos = RoR_WorldPosition(inverseView, viewPos).xz;
    f32vec4 shape = RoR_GroundShape(deformation, area, pos);
    RoR_GroundSelect(isPatch, area, bounds, pos, shape.x, 0.0);
    normal = RoR_GroundNormal(normal, shape, inverseView);
    colour.rgb = RoR_GroundColour(colour.rgb, shape, pos) * RoR_GroundOcclusion(shape.x);
    colour.a *= 1.0 - saturate(shape.w); // Earth doesn't shine
}

#endif
