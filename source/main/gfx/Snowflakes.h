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
/// @brief Falling snow around the camera.

#pragma once

#include "SnowCover.h"

#include <Ogre.h>

#include <memory>

namespace RoR {

class RainShelter;

/// @addtogroup Gfx
/// @{

/// Flakes in the space around the camera, which drift with the wind and get longer with the speed of the camera.
/// The graphics card moves them, see RoRSnowflakes_vp.glsl: there can be tens of thousands. Lamps light them up, and they
/// stay out of buildings (`RainShelter`) and of the vehicle with the camera inside (`SnowCover`).
class Snowflakes
{
public:
    /// How a kind of snow looks and falls
    struct Kind
    {
        float size = 1.f;
        float fall_speed = 1.3f; //!< m/s
    };

    explicit Snowflakes(Ogre::SceneManager* scene_manager);
    ~Snowflakes();

    static bool IsSupported();

    void SetEnabled(bool enabled) { m_enabled = enabled; }
    bool IsEnabled() const { return m_enabled; }
    void SetDensity(float density) { m_density = density; } //!< 1 = default
    float GetDensity() const { return m_density; }
    static constexpr float MAX_DENSITY = 3.f;

    bool IsVisible() const;

    /// @param dt 0 while the simulation is paused
    /// @param snowfall 0 - 1
    /// @param wind m/s
    /// @param light Of the sky
    /// @param sea_height Meters
    /// @param shelter nullptr = no snow
    void Update(float dt, Ogre::Vector3 const& camera_position, float snowfall, Kind const& kind, Ogre::Vector3 const& wind,
        Ogre::ColourValue const& light, float sea_height, RainShelter* shelter);

    /// Call it each frame when the vehicle has its shape. nullptr = the camera is outside
    void SetVehicle(SnowCover::State const* vehicle);

private:
    class Renderable;

    static const int FLAKES = 60000;                       //!< In heavy snowfall, at default density
    static constexpr float SMALL_BOX = 5.f;                //!< Meters, half size
    static constexpr float MIDDLE_BOX = 15.f;
    static constexpr float LARGE_BOX = 45.f;
    static constexpr float SHUTTER = 0.004f;               //!< Seconds

    void Create();

    Ogre::SceneManager*         m_scene_manager;
    Ogre::SceneNode*            m_node = nullptr;
    std::unique_ptr<Renderable> m_renderable;
    Ogre::MaterialPtr           m_material;
    bool                        m_enabled = true;
    float                       m_density = 1.f;
    Ogre::Vector3               m_drift = Ogre::Vector3::ZERO;
    float                       m_time = 0.f;
    Ogre::Vector3               m_last_camera_position = Ogre::Vector3::ZERO;
    Ogre::Vector3               m_camera_velocity = Ogre::Vector3::ZERO;
};

/// @} // addtogroup Gfx

} // namespace RoR
