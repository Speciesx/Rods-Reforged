OGRE_NATIVE_GLSL_VERSION_DIRECTIVE
// PagedGeometry pixel shader: texture * vertex colour, per-pixel lighting and shadows, alpha test (also for the distance fading), scene fog.
// Unified shader (OgreUnifiedShader.h): GLSL (OpenGL 3+), HLSL and GLSL via glslang (Vulkan).

#include <OgreUnifiedShader.h>

OGRE_UNIFORMS_BEGIN
    uniform vec4 fogColour;
    uniform vec4 fogParams; // density, start, end, 1 / (end - start)
    uniform float fogMode;  // Ogre::FogMode of the scene (shared parameter set 'SceneFog', see gfx/SceneFog.h)
#ifdef ALPHA_TEST
    uniform float alphaRef; // alpha_rejection value of the material
#endif
#ifdef LIGHTING
    uniform vec4 lightPosition[PAGED_MAX_LIGHTS];
    uniform vec4 lightDiffuseColour[PAGED_MAX_LIGHTS];
    uniform vec4 lightAttenuation[PAGED_MAX_LIGHTS];
    uniform vec4 lightDirection[PAGED_MAX_LIGHTS];
    uniform vec4 spotlightParams[PAGED_MAX_LIGHTS];
    uniform vec4 lightAmbient;
#endif
#ifdef SHADOWS
    uniform mat4 shadowMatrix[PSSM_NUM_SPLITS];
    uniform vec4 shadowSplits;
    uniform vec4 invShadowMapSize;
#endif
OGRE_UNIFORMS_END

SAMPLER2D(texMap, 0);

#ifdef LIGHTING
#define PAGED_SKIP_FAR_LIGHTS
#include "PagedLighting.glsl"
#endif
#ifdef SHADOWS
#include "PagedShadows.glsl"
#endif

MAIN_PARAMETERS
IN(vec4 oUV, TEXCOORD0)
IN(vec4 oColour, TEXCOORD1)
IN(float oFogCoord, TEXCOORD2)
#ifdef LIGHTING
IN(vec4 oPosition, TEXCOORD3)
IN(vec3 oNormal, TEXCOORD4)
#endif
MAIN_DECLARATION
{
    vec4 texColour = texture2D(texMap, oUV.xy);
#ifdef ALPHA_TEST
    // texture and fading (vertex alpha) separately: their product would cut the grass blades too early
    if (texColour.a < alphaRef || oColour.a < 0.5)
        discard;
#endif
    vec4 colour = texColour * saturate(oColour);
#ifdef LIGHTING
    // no specular; not clamped before the texture is applied, like the materials of vehicles and objects
    vec3 normal = oNormal / max(length(oNormal), 0.0001);
    float sunFactor = 1.0;
#ifdef SHADOWS
    // only the sun casts shadows, it is the first light; nothing to look up where it doesn't shine
    if (lightPosition[0].w == 0.0 && dot(normal, lightPosition[0].xyz) > 0.0)
    {
        sunFactor = pagedShadow(oPosition.xyz, oPosition.w);
    }
#endif
    colour.rgb *= lightAmbient.xyz + pagedLighting(oPosition.xyz, normal, sunFactor);
#endif
    // FOG_EXP = 1, FOG_EXP2 = 2, FOG_LINEAR = 3; FOG_NONE (0) keeps the colour
    float32_t dist = abs(oFogCoord);
    float32_t fogf = 1.0;
    if (fogMode == 1.0)
    {
        fogf = exp(-fogParams.x * dist);
    }
    else if (fogMode == 2.0)
    {
        float32_t e = fogParams.x * dist;
        fogf = exp(-e * e);
    }
    else if (fogMode == 3.0)
    {
        fogf = (fogParams.z - dist) * fogParams.w;
    }
    colour.rgb = mix(fogColour.rgb, colour.rgb, saturate(fogf));
    gl_FragColor = colour;
}
