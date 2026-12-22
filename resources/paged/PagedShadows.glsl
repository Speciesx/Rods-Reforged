// Shadows on trees and grass, from the shadow maps of all other objects (see RTSSManager.cpp, PagedShadows.h).
//
// PSSM_NUM_SPLITS, PCF_XSAMPLES and PSSM_SAMPLE_CMP come from PagedShadows::Defines().
// Declare before including:
//   mat4 shadowMatrix[PSSM_NUM_SPLITS] texture_worldviewproj_matrix_array
//   vec4 shadowSplits                  distance from the camera where each shadow map ends
//   vec4 invShadowMapSize              inverse_texture_size

#include "SGXLib_IntegratedPSSM.glsl"

SAMPLER2DSHADOW(shadowMap0, 1);
SAMPLER2DSHADOW(shadowMap1, 2);
#if PSSM_NUM_SPLITS > 2
SAMPLER2DSHADOW(shadowMap2, 3);
#endif
#if PSSM_NUM_SPLITS > 3
SAMPLER2DSHADOW(shadowMap3, 4);
#endif

// 0 = in the shadow, 1 = lit
float pagedShadow(vec3 pos, float viewDepth)
{
    vec4 position = vec4(pos, 1.0);
    float lit = 1.0;
    if (viewDepth <= shadowSplits.x)
    {
        SGX_ShadowPCF4(shadowMap0, mul(shadowMatrix[0], position), invShadowMapSize.xy, lit);
    }
    else if (viewDepth <= shadowSplits.y)
    {
        SGX_ShadowPCF4(shadowMap1, mul(shadowMatrix[1], position), invShadowMapSize.xy, lit);
    }
#if PSSM_NUM_SPLITS > 2
    else if (viewDepth <= shadowSplits.z)
    {
        SGX_ShadowPCF4(shadowMap2, mul(shadowMatrix[2], position), invShadowMapSize.xy, lit);
    }
#endif
#if PSSM_NUM_SPLITS > 3
    else if (viewDepth <= shadowSplits.w)
    {
        SGX_ShadowPCF4(shadowMap3, mul(shadowMatrix[3], position), invShadowMapSize.xy, lit);
    }
#endif
    return SGX_FadeOutShadow(lit, viewDepth / shadowSplits.w); // w is the end of the last one
}
