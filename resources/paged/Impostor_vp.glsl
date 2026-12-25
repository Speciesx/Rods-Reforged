OGRE_NATIVE_GLSL_VERSION_DIRECTIVE
// Pictures of distant trees, see InstancedImpostors.h
#include <OgreUnifiedShader.h>

#ifndef OGRE_HLSL
#define atan2 atan
#endif

OGRE_UNIFORMS_BEGIN
uniform mat4 worldViewProj;
uniform vec4 camPos;
OGRE_UNIFORMS_END

MAIN_PARAMETERS
IN(vec4 vertex, POSITION) // -1 to 1
// one per tree
IN(vec4 uv4, TEXCOORD4)   // centre, turn of the tree (0 - 1)
IN(vec4 uv5, TEXCOORD5)   // half of the size
IN(vec4 uv6, TEXCOORD6)   // colour, how much of the picture is there

OUT(vec4 oUV, TEXCOORD0)
OUT(vec4 oColour, TEXCOORD1)
OUT(float oFogCoord, TEXCOORD2)
OUT(vec4 oPosition, TEXCOORD3)
OUT(vec3 oNormal, TEXCOORD4) // Not a normal: sine and cosine of the turn, for those in the texture
MAIN_DECLARATION
{
    const float TWO_PI = 6.2831853;
    vec3 toCamera = camPos.xyz - uv4.xyz;
    float flatDistance = max(length(toCamera.xz), 0.001);

    // The pictures side by side show the tree from all around, those below each other from higher and higher (up to 90 degrees)
    float yaw = floor((atan2(toCamera.x, toCamera.z) / TWO_PI - uv4.w) * float(IMPOSTOR_YAW_ANGLES) + 0.5);
    yaw = mod(yaw, float(IMPOSTOR_YAW_ANGLES));
    float pitch = floor(atan2(toCamera.y, flatDistance) / (0.25 * TWO_PI) * float(IMPOSTOR_PITCH_ANGLES) + 0.5);
    pitch = clamp(pitch, 0.0, float(IMPOSTOR_PITCH_ANGLES) - 1.0);
    vec2 corner = vec2(0.5 + 0.5 * vertex.x, 0.5 - 0.5 * vertex.y);
    oUV = vec4((yaw + corner.x) / float(IMPOSTOR_YAW_ANGLES), (pitch + corner.y) / float(IMPOSTOR_PITCH_ANGLES), 0.0, 0.0);

    vec3 back = toCamera / max(length(toCamera), 0.001);
    vec3 right = vec3(toCamera.z, 0.0, -toCamera.x) / flatDistance;
    vec3 up = cross(back, right);
    vec3 position = uv4.xyz + right * (vertex.x * uv5.x) + up * (vertex.y * uv5.y);

    oColour = uv6;
    oNormal = vec3(sin(uv4.w * TWO_PI), cos(uv4.w * TWO_PI), 0.0);
    gl_Position = mul(worldViewProj, vec4(position, 1.0));
    oFogCoord = gl_Position.z;
    oPosition = vec4(position, gl_Position.w);
}
