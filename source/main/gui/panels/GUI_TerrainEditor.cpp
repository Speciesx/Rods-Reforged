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

#include "GUI_TerrainEditor.h"

#include "CameraManager.h"
#include "GameContext.h"
#include "GUIManager.h"
#include "GUIUtils.h"
#include "Language.h"
#include "Terrain.h"
#include "TerrainEditor.h"
#include "TerrainGeometryManager.h"
#include "TerrainSculptor.h"

#include <algorithm>
#include <cmath>

using namespace RoR;
using namespace RoR::GUI;

void TerrainEditorPanel::Draw()
{
    TerrainEditor* editor = App::GetGameContext()->GetTerrain()->GetTerrainEditor();

    const float em = ImGui::GetFontSize();
    ImGui::SetNextWindowPos(ImVec2(em, em * 5.f), ImGuiCond_FirstUseEver);
    ImGui::Begin(_LC("TerrainEditor", "Terrain editor"), nullptr,
        ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse);

    if (ImGui::RadioButton(_LC("TerrainEditor", "Shape terrain"), editor->IsSculptMode()))
    {
        editor->SetSculptMode(true);
    }
    ImGui::SameLine();
    if (ImGui::RadioButton(_LC("TerrainEditor", "Select objects"), !editor->IsSculptMode()))
    {
        editor->SetSculptMode(false);
    }
    ImGui::Separator();

    if (editor->IsSculptMode())
    {
        this->DrawBrushControls();
        ImGui::Separator();
    }
    if (App::mp_state->getEnum<MpState>() != MpState::CONNECTED)
    {
        this->DrawSaveControls();
    }

    m_is_hovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_RootAndChildWindows);
    ImGui::End();

    if (editor->IsSculptMode())
    {
        this->DrawBrushOutline();
    }
}

void TerrainEditorPanel::DrawBrushControls()
{
    TerrainSculptor& sculptor = App::GetGameContext()->GetTerrain()->GetTerrainEditor()->GetSculptor();
    TerrainBrush& brush = sculptor.brush;

    int tool = static_cast<int>(brush.tool);
    ImGui::RadioButton(_LC("TerrainEditor", "Raise"), &tool, static_cast<int>(TerrainBrushTool::RAISE));
    ImGui::SameLine();
    ImGui::RadioButton(_LC("TerrainEditor", "Lower"), &tool, static_cast<int>(TerrainBrushTool::LOWER));
    ImGui::SameLine();
    ImGui::RadioButton(_LC("TerrainEditor", "Smooth"), &tool, static_cast<int>(TerrainBrushTool::SMOOTH));
    ImGui::SameLine();
    ImGui::RadioButton(_LC("TerrainEditor", "Flatten"), &tool, static_cast<int>(TerrainBrushTool::FLATTEN));
    brush.tool = static_cast<TerrainBrushTool>(tool);

    int shape = static_cast<int>(brush.shape);
    ImGui::RadioButton(_LC("TerrainEditor", "Circle"), &shape, static_cast<int>(TerrainBrushShape::CIRCLE));
    ImGui::SameLine();
    ImGui::RadioButton(_LC("TerrainEditor", "Square"), &shape, static_cast<int>(TerrainBrushShape::SQUARE));
    ImGui::SameLine();
    ImGui::RadioButton(_LC("TerrainEditor", "Noise"), &shape, static_cast<int>(TerrainBrushShape::NOISE));
    brush.shape = static_cast<TerrainBrushShape>(shape);

    ImGui::SliderFloat(_LC("TerrainEditor", "Size"), &brush.radius, TerrainSculptor::RADIUS_MIN, TerrainSculptor::RADIUS_MAX, "%.0f m", 2.f);
    float strength = brush.strength * 100.f;
    if (ImGui::SliderFloat(_LC("TerrainEditor", "Strength"), &strength, 1.f, 100.f, "%.0f %%"))
    {
        brush.strength = strength / 100.f;
    }
    float softness = brush.softness * 100.f;
    if (ImGui::SliderFloat(_LC("TerrainEditor", "Soft edge"), &softness, 0.f, 100.f, "%.0f %%"))
    {
        brush.softness = softness / 100.f;
    }

    ImGui::TextDisabled("%s", _LC("TerrainEditor", "Left mouse: apply    Shift: raise <-> lower"));
    ImGui::TextDisabled("%s", _LC("TerrainEditor", "Right mouse: camera    Ctrl+wheel: size"));
}

void TerrainEditorPanel::DrawSaveControls()
{
    TerrainEditor* editor = App::GetGameContext()->GetTerrain()->GetTerrainEditor();
    TerrainSculptor& sculptor = editor->GetSculptor();

    if (ImGui::Button(_LC("TerrainEditor", "Undo")) && sculptor.CanUndo())
    {
        editor->RequestUndo();
    }
    ImGui::SameLine();
    if (ImGui::Button(_LC("TerrainEditor", "Redo")) && sculptor.CanRedo())
    {
        editor->RequestRedo();
    }
    ImGui::SameLine();
    ImGui::TextDisabled("%s", _LC("TerrainEditor", "Ctrl+Z / Ctrl+Y"));

    if (sculptor.HasUnsavedChanges())
    {
        ImGui::TextColored(ImVec4(1.f, 0.7f, 0.2f, 1.f), "%s", _LC("TerrainEditor", "Unsaved terrain changes"));
    }

    if (!m_save_prompt)
    {
        if (ImGui::Button(_LC("TerrainEditor", "Save map ...")))
        {
            m_save_prompt = true;
        }
        return;
    }

    if (App::GetGameContext()->GetTerrain()->getCacheEntry()->resource_bundle_type == "FileSystem")
    {
        ImGui::Text("%s", _LC("TerrainEditor", "The project files will be updated."));
    }
    else
    {
        ImGui::Text("%s", _LC("TerrainEditor", "The original map stays unchanged,"));
        ImGui::Text("%s", _LC("TerrainEditor", "it is saved as a project (a copy)."));
    }
    bool move_objects = editor->IsMovingObjectsWithGround();
    if (ImGui::Checkbox(_LC("TerrainEditor", "Move objects with the ground"), &move_objects))
    {
        editor->SetMoveObjectsWithGround(move_objects);
    }

    if (ImGui::Button(_LC("TerrainEditor", "Save")))
    {
        App::GetGameContext()->PushMessage(Message(MSG_EDI_SAVE_TERRN_CHANGES_REQUESTED));
        m_save_prompt = false;
    }
    ImGui::SameLine();
    if (ImGui::Button(_LC("TerrainEditor", "Discard changes")))
    {
        editor->RequestRevert();
        m_save_prompt = false;
    }
    ImGui::SameLine();
    if (ImGui::Button(_LC("TerrainEditor", "Cancel")))
    {
        m_save_prompt = false;
    }
}

void TerrainEditorPanel::DrawBrushOutline()
{
    TerrainSculptor& sculptor = App::GetGameContext()->GetTerrain()->GetTerrainEditor()->GetSculptor();
    Ogre::TerrainGroup* terrain_group = App::GetGameContext()->GetTerrain()->getGeometryManager()->getTerrainGroup();

    Ogre::Vector3 center;
    if (!sculptor.GetCursor(center))
        return;

    Ogre::Camera* camera = App::GetCameraManager()->GetCamera();
    const Ogre::Matrix4 view_projection = camera->getProjectionMatrix() * camera->getViewMatrix();
    const ImVec2 screen_size = ImGui::GetIO().DisplaySize;
    const float radius = sculptor.brush.radius;
    const bool square = sculptor.brush.shape == TerrainBrushShape::SQUARE;

    ImDrawList* drawlist = GetImDummyFullscreenWindow("RoR_TerrainBrush");
    const int SEGMENTS = 64;
    ImVec2 previous;
    bool previous_visible = false;
    for (int i = 0; i <= SEGMENTS; i++)
    {
        const float angle = Ogre::Math::TWO_PI * i / SEGMENTS;
        float dx = std::cos(angle);
        float dz = std::sin(angle);
        if (square)
        {
            const float stretch = 1.f / std::max(std::abs(dx), std::abs(dz));
            dx *= stretch;
            dz *= stretch;
        }
        const float x = center.x + dx * radius;
        const float z = center.z + dz * radius;
        const float y = terrain_group->getHeightAtWorldPosition(x, 0.f, z) + 0.2f;

        const Ogre::Vector4 clip = view_projection * Ogre::Vector4(x, y, z, 1.f);
        const bool visible = clip.w > 0.1f;
        ImVec2 point;
        if (visible)
        {
            point = ImVec2((clip.x / clip.w + 1.f) * 0.5f * screen_size.x, (1.f - clip.y / clip.w) * 0.5f * screen_size.y);
        }
        if (visible && previous_visible)
        {
            drawlist->AddLine(previous, point, IM_COL32(255, 200, 40, 230), 2.f);
        }
        previous = point;
        previous_visible = visible;
    }
}
