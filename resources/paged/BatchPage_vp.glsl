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
#ifdef LIGHTING
    oNormal = normal;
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
#ifdef LIGHTING
    oPosition = vec4(vertex.xyz, gl_Position.w);
#endif
}