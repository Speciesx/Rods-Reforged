// How much of a colour is light of the sky. Ambient occlusion (gfx_ssao) darkens only that part: places in the sun keep their light.
//
// Opaque materials leave it in the alpha of the picture, which nobody needs: 0 (none) to SKY_SHARE_MAX (only light of the sky).
// Shaders which don't know about it mostly have 1 there, then a mean value is used. See `SkyShare` and ssao_blur_fp.glsl.

#ifndef RORLIB_SKYSHARE
#define RORLIB_SKYSHARE

#define SKY_SHARE_MAX 0.48
#define SKY_SHARE_UNKNOWN 1.0

float RoR_PackSkyShare(vec3 skyLight, vec3 allLight)
{
    vec3 brightness = vec3(0.3, 0.6, 0.1);
    return SKY_SHARE_MAX * clamp(dot(skyLight, brightness) / max(dot(allLight, brightness), 0.001), 0.0, 1.0);
}

float RoR_UnpackSkyShare(float alpha, float unknown)
{
    return (alpha > SKY_SHARE_MAX + 0.01) ? unknown : min(alpha / SKY_SHARE_MAX, 1.0);
}

void RoR_GetSkyShare(in vec3 skyLight, in vec3 allLight, out float share)
{
    share = RoR_PackSkyShare(skyLight, allLight);
}

#endif
