/*
    This source file is part of Rigs of Rods
    Copyright 2026 Rigs of Rods contributors

    For more information, see http://www.rigsofrods.org/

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

#pragma once

#include <OgreVector3.h>

#include <string>

namespace RoR {

/// A Hydrax config (.hdx) the player can apply in the 'Water settings' window
struct HydraxPreset
{
    std::string name;     //!< shown in the list
    std::string file;     //!< built-in: resource name; own: file name in HydraxWater::GetPresetDir()
    bool is_builtin = false;
    Ogre::Vector3 water_color = Ogre::Vector3::ZERO; //!< for the color swatch
};

} // namespace RoR
