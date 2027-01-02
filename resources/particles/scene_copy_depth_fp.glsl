OGRE_NATIVE_GLSL_VERSION_DIRECTIVE
// Fullscreen copy of the scene with its depth, for the heat haze compositor together with ambient occlusion

#include <OgreUnifiedShader.h>
#include "scene_texture.glsl"

SCENE_TEXTURE(srcMap, 0);
SCENE_TEXTURE(depthMap, 1);

MAIN_PARAMETERS
IN(vec2 vUV, TEXCOORD0)
#ifdef OGRE_HLSL
OUT(float gl_FragDepth, DEPTH)
#endif
MAIN_DECLARATION
{
    gl_FragColor = sceneResolved(srcMap, vUV);
    gl_FragDepth = sceneSample(depthMap, vUV).r;
}
