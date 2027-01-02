OGRE_NATIVE_GLSL_VERSION_DIRECTIVE
// Ambient occlusion, step 3: average of 4x4 pixels, in the size of the scene.
// Only the light of the sky gets darker, see RoRLib_SkyShare.glsl. Transparent things in front can change that value a bit.
// The weight is the distance to the surface, not the difference in depth: on flat ground that changes from row to row.

#include <OgreUnifiedShader.h>
#include "scene_texture.glsl"
#include "RoRLib_SkyShare.glsl"
#include "ssao_common.glsl"

SAMPLER2D(occlusionMap, 0);
SAMPLER2D(distanceMap, 1);
SCENE_TEXTURE(sceneColour, 2);

vec3 positionAt(vec2 pixel)
{
    return POSITION_AT(distanceMap, pixel);
}

MAIN_PARAMETERS
IN(vec2 vUV, TEXCOORD0)
MAIN_DECLARATION
{
    vec2 pixel = floor(vUV * fullSize.xy);
    vec3 position = positionAt(pixel);
    float dist = -position.z;
    float light = 1.0;

    if (dist < fade.y)
    {
        vec3 normal = normalFrom(pixel, position, positionAt(pixel - vec2(1.0, 0.0)), positionAt(pixel + vec2(1.0, 0.0)),
            positionAt(pixel - vec2(0.0, 1.0)), positionAt(pixel + vec2(0.0, 1.0)));

        // Always 16 different ones, also at the edge of the screen: each has looked into other directions
        vec2 first = clamp(floor((pixel - 1.0) / aoSize.z) - 1.0, vec2_splat(0.0), aoSize.xy - 4.0);
        float tolerance = 1.0 / (0.006 * dist + 0.01);
        float sum = 0.0;
        float weights = 0.0;
        for (int y = 0; y < 4; y++)
        {
            for (int x = 0; x < 4; x++)
            {
                vec2 cell = first + vec2(float(x), float(y));
                vec2 value = texture2DLod(occlusionMap, (cell + 0.5) / aoSize.xy, 0.0).rg;
                vec3 other = viewPosition((cell * aoSize.z + 0.5) * fullSize.zw, value.y);
                float weight = exp(-abs(dot(other - position, normal)) * tolerance) + 1e-5;
                sum += value.x * weight;
                weights += weight;
            }
        }

        float clear = exp(-dist * fog.x) * exp(-dist * dist * fog.y * fog.y) * clamp((fog.z - dist) * fog.w, 0.0, 1.0);
        float amount = fade.z * RoR_UnpackSkyShare(sceneSample(sceneColour, vUV).a, fade.w) * clear * clamp((fade.y - dist) / (fade.y - fade.x), 0.0, 1.0);
        light = 1.0 - (1.0 - min(sum / weights, 1.0)) * amount;
    }

    gl_FragColor = vec4_splat(clamp(light, 0.0, 1.0));
}
