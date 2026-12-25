OGRE_NATIVE_GLSL_VERSION_DIRECTIVE
// PagedGeometry pixel shader: texture * vertex colour, per-pixel lighting and shadows, alpha test (also for the distance fading), scene fog.
// Unified shader (OgreUnifiedShader.h): GLSL (OpenGL 3+), HLSL and GLSL via glslang (Vulkan).

#include <OgreUnifiedShader.h>

OGRE_UNIFORMS_BEGIN
    uniform vec4 fogColour;
    uniform vec4 fogParams; // density, start, end, 1 / (end - start)
    uniform float fogMode;  // Ogre::FogMode of the scene (shared parameter set 'SceneFog', see gfx/SceneFog.h)
    uniform float lyingSnow; // 0 - 1 (shared parameter set 'SceneSnow', see gfx/SceneSnow.h)
#ifdef ALPHA_TEST
    uniform float alphaRef; // alpha_rejection value of the material
#endif
#ifdef IMPOSTOR
    uniform vec4 pictureSize; // of the whole texture, in pixels
    uniform vec4 pictureBackground;
#endif
#ifdef LIGHTING
    uniform vec4 lightPosition[PAGED_MAX_LIGHTS];
    uniform vec4 lightDiffuseColour[PAGED_MAX_LIGHTS];
    uniform vec4 lightAttenuation[PAGED_MAX_LIGHTS];
    uniform vec4 lightDirection[PAGED_MAX_LIGHTS];
    uniform vec4 spotlightParams[PAGED_MAX_LIGHTS];
    uniform vec4 lightsToSkip; // See RoRLib_LightReach.glsl
    uniform vec4 lightAmbient;
#endif
#ifdef SHADOWS
    uniform mat4 shadowMatrix[PSSM_NUM_SPLITS];
    uniform vec4 shadowSplits;
    uniform vec4 invShadowMapSize;
#endif
OGRE_UNIFORMS_END

SAMPLER2D(texMap, 0);

#define SNOW_COLOUR vec3(0.88, 0.91, 0.95) // See RoRLib_Water.glsl

#ifdef LIGHTING
#ifndef IMPOSTOR // They only get the sun
#define PAGED_SKIP_FAR_LIGHTS
#include "RoRLib_LightReach.glsl"
#endif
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
#ifdef IMPOSTOR
    // The smaller the picture on the screen, the more of its background gets into the crown of the tree: that part of the
    // colour is taken out again, and thinner parts still count as tree. Else distant trees would dissolve.
    vec2 texel = oUV.xy * pictureSize.xy;
    vec2 texelX = dFdx(texel);
    vec2 texelY = dFdy(texel);
    float mipLevel = max(0.5 * log2(max(max(dot(texelX, texelX), dot(texelY, texelY)), 0.0001)), 0.0);
    texColour.rgb = saturate((texColour.rgb - pictureBackground.rgb * (1.0 - texColour.a)) / max(texColour.a, 0.05));
    texColour.a = saturate(texColour.a * (1.0 + 0.35 * mipLevel));
    // Pixel by pixel when the picture appears or vanishes
    vec2 cell = floor(texel);
    float32_t threshold = 0.02 + 0.96 * fract(52.9829189 * fract(0.06711056 * cell.x + 0.00583715 * cell.y));
#else
    float threshold = 0.5;
#endif
#ifdef ALPHA_TEST
    // texture and fading (vertex alpha) separately: their product would cut the grass blades too early
    if (texColour.a < alphaRef || oColour.a < threshold)
        discard;
#endif
#ifdef UNLIT
    // For the pictures of distant trees: the light, snow and fog come when they are shown
    gl_FragColor = vec4(texColour.rgb * saturate(oColour.rgb), 1.0);
    return;
#endif
    vec4 colour = texColour * saturate(oColour);
#ifdef LIGHTING
    // no specular; not clamped before the texture is applied, like the materials of vehicles and objects
    vec3 normal = oNormal / max(length(oNormal), 0.0001);
#ifdef ALPHA_TEST
    float up = abs(normal.y); // Leaves are thin and often modelled with a second side: what looks down has snow on top
#else
    float up = normal.y;
#endif
    // Snow lies on the leaves. The bright parts of the texture stay brighter, or the shape would get lost.
    float brightness = dot(texColour.rgb, vec3(0.3, 0.6, 0.1));
    float cover = 0.85 * lyingSnow * smoothstep(-0.4, 0.7, up);
    colour.rgb = mix(colour.rgb, SNOW_COLOUR * saturate(0.65 + brightness), cover);
    float sunFactor = 1.0;
#ifdef SHADOWS
    // only the sun casts shadows, it is the first light; nothing to look up where it doesn't shine
    if (lightPosition[0].w == 0.0 && dot(normal, lightPosition[0].xyz) > 0.0)
    {
        sunFactor = pagedShadow(oPosition.xyz, oPosition.w);
    }
#endif
    colour.rgb *= lightAmbient.xyz + pagedLighting(oPosition.xyz, normal, sunFactor);
#else
    // Pictures of distant trees with Vulkan: the light is in their colour already
    colour.rgb = mix(colour.rgb, SNOW_COLOUR * saturate(2.2 * dot(colour.rgb, vec3(0.3, 0.6, 0.1))), 0.5 * lyingSnow);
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
