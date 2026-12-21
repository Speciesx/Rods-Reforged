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
/// @brief Placing terrain objects and snapping rail pieces together (terrain editor).

#pragma once

#include "Application.h"
#include "TerrainEditorTool.h"

#include <string>
#include <vector>

namespace RoR {

/// @addtogroup Terrain
/// @{

class TerrainObjectPlacer: public TerrainTool
{
public:
    TerrainObjectPlacer(TerrainEditHistory& history, TerrainBrush& brush): TerrainTool(history, brush) {}

    bool        rails = false;      //!< Rail pieces which snap to open rail ends
    std::string object_name;        //!< ODEF to place, without extension
    float       yaw = 0.f;          //!< Degrees
    std::string rail_name = "rail1t10mstrt";
    int         rail_end = 0;       //!< Which end of the new piece attaches

    void Update(TerrainEditorInput const& input, float dt) override;
    void Deactivate() override { this->DestroyGhost(); }
    bool UsesBrush() const override { return false; }
    void OnWheel(float direction) override
    {
        if (rails) { rail_end += (direction > 0) ? 1 : 2; rail_end %= 3; }
        else { yaw = std::fmod(yaw + (direction > 0 ? 15.f : 345.f), 360.f); }
    }

    void Delete(TerrainEditorObjectID_t id); //!< Undoable

    /// All .odef files available to this terrain, without extension, sorted
    std::vector<std::string> const& GetObjectNames();
    static std::vector<std::string> const& GetRailNames();

private:
    struct PlaceCommand;

    struct Placement
    {
        std::string   odef;
        std::string   instance_name;
        std::string   type;
        std::string   comments;
        Ogre::Vector3 position;
        Ogre::Vector3 rotation;
        float         rendering_distance = 0.f;
        int           tobj_cache_id = -1;
    };

    void Place(Placement const& placement);
    Placement SnapRail(Ogre::Vector3 const& cursor) const;
    void UpdateGhost(Placement const& placement);
    void DestroyGhost();

    std::vector<std::string> m_object_names;
    Ogre::SceneNode*         m_ghost_node = nullptr;
    Ogre::Entity*            m_ghost_entity = nullptr;
    std::string              m_ghost_name;
    int                      m_next_instance = 1;
};

/// @} // addtogroup Terrain

} // namespace RoR
