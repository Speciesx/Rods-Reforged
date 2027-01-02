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
#if defined(DISSOLVE) && defined(ALPHA_TEST)
    uniform vec4 textureSizes; // Width, height
#endif
#ifdef PICTURE_COLOURS
    uniform vec4 materialColour;
#endif
#ifdef IMPOSTOR
    uniform vec4 pictureSize; // of the whole texture, as if each view had 128 pixels
    uniform vec4 pictureBackground;
#endif
#ifdef LEAVES
    uniform vec4 camPos;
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
#ifdef GRASS
    uniform float grassHeight;
#endif
#endif
OGRE_UNIFORMS_END

SAMPLER2D(texMap, 0);
#ifdef IMPOSTOR
SAMPLER2D(normalMap, 1);
#endif

#ifdef NORMALMAP
// After the shadow maps, see PagedShadows.glsl
#if !defined(SHADOWS)
SAMPLER2D(bumpMap, 1);
#elif PSSM_NUM_SPLITS > 3
SAMPLER2D(bumpMap, 5);
#elif PSSM_NUM_SPLITS > 2
SAMPLER2D(bumpMap, 4);
#else
SAMPLER2D(bumpMap, 3);
#endif
#endif

#define SNOW_COLOUR vec3(0.88, 0.91, 0.95) // See RoRLib_Water.glsl

#ifdef LIGHTING
#ifndef GRASS // It has to match the terrain
#define LIGHT_LIMITED
#endif
#include "RoRLib_LightLimit.glsl"
#endif
#ifdef SKY_SHARE
#include "RoRLib_SkyShare.glsl"
#endif
#if defined(LIGHTING) && !defined(IMPOSTOR) // Pictures only get the sun
#define PAGED_SKIP_FAR_LIGHTS
#include "RoRLib_LightReach.glsl"
#include "PagedLighting.glsl"
#endif
#ifdef SHADOWS
#include "PagedShadows.glsl"
#endif

// Where there are no shadow maps any more: how much sun gets through to the average leaf of a tree among others
#define CROWN_LIGHT 0.6

// How often the texture is halved for this pixel
float getMipLevel(vec2 texel)
{
    vec2 texelX = dFdx(texel);
    vec2 texelY = dFdy(texel);
    return max(0.5 * log2(max(max(dot(texelX, texelX), dot(texelY, texelY)), 0.0001)), 0.0);
}

float dissolveNoise(vec2 cell)
{
    return 0.02 + 0.96 * fract(52.9829189 * fract(0.06711056 * cell.x + 0.00583715 * cell.y));
}

#ifdef NORMALMAP
// Along which directions the texture runs comes from the neighbour pixels, so that no tangents have to be calculated for every tree
vec3 bumpNormal(vec3 normal, vec3 position, vec2 uv)
{
    vec3 bump = 2.0 * texture2D(bumpMap, uv).xyz - 1.0;
    vec3 positionX = dFdx(position);
    vec2 uvX = dFdx(uv);
    vec2 uvY = dFdy(uv);
    vec3 acrossX = cross(dFdy(position), normal);
    vec3 acrossY = cross(normal, positionX);
    vec3 tangent = acrossX * uvX.x + acrossY * uvY.x;
    vec3 bitangent = acrossX * uvX.y + acrossY * uvY.y;
    float side = (dot(positionX, acrossX) < 0.0) ? -1.0 : 1.0;
    float scale = side / sqrt(max(max(dot(tangent, tangent), dot(bitangent, bitangent)), 1.0e-20));
    vec3 result = normal * bump.z + (tangent * bump.x + bitangent * bump.y) * scale;
    return result / max(length(result), 0.0001);
}
#endif

#if defined(LIGHTING) && defined(LEAVES)
// Sunlight which comes through the leaves, most when looking towards the sun. `behind`: how much of it falls on their other side
vec3 lightThroughLeaves(vec3 texColour, vec3 look, float behind)
{
    float brightest = max(max(texColour.r, texColour.g), max(texColour.b, 0.001));
    float isLeaf = smoothstep(-0.05, 0.15, (texColour.g - texColour.r) / brightest); // Not the bark
    float towardsSun = saturate(dot(look, lightPosition[0].xyz));
    float glow = 0.6 * behind + 0.9 * towardsSun * towardsSun * towardsSun * (0.4 + 0.6 * behind);
    return lightDiffuseColour[0].rgb * vec3(1.05, 1.15, 0.45) * (glow * isLeaf);
}
#endif

MAIN_PARAMETERS
IN(vec4 oUV, TEXCOORD0)
IN(vec4 oColour, TEXCOORD1)
IN(float oFogCoord, TEXCOORD2)
#if defined(LIGHTING) || (defined(PICTURE_NORMALS) && !defined(NO_NORMALS))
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
    texColour.rgb = saturate((texColour.rgb - pictureBackground.rgb * (1.0 - texColour.a)) / max(texColour.a, 0.05));
    texColour.a = saturate(texColour.a * (1.0 + 0.35 * getMipLevel(texel)));
    // Pixel by pixel when the picture appears or vanishes
    float threshold = dissolveNoise(floor(texel));
#elif defined(DISSOLVE)
    float threshold = dissolveNoise(floor(3.0 * oUV.zw));
#ifdef ALPHA_TEST
    // Smaller versions of the texture mix leaves with gaps: without this, trees would get bare in the distance
    texColour.a = saturate(texColour.a * (1.0 + 0.15 * getMipLevel(oUV.xy * textureSizes.xy)));
#endif
#else
    float threshold = 0.5;
#endif
#ifdef ALPHA_TEST
    // texture and fading (vertex alpha) separately: their product would cut the grass blades too early
    if (texColour.a < alphaRef || oColour.a < threshold)
        discard;
#elif defined(DISSOLVE)
    if (oColour.a < threshold)
        discard;
#endif
#if defined(PICTURE_COLOURS)
    // For the pictures of distant trees: the light, snow and fog come when they are shown
    gl_FragColor = vec4(texColour.rgb * saturate(oColour.rgb) * materialColour.rgb, 1.0);
#elif defined(PICTURE_NORMALS)
#ifdef NO_NORMALS
    gl_FragColor = vec4(0.5, 0.5, 0.5, 1.0);
#else
    gl_FragColor = vec4(0.5 + 0.5 * oNormal / max(length(oNormal), 0.0001), 1.0);
#endif
#else
    vec4 colour = texColour * saturate(oColour);
#ifdef DISSOLVE
    colour.a = texColour.a;
#endif
#ifdef LIGHTING
    // no specular
#ifdef IMPOSTOR
    // The mean of all normals in this pixel: the more they differ, the shorter it is
    vec4 normalTexel = texture2D(normalMap, oUV.xy);
    vec3 meanNormal = (2.0 * normalTexel.xyz - 256.0 / 255.0) / max(normalTexel.a, 0.05); // The background is 128 of 255
    meanNormal = vec3(oNormal.y * meanNormal.x + oNormal.x * meanNormal.z, meanNormal.y, oNormal.y * meanNormal.z - oNormal.x * meanNormal.x);
    float sameDirection = saturate(length(meanNormal));
    vec3 normal = meanNormal / max(length(meanNormal), 0.0001);
#else
    vec3 normal = oNormal / max(length(oNormal), 0.0001);
#ifdef NORMALMAP
    normal = bumpNormal(normal, oPosition.xyz, oUV.xy);
#endif
#endif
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
#ifdef LEAVES
    bool needsShadow = lightPosition[0].w == 0.0;
#else
    bool needsShadow = lightPosition[0].w == 0.0 && dot(normal, lightPosition[0].xyz) > 0.0;
#endif
    if (needsShadow)
    {
#ifdef GRASS
        // Looked up above the grass, towards the sun: it lets much light through. With full shadows on each other, the
        // blades nearby would be much darker than those which are too far away for it.
        vec3 shadowPosition = oPosition.xyz + lightPosition[0].xyz * (grassHeight / max(lightPosition[0].y, 0.25));
        sunFactor = pagedShadow(shadowPosition, oPosition.w);
#else
        sunFactor = pagedShadow(oPosition.xyz, oPosition.w);
#endif
#ifdef CROWN
        sunFactor = max(sunFactor - (1.0 - CROWN_LIGHT) * smoothstep(0.8, 1.0, oPosition.w / shadowSplits.w), 0.0); // See SGX_FadeOutShadow()
#endif
    }
#elif defined(CROWN)
    sunFactor = CROWN_LIGHT;
#endif
#ifdef IMPOSTOR
    // Leaves of all directions in one pixel get a quarter of the light, each on average
    float sunAngle = dot(normal, lightPosition[0].xyz);
    vec3 light = lightDiffuseColour[0].rgb * (mix(0.25, max(sunAngle, 0.0), sameDirection) * sunFactor);
    float behind = mix(0.25, max(-sunAngle, 0.0), sameDirection);
#else
    vec3 light = pagedLighting(oPosition.xyz, normal, sunFactor);
#endif
#ifdef LEAVES
    if (lightPosition[0].w == 0.0)
    {
#ifndef IMPOSTOR
        float behind = max(-dot(normal, lightPosition[0].xyz), 0.0);
#endif
        vec3 look = oPosition.xyz - camPos.xyz;
        light += lightThroughLeaves(texColour.rgb, look / max(length(look), 0.001), behind) * (sunFactor * (1.0 - cover));
    }
#endif
    light += lightAmbient.xyz;
    float skyShare = 0.0;
#ifdef SKY_SHARE
#ifndef GRASS // Upright pictures: for ambient occlusion each is a wall which stands on the ground, and would be dark all over
    skyShare = RoR_PackSkyShare(lightAmbient.xyz, light);
#endif
#endif
    colour.rgb *= RoR_LimitLight(light, lightDiffuseColour[0].a);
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
#if defined(SKY_SHARE) && (defined(ALPHA_TEST) || defined(DISSOLVE)) // All others fade with their alpha
#ifdef LIGHTING
    colour.a = skyShare;
#else
    colour.a = SKY_SHARE_UNKNOWN;
#endif
#endif
    gl_FragColor = colour;
#endif
}
