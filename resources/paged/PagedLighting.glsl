// Diffuse lighting of PagedGeometry (batched trees and rocks, grass): the sun and the nearest lights around the page,
// e.g. vehicle headlights and terrain object lights, with OGRE's attenuation, range and spotlight cone.
// One place for all programs of PagedGeometry: per pixel in the unified Default_fp.glsl (Direct3D 11, OpenGL 3+, Vulkan),
// per vertex in the programs generated in BatchPage.cpp / GrassLoader.cpp (Direct3D 9, old OpenGL).
//
// PAGED_MAX_LIGHTS comes from PagedLighting::MaxLights() (define or preprocessor_defines).
// Declare before including (auto constants set by PagedLighting::SetParameters(), see PagedLighting.h):
//   vec4 lightPosition[PAGED_MAX_LIGHTS]      light_position_object_space_array
//   vec4 lightDiffuseColour[PAGED_MAX_LIGHTS] derived_light_diffuse_colour_array
//   vec4 lightAttenuation[PAGED_MAX_LIGHTS]   light_attenuation_array
//   vec4 lightDirection[PAGED_MAX_LIGHTS]     light_direction_object_space_array
//   vec4 spotlightParams[PAGED_MAX_LIGHTS]    spotlight_params_array
// With PAGED_SKIP_FAR_LIGHTS (per pixel) also RoRLib_LightReach.glsl and:
//   vec4 lightsToSkip                         custom LightReach::PARAMETER
// Unused slots get OGRE's blank light (black), so they add nothing.

#if defined(OGRE_HLSL) && !defined(vec4)
// generated HLSL programs (the unified shaders get these from OgreUnifiedShader.h)
#define vec3 float3
#define vec4 float4
#endif

#ifdef OGRE_HLSL
// a real loop: unrolled, PAGED_MAX_LIGHTS lights exceed the 256 instruction slots of Direct3D 9's vs_2_0
#define PAGED_LIGHT_LOOP [loop]
#else
#define PAGED_LIGHT_LOOP
#endif

// firstLightFactor: 0 = the first light (sun) is in the shadow here, 1 = lit
vec3 pagedLighting(vec3 pos, vec3 normal, float firstLightFactor)
{
    vec3 sum = vec3(0.0, 0.0, 0.0);
#ifdef PAGED_SKIP_FAR_LIGHTS
    FroxelLights lights;
    RoR_GetLights(lightsToSkip, lights);
    for (int n = 0; n < CURRENT_LIGHT_COUNT; ++n)
    {
        int i = GET_LIGHT_INDEX(n);
#else
    PAGED_LIGHT_LOOP for (int i = 0; i < PAGED_MAX_LIGHTS; ++i)
    {
#endif
        // w = 0: directional light (position is the direction towards the light), w = 1: point or spot light
        vec3 toLight = lightPosition[i].xyz - pos * lightPosition[i].w;
        float dist = length(toLight);
#ifdef PAGED_SKIP_FAR_LIGHTS
        // saves most of the work per pixel; vs_2_0 has no such branches
        if (lightPosition[i].w > 0.0 && dist > lightAttenuation[i].x)
            continue;
#endif
        vec3 dir = toLight / max(dist, 0.0001);
        float diffuse = max(dot(normal, dir), 0.0);

        vec4 att = lightAttenuation[i]; // range, constant, linear, quadratic
        float attenuation = 1.0 / max(att.y + att.z * dist + att.w * dist * dist, 0.0001);
        attenuation = (lightPosition[i].w > 0.0) ? ((dist <= att.x) ? attenuation : 0.0) : 1.0;

        // spot cone: cos(inner / 2), cos(outer / 2), falloff - (1, 0, 0) for other lights gives 1
        vec4 spot = spotlightParams[i];
        float rho = dot(-dir, lightDirection[i].xyz);
        float cone = clamp((rho - spot.y) / max(spot.x - spot.y, 0.0001), 0.0, 1.0);
        float spotFactor = pow(max(cone, 0.0001), spot.z);

        sum += lightDiffuseColour[i].xyz * (diffuse * attenuation * spotFactor * ((i == 0) ? firstLightFactor : 1.0));
    }
    return sum;
}
