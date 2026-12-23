OGRE_NATIVE_GLSL_VERSION_DIRECTIVE
// This file is part of Rigs of Rods, see http://www.rigsofrods.org/ (GPLv3).
// See `Snowflakes`.

#include <OgreUnifiedShader.h>

MAIN_PARAMETERS
IN(vec4 shape, TEXCOORD0)
IN(vec4 colour, TEXCOORD1)
MAIN_DECLARATION
{
    // A tuft, no disc. Only visible close to the camera, and motion blurs it
    f32vec2 fromCentre = shape.xy;
    fromCentre.x -= clamp(shape.x, 0.0, shape.z);
    float32_t dist = max(length(fromCentre), 0.001);
    f32vec2 dir = fromCentre / dist;
    float32_t twice = 2.0 * dir.x * dir.y;                          // sin(2 * angle)
    float32_t thrice = dir.x * (4.0 * dir.x * dir.x - 3.0);         // cos(3 * angle)
    float32_t ragged = 0.13 * twice * sin(shape.w * 60.0) + 0.16 * thrice * sin(shape.w * 170.0);
    float32_t edge = 0.8 + ragged / (1.0 + shape.z);
    float32_t alpha = 1.0 - smoothstep(0.25 * edge, edge, dist);
    gl_FragColor = vec4(colour.xyz, colour.w * alpha);
}
