// This file is part of Rigs of Rods, see http://www.rigsofrods.org/ (GPLv3).
//
// Tracks in soft ground. Fine meshes ("patches") show them near the camera, and the terrain leaves out its pixels there. Further
// away, only the light shows the shape. See `GroundPatches`.

#ifndef RORLIB_GROUND
#define RORLIB_GROUND

#include "RoRLib_Water.glsl"

#define GROUND_FADE_START 60.0  // Meters from the camera: from there on the tracks get flatter,
#define GROUND_FADE_END 88.0    // and here there are no more patches. See `GroundPatches::REACH`
#define GROUND_POINT 0.1        // Meters between the points of the map
#define GROUND_MIN_HEIGHT 0.0015

// `area`: camera (X, Z), 1 / size of the map, which repeats itself. `bounds`: corners of where patches can be
float RoR_GroundFade(in f32vec4 area, in f32vec4 bounds, in f32vec2 pos)
{
    if (pos.x < bounds.x || pos.y < bounds.y || pos.x > bounds.z || pos.y > bounds.w)
    {
        return 0.0;
    }
    return 1.0 - smoothstep(GROUND_FADE_START, GROUND_FADE_END, length(pos - area.xy));
}

// Meters, see `GroundDeformation::UNITS`
float32_t RoR_DecodeGround(in f32vec4 texel)
{
    return (texel.x * 65535.0 - 32768.0) / 20000.0;
}

float32_t RoR_GroundHeight(in sampler2D deformation, in f32vec4 area, in f32vec2 pos)
{
    return RoR_DecodeGround(texture2DLod(deformation, fract(pos * area.z), 0.0));
}

// Moves the points of a patch. `isPatch.x`: 1 for patches, 0 for the terrain. `delta.x`: meters
void RoR_GroundVertex(in f32mat4 world, in f32mat4 viewProj, in f32vec4 isPatch, in f32vec4 area, in f32vec4 bounds,
                      in f32vec4 position, in f32vec2 delta, inout f32vec4 clipPos)
{
    if (isPatch.x > 0.5)
    {
        f32vec2 pos = mul(world, position).xz;
        clipPos += mul(viewProj, FULL_VEC4(0.0, delta.x * RoR_GroundFade(area, bounds, pos), 0.0, 0.0));
    }
}

// x = height, yz = slope, w = how much bare earth can be seen
f32vec4 RoR_GroundShape(in sampler2D deformation, in f32vec4 area, in f32vec2 pos)
{
    f32vec2 fromCentre = abs(pos - area.xy) * area.z;
    float near = 1.0 - smoothstep(0.4, 0.46, max(fromCentre.x, fromCentre.y));
    if (near <= 0.0)
    {
        return FULL_VEC4(0.0, 0.0, 0.0, 0.0);
    }
    f32vec4 texel = texture2DLod(deformation, fract(pos * area.z), 0.0);
    float32_t e = GROUND_POINT;
    float32_t dx = RoR_GroundHeight(deformation, area, pos + f32vec2(e, 0.0)) - RoR_GroundHeight(deformation, area, pos - f32vec2(e, 0.0));
    float32_t dz = RoR_GroundHeight(deformation, area, pos + f32vec2(0.0, e)) - RoR_GroundHeight(deformation, area, pos - f32vec2(0.0, e));
    return FULL_VEC4(RoR_DecodeGround(texel), dx / (2.0 * e), dz / (2.0 * e), texel.y) * near;
}

#endif
