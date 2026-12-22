OGRE_NATIVE_GLSL_VERSION_DIRECTIVE
// This file is part of Rigs of Rods, see http://www.rigsofrods.org/ (GPLv3).
// See `RainShelter`.

#include <OgreUnifiedShader.h>

MAIN_PARAMETERS
IN(float height, TEXCOORD0)
MAIN_DECLARATION
{
    gl_FragColor = vec4(height, 0.0, 0.0, 1.0);
}
