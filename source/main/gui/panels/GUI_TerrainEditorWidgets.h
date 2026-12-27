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
/// @brief What the windows of the terrain editor have in common.

#pragma once

#include "Application.h"
#include "GUIUtils.h"

#include <imgui.h>

#include <algorithm>
#include <string>

namespace RoR {
namespace GUI {

const ImVec4 COLOR_ACTIVE(0.12f, 0.45f, 0.70f, 1.f);
const ImVec4 COLOR_SELECTION(1.f, 0.82f, 0.24f, 1.f);
const ImVec4 COLOR_GOOD(0.49f, 0.88f, 0.49f, 1.f);
const ImVec4 COLOR_UNSAVED(1.f, 0.81f, 0.35f, 1.f);

/// A button which stays highlighted while its choice is active
inline bool Toggle(const char* label, bool active, ImVec2 const& size = ImVec2(0.f, 0.f))
{
    if (active)
    {
        ImGui::PushStyleColor(ImGuiCol_Button, COLOR_ACTIVE);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, COLOR_ACTIVE);
    }
    const bool clicked = ImGui::Button(label, size);
    if (active)
    {
        ImGui::PopStyleColor(2);
    }
    return clicked;
}

/// Width of one of `columns` buttons sharing the line
inline float ColumnWidth(int columns)
{
    return (ImGui::GetContentRegionAvailWidth() - ImGui::GetStyle().ItemSpacing.x * (columns - 1)) / columns;
}

/// Moves the cursor so that buttons of this width end at the right edge
inline void AlignRight(float width)
{
    ImGui::SameLine(ImGui::GetWindowWidth() - width - ImGui::GetStyle().WindowPadding.x);
}

/// Darkens everything behind the next window, which has to be focused in each frame to stay in front
inline void DimScreen()
{
    GetImDummyFullscreenWindow("RoR_TerrainSaveDim")->AddRectFilled(ImVec2(0.f, 0.f), ImGui::GetIO().DisplaySize, IM_COL32(0, 0, 0, 115));
    ImGui::SetNextWindowFocus();
}

/// `center_x`: where the window appears. Returns false if the user has closed it
inline bool BeginDialogWindow(const char* title, float width, float center_x)
{
    const ImVec2 screen = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowPos(ImVec2(center_x, screen.y * 0.45f), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSizeConstraints(ImVec2(width, 0.f), ImVec2(width, screen.y));
    bool open = true;
    ImGui::Begin(title, &open, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse);
    return open;
}

/// The part of a path which tells the user something: 'editor_projects\my_map'
inline std::string GetShortPath(std::string const& path)
{
    const std::string user_dir = App::sys_user_dir->getStr();
    return (path.compare(0, user_dir.size(), user_dir) == 0 && path.size() > user_dir.size() + 1) ? path.substr(user_dir.size() + 1) : path;
}

} // namespace GUI
} // namespace RoR
