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
/// @brief Window of the terrain editor: tools, undo and saving.

#pragma once

#include "Application.h"
#include "GUI_TerrainEditorThumbnails.h"

#include <string>

namespace RoR {
namespace GUI {

class TerrainEditorPanel
{
public:
    bool IsHovered() const { return m_is_hovered; }
    void Draw();
    /// Forgets the hover state when the window isn't drawn
    void Hide() { m_is_hovered = false; m_save_prompt = false; }

private:
    void DrawBrushControls();
    void DrawShapeControls();
    void DrawPaintControls();
    void DrawObjectControls();
    void DrawRailControls();
    void DrawTreeControls();
    void DrawRoadControls();
    void DrawSaveControls();
    void DrawCursorOutline();

    TerrainEditorThumbnails m_thumbnails;
    std::string             m_thumbnails_terrain; //!< Resource group the previews were made from
    char                    m_search[100] = {};
    int                     m_category = 0;
    bool                    m_is_hovered = false;
    bool                    m_save_prompt = false;
};

} // namespace GUI
} // namespace RoR
