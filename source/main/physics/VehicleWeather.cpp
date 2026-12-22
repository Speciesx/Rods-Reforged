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
#include "SnowTracks.h"
#include "Terrain.h"

#include <algorithm>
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

    m_ground_cover = GroundCover::NONE;
    if (!m_is_under_roof && sky->GetLyingSnow() > 0.3f)
    {
        m_ground_cover = GroundCover::SNOW;
    }
    else if (!m_is_under_roof && sky->GetGroundWetness() > 0.3f)
    {
        m_ground_cover = GroundCover::WATER;
    }

    this->UpdateSnow(*sky, actor.getSpeed(), dt);
    this->UpdateGrip(*sky);
    if (sky->GetLyingSnow() > 0.05f && !m_is_under_roof)
    {
        this->PressSnow(actor, sky->GetSnowTracks(), sky->GetSnowHeight(), dt);
    }
    else
    {
        m_wheel_contacts.clear();
    }
}

void VehicleWeather::PressSnow(Actor& actor, SnowTracks& tracks, float snow_height, float dt)
{
    const float MAX_GAP = 0.15f; // Seconds. The few nodes of a rolling wheel don't touch the ground all the time
    const float MAX_STEP = 6.f;  // Meters, more is a reset
    const float RESISTANCE_PER_METER = 0.8f; // In 25 cm of snow, a vehicle needs a fifth of its weight to move on
    const float PRESSED_SNOW_HELPS = 0.7f;

    m_wheel_contacts.resize(actor.ar_num_wheels);
    for (int i = 0; i < actor.ar_num_wheels; i++)
    {
        wheel_t const& wheel = actor.ar_wheels[i];
        WheelContact& last = m_wheel_contacts[i];
        last.age += dt;
        const bool has_contact = std::any_of(wheel.wh_nodes, wheel.wh_nodes + wheel.wh_num_nodes,
            [](node_t const* node) { return node->nd_has_ground_contact; });
        if (!has_contact || wheel.wh_axis_node_0 == nullptr || wheel.wh_axis_node_1 == nullptr)
            continue;

        const Ogre::Vector3 axle = wheel.wh_axis_node_1->AbsPosition - wheel.wh_axis_node_0->AbsPosition;
        const Ogre::Vector3 position = (wheel.wh_axis_node_0->AbsPosition + wheel.wh_axis_node_1->AbsPosition) * 0.5f;

        // Pushing the snow down costs energy, in the track of another wheel much less. When it stands, what was before counts.
        Ogre::Vector3 way = (wheel.wh_axis_node_0->Velocity + wheel.wh_axis_node_1->Velocity) * 0.5f;
        way.y = 0.f;
        if (!m_is_driving_affected)
        {
            last.resistance = 0.f;
        }
        else if (way.normalise() > 0.3f)
        {
            const float pressed = tracks.GetPressed(position + way * (0.3f * wheel.wh_radius + 0.15f));
            const float resistance = RESISTANCE_PER_METER * snow_height * (1.f - PRESSED_SNOW_HELPS * pressed);
            last.resistance += (resistance - last.resistance) * std::min(1.f, 8.f * dt);
        }

        const bool is_rolling = last.age < MAX_GAP && last.position.squaredDistance(position) < MAX_STEP * MAX_STEP;
        tracks.Press(is_rolling ? last.position : position, position, axle, std::max(axle.length(), 0.1f), 0.6f * wheel.wh_radius);
        last.position = position;
        last.age = 0.f;
    }

    // Crawler tracks, skids, wrecks
    for (int i = 0; i < actor.ar_num_nodes; i++)
    {
        node_t const& node = actor.ar_nodes[i];
        if (node.nd_has_ground_contact && !node.nd_tyre_node && !node.nd_rim_node)
        {
            tracks.Press(node.AbsPosition, node.AbsPosition, Ogre::Vector3::UNIT_X, 0.3f, 0.3f);
        }
    }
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
    const float SNOW_HARD = 0.55f; // Together about like the ground model 'snow', far from 'ice'
    const float SNOW_LOOSE = 0.8f;

    m_grip = WeatherGrip();
    m_is_driving_affected = false;
    const bool is_multiplayer = App::mp_state->getEnum<MpState>() == MpState::CONNECTED; // Everyone would have another weather
    if (!App::sim_weather_grip->getBool() || is_multiplayer || m_is_under_roof)
        return;

    m_is_driving_affected = true;
    const float wetness = sky.GetGroundWetness();
    const float snow = sky.GetLyingSnow();
    m_grip.hard = Ogre::Math::lerp(Ogre::Math::lerp(1.f, WET_HARD, wetness), SNOW_HARD, snow);
    m_grip.loose = Ogre::Math::lerp(Ogre::Math::lerp(1.f, WET_LOOSE, wetness), SNOW_LOOSE, snow);
}
