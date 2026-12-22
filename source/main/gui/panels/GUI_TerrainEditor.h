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
/// @brief Windows of the terrain editor: toolbar, tool settings, map box, save dialog and key hints.

#pragma once

#include "Application.h"
#include "CacheSystem.h"
#include "GUI_TerrainEditorThumbnails.h"

#include <string>
#include <vector>

namespace RoR {
namespace GUI {

class TerrainEditorPanel
{
public:
    bool IsHovered() const { return m_is_hovered; }
    bool IsSavePromptOpen() const { return m_save_prompt; } //!< The tools rest meanwhile
    void Draw();
    /// Forgets the hover state when the windows aren't drawn
    void Hide() { m_is_hovered = false; m_save_prompt = false; }

private:
    void DrawToolbar();
    void DrawShapeWindow();
    void DrawPaintWindow();
    void DrawObjectBrowser();
    void DrawPlacementWindow();
    void DrawVehicleBrowser();
    void DrawVehicleWindow();
    void DrawRoadWindow();
    void DrawRailWindow();
    void DrawTreeWindow();
    void DrawSelectWindow();
    void DrawMapWindow();
    void DrawSaveDialog();
    void DrawHintBar();
    void DrawCursorOutline();
    void DrawVehicleOutline();   //!< Where the next vehicle will stand, and which way it will face
    void DrawSelectionBox();     //!< Around the selected object or vehicle
    void DrawRotationGizmo(); //!< Three rings around the selected object: drag one to turn the object about that axis

    bool BeginToolWindow(const char* title, float x_em, float width_em, bool from_right);
    void EndWindow();
    void DrawBrushSettings(const char* strength_label);
    bool Card(std::string const& id, std::string const& label, Ogre::TexturePtr const& preview, bool selected, float width, float height);

    TerrainEditorThumbnails m_thumbnails;
    std::string             m_thumbnails_terrain; //!< Resource group the previews were made from
    char                    m_search[100] = {};
    struct Vehicle
    {
        CacheEntryPtr entry;
        std::string   search_text; //!< Lowercase
    };
    void UpdateVehicleList();
    std::vector<Vehicle>    m_vehicles;                 //!< Sorted by name
    size_t                  m_vehicles_cache_size = 0;  //!< Of the mod cache the list was made from
    CacheEntryPtr           m_vehicle;                  //!< To be placed
    int                     m_vehicle_category = 0;
    char                    m_vehicle_search[100] = {};
    char                    m_project_name[100] = {};
    int                     m_category = 0;
    bool                    m_flatten_under_road = true;
    float                   m_stroke_start_height = 0.f;
    int                     m_gizmo_axis = -1;          //!< Ring being dragged: 0=X, 1=Y, 2=Z
    float                   m_gizmo_angle = 0.f;        //!< Mouse angle on the ring plane in the last frame
    float                   m_gizmo_total = 0.f;        //!< Turned since the drag began, radians
    Ogre::Vector3           m_gizmo_start_rotation = Ogre::Vector3::ZERO;
    Ogre::Vector3           m_gizmo_offset = Ogre::Vector3::ZERO;
    int                     m_gizmo_move = 0;           //!< 0 = rotating, 1 = moving along an axis, 2 = moving on the ground
    Ogre::Vector3           m_gizmo_start_position = Ogre::Vector3::ZERO;
    float                   m_gizmo_start_param = 0.f;  //!< Position along the axis where the drag took hold
    bool                    m_is_hovered = false;
    bool                    m_save_prompt = false;
};

} // namespace GUI
} // namespace RoR
