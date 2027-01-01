/*
-----------------------------------------------------------------------------
This source file is part of OGRE
(Object-oriented Graphics Rendering Engine)
For the latest info, see http://www.ogre3d.org

Copyright (c) 2000-2014 Torus Knot Software Ltd
Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.
-----------------------------------------------------------------------------
*/

//-----------------------------------------------------------------------------
// Program Name: SGXLib_Lighting
// Program Desc: Per pixel lighting functions.
// Program Type: Vertex/Pixel shader
// Language: GLSL
// Notes: Implements core functions for FFPLighting class.
// based on lighting engine. 
// See http://msdn.microsoft.com/en-us/library/bb147178.aspx
//-----------------------------------------------------------------------------

#include "RTSLib_Lighting.glsl"
#ifdef HAVE_AREA_LIGHTS
#include "RTSLib_LTC.glsl"
#endif

#include "RoRLib_LightLimit.glsl"

#ifdef OGRE_HLSL
void SGX_Flip_Backface_Normal(in float triArea, in float targetFlipped, inout vec3 normal)
{
#if OGRE_HLSL == 3
	triArea *= -1.0;
	triArea *= targetFlipped;
#endif
	if(triArea < 0.0)
		normal *= -1.0;
}
#else
void SGX_Flip_Backface_Normal(in bool frontFacing, in float targetFlipped, inout vec3 normal)
{
	if(!frontFacing)
		normal *= -1.0;
}
#endif

void evaluateLight(
				in vec3 vNormal,
				in f32vec3 vViewPos,
				in vec4 vLightPos,
				in vec4 vAttParams,
				in vec4 vLightDirView,
				in vec4 spotParams,
				in vec3 vDiffuseColour,
				in float shadowFactor,
				inout vec3 vOutDiffuse
#ifdef USE_SPECULAR
				, in vec3 vSpecularColour,
				in float fSpecularPower,
				inout vec3 vOutSpecular
#endif
				)
{

    vec3 vLightView = vLightPos.xyz;

	float fAtten = shadowFactor;
    if (vLightPos.w != 0.0)
    {
		f32vec3 tmp = vLightPos.xyz - vViewPos;
        float fLightD     = length(tmp);

        if(fLightD > vAttParams.x)
            return;

		vLightView = tmp / fLightD; // normalize
		fAtten    *= getDistanceAttenuation(vAttParams, fLightD);
    }
	else
	{
		vLightView = normalize(vLightView);
	}

	vec3 vNormalView = normalize(vNormal);
	float nDotL		   = saturate(dot(vNormalView, vLightView));
	
	if (nDotL <= 0.0)
		return;

    if(spotParams.w != 0.0)
    {
        fAtten *= getAngleAttenuation(spotParams.xyz, vLightDirView.xyz, vLightView);
    }

	vOutDiffuse  += vDiffuseColour * nDotL * fAtten;

#ifdef USE_SPECULAR
	f32vec3 vView       = -normalize(vViewPos);
	f32vec3 vHalfWay    = normalize(vView + vLightView);
	float32_t nDotH  = saturate(dot(vNormalView, vHalfWay));
#ifdef NORMALISED
	vSpecularColour *= (fSpecularPower + 8.0)/(8.0 * M_PI);
#endif
	vOutSpecular += vSpecularColour * pow(nDotH, fSpecularPower) * fAtten;
#endif
}

#ifndef USE_FROXELS
#define CURRENT_LIGHT_COUNT LIGHT_COUNT
#define GET_LIGHT_INDEX(n) n
#endif

#if LIGHT_COUNT > 0
// RoR: the lists of lights are read where they are, the uniforms of OGRE's auto constants. A function gets a copy of a list
// which it takes as argument, and AMD's OpenGL driver really makes it: 2.5 kB for each pixel.
#ifdef TVC_DIFFUSE
#define LIGHT_DIFFUSE_COLOURS light_diffuse_colour_power_scaled_array
#else
#define LIGHT_DIFFUSE_COLOURS derived_light_diffuse_colour_array
#endif
#ifdef TVC_SPECULAR
#define LIGHT_SPECULAR_COLOURS light_specular_colour_power_scaled_array
#else
#define LIGHT_SPECULAR_COLOURS derived_light_specular_colour_array
#endif

void FFP_Lights(
#ifdef SHADOWLIGHT_COUNT
				in float shadowFactor[SHADOWLIGHT_COUNT],
#endif
#ifdef HAVE_AREA_LIGHTS
				in sampler2D ltcLUT1,
				in sampler2D ltcLUT2,
#endif
				in vec3 vNormal,
				in f32vec3 vViewPos,
				in f32vec4 unusedVLightPos[LIGHT_COUNT],
				in f32vec4 unusedVAttParams[LIGHT_COUNT],
				in f32vec4 unusedVLightDirView[LIGHT_COUNT],
				in f32vec4 unusedSpotParams[LIGHT_COUNT],
				in f32vec4 unusedVDiffuseColour[LIGHT_COUNT],
				inout vec3 vOutDiffuse
#if defined(TVC_DIFFUSE) || defined(TVC_SPECULAR)
				, in vec4 vInVertexColour
#endif
#ifdef USE_SPECULAR
				, in f32vec4 unusedVSpecularColour[LIGHT_COUNT],
				in float fSpecularPower,
				inout vec3 vOutSpecular
#endif
#ifdef USE_FROXELS
				, in FroxelLights lights
#endif
				)
{
	for (int n = 0; n < CURRENT_LIGHT_COUNT; ++n)
	{
		int i = GET_LIGHT_INDEX(n);

		// resolve per-light inputs: vertex colour tracking and shadows
		vec3 dcol = LIGHT_DIFFUSE_COLOURS[i].rgb;
#ifdef TVC_DIFFUSE
		dcol *= vInVertexColour.rgb;
#endif
		vec3 scol = vec3_splat(0.0);
#ifdef USE_SPECULAR
		scol = LIGHT_SPECULAR_COLOURS[i].rgb;
#ifdef TVC_SPECULAR
		scol *= vInVertexColour.rgb;
#endif
#endif
		float fShadowFactor = 1.0;
#ifdef SHADOWLIGHT_COUNT
		// lights beyond SHADOWLIGHT_COUNT do not cast shadows
		if (i < SHADOWLIGHT_COUNT)
			fShadowFactor = shadowFactor[i];
#endif

#ifdef HAVE_AREA_LIGHTS
		if (spotlight_params_array[i].w == 2.0)
		{
			// rect area light - evaluated in linear space
			float roughness = 1.0;
#ifdef USE_SPECULAR
			roughness = saturate(1.0 - fSpecularPower/128.0); // specular power to roughness
			roughness *= roughness; // perceptual to physical roughness
#endif
			evaluateRectLight(ltcLUT1, ltcLUT2, roughness, normalize(vNormal), vViewPos,
							  light_position_view_space_array[i].xyz, spotlight_params_array[i].xyz, light_attenuation_array[i].xyz, scol, dcol);

			// linear to gamma
			dcol = pow(dcol * fShadowFactor, vec3_splat(1.0/2.2));
			vOutDiffuse += dcol;
#ifdef USE_SPECULAR
			scol = pow(scol * fShadowFactor, vec3_splat(1.0/2.2));
			vOutSpecular += scol;
#endif
			continue;
		}
#endif

		evaluateLight(vNormal, vViewPos, light_position_view_space_array[i], light_attenuation_array[i], light_direction_view_space_array[i],
					  spotlight_params_array[i], dcol, fShadowFactor, vOutDiffuse
#ifdef USE_SPECULAR
					  , scol, fSpecularPower, vOutSpecular
#endif
					  );
	}

#ifndef USE_LINEAR_COLOURS
	// RoR: OGRE ends the sum at 1 after each light, the sun of old maps lost a part of its light and its colour
	vOutDiffuse = RoR_LimitLight(vOutDiffuse, LIGHT_DIFFUSE_COLOURS[0].a);
#ifdef USE_SPECULAR
	vOutSpecular = RoR_LimitLight(vOutSpecular, LIGHT_DIFFUSE_COLOURS[0].a);
#endif
#endif
}
#endif