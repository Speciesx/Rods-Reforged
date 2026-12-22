// This file is part of Rigs of Rods, see http://www.rigsofrods.org/ (GPLv3).
//
// Snow on vehicles, see `SnowCover`. The colour is that of lit snow already, this only says where it is.

#include "RoRLib_Water.glsl"

#define COVER_PIXELS 512.0 // See `SnowCover`

// `cover`: amount, 1 / size of the map, alpha limit, how much the shape may differ from that in the map. `worldUp` is in view space, the rows lead from there to the vehicle.
void RoR_SnowCover(in f32vec4 cover, in f32vec4 worldUp, in f32vec4 rowX, in f32vec4 rowY, in f32vec4 rowZ, in sampler2D heights,
                   in f32vec3 surfaceNormal, in f32vec3 viewPos, inout vec4 colour)
{
    f32vec3 normal = normalize(surfaceNormal);
    if (dot(normal, viewPos) > 0.2 * length(viewPos))
    {
        normal = -normal; // Single plates seen from behind, e.g. a roof from below
    }
    float up = dot(normal, worldUp.xyz);
    f32vec4 viewPos1 = FULL_VEC4(viewPos, 1.0);
    f32vec3 pos = FULL_VEC4(dot(rowX, viewPos1), dot(rowY, viewPos1), dot(rowZ, viewPos1), 0.0).xyz;
    f32vec3 vehicleNormal = FULL_VEC4(dot(rowX.xyz, normal), dot(rowY.xyz, normal), dot(rowZ.xyz, normal), 0.0).xyz;

    // Windscreens are close above the dashboard: no more tolerance than what the slope makes within the size of a pixel
    float pixel = 1.0 / (cover.y * COVER_PIXELS);
    float level = clamp(vehicleNormal.y, 0.05, 1.0);
    float tolerance = cover.w + 1.5 * pixel * sqrt(1.0 - level * level) / level;
    float openSky = RoR_IsOpen(heights, FULL_VEC4(0.0, 0.0, cover.y, 0.0), COVER_PIXELS, pos + vehicleNormal * pixel, tolerance);
    float snow = RoR_SnowAt(cover.x * openSky, FULL_VEC4(0.0, 0.0, -1000.0, 0.0), pos * 3.0, up);
    colour.a = (colour.a >= cover.z) ? 0.95 * snow : 0.0;
}
