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
/// @brief The water of a river, as it's saved with a map (.rivers file).

#pragma once

#include <OgreVector.h>

#include <array>
#include <string>
#include <vector>

namespace RoR {

/// @addtogroup Terrain
/// @{

/// Text file, listed in the .terrn2 file as `RiversFile`. A river begins with the line `river <speed> <clarity> <foam>`,
/// see `RiverWaterSettings`. Each line after it is a cross-section, downstream: `<x> <height of the water> <z> <left> <right>`,
/// the last two are how far the water may reach to both sides, in meters. Lines with a semicolon are comments.
struct RiverCourse
{
    struct Section
    {
        Ogre::Vector3        surface = Ogre::Vector3::ZERO; //!< In the middle of the river
        std::array<float, 2> reach = {};                    //!< Left, right, looking downstream
    };

    float speed = 1.f;
    float clarity = 1.f;
    float foam = 0.f;
    std::vector<Section> sections;

    float GetHeight(float x, float z) const; //!< Of the water, or `NO_WATER`. It can be below the ground.
    static constexpr float NO_WATER = -1.0e6f;

    static std::string Write(std::vector<RiverCourse> const& courses);
    static bool Read(std::string const& text, std::vector<RiverCourse>& courses); //!< False if there is something else in it
};

/// @} // addtogroup Terrain

} // namespace RoR
