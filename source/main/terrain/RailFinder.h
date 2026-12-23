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
/// @brief Finds the ends of rails which are part of a model, for example in a station or engine shed.

#pragma once

#include <OgreVector.h>

#include <vector>

namespace RoR {

/// @addtogroup Terrain
/// @{

struct FoundRailEnd
{
    Ogre::Vector3 position;  //!< Between both rails, on their top
    Ogre::Vector3 direction; //!< Outwards, horizontal
};

/// Looks from each side for two rails at the standard gauge which run straight inwards
/// @param triangles Three corners each, Y is up; the rails run along X or Z
std::vector<FoundRailEnd> FindRailEnds(std::vector<Ogre::Vector3> const& triangles);

/// @} // addtogroup Terrain

} // namespace RoR
