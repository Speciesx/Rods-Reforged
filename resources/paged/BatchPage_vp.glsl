OGRE_NATIVE_GLSL_VERSION_DIRECTIVE
#include <OgreUnifiedShader.h>

// Vulkan only takes non-opaque uniforms inside a block (empty macros elsewhere)
OGRE_UNIFORMS_BEGIN
uniform mat4 worldViewProj;

#ifdef FADE
uniform vec4 camPos; // vec4: D3D11 would pack the next float into .w, which OGRE overwrites
uniform float fadeGap;
uniform float invisibleDist;
#endif

#ifdef ANIMATE
uniform float time;
#endif

#ifdef WIND
uniform mat4 world;
uniform vec4 wind; // x and z of its direction * strength (0 - 1), seconds (shared parameter set 'SceneWind', see gfx/SceneWind.h)
#endif
OGRE_UNIFORMS_END

MAIN_PARAMETERS

IN(vec4 vertex, POSITION)
#ifdef LIGHTING
IN(vec3 normal, NORMAL)
#endif
#ifdef VERTEXCOLOUR
IN(vec4 colour, COLOR)
#endif

IN(vec4 uv0, TEXCOORD0)
#ifdef INSTANCED
// where this tree stands: rows of a matrix, and its colour. See InstancedPage.h
IN(vec4 uv4, TEXCOORD4)
IN(vec4 uv5, TEXCOORD5)
IN(vec4 uv6, TEXCOORD6)
IN(vec4 uv7, TEXCOORD7)
#endif
#ifdef ANIMATE
IN(vec4 uv1, TEXCOORD1)
IN(vec4 uv2, TEXCOORD2)
#endif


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
#ifdef VERTEXCOLOUR
    oColour = colour;
#else
    oColour = vec4(1.0, 1.0, 1.0, 1.0);
#endif
#ifdef INSTANCED
    oColour *= uv7; // Alpha: how much of the tree is there
    vec4 position = vec4(dot(uv4, vertex), dot(uv5, vertex), dot(uv6, vertex), 1.0);
#else
    vec4 position = vertex;
#endif
#ifdef LIGHTING
#ifdef INSTANCED
    oNormal = vec3(dot(uv4.xyz, normal), dot(uv5.xyz, normal), dot(uv6.xyz, normal));
#else
    oNormal = normal;
#endif
#endif

#ifdef FADE
    //Fade out in the distance
    float dist = distance(camPos.xz, position.xz);
    oColour.a *= (invisibleDist - dist) / fadeGap;
#endif

    oUV = uv0;
#ifdef INSTANCED
    vec3 root = vec3(uv4.w, uv5.w, uv6.w);
    vec3 fromRoot = position.xyz - root;
    oUV.zw = vec2(fromRoot.x + 0.7 * fromRoot.z, fromRoot.y); // For dissolving
#endif
#ifdef WIND
    // The whole tree bends and sways, more at its top. Then the branches go up and down, and the leaves tremble.
    // Gusts run over the land: trees which stand together move together, but each at its own pace.
    vec3 place = mul(world, vec4(root, 1.0)).xyz;
    float strength = max(length(wind.xy), 0.0001);
    vec2 direction = wind.xy / strength;
    float phase = 6.2831853 * fract(0.137 * place.x + 0.291 * place.z);
    float gust = 0.6 + 0.4 * sin(0.05 * dot(place.xz, direction) - 0.8 * wind.z);
    float height = max(fromRoot.y, 0.0);
    float bend = 0.004 * height * height / (1.0 + 0.08 * height) * strength;
    position.xz += direction * (bend * (gust + 0.45 * sin(1.6 * wind.z + phase)));
    float reach = min(length(fromRoot.xz), 6.0);
    position.y += 0.035 * reach * strength * gust * sin(2.3 * wind.z + phase + 0.7 * (fromRoot.x + fromRoot.z));
#ifdef LEAVES
    float tremble = 0.07 * strength * gust * min(reach, 1.0);
    vec3 along = fromRoot * 3.0 + vec3(0.0, 2.0, 4.0) + 6.0 * wind.z;
    position.xyz += tremble * vec3(sin(along.y + phase), sin(along.z + phase), sin(along.x + phase));
#endif
#endif
	vec4 tmpPos = position;
#ifdef ANIMATE
    vec4 params = uv1;
    vec4 originPos = uv2;

	float radiusCoeff = params.x;
	float heightCoeff = params.y;
	float factorX = params.z;
	float factorY = params.w;

    /* 
    2 different methods are used to for the sin calculation :
    - the first one gives a better effect but at the cost of a few fps because of the 2 sines
    - the second one uses less ressources but is a bit less realistic

    a sin approximation could be use to optimize performances
    */
#   if 1
	tmpPos.y += sin(time + originPos.z + tmpPos.y + tmpPos.x) * radiusCoeff * radiusCoeff * factorY;
	tmpPos.x += sin(time + originPos.z ) * heightCoeff * heightCoeff * factorX;
#   else
	float sinval = sin(time + originPos.z );
	tmpPos.y += sinval * radiusCoeff * radiusCoeff * factorY;
	tmpPos.x += sinval * heightCoeff * heightCoeff * factorX;
#   endif
#endif

    gl_Position = mul(worldViewProj, tmpPos);
    oFogCoord = gl_Position.w;
#ifdef LIGHTING
    oPosition = vec4(position.xyz, gl_Position.w);
#endif
}