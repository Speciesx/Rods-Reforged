// This file is part of Rigs of Rods, see http://www.rigsofrods.org/ (GPLv3).
//
// Lying snow lifts the picture of the terrain, not the ground itself: wheels sink in. Vertex shader, see `TerrainPbrMaterial`.

#include "RoRLib_Water.glsl"
#ifdef GROUND_PATCHES
#include "RoRLib_Ground.glsl"
#endif

#define SNOW_NEAR 50.0       // Meters from the camera: from there on it gets lower,
#define SNOW_FAR 80.0        // and here it's gone. The shelter map must reach further

// Meters, how much snow lies at a point of the terrain. `snowHeight`: where nothing prevents it. `spacing`: meters between the points
float RoR_SnowLift(in f32vec3 pos, in f32vec3 camera, in f32vec4 water, in float snowHeight, in sampler2D rainShelter, in f32vec4 shelterArea,
                   in sampler2D globalNormal, in f32vec2 uv, in float spacing)
{
    float32_t dist = length(pos - camera);
    if (snowHeight <= 0.0 || dist >= SNOW_FAR)
    {
        return 0.0;
    }
    float up = normalize(texture2DLod(globalNormal, uv, 0.0).xyz * 2.0 - 1.0).y;
    float height = snowHeight * (1.0 - smoothstep(SNOW_NEAR, SNOW_FAR, dist)) * smoothstep(0.6, 0.85, up)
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
    return height;
}

// `clipPos` is moved along
void RoR_SnowHeight(in f32mat4 world, in f32mat4 viewProj, in f32vec3 camera, in f32vec4 position, in f32vec4 water, in float snowHeight,
                    in sampler2D rainShelter, in f32vec4 shelterArea, in sampler2D globalNormal, in f32vec2 uv, in float spacing,
#ifdef GROUND_PATCHES
                    in f32vec4 isPatch, in f32vec4 groundArea, in f32vec4 groundBounds, in f32vec2 delta, in f32vec4 grid,
                    in sampler2D snowTracks, in f32vec4 tracksArea,
#endif
                    inout f32vec4 clipPos, out float height)
{
    f32vec3 pos = mul(world, position).xyz;
    height = 0.0;
#ifdef GROUND_PATCHES
    if (isPatch.x > 0.5)
    {
        // The snow must be where that of the terrain is, which only knows its own points: the same between the corners of the same
        // triangle, see TerrainGeometryManager::getHeightAtTerrainPosition(). `grid`: cells per side, their size in meters
        f32vec2 cellPos = f32vec2(uv.x, 1.0 - uv.y) * grid.x;
        f32vec2 cell = min(floor(cellPos), f32vec2(grid.x - 1.0, grid.x - 1.0));
        f32vec2 f = cellPos - cell;
        f32vec4 weights; // Of the corners (0, 0), (1, 0), (1, 1), (0, 1)
        if (mod(cell.y, 2.0) > 0.5)
        {
            weights = (1.0 - f.y > f.x) ? FULL_VEC4(1.0 - f.x - f.y, f.x, 0.0, f.y) : FULL_VEC4(0.0, 1.0 - f.y, f.x + f.y - 1.0, 1.0 - f.x);
        }
        else
        {
            weights = (f.y > f.x) ? FULL_VEC4(1.0 - f.y, 0.0, f.x, f.y - f.x) : FULL_VEC4(1.0 - f.x, f.x - f.y, f.y, 0.0);
        }
        float32_t packedX = floor(delta.y / 4096.0);
        f32vec2 slope = f32vec2(packedX, delta.y - packedX * 4096.0) / 256.0 - 8.0;
        for (int i = 0; i < 4; ++i)
        {
            float32_t weight = (i == 0) ? weights.x : (i == 1) ? weights.y : (i == 2) ? weights.z : weights.w;
            if (weight > 0.0001)
            {
                f32vec2 corner = cell + f32vec2((i == 1 || i == 2) ? 1.0 : 0.0, (i >= 2) ? 1.0 : 0.0);
                f32vec2 way = f32vec2(corner.x - cellPos.x, cellPos.y - corner.y) * grid.y;
                f32vec3 cornerPos = pos + f32vec3(way.x, dot(slope, way), way.y);
                height += weight * RoR_SnowLift(cornerPos, camera, water, snowHeight, rainShelter, shelterArea, globalNormal,
                    f32vec2(corner.x, grid.x - corner.y) / grid.x, spacing);
            }
        }
        float track = RoR_TrackAt(snowTracks, tracksArea, pos.xz) * RoR_GroundFade(groundArea, groundBounds, pos.xz);
        clipPos += mul(viewProj, FULL_VEC4(0.0, height * (1.0 - track), 0.0, 0.0));
        return;
    }
#endif
    height = RoR_SnowLift(pos, camera, water, snowHeight, rainShelter, shelterArea, globalNormal, uv, spacing);
    clipPos += mul(viewProj, FULL_VEC4(0.0, height, 0.0, 0.0));
}
