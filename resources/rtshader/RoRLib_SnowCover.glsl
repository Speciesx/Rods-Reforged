// This file is part of Rigs of Rods, see http://www.rigsofrods.org/ (GPLv3).
//
// Snow on vehicles, see `SnowCover`. The colour is that of lit snow already, this only says where it is.

#define SHELTER_PIXELS 256.0
#define SHELTER_WALL 0.05
#define SHELTER_STEP 0.12
#define SHELTER_STEP_WALL 0.4
#include "RoRLib_Water.glsl"

// `cover`: amount, 1 / size of the map, alpha limit. `worldUp` is in view space, the rows lead from there to the vehicle.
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
    float openSky = RoR_OpenSky(heights, FULL_VEC4(0.0, 0.0, cover.y, 0.0), pos, vehicleNormal);
    float snow = RoR_SnowAt(cover.x * openSky, FULL_VEC4(0.0, 0.0, -1000.0, 0.0), pos * 3.0, up);
    colour.a = (colour.a >= cover.z) ? 0.95 * snow : 0.0;
}
