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

namespace RoR {

/// @addtogroup Physics
/// @{

/// Factors for the friction of the ground, see `Collisions`
struct WeatherGrip
{
    float hard = 1.f;  //!< Tarmac, concrete, metal
    float loose = 1.f; //!< Everything else
};

/// Each vehicle has its own, because under a roof the ground is dry.
class VehicleWeather
{
public:
    void Update(Actor& actor, float dt); //!< On the main thread, while the physics doesn't run

    WeatherGrip const& GetGrip() const { return m_grip; }

private:
    void UpdateGrip(SkyXManager& sky);

    WeatherGrip m_grip;
    float       m_roof_check_time = 0.f; //!< Until the next one, seconds
    bool        m_is_under_roof = false;
};

/// @} // addtogroup Physics

} // namespace RoR
