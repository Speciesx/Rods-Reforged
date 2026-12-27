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
/// @brief For cameras which look from far away, but must not get the simpler shapes made for the distance.

#pragma once

#include <OgreCamera.h>

namespace RoR {

/// @addtogroup Gfx
/// @{

/// Everything is shown with its highest level of detail, whatever the distance. Also what is hidden from the player at this distance
inline void ShowExactShapes(Ogre::Camera* camera)
{
    camera->setLodBias(1.0e9f); // OGRE compares squared distances: this is enough for over 30,000 times as far
    camera->setUseRenderingDistance(false);
}

/// @} // addtogroup Gfx

} // namespace RoR
