OGRE_NATIVE_GLSL_VERSION_DIRECTIVE
// This file is part of Rigs of Rods, see http://www.rigsofrods.org/ (GPLv3).
// The height of roads and objects, seen from above. See `RainShelter`.

#include <OgreUnifiedShader.h>

OGRE_UNIFORMS(
    uniform mat4 worldViewProj;
    uniform mat4 world;
    uniform float baseHeight;
)

MAIN_PARAMETERS
IN(vec4 vertex, POSITION)
OUT(float height, TEXCOORD0)
MAIN_DECLARATION
{
    gl_Position = mul(worldViewProj, vertex);
    height = mul(world, vertex).y - baseHeight; // Small numbers, they are stored with 16 bits
}
