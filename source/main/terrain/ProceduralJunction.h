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
/// @brief The shape of T-junctions: where the end of a procedural road meets the side of another one.

#pragma once

#include "ProceduralManager.h"

#include <array>
#include <vector>

namespace RoR {

/// @addtogroup Terrain
/// @{

/// Where a side road opens into the main road. The main road runs through; its border, edge line and a strip of tarmac are left out here,
/// the side road ends a bit before. The surface between has an edge line and a border on both sides.
struct ProceduralMouth
{
    /// Beside the surface, from the side road to the main road. Index 0 is the one nearer to the start of the main road.
    struct Edge
    {
        std::vector<Ogre::Vector3> points;  //!< Where the tarmac ends
        std::vector<Ogre::Vector3> inner;   //!< Where the edge line begins
        std::vector<Ogre::Vector3> outward; //!< Away from the tarmac, horizontal
    };

    struct Marking
    {
        std::vector<Ogre::Vector2> shape; //!< Convex, seen from above (X and Z)
        unsigned int               parts; //!< Needs one of these, see `ForkMarking`
    };

    int                  main_side = 1;     //!< Of the main road: 1 = local +Z, -1 = local -Z
    float                main_start = 0.f;  //!< Meters along the main road
    float                main_end = 0.f;    //!< Less than `main_start` if the first point of a ring is in between
    float                road_cut = 0.f;    //!< Meters from the end of the side road: here its own mesh begins
    std::array<Edge, 2>  edges;
    std::vector<Ogre::Vector3> outline;           //!< Of the surface between the edge lines
    std::vector<std::array<int, 3>> triangles;    //!< Its indices
    std::array<Ogre::Vector3, 2> main_line;       //!< Where edge lines and main road meet, from edge 0 to 1
    bool                 is_fork = false;         //!< The side road joins at a narrow angle
    std::vector<Marking> markings;                //!< Of a fork or with four lanes, painted on the surface
    float                main_lane_blend = 0.f;   //!< See `ProceduralBlock::lane_blend`
    float                road_lane_blend = 0.f;

    bool Contains(float along) const; //!< Meters along the main road
    bool Overlaps(ProceduralMouth const& other) const; //!< Of the same main road
};

namespace ProceduralJunction {

/// Part of the tarmac which has the edge line painted on, each side. Of a road with two lanes, see `RoadLanes::GetEdgeStrip()`
static const float EDGE_LINE_PART = 0.044f;

float GetLength(std::vector<ProceduralBlock> const& blocks); //!< Horizontally
ProceduralBlock GetBlockAt(std::vector<ProceduralBlock> const& blocks, float distance); //!< Interpolated
/// Adds blocks at the given distances (horizontal meters from the first one). Returns the index of each.
std::vector<int> InsertBlocks(std::vector<ProceduralBlock>& blocks, std::vector<float> const& distances);
/// Horizontal distance to the centre line, and where that is
struct Nearest
{
    float distance = 1e6f;
    float along = 0.f; //!< Meters from the first block
    int   block = 0;   //!< The one after it
    Ogre::Vector3 position = Ogre::Vector3::ZERO;
};
Nearest FindNearest(std::vector<ProceduralBlock> const& blocks, Ogre::Vector3 const& position);

/// A ring only has a first and last block because the list needs them: nothing ends there
bool IsRing(std::vector<ProceduralBlock> const& blocks);
/// Where another road can join; not at the ends, those would rather be connected
bool IsBetweenEnds(std::vector<ProceduralBlock> const& blocks, float along);

/// A road may join itself further back: all of it but the piece at that end.
struct OtherPieces
{
    OtherPieces(std::vector<ProceduralBlock> const& road, bool is_start);

    std::vector<ProceduralBlock> blocks; //!< Empty if the road has only one piece
    float start = 0.f;                   //!< Meters from the start of the road to the first one
};

/// @param main Automatic types must be resolved, here and in `road`
/// @param road May be the same. Its first or last block is on the centre line of `main`
/// Below 45 degrees it's a fork: the narrow corner is cut short, the other one is a wide curve.
/// @return False if there is no room: too narrow an angle, too close to the end of a road or in too tight a bend
bool ComputeMouth(std::vector<ProceduralBlock> const& main, std::vector<ProceduralBlock> const& road, bool is_road_start, ProceduralMouth& mouth);
bool ComputeMouthWithItself(std::vector<ProceduralBlock> const& road, bool is_road_start, ProceduralMouth& mouth);
/// The part of a convex shape which is above a triangle, lifted or lowered to it. Empty if there's none
std::vector<Ogre::Vector3> LayOnTriangle(std::vector<Ogre::Vector2> const& shape, std::array<Ogre::Vector3, 3> const& triangle);
/// The markings as triangles which lie on the surface. `parts`: which of `ForkMarking`
std::vector<std::array<Ogre::Vector3, 3>> GetMarkingTriangles(ProceduralMouth const& mouth, unsigned int parts);

} // namespace ProceduralJunction

/// @} // addtogroup Terrain

} // namespace RoR
