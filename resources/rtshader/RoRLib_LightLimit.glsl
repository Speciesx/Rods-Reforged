// How bright light may get, before it's multiplied with the colour of what it falls on.
//
// Caelum's sun is brighter than 1, and so are the maps which were made for it. `limit` is the alpha of the sun's colour, see
// SkyXManager::UpdateSceneLight(). All other lights have 1 there: the light keeps its colour then, but ends at full brightness.

#ifndef RORLIB_LIGHTLIMIT
#define RORLIB_LIGHTLIMIT
vec3 RoR_LimitLight(vec3 light, float limit)
{
    float brightest = max(light.r, max(light.g, light.b));
    return light * min(1.0, max(limit, 1.0) / max(brightest, 0.0001));
}
#endif
