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
/// @brief Finds the edges where paved areas and road pieces go on, and docks them to each other.

#pragma once

#include <OgreVector.h>

#include <vector>

namespace RoR {

/// @addtogroup Terrain
/// @{

/// Open edge of a surface to drive on. Seen from above, the outside is on the right on the way from `start` to `end`
struct SurfaceEdge
{
    Ogre::Vector3 start;
    Ogre::Vector3 end;
};

/// Else `FindSurfaceEdges()` finds none: only pieces which lie flat on the ground go on in others
bool IsFlatPiece(Ogre::Vector3 const& low, Ogre::Vector3 const& high);

/// Only of pieces which lie flat on the ground, others have none. Edges at the height of the surface and those of the
/// slopes which go down from it; not where the mesh goes on, for instance with an embankment
/// @param triangles Three corners each, Y is up, relative to the origin of the object
std::vector<SurfaceEdge> FindSurfaceEdges(std::vector<Ogre::Vector3> const& triangles);

struct SurfaceDock
{
    Ogre::Vector3 position = Ogre::Vector3::ZERO; //!< Of the object
    float         yaw = 0.f;                      //!< Degrees
    float         distance = 0.f;                 //!< From where it would be otherwise
};

struct SurfaceDockQuery
{
    Ogre::Vector3 position = Ogre::Vector3::ZERO; //!< Where the object would be. While placing, the mouse
    float         yaw = 0.f;                      //!< Degrees
    float         max_distance = 0.f;
    float         max_height = 0.f;               //!< Up or down
    bool          is_pointing = false;            //!< An edge beside the mouse counts, too, however far the object reaches
    float         max_turn = 180.f;               //!< Degrees
    int           choice = 0;                     //!< 0 = the edge of the object which needs the smallest turn, 1 = the next one ...
};

/// Puts the object edge to edge with the nearest free edge
/// @param own Of the object, not turned
/// @param others On the terrain, of all objects around
/// @return False if there is none in reach
bool FindSurfaceDock(std::vector<SurfaceEdge> const& own, std::vector<SurfaceEdge> const& others, SurfaceDockQuery const& query, SurfaceDock& dock);

/// @} // addtogroup Terrain

} // namespace RoR
