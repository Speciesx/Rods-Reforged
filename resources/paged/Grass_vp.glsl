OGRE_NATIVE_GLSL_VERSION_DIRECTIVE
#include <OgreUnifiedShader.h>

// Vulkan only takes non-opaque uniforms inside a block (empty macros elsewhere)
OGRE_UNIFORMS_BEGIN
#ifdef ANIMATE
uniform float time;
uniform float frequency;
uniform vec4 direction;
#endif

#ifdef FADETECH_GROW
uniform float grassHeight;
#endif

uniform mat4 worldViewProj;
uniform vec4 camPos; // vec4: D3D11 would pack the next float into .w, which OGRE overwrites
uniform float fadeRange;
#if defined(GRASSTECH_SPRITE) && defined(SHADOW_CASTER)
uniform vec4 lightPos;
#endif
OGRE_UNIFORMS_END

MAIN_PARAMETERS

IN(vec4 vertex, POSITION)
#ifdef GRASSTECH_SPRITE
IN(vec4 normal, NORMAL)
#endif
IN(vec4 colour, COLOR)
IN(vec4 uv0, TEXCOORD0)

OUT(vec4 oUV, TEXCOORD0)
OUT(vec4 oColour, TEXCOORD1)
OUT(float oFogCoord, TEXCOORD2)
#ifdef LIGHTING
// lit per pixel, see Default_fp.glsl
OUT(vec4 oPosition, TEXCOORD3) // w = distance from the camera along its view
OUT(vec3 oNormal, TEXCOORD4)
#endif

MAIN_DECLARATION
{
    vec4 color = colour;
    vec4 position = vertex;
    float dist = distance(camPos.xz, position.xz);

#ifdef LIGHTING
    // grass is lit like the ground it grows on (normal up)
    oNormal = vec3(0.0, 1.0, 0.0);
#endif

#ifdef FADETECH_ALPHA
    //Fade out in the distance
    color.w = 2.0 - (2.0 * dist / fadeRange);
#else
    color.w = 1.0;
#endif

#ifdef GRASSTECH_SPRITE
#ifdef SHADOW_CASTER
    //Face the light: seen from the side, they would have no shadow
    vec3 dirVec = position.xyz - lightPos.xyz;
#else
    //Face the camera
    vec3 dirVec = position.xyz - camPos.xyz;
#endif
    vec3 p = normalize(cross(vec3(0.0,1.0,0.0), dirVec));
    position += vec4(p.x * normal.x, normal.y, p.z * normal.x, 0.0);
#endif

#ifdef ANIMATE
    if (uv0.y == 0.0)
    {
        //Wave grass in breeze
        position += direction * sin(time + vertex.x * frequency);
    }
#endif

#if defined(BLEND) && defined(ANIMATE)
    else
    {
#elif defined(BLEND)
    if (uv0.y != 0.0)
    {
#endif
#ifdef BLEND
        //Blend the base of nearby grass into the terrain
        color.w = clamp(color.w, 0.0, 1.0) * 4.0 * ((dist / fadeRange) - 0.1);
    }
#endif

#ifdef FADETECH_GROW
    position.y -= grassHeight * clamp((2.0 * dist / fadeRange) - 1.0, 0.0, 1.0);
#endif

    gl_Position = mul(worldViewProj, position);
    oColour = color;
    oUV = uv0;
    oFogCoord = gl_Position.w;
#ifdef LIGHTING
    oPosition = vec4(vertex.xyz, gl_Position.w);
#endif
}