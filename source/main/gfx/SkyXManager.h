/*
This source file is part of Rigs of Rods
Copyright 2005-2012 Pierre-Michel Ricordel
Copyright 2007-2012 Thomas Fischer

For more information, see http://www.rigsofrods.com/

Rigs of Rods is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License version 3, as
published by the Free Software Foundation.

Rigs of Rods is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with Rigs of Rods.  If not, see <http://www.gnu.org/licenses/>.
*/

#pragma once

#include "Application.h"
#include "CameraManager.h"

#include "gfx/skyx/SkyX.h"

#include <algorithm>
#include <memory>

namespace RoR {

class RainShelter;
class SkyLight;
class Snowflakes;
class SnowTracks;
class SkyXWeatherAudio;
class SkyXRainParticles;

/// @addtogroup Gfx
/// @{

class SkyXManager
{
public:
	SkyXManager(Ogre::String configFile);
	~SkyXManager();

	Ogre::Vector3 getMainLightDirection();

	Ogre::Light* getMainLight();

	/// @param audio_dt Time step of the simulation for sky, rain and weather sounds: 0 = paused (everything freezes, sounds are silent); negative = unknown, same as dt.
	bool update( float dt, float audio_dt = -1.f );

	SkyXWeatherAudio* GetWeatherAudio() { return mWeatherAudio.get(); }
	SkyXRainParticles* GetRainParticles() { return mRainParticles.get(); }

	Snowflakes& GetSnowflakes() { return *mSnowflakes; }

	bool InitLight();

	bool UpdateSkyLight();
	/// Sun direction and colours and the scene's ambient light, after Caelum's lighting model
	void UpdateSceneLight();

	/// Caelum's lighting model: the sky's light at the sun's (moon's) elevation times these multipliers gives the
	/// sun's colours, the ambient light and the fog colour. Defaults are those of Caelum's own default sky
	/// (CaelumSystem::autoConfigure()); a converted Caelum map brings the values of its script.
	struct SunLightModel
	{
		bool sun_present = true;
		Ogre::ColourValue ambient_multiplier = Ogre::ColourValue(0.5f, 0.5f, 0.5f);
		Ogre::ColourValue diffuse_multiplier = Ogre::ColourValue(3.f, 3.f, 2.7f);
		Ogre::ColourValue specular_multiplier = Ogre::ColourValue(5.f, 5.f, 5.f);
		bool sun_auto_disable = true;
		float sun_auto_disable_threshold = 0.05f;
		bool moon_present = true; //!< The moon only adds ambient light (RoR always kept Caelum's moon light off)
		Ogre::ColourValue moon_ambient_multiplier = Ogre::ColourValue(0.2f, 0.2f, 0.2f);
		Ogre::ColourValue minimum_ambient_light = Ogre::ColourValue(0.1f, 0.1f, 0.3f);
		bool manage_ambient_light = true; //!< false: the scene's ambient light is left as the terrain set it
		Ogre::ColourValue fog_colour_multiplier = Ogre::ColourValue(1.f, 1.f, 1.f); //!< times the sky's horizon colour
	};
	void SetSunLightModel(const SunLightModel& model) { mSunLightModel = model; this->UpdateSceneLight(); }
	const SunLightModel& GetSunLightModel() const { return mSunLightModel; }
	void SetFogColourMultiplier(const Ogre::ColourValue& c) { mSunLightModel.fog_colour_multiplier = c; }

	/// Stores the scene fog as the terrain set it up (mode, range, density), for "Reset to map values".
	/// Call after the terrain configured the fog.
	void CommitFogDefaults();
	float GetDarkness(); //!< At this time of day: 0 as long as the sun is up, 1 at night
	static float GetNightWeight(float point); //!< 0 by day, 1 at night; point = (sun height + 1) / 2
	float GetNightScale(float point) const;   //!< Night brightness slider, applied at night only

	SkyX::SkyX* GetSkyX() { return mSkyX; }
	SkyX::BasicController* GetBasicController() { return mBasicController; }

	/// Time speed (sim hours per real second) used when no time key is pressed. Initially from the .skx file.
	float GetBaseTimeMultiplier() const { return mBaseTimeMultiplier; }
	void SetBaseTimeMultiplier(float m) { mBaseTimeMultiplier = m; }

	/// Time of day in hours [0-24]
	float GetTimeOfDay();
	void SetTimeOfDay(float hour);
	std::string GetPrettyTime(); //!< "HH:MM"

	/// Lets the scene fog colour follow the sky (fog itself must be enabled by the terrain).
	void SetFogFollowsSky(bool v) { mFogFollowsSky = v; }
	bool GetFogFollowsSky() const { return mFogFollowsSky; }

	/// Stores the current sky state as the map defaults ("Reset to map defaults" in the sky settings).
	/// Call after the sky was configured from outside the .skx file (e.g. a converted Caelum script).
	void CommitMapDefaults() { this->SaveMapDefaults(); }

	/// The water color is recomputed from a time-of-day gradient every frame; while an override is set, it is used instead.
	void SetWaterColorOverride(const Ogre::Vector3& color) { mWaterColorOverride = color; mHasWaterColorOverride = true; }
	void ClearWaterColorOverride() { mHasWaterColorOverride = false; }
	bool HasWaterColorOverride() const { return mHasWaterColorOverride; }
	Ogre::Vector3 GetWaterColor(); //!< At this time of day
	float GetWaterBrightness();    //!< Water isn't lit by the scene, so it's dimmed at night

	/// Brightness of the night: 1 = default, 0 = pitch black, >1 = brighter (moonlit) night.
	/// Scales the main light and the scene ambient light while the sun is below the horizon (smooth transition at dusk and dawn).
	void SetNightBrightness(float value) { mNightBrightness = std::max(0.f, value); }
	float GetNightBrightness() const { return mNightBrightness; }

	/// The sky as a light source for physically based materials, created with the first one
	Ogre::Vector3 GetWind() const; //!< Up to 1 for a storm
	SkyLight& GetSkyLight();
	/// Where rain and snow don't get to, created on first use
	RainShelter& GetRainShelter();
	/// What vehicles leave in the lying snow, created on first use
	SnowTracks& GetSnowTracks();
	void MarkWeatherTexturesUsed(); //!< To be called whenever something with them is drawn

	/// Water on the ground, roads and terrain objects, 0 - 1. Rain wets the ground first and fills puddles later, both dry up again.
	float GetGroundWetness() const { return mGroundWetness; }
	float GetPuddles() const { return mPuddles; }
	float GetLyingSnow() const { return mLyingSnow; } //!< 0 - 1, snowfall adds to it and only rain takes it away
	void SetGroundWater(float wetness, float puddles, float snow) { mGroundWetness = wetness; mPuddles = puddles; mLyingSnow = snow; }
	/// For the shaders, updated every frame: wetness, puddles, height of the sea, how far above it the waves wet the shore
	Ogre::Vector4 const& GetWaterForShaders() const { return mWaterForShaders; }
	static constexpr float MAX_SNOW_HEIGHT = 0.25f; //!< Meters. Deeper tracks don't look good
	/// Meters, of the untouched snow. The ground of the physics stays where it is.
	float GetSnowHeight() const { return mLyingSnow * Ogre::Math::Clamp(App::sim_snow_height->getFloat(), 0.f, MAX_SNOW_HEIGHT); }
	static bool IsSnow(std::string const& precipitation_texture); //!< The kinds which stay on the ground
	float GetRainfall() const { return mRainfall; } //!< 0 - 1
	float GetSnowfall() const { return mSnowfall; } //!< 0 - 1
	/// If not automatic, the ground stays as it is.
	void SetGroundWaterAutomatic(bool v) { mGroundWaterAutomatic = v; }
	bool IsGroundWaterAutomatic() const { return mGroundWaterAutomatic; }

	/// Restores the sky settings that the map (terrn2/SkyX config) created the sky with.
	void ResetToMapDefaults();

protected:
	Ogre::Light *mLight1 = nullptr;
	Ogre::ColourValue mSkyLightColour = Ogre::ColourValue::Black; //!< Light of the sky at the sun's elevation (tints rain), also when the sun is below the horizon
	SunLightModel mSunLightModel;

	struct FogDefaults
	{
		bool valid = false;
		Ogre::FogMode mode = Ogre::FOG_NONE;
		Ogre::ColourValue colour;
		Ogre::Real density = 0.f, start = 0.f, end = 0.f;
		Ogre::ColourValue colour_multiplier = Ogre::ColourValue::White;
		bool follows_sky = false;
	};
	FogDefaults mFogDefaults;
	
	SkyX::SkyX* mSkyX = nullptr;
	SkyX::BasicController* mBasicController = nullptr;

	SkyX::ColorGradient mWaterGradient;

	SkyX::CfgFileManager* mCfgFileManager = nullptr;

	/// Rain/wind/thunder sounds
	std::unique_ptr<SkyXWeatherAudio> mWeatherAudio;

	std::unique_ptr<SkyLight> mSkyLight;
	std::unique_ptr<RainShelter> mRainShelter;
	std::unique_ptr<SnowTracks> mSnowTracks;

	void UpdateGroundWater(float dt);
	float mGroundWetness = 0.f;
	float mPuddles = 0.f;
	float mLyingSnow = 0.f;
	float mRainfall = 0.f;
	float mSnowfall = 0.f;
	static constexpr float NO_SEA = -1.0e6f;
	Ogre::Vector4 mWaterForShaders = Ogre::Vector4(0.f, 0.f, NO_SEA, 0.1f);
	bool mGroundWaterAutomatic = true;
	bool mGroundWaterStarted = false; //!< Maps which start with rain or snow have it on the ground already

	/// 3D rain streaks around the camera
	std::unique_ptr<SkyXRainParticles> mRainParticles;

	/// The same for snow
	std::unique_ptr<Snowflakes> mSnowflakes;
	void UpdateSnowflakes(float dt, Ogre::Vector3 const& camera_position);

    int mLastHour = 0;

	void SaveMapDefaults();

	/// Precipitation drops react to movement of the player (not to camera orbiting/zooming)
	void DetectPlayerMovement(float dt);

	ActorPtr mLastPlayerActor;
	CameraManager::CameraBehaviors mLastCameraBehavior = CameraManager::CAMERA_BEHAVIOR_INVALID;
	Ogre::Vector3 mLastPlayerPosition = Ogre::Vector3::ZERO;

	/// Sky state right after the map was loaded
	struct MapDefaults
	{
		bool valid = false;
		SkyX::AtmosphereManager::Options atmosphere;
		bool starfield = true;
		Ogre::Real moonPhase = 0.f;
		Ogre::Real sunrise = 7.5f;
		Ogre::Real sunset = 20.5f;
		bool vclouds = false;
		Ogre::Vector2 vcloudsWeather = Ogre::Vector2::ZERO;
		Ogre::Vector2 vcloudsHeight = Ogre::Vector2::ZERO;
		Ogre::Real vcloudsWindSpeed = 0.f;
		Ogre::Radian vcloudsWindDir;
		Ogre::Real vcloudsOpacity = 1.f;
		Ogre::Real vcloudsFieldScale = 1.f;
		Ogre::Real vcloudsNoiseScale = 4.2f;
		Ogre::Vector3 vcloudsTint = Ogre::Vector3(1.f, 1.f, 1.f);
		Ogre::Vector4 vcloudsLightResponse = Ogre::Vector4::ZERO;
		Ogre::Vector4 vcloudsAmbientFactors = Ogre::Vector4::ZERO;
		bool lightning = false;
		Ogre::Real lightningAvgTime = 1.5f;
		Ogre::Real lightningSpeed = 2.f;
		Ogre::Vector3 lightningColor = Ogre::Vector3(1.f, 0.925f, 0.85f);
		bool astronomical = false;
		float latitude = 45.f;
		int dayOfYear = 150;
		float precipIntensity = 0.f;
		std::string precipTexture;
		Ogre::ColourValue precipColour = Ogre::ColourValue::White;
		float precipSpeed = 0.85f;
	} mMapDefaults;

	float mNightBrightness = 1.f;

	bool mHasWaterColorOverride = false;
	Ogre::Vector3 mWaterColorOverride = Ogre::Vector3::ZERO;

	/// Underwater the viewport background and fog take the water colour (map edge shows blue water instead of black).
	struct UnderwaterLook
	{
		float         sight = 1.f; //!< How far one can see, meters
		Ogre::Vector3 colour = Ogre::Vector3::ZERO;
	};
	void UpdateUnderwaterView(bool camUnderwater, UnderwaterLook const& look);
	UnderwaterLook GetUnderwaterLook(Ogre::Vector3 const& position);
	bool mUwActive = false;
	Ogre::ColourValue mUwSavedBackground;
	Ogre::FogMode mUwSavedFogMode = Ogre::FOG_NONE;
	Ogre::ColourValue mUwSavedFogColour;
	Ogre::Real mUwSavedFogDensity = 0.f, mUwSavedFogStart = 0.f, mUwSavedFogEnd = 0.f;
    float mBaseTimeMultiplier = 0.01f;
    bool mFogFollowsSky = false;

    /// High above the ground the fog range grows with the height, otherwise the whole terrain is swallowed by fog.
    void UpdateAltitudeFog(const Ogre::Vector3& camPos);
    bool mAltFogValid = false;
    Ogre::FogMode mAltFogMode = Ogre::FOG_NONE;
    Ogre::Real mAltFogDensity = 0.f, mAltFogStart = 0.f, mAltFogEnd = 0.f;      //!< fog as the map set it
    Ogre::Real mAltFogSetDensity = 0.f, mAltFogSetStart = 0.f, mAltFogSetEnd = 0.f; //!< what we applied last
};

/// @} // addtogroup Gfx

} // namespace RoR
