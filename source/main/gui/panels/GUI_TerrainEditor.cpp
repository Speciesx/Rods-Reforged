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
#include "TerrainObjectPlacer.h"
#include "TerrainPainter.h"
#include "TerrainRoadBuilder.h"
#include "TerrainSculptor.h"
#include "TerrainTreePainter.h"

#include <algorithm>
#include <cmath>

using namespace RoR;
using namespace RoR::GUI;

static TerrainEditor* GetEditor()
{
    return App::GetGameContext()->GetTerrain()->GetTerrainEditor();
}

static void PercentSlider(const char* label, float& value, float min_percent)
{
    float percent = value * 100.f;
    if (ImGui::SliderFloat(label, &percent, min_percent, 100.f, "%.0f %%"))
    {
        value = percent / 100.f;
    }
}

void TerrainEditorPanel::Draw()
{
    TerrainEditor* editor = GetEditor();
    m_thumbnails.NewFrame();
    const std::string& terrain_group = App::GetGameContext()->GetTerrain()->getTerrainFileResourceGroup();
    if (m_thumbnails_terrain != terrain_group)
    {
        m_thumbnails.Clear();
        m_thumbnails_terrain = terrain_group;
    }

    const float em = ImGui::GetFontSize();
    ImGui::SetNextWindowPos(ImVec2(em, em * 5.f), ImGuiCond_FirstUseEver);
    ImGui::Begin(_LC("TerrainEditor", "Terrain editor"), nullptr,
        ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse);

    if (App::mp_state->getEnum<MpState>() != MpState::CONNECTED)
    {
        // `_LC()` points into a temporary, keep copies
        const std::pair<TerrainEditorMode, std::string> modes[] = {
            {TerrainEditorMode::SHAPE,   _LC("TerrainEditor", "Shape")},
            {TerrainEditorMode::PAINT,   _LC("TerrainEditor", "Paint")},
            {TerrainEditorMode::OBJECTS, _LC("TerrainEditor", "Objects")},
            {TerrainEditorMode::TREES,   _LC("TerrainEditor", "Trees")},
            {TerrainEditorMode::ROADS,   _LC("TerrainEditor", "Roads")},
            {TerrainEditorMode::RAILS,   _LC("TerrainEditor", "Rails")},
            {TerrainEditorMode::SELECT,  _LC("TerrainEditor", "Select")},
        };
        int column = 0;
        for (auto const& mode : modes)
        {
            if (column++ % 4 != 0)
            {
                ImGui::SameLine();
            }
            if (ImGui::RadioButton(mode.second.c_str(), editor->GetMode() == mode.first))
            {
                editor->SetMode(mode.first);
            }
        }
        ImGui::Separator();
    }

    switch (editor->GetMode())
    {
    case TerrainEditorMode::SHAPE:   this->DrawShapeControls(); break;
    case TerrainEditorMode::PAINT:   this->DrawPaintControls(); break;
    case TerrainEditorMode::OBJECTS: this->DrawObjectControls(); break;
    case TerrainEditorMode::RAILS:   this->DrawRailControls(); break;
    case TerrainEditorMode::TREES:   this->DrawTreeControls(); break;
    case TerrainEditorMode::ROADS:   this->DrawRoadControls(); break;
    default:
        ImGui::TextDisabled("%s", _LC("TerrainEditor", "Middle mouse: select an object"));
        break;
    }

    if (App::mp_state->getEnum<MpState>() != MpState::CONNECTED)
    {
        ImGui::Separator();
        this->DrawSaveControls();
    }

    m_is_hovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_RootAndChildWindows);
    ImGui::End();

    this->DrawCursorOutline();
}

void TerrainEditorPanel::DrawBrushControls()
{
    TerrainBrush& brush = GetEditor()->GetBrush();

    int shape = static_cast<int>(brush.shape);
    ImGui::RadioButton(_LC("TerrainEditor", "Circle"), &shape, static_cast<int>(TerrainBrushShape::CIRCLE));
    ImGui::SameLine();
    ImGui::RadioButton(_LC("TerrainEditor", "Square"), &shape, static_cast<int>(TerrainBrushShape::SQUARE));
    ImGui::SameLine();
    ImGui::RadioButton(_LC("TerrainEditor", "Noise"), &shape, static_cast<int>(TerrainBrushShape::NOISE));
    brush.shape = static_cast<TerrainBrushShape>(shape);

    ImGui::SliderFloat(_LC("TerrainEditor", "Size"), &brush.radius, TerrainBrush::RADIUS_MIN, TerrainBrush::RADIUS_MAX, "%.0f m", 2.f);
    PercentSlider(_LC("TerrainEditor", "Strength"), brush.strength, 1.f);
    PercentSlider(_LC("TerrainEditor", "Soft edge"), brush.softness, 0.f);
    ImGui::TextDisabled("%s", _LC("TerrainEditor", "Right mouse: camera    Ctrl+wheel: size"));
}

void TerrainEditorPanel::DrawShapeControls()
{
    TerrainSculptor& sculptor = GetEditor()->GetSculptor();

    int mode = static_cast<int>(sculptor.mode);
    ImGui::RadioButton(_LC("TerrainEditor", "Raise"), &mode, static_cast<int>(TerrainSculptMode::RAISE));
    ImGui::SameLine();
    ImGui::RadioButton(_LC("TerrainEditor", "Lower"), &mode, static_cast<int>(TerrainSculptMode::LOWER));
    ImGui::SameLine();
    ImGui::RadioButton(_LC("TerrainEditor", "Smooth"), &mode, static_cast<int>(TerrainSculptMode::SMOOTH));
    ImGui::SameLine();
    ImGui::RadioButton(_LC("TerrainEditor", "Flatten"), &mode, static_cast<int>(TerrainSculptMode::FLATTEN));
    sculptor.mode = static_cast<TerrainSculptMode>(mode);

    this->DrawBrushControls();
    ImGui::Checkbox(_LC("TerrainEditor", "Move objects with the ground"), &sculptor.move_objects);
    ImGui::TextDisabled("%s", _LC("TerrainEditor", "Left mouse: apply    Shift: raise <-> lower"));
}

void TerrainEditorPanel::DrawPaintControls()
{
    TerrainPainter& painter = GetEditor()->GetPainter();
    const std::vector<std::string> layers = painter.GetLayerNames();
    if (layers.size() < 2)
    {
        ImGui::Text("%s", _LC("TerrainEditor", "This terrain has no texture layers to paint."));
        return;
    }

    for (int i = 0; i < static_cast<int>(layers.size()); i++)
    {
        const std::string label = fmt::format("{}: {}", i, layers[i]);
        if (ImGui::Selectable(label.c_str(), painter.layer == i))
        {
            painter.layer = i;
        }
    }
    ImGui::Checkbox(_LC("TerrainEditor", "Erase"), &painter.erase);
    ImGui::SameLine();
    ImGui::Checkbox(_LC("TerrainEditor", "Pick texture from terrain"), &painter.picking);

    this->DrawBrushControls();
    ImGui::TextDisabled("%s", _LC("TerrainEditor", "Left mouse: paint    Shift: erase"));
}

static int GetObjectCategory(std::string const& name)
{
    auto starts_with = [&name](const char* prefix) { return name.compare(0, strlen(prefix), prefix) == 0; };
    if (starts_with("sign") || starts_with("bigsign"))
        return 1;
    if (starts_with("road") || starts_with("taxiway") || std::isdigit(static_cast<unsigned char>(name[0])))
        return 2;
    if (starts_with("rail"))
        return 3;
    if (name.find("dock") != std::string::npos || name.find("hangar") != std::string::npos
        || name.find("marina") != std::string::npos || name.find("shop") != std::string::npos)
        return 4;
    return 5;
}

void TerrainEditorPanel::DrawObjectControls()
{
    TerrainObjectPlacer& placer = GetEditor()->GetPlacer();

    // `_LC()` points into a temporary, keep copies
    const std::string category_names[] = {
        _LC("TerrainEditor", "All"), _LC("TerrainEditor", "Signs"), _LC("TerrainEditor", "Roads and runways"),
        _LC("TerrainEditor", "Rails"), _LC("TerrainEditor", "Buildings and docks"), _LC("TerrainEditor", "Other") };
    const char* categories[IM_ARRAYSIZE(category_names)];
    for (int i = 0; i < IM_ARRAYSIZE(category_names); i++)
    {
        categories[i] = category_names[i].c_str();
    }
    ImGui::InputText(_LC("TerrainEditor", "Search"), m_search, sizeof(m_search));
    ImGui::Combo(_LC("TerrainEditor", "Category"), &m_category, categories, IM_ARRAYSIZE(categories));

    std::vector<std::string const*> shown;
    for (std::string const& name : placer.GetObjectNames())
    {
        if ((m_category == 0 || GetObjectCategory(name) == m_category)
            && (m_search[0] == '\0' || name.find(m_search) != std::string::npos))
        {
            shown.push_back(&name);
        }
    }

    const ImVec2 tile(TerrainEditorThumbnails::SIZE, TerrainEditorThumbnails::SIZE);
    const ImGuiStyle& style = ImGui::GetStyle();
    const float tile_width = tile.x + style.FramePadding.x * 2.f + style.ItemSpacing.x;
    ImGui::BeginChild("objects", ImVec2(tile_width * 3.f + style.ScrollbarSize, tile_width * 3.f), true);
    for (size_t i = 0; i < shown.size(); i++)
    {
        std::string const& name = *shown[i];
        if (i % 3 != 0)
        {
            ImGui::SameLine();
        }
        ImGui::PushID(name.c_str());
        const bool selected = placer.object_name == name;
        if (selected)
        {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(1.f, 0.7f, 0.2f, 1.f));
        }
        bool clicked = false;
        Ogre::TexturePtr texture;
        if (ImGui::IsRectVisible(tile)) // Previews are only made for what's on screen
        {
            texture = m_thumbnails.Get(name);
        }
        if (texture)
        {
            clicked = ImGui::ImageButton(reinterpret_cast<ImTextureID>(texture->getHandle()), tile);
        }
        else
        {
            clicked = ImGui::Button(name.substr(0, 14).c_str(),
                ImVec2(tile.x + style.FramePadding.x * 2.f, tile.y + style.FramePadding.y * 2.f));
        }
        if (selected)
        {
            ImGui::PopStyleColor();
        }
        if (clicked)
        {
            placer.object_name = name;
        }
        if (ImGui::IsItemHovered())
        {
            ImGui::SetTooltip("%s", name.c_str());
        }
        ImGui::PopID();
    }
    ImGui::EndChild();

    ImGui::Text("%s %s", _LC("TerrainEditor", "Selected:"), placer.object_name.c_str());
    ImGui::SliderFloat(_LC("TerrainEditor", "Rotation"), &placer.yaw, 0.f, 360.f, "%.0f");
    ImGui::TextDisabled("%s", _LC("TerrainEditor", "Left mouse: place    Shift+click: delete"));
    ImGui::TextDisabled("%s", _LC("TerrainEditor", "Right mouse: camera    Ctrl+wheel: rotate"));
}

void TerrainEditorPanel::DrawRailControls()
{
    TerrainObjectPlacer& placer = GetEditor()->GetPlacer();
    for (std::string const& name : TerrainObjectPlacer::GetRailNames())
    {
        if (ImGui::Selectable(name.c_str(), placer.rail_name == name))
        {
            placer.rail_name = name;
        }
    }
    if (ImGui::Button(_LC("TerrainEditor", "Attach with the next end")))
    {
        placer.OnWheel(1.f);
    }
    ImGui::SliderFloat(_LC("TerrainEditor", "Rotation of a free piece"), &placer.yaw, 0.f, 360.f, "%.0f");
    ImGui::TextDisabled("%s", _LC("TerrainEditor", "Left mouse: place, near an open end it snaps"));
    ImGui::TextDisabled("%s", _LC("TerrainEditor", "Shift+click: delete    Ctrl+wheel: other end"));
}

void TerrainEditorPanel::DrawTreeControls()
{
    TerrainTreePainter& painter = GetEditor()->GetTreePainter();
    if (App::gfx_vegetation_mode->getEnum<GfxVegetation>() == GfxVegetation::NONE)
    {
        ImGui::Text("%s", _LC("TerrainEditor", "Vegetation is switched off in the settings, trees are invisible."));
    }
    for (TerrainTreePainter::TreeType& type : painter.GetTreeTypes())
    {
        ImGui::Checkbox(type.mesh.c_str(), &type.selected);
        if (!type.collision_mesh.empty())
        {
            ImGui::SameLine();
            ImGui::TextDisabled("%s", _LC("TerrainEditor", "(solid)"));
        }
    }
    ImGui::SliderFloat(_LC("TerrainEditor", "Trees per 100 m2"), &painter.density, 0.1f, 10.f, "%.1f", 2.f);
    ImGui::SliderFloat(_LC("TerrainEditor", "Smallest"), &painter.scale_min, 0.2f, 3.f, "%.2f");
    ImGui::SliderFloat(_LC("TerrainEditor", "Largest"), &painter.scale_max, 0.2f, 3.f, "%.2f");
    ImGui::SliderFloat(_LC("TerrainEditor", "Steepest slope"), &painter.max_slope, 5.f, 80.f, "%.0f");
    ImGui::Checkbox(_LC("TerrainEditor", "Erase"), &painter.erase);

    this->DrawBrushControls();
    ImGui::TextDisabled("%s", _LC("TerrainEditor", "Left mouse: plant    Shift: erase planted trees"));
}

void TerrainEditorPanel::DrawRoadControls()
{
    TerrainRoadBuilder& builder = GetEditor()->GetRoadBuilder();

    const char* types[] = { "Auto", "Flat", "Left border", "Right border", "Both borders", "Bridge", "Monorail" };
    int type = static_cast<int>(builder.type);
    if (ImGui::Combo(_LC("TerrainEditor", "Type"), &type, types, IM_ARRAYSIZE(types)))
    {
        builder.type = static_cast<RoadType>(type);
    }
    ImGui::SliderFloat(_LC("TerrainEditor", "Width"), &builder.width, 2.f, 40.f, "%.1f m");
    ImGui::SliderFloat(_LC("TerrainEditor", "Border width"), &builder.border_width, 0.f, 5.f, "%.1f m");
    ImGui::SliderFloat(_LC("TerrainEditor", "Border height"), &builder.border_height, 0.f, 2.f, "%.2f m");
    ImGui::SliderInt(_LC("TerrainEditor", "Smoothing"), &builder.smoothing, 0, 20);
    ImGui::Checkbox(_LC("TerrainEditor", "Pillars"), &builder.pillars);
    ImGui::SameLine();
    ImGui::Checkbox(_LC("TerrainEditor", "Solid"), &builder.collision);

    ProceduralObjectPtr road = builder.GetCurrentRoad();
    ImGui::Text("%s %d", _LC("TerrainEditor", "Points of the current road:"), road ? road->getNumPoints() : 0);
    if (ImGui::Button(_LC("TerrainEditor", "New road")))
    {
        builder.FinishRoad();
    }
    if (road)
    {
        ImGui::SameLine();
        if (ImGui::Button(_LC("TerrainEditor", "Apply settings")))
        {
            builder.ApplySettings();
        }
        ImGui::SameLine();
        if (ImGui::Button(_LC("TerrainEditor", "Delete road")))
        {
            builder.DeleteRoad();
        }
        if (ImGui::Button(_LC("TerrainEditor", "Flatten ground under road")))
        {
            GetEditor()->RequestFlattenRoad();
        }
    }
    ImGui::TextDisabled("%s", _LC("TerrainEditor", "Left mouse: add or drag a point    Shift+click: remove it"));
}

void TerrainEditorPanel::DrawSaveControls()
{
    TerrainEditor* editor = GetEditor();
    TerrainEditHistory& history = editor->GetHistory();

    if (ImGui::Button(_LC("TerrainEditor", "Undo")) && history.CanUndo())
    {
        editor->RequestUndo();
    }
    ImGui::SameLine();
    if (ImGui::Button(_LC("TerrainEditor", "Redo")) && history.CanRedo())
    {
        editor->RequestRedo();
    }
    ImGui::SameLine();
    ImGui::TextDisabled("%s", _LC("TerrainEditor", "Ctrl+Z / Ctrl+Y"));

    if (history.HasUnsavedChanges())
    {
        ImGui::TextColored(ImVec4(1.f, 0.7f, 0.2f, 1.f), "%s", _LC("TerrainEditor", "Unsaved changes"));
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

/// The brush, or a small ring marking the cursor for the other tools
void TerrainEditorPanel::DrawCursorOutline()
{
    TerrainEditor* editor = GetEditor();
    Ogre::Vector3 center;
    if (editor->GetMode() == TerrainEditorMode::SELECT || !editor->GetCursor(center))
        return;

    const TerrainEditorMode mode = editor->GetMode();
    const bool uses_brush = mode == TerrainEditorMode::SHAPE || mode == TerrainEditorMode::PAINT || mode == TerrainEditorMode::TREES;
    const float radius = uses_brush ? editor->GetBrush().radius : 2.f;
    const bool square = uses_brush && editor->GetBrush().shape == TerrainBrushShape::SQUARE;

    Ogre::TerrainGroup* terrain_group = App::GetGameContext()->GetTerrain()->getGeometryManager()->getTerrainGroup();
    Ogre::Camera* camera = App::GetCameraManager()->GetCamera();
    const Ogre::Matrix4 view_projection = camera->getProjectionMatrix() * camera->getViewMatrix();
    const ImVec2 screen_size = ImGui::GetIO().DisplaySize;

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
