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
/// @brief Selecting a map for the terrain editor or making a new one, from the main menu or inside of the editor.

#pragma once

#include "Application.h"
#include "CacheSystem.h"
#include "GUI_TerrainEditorThumbnails.h"
#include "TerrainEditor.h"

#include <ctime>
#include <string>
#include <vector>

namespace RoR {
namespace GUI {

class TerrainEditorMapSelector
{
public:
    void OpenList(CacheEntryPtr const& selected = nullptr);
    void OpenNewMap();
    void Close() { m_page = Page::NONE; }
    void GoBack(); //!< What the Escape key does
    bool IsOpen() const { return m_page != Page::NONE; }
    /// `min_x`: Keeps the window clear of what is on the left. True if a map was chosen: it will be loaded.
    bool Draw(float min_x = 0.f);

    static void LoadMap(CacheEntryPtr const& entry, bool save_first); //!< Leaves the present one, if any

private:
    enum class Page { NONE, LIST, NEW_MAP };
    enum class Choice { NONE, GO, SAVE_AND_GO };
    enum MapFilter { MAPS_PROJECTS, MAPS_ZIPS, MAPS_ALL, MAPS_COUNT };
    enum Water { WATER_NONE, WATER_LAKES, WATER_SEA, WATER_COUNT };
    struct MapItem
    {
        CacheEntryPtr entry;
        std::string   file;        //!< To display
        std::string   search_text; //!< Lowercase
        std::time_t   time;
        bool          is_project;  //!< Can be saved in place
    };

    void   Open(Page page);
    void   RefreshList();
    bool   BeginPage(const char* title, float width_em, float min_x);
    bool   DrawList(float min_x);
    bool   DrawNewMap(float min_x);
    void   DrawShortcuts();
    bool   DrawListRow(MapItem const& item, float width, float height); //!< True if clicked
    void   DrawWaterCards();
    void   DrawGroundCards();
    void   DrawDeleteQuestion(bool open); //!< Instead of the buttons
    Choice DrawButtons(const char* label, const char* label_without_saving, const char* label_with_saving, bool is_enabled, bool open);

    TerrainEditorThumbnails m_thumbnails;
    Page                    m_page = Page::NONE;
    bool                    m_was_list_open = false;  //!< Back to it from the other page
    std::vector<MapItem>    m_maps;                   //!< The latest first
    CacheEntryPtr           m_selected;
    bool                    m_is_delete_asked = false; //!< Of `m_selected`
    int                     m_filter = MAPS_ALL;
    char                    m_search[100] = {};
    NewMapRequest           m_new_map;
    char                    m_name[100] = {};
    int                     m_water = WATER_NONE;
    float                   m_lake_depth = 5.f;       //!< Meters from the ground to the water
    float                   m_sea_depth = 10.f;       //!< Meters of water above the ground
};

} // namespace GUI
} // namespace RoR
