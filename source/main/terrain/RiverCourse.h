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
/// @brief The water of rivers and lakes, as it's saved with a map (.rivers file).

#pragma once

#include "ShoreLine.h"

#include <OgreVector.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace RoR {

/// @addtogroup Terrain
/// @{

/// Of a river or lake, as it's seen by day where the bed can't be seen. By night it's darker
struct WaterColour
{
    bool  is_own = false; //!< Else the same as that of the sea, which depends on the sky
    float red = 0.1f, green = 0.3f, blue = 0.32f;

    bool operator==(WaterColour const& other) const
    {
        return is_own == other.is_own && (!is_own || (red == other.red && green == other.green && blue == other.blue));
    }
};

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
    WaterColour colour;
    std::vector<Section> sections;

    static constexpr float NO_WATER = -1.0e6f;
};

struct LakeWater
{
    float height = 0.f;
    float clarity = 1.f; //!< See `RiverWaterSettings`
    float waves = 0.f;   //!< 0 - 1
    std::vector<Ogre::Vector2> shore; //!< X, Z. The last one is connected with the first one
    WaterColour colour;
};

/// Text file, listed in the .terrn2 file as `RiversFile`. A river begins with the line `river <speed> <clarity> <foam>`,
/// see `RiverWaterSettings`. Each line after it is a cross-section, downstream: `<x> <height of the water> <z> <left> <right>`,
/// the last two are how far the water may reach to both sides, in meters.
/// A lake begins with `lake <height of the water> <clarity> <waves>`. Each line after it is a point of its shore: `<x> <z>`.
/// Both of these first lines may end with three more numbers from 0 to 1: the water has its own colour, `<red> <green> <blue>`.
/// Lines with a semicolon are comments.
struct InlandWater
{
    std::vector<RiverCourse> rivers; //!< Those which flow into another one come after it
    std::vector<LakeWater>   lakes;

    bool IsEmpty() const { return rivers.empty() && lakes.empty(); }
    std::string Write() const;
    bool Read(std::string const& text); //!< False if there is something else in it
};

/// The water of all rivers and lakes at a place. Vegetation asks for each blade of grass, so only what is near is looked at,
/// no matter how many rivers there are.
class RiverHeights
{
public:
    RiverHeights() = default;
    explicit RiverHeights(InlandWater const& water);

    float GetHeight(float x, float z) const; //!< The highest one, or `RiverCourse::NO_WATER`. It can be below the ground.

private:
    struct Piece
    {
        size_t               river;
        RiverCourse::Section from, to;
    };

    struct Lake
    {
        ShoreLine shore;
        float     height;
    };

    std::unordered_map<uint64_t, std::vector<Piece>> m_cells; //!< Squares, with all pieces which reach into them
    std::vector<Lake>                                m_lakes;
};

/// @} // addtogroup Terrain

} // namespace RoR
