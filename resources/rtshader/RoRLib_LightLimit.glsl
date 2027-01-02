// Light ends at full brightness, before it's multiplied with the colour of what it falls on. All of it together, not each colour for
// itself: a yellowish sun stays yellowish. Caelum's sun is brighter than 1, and so is that of the maps which were made for it.

#ifndef RORLIB_LIGHTLIMIT
#define RORLIB_LIGHTLIMIT
vec3 RoR_LimitLight(vec3 light)
{
    return light / max(1.0, max(light.r, max(light.g, light.b)));
}
#endif
