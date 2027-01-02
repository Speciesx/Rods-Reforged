// How bright light may get, before it's multiplied with the colour of what it falls on.
//
// Caelum's sun is brighter than 1, and so are the maps which were made for it. `limit` is the alpha of the sun's colour, see
// SkyXManager::UpdateSceneLight(). All other lights have 1 there: the light keeps its colour then, but ends at full brightness.
//
// That's for the terrain. On everything else (LIGHT_LIMITED) it always ends at full brightness, as it did with the fixed function
// pipeline. Many maps have their roads and fields in such objects, and they would be white.

#ifndef RORLIB_LIGHTLIMIT
#define RORLIB_LIGHTLIMIT
vec3 RoR_LimitLight(vec3 light, float limit)
{
#ifdef LIGHT_LIMITED
    limit = 1.0;
#endif
    float brightest = max(light.r, max(light.g, light.b));
    return light * min(1.0, max(limit, 1.0) / max(brightest, 0.0001));
}
#endif
