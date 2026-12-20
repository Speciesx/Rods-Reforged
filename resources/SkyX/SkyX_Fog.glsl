// --------------------------------------------------------------------------------
// RoR: the scene fog on the sky (sky dome, cloud layers, volumetric clouds, moon).
// Include after OGRE_UNIFORMS, which must declare
//     uniform vec4  fogColour;  // fog_colour
//     uniform vec4  fogParams;  // fog_params: density, start, end, 1 / (end - start)
//     uniform float fogMode;    // Ogre::FogMode, shared parameter set 'SceneFog' (gfx/SceneFog.h)
//
// The fog fills a layer SKY_FOG_HEIGHT metres deep around the camera: a view ray at elevation e runs
// SKY_FOG_HEIGHT / sin(e) through it. Dense fog hides the whole sky, light fog only the horizon, and the
// horizon always meets the fogged terrain in the fog colour.
// --------------------------------------------------------------------------------

#define SKY_FOG_HEIGHT 500.0

vec3 skyFog(vec3 colour, float sinElevation)
{
    float dist = SKY_FOG_HEIGHT / max(sinElevation, 1.0e-4);
    float f = 1.0; // FOG_NONE
    if (fogMode == 1.0) // FOG_EXP
    {
        f = exp(-fogParams.x * dist);
    }
    else if (fogMode == 2.0) // FOG_EXP2
    {
        float e = fogParams.x * dist;
        f = exp(-e * e);
    }
    else if (fogMode == 3.0) // FOG_LINEAR
    {
        f = (fogParams.z - dist) * fogParams.w;
    }
    return mix(fogColour.rgb, colour, saturate(f));
}
