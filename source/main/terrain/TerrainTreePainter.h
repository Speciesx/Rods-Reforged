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
/// @brief Planting and removing single trees with a brush (terrain editor).

#pragma once

#include "ForestPattern.h"
#include "RoadFootprint.h"
#include "TerrainEditorTool.h"
#include "TerrainRoadBuilder.h"
#include "TObjFileFormat.h"

#include <string>
#include <utility>
#include <functional>
#include <vector>

namespace RoR {

/// @addtogroup Terrain
/// @{

class TerrainTreePainter: public TerrainTool
{
public:
    struct TreeType
    {
        std::string name;
        std::string mesh;
        std::string collision_mesh; //!< Empty: the trees have no collision
        float       scale = 1.f;    //!< Natural size, from the .odef; the random scale comes on top
        bool        is_bush = false;
        bool        selected = false;
    };

    using TerrainTool::TerrainTool;

    float density = 1.f;    //!< Trees per 100 m2
    float scale_min = 0.6f;
    float scale_max = 1.1f;
    float max_slope = 35.f; //!< Degrees
    bool  erase = false;    //!< Also Shift
    bool  random_yaw = true;
    bool  avoid_roads = true;
    bool  allow_in_water = false; //!< In the sea and in rivers
    bool  is_natural = false; //!< With clearings, groups of species and smaller trees at the edge, else evenly
    ForestPattern pattern;    //!< For that
    bool  trunk_collision = true; //!< Only for tree types with a collision mesh

    void Update(TerrainEditorInput const& input, float dt) override;
    void EndStroke() override;

    /// @name Single trees, by the ID from `TerrainObjectManager::GetPaintedTrees()`
    /// @{
    void MoveTree(int id, float x, float z, float yaw); //!< While dragging: without collision and undo step
    void FinishMove(int id, TObjTreeInstance const& before); //!< Brings the collision back; makes an undo step if the tree was moved
    void DeleteTrees(std::vector<int> const& ids); //!< Undoable
    void DeleteTreesOnRoad(std::vector<TerrainRoadBuilder::Segment> const& road); //!< Undoable
    void DeleteTreesWhere(std::function<bool(float x, float z)> const& is_wanted); //!< Undoable
    std::string GetTreeName(std::string const& mesh); //!< As in the species list
    /// @}

    /// Houses and other objects near a place, where no plants belong. Without models of whole towns or landscapes
    static RoadFootprint GetObjectFootprint(Ogre::Vector3 const& center, float radius);

    /// Tree meshes used by the terrain, those in 'editor_content' (folders 'Trees' and 'Bushes') and those shipped with the game; trees first, sorted by name
    std::vector<TreeType>& GetTreeTypes();
    void RefreshTreeTypes(); //!< Lists them again when needed, after content was added

private:
    typedef std::vector<std::pair<int, TObjTreeInstance>> TreeList; //!< (ID, tree)
    struct TreeCommand;
    struct MoveCommand;

    void Plant(Ogre::Vector3 const& center);
    void Remove(Ogre::Vector3 const& center);
    /// With the pattern: which one grows here. Also decides how close to the others
    TreeType const& PickType(std::vector<TreeType const*> const& selected, float x, float z, float cover) const;
    bool CanGrowAt(float x, float z, std::vector<TerrainRoadBuilder::Segment> const& roads) const;
    void AddTreeType(std::string const& name, std::string const& mesh, std::string const& collision_mesh, float scale, bool is_bush);
    void AddOwnTreeTypes(std::string const& folder, bool is_bush);

    std::vector<TreeType> m_types;
    std::vector<TreeType> m_old_types;     //!< Until they're listed again, for the selection
    TreeList              m_stroke_trees;
    bool                  m_stroke_removes = false;
    bool                  m_stroke_active = false;
};

/// @} // addtogroup Terrain

} // namespace RoR
