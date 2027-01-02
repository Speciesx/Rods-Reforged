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
#include "GUI_TerrainEditorMapSelector.h"
#include "GUI_TerrainEditorThumbnails.h"
#include "RiverCourse.h"
#include "TerrainExporter.h"

#include <array>
#include <string>
#include <vector>

namespace RoR {
namespace GUI {

class TerrainEditorPanel
{
public:
    bool IsHovered() const { return m_is_hovered; }
    bool IsDialogOpen() const { return m_dialog != Dialog::NONE || m_map_selector.IsOpen(); } //!< The tools rest meanwhile
    void Draw();
    /// Forgets the hover state when the windows aren't drawn
    void Hide() { m_is_hovered = false; m_dialog = Dialog::NONE; m_map_selector.Close(); }

    /// @name The 'Map' menu and its shortcuts
    /// @{
    bool DrawMapMenu(); //!< Contents for the top menubar; true if something was clicked
    void OpenSaveDialog(bool save_as);
    void OpenExportDialog();
    void Save(); //!< At once, or with the dialog if the map needs a name
    /// @}

private:
    void DrawToolbar();
    void DrawShapeWindow();
    void DrawGroundConverter();
    void DrawGroundWarnings();   //!< Questions of `DrawGroundConverter()`
    void DrawGroundLine();       //!< Before and after
    void DrawLandscapeWindow();
    void DrawLandscapeArea();    //!< On the ground
    void DrawRiverWindow();
    void DrawRiverSettings();
    bool DrawWaterLook(WaterColour& colour, float& clarity); //!< True if it was changed
    bool DrawLayerCombo(const char* label, int& layer); //!< Returns true if changed
    void DrawRiverSection();     //!< Cut through the river at the selected point
    void DrawLakeWindow();
    void DrawLakeSettings();
    void DrawLakeCut();          //!< Through the current lake, where it's longest
    void DrawRiverHandles();     //!< And those of lakes
    void DrawPaintWindow();
    void UpdateObjectList();
    void DrawObjectBrowser();
    void DrawPlacementWindow();
    void DrawVehicleBrowser();
    void DrawVehicleWindow();
    void DrawRailwayWindow();
    void DrawRailwayHandles();
    bool DrawRailTabs(bool is_railway);
    void DrawRoadProfile();
    bool DrawJunctionSettings();
    void DrawRoadWindow();
    void DrawRailWindow();
    void DrawTreeWindow();
    void DrawGrassWindow();
    void DrawSelectWindow();
    void DrawSelectionSettings();
    void UpdateSelecting();      //!< Clicks, and the rectangle to select several objects
    void DrawMapWindow();
    bool BeginDialog(const char* title, float width_em); //!< False if closed
    void DrawSaveDialog();
    void DrawWaterDialog();
    void DrawExportDialog();
    void DrawHintBar();
    void DrawCursorOutline();
    void DrawVehicleOutline();   //!< Where the next vehicle will stand, and which way it will face
    void DrawRoadHandles();      //!< Circles to pick, the selected piece and the next one
    void DrawSelectionBoxes();   //!< Around the selected objects or vehicles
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
    struct Object
    {
        std::string    name;
        std::string    search_text; //!< Lowercase
        unsigned       categories;  //!< Bits
    };
    std::vector<Object>     m_objects;                  //!< Sorted by name, regardless of the case
    std::array<int, 16>     m_objects_in_category = {};
    int                     m_object_list_id = 0;       //!< Of the placer's list it was made from
    std::vector<Vehicle>    m_vehicles;                 //!< Sorted by name
    size_t                  m_vehicles_cache_size = 0;  //!< Of the mod cache the list was made from
    CacheEntryPtr           m_vehicle;                  //!< To be placed
    int                     m_vehicle_category = 0;
    char                    m_vehicle_search[100] = {};
    char                    m_project_name[100] = {};
    int                     m_category = 0;
    float                   m_stroke_start_height = 0.f;
    bool                    m_prefers_railway = true;   //!< Which of both tools for rails was used last
    bool                    m_is_turnout_reversed = false;
    bool                    m_has_turnout_failed = false;
    float                   m_view_distance = 1.f;      //!< On the slider, see `sim_editor_view_distance`
    bool                    m_is_view_distance_dragged = false;
    float                   m_grass_height = 1.f;       //!< On the slider, for the selected kinds of grass
    float                   m_grass_wind = 1.f;
    bool                    m_is_grass_look_dragged = false;
    int                     m_gizmo_axis = -1;          //!< Ring being dragged: 0=X, 1=Y, 2=Z
    float                   m_gizmo_angle = 0.f;        //!< Mouse angle on the ring plane in the last frame
    float                   m_gizmo_total = 0.f;        //!< Turned since the drag began, radians
    Ogre::Vector3           m_gizmo_start_rotation = Ogre::Vector3::ZERO;
    Ogre::Vector3           m_gizmo_offset = Ogre::Vector3::ZERO;
    int                     m_gizmo_move = 0;           //!< 0 = rotating, 1 = moving along an axis, 2 = moving on the ground
    Ogre::Vector3           m_gizmo_start_position = Ogre::Vector3::ZERO;
    bool                    m_is_water_colour_changed = false; //!< Applied when the mouse button is released
    bool                    m_is_dock_wanted = true;    //!< Moved paved areas and road pieces, to each other
    float                   m_gizmo_start_param = 0.f;  //!< Position along the axis where the drag took hold
    bool                    m_is_rectangle_begun = false; //!< A click until the mouse moves
    Ogre::Vector2           m_rectangle_start = Ogre::Vector2::ZERO;
    Ogre::Vector3           m_forest_center = Ogre::Vector3::ZERO; //!< Of the picture of the pattern; the last place of the mouse
    char                    m_tree_search[100] = {};
    bool                    m_is_hovered = false;

    enum class Dialog { NONE, SAVE, SAVE_AS, WATER, EXPORT, GROUND_PICTURE, GROUND_APPLY };
    Dialog                   m_dialog = Dialog::NONE;
    TerrainEditorMapSelector m_map_selector;
    TerrainPackage           m_package;
    TerrainExportRequest     m_export;
    char                     m_zip_name[100] = {};
    int                      m_picture_row = -1;      //!< Of `TerrainGroundConverter`, for the question about it
    std::string              m_picture_ground;
    bool                     m_is_line_dragged = false;
};

} // namespace GUI
} // namespace RoR
