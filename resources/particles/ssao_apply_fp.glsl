OGRE_NATIVE_GLSL_VERSION_DIRECTIVE
// Ambient occlusion, step 4: multiplies the scene, its alpha stays

#include <OgreUnifiedShader.h>

SAMPLER2D(lightMap, 0);

MAIN_PARAMETERS
IN(vec2 vUV, TEXCOORD0)
MAIN_DECLARATION
{
    float light = texture2D(lightMap, vUV).r;
    gl_FragColor = vec4(light, light, light, 1.0);
}
