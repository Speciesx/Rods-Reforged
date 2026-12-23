OGRE_NATIVE_GLSL_VERSION_DIRECTIVE
// This file is part of Rigs of Rods, see http://www.rigsofrods.org/ (GPLv3).
//
// Falling snow, see `Snowflakes`. Each flake belongs to a box around the camera. What leaves it on one side comes in again
// on the other, so the flakes stay where they are in the world when the camera moves, and nothing has to be simulated.

#include <OgreUnifiedShader.h>
#include "RoRLib_Water.glsl"

SAMPLER2D(rainShelter, 0);
SAMPLER2D(vehicleHeights, 1);

OGRE_UNIFORMS(
    uniform mat4 view;
    uniform mat4 proj;
    uniform vec4 camera;
    uniform vec4 viewport;
    uniform vec4 fogParams;
    uniform vec4 drift;         // How far the snow has moved: x, y, z. w = seconds
    uniform vec4 motion;        // How far a flake moves in the picture while the shutter is open. w = fog mode
    uniform vec4 appearance;    // Size, opacity, height of the sea
    uniform vec4 skyLight;
    uniform vec4 shelterArea;   // See `RainShelter::GetArea()`
    uniform vec4 toVehicle[3];  // Rows of a matrix. The vehicle with the camera inside, see `SnowCover`
    uniform vec4 vehicleMap;    // 1 / size, 0 if there is none
    uniform vec4 lightPosition[8];
    uniform vec4 lightDirection[8];
    uniform vec4 lightColour[8];
    uniform vec4 lightAttenuation[8];
    uniform vec4 lightSpot[8];
)

#define NEAR_BLUR 0.9           // Meters. What is closer to the camera is out of focus, and gone at a quarter of that
#define MIN_PIXELS 1.0          // Radius. Smaller ones would only flicker

// 1 where something is above
float32_t IsBelow(in f32vec2 uv, in float32_t height, in float32_t top)
{
    f32vec2 fromCentre = abs(uv - 0.5);
    return (max(fromCentre.x, fromCentre.y) < 0.495 && height < top) ? 1.0 : 0.0;
}

float32_t IsInVehicle(in f32vec3 pos)
{
    f32vec4 pos1 = FULL_VEC4(pos, 1.0);
    f32vec2 uv = FULL_VEC4(dot(toVehicle[0], pos1), dot(toVehicle[2], pos1), 0.0, 0.0).xy * vehicleMap.x + 0.5;
    return IsBelow(uv, dot(toVehicle[1], pos1) - 0.03, texture2DLod(vehicleHeights, uv, 0.0).x);
}

MAIN_PARAMETERS
IN(vec4 vertex, POSITION)       // Somewhere in the box, 0 - 1
IN(vec4 uv0, TEXCOORD0)         // Corner of the flake: along (0, 1) and across (-1, 1) its motion. Half size of the box, random number
OUT(vec4 shape, TEXCOORD0)      // Position in the flake in units of its radius, length of its motion, random number
OUT(vec4 colour, TEXCOORD1)
MAIN_DECLARATION
{
    float32_t reach = uv0.z;
    float32_t random = uv0.w;
    float32_t random2 = fract(random * 57.31);
    float32_t random3 = fract(random * 193.7);

    // Speeds and frequencies come in steps, so that `drift` may start again at zero, see `Snowflakes::Update()`
    float32_t fallSpeed = (5.0 + floor(random2 * 7.0)) / 8.0;
    f32vec3 moved = drift.xyz * FULL_VEC4(1.0, fallSpeed, 1.0, 0.0).xyz;
    f32vec3 fromCamera = (fract((vertex.xyz * 2.0 * reach + moved - camera.xyz) / (2.0 * reach) + 0.5) - 0.5) * 2.0 * reach;
    f32vec3 border = abs(fromCamera) / reach;
    float32_t visible = 1.0 - smoothstep(0.75, 1.0, max(border.x, max(border.y, border.z)));

    // They don't fall straight: each one tumbles, and gusts take whole groups along
    f32vec3 pos = fromCamera + camera.xyz;
    float32_t angle = drift.w * (3.0 + floor(random3 * 6.0)) * 0.25 + random * 40.0;
    float32_t place = pos.x * 0.21 + pos.z * 0.17 + pos.y * 0.35;
    float32_t wide = 0.05 + 0.16 * random2;
    pos += FULL_VEC4(sin(angle) * wide + 0.35 * sin(drift.w * 0.5 + place), 0.05 * sin(2.0 * angle), cos(angle) * wide + 0.35 * cos(drift.w * 0.75 + place * 1.3), 0.0).xyz;

    // Nothing under roofs and bridges, in the sea and in the vehicle
    f32vec2 shelterUv = (pos.xz - shelterArea.xy) * shelterArea.z + 0.5;
    visible *= 1.0 - IsBelow(shelterUv, pos.y - shelterArea.w, texture2DLod(rainShelter, shelterUv, 0.0).x);
    visible *= (pos.y > appearance.z) ? 1.0 : 0.0;
    f32vec3 before = pos - motion.xyz;
    if (vehicleMap.x > 0.0)
    {
        visible *= (1.0 - IsInVehicle(pos)) * (1.0 - IsInVehicle(before));
    }

    // From where it was to where it is
    f32vec3 viewPos = mul(view, FULL_VEC4(pos, 1.0)).xyz;
    f32vec3 viewBefore = mul(view, FULL_VEC4(before, 1.0)).xyz;
    float32_t dist = max(-viewPos.z, 0.05);
    float32_t distBefore = max(-viewBefore.z, 0.05);
    float32_t nearest = min(-viewPos.z, -viewBefore.z);
    visible *= smoothstep(0.25 * NEAR_BLUR, NEAR_BLUR, nearest);

    float32_t realRadius = appearance.x * mix(0.005, 0.015, random3 * random3);
    float32_t pixel = 2.0 / (proj[1][1] * viewport.y); // Its size, one meter away
    float32_t radius = max(realRadius + 0.004 * saturate(1.0 - nearest / (3.0 * NEAR_BLUR)), MIN_PIXELS * abs(pixel) * dist);
    visible *= mix(0.55, 1.0, saturate(realRadius / radius)); // More of them share the pixel than we have

    f32vec2 path = viewPos.xy - viewBefore.xy * (dist / distBefore);
    float32_t pathLength = length(path);
    f32vec2 along = (pathLength > 0.0001) ? path / pathLength : FULL_VEC4(0.0, 1.0, 0.0, 0.0).xy;
    f32vec2 across = FULL_VEC4(-along.y, along.x, 0.0, 0.0).xy;
    float32_t tail = pathLength / radius;
    visible *= pow(2.0 / (2.0 + tail), 0.55); // The same light on more pixels

    f32vec3 corner = (uv0.x > 0.5) ? viewPos : viewBefore;
    float32_t size = radius * ((uv0.x > 0.5) ? 1.0 : distBefore / dist);
    corner.xy += (along * (uv0.x * 2.0 - 1.0) + across * uv0.y) * size;

    // Fog hides them like everything else
    float32_t fog = 1.0;
    if (motion.w > 2.5)      { fog = saturate((fogParams.z - dist) * fogParams.w); }
    else if (motion.w > 1.5) { fog = exp(-dist * dist * fogParams.x * fogParams.x); }
    else if (motion.w > 0.5) { fog = exp(-dist * fogParams.x); }

    // Headlights and lamps
    f32vec3 light = skyLight.xyz;
    for (int i = 0; i < 8; ++i)
    {
        if (lightPosition[i].w > 0.5)
        {
            f32vec3 toLight = lightPosition[i].xyz - pos;
            float32_t lightDist = max(length(toLight), 0.01);
            f32vec4 falloff = lightAttenuation[i];
            if (lightDist < falloff.x)
            {
                float32_t strength = 1.0 / (falloff.y + falloff.z * lightDist + falloff.w * lightDist * lightDist);
                float32_t rho = dot(-toLight / lightDist, lightDirection[i].xyz);
                float32_t cone = saturate((rho - lightSpot[i].y) / max(lightSpot[i].x - lightSpot[i].y, 0.0001));
                strength *= (lightSpot[i].w > 0.5) ? cone : 1.0;
                light += lightColour[i].xyz * strength;
            }
        }
    }

    // At night, those without light would be black dots in front of what is lit
    visible *= saturate(0.25 + 3.0 * max(light.x, max(light.y, light.z)));

    visible *= appearance.y * fog;
    gl_Position = mul(proj, FULL_VEC4(corner, 1.0));
    if (visible < 0.01 || nearest < 0.1)
    {
        gl_Position = FULL_VEC4(0.0, 0.0, -10.0, 1.0); // Outside of the picture, with all its corners
    }
    shape = FULL_VEC4(uv0.x * (tail + 2.0) - 1.0, uv0.y, tail, random);
    colour = FULL_VEC4(min(light, FULL_VEC4(1.0, 1.0, 1.0, 1.0).xyz), visible);
}
