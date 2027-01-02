OGRE_NATIVE_GLSL_VERSION_DIRECTIVE
// Ambient occlusion, step 1: the distance along the view direction in meters, one value per pixel

#include <OgreUnifiedShader.h>
#include "scene_texture.glsl"
#include "ssao_common.glsl"

SCENE_TEXTURE(sceneDepth, 0);

MAIN_PARAMETERS
IN(vec2 vUV, TEXCOORD0)
MAIN_DECLARATION
{
    float clip = sceneSample(sceneDepth, vUV).r * depthRange.x + depthRange.y;
    gl_FragColor = vec4_splat(1.0 / max((clip + projection.z) * projection.w, 0.00002));
}
