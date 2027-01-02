/*
	This source file is part of Rigs of Rods
	Copyright 2005-2012 Pierre-Michel Ricordel
	Copyright 2007-2012 Thomas Fischer
	Copyright 2013-2014 Petr Ohlidal

	For more information, see http://www.rigsofrods.com/

	Rigs of Rods is free software: you can redistribute it and/or modify
	it under the terms of the GNU General Public License version 3, as
	published by the Free Software Foundation.

	Rigs of Rods is distributed in the hope that it will be useful,
	but WITHOUT ANY WARRANTY; without even the implied warranty of
	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
	GNU General Public License for more details.

	You should have received a copy of the GNU General Public License
	along with Rigs of Rods. If not, see <http://www.gnu.org/licenses/>.
*/

#include "SkyXManager.h"
#include <cstdlib>

#include "Actor.h"
#include "AppContext.h"
#include "CameraManager.h"
#include "Character.h"
#include "CharacterFactory.h"
#include "GameContext.h"
#include "GfxScene.h"
#include "HydraxWater.h"
#include "RainShelter.h"
#include "SceneFog.h"
#include "SceneSnow.h"
#include "SkyLight.h"
#include "SkyXRainParticles.h"
#include "Snowflakes.h"
#include "SkyXWeatherAudio.h"
#include "SnowTracks.h"
#include "Terrain.h"
#include "TerrainGeometryManager.h"

#include <algorithm>

using namespace Ogre;
using namespace RoR;

namespace {

/// Brightness of Caelum's default sky (EarthClearSky2.png, the grey average of the diagonal Caelum samples)
/// over the elevation of the light direction: 0 = sun at the zenith, 0.5 = horizon, 1 = nadir
const float CAELUM_SKY_LIGHT[] = {
    0.552f, 0.552f, 0.552f, 0.548f, 0.549f, 0.556f, 0.557f, 0.563f, 0.567f, 0.573f, 0.576f, 0.582f,
    0.584f, 0.592f, 0.595f, 0.599f, 0.603f, 0.609f, 0.614f, 0.620f, 0.622f, 0.630f, 0.634f, 0.641f,
    0.644f, 0.644f, 0.644f, 0.638f, 0.631f, 0.626f, 0.621f, 0.613f, 0.612f, 0.612f, 0.599f, 0.561f,
    0.514f, 0.478f, 0.431f, 0.374f, 0.239f, 0.059f, 0.046f, 0.026f, 0.026f, 0.026f, 0.026f, 0.026f,
    0.026f, 0.026f, 0.026f, 0.026f, 0.026f, 0.026f, 0.026f, 0.026f, 0.026f, 0.026f, 0.026f, 0.026f,
    0.026f, 0.026f, 0.026f, 0.026f
};

float GetCaelumSkyLight(float elevation)
{
    const int last = static_cast<int>(sizeof(CAELUM_SKY_LIGHT) / sizeof(CAELUM_SKY_LIGHT[0])) - 1;
    const float x = std::min(std::max(elevation, 0.f), 1.f) * last;
    const int i = std::min(static_cast<int>(x), last - 1);
    return CAELUM_SKY_LIGHT[i] + (CAELUM_SKY_LIGHT[i + 1] - CAELUM_SKY_LIGHT[i]) * (x - i);
}

/// Caelum's fog colour: the bottom row of EarthClearSky2.png (the horizon) over the same elevation as above
const float CAELUM_FOG_COLOUR[][3] = {
    {0.698f, 0.769f, 0.831f}, {0.698f, 0.769f, 0.831f}, {0.698f, 0.769f, 0.831f}, {0.698f, 0.773f, 0.835f},
    {0.698f, 0.769f, 0.835f}, {0.702f, 0.769f, 0.835f}, {0.698f, 0.769f, 0.831f}, {0.698f, 0.773f, 0.831f},
    {0.698f, 0.773f, 0.831f}, {0.702f, 0.773f, 0.831f}, {0.706f, 0.769f, 0.831f}, {0.710f, 0.769f, 0.827f},
    {0.706f, 0.769f, 0.831f}, {0.706f, 0.769f, 0.831f}, {0.710f, 0.773f, 0.831f}, {0.710f, 0.773f, 0.831f},
    {0.710f, 0.773f, 0.831f}, {0.710f, 0.773f, 0.831f}, {0.714f, 0.773f, 0.831f}, {0.714f, 0.773f, 0.831f},
    {0.714f, 0.773f, 0.831f}, {0.714f, 0.776f, 0.831f}, {0.714f, 0.776f, 0.831f}, {0.714f, 0.773f, 0.831f},
    {0.714f, 0.769f, 0.827f}, {0.710f, 0.757f, 0.812f}, {0.702f, 0.733f, 0.784f}, {0.694f, 0.698f, 0.737f},
    {0.686f, 0.651f, 0.671f}, {0.675f, 0.592f, 0.588f}, {0.663f, 0.533f, 0.510f}, {0.659f, 0.490f, 0.447f},
    {0.655f, 0.459f, 0.400f}, {0.651f, 0.427f, 0.357f}, {0.580f, 0.396f, 0.357f}, {0.424f, 0.329f, 0.369f},
    {0.294f, 0.278f, 0.369f}, {0.247f, 0.255f, 0.353f}, {0.220f, 0.231f, 0.333f}, {0.188f, 0.208f, 0.310f},
    {0.106f, 0.137f, 0.267f}, {0.024f, 0.063f, 0.220f}, {0.020f, 0.043f, 0.129f}, {0.016f, 0.024f, 0.039f},
    {0.016f, 0.024f, 0.039f}, {0.016f, 0.024f, 0.039f}, {0.016f, 0.024f, 0.039f}, {0.016f, 0.024f, 0.039f},
    {0.016f, 0.024f, 0.039f}, {0.016f, 0.024f, 0.039f}, {0.016f, 0.024f, 0.039f}, {0.016f, 0.024f, 0.039f},
    {0.016f, 0.024f, 0.039f}, {0.016f, 0.024f, 0.039f}, {0.016f, 0.024f, 0.039f}, {0.016f, 0.024f, 0.039f},
    {0.016f, 0.024f, 0.039f}, {0.016f, 0.024f, 0.039f}, {0.016f, 0.024f, 0.039f}, {0.016f, 0.024f, 0.039f},
    {0.016f, 0.024f, 0.039f}, {0.016f, 0.024f, 0.039f}, {0.016f, 0.024f, 0.039f}, {0.016f, 0.024f, 0.039f}
};

Ogre::ColourValue GetCaelumFogColour(float elevation)
{
    const int last = static_cast<int>(sizeof(CAELUM_FOG_COLOUR) / sizeof(CAELUM_FOG_COLOUR[0])) - 1;
    const float x = std::min(std::max(elevation, 0.f), 1.f) * last;
    const int i = std::min(static_cast<int>(x), last - 1);
    const float f = x - i;
    const float* a = CAELUM_FOG_COLOUR[i];
    const float* b = CAELUM_FOG_COLOUR[i + 1];
    return Ogre::ColourValue(a[0] + (b[0] - a[0]) * f, a[1] + (b[1] - a[1]) * f, a[2] + (b[2] - a[2]) * f);
}

} // namespace

SkyXManager::SkyXManager(Ogre::String configFile)
{
	InitLight();

	//Ogre::ResourceGroupManager::getSingleton().addResourceLocation("..\\resource\\SkyX\\","FileSystem", "SkyX",true); //Temp

	mBasicController = new SkyX::BasicController(/*deleteBySkyX=*/false); // deleted in ~SkyXManager()
	mSkyX = new SkyX::SkyX(App::GetGfxScene()->GetSceneManager(), mBasicController);

	mCfgFileManager = new SkyX::CfgFileManager(mSkyX, mBasicController, App::GetCameraManager()->GetCamera());
	mCfgFileManager->load(configFile);
	mBaseTimeMultiplier = mSkyX->getTimeMultiplier();

	mSkyX->create();

	// No Ogre frame listener: SkyXManager::update() is the single update path (was updated twice per frame).
	RoR::App::GetAppContext()->GetRenderWindow()->addListener(mSkyX);

	// Needed for precipitation (ported from Caelum) to know which viewports to create compositor instances for.
	mSkyX->attachViewport(RoR::App::GetAppContext()->GetViewport());

	// Lightning bolts should end on the ground (terrain or water), not in mid-air
	mSkyX->getVCloudsManager()->getVClouds()->getLightningManager()->setGroundHeightFunction(
		[](Ogre::Real x, Ogre::Real z) -> Ogre::Real
		{
			const TerrainPtr terrain = App::GetGameContext()->GetTerrain();
			if (terrain == nullptr)
				return 0.f;
			float h = terrain->getHeightAt(x, z);
			if (terrain->getWater() != nullptr)
				h = std::max(h, terrain->getWaterHeight());
			return h;
		});

	mWeatherAudio.reset(new SkyXWeatherAudio(mSkyX));
	mRainParticles.reset(new SkyXRainParticles(mSkyX, App::GetGfxScene()->GetSceneManager()));
	mSnowflakes.reset(new Snowflakes(App::GetGfxScene()->GetSceneManager()));

	// The terrain loads before the first update(): its survey map texture and light map need the sky's light already
	this->UpdateSceneLight();
	// The terrain computes its light map for this hour while loading (Terrain::initialize()); update() only redoes
	// it when the hour changes - starting at 0, it was recomputed right after loading, in the background
	mLastHour = round(mBasicController->getTime().x);

	this->SaveMapDefaults();
}

SkyXManager::~SkyXManager()
{
    // Must happen before SkyX is removed (unregisters from the clouds and the lightning manager)
    mSkyLight.reset();
    mRainShelter.reset();
    mSnowTracks.reset();
    SceneSnow::Set(0.f); // The next map may have no SkyX
    this->UpdateUnderwaterView(false, UnderwaterLook());
    mWeatherAudio.reset();
    mRainParticles.reset();
    mSnowflakes.reset();

    // Removes the precipitation compositor from the (persistent) viewport
    mSkyX->detachViewport(RoR::App::GetAppContext()->GetViewport());

    RoR::App::GetAppContext()->GetRenderWindow()->removeListener(mSkyX);
    mSkyX->remove();

    delete mCfgFileManager;
    mCfgFileManager = nullptr;

    delete mSkyX;
    mSkyX = nullptr;

    delete mBasicController;
    mBasicController = nullptr;
}

Vector3 SkyXManager::getMainLightDirection()
{
	if (mBasicController != nullptr)
		return mBasicController->getSunDirection();
	return Ogre::Vector3(0.0,0.0,0.0);
}

Light *SkyXManager::getMainLight()
{
	return mLight1;
}

bool SkyXManager::update(float dt, float audio_dt)
{
	UpdateSkyLight();

	// Freeze time of day, clouds, wind and lightning while the simulation is paused (also affects SkyX's own frame listener)
	if (audio_dt >= 0.f)
		mSkyX->setPaused(audio_dt <= 0.f);
	mSkyX->update(dt);

	// Precipitation (ported from Caelum): drops are tinted by the current ambient light
	this->DetectPlayerMovement(dt);
	mSkyX->getPrecipitationController()->update(dt, mSkyLightColour);

	mWeatherAudio->Update(audio_dt < 0.f ? dt : audio_dt);

	// 3D rain (dt = 0 freezes it while paused)
	const Ogre::Vector3 camPos = App::GetCameraManager()->GetCameraNode()->_getDerivedPosition();
	const auto water = App::GetGameContext()->GetTerrain()->getWater();
	const bool camUnderwater = App::GetGameContext()->GetTerrain()->IsUnderWater(camPos);
	mRainParticles->Update(audio_dt < 0.f ? dt : audio_dt, camPos, mSkyLightColour, camUnderwater);
	this->UpdateUnderwaterView(camUnderwater, camUnderwater ? this->GetUnderwaterLook(camPos) : UnderwaterLook());
	if (!mUwActive)
		this->UpdateAltitudeFog(camPos);

	this->UpdateGroundWater(audio_dt < 0.f ? dt : audio_dt);
	mWaterForShaders = Ogre::Vector4(mGroundWetness, mPuddles, NO_SEA, 0.1f);
	SceneSnow::Set(mLyingSnow);
	if (water != nullptr)
	{
		const float WET_SHORE = 0.35f; // Meters above still water, the sand soaks it up
		mWaterForShaders.z = water->GetStaticWaterHeight();
		mWaterForShaders.w = WET_SHORE + 0.6f * Ogre::Math::Clamp(water->GetHydraxMaxWaveAmplitude(), 0.f, 1.5f);
	}
	this->UpdateSnowflakes(audio_dt < 0.f ? dt : audio_dt, camPos);
	// Snowflakes are everywhere where they should be, they need no layer on the screen
	mSkyX->getPrecipitationController()->setScreenEffectEnabled(mSnowfall <= 0.f || !Snowflakes::IsSupported() || !mSnowflakes->IsEnabled());
	mSkyX->getPrecipitationController()->setScreenEffectShelter(mRainParticles->GetShelter());
	if (mSnowTracks != nullptr)
	{
		const float SECONDS_TO_FILL_TRACKS = 120.f; // In heavy snowfall
		if (mLyingSnow <= 0.01f)
		{
			mSnowTracks->Clear();
		}
		mSnowTracks->Fill(mSnowfall * (audio_dt < 0.f ? dt : audio_dt) / SECONDS_TO_FILL_TRACKS);
		mSnowTracks->Update(camPos);
	}
	if (mRainShelter != nullptr)
	{
		mRainShelter->Update(dt, camPos);
	}
	if (mSkyLight != nullptr)
	{
		const float elevation = 0.5f - 0.5f * getMainLightDirection().y;
		mSkyLight->Update(dt, App::GetCameraManager()->GetCamera(), GetCaelumFogColour(elevation) * GetNightScale(1.f - elevation));
	}
	return true;
}

Ogre::Vector3 SkyXManager::GetWind() const
{
	return SkyXRainParticles::GetWind(mSkyX);
}

SkyLight& SkyXManager::GetSkyLight()
{
	if (mSkyLight == nullptr)
	{
		mSkyLight.reset(new SkyLight(mSkyX, App::GetGfxScene()->GetSceneManager(), mSkyLightColour));
	}
	return *mSkyLight;
}

RainShelter& SkyXManager::GetRainShelter()
{
	if (mRainShelter == nullptr)
	{
		mRainShelter.reset(new RainShelter(App::GetGfxScene()->GetSceneManager()));
	}
	return *mRainShelter;
}

SnowTracks& SkyXManager::GetSnowTracks()
{
	if (mSnowTracks == nullptr)
	{
		mSnowTracks.reset(new SnowTracks());
	}
	return *mSnowTracks;
}

void SkyXManager::UpdateSnowflakes(float dt, Ogre::Vector3 const& camera_position)
{
	const std::string texture = mSkyX->getPrecipitationController()->getTextureName();
	Snowflakes::Kind kind;
	if (texture.find("snowgrains") != std::string::npos)
	{
		kind.size = 0.6f;
		kind.fall_speed = 2.2f;
	}
	else if (texture.find("icecrystals") != std::string::npos)
	{
		kind.size = 0.45f;
		kind.fall_speed = 0.6f;
	}
	mSnowflakes->Update(dt, camera_position, mSnowfall, kind, SkyXRainParticles::GetWindDrift(mSkyX), mSkyLightColour,
		mWaterForShaders.z, (mSnowfall > 0.f && Snowflakes::IsSupported()) ? &this->GetRainShelter() : nullptr);
}

void SkyXManager::MarkWeatherTexturesUsed()
{
	this->GetSkyLight().MarkUsed();
	if (mGroundWetness + mPuddles + mLyingSnow > 0.f)
	{
		this->GetRainShelter().MarkUsed();
	}
}

bool SkyXManager::IsSnow(std::string const& precipitation_texture)
{
	return precipitation_texture.find("snow") != std::string::npos || precipitation_texture.find("icecrystals") != std::string::npos;
}

void SkyXManager::UpdateGroundWater(float dt)
{
	SkyX::PrecipitationController* prec = mSkyX->getPrecipitationController();
	const std::string texture = prec->getTextureName();
	const bool is_frozen = IsSnow(texture);
	const float intensity = Ogre::Math::Clamp(prec->getIntensity(), 0.f, 1.f);
	mRainfall = is_frozen ? 0.f : intensity;
	mSnowfall = is_frozen ? intensity : 0.f;
	if (!mGroundWaterAutomatic)
		return;

	const float SECONDS_TO_WET = 40.f;      // In heavy rain
	const float SECONDS_TO_FILL = 150.f;    // Puddles, also in heavy rain
	const float SECONDS_TO_EMPTY = 200.f;   // Puddles
	const float SECONDS_TO_DRY = 200.f;     // The ground, once the puddles are nearly gone
	const float SECONDS_TO_SNOW_IN = 180.f; // In heavy snowfall
	const float SECONDS_TO_THAW = 120.f;    // In heavy rain

	const float rain = mRainfall;
	const float snowfall = mSnowfall;

	// Drizzle leaves damp ground, and only heavy rain fills all the puddles
	const float wetness = std::min(1.f, rain * 3.f);
	const float puddles = rain;
	if (!mGroundWaterStarted)
	{
		mGroundWaterStarted = true;
		mGroundWetness = wetness;
		mPuddles = puddles;
		mLyingSnow = (snowfall > 0.f) ? 1.f : 0.f;
		return;
	}

	mLyingSnow = Ogre::Math::Clamp(mLyingSnow + dt * (snowfall / SECONDS_TO_SNOW_IN - rain / SECONDS_TO_THAW), 0.f, 1.f);

	if (mPuddles < puddles)
	{
		mPuddles = std::min(puddles, mPuddles + dt * rain / SECONDS_TO_FILL);
	}
	else
	{
		mPuddles = std::max(puddles, mPuddles - dt / SECONDS_TO_EMPTY);
	}
	if (mGroundWetness < wetness)
	{
		mGroundWetness = std::min(wetness, mGroundWetness + dt * wetness / SECONDS_TO_WET);
	}
	else if (mPuddles < 0.1f)
	{
		mGroundWetness = std::max(wetness, mGroundWetness - dt / SECONDS_TO_DRY);
	}
}

void SkyXManager::UpdateAltitudeFog(const Ogre::Vector3& camPos)
{
	Ogre::SceneManager* sm = App::GetGfxScene()->GetSceneManager();
	const Ogre::FogMode mode = sm->getFogMode();
	if (!RoR::SceneFog::IsOn(sm))
		return;
	// Something else changed the fog (map load, weather, underwater): take it over as the new base
	if (!mAltFogValid || mode != mAltFogMode || sm->getFogStart() != mAltFogSetStart
		|| sm->getFogEnd() != mAltFogSetEnd || sm->getFogDensity() != mAltFogSetDensity)
	{
		mAltFogValid = true;
		mAltFogMode = mode;
		mAltFogStart = sm->getFogStart();
		mAltFogEnd = sm->getFogEnd();
		mAltFogDensity = sm->getFogDensity();
	}
	const float ground = App::GetGameContext()->GetTerrain()->getHeightAt(camPos.x, camPos.z);
	const float h = std::max(0.f, camPos.y - ground);
	const float f = 1.f + std::min(std::max(h - 300.f, 0.f) / 400.f, 40.f); // x1 up to 300 m, about x32 at 12 km
	mAltFogSetStart = mAltFogStart * f;
	mAltFogSetEnd = mAltFogEnd * f;
	mAltFogSetDensity = mAltFogDensity / f;
	sm->setFog(mode, sm->getFogColour(), mAltFogSetDensity, mAltFogSetStart, mAltFogSetEnd);
}

SkyXManager::UnderwaterLook SkyXManager::GetUnderwaterLook(Ogre::Vector3 const& position)
{
	const float SEA_SIGHT = 250.f;
	const float SIGHT_PER_CLARITY = 5.f; // `RiverWaterSettings::clarity` is the way down and up again, with the bright ground below

	RiverWater const* rivers = App::GetGameContext()->GetTerrain()->GetRiverWater();
	const RiverWater::Place place = (rivers != nullptr) ? rivers->Find(position) : RiverWater::Place();
	if (!place.is_water)
		return { SEA_SIGHT, this->GetWaterColor() };

	const Ogre::Vector3 colour = this->GetWaterColor() * (1.f - place.tint.w) + Ogre::Vector3(place.tint.x, place.tint.y, place.tint.z);
	return { std::max(place.clarity * SIGHT_PER_CLARITY, 1.f), colour };
}

void SkyXManager::UpdateUnderwaterView(bool camUnderwater, UnderwaterLook const& look)
{
	Ogre::Camera* cam = App::GetCameraManager() ? App::GetCameraManager()->GetCamera() : nullptr;
	Ogre::Viewport* vp = cam ? cam->getViewport() : nullptr;
	Ogre::SceneManager* sm = App::GetGfxScene()->GetSceneManager();
	if (vp == nullptr || sm == nullptr)
		return;

	if (camUnderwater)
	{
		if (!mUwActive)
		{
			mUwSavedBackground = vp->getBackgroundColour();
			mUwSavedFogMode = sm->getFogMode();
			mUwSavedFogColour = sm->getFogColour();
			mUwSavedFogDensity = sm->getFogDensity();
			mUwSavedFogStart = sm->getFogStart();
			mUwSavedFogEnd = sm->getFogEnd();
			mUwActive = true;
		}
		const Ogre::Vector3 c = look.colour;
		const Ogre::ColourValue water(std::min(c.x, 1.f), std::min(c.y, 1.f), std::min(c.z, 1.f));
		vp->setBackgroundColour(water);
		const Ogre::Real end = (mUwSavedFogMode == Ogre::FOG_LINEAR && mUwSavedFogEnd > 0.f) ? std::min<Ogre::Real>(mUwSavedFogEnd, look.sight) : look.sight;
		// Keep the fog MODE of the map: RTSS bakes the fog mode into every generated shader,
		// so changing it invalidates and regenerates all materials (lag on every dive/surface).
		// Only colour/density/range change here - those are shader constants.
		switch (mUwSavedFogMode)
		{
		case Ogre::FOG_EXP:  sm->setFog(Ogre::FOG_EXP,  water, 4.f / end, 0.f, end); break; // exp(-4)   ~ 2% at 'end'
		case Ogre::FOG_EXP2: sm->setFog(Ogre::FOG_EXP2, water, 2.f / end, 0.f, end); break; // exp(-2^2) ~ 2% at 'end'
		default:             sm->setFog(Ogre::FOG_LINEAR, water, 0.f, 0.f, end); break;
		}
	}
	else if (mUwActive)
	{
		vp->setBackgroundColour(mUwSavedBackground);
		sm->setFog(mUwSavedFogMode, mUwSavedFogColour, mUwSavedFogDensity, mUwSavedFogStart, mUwSavedFogEnd);
		mUwActive = false;
	}
}

void SkyXManager::DetectPlayerMovement(float dt)
{
	// We only want precipitation to react to player movement, not camera orbiting/zooming.
	SkyX::PrecipitationController* prec = mSkyX->getPrecipitationController();
	const ActorPtr currentPlayerActor = App::GetGameContext()->GetPlayerActor();
	const CameraManager::CameraBehaviors behavior = App::GetCameraManager()->GetCurrentBehavior();

	if (currentPlayerActor == mLastPlayerActor
		&& behavior == mLastCameraBehavior
		&& behavior != CameraManager::CAMERA_BEHAVIOR_FREE
		&& behavior != CameraManager::CAMERA_BEHAVIOR_FIXED)
	{
		Character* character = App::GetGameContext()->GetCharacterFactory()->GetLocalCharacter();
		if (currentPlayerActor || character != nullptr)
		{
			const Ogre::Vector3 playerPos = (currentPlayerActor)
				? currentPlayerActor->getPosition()
				: character->getPosition();

			prec->setManualCameraSpeed(playerPos - mLastPlayerPosition);
			mLastPlayerPosition = playerPos;
		}
	}
	else
	{
		prec->setManualCameraSpeed(Ogre::Vector3::ZERO);
		mLastPlayerPosition = Ogre::Vector3::ZERO;
	}

	mLastPlayerActor = currentPlayerActor;
	mLastCameraBehavior = behavior;
}


bool SkyXManager::UpdateSkyLight()
{
	Ogre::Vector3 lightDir = -getMainLightDirection();
	const Ogre::Vector3 camPos = App::GetCameraManager()->GetCameraNode()->_getDerivedPosition();
	Ogre::Vector3 sunPos = camPos - lightDir*mSkyX->getMeshManager()->getSkydomeRadius(App::GetCameraManager()->GetCamera());

	// Calculate current color gradients point
	float point = (-lightDir.y + 1.0f) / 2.0f;

    if (App::GetGameContext()->GetTerrain()->getHydraxManager ()) 
    {
        // Every frame, so a colour picked in the 'Water settings' window has to be included
        App::GetGameContext()->GetTerrain()->getHydraxManager ()->GetHydrax ()->setWaterColor (this->GetWaterColor());
    }
		

	this->UpdateSceneLight();
    if (App::GetGameContext()->GetTerrain()->getWater())
    {
        App::GetGameContext()->GetTerrain()->getGfxWater()->WaterSetSunPosition(sunPos*0.1);
    }

	const float nightScale = GetNightScale(point);

	// Water surface (reflection/refraction/sun glint are not lit by the scene): dim it at night
	if (App::GetGameContext()->GetTerrain()->getHydraxManager())
	{
		App::GetGameContext()->GetTerrain()->getHydraxManager()->GetHydrax()->setBrightness(this->GetWaterBrightness());
	}
	Ogre::SceneManager* sm = App::GetGfxScene()->GetSceneManager();

	// Fog of a converted Caelum map: colour follows the sky (underwater view manages the fog by itself)
	if (mFogFollowsSky && !mUwActive)
	{
		// Caelum's fog colour: the sky's horizon colour at the sun's elevation
		Ogre::ColourValue fog_col = GetCaelumFogColour(1.f - point) * mSunLightModel.fog_colour_multiplier * nightScale;
		fog_col.a = 1.f;
		sm->setFog(sm->getFogMode(), fog_col, sm->getFogDensity(), sm->getFogStart(), sm->getFogEnd());
	}

    if (round (mBasicController->getTime ().x) != mLastHour)
    {
        TerrainGeometryManager* gm = App::GetGameContext()->GetTerrain()->getGeometryManager ();
        if (gm)
            gm->updateLightMap ();

        mLastHour = round (mBasicController->getTime ().x);
    }

	return true;
}

Ogre::Vector3 SkyXManager::GetWaterColor()
{
	return mHasWaterColorOverride ? mWaterColorOverride : mWaterGradient.getColor((getMainLightDirection().y + 1.0f) / 2.0f);
}

float SkyXManager::GetWaterBrightness()
{
	const float waterNight = std::min(1.f, std::max(0.06f, 0.15f * App::gfx_sky_night_brightness->getFloat()));
	return 1.f + (waterNight - 1.f) * this->GetDarkness();
}

float SkyXManager::GetDarkness()
{
	return GetNightWeight((getMainLightDirection().y + 1.0f) / 2.0f);
}

float SkyXManager::GetDaylight()
{
	// A low sun shines through more and more air: it fades from 7 degrees above the horizon to 1 degree below, which takes about half an hour
	const float aboveHorizon = Ogre::Math::Clamp((getMainLightDirection().y + 0.02f) / 0.14f, 0.f, 1.f);
	return aboveHorizon * aboveHorizon * (3.f - 2.f * aboveHorizon);
}

float SkyXManager::GetNightWeight(float point)
{
	// Only the night part of the day (point 0.5 = horizon, below = night)
	const float nightWeight = 1.f - std::min(std::max((point - 0.42f) / 0.08f, 0.f), 1.f);
	return nightWeight * nightWeight * (3.f - 2.f * nightWeight); // smoothstep
}

float SkyXManager::GetNightScale(float point) const
{
	return std::max(0.f, 1.f + (App::gfx_sky_night_brightness->getFloat() - 1.f) * GetNightWeight(point));
}

void SkyXManager::UpdateSceneLight()
{
	const Ogre::Vector3 lightDir = -getMainLightDirection();
	const float point = (-lightDir.y + 1.0f) / 2.0f;
	mLight1->getParentSceneNode()->setDirection(lightDir);

	// Lighting model of Caelum: one light value from the sky's brightness at the sun's elevation drives
	// the sun (diffuse, specular) and the ambient light, so lit and unlit sides keep Caelum's balance
	const Ogre::Real skyLight = GetCaelumSkyLight(1.f - point) * GetNightScale(point);
	const SunLightModel& m = mSunLightModel;
	mSkyLightColour = m.diffuse_multiplier * skyLight;

	// Caelum switches its sun off while the light is weaker than the threshold (sum of the light's r, g, b)
	const bool sunOn = m.sun_present && !(m.sun_auto_disable && 3.f * skyLight < m.sun_auto_disable_threshold);

	// Below the horizon the sun lights nothing, only the sky (ambient) remains - otherwise everything facing down
	// (two-sided foliage, overhangs) was lit from under the ground at night.
	const float sunLight = sunOn ? this->GetDaylight() : 0.f;
	Ogre::ColourValue sunColour = mSkyLightColour * sunLight;
	// How bright the light may get, see RoRLib_LightLimit.glsl. Old maps are made for Caelum's sun, which is brighter than 1.
	// Physically based ground isn't, snow and sand would only be white.
	const TerrainPtr& terrain = App::GetGameContext()->GetTerrain();
	TerrainGeometryManager* ground = (terrain != nullptr) ? terrain->getGeometryManager() : nullptr;
	sunColour.a = (ground != nullptr && ground->HasPbrMaterial()) ? 1.f : 1000.f;
	mLight1->setDiffuseColour(sunColour);
	mLight1->setSpecularColour(m.specular_multiplier * (skyLight * sunLight));
	if (m.manage_ambient_light)
	{
		// Caelum: the sun's and the moon's light times their ambient multipliers (also while their lights are off),
		// at least the minimum ambient light. The moon's light is the sky's at the moon's elevation, divided by 2.5.
		Ogre::ColourValue sum = Ogre::ColourValue::Black;
		if (m.sun_present)
		{
			sum += m.ambient_multiplier * skyLight;
		}
		if (m.moon_present)
		{
			const float moonElevation = 0.5f - 0.5f * mBasicController->getMoonDirection().y;
			sum += m.moon_ambient_multiplier * (GetCaelumSkyLight(moonElevation) / 2.5f * GetNightScale(point));
		}
		const Ogre::ColourValue minAmbient = m.minimum_ambient_light * GetNightScale(point);
		const Ogre::ColourValue ambient(
			std::max(sum.r, minAmbient.r),
			std::max(sum.g, minAmbient.g),
			std::max(sum.b, minAmbient.b));
		App::GetGfxScene()->GetSceneManager()->setAmbientLight(ambient);
	}
}

bool SkyXManager::InitLight()
{
	// Water
	mWaterGradient = SkyX::ColorGradient();
	mWaterGradient.addCFrame(SkyX::ColorGradient::ColorFrame(Ogre::Vector3(0.058209,0.535822,0.779105)*0.4, 1));
	mWaterGradient.addCFrame(SkyX::ColorGradient::ColorFrame(Ogre::Vector3(0.058209,0.535822,0.729105)*0.3, 0.8));
	mWaterGradient.addCFrame(SkyX::ColorGradient::ColorFrame(Ogre::Vector3(0.058209,0.535822,0.679105)*0.25, 0.6));
	mWaterGradient.addCFrame(SkyX::ColorGradient::ColorFrame(Ogre::Vector3(0.058209,0.535822,0.679105)*0.2, 0.5));
	mWaterGradient.addCFrame(SkyX::ColorGradient::ColorFrame(Ogre::Vector3(0.058209,0.535822,0.679105)*0.1, 0.45));
	mWaterGradient.addCFrame(SkyX::ColorGradient::ColorFrame(Ogre::Vector3(0.058209,0.535822,0.679105)*0.025, 0));

	// Light (sun): colours and the scene's ambient light are set every frame by UpdateSkyLight()
	mLight1 = App::GetGfxScene()->GetSceneManager()->createLight("Light1");
	mLight1->setType(Ogre::Light::LT_DIRECTIONAL);

        Ogre::SceneNode* mLight1_snode = RoR::App::GetGfxScene()->GetSceneManager()->getRootSceneNode()->createChildSceneNode();
        mLight1_snode->attachObject(mLight1);
        mLight1_snode->setPosition(100,100,100);

	return true;
}

void SkyXManager::SaveMapDefaults()
{
	if (mSkyX == nullptr || mBasicController == nullptr)
		return;

	MapDefaults& d = mMapDefaults;
	d.atmosphere = mSkyX->getAtmosphereManager()->getOptions();
	d.starfield = mSkyX->isStarfieldEnabled();
	d.moonPhase = mBasicController->getMoonPhase();
	d.sunrise = mBasicController->getTime().y;
	d.sunset = mBasicController->getTime().z;

	SkyX::VCloudsManager* vcm = mSkyX->getVCloudsManager();
	d.vclouds = (vcm != nullptr) && vcm->isCreated() && (vcm->getVClouds() != nullptr);
	if (d.vclouds)
	{
		SkyX::VClouds::VClouds* vc = vcm->getVClouds();
		d.vcloudsWeather = vc->getWheater();
		d.vcloudsHeight = vcm->getHeight();
		d.vcloudsWindSpeed = vcm->getWindSpeed();
		d.vcloudsWindDir = vc->getWindDirection();
		d.vcloudsOpacity = vc->getGlobalOpacity();
		d.vcloudsFieldScale = vc->getCloudFieldScale();
		d.vcloudsNoiseScale = vc->getNoiseScale();
		d.vcloudsTint = vcm->getColorTint();
		d.vcloudsLightResponse = vc->getLightResponse();
		d.vcloudsAmbientFactors = vc->getAmbientFactors();
		SkyX::VClouds::LightningManager* lm = vc->getLightningManager();
		d.lightning = lm->isEnabled();
		d.lightningAvgTime = lm->getAverageLightningApparitionTime();
		d.lightningSpeed = lm->getLightningTimeMultiplier();
		d.lightningColor = lm->getLightningColor();
	}
	SkyX::PrecipitationController* prec = mSkyX->getPrecipitationController();
	d.astronomical = mBasicController->isAstronomical();
	d.latitude = mBasicController->getLatitude();
	d.dayOfYear = mBasicController->getDayOfYear();
	d.precipIntensity = prec->getIntensity();
	d.precipTexture = prec->getTextureName();
	d.precipColour = prec->getColour();
	d.precipSpeed = prec->getSpeed();
	d.valid = true;
}

void SkyXManager::CommitFogDefaults()
{
	Ogre::SceneManager* sm = App::GetGfxScene()->GetSceneManager();
	FogDefaults& f = mFogDefaults;
	f.mode = sm->getFogMode();
	f.colour = sm->getFogColour();
	f.density = sm->getFogDensity();
	f.start = sm->getFogStart();
	f.end = sm->getFogEnd();
	f.colour_multiplier = mSunLightModel.fog_colour_multiplier;
	f.follows_sky = mFogFollowsSky;
	f.valid = true;
}

void SkyXManager::ResetToMapDefaults()
{
	if (mFogDefaults.valid)
	{
		const FogDefaults& f = mFogDefaults;
		mSunLightModel.fog_colour_multiplier = f.colour_multiplier;
		mFogFollowsSky = f.follows_sky;
		App::GetGfxScene()->GetSceneManager()->setFog(f.mode, f.colour, f.density, f.start, f.end);
	}

	const MapDefaults& d = mMapDefaults;
	if (!d.valid)
		return;

	mSkyX->getAtmosphereManager()->setOptions(d.atmosphere);
	mSkyX->setStarfieldEnabled(d.starfield);

	SkyX::PrecipitationController* prec = mSkyX->getPrecipitationController();
	prec->setTextureName(d.precipTexture);
	prec->setColour(d.precipColour);
	prec->setSpeed(d.precipSpeed);
	prec->setIntensity(d.precipIntensity);
	mGroundWaterAutomatic = true;
	mGroundWaterStarted = false;
	mBasicController->setLatitude(d.latitude);
	mBasicController->setDayOfYear(d.dayOfYear);
	mBasicController->setAstronomical(d.astronomical);
	mRainParticles->SetEnabled(true);
	mRainParticles->SetSplashesEnabled(true);
	mRainParticles->SetDensity(1.f);
	mSnowflakes->SetEnabled(true);
	mSnowflakes->SetDensity(1.f);
	mSkyX->getPrecipitationController()->setScreenEffectScale(0.5f);
	mBasicController->setMoonPhase(d.moonPhase);
	Ogre::Vector3 t = mBasicController->getTime();
	t.y = d.sunrise;
	t.z = d.sunset;
	mBasicController->setTime(t);

	SkyX::VCloudsManager* vcm = mSkyX->getVCloudsManager();
	if (vcm == nullptr)
		return;

	// Switch the volumetric clouds on/off as the map had them (rebuild also restores altitude and thickness)
	const bool vc_exists = vcm->isCreated() && (vcm->getVClouds() != nullptr);
	if (!d.vclouds)
	{
		if (vc_exists)
			vcm->remove();
		return;
	}
	if (vc_exists && vcm->getHeight() != d.vcloudsHeight)
	{
		vcm->remove();
	}
	if (!(vcm->isCreated() && vcm->getVClouds() != nullptr))
	{
		vcm->setHeight(d.vcloudsHeight);
		vcm->create();
	}

	SkyX::VClouds::VClouds* vc = vcm->getVClouds();
	if (vc == nullptr)
		return;
	vc->setWheater(d.vcloudsWeather.x, d.vcloudsWeather.y, false);
	vcm->setWindSpeed(d.vcloudsWindSpeed);
	vc->setWindDirection(d.vcloudsWindDir);
	vc->setGlobalOpacity(d.vcloudsOpacity);
	vc->setCloudFieldScale(d.vcloudsFieldScale);
	vc->setNoiseScale(d.vcloudsNoiseScale);
	vcm->setColorTint(d.vcloudsTint);
	vc->setLightResponse(d.vcloudsLightResponse);
	vc->setAmbientFactors(d.vcloudsAmbientFactors);

	SkyX::VClouds::LightningManager* lm = vc->getLightningManager();
	lm->setAverageLightningApparitionTime(d.lightningAvgTime);
	lm->setLightningTimeMultiplier(d.lightningSpeed);
	lm->setLightningColor(d.lightningColor);
	lm->setEnabled(d.lightning);
}

float SkyXManager::GetTimeOfDay()
{
	return (mBasicController) ? mBasicController->getTime().x : 0.f;
}

void SkyXManager::SetTimeOfDay(float hour)
{
	if (!mBasicController)
		return;
	hour = std::fmod(hour, 24.f);
	if (hour < 0.f)
		hour += 24.f;
	Ogre::Vector3 t = mBasicController->getTime();
	t.x = hour;
	mBasicController->setTime(t);
}

std::string SkyXManager::GetPrettyTime()
{
	const float hour = this->GetTimeOfDay();
	const int h = static_cast<int>(hour);
	const int m = static_cast<int>((hour - h) * 60.f);
	char buf[20];
	snprintf(buf, sizeof(buf), "%02d:%02d", h, m);
	return buf;
}
