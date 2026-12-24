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

/// @file
/// @brief What rain and snow do to a vehicle.

#pragma once

#include "ForwardDeclarations.h"

#include <Ogre.h>

#include <vector>

namespace RoR {

/// @addtogroup Physics
/// @{

/// Factors for the friction of the ground, see `Collisions`
struct WeatherGrip
{
    float hard = 1.f;  //!< Tarmac, concrete, metal
    float loose = 1.f; //!< Everything else
};

/// What the wheels throw up, see `GfxActor::UpdateParticles()`
enum class GroundCover
{
    NONE,
    WATER,
    SNOW
};

/// Each vehicle has its own, because there is no weather under a roof - except what the vehicle brings along.
class VehicleWeather
{
public:
    void Update(Actor& actor, float dt); //!< On the main thread, while the physics doesn't run

    WeatherGrip const& GetGrip() const { return m_grip; }
    /// Resistance of the snow in front of a wheel, as a part of the load on it. Only on the terrain itself, roads count as cleared.
    float GetSnowResistance(int wheel) const { return (wheel < static_cast<int>(m_wheel_contacts.size())) ? m_wheel_contacts[wheel].resistance : 0.f; }
    GroundCover GetGroundCover() const { return m_ground_cover; } //!< Below the vehicle
    bool IsUnderRoof() const { return m_is_under_roof; }
    float GetSnow() const { return m_snow; } //!< On the vehicle, 0 - 1. See `SnowCover`

private:
    void UpdateSnow(SkyXManager& sky, float speed, float dt);
    void UpdateGrip(SkyXManager& sky);
    void PressSnow(Actor& actor, SnowTracks& tracks, float snow_height, float dt);

    struct WheelContact
    {
        Ogre::Vector3 position = Ogre::Vector3::ZERO;
        float         age = 1.0e6f;      //!< Seconds
        float         resistance = 0.f;
    };

    std::vector<WheelContact> m_wheel_contacts; //!< The last ones
    WeatherGrip m_grip;
    bool        m_is_driving_affected = false;
    float       m_roof_check_time = 0.f; //!< Until the next one, seconds
    float       m_snow = 0.f;
    GroundCover m_ground_cover = GroundCover::NONE;
    bool        m_is_under_roof = false;
    bool        m_is_started = false;
};

/// @} // addtogroup Physics

} // namespace RoR
