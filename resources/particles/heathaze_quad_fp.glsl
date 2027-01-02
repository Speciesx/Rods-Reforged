OGRE_NATIVE_GLSL_VERSION_DIRECTIVE
// Fullscreen copy for the heat haze compositor (see heathaze.material).
// Unified shader (OgreUnifiedShader.h): GLSL (OpenGL), HLSL (D3D9/D3D11), GLSL via glslang (Vulkan).

#include <OgreUnifiedShader.h>
#include "scene_texture.glsl"

SCENE_TEXTURE(srcMap, 0);

MAIN_PARAMETERS
IN(vec2 vUV, TEXCOORD0)
MAIN_DECLARATION
{
    gl_FragColor = sceneResolved(srcMap, vUV);
}
