// This file is part of Rigs of Rods, see http://www.rigsofrods.org/ (GPLv3).
//
// Lying snow lifts the picture of the terrain, not the ground itself: wheels sink in. Vertex shader, see `TerrainPbrMaterial`.

#include "RoRLib_Water.glsl"

#define SNOW_HEIGHT 0.08     // Meters
#define SNOW_NEAR 50.0       // Meters from the camera: from there on it gets lower,
#define SNOW_FAR 80.0        // and here it's gone. The shelter map must reach further

// `spacing`: meters between the points of the terrain. `clipPos` is moved along.
void RoR_SnowHeight(in f32mat4 world, in f32mat4 viewProj, in f32vec3 camera, in f32vec4 position, in f32vec4 water, in float lyingSnow,
                    in sampler2D rainShelter, in f32vec4 shelterArea, in sampler2D globalNormal, in f32vec2 uv, in float spacing,
                    inout f32vec4 clipPos, out float height)
{
    f32vec3 pos = mul(world, position).xyz;
    float32_t dist = length(pos - camera);
    height = 0.0;
    if (lyingSnow > 0.0 && dist < SNOW_FAR)
    {
        float up = normalize(texture2DLod(globalNormal, uv, 0.0).xyz * 2.0 - 1.0).y;
        height = SNOW_HEIGHT * lyingSnow * (1.0 - smoothstep(SNOW_NEAR, SNOW_FAR, dist)) * smoothstep(0.6, 0.85, up)
            * smoothstep(0.0, 0.3, pos.y - water.z - water.w);

        // Not near roads and objects, it would cover those which lie flat on the ground
        f32vec2 centre = (pos.xz - shelterArea.xy) * shelterArea.z + 0.5;
        float32_t ground = pos.y - shelterArea.w - 0.15;
        float next = 0.5 * spacing * shelterArea.z;
        for (int x = -2; x <= 2; ++x)
        {
            for (int z = -2; z <= 2; ++z)
            {
                if (texture2DLod(rainShelter, centre + vec2(float(x), float(z)) * next, 0.0).x > ground)
                {
                    height = 0.0;
                }
            }
        }
        clipPos += mul(viewProj, FULL_VEC4(0.0, height, 0.0, 0.0));
    }
}
