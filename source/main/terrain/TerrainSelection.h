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
/// @brief What the terrain editor has selected, if it's more than a single object or tree.

#pragma once

#include "TerrainEditor.h"
#include "TerrainObjectManager.h"
#include "TerrainRiverBuilder.h"
#include "TerrainRoadBuilder.h"

#include <Ogre.h>

#include <vector>

namespace RoR {

/// @addtogroup Terrain
/// @{

/// Objects, vehicles and painted trees are moved, turned and deleted together. Roads, railways and water can only be deleted this way.
struct TerrainSelection
{
    struct Object
    {
        TerrainEditorObjectPtr object;
        Ogre::Vector3          tracked_position = Ogre::Vector3::ZERO; //!< As the undo history knows it
        Ogre::Vector3          tracked_rotation = Ogre::Vector3::ZERO;
    };
    struct Tree
    {
        int              id = -1;  //!< See `TerrainObjectManager::GetPaintedTrees()`
        TObjTreeInstance tracked;  //!< As the undo history knows it
        TObjTreeInstance placed;   //!< Where it's going to be; many trees only get there at the end
    };
    struct RoadPiece
    {
        TerrainRoadBuilder::Handle                handle; //!< `point`: the one it leads to
        std::vector<TerrainRoadBuilder::Segment>  segments;
    };

    std::vector<Object>                        objects;
    std::vector<Tree>                          trees;
    std::vector<RoadPiece>                     road_pieces; //!< Also of railways
    std::vector<TerrainRiverBuilder::RiverPtr> waters;      //!< Rivers and lakes

    size_t GetCount() const { return objects.size() + trees.size() + road_pieces.size() + waters.size(); }
    bool   CanMove() const { return !objects.empty() || !trees.empty(); }

    /// Without what is there already
    void Add(TerrainSelection const& other);
    /// What is there already is taken away, the rest is added
    void Toggle(TerrainSelection const& other);
};

/// @} // addtogroup Terrain

} // namespace RoR
