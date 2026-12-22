/*
    This source file is part of Rigs of Rods

    For more information, see http://www.rigsofrods.org/

    Rigs of Rods is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License version 3, as
    published by the Free Software Foundation.

    Rigs of Rods is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with Rigs of Rods. If not, see <http://www.gnu.org/licenses/>.
*/

#include "VehicleWeather.h"

#include "Actor.h"
#include "Application.h"
#include "Collisions.h"
#include "GameContext.h"
#include "SkyXManager.h"
#include "Terrain.h"

#include <limits>

using namespace RoR;

void VehicleWeather::Update(Actor& actor, float dt)
{
    const float ROOF_CHECK_INTERVAL = 0.25f; // Seconds

    TerrainPtr const& terrain = App::GetGameContext()->GetTerrain();
    SkyXManager* sky = (terrain != nullptr) ? terrain->getSkyXManager() : nullptr;
    if (sky == nullptr)
        return;

    m_roof_check_time -= dt;
    if (m_roof_check_time <= 0.f)
    {
        m_roof_check_time = ROOF_CHECK_INTERVAL;
        const Ogre::Vector3 centre = actor.ar_bounding_box.getCenter();
        const float highest_surface = terrain->GetCollisions()->getSurfaceHeightBelow(centre.x, centre.z, std::numeric_limits<float>::max());
        m_is_under_roof = highest_surface > actor.ar_bounding_box.getMaximum().y + 0.3f;
    }

    this->UpdateSnow(*sky, actor.getSpeed(), dt);
    this->UpdateGrip(*sky);
}

void VehicleWeather::UpdateSnow(SkyXManager& sky, float speed, float dt)
{
    const float SECONDS_TO_SNOW_IN = 180.f; // In heavy snowfall, like the ground
    const float SECONDS_TO_THAW = 60.f;     // In heavy rain
    const float SECONDS_TO_BLOW_OFF = 30.f;
    const float BLOW_OFF_SPEED = 8.f;       // Meters per second

    if (!m_is_started || !sky.IsGroundWaterAutomatic()) // The slider shows its effect at once
    {
        m_is_started = true;
        m_snow = m_is_under_roof ? 0.f : sky.GetLyingSnow();
        return;
    }
    if (!m_is_under_roof)
    {
        m_snow += dt * (sky.GetSnowfall() / SECONDS_TO_SNOW_IN - sky.GetRainfall() / SECONDS_TO_THAW);
    }
    if (speed > BLOW_OFF_SPEED)
    {
        m_snow -= dt / SECONDS_TO_BLOW_OFF;
    }
    m_snow = Ogre::Math::Clamp(m_snow, 0.f, 1.f);
}

void VehicleWeather::UpdateGrip(SkyXManager& sky)
{
    const float WET_HARD = 0.7f;
    const float WET_LOOSE = 0.85f;
    const float SNOW = 0.4f;

    m_grip = WeatherGrip();
    const bool is_multiplayer = App::mp_state->getEnum<MpState>() == MpState::CONNECTED; // Everyone would have another weather
    if (!App::sim_weather_grip->getBool() || is_multiplayer || m_is_under_roof)
        return;

    const float wetness = sky.GetGroundWetness();
    const float snow = Ogre::Math::Clamp(sky.GetLyingSnow() * 1.5f, 0.f, 1.f); // Patches are enough to slip
    m_grip.hard = Ogre::Math::lerp(Ogre::Math::lerp(1.f, WET_HARD, wetness), SNOW, snow);
    m_grip.loose = Ogre::Math::lerp(Ogre::Math::lerp(1.f, WET_LOOSE, wetness), SNOW, snow);
}
