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
/// @brief What a vehicle does to soft ground, and the ground to the vehicle.

#pragma once

#include "ForwardDeclarations.h"

#include <Ogre.h>

#include <vector>

namespace RoR {

/// @addtogroup Physics
/// @{

/// Collects what each node presses on the ground while the physics runs, and changes the ground afterwards: wheels roll over
/// it, everything else (body, crawler tracks, wrecks) leaves its shape. See `GroundDeformation` and, for snow, `SnowTracks`.
class VehicleGround
{
public:
    /// On the thread of the physics, for each node on the terrain itself
    /// @param load N, upwards
    void AddContact(NodeNum_t node, float load, Ogre::Vector3 const& velocity);
    void AddPhysicsStep() { m_num_steps++; }

    void Update(Actor& actor, bool is_under_roof); //!< On the main thread, while the physics doesn't run

    /// Of the ground in front of a wheel, as a part of the load on it
    float GetResistance(int wheel) const { return (wheel < static_cast<int>(m_wheels.size())) ? m_wheels[wheel].resistance : 0.f; }

private:
    struct NodeContact
    {
        float impulse = 0.f; //!< Ns
        Ogre::Vector2 slip = Ogre::Vector2::ZERO; //!< J, but for the friction coefficient. With its direction (X, Z)
        float load = 0.f;    //!< Smooth, N. For everything but wheels, which have their own
        float length = 0.f;  //!< Of what lies on the ground next to it, in the direction it moves
    };
    struct Wheel
    {
        Ogre::Vector3 position = Ogre::Vector3::ZERO; //!< At the last contact
        float         age = 1.0e6f;                   //!< Seconds since then
        float         load = 0.f;                     //!< Smooth, N
        float         resistance = 0.f;
    };

    void PressWheels(Actor& actor, Terrain& terrain, float dt);
    void MeasureContacts(Actor& actor, float dt);
    void PressNodes(Actor& actor, Terrain& terrain, float dt);
    void PressBody(Actor& actor, Terrain& terrain, float dt);
    void PressTriangle(Terrain& terrain, Ogre::Vector3 const corners[3], float const heights[3], float speed, bool has_contact, float dt);

    std::vector<NodeContact> m_contacts;     //!< One for each node
    std::vector<Wheel>       m_wheels;
    std::vector<float>       m_node_heights; //!< Above the ground of the map, only valid within `PressBody()`
    int                      m_num_steps = 0;
    bool                     m_is_under_roof = false;
};

/// @} // addtogroup Physics

} // namespace RoR
