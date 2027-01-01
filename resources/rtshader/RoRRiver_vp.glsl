OGRE_NATIVE_GLSL_VERSION_DIRECTIVE
// This file is part of Rigs of Rods, see http://www.rigsofrods.org/ (GPLv3).
//
// Flowing water, see `RiverWater`.

#include <OgreUnifiedShader.h>
#include "RoRLib_Water.glsl"

OGRE_UNIFORMS(
    uniform mat4 world;
    uniform mat4 viewProj;
    uniform vec4 ambient;
    uniform vec4 lightPosition[8];
    uniform vec4 lightDirection[8];
    uniform vec4 lightColour[8];
    uniform vec4 lightAttenuation[8];
    uniform vec4 lightSpot[8];
)

MAIN_PARAMETERS
IN(vec4 vertex, POSITION)
IN(vec4 uv0, TEXCOORD0)         // Flow in X and Z (meters per second), depth, how much water there is
IN(vec4 uv1, TEXCOORD1)         // Slope, foam, clarity, how rough the water is (as a slope)
IN(vec4 uv2, TEXCOORD2)         // Its own colour, multiplied by w = how much of it there is
OUT(f32vec4 place, TEXCOORD0)   // World position, clarity
OUT(f32vec4 current, TEXCOORD1) // Flow in X and Z, depth, how much water there is
OUT(f32vec4 light, TEXCOORD2)   // On the foam. w = foam
OUT(f32vec4 surface, TEXCOORD3) // Normal without waves. w = how rough the water is
OUT(f32vec4 tint, TEXCOORD4)    // Own colour
MAIN_DECLARATION
{
    f32vec3 pos = mul(world, FULL_VEC4(vertex.xyz, 1.0)).xyz;
    gl_Position = mul(viewProj, FULL_VEC4(pos, 1.0));
    place = FULL_VEC4(pos, uv1.z);
    current = uv0;
    tint = uv2;

    f32vec2 dir = uv0.xy / max(length(uv0.xy), 0.0001);
    surface = FULL_VEC4(normalize(FULL_VEC4(dir.x * uv1.x, 1.0, dir.y * uv1.x, 0.0).xyz), uv1.w);

    f32vec3 lit = ambient.xyz;
    for (int i = 0; i < 8; ++i)
    {
        if (lightPosition[i].w < 0.5) // The sun, or none
        {
            lit += lightColour[i].xyz * saturate(lightPosition[i].y);
        }
        else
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
                lit += lightColour[i].xyz * strength * saturate(0.3 + toLight.y / lightDist);
            }
        }
    }
    light = FULL_VEC4(min(lit, FULL_VEC4(1.0, 1.0, 1.0, 1.0).xyz), uv1.y);
}
