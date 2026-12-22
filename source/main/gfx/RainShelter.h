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
/// @brief Where rain and snow don't get to: under roofs, bridges and in buildings.

#pragma once

#include "HeightMap.h"

#include <Ogre.h>

namespace RoR {

/// @addtogroup Gfx
/// @{

/// The height map of the surroundings of the camera.
/// Only roads and terrain objects are in it, without foliage. They hardly ever move, so it's only drawn again when the
/// camera has moved on, plus now and then for animated and edited objects - and not at all while nothing uses it.
class RainShelter
{
public:
    explicit RainShelter(Ogre::SceneManager* scene_manager);

    Ogre::TexturePtr const& GetTexture() const { return m_map.GetTexture(); }

    /// For the shaders: centre (X, Z), 1 / size, the height which the map counts from
    Ogre::Vector4 const& GetArea() const { return m_area; }

    void MarkUsed() { m_is_used = true; } //!< To be called whenever something with this texture is drawn

    void Update(float dt, Ogre::Vector3 const& camera_position); //!< Call it before the scene is rendered

private:
    static const int PIXELS = 1024;                 //!< See SHELTER_PIXELS in RoRLib_Water.glsl
    static constexpr float SIZE = 320.f;            //!< Meters
    static constexpr float STEP = 20.f;             //!< Of the centre; whole pixels, so that edges don't crawl
    static constexpr float DEPTH = 500.f;           //!< Meters above and below the camera
    static constexpr float INTERVAL = 2.f;          //!< Seconds

    HeightMap     m_map;
    Ogre::Vector4 m_area = Ogre::Vector4(1.0e6f, 1.0e6f, 1.f / SIZE, 0.f); //!< Far away, until there is a map
    float         m_time = 0.f;                     //!< Since it was drawn
    bool          m_is_used = false;
};

/// @} // addtogroup Gfx

} // namespace RoR
