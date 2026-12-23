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
/// @brief Where a road runs across rails: it's level with them and has grooves for the wheels.

#pragma once

#include "ProceduralManager.h"
#include "RailTrack.h"

#include <array>
#include <vector>

namespace RoR {

/// @addtogroup Terrain
/// @{

/// A piece of the gap which a rail and the flanges of the wheels need, seen from above (X, Z)
struct RailGroove
{
    /// 0 -> 1 and 2 -> 3 run along the rail
    std::array<Ogre::Vector2, 4> corners;
};

/// Derived from the road and the rails whenever the road is built, never stored: without the rails it's a normal road again.
struct LevelCrossing
{
    struct Sign
    {
        Ogre::Vector3 position;
        Ogre::Vector3 direction; //!< In which those drive who should see it, horizontal
    };

    float start = 0.f;        //!< Meters along the road; like the rails from here
    float end = 0.f;          //!< ... to here
    float ramp_start = 0.f;   //!< Here the road leaves its own height; may be before its first point
    float ramp_end = 0.f;     //!< Here it's back
    float height = 0.f;       //!< Top of the rails at `center`
    Ogre::Vector2 center = Ogre::Vector2::ZERO; //!< X, Z
    Ogre::Vector2 slope = Ogre::Vector2::ZERO;  //!< Of the rails: height per meter along X and Z
    float start_offset = 0.f; //!< From the road's own height
    float end_offset = 0.f;
    std::vector<RailGroove> grooves;
    std::vector<Sign>       signs;

    float GetHeight(Ogre::Vector2 const& place) const { return height + slope.dotProduct(place - center); }
    bool Contains(float along) const { return along > start && along < end; }
};

namespace LevelCrossings {

struct Range { float start, end; };

/// @param road Automatic types must be resolved
/// @param fixed Parts of the road which must keep their height (junctions)
/// @return Sorted along the road. None where the angle is too narrow, there is no room or the rails run well above or below
std::vector<LevelCrossing> Find(std::vector<ProceduralBlock> const& road, std::vector<RailTrack> const& tracks, std::vector<Range> const& fixed);

/// Where the shape of the road changes and it needs blocks
std::vector<float> GetCuts(std::vector<LevelCrossing> const& crossings);
/// Brings the road to the height of the rails
void Apply(std::vector<LevelCrossing> const& crossings, std::vector<ProceduralBlock>& road);

/// Different if the mesh of the road must be built again
void Describe(std::vector<LevelCrossing> const& crossings, std::vector<float>& description);

} // namespace LevelCrossings

/// @} // addtogroup Terrain

} // namespace RoR
