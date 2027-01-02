// Ambient occlusion (gfx_ssao): what the shaders have in common. See AmbientOcclusion.cpp

OGRE_UNIFORMS(
    uniform vec4 fullSize;      // Size of the scene in pixels, and 1 / size
    uniform vec4 aoSize;        // Size of the occlusion in pixels, pixels of the scene per pixel of the occlusion
    uniform vec4 projection;    // 1 / proj[0][0], 1 / proj[1][1], proj[2][2], 1 / proj[2][3]
    uniform vec4 depthRange;    // Scale and offset from the depth texture to clip space; pixels per meter at 1 m distance
    uniform vec4 fade;          // Start and end of the fading (m), strength, share of the sky's light where it's unknown
    uniform vec4 fog;           // Density (exp), density (exp2), end and 1 / (end - start) (linear)
)

// Position seen from the camera (right, up, behind) from the position on the screen and the distance along the view direction
vec3 viewPosition(vec2 uv, float dist)
{
    return vec3((uv.x * 2.0 - 1.0) * projection.x * dist, (1.0 - uv.y * 2.0) * projection.y * dist, -dist);
}

#define POSITION_AT(distanceMap, pixel) viewPosition(((pixel) + 0.5) * fullSize.zw, \
    texture2DLod(distanceMap, ((pixel) + 0.5) * fullSize.zw, 0.0).r)

// The shorter way is the one on the same surface
vec3 shorter(vec3 a, vec3 b)
{
    return (abs(a.z) < abs(b.z)) ? a : b;
}

// From the four neighbours. At the edge of the screen there's only one, which is mirrored.
vec3 normalFrom(vec2 pixel, vec3 position, vec3 left, vec3 right, vec3 above, vec3 below)
{
    if (pixel.x < 0.5) { left = 2.0 * position - right; }
    if (pixel.y < 0.5) { above = 2.0 * position - below; }
    if (pixel.x > fullSize.x - 1.5) { right = 2.0 * position - left; }
    if (pixel.y > fullSize.y - 1.5) { below = 2.0 * position - above; }

    vec3 normal = cross(shorter(position - left, right - position), shorter(above - position, position - below));
    return normal / max(length(normal), 1e-12);
}
