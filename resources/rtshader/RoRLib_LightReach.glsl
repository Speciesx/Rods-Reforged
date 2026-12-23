// Which places of the light list matter for this object, see `LightReach`.
//
// Loops over the lights look the same with and without it:
//     for (int n = 0; n < CURRENT_LIGHT_COUNT; ++n)
//     {
//         int i = GET_LIGHT_INDEX(n);
// With it, the loop needs a local copy of the bits named `lights`: each step takes the lowest one away, and the loop
// ends when none is left. USE_FROXELS and FroxelLights are the names by which OGRE's lighting functions accept this.

#define USE_FROXELS
#define CURRENT_LIGHT_COUNT (lights.bits != 0u ? 32 : 0)
#define GET_LIGHT_INDEX(n) RoR_TakeLight(lights)

struct FroxelLights
{
    uint bits;
};

void RoR_GetLights(in vec4 skipped, out FroxelLights lights)
{
    lights.bits = ~(uint(skipped.x) | (uint(skipped.y) << 8u) | (uint(skipped.z) << 16u) | (uint(skipped.w) << 24u));
#if defined(LIGHT_COUNT) && LIGHT_COUNT < 32
    lights.bits &= (1u << uint(LIGHT_COUNT)) - 1u;
#endif
}

int RoR_TakeLight(inout FroxelLights lights)
{
    uint lowest = lights.bits & (~lights.bits + 1u);
    lights.bits &= ~lowest;
    float32_t value = float(lowest); // findLSB() needs GLSL 4.0, firstbitlow() Direct3D 11 hardware
    return int(log2(value) + 0.5);
}
