OGRE_NATIVE_GLSL_VERSION_DIRECTIVE
// Ambient occlusion, step 2: how much of the sky is hidden by what's around (horizon based, GTAO).
// In some directions (SLICES) it walks to both sides (STEPS) and looks how high the surroundings are.
// Every pixel of a 4x4 block uses other directions and distances, step 3 puts them together.
// Out: visible part of the sky (can be more than 1 before step 3), distance

#include <OgreUnifiedShader.h>
#include "ssao_common.glsl"

#define RADIUS 1.2 // m
#define PI 3.14159265

SAMPLER2D(distanceMap, 0);

vec3 positionAt(vec2 pixel)
{
    return POSITION_AT(distanceMap, pixel);
}

// Ordered 4x4 pattern, 0 to 15
float bayer(vec2 p)
{
    vec2 a = mod(p, 2.0);
    vec2 b = floor(mod(p, 4.0) * 0.5);
    float low  = mod(2.0 * a.x + 3.0 * a.y, 4.0);
    float high = mod(2.0 * b.x + 3.0 * b.y, 4.0);
    return 4.0 * low + high;
}

float arc(float horizon, float normal)
{
    return 0.25 * (cos(normal) + 2.0 * horizon * sin(normal) - cos(2.0 * horizon - normal));
}

// Cosine of the angle to what's at this pixel, far away or outside of the screen it's 'low'
float horizonAt(vec2 pixel, vec3 position, vec3 toCamera, float low)
{
    pixel = floor(pixel + 0.5);
    vec3 way = positionAt(pixel) - position;
    float wayLength = length(way) + 1e-6;
    float weight = clamp(1.0 - (wayLength / RADIUS - 0.4) / 0.6, 0.0, 1.0);
    if (pixel.x < 0.0 || pixel.y < 0.0 || pixel.x >= fullSize.x || pixel.y >= fullSize.y)
    {
        weight = 0.0;
    }
    return mix(low, dot(way, toCamera) / wayLength, weight);
}

MAIN_PARAMETERS
IN(vec2 vUV, TEXCOORD0)
MAIN_DECLARATION
{
    vec2 cell = floor(vUV * aoSize.xy);
    vec2 pixel = cell * aoSize.z;
    vec3 position = positionAt(pixel);
    float dist = -position.z;
    float visible = 1.0;

    if (dist < fade.y)
    {
        vec3 normal = normalFrom(pixel, position, positionAt(pixel - vec2(1.0, 0.0)), positionAt(pixel + vec2(1.0, 0.0)),
            positionAt(pixel - vec2(0.0, 1.0)), positionAt(pixel + vec2(0.0, 1.0)));
        vec3 toCamera = normalize(-position);

        float noise = (bayer(cell) + 0.5) / 16.0;
        float start = (mod(cell.x + 2.0 * cell.y, 4.0) + 0.5) / 4.0;
        float reach = min(RADIUS * depthRange.z / max(dist, 0.1), fullSize.y * 0.25);

        visible = 0.0;
        for (int i = 0; i < SLICES; i++)
        {
            float angle = (float(i) + noise) * PI / float(SLICES);
            vec2 direction = vec2(cos(angle), sin(angle));

            // The normal within the slice, as an angle to the camera
            vec3 inSlice = vec3(direction.x, direction.y, 0.0);
            vec3 across = inSlice - dot(inSlice, toCamera) * toCamera;
            vec3 axis = normalize(cross(inSlice, toCamera));
            vec3 projected = normal - axis * dot(normal, axis);
            float projectedLength = length(projected) + 1e-6;
            float normalAngle = acos(clamp(dot(projected, toCamera) / projectedLength, -1.0, 1.0));
            if (dot(across, projected) < 0.0)
            {
                normalAngle = -normalAngle;
            }

            // Cosine of the horizon on both sides, without anything in the way it's the surface itself
            float lowA = cos(min(normalAngle + PI * 0.5, PI));
            float lowB = cos(max(normalAngle - PI * 0.5, -PI));
            float horizonA = lowA;
            float horizonB = lowB;
            for (int j = 0; j < STEPS; j++)
            {
                float way = pow((float(j) + start) / float(STEPS), 1.6) * reach + aoSize.z;
                vec2 offset = vec2(direction.x, -direction.y) * way;

                horizonA = max(horizonA, horizonAt(pixel + offset, position, toCamera, lowA));
                horizonB = max(horizonB, horizonAt(pixel - offset, position, toCamera, lowB));
            }

            float angleA = normalAngle + min(acos(clamp(horizonA, -1.0, 1.0)) - normalAngle, PI * 0.5);
            float angleB = normalAngle + max(-acos(clamp(horizonB, -1.0, 1.0)) - normalAngle, -PI * 0.5);
            visible += projectedLength * (arc(angleA, normalAngle) + arc(angleB, normalAngle));
        }
        visible /= float(SLICES);
    }

    gl_FragColor = vec4(visible, min(dist, 60000.0), 0.0, 1.0);
}
