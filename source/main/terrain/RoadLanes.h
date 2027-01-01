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
/// @brief What is painted on roads with four lanes.

#pragma once

#include "ProceduralManager.h"

#include <array>
#include <vector>

namespace RoR {

/// @addtogroup Terrain
/// @{

/// Roads with four lanes. Two lanes are what the texture of the road shows, everything else is painted on it. Traffic keeps right.
namespace RoadLanes {

static constexpr float WIDTH_OF_TWO = 10.f, WIDTH_OF_FOUR = 18.f; //!< Usual ones, in meters
static constexpr float DOUBLE_LINE_OFFSET = 0.16f, DOUBLE_LINE_WIDTH = 0.14f; //!< In the middle of four lanes
static constexpr float LANE_LINE_WIDTH = 0.16f, LANE_DASH = 3.f, LANE_GAP = 6.f;
static constexpr float CENTER_LINE_PART = 0.028f; //!< Width of the centre line in the texture, part of the road's width
static constexpr float CENTER_LINE_PLACE = -0.007f; //!< Where it's painted there, also a part: from the middle to local +Z

typedef std::vector<Ogre::Vector2> Shape; //!< Convex, seen from above (X and Z)

struct Range { float start, end; }; //!< Meters along the road

/// The strip at each side of the tarmac which has the edge line, meters. With four lanes it's as wide as on a usual road with two
float GetEdgeStrip(ProceduralBlock const& block);
/// Of four lanes: from the centre line to the line between two of them
float GetLaneLine(float width);
/// Between a point with two lanes (0) and one with four (1)
void SetLanes(ProceduralBlock& block, ProceduralPoint const& two, ProceduralPoint const& four, float progress);

/// Where a road ends at a junction
struct JoinedEnd
{
    bool is_joined = false;
    bool is_fork = false;
    bool is_main_wide = false;  //!< The other road has four lanes
    bool is_crossing = false;   //!< One can drive straight on
};

/// @param along Of each block, meters
/// @param road What isn't part of a junction
/// @param openings Where other roads join
/// @param ends At the start and end of `road`
/// @return For each block what is painted on the piece leading to it
std::vector<std::vector<Shape>> ComputeMarkings(std::vector<ProceduralBlock> const& blocks, std::vector<float> const& along,
    Range road, std::vector<Range> const& openings, std::array<JoinedEnd, 2> const& ends);

} // namespace RoadLanes

/// @} // addtogroup Terrain

} // namespace RoR
