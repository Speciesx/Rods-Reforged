#include <OgreUnifiedShader.h>

// Vulkan only takes non-opaque uniforms inside a block (empty macros elsewhere)
OGRE_UNIFORMS_BEGIN
uniform mat4 worldViewProj;

#ifdef LIGHTING
uniform vec4 lightPosition[PAGED_MAX_LIGHTS];
uniform vec4 lightDiffuseColour[PAGED_MAX_LIGHTS];
uniform vec4 lightAttenuation[PAGED_MAX_LIGHTS];
uniform vec4 lightDirection[PAGED_MAX_LIGHTS];
uniform vec4 spotlightParams[PAGED_MAX_LIGHTS];
uniform vec4 lightAmbient;
#endif

#ifdef FADE
uniform vec4 camPos; // vec4: D3D11 would pack the next float into .w, which OGRE overwrites
uniform float fadeGap;
uniform float invisibleDist;
#endif

#ifdef ANIMATE
uniform float time;
#endif
OGRE_UNIFORMS_END

#ifdef LIGHTING
#include "PagedLighting.glsl"
#endif

MAIN_PARAMETERS

IN(vec4 vertex, POSITION)
#ifdef LIGHTING
IN(vec3 normal, NORMAL)
#endif
#ifdef VERTEXCOLOUR
IN(vec4 colour, COLOR)
#endif

IN(vec4 uv0, TEXCOORD0)
#ifdef ANIMATE
IN(vec4 uv1, TEXCOORD1)
IN(vec4 uv2, TEXCOORD2)
#endif


OUT(vec4 oUV, TEXCOORD0)
OUT(vec4 oColour, TEXCOORD1)
OUT(float oFogCoord, TEXCOORD2)
MAIN_DECLARATION
{
#ifdef LIGHTING
    //Perform lighting calculations (no specular)
    vec4 lit = vec4(lightAmbient.xyz + pagedLighting(vertex.xyz, normal), 1.0);
#   ifdef VERTEXCOLOUR
    oColour = lit * colour;
#   else
    oColour = lit;
#   endif
#else
#   ifdef VERTEXCOLOUR
    oColour = colour;
#   else
    oColour = vec4(1.0, 1.0, 1.0, 1.0);
#   endif
#endif

#ifdef FADE
    //Fade out in the distance
    float dist = distance(camPos.xz, vertex.xz);
    oColour.a *= (invisibleDist - dist) / fadeGap;
#endif

    oUV = uv0;
	vec4 tmpPos = vertex;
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
    oFogCoord = gl_Position.z;
}