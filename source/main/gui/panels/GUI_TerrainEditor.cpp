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

#include "Actor.h"
#include "ActorManager.h"
#include "CacheSystem.h"
#include "CameraManager.h"
#include "GameContext.h"
#include "PlatformUtils.h"
#include "GUIManager.h"
#include "GUIUtils.h"
#include "Language.h"
#include "Terrain.h"
#include "TerrainEditor.h"
#include "TerrainGeometryManager.h"
#include "TerrainObjectManager.h"
#include "TerrainObjectPlacer.h"
#include "TerrainPainter.h"
#include "TerrainPicker.h"
#include "TerrainRoadBuilder.h"
#include "TerrainSculptor.h"
#include "TerrainTreePainter.h"

#include <algorithm>
#include <ctime>
#include <filesystem>
#include <iterator>
#include <cmath>
#include <vector>

using namespace RoR;
using namespace RoR::GUI;

// Note: `_LC()` points into a temporary string. Pass it directly to a function, never store the pointer.

static const ImVec4 COLOR_ACTIVE(0.12f, 0.45f, 0.70f, 1.f);
static const ImVec4 COLOR_SELECTION(1.f, 0.82f, 0.24f, 1.f);
static const ImVec4 COLOR_GOOD(0.49f, 0.88f, 0.49f, 1.f);
static const ImVec4 COLOR_UNSAVED(1.f, 0.81f, 0.35f, 1.f);

static TerrainEditor* GetEditor()
{
    return App::GetGameContext()->GetTerrain()->GetTerrainEditor();
}

/// A button which stays highlighted while its choice is active
static bool Toggle(const char* label, bool active, ImVec2 const& size = ImVec2(0.f, 0.f))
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
static float ColumnWidth(int columns)
{
    return (ImGui::GetContentRegionAvailWidth() - ImGui::GetStyle().ItemSpacing.x * (columns - 1)) / columns;
}

/// A slider across the window with its name above; true once the user lets go after a change
static bool Slider(const char* label, const char* id, float& value, float min, float max, const char* format, float power = 1.f)
{
    ImGui::TextUnformatted(label);
    ImGui::PushItemWidth(-1.f);
    ImGui::SliderFloat(id, &value, min, max, format, power);
    ImGui::PopItemWidth();
    return ImGui::IsItemDeactivatedAfterEdit();
}

static void PercentSlider(const char* label, const char* id, float& value, float min_percent)
{
    float percent = value * 100.f;
    Slider(label, id, percent, min_percent, 100.f, "%.0f %%");
    value = percent / 100.f;
}

/// A key in a frame, followed by what it does
static void Hint(const char* key, const char* action, bool first = false)
{
    if (!first)
    {
        ImGui::SameLine(0.f, ImGui::GetFontSize());
    }
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const ImVec2 text = ImGui::CalcTextSize(key);
    const float pad = ImGui::GetFontSize() * 0.35f;
    ImDrawList* drawlist = ImGui::GetWindowDrawList();
    drawlist->AddRectFilled(pos, ImVec2(pos.x + text.x + pad * 2.f, pos.y + text.y), IM_COL32(51, 51, 51, 255), 3.f);
    drawlist->AddRect(pos, ImVec2(pos.x + text.x + pad * 2.f, pos.y + text.y), IM_COL32(110, 110, 110, 255), 3.f);
    ImGui::SetCursorScreenPos(ImVec2(pos.x + pad, pos.y));
    ImGui::TextUnformatted(key);
    ImGui::SameLine(0.f, pad * 2.f);
    ImGui::TextUnformatted(action);
}

/// The file name without folder and extension, and without the usual suffix of terrain textures
static std::string LayerName(std::string const& texture)
{
    std::string name = texture.substr(0, texture.find_last_of('.'));
    if (name.rfind("pbr_", 0) == 0) // Those of `TerrainEditor::CreateFlatMap()`
    {
        name.erase(0, 4);
    }
    for (const char* suffix : { "_diffusespecular", "_diffuse", "_specular" })
    {
        const size_t pos = name.rfind(suffix);
        if (pos != std::string::npos)
            name.erase(pos);
    }
    return name;
}

enum ObjectCategory { CATEGORY_ALL, CATEGORY_AIRPORT, CATEGORY_SIGNS, CATEGORY_RAIL, CATEGORY_ROAD,
                      CATEGORY_HARBOUR, CATEGORY_SERVICE, CATEGORY_MAP, CATEGORY_COUNT };

/// Guessed from the file name; objects of no group are only listed under 'All'
static bool IsInCategory(TerrainObjectPlacer& placer, std::string const& name, int category)
{
    auto has = [&name](std::initializer_list<const char*> words)
    {
        return std::any_of(words.begin(), words.end(), [&name](const char* w) { return name.find(w) != std::string::npos; });
    };
    switch (category)
    {
    case CATEGORY_AIRPORT: return has({"hangar", "runway", "taxiway", "tower", "airport", "apron", "windsock", "papi"});
    case CATEGORY_SIGNS:   return has({"sign"});
    case CATEGORY_RAIL:    return name.compare(0, 4, "rail") == 0;
    case CATEGORY_ROAD:    return !has({"sign", "rail", "runway"}) && (has({"road", "bridge"}) || (!name.empty() && std::isdigit(static_cast<unsigned char>(name[0]))));
    case CATEGORY_HARBOUR: return has({"dock", "marina", "crane", "buoy", "pier", "harbo"});
    case CATEGORY_SERVICE: return has({"shop", "station", "garage", "fuel", "repair", "spawn", "load"});
    case CATEGORY_MAP:     return placer.IsMapObject(name);
    default:               return true;
    }
}

enum VehicleCategory { VEHICLES_ALL, VEHICLES_LAND, VEHICLES_LOADS, VEHICLES_AIRCRAFT, VEHICLES_BOATS,
                       VEHICLES_TRAINS, VEHICLES_MACHINES, VEHICLES_COUNT };

static bool IsInCategory(CacheEntryPtr const& entry, int category)
{
    const bool train = entry->fext == "train";
    switch (category)
    {
    case VEHICLES_LAND:     return !train && entry->driveable == TRUCK;
    case VEHICLES_LOADS:    return !train && entry->driveable == NOT_DRIVEABLE;
    case VEHICLES_AIRCRAFT: return entry->driveable == AIRPLANE;
    case VEHICLES_BOATS:    return entry->driveable == BOAT;
    case VEHICLES_TRAINS:   return train;
    case VEHICLES_MACHINES: return entry->driveable == MACHINE;
    default:                return true;
    }
}

/// The file name; with its .zip or folder in front if several mods have the same file
static std::string GetTobjName(CacheEntryPtr const& entry)
{
    if (App::GetCacheSystem()->FindEntryByFilename(LT_AllBeam, /*partial:*/false, entry->fname) == entry)
    {
        return entry->fname;
    }
    std::string bundle, path;
    Ogre::StringUtil::splitFilename(entry->resource_bundle_path, bundle, path);
    return bundle + ":" + entry->fname;
}

/// World to screen; false if behind the camera
static bool ProjectToScreen(Ogre::Vector3 const& world, ImVec2& out)
{
    Ogre::Camera* camera = App::GetCameraManager()->GetCamera();
    const ImVec2 screen_size = ImGui::GetIO().DisplaySize;
    const Ogre::Vector4 clip = camera->getProjectionMatrix() * camera->getViewMatrix() * Ogre::Vector4(world.x, world.y, world.z, 1.f);
    if (clip.w <= 0.1f)
        return false;
    out = ImVec2((clip.x / clip.w + 1.f) * 0.5f * screen_size.x, (1.f - clip.y / clip.w) * 0.5f * screen_size.y);
    return true;
}

static void DrawWorldLine(ImDrawList* drawlist, Ogre::Vector3 const& from, Ogre::Vector3 const& to, ImU32 color, float width)
{
    ImVec2 a, b;
    if (ProjectToScreen(from, a) && ProjectToScreen(to, b))
    {
        drawlist->AddLine(a, b, color, width);
    }
}

/// Characters which can't be part of a folder name become '_'
static std::string SanitizeProjectName(std::string name)
{
    std::replace_if(name.begin(), name.end(),
        [](char c) { return std::string("\"\\/:%*<>|?").find(c) != std::string::npos; }, '_');
    return name;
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

    m_is_hovered = false;
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.06f, 0.06f, 0.06f, 0.93f));
    const bool multiplayer = App::mp_state->getEnum<MpState>() == MpState::CONNECTED;
    if (!multiplayer)
    {
        this->DrawToolbar();
    }

    switch (editor->GetMode())
    {
    case TerrainEditorMode::SHAPE:   this->DrawShapeWindow(); break;
    case TerrainEditorMode::PAINT:   this->DrawPaintWindow(); break;
    case TerrainEditorMode::OBJECTS: this->DrawObjectBrowser(); this->DrawPlacementWindow(); break;
    case TerrainEditorMode::VEHICLES: this->DrawVehicleBrowser(); this->DrawVehicleWindow(); break;
    case TerrainEditorMode::RAILS:
    case TerrainEditorMode::ROADS:   this->DrawRoadWindow(); this->DrawRailWindow(); break;
    case TerrainEditorMode::TREES:   this->DrawTreeWindow(); break;
    default:                         this->DrawSelectWindow(); break;
    }

    if (!multiplayer)
    {
        this->DrawMapWindow();
        this->DrawHintBar();
    }
    this->DrawCursorOutline();
    this->DrawVehicleOutline();
    this->DrawSelectionBox();
    this->DrawRoadHandles();
    this->DrawRotationGizmo();
    if (editor->GetMode() == TerrainEditorMode::SELECT && m_gizmo_axis == -1 && !this->IsDialogOpen() // No handle took the click
        && !ImGui::GetIO().WantCaptureMouse && ImGui::IsMouseClicked(0))
    {
        editor->RequestSelect(Ogre::Vector2(ImGui::GetIO().MousePos.x, ImGui::GetIO().MousePos.y));
    }
    switch (m_dialog)
    {
    case Dialog::SAVE:
    case Dialog::SAVE_AS: this->DrawSaveDialog(); break;
    case Dialog::NEW:     this->DrawNewDialog(); break;
    case Dialog::LOAD:    this->DrawLoadDialog(); break;
    case Dialog::EXPORT:  this->DrawExportDialog(); break;
    default:              break;
    }
    ImGui::PopStyleColor();
}

/// Windows are placed like in the concept, the user may move them
bool TerrainEditorPanel::BeginToolWindow(const char* title, float x_em, float width_em, bool from_right)
{
    const float em = ImGui::GetFontSize();
    const float x = from_right ? ImGui::GetIO().DisplaySize.x - em * (x_em + width_em) : em * x_em;
    ImGui::SetNextWindowPos(ImVec2(x, em * 3.3f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSizeConstraints(ImVec2(em * width_em, 0.f), ImVec2(em * width_em, ImGui::GetIO().DisplaySize.y - em * 6.f));
    bool open = true;
    ImGui::Begin(title, &open, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse);
    if (!open)
    {
        GetEditor()->SetMode(TerrainEditorMode::SELECT); // The '×' puts the tool away
    }
    return open;
}

void TerrainEditorPanel::EndWindow()
{
    m_is_hovered |= ImGui::IsWindowHovered(ImGuiHoveredFlags_RootAndChildWindows);
    ImGui::End();
}

void TerrainEditorPanel::DrawToolbar()
{
    TerrainEditor* editor = GetEditor();
    const float em = ImGui::GetFontSize();
    ImGui::SetNextWindowPos(ImVec2(em * 0.85f, em * 3.3f), ImGuiCond_FirstUseEver);
    ImGui::Begin("##terrain_editor_toolbar", nullptr,
        ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar);
    ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.f, 0.5f));
    const ImVec2 size(em * 10.f, em * 2.f);
    const TerrainEditorMode mode = editor->GetMode();

    if (Toggle(_LC("TerrainEditor", "Shape"), mode == TerrainEditorMode::SHAPE, size))
        editor->SetMode(TerrainEditorMode::SHAPE);
    if (Toggle(_LC("TerrainEditor", "Paint"), mode == TerrainEditorMode::PAINT, size))
        editor->SetMode(TerrainEditorMode::PAINT);
    if (Toggle(_LC("TerrainEditor", "Objects"), mode == TerrainEditorMode::OBJECTS, size))
        editor->SetMode(TerrainEditorMode::OBJECTS);
    if (Toggle(_LC("TerrainEditor", "Vehicles"), mode == TerrainEditorMode::VEHICLES, size))
        editor->SetMode(TerrainEditorMode::VEHICLES);
    const bool roads_or_rails = mode == TerrainEditorMode::ROADS || mode == TerrainEditorMode::RAILS;
    if (Toggle(_LC("TerrainEditor", "Roads & rails"), roads_or_rails, size) && !roads_or_rails)
        editor->SetMode(TerrainEditorMode::ROADS);
    if (Toggle(_LC("TerrainEditor", "Trees"), mode == TerrainEditorMode::TREES, size))
        editor->SetMode(TerrainEditorMode::TREES);
    if (Toggle(_LC("TerrainEditor", "Select"), mode == TerrainEditorMode::SELECT, size))
        editor->SetMode(TerrainEditorMode::SELECT);

    ImGui::PopStyleVar();
    this->EndWindow();
}

void TerrainEditorPanel::DrawBrushSettings(const char* strength_label)
{
    TerrainBrush& brush = GetEditor()->GetBrush();
    Slider(_LC("TerrainEditor", "Size"), "##size", brush.radius, TerrainBrush::RADIUS_MIN, TerrainBrush::RADIUS_MAX, "%.0f m", 2.f);
    if (strength_label)
    {
        PercentSlider(strength_label, "##strength", brush.strength, 1.f);
        PercentSlider(_LC("TerrainEditor", "Soft edge"), "##softness", brush.softness, 0.f);
    }
}

void TerrainEditorPanel::DrawShapeWindow()
{
    TerrainSculptor& sculptor = GetEditor()->GetSculptor();
    TerrainBrush& brush = GetEditor()->GetBrush();
    if (this->BeginToolWindow(_LC("TerrainEditor", "Brush: shape terrain"), 1.f, 19.f, /*from_right:*/true))
    {
        const ImVec2 half(ColumnWidth(2), 0.f);
        if (Toggle(_LC("TerrainEditor", "Raise"), sculptor.mode == TerrainSculptMode::RAISE, half))
            sculptor.mode = TerrainSculptMode::RAISE;
        ImGui::SameLine();
        if (Toggle(_LC("TerrainEditor", "Lower"), sculptor.mode == TerrainSculptMode::LOWER, half))
            sculptor.mode = TerrainSculptMode::LOWER;
        if (Toggle(_LC("TerrainEditor", "Smooth"), sculptor.mode == TerrainSculptMode::SMOOTH, half))
            sculptor.mode = TerrainSculptMode::SMOOTH;
        ImGui::SameLine();
        if (Toggle(_LC("TerrainEditor", "Flatten"), sculptor.mode == TerrainSculptMode::FLATTEN, half))
            sculptor.mode = TerrainSculptMode::FLATTEN;

        Slider(_LC("TerrainEditor", "Size"), "##size", brush.radius, TerrainBrush::RADIUS_MIN, TerrainBrush::RADIUS_MAX, "%.0f m", 2.f);
        float speed = brush.strength * TerrainSculptor::GetRaiseSpeed();
        Slider(_LC("TerrainEditor", "Strength"), "##strength", speed,
            0.01f * TerrainSculptor::GetRaiseSpeed(), TerrainSculptor::GetRaiseSpeed(), "%.1f m/s");
        brush.strength = speed / TerrainSculptor::GetRaiseSpeed();
        PercentSlider(_LC("TerrainEditor", "Soft edge"), "##softness", brush.softness, 0.f);

        ImGui::TextUnformatted(_LC("TerrainEditor", "Shape"));
        if (Toggle(_LC("TerrainEditor", "Circle"), brush.shape == TerrainBrushShape::CIRCLE))
            brush.shape = TerrainBrushShape::CIRCLE;
        ImGui::SameLine();
        if (Toggle(_LC("TerrainEditor", "Square"), brush.shape == TerrainBrushShape::SQUARE))
            brush.shape = TerrainBrushShape::SQUARE;
        ImGui::SameLine();
        if (Toggle(_LC("TerrainEditor", "Noise"), brush.shape == TerrainBrushShape::NOISE))
            brush.shape = TerrainBrushShape::NOISE;

        ImGui::TextDisabled("%s", _LC("TerrainEditor", "Target height (flatten): from the first click"));
        ImGui::Checkbox(_LC("TerrainEditor", "Move objects with the ground"), &sculptor.move_objects);
    }
    this->EndWindow();
}

void TerrainEditorPanel::DrawPaintWindow()
{
    TerrainPainter& painter = GetEditor()->GetPainter();
    if (this->BeginToolWindow(_LC("TerrainEditor", "Brush: paint texture"), 1.f, 20.f, /*from_right:*/true))
    {
        const std::vector<std::string> layers = painter.GetLayerNames();
        if (layers.size() < 2)
        {
            ImGui::TextWrapped("%s", _LC("TerrainEditor", "This terrain has no texture layers to paint."));
        }
        else
        {
            ImGui::TextUnformatted(_LC("TerrainEditor", "Layers of this map"));
            const float em = ImGui::GetFontSize();
            const bool compact = layers.size() > 5; // Name and note share a line
            const float swatch = em * (compact ? 1.8f : 3.f);
            for (int i = 0; i < static_cast<int>(layers.size()); i++)
            {
                ImGui::PushID(i);
                const bool selected = painter.layer == i;
                const ImVec2 pos = ImGui::GetCursorScreenPos();
                if (Toggle("##layer", selected, ImVec2(ImGui::GetContentRegionAvailWidth(), swatch + em * 0.6f)))
                {
                    painter.layer = i;
                }
                ImDrawList* drawlist = ImGui::GetWindowDrawList();
                const ImVec2 min(pos.x + em * 0.3f, pos.y + em * 0.3f);
                const ImVec2 max(min.x + swatch, min.y + swatch);
                Ogre::TexturePtr texture = m_thumbnails.GetSwatch(layers[i]);
                if (texture)
                    drawlist->AddImage(reinterpret_cast<ImTextureID>(texture->getHandle()), min, max);
                drawlist->AddRect(min, max, IM_COL32(120, 120, 120, 255));
                const ImU32 white = ImGui::GetColorU32(ImGuiCol_Text);
                drawlist->AddText(ImVec2(max.x + em * 0.7f, min.y + em * 0.4f), white, LayerName(layers[i]).c_str());
                const std::string note = (i == 0) ? std::string(_LC("TerrainEditor", "base layer"))
                    : selected ? std::string(_LC("TerrainEditor", "selected")) : std::string();
                drawlist->AddText(ImVec2(max.x + em * (compact ? 9.f : 0.7f), min.y + em * (compact ? 0.4f : 1.6f)), ImGui::GetColorU32(ImGuiCol_TextDisabled), note.c_str());
                ImGui::PopID();
            }
        }

        this->DrawBrushSettings(_LC("TerrainEditor", "Opacity"));
        const ImVec2 half(ColumnWidth(2), 0.f);
        if (Toggle(_LC("TerrainEditor", "Paint"), !painter.erase, half))
            painter.erase = false;
        ImGui::SameLine();
        if (Toggle(_LC("TerrainEditor", "Erase"), painter.erase, half))
            painter.erase = true;
        if (Toggle(_LC("TerrainEditor", "Pick from terrain"), painter.picking, ImVec2(-1.f, 0.f)))
            painter.picking = !painter.picking;
    }
    this->EndWindow();
}

/// A preview with its name below; returns true when clicked
bool TerrainEditorPanel::Card(std::string const& id, std::string const& label, Ogre::TexturePtr const& preview,
    bool selected, float width, float height)
{
    const float em = ImGui::GetFontSize();
    ImGui::PushID(id.c_str());
    ImGui::BeginGroup();
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    if (selected)
    {
        ImGui::PushStyleColor(ImGuiCol_Button, COLOR_ACTIVE);
    }
    const bool clicked = ImGui::Button("##card", ImVec2(width, height + em * 1.4f));
    const bool hovered = ImGui::IsItemHovered();
    if (selected)
    {
        ImGui::PopStyleColor();
    }

    ImDrawList* drawlist = ImGui::GetWindowDrawList();
    const ImVec2 image_max(pos.x + width - 3.f, pos.y + height);
    drawlist->AddRectFilled(ImVec2(pos.x + 3.f, pos.y + 3.f), image_max, IM_COL32(64, 69, 76, 255));
    if (preview)
    {
        const ImVec2 image(static_cast<float>(preview->getWidth()), static_cast<float>(preview->getHeight()));
        const float scale = std::min((width - 6.f) / image.x, (height - 3.f) / image.y);
        const ImVec2 min(pos.x + (width - image.x * scale) * 0.5f, pos.y + 3.f + (height - 3.f - image.y * scale) * 0.5f);
        drawlist->AddImage(reinterpret_cast<ImTextureID>(preview->getHandle()), min, ImVec2(min.x + image.x * scale, min.y + image.y * scale));
    }
    const ImVec4 clip(pos.x + 3.f, pos.y, pos.x + width - 3.f, pos.y + height + em * 1.4f);
    const float text_width = ImGui::CalcTextSize(label.c_str()).x;
    const ImVec2 text_pos(pos.x + std::max(3.f, (width - text_width) * 0.5f), pos.y + height + em * 0.2f);
    drawlist->AddText(ImGui::GetFont(), em, text_pos, ImGui::GetColorU32(ImGuiCol_Text), label.c_str(), nullptr, 0.f, &clip);
    if (selected)
    {
        drawlist->AddRect(pos, ImVec2(pos.x + width, pos.y + height + em * 1.4f), ImGui::GetColorU32(COLOR_SELECTION), 2.f, ImDrawCornerFlags_All, 2.f);
    }
    ImGui::EndGroup();
    if (hovered)
    {
        ImGui::SetTooltip("%s", id.c_str());
    }
    ImGui::PopID();
    return clicked;
}

void TerrainEditorPanel::DrawObjectBrowser()
{
    static const int COLUMNS = 4, ROWS = 3; // Rows in view
    TerrainObjectPlacer& placer = GetEditor()->GetPlacer();
    const float em = ImGui::GetFontSize();
    std::vector<std::string> const& names = placer.GetObjectNames();

    const std::string title = fmt::format("{} - {} {}###terrain_objects",
        std::string(_LC("TerrainEditor", "Object browser")), names.size(), std::string(_LC("TerrainEditor", "objects")));
    if (this->BeginToolWindow(title.c_str(), 12.6f, 38.f, /*from_right:*/false))
    {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(_LC("TerrainEditor", "Search"));
        ImGui::SameLine();
        ImGui::PushItemWidth(-1.f);
        ImGui::InputText("##search", m_search, sizeof(m_search));
        ImGui::PopItemWidth();

        const std::string categories[CATEGORY_COUNT] = {
            _LC("TerrainEditor", "All"), _LC("TerrainEditor", "Airport"), _LC("TerrainEditor", "Signs"),
            _LC("TerrainEditor", "Rail"), _LC("TerrainEditor", "Road"), _LC("TerrainEditor", "Harbour"),
            _LC("TerrainEditor", "Service"), _LC("TerrainEditor", "From this map") };
        const float right_edge = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvailWidth();
        for (int c = 0; c < CATEGORY_COUNT; c++)
        {
            const int count = static_cast<int>(std::count_if(names.begin(), names.end(),
                [&placer, c](std::string const& name) { return IsInCategory(placer, name, c); }));
            const std::string label = fmt::format("{} {}", categories[c], count);
            const float width = ImGui::CalcTextSize(label.c_str()).x + ImGui::GetStyle().FramePadding.x * 2.f;
            if (c > 0 && ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + width < right_edge)
                ImGui::SameLine();
            if (Toggle(label.c_str(), m_category == c))
            {
                m_category = c;
            }
        }

        std::vector<std::string const*> shown;
        for (std::string const& name : names)
        {
            if (IsInCategory(placer, name, m_category)
                && (m_search[0] == '\0' || name.find(m_search) != std::string::npos))
            {
                shown.push_back(&name);
            }
        }
        // A scrolling grid; previews are made only for the rows in view
        const float width = ColumnWidth(COLUMNS) - ImGui::GetStyle().ScrollbarSize / COLUMNS;
        const float card_height = em * 6.f;
        const float row_height = card_height + em * 1.4f + ImGui::GetStyle().ItemSpacing.y;
        const int rows = (static_cast<int>(shown.size()) + COLUMNS - 1) / COLUMNS;
        ImGui::BeginChild("##object_grid", ImVec2(0.f, row_height * ROWS), false);
        ImGuiListClipper clipper(rows, row_height);
        while (clipper.Step())
        {
            for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; row++)
            {
                for (int column = 0; column < COLUMNS; column++)
                {
                    const size_t index = static_cast<size_t>(row * COLUMNS + column);
                    if (index >= shown.size())
                        break;
                    if (column != 0)
                        ImGui::SameLine();
                    std::string const& name = *shown[index];
                    if (this->Card(name, name, m_thumbnails.Get(name), placer.object_name == name, width, card_height))
                    {
                        placer.object_name = (placer.object_name == name) ? std::string() : name; // Again: put it away
                    }
                }
            }
        }
        clipper.End();
        m_is_hovered |= ImGui::IsWindowHovered(ImGuiHoveredFlags_RootAndChildWindows);
        ImGui::EndChild();
    }
    this->EndWindow();
}

void TerrainEditorPanel::DrawPlacementWindow()
{
    TerrainObjectPlacer& placer = GetEditor()->GetPlacer();
    const std::string title = fmt::format("{}: {}###terrain_placement",
        std::string(_LC("TerrainEditor", "Place")), placer.object_name);
    if (this->BeginToolWindow(title.c_str(), 1.f, 19.f, /*from_right:*/true))
    {
        ImGui::Text("%s: %.0f", _LC("TerrainEditor", "Rotation"), placer.yaw);
        const ImVec2 third(ColumnWidth(3), 0.f);
        if (ImGui::Button("-15", third))
            placer.Rotate(-15.f);
        ImGui::SameLine();
        if (ImGui::Button("+15", third))
            placer.Rotate(15.f);
        ImGui::SameLine();
        if (ImGui::Button(_LC("TerrainEditor", "Random"), third))
            placer.yaw = Ogre::Math::RangeRandom(0.f, 360.f);
        ImGui::Checkbox(_LC("TerrainEditor", "Keep on the ground"), &placer.keep_on_ground);
        ImGui::Checkbox(_LC("TerrainEditor", "Tilt with the slope"), &placer.tilt_to_slope);
        ImGui::Text("%s: %.2f m", _LC("TerrainEditor", "Height offset"), placer.height_offset);
    }
    this->EndWindow();
}

void TerrainEditorPanel::UpdateVehicleList()
{
    const size_t cache_size = App::GetCacheSystem()->GetEntries().size();
    if (cache_size == m_vehicles_cache_size)
        return;

    m_vehicles_cache_size = cache_size;
    m_vehicles.clear();
    CacheQuery query;
    query.cqy_filter_type = LT_AllBeam;
    App::GetCacheSystem()->Query(query);
    for (CacheQueryResult const& result : query.cqy_results)
    {
        std::string search_text = result.cqr_entry->dname + " " + result.cqr_entry->fname;
        Ogre::StringUtil::toLowerCase(search_text);
        m_vehicles.push_back({result.cqr_entry, search_text});
    }
    std::sort(m_vehicles.begin(), m_vehicles.end(),
        [](Vehicle const& a, Vehicle const& b) { return a.search_text < b.search_text; });
}

void TerrainEditorPanel::DrawVehicleBrowser()
{
    static const int COLUMNS = 4, ROWS = 3; // Rows in view
    TerrainObjectPlacer& placer = GetEditor()->GetPlacer();
    const float em = ImGui::GetFontSize();
    this->UpdateVehicleList();

    const std::string title = fmt::format("{} - {}###terrain_vehicles",
        std::string(_LC("TerrainEditor", "Vehicles")), m_vehicles.size());
    if (this->BeginToolWindow(title.c_str(), 12.6f, 38.f, /*from_right:*/false))
    {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(_LC("TerrainEditor", "Search"));
        ImGui::SameLine();
        ImGui::PushItemWidth(-1.f);
        ImGui::InputText("##search", m_vehicle_search, sizeof(m_vehicle_search));
        ImGui::PopItemWidth();

        const std::string categories[VEHICLES_COUNT] = {
            _LC("TerrainEditor", "All"), _LC("TerrainEditor", "Land vehicles"), _LC("TerrainEditor", "Trailers & loads"),
            _LC("TerrainEditor", "Aircraft"), _LC("TerrainEditor", "Boats"), _LC("TerrainEditor", "Trains"),
            _LC("TerrainEditor", "Machines") };
        const float right_edge = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvailWidth();
        for (int c = 0; c < VEHICLES_COUNT; c++)
        {
            const float width = ImGui::CalcTextSize(categories[c].c_str()).x + ImGui::GetStyle().FramePadding.x * 2.f;
            if (c > 0 && ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + width < right_edge)
                ImGui::SameLine();
            if (Toggle(categories[c].c_str(), m_vehicle_category == c))
            {
                m_vehicle_category = c;
            }
        }

        std::string search = m_vehicle_search;
        Ogre::StringUtil::toLowerCase(search);
        std::vector<CacheEntryPtr const*> shown;
        for (Vehicle const& vehicle : m_vehicles)
        {
            if (IsInCategory(vehicle.entry, m_vehicle_category) && vehicle.search_text.find(search) != std::string::npos)
            {
                shown.push_back(&vehicle.entry);
            }
        }

        // A scrolling grid; previews are loaded only for the rows in view
        const float width = ColumnWidth(COLUMNS) - ImGui::GetStyle().ScrollbarSize / COLUMNS;
        const float card_height = em * 6.f;
        const float row_height = card_height + em * 1.4f + ImGui::GetStyle().ItemSpacing.y;
        const int rows = (static_cast<int>(shown.size()) + COLUMNS - 1) / COLUMNS;
        ImGui::BeginChild("##vehicle_grid", ImVec2(0.f, row_height * ROWS), false);
        ImGuiListClipper clipper(rows, row_height);
        while (clipper.Step())
        {
            for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; row++)
            {
                for (int column = 0; column < COLUMNS; column++)
                {
                    const size_t index = static_cast<size_t>(row * COLUMNS + column);
                    if (index >= shown.size())
                        break;
                    if (column != 0)
                        ImGui::SameLine();
                    CacheEntryPtr const& entry = *shown[index];
                    ImGui::PushID(entry->number); // Several mods may have the same file name
                    const bool selected = (m_vehicle == entry) && !placer.vehicle_name.empty();
                    if (this->Card(entry->fname, entry->dname, m_thumbnails.GetPreview(entry->filecachename), selected, width, card_height))
                    {
                        m_vehicle = entry;
                        placer.vehicle_name = selected ? std::string() : GetTobjName(entry); // Again: put it away
                        const bool afloat = entry->driveable == BOAT && App::GetGameContext()->GetTerrain()->getWater() != nullptr;
                        placer.vehicle_type = afloat ? TObjSpecialObject::BOAT : TObjSpecialObject::TRUCK;
                    }
                    ImGui::PopID();
                }
            }
        }
        clipper.End();
        m_is_hovered |= ImGui::IsWindowHovered(ImGuiHoveredFlags_RootAndChildWindows);
        ImGui::EndChild();
    }
    this->EndWindow();
}

void TerrainEditorPanel::DrawVehicleWindow()
{
    TerrainObjectPlacer& placer = GetEditor()->GetPlacer();
    const std::string title = fmt::format("{}: {}###terrain_vehicle_placement",
        std::string(_LC("TerrainEditor", "Place")), placer.vehicle_name);
    if (this->BeginToolWindow(title.c_str(), 1.f, 19.f, /*from_right:*/true))
    {
        ImGui::Text("%s: %.0f", _LC("TerrainEditor", "Rotation"), placer.yaw);
        const ImVec2 third(ColumnWidth(3), 0.f);
        if (ImGui::Button("-15", third))
            placer.Rotate(-15.f);
        ImGui::SameLine();
        if (ImGui::Button("+15", third))
            placer.Rotate(15.f);
        ImGui::SameLine();
        if (ImGui::Button(_LC("TerrainEditor", "Random"), third))
            placer.yaw = Ogre::Math::RangeRandom(0.f, 360.f);
        ImGui::TextWrapped("%s", _LC("TerrainEditor", "The vehicle spawns here whenever the map is loaded (single player only)."));
    }
    this->EndWindow();
}

void TerrainEditorPanel::DrawVehicleOutline()
{
    TerrainEditor* editor = GetEditor();
    Ogre::Vector3 center;
    if (editor->GetMode() != TerrainEditorMode::VEHICLES || editor->GetPlacer().vehicle_name.empty() || !editor->GetCursor(center))
        return;

    // Size of a usual truck; the real one isn't known before spawning
    const float half_length = 4.f, half_width = 1.3f;
    const Ogre::Quaternion rotation(Ogre::Degree(editor->GetPlacer().yaw), Ogre::Vector3::UNIT_Y);
    Ogre::TerrainGroup* terrain_group = App::GetGameContext()->GetTerrain()->getGeometryManager()->getTerrainGroup();
    auto on_ground = [&](float forward, float side)
    {
        Ogre::Vector3 point = center + rotation * Ogre::Vector3(-forward, 0.f, side); // Vehicles face -X
        point.y = std::max(center.y, terrain_group->getHeightAtWorldPosition(point.x, 0.f, point.z)) + 0.2f;
        return point;
    };
    ImDrawList* drawlist = GetImDummyFullscreenWindow("RoR_TerrainVehicle");
    const ImU32 color = ImGui::GetColorU32(COLOR_SELECTION);
    const Ogre::Vector3 corners[4] = { on_ground(half_length, -half_width), on_ground(half_length, half_width),
                                       on_ground(-half_length, half_width), on_ground(-half_length, -half_width) };
    for (int i = 0; i < 4; i++)
    {
        DrawWorldLine(drawlist, corners[i], corners[(i + 1) % 4], color, 3.f);
    }
    const Ogre::Vector3 tip = on_ground(half_length + 2.5f, 0.f);
    DrawWorldLine(drawlist, corners[0], tip, color, 3.f);
    DrawWorldLine(drawlist, corners[1], tip, color, 3.f);
}

void TerrainEditorPanel::DrawSelectionBox()
{
    TerrainEditor* editor = GetEditor();
    if (editor->GetMode() != TerrainEditorMode::SELECT || !editor->HasSelection())
        return;
    const TerrainEditorBox bounds = editor->GetSelectionBox();
    if (!bounds.box.isFinite())
        return;

    ImDrawList* drawlist = GetImDummyFullscreenWindow("RoR_TerrainSelection");
    const Ogre::Vector3 min = bounds.box.getMinimum(), max = bounds.box.getMaximum();
    auto corner = [&](int i)
    {
        return bounds.transform * Ogre::Vector3((i & 1) ? max.x : min.x, (i & 2) ? max.y : min.y, (i & 4) ? max.z : min.z);
    };
    for (int i = 0; i < 8; i++)
    {
        for (int bit : {1, 2, 4})
        {
            if (!(i & bit))
            {
                DrawWorldLine(drawlist, corner(i), corner(i | bit), ImGui::GetColorU32(COLOR_SELECTION), 2.5f);
            }
        }
    }
}

/// Outline and centre line
static void DrawRoadPiece(ImDrawList* drawlist, std::vector<TerrainRoadBuilder::Segment> const& segments, ImU32 color, ImU32 fill)
{
    for (TerrainRoadBuilder::Segment const& segment : segments)
    {
        ImVec2 corners[4];
        if (ProjectToScreen(segment.start - segment.start_side, corners[0]) && ProjectToScreen(segment.end - segment.end_side, corners[1])
            && ProjectToScreen(segment.end + segment.end_side, corners[2]) && ProjectToScreen(segment.start + segment.start_side, corners[3]))
        {
            drawlist->AddConvexPolyFilled(corners, 4, fill);
            drawlist->AddLine(corners[0], corners[1], color, 2.f);
            drawlist->AddLine(corners[3], corners[2], color, 2.f);
        }
    }
}

void TerrainEditorPanel::DrawRoadHandles()
{
    TerrainEditor* editor = GetEditor();
    if (editor->GetMode() != TerrainEditorMode::ROADS)
        return;

    const ImU32 yellow = IM_COL32(255, 210, 60, 255);
    const ImU32 white = IM_COL32(255, 255, 255, 255);
    const ImU32 green = IM_COL32(110, 220, 110, 255);
    const ImU32 outline = IM_COL32(20, 20, 20, 220);
    TerrainRoadBuilder& builder = editor->GetRoadBuilder();
    ImDrawList* drawlist = GetImDummyFullscreenWindow("RoR_TerrainRoad");

    TerrainRoadBuilder::Preview const& preview = builder.GetPreview();
    DrawRoadPiece(drawlist, builder.GetHoveredPiece(), IM_COL32(255, 255, 255, 150), IM_COL32(255, 255, 255, 25));
    DrawRoadPiece(drawlist, builder.GetSelectedPiece(), yellow, IM_COL32(255, 210, 60, 70));
    if (!preview.is_possible)
        DrawRoadPiece(drawlist, preview.segments, IM_COL32(235, 70, 60, 255), IM_COL32(235, 70, 60, 80));
    else if (preview.snaps)
        DrawRoadPiece(drawlist, preview.segments, green, IM_COL32(110, 220, 110, 60));
    else
        DrawRoadPiece(drawlist, preview.segments, yellow, IM_COL32(255, 210, 60, 45));

    if (!preview.segments.empty())
    {
        std::string text = fmt::format("{} {:.0f} %", std::string(_LC("TerrainEditor", "Slope")), preview.slope * 100.f);
        if (preview.is_too_steep)
            text += std::string("\n") + _LC("TerrainEditor", "Too steep");
        else if (!preview.is_possible)
            text += std::string("\n") + _LC("TerrainEditor", "Not enough room");
        const ImVec2 pos(ImGui::GetIO().MousePos.x + ImGui::GetFontSize() * 2.f, ImGui::GetIO().MousePos.y);
        const ImVec2 size = ImGui::CalcTextSize(text.c_str());
        drawlist->AddRectFilled(ImVec2(pos.x - 6.f, pos.y - 4.f), ImVec2(pos.x + size.x + 6.f, pos.y + size.y + 4.f), IM_COL32(15, 15, 15, 230));
        drawlist->AddText(pos, preview.is_possible ? IM_COL32(230, 230, 230, 255) : IM_COL32(255, 130, 120, 255), text.c_str());
    }

    for (TerrainRoadBuilder::Handle const& handle : builder.GetHandles())
    {
        ImVec2 center;
        if (handle.point >= handle.road->getNumPoints() || !ProjectToScreen(handle.road->points[handle.point]->position, center))
            continue;

        const bool is_hovered = builder.IsHovered(handle);
        const float radius = (handle.is_end ? 9.f : 6.f) + (is_hovered ? 3.f : 0.f);
        drawlist->AddCircleFilled(center, radius + 2.f, outline, 24);
        drawlist->AddCircleFilled(center, radius, is_hovered ? white : yellow, 24);
        if (builder.IsActiveEnd(handle)) // Building goes on here
        {
            drawlist->AddCircle(center, radius + 5.f, yellow, 32, 2.5f);
        }
    }
}

void TerrainEditorPanel::DrawRoadWindow()
{
    TerrainEditor* editor = GetEditor();
    TerrainRoadBuilder& builder = editor->GetRoadBuilder();
    if (this->BeginToolWindow(_LC("TerrainEditor", "Road building"), 12.6f, 19.f, /*from_right:*/false))
    {
        const ImVec2 half(ColumnWidth(2), 0.f);
        if (Toggle(_LC("TerrainEditor", "Road"), editor->GetMode() == TerrainEditorMode::ROADS, half))
            editor->SetMode(TerrainEditorMode::ROADS);
        ImGui::SameLine();
        if (Toggle(_LC("TerrainEditor", "Rail"), editor->GetMode() == TerrainEditorMode::RAILS, half))
            editor->SetMode(TerrainEditorMode::RAILS);

        ProceduralObjectPtr road = builder.GetCurrentRoad();
        ImGui::Text("%s (%s %d)", _LC("TerrainEditor", "Type"), _LC("TerrainEditor", "points:"), road ? road->getNumPoints() : 0);
        TerrainRoadBuilder::Settings& settings = builder.settings;
        bool changed = false;
        const std::pair<RoadType, std::string> types[] = {
            {RoadType::ROAD_AUTOMATIC, _LC("TerrainEditor", "Automatic")}, {RoadType::ROAD_FLAT, _LC("TerrainEditor", "Flat")},
            {RoadType::ROAD_LEFT, _LC("TerrainEditor", "Border left")}, {RoadType::ROAD_RIGHT, _LC("TerrainEditor", "Border right")},
            {RoadType::ROAD_BOTH, _LC("TerrainEditor", "Both sides")}, {RoadType::ROAD_MONORAIL, _LC("TerrainEditor", "Monorail")},
            {RoadType::ROAD_BRIDGE, _LC("TerrainEditor", "Bridge")} };
        for (int i = 0; i < IM_ARRAYSIZE(types); i++)
        {
            if (i % 2 != 0)
                ImGui::SameLine();
            if (Toggle(types[i].second.c_str(), settings.type == types[i].first, half))
            {
                settings.type = types[i].first;
                changed = true;
            }
        }
        ImGui::SameLine();
        if (Toggle(_LC("TerrainEditor", "No pillars"), !settings.pillars, half))
        {
            settings.pillars = !settings.pillars;
            changed = true;
        }

        changed |= Slider(_LC("TerrainEditor", "Width"), "##width", settings.width, 2.f, 40.f, "%.0f m");
        settings.curve_radius = std::max(settings.curve_radius, settings.GetMinRadius());
        changed |= Slider(_LC("TerrainEditor", "Radius"), "##radius", settings.curve_radius, settings.GetMinRadius(), 100.f, "%.0f m");
        ImGui::Checkbox(_LC("TerrainEditor", "Limit the slope"), &builder.limit_slope);
        const float steepest = builder.GetSteepestSlope();
        if (road && road->getNumPoints() > 1)
        {
            ImGui::SameLine();
            ImGui::TextDisabled("(%s %.0f %%)", _LC("TerrainEditor", "now"), steepest * 100.f);
        }
        if (builder.limit_slope)
        {
            float percent = builder.max_slope * 100.f;
            Slider(_LC("TerrainEditor", "Maximum slope"), "##max_slope", percent, 2.f, 40.f, "%.0f %%");
            builder.max_slope = percent / 100.f;
            if (steepest > builder.max_slope + 0.005f && ImGui::Button(_LC("TerrainEditor", "Flatten this road"), ImVec2(-1.f, 0.f)))
                builder.FlattenCurrentRoad();
        }
        if (builder.HasSharpBends() && ImGui::Button(_LC("TerrainEditor", "Round all bends"), ImVec2(-1.f, 0.f)))
            builder.RoundCurrentRoad();
        changed |= ImGui::Checkbox(_LC("TerrainEditor", "Collision"), &settings.collision);
        const bool fit_now = ImGui::Checkbox(_LC("TerrainEditor", "Fit the ground to the road"), &builder.fit_ground) && builder.fit_ground;
        if (changed && road)
        {
            builder.ApplySettings();
        }
        if (fit_now)
        {
            builder.FitCurrentRoad();
        }

        const bool has_piece = !builder.GetSelectedPiece().empty();
        if (has_piece && ImGui::Button(_LC("TerrainEditor", "Delete piece"), half))
            builder.DeleteSelectedPiece();
        if (!has_piece && ImGui::Button(_LC("TerrainEditor", "Delete point"), half))
            builder.DeleteEndPoint();
        ImGui::SameLine();
        if (Toggle(_LC("TerrainEditor", "Done"), road != nullptr, half) && road)
            editor->RequestFinishRoad();
    }
    this->EndWindow();
}

void TerrainEditorPanel::DrawRailWindow()
{
    TerrainEditor* editor = GetEditor();
    TerrainObjectPlacer& placer = editor->GetPlacer();
    const float em = ImGui::GetFontSize();
    if (this->BeginToolWindow(_LC("TerrainEditor", "Rail kit"), 1.f, 20.f, /*from_right:*/true))
    {
        const std::pair<const char*, std::string> pieces[] = {
            {"rail1t10mstrt", _LC("TerrainEditor", "Straight 10 m")},
            {"rail1t150r10d", _LC("TerrainEditor", "Curve 150 m, 10")},
            {"rail1tPnt190r634dL", _LC("TerrainEditor", "Switch left")},
            {"rail1tPnt190r634dR", _LC("TerrainEditor", "Switch right")},
            {"railplatform1t10m", _LC("TerrainEditor", "Platform")},
            {"rail1t5mstrtbuffer", _LC("TerrainEditor", "Buffer stop")},
            {"rail1t1mstrt", _LC("TerrainEditor", "Straight 1 m")},
            {"rail1t5mstrt", _LC("TerrainEditor", "Straight 5 m")},
            {"rail1t50mstrt", _LC("TerrainEditor", "Straight 50 m")},
            {"rail1t100mstrt", _LC("TerrainEditor", "Straight 100 m")},
            {"rail1t75r10d", _LC("TerrainEditor", "Curve 75 m, 10")},
            {"rail1t75r45d", _LC("TerrainEditor", "Curve 75 m, 45")},
            {"rail1t150r45d", _LC("TerrainEditor", "Curve 150 m, 45")},
            {"rail1t500r10d", _LC("TerrainEditor", "Curve 500 m, 10")} };

        ImGui::BeginChild("pieces", ImVec2(0.f, em * 18.f));
        const float width = ColumnWidth(2);
        const bool rails_active = editor->GetMode() == TerrainEditorMode::RAILS;
        for (int i = 0; i < IM_ARRAYSIZE(pieces); i++)
        {
            if (i % 2 != 0)
                ImGui::SameLine();
            const std::string name = pieces[i].first;
            Ogre::TexturePtr preview;
            if (ImGui::IsRectVisible(ImVec2(width, em * 6.f)))
                preview = m_thumbnails.Get(name);
            if (this->Card(name, pieces[i].second, preview, rails_active && placer.rail_name == name, width, em * 4.5f))
            {
                placer.rail_name = name;
                editor->SetMode(TerrainEditorMode::RAILS);
            }
        }
        ImGui::EndChild();

        ImGui::TextColored(COLOR_GOOD, "%s", _LC("TerrainEditor", "Snaps to the end of a track"));
        Slider(_LC("TerrainEditor", "Rotation of a free piece"), "##rail_yaw", placer.yaw, 0.f, 360.f, "%.0f");
        const ImVec2 half(ColumnWidth(2), 0.f);
        if (ImGui::Button(_LC("TerrainEditor", "Mirror"), half))
            placer.MirrorRail();
        ImGui::SameLine();
        if (ImGui::Button(_LC("TerrainEditor", "Remove last piece"), half))
            placer.RemoveLast();
    }
    this->EndWindow();
}

void TerrainEditorPanel::DrawTreeWindow()
{
    TerrainTreePainter& painter = GetEditor()->GetTreePainter();
    const float em = ImGui::GetFontSize();
    if (this->BeginToolWindow(_LC("TerrainEditor", "Brush: trees"), 1.f, 20.f, /*from_right:*/true))
    {
        const ImVec2 half(ColumnWidth(2), 0.f);
        if (Toggle(_LC("TerrainEditor", "Plant"), !painter.erase, half))
            painter.erase = false;
        ImGui::SameLine();
        if (Toggle(_LC("TerrainEditor", "Remove"), painter.erase, half))
            painter.erase = true;

        if (App::gfx_vegetation_mode->getEnum<GfxVegetation>() == GfxVegetation::NONE)
        {
            ImGui::TextWrapped("%s", _LC("TerrainEditor", "Vegetation is switched off in the settings, trees are invisible."));
        }
        ImGui::TextUnformatted(_LC("TerrainEditor", "Species (several possible)"));
        std::vector<TerrainTreePainter::TreeType>& types = painter.GetTreeTypes();
        const float row_height = em * 5.4f + ImGui::GetStyle().ItemSpacing.y; // See `Card()`
        ImGui::BeginChild("##species", ImVec2(0.f, row_height * 3.f + ImGui::GetTextLineHeightWithSpacing()));
        const float width = ColumnWidth(3);
        for (const bool bushes : {false, true})
        {
            int column = 0;
            for (TerrainTreePainter::TreeType& type : types)
            {
                if (type.is_bush != bushes)
                    continue;

                if (column == 0)
                    ImGui::TextDisabled("%s", bushes ? _LC("TerrainEditor", "Bushes") : _LC("TerrainEditor", "Trees"));
                else if (column % 3 != 0)
                    ImGui::SameLine();
                column++;

                Ogre::TexturePtr preview;
                if (ImGui::IsRectVisible(ImVec2(width, em * 5.4f)))
                    preview = m_thumbnails.GetMesh(type.mesh);
                if (this->Card(type.mesh, type.name, preview, type.selected, width, em * 4.f))
                    type.selected = !type.selected;
            }
        }
        ImGui::EndChild();

        this->DrawBrushSettings(nullptr);
        Slider(_LC("TerrainEditor", "Density"), "##density", painter.density, 0.1f, 10.f, "%.1f / 100 m2", 2.f);
        ImGui::TextUnformatted(_LC("TerrainEditor", "Scale from - to"));
        ImGui::PushItemWidth(-1.f);
        ImGui::DragFloatRange2("##scale", &painter.scale_min, &painter.scale_max, 0.01f, 0.2f, 3.f, "%.2f", "%.2f");
        ImGui::PopItemWidth();
        Slider(_LC("TerrainEditor", "Only up to a slope of"), "##slope", painter.max_slope, 5.f, 80.f, "%.0f");
        ImGui::Checkbox(_LC("TerrainEditor", "Rotate randomly"), &painter.random_yaw);
        ImGui::Checkbox(_LC("TerrainEditor", "Not on roads"), &painter.avoid_roads);
        ImGui::Checkbox(_LC("TerrainEditor", "Not under water"), &painter.avoid_water);
        ImGui::Checkbox(_LC("TerrainEditor", "Trunk collision (where the map has it)"), &painter.trunk_collision);
        ImGui::TextColored(COLOR_GOOD, "%s", _LC("TerrainEditor", "Height always follows the ground"));
    }
    this->EndWindow();
}

void TerrainEditorPanel::DrawSelectWindow()
{
    TerrainEditor* editor = GetEditor();
    const float em = ImGui::GetFontSize();
    ImGui::SetNextWindowPos(ImVec2(ImGui::GetIO().DisplaySize.x - em * 20.f, em * 3.3f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSizeConstraints(ImVec2(em * 19.f, 0.f), ImVec2(em * 19.f, ImGui::GetIO().DisplaySize.y));
    ImGui::Begin(_LC("TerrainEditor", "Select objects"), nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse);
    ImGui::TextWrapped("%s", _LC("TerrainEditor", "Left mouse: select an object, vehicle or tree"));
    ImGui::TextWrapped("%s", _LC("TerrainEditor", "Drag the arrows or the square to move it, a ring to rotate it (Shift: steps)"));
    if (editor->HasSelection())
    {
        ImGui::Text("%s: %s", _LC("TerrainEditor", "Selected"), editor->GetSelectionName().c_str());
        if (ImGui::Button(_LC("TerrainEditor", "Delete")))
        {
            editor->DeleteSelection();
        }
    }
    this->EndWindow();
}

void TerrainEditorPanel::DrawMapWindow()
{
    TerrainEditor* editor = GetEditor();
    TerrainEditHistory& history = editor->GetHistory();
    const float em = ImGui::GetFontSize();
    const ImVec2 screen = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowPos(ImVec2(screen.x - em * 0.85f, screen.y - em * 4.f), ImGuiCond_FirstUseEver, ImVec2(1.f, 1.f));
    ImGui::SetNextWindowSizeConstraints(ImVec2(em * 19.f, 0.f), ImVec2(em * 19.f, screen.y));
    ImGui::Begin(_LC("TerrainEditor", "Map"), nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse);

    const int unsaved = history.GetUnsavedCount();
    if (unsaved > 0)
        ImGui::TextColored(COLOR_UNSAVED, "* %d %s", unsaved, _LC("TerrainEditor", "unsaved changes"));
    else
        ImGui::TextDisabled("%s", _LC("TerrainEditor", "No unsaved changes"));

    const ImVec2 half(ColumnWidth(2), 0.f);
    if (ImGui::Button(_LC("TerrainEditor", "Undo"), half) && history.CanUndo())
        editor->RequestUndo();
    ImGui::SameLine();
    if (ImGui::Button(_LC("TerrainEditor", "Redo"), half) && history.CanRedo())
        editor->RequestRedo();
    if (Toggle(_LC("TerrainEditor", "Save map ..."), true, ImVec2(-1.f, 0.f)))
    {
        this->OpenSaveDialog(/*save_as:*/false);
    }
    this->EndWindow();
}

// --------------------------------
// The 'Map' menu and its dialogs

static std::string GetMapName()
{
    TerrainEditor* editor = GetEditor();
    return editor->GetProjectName().empty() ? App::GetGameContext()->GetTerrain()->getTerrainName() : editor->GetProjectName();
}

static std::string FormatSize(size_t bytes)
{
    const float megabytes = bytes / (1024.f * 1024.f);
    return megabytes < 10.f ? fmt::format("{:.1f} MB", megabytes) : fmt::format("{:.0f} MB", megabytes);
}

/// The part of a path which tells the user something: 'projects\my_map'
static std::string GetShortPath(std::string const& path)
{
    const std::string user_dir = App::sys_user_dir->getStr();
    return (path.compare(0, user_dir.size(), user_dir) == 0 && path.size() > user_dir.size() + 1) ? path.substr(user_dir.size() + 1) : path;
}

static bool MenuItem(const char* label)
{
    const float width = ImGui::GetFontSize() * 18.f;
    ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.f, 0.5f));
    const bool clicked = ImGui::Button(label, ImVec2(width, 0.f));
    ImGui::PopStyleVar();
    return clicked;
}

bool TerrainEditorPanel::DrawMapMenu()
{
    TerrainEditor* editor = GetEditor();
    ImGui::TextUnformatted(GetMapName().c_str());
    const int unsaved = editor->GetHistory().GetUnsavedCount();
    if (unsaved > 0)
        ImGui::TextColored(COLOR_UNSAVED, "* %d %s", unsaved, _LC("TerrainEditor", "unsaved changes"));
    else
        ImGui::TextDisabled("%s", _LC("TerrainEditor", "No unsaved changes"));
    ImGui::Separator();

    if (MenuItem(_LC("TerrainEditor", "New flat map")))
    {
        this->RequestNewMap();
        return true;
    }
    DrawGCheckbox(App::sim_editor_pbr_ground, _LC("TerrainEditor", "New maps with PBR ground"));
    if (ImGui::IsItemHovered())
    {
        ImGui::SetTooltip("%s", _LC("TerrainEditor", "Ground with depth, roughness and wet spots. Needs a bit more graphics power.\nMaps made before keep their ground."));
    }
    if (MenuItem(_LC("TerrainEditor", "Load map ...")))
    {
        this->OpenLoadDialog();
        return true;
    }
    int shown = 0;
    for (std::string const& filename : TerrainEditor::GetRecentTerrains())
    {
        CacheEntryPtr entry = App::GetCacheSystem()->FindEntryByFilename(LT_Terrain, /*partial:*/false, filename);
        if (!entry || entry == editor->GetSavedEntry() || shown == 5)
            continue;

        if (shown++ == 0)
            ImGui::TextDisabled("%s", _LC("TerrainEditor", "Last used"));
        ImGui::PushID(entry->number);
        const bool clicked = MenuItem(("  " + entry->dname).c_str());
        ImGui::PopID();
        if (clicked)
        {
            if (editor->GetHistory().HasUnsavedChanges())
                this->OpenLoadDialog(entry); // Asks what to do with the changes
            else
                this->LoadTerrain(entry, /*save_first:*/false);
            return true;
        }
    }
    ImGui::Separator();

    if (MenuItem(_LC("TerrainEditor", "Save")))
    {
        this->Save();
        return true;
    }
    if (MenuItem(_LC("TerrainEditor", "Save as ...")))
    {
        this->OpenSaveDialog(/*save_as:*/true);
        return true;
    }
    if (MenuItem(_LC("TerrainEditor", "Export as ZIP ...")))
    {
        this->OpenExportDialog();
        return true;
    }
    ImGui::Separator();

    if (!editor->IsReadOnly() && MenuItem(_LC("TerrainEditor", "Open the map's folder")))
    {
        OpenUrlInDefaultBrowser(editor->GetSavedEntry()->resource_bundle_path);
        return true;
    }
    if (MenuItem(_LC("TerrainEditor", "Leave the editor")))
    {
        App::GetGameContext()->PushMessage(Message(MSG_EDI_LEAVE_TERRN_EDITOR_REQUESTED));
        return true;
    }
    return false;
}

void TerrainEditorPanel::Save()
{
    if (GetEditor()->IsReadOnly())
        this->OpenSaveDialog(/*save_as:*/false);
    else
        App::GetGameContext()->PushMessage(Message(MSG_EDI_SAVE_TERRN_CHANGES_REQUESTED));
}

void TerrainEditorPanel::OpenSaveDialog(bool save_as)
{
    const bool needs_name = save_as || GetEditor()->IsReadOnly();
    snprintf(m_project_name, sizeof(m_project_name), "%s%s", GetMapName().c_str(), needs_name ? " (edited)" : "");
    m_dialog = save_as ? Dialog::SAVE_AS : Dialog::SAVE;
}

void TerrainEditorPanel::OpenLoadDialog(CacheEntryPtr const& selected)
{
    this->RefreshTerrainList();
    m_selected_terrain = selected;
    m_dialog = Dialog::LOAD;
}

void TerrainEditorPanel::OpenExportDialog()
{
    try
    {
        m_package = GetEditor()->CollectPackage();
    }
    catch (...) // An unreadable file
    {
        RoR::HandleGenericException("Collecting the content of the map", HANDLEGENERICEXCEPTION_CONSOLE);
        return;
    }
    m_export = TerrainExportRequest();
    std::fill(std::begin(m_export.parts), std::end(m_export.parts), true);
    snprintf(m_zip_name, sizeof(m_zip_name), "%s.zip", SanitizeProjectName(GetMapName()).c_str());
    m_dialog = Dialog::EXPORT;
}

void TerrainEditorPanel::RequestNewMap()
{
    if (GetEditor()->GetHistory().HasUnsavedChanges())
        m_dialog = Dialog::NEW;
    else
        this->CreateNewMap(/*save_first:*/false);
}

/// The following messages are only processed if the map could be saved
static void LeaveTerrain(bool save_first)
{
    GameContext* game = App::GetGameContext();
    if (save_first)
    {
        game->PushMessage(Message(MSG_EDI_SAVE_TERRN_CHANGES_REQUESTED));
        game->ChainMessage(Message(MSG_SIM_UNLOAD_TERRN_REQUESTED));
    }
    else
    {
        game->PushMessage(Message(MSG_SIM_UNLOAD_TERRN_REQUESTED));
    }
}

void TerrainEditorPanel::CreateNewMap(bool save_first)
{
    LeaveTerrain(save_first);
    App::GetGameContext()->ChainMessage(Message(MSG_EDI_NEW_FLAT_MAP_REQUESTED));
}

void TerrainEditorPanel::LoadTerrain(CacheEntryPtr entry, bool save_first)
{
    LeaveTerrain(save_first);
    if (!entry->resource_group.empty()) // The files may have changed since they were loaded
    {
        App::GetGameContext()->ChainMessage(Message(MSG_EDI_RELOAD_BUNDLE_REQUESTED, new CacheEntryPtr(entry)));
    }
    App::GetGameContext()->ChainMessage(Message(MSG_SIM_LOAD_TERRN_REQUESTED, App::GetCacheSystem()->GetQualifiedFilename(entry)));
    App::GetGameContext()->ChainMessage(Message(MSG_EDI_ENTER_TERRN_EDITOR_REQUESTED));
}

bool TerrainEditorPanel::BeginDialog(const char* title, float width_em)
{
    const float em = ImGui::GetFontSize();
    const ImVec2 screen = ImGui::GetIO().DisplaySize;
    GetImDummyFullscreenWindow("RoR_TerrainSaveDim")->AddRectFilled(ImVec2(0.f, 0.f), screen, IM_COL32(0, 0, 0, 115));

    ImGui::SetNextWindowPos(ImVec2(screen.x * 0.5f, screen.y * 0.45f), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSizeConstraints(ImVec2(em * width_em, 0.f), ImVec2(em * width_em, screen.y));
    ImGui::SetNextWindowFocus();
    bool open = true;
    ImGui::Begin(title, &open, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse);
    return open;
}

/// Moves the cursor so that buttons of this width end at the right edge
static void AlignRight(float width)
{
    ImGui::SameLine(ImGui::GetWindowWidth() - width - ImGui::GetStyle().WindowPadding.x);
}

void TerrainEditorPanel::DrawSaveDialog()
{
    TerrainEditor* editor = GetEditor();
    const float em = ImGui::GetFontSize();
    const bool save_as = m_dialog == Dialog::SAVE_AS;
    const bool open = this->BeginDialog(save_as ? _LC("TerrainEditor", "Save map as") : _LC("TerrainEditor", "Save map"), 42.f);

    const bool needs_name = save_as || editor->IsReadOnly();
    ImGui::PushStyleColor(ImGuiCol_Text, COLOR_UNSAVED);
    if (save_as)
        ImGui::TextWrapped("%s", _LC("TerrainEditor", "A new project is made from this map. You go on working on the new one, the old one stays as it was last saved."));
    else if (needs_name)
        ImGui::TextWrapped("%s", _LC("TerrainEditor", "This map is a ZIP file and stays unchanged. Your changes are saved as a project of their own."));
    else
        ImGui::TextWrapped("%s", _LC("TerrainEditor", "The files of this project will be updated."));
    ImGui::PopStyleColor();

    if (needs_name)
    {
        ImGui::TextUnformatted(_LC("TerrainEditor", "Name of the map"));
        ImGui::PushItemWidth(-1.f);
        ImGui::InputText("##project_name", m_project_name, sizeof(m_project_name));
        ImGui::PopItemWidth();
    }
    else
    {
        ImGui::TextDisabled("%s", GetShortPath(editor->GetSavedEntry()->resource_bundle_path).c_str());
    }

    ImGui::Spacing();
    ImGui::TextUnformatted(_LC("TerrainEditor", "Will be written"));
    const std::string changed = _LC("TerrainEditor", "changed");
    const std::string unchanged = _LC("TerrainEditor", "unchanged");
    ImGui::Columns(2, "written", false);
    ImGui::BulletText("%s", _LC("TerrainEditor", "Terrain heights"));
    ImGui::NextColumn();
    ImGui::TextDisabled("%s", editor->GetSculptor().HasUnsavedHeights() ? changed.c_str() : unchanged.c_str());
    ImGui::NextColumn();
    ImGui::BulletText("%s", _LC("TerrainEditor", "Texture layers (blend maps)"));
    ImGui::NextColumn();
    ImGui::TextDisabled("%s", !editor->GetPainter().GetUnsavedMaps().empty() ? changed.c_str() : unchanged.c_str());
    ImGui::NextColumn();
    ImGui::BulletText("%s", _LC("TerrainEditor", "Objects, vehicles, rails, trees and roads (.tobj)"));
    ImGui::NextColumn();
    ImGui::TextDisabled("%d %s", editor->GetHistory().GetUnsavedCount(), _LC("TerrainEditor", "steps in total"));
    ImGui::Columns(1);
    ImGui::Spacing();

    if (ImGui::Button(_LC("TerrainEditor", "Discard changes")))
    {
        editor->RequestRevert();
        m_dialog = Dialog::NONE;
    }
    AlignRight(em * 13.f + ImGui::GetStyle().ItemSpacing.x);
    if (ImGui::Button(_LC("TerrainEditor", "Cancel"), ImVec2(em * 6.f, 0.f)) || !open)
    {
        m_dialog = Dialog::NONE;
    }
    ImGui::SameLine();
    const bool has_name = !needs_name || m_project_name[0] != '\0';
    if (Toggle(_LC("TerrainEditor", "Save"), has_name, ImVec2(em * 7.f, 0.f)) && has_name)
    {
        if (save_as)
            editor->RequestSaveAs(SanitizeProjectName(m_project_name));
        else
            editor->SetNewProjectName(SanitizeProjectName(m_project_name));
        App::GetGameContext()->PushMessage(Message(MSG_EDI_SAVE_TERRN_CHANGES_REQUESTED));
        m_dialog = Dialog::NONE;
    }
    this->EndWindow();
}

void TerrainEditorPanel::DrawNewDialog()
{
    const float em = ImGui::GetFontSize();
    const bool open = this->BeginDialog(_LC("TerrainEditor", "New flat map"), 36.f);
    ImGui::TextColored(COLOR_UNSAVED, "%s: %d %s", GetMapName().c_str(), GetEditor()->GetHistory().GetUnsavedCount(), _LC("TerrainEditor", "unsaved changes"));
    ImGui::Spacing();
    if (ImGui::Button(_LC("TerrainEditor", "Cancel"), ImVec2(em * 6.f, 0.f)) || !open)
    {
        m_dialog = Dialog::NONE;
    }
    AlignRight(em * 22.f + ImGui::GetStyle().ItemSpacing.x);
    if (ImGui::Button(_LC("TerrainEditor", "Go on without saving"), ImVec2(em * 11.f, 0.f)))
    {
        this->CreateNewMap(/*save_first:*/false);
        m_dialog = Dialog::NONE;
    }
    ImGui::SameLine();
    if (Toggle(_LC("TerrainEditor", "Save and go on"), true, ImVec2(em * 11.f, 0.f)))
    {
        this->CreateNewMap(/*save_first:*/true);
        m_dialog = Dialog::NONE;
    }
    this->EndWindow();
}

void TerrainEditorPanel::RefreshTerrainList()
{
    m_terrains.clear();
    CacheQuery query;
    query.cqy_filter_type = LT_Terrain;
    App::GetCacheSystem()->Query(query);
    for (CacheQueryResult const& result : query.cqy_results)
    {
        CacheEntryPtr const& entry = result.cqr_entry;
        TerrainItem item;
        item.entry = entry;
        item.is_project = entry->resource_bundle_type == "FileSystem";
        item.file = item.is_project ? PathCombine(GetShortPath(entry->resource_bundle_path), entry->fname)
            : GetShortPath(entry->resource_bundle_path) + ", " + entry->fname;
        item.search_text = entry->dname + " " + item.file;
        Ogre::StringUtil::toLowerCase(item.search_text);
        item.time = entry->filetime;
        if (item.is_project)
        {
            // Saving mostly changes the other files. The cache doesn't know the time of a new project at all
            std::error_code error;
            for (auto const& file : std::filesystem::directory_iterator(std::filesystem::u8path(entry->resource_bundle_path), error))
            {
                const std::string extension = file.path().extension().string();
                if (extension == ".terrn2" || extension == ".tobj" || extension == ".otc")
                {
                    const auto utf8 = file.path().u8string();
                    item.time = std::max(item.time, GetFileLastModifiedTime(std::string(utf8.begin(), utf8.end())));
                }
            }
        }
        m_terrains.push_back(item);
    }
    std::sort(m_terrains.begin(), m_terrains.end(), [](TerrainItem const& a, TerrainItem const& b) { return a.time > b.time; });
}

void TerrainEditorPanel::DrawLoadDialog()
{
    TerrainEditor* editor = GetEditor();
    const float em = ImGui::GetFontSize();
    const bool open = this->BeginDialog(_LC("TerrainEditor", "Load map"), 56.f);

    const int num_projects = static_cast<int>(std::count_if(m_terrains.begin(), m_terrains.end(), [](TerrainItem const& t) { return t.is_project; }));
    const int num_all = static_cast<int>(m_terrains.size());
    const std::pair<std::string, int> filters[TERRAINS_COUNT] = {
        {_LC("TerrainEditor", "Projects"), num_projects}, {_LC("TerrainEditor", "ZIP maps"), num_all - num_projects}, {_LC("TerrainEditor", "All"), num_all} };
    for (int i = 0; i < TERRAINS_COUNT; i++)
    {
        if (Toggle(fmt::format("{} {}###filter{}", filters[i].first, filters[i].second, i).c_str(), m_terrain_filter == i))
        {
            m_terrain_filter = i;
        }
        ImGui::SameLine();
    }
    ImGui::TextUnformatted(_LC("TerrainEditor", "Search"));
    ImGui::SameLine();
    ImGui::PushItemWidth(-1.f);
    ImGui::InputText("##search_terrain", m_terrain_search, sizeof(m_terrain_search));
    ImGui::PopItemWidth();

    std::string search = m_terrain_search;
    Ogre::StringUtil::toLowerCase(search);
    std::vector<TerrainItem const*> shown;
    for (TerrainItem const& item : m_terrains)
    {
        const bool fits = m_terrain_filter == TERRAINS_ALL || item.is_project == (m_terrain_filter == TERRAINS_PROJECTS);
        if (fits && item.search_text.find(search) != std::string::npos)
        {
            shown.push_back(&item);
        }
    }

    CacheEntryPtr chosen; // Double click
    const float row_height = em * 3.4f;
    const float row_step = row_height + ImGui::GetStyle().ItemSpacing.y;
    ImGui::BeginChild("##terrains", ImVec2(0.f, std::min(row_step * 7.f, ImGui::GetIO().DisplaySize.y * 0.55f)));
    const float width = ImGui::GetContentRegionAvailWidth();
    ImGuiListClipper clipper(static_cast<int>(shown.size()), row_step);
    while (clipper.Step())
    {
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; i++)
        {
            TerrainItem const& item = *shown[i];
            ImGui::PushID(item.entry->number);
            const ImVec2 pos = ImGui::GetCursorScreenPos();
            if (ImGui::InvisibleButton("##row", ImVec2(width, row_height)))
            {
                m_selected_terrain = item.entry;
            }
            const bool hovered = ImGui::IsItemHovered();
            if (hovered && ImGui::IsMouseDoubleClicked(0))
            {
                chosen = item.entry;
            }
            ImGui::PopID();

            const bool selected = item.entry == m_selected_terrain;
            const ImVec2 max(pos.x + width, pos.y + row_height);
            ImDrawList* drawlist = ImGui::GetWindowDrawList();
            drawlist->AddRectFilled(pos, max, selected ? IM_COL32(27, 76, 112, 255) : (hovered ? IM_COL32(45, 45, 45, 255) : IM_COL32(28, 28, 28, 255)));
            drawlist->AddRect(pos, max, selected ? ImGui::GetColorU32(COLOR_SELECTION) : IM_COL32(51, 51, 51, 255));

            const ImVec2 image_min(pos.x + 4.f, pos.y + 4.f);
            const ImVec2 image_max(pos.x + em * 5.4f, max.y - 4.f);
            drawlist->AddRectFilled(image_min, image_max, IM_COL32(64, 69, 76, 255));
            if (Ogre::TexturePtr preview = m_thumbnails.GetPreview(item.entry->filecachename))
            {
                const float scale = std::min((image_max.x - image_min.x) / preview->getWidth(), (image_max.y - image_min.y) / preview->getHeight());
                const ImVec2 size(preview->getWidth() * scale, preview->getHeight() * scale);
                const ImVec2 min((image_min.x + image_max.x - size.x) * 0.5f, (image_min.y + image_max.y - size.y) * 0.5f);
                drawlist->AddImage(reinterpret_cast<ImTextureID>(preview->getHandle()), min, ImVec2(min.x + size.x, min.y + size.y));
            }

            const ImU32 text_color = ImGui::GetColorU32(ImGuiCol_Text);
            const ImU32 weak_color = selected ? IM_COL32(213, 230, 243, 255) : ImGui::GetColorU32(ImGuiCol_TextDisabled);
            const float text_x = image_max.x + em * 0.8f;
            const float type_x = max.x - em * 17.f;
            drawlist->PushClipRect(ImVec2(text_x, pos.y), ImVec2(type_x - em * 0.5f, max.y), true);
            drawlist->AddText(ImVec2(text_x, pos.y + em * 0.5f), text_color, item.entry->dname.c_str());
            drawlist->AddText(ImVec2(text_x, pos.y + em * 1.8f), weak_color, item.file.c_str());
            drawlist->PopClipRect();
            drawlist->AddText(ImVec2(type_x, pos.y + em * 1.1f), text_color,
                item.is_project ? _LC("TerrainEditor", "Project") : _LC("TerrainEditor", "ZIP, read only"));
            char time_text[40] = "";
            if (std::tm const* local = std::localtime(&item.time))
            {
                std::strftime(time_text, sizeof(time_text), "%Y-%m-%d %H:%M", local);
            }
            drawlist->AddText(ImVec2(max.x - em * 8.5f, pos.y + em * 1.1f), text_color, time_text);
        }
    }
    clipper.End();
    ImGui::EndChild();

    ImGui::TextDisabled("%s", _LC("TerrainEditor", "A ZIP map stays unchanged. Saving it for the first time makes a project of its own."));
    const bool has_changes = editor->GetHistory().HasUnsavedChanges();
    if (has_changes)
    {
        ImGui::TextColored(COLOR_UNSAVED, "%s: %d %s", GetMapName().c_str(), editor->GetHistory().GetUnsavedCount(), _LC("TerrainEditor", "unsaved changes"));
    }
    ImGui::Spacing();

    if (ImGui::Button(_LC("TerrainEditor", "Cancel"), ImVec2(em * 6.f, 0.f)) || !open)
    {
        m_dialog = Dialog::NONE;
    }
    const bool can_load = m_selected_terrain != nullptr;
    const ImVec2 button(em * 11.f, 0.f);
    if (has_changes)
    {
        AlignRight(button.x * 2.f + ImGui::GetStyle().ItemSpacing.x);
        if (ImGui::Button(_LC("TerrainEditor", "Load without saving"), button) && can_load)
        {
            this->LoadTerrain(m_selected_terrain, /*save_first:*/false);
            m_dialog = Dialog::NONE;
        }
        ImGui::SameLine();
        if (Toggle(_LC("TerrainEditor", "Save and load"), can_load, button) && can_load)
        {
            this->LoadTerrain(m_selected_terrain, /*save_first:*/true);
            m_dialog = Dialog::NONE;
        }
    }
    else
    {
        AlignRight(button.x);
        if ((Toggle(_LC("TerrainEditor", "Load"), can_load, button) && can_load) || chosen)
        {
            this->LoadTerrain(chosen ? chosen : m_selected_terrain, /*save_first:*/false);
            m_dialog = Dialog::NONE;
        }
    }
    this->EndWindow();
}

void TerrainEditorPanel::DrawExportDialog()
{
    TerrainEditor* editor = GetEditor();
    const float em = ImGui::GetFontSize();
    const bool open = this->BeginDialog(_LC("TerrainEditor", "Export map as ZIP"), 58.f);

    ImGui::TextUnformatted(_LC("TerrainEditor", "File name"));
    ImGui::PushItemWidth(-1.f);
    ImGui::InputText("##zip_name", m_zip_name, sizeof(m_zip_name));
    ImGui::PopItemWidth();
    std::string filename = SanitizeProjectName(m_zip_name);
    std::string lower = filename;
    Ogre::StringUtil::toLowerCase(lower);
    if (!filename.empty() && !Ogre::StringUtil::endsWith(lower, ".zip"))
    {
        filename += ".zip";
    }
    const bool has_name = !filename.empty() && lower != ".zip";
    const std::string zip_path = PathCombine(PathCombine(App::sys_user_dir->getStr(), "mods"), filename);
    ImGui::TextDisabled("%s", zip_path.c_str());
    if (has_name && FileExists(zip_path))
    {
        ImGui::TextColored(COLOR_UNSAVED, "%s", _LC("TerrainEditor", "This file exists and will be replaced."));
    }
    ImGui::Spacing();

    const float side_width = em * 18.f;
    ImGui::BeginChild("##parts", ImVec2(ImGui::GetContentRegionAvailWidth() - side_width - em, em * 21.f));
    ImGui::TextUnformatted(_LC("TerrainEditor", "Will be packed (only what the map uses)"));
    const auto count_text = [this](TerrainPackagePart part, const char* format)
    {
        return fmt::format(fmt::runtime(format), m_package.num_items[part]);
    };
    const std::pair<std::string, std::string> parts[PACKAGE_PARTS_COUNT] = {
        {_LC("TerrainEditor", "Map files"), _LC("TerrainEditor", "Everything in the map's folder; always included")},
        {_LC("TerrainEditor", "Ground textures"), _LC("TerrainEditor", "From the map's folder")},
        {_LC("TerrainEditor", "Own objects"), count_text(PACKAGE_OBJECTS, _LC("TerrainEditor", "{} objects with models, materials and textures"))},
        {_LC("TerrainEditor", "Own trees and bushes"), count_text(PACKAGE_PLANTS, _LC("TerrainEditor", "{} species which stand on the map"))},
        {_LC("TerrainEditor", "Vehicles and other mods"), count_text(PACKAGE_MODS, _LC("TerrainEditor", "{} mods; without them, every player needs to have them"))} };
    size_t total_size = 0;
    size_t total_files = 0;
    const float part_width = ImGui::GetContentRegionAvailWidth();
    for (int i = 0; i < PACKAGE_PARTS_COUNT; i++)
    {
        ImGui::PushID(i);
        const ImVec2 pos = ImGui::GetCursorScreenPos();
        const float height = em * 3.1f;
        ImGui::GetWindowDrawList()->AddRectFilled(pos, ImVec2(pos.x + part_width, pos.y + height), IM_COL32(28, 28, 28, 255));
        ImGui::SetCursorScreenPos(ImVec2(pos.x + em * 0.6f, pos.y + em * 0.4f));
        bool enabled = m_export.parts[i];
        if (ImGui::Checkbox(parts[i].first.c_str(), &enabled) && i != PACKAGE_MAP)
        {
            m_export.parts[i] = enabled;
        }
        ImGui::SetCursorScreenPos(ImVec2(pos.x + em * 2.6f, pos.y + em * 1.7f));
        ImGui::TextDisabled("%s", parts[i].second.c_str());
        const std::string files = fmt::format("{} {}", m_package.files[i].size(), std::string(_LC("TerrainEditor", "files")));
        const std::string size = FormatSize(m_package.GetSize(i));
        ImGui::SetCursorScreenPos(ImVec2(pos.x + part_width - em * 11.f, pos.y + em * 0.5f));
        ImGui::TextUnformatted(files.c_str());
        ImGui::SetCursorScreenPos(ImVec2(pos.x + part_width - em * 0.6f - ImGui::CalcTextSize(size.c_str()).x, pos.y + em * 0.5f));
        ImGui::TextUnformatted(size.c_str());
        ImGui::SetCursorScreenPos(ImVec2(pos.x, pos.y + height + ImGui::GetStyle().ItemSpacing.y));
        if (m_export.parts[i])
        {
            total_size += m_package.GetSize(i);
            total_files += m_package.files[i].size();
        }
        ImGui::PopID();
    }
    ImGui::TextDisabled("%s: %d %s", _LC("TerrainEditor", "Comes with the game, not packed"), m_package.num_standard_files, _LC("TerrainEditor", "files"));
    ImGui::EndChild();

    ImGui::SameLine(0.f, em);
    ImGui::BeginChild("##summary", ImVec2(side_width, em * 21.f));
    ImGui::TextDisabled("%s", _LC("TerrainEditor", "Size before packing"));
    ImGui::Text("%s, %d %s", FormatSize(total_size).c_str(), static_cast<int>(total_files), _LC("TerrainEditor", "files"));
    ImGui::Spacing();
    if (m_package.problems.empty())
    {
        ImGui::TextColored(COLOR_GOOD, "%s", _LC("TerrainEditor", "Nothing is missing"));
    }
    else
    {
        ImGui::TextColored(COLOR_UNSAVED, "%s: %d", _LC("TerrainEditor", "Problems"), static_cast<int>(m_package.problems.size()));
        ImGui::BeginChild("##problems", ImVec2(0.f, em * 8.f), /*border:*/true);
        for (size_t i = 0; i < m_package.problems.size(); i++)
        {
            TerrainPackage::Problem const& problem = m_package.problems[i];
            ImGui::PushID(static_cast<int>(i));
            ImGui::TextWrapped("%s", problem.text.c_str());
            if (!problem.instance_name.empty() && ImGui::SmallButton(_LC("TerrainEditor", "Show on the map")))
            {
                editor->ShowObject(problem.instance_name);
                m_dialog = Dialog::NONE;
            }
            ImGui::PopID();
        }
        ImGui::EndChild();
    }
    ImGui::Spacing();
    ImGui::Checkbox("##credits", &m_export.write_credits);
    ImGui::SameLine();
    ImGui::TextWrapped("%s", _LC("TerrainEditor", "Write the origin of the files to credits.txt"));
    ImGui::Checkbox("##check", &m_export.check_result);
    ImGui::SameLine();
    ImGui::TextWrapped("%s", _LC("TerrainEditor", "Check the ZIP file afterwards"));
    ImGui::EndChild();

    if (editor->GetHistory().HasUnsavedChanges())
    {
        ImGui::TextColored(COLOR_UNSAVED, "%s", _LC("TerrainEditor", "The map has unsaved changes; it is saved first."));
    }
    ImGui::Spacing();
    if (ImGui::Button(_LC("TerrainEditor", "Cancel"), ImVec2(em * 6.f, 0.f)) || !open)
    {
        m_dialog = Dialog::NONE;
    }
    AlignRight(em * 9.f);
    if (Toggle(_LC("TerrainEditor", "Create ZIP"), has_name, ImVec2(em * 9.f, 0.f)) && has_name)
    {
        m_export.filename = filename;
        App::GetGameContext()->PushMessage(Message(MSG_EDI_EXPORT_TERRN_REQUESTED, new TerrainExportRequest(m_export)));
        m_dialog = Dialog::NONE;
    }
    this->EndWindow();
}

void TerrainEditorPanel::DrawHintBar()
{
    const float em = ImGui::GetFontSize();
    const ImVec2 screen = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowPos(ImVec2(screen.x * 0.5f, screen.y - em * 0.8f), ImGuiCond_Always, ImVec2(0.5f, 1.f));
    ImGui::Begin("##terrain_editor_hints", nullptr,
        ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoSavedSettings);

    const std::string lmb = _LC("TerrainEditor", "Left mouse");
    switch (GetEditor()->GetMode())
    {
    case TerrainEditorMode::SHAPE:
        Hint(lmb.c_str(), _LC("TerrainEditor", "apply"), true);
        Hint("Shift", _LC("TerrainEditor", "invert"));
        Hint("Ctrl + wheel", _LC("TerrainEditor", "size"));
        break;
    case TerrainEditorMode::PAINT:
        Hint(lmb.c_str(), _LC("TerrainEditor", "paint"), true);
        Hint("Shift", _LC("TerrainEditor", "erase"));
        Hint("Ctrl + wheel", _LC("TerrainEditor", "size"));
        Hint("Alt + click", _LC("TerrainEditor", "pick layer"));
        break;
    case TerrainEditorMode::OBJECTS:
        Hint(lmb.c_str(), _LC("TerrainEditor", "place"), true);
        Hint(_LC("TerrainEditor", "Wheel"), _LC("TerrainEditor", "rotate"));
        Hint("Ctrl + wheel", _LC("TerrainEditor", "height"));
        Hint("Del / Shift + click", _LC("TerrainEditor", "delete"));
        break;
    case TerrainEditorMode::VEHICLES:
        Hint(lmb.c_str(), _LC("TerrainEditor", "place"), true);
        Hint(_LC("TerrainEditor", "Wheel"), _LC("TerrainEditor", "rotate"));
        Hint("Del / Shift + click", _LC("TerrainEditor", "delete"));
        break;
    case TerrainEditorMode::RAILS:
        Hint(lmb.c_str(), _LC("TerrainEditor", "set piece"), true);
        Hint("Ctrl + wheel", _LC("TerrainEditor", "other end"));
        Hint("Del / Shift + click", _LC("TerrainEditor", "delete"));
        break;
    case TerrainEditorMode::ROADS:
        if (!GetEditor()->GetRoadBuilder().GetSelectedPiece().empty())
        {
            Hint("Del", _LC("TerrainEditor", "delete piece"), true);
            Hint(_LC("TerrainEditor", "Double click"), _LC("TerrainEditor", "insert point"));
            break;
        }
        Hint(lmb.c_str(), _LC("TerrainEditor", "set point, pick end or piece"), true);
        Hint(_LC("TerrainEditor", "Drag"), _LC("TerrainEditor", "move point"));
        Hint("Shift + click", _LC("TerrainEditor", "remove point"));
        break;
    case TerrainEditorMode::TREES:
        Hint(lmb.c_str(), _LC("TerrainEditor", "plant"), true);
        Hint("Shift", _LC("TerrainEditor", "remove"));
        Hint("Ctrl + wheel", _LC("TerrainEditor", "size"));
        break;
    default:
        Hint(lmb.c_str(), _LC("TerrainEditor", "select"), true);
        Hint(_LC("TerrainEditor", "Drag arrow"), _LC("TerrainEditor", "move"));
        Hint(_LC("TerrainEditor", "Drag ring"), _LC("TerrainEditor", "rotate"));
        Hint("Del", _LC("TerrainEditor", "delete"));
        break;
    }
    Hint(_LC("TerrainEditor", "Right mouse"), _LC("TerrainEditor", "look around"));
    if (App::GetCameraManager()->GetCurrentBehavior() == CameraManager::CAMERA_BEHAVIOR_FREE)
    {
        InputEngine* input = App::GetInputEngine();
        const std::string keys = fmt::format("{} {} {} {}",
            input->getEventCommandTrimmed(EV_CHARACTER_FORWARD), input->getEventCommandTrimmed(EV_CHARACTER_SIDESTEP_LEFT),
            input->getEventCommandTrimmed(EV_CHARACTER_BACKWARDS), input->getEventCommandTrimmed(EV_CHARACTER_SIDESTEP_RIGHT));
        Hint(keys.c_str(), _LC("TerrainEditor", "fly"));
    }
    Hint("Ctrl (+ Shift) + Z", _LC("TerrainEditor", "undo (redo)"));
    ImGui::End();
}

void TerrainEditorPanel::DrawRotationGizmo()
{
    TerrainEditor* editor = GetEditor();
    if (editor->GetMode() != TerrainEditorMode::SELECT || !editor->HasSelection())
    {
        m_gizmo_axis = -1;
        m_gizmo_move = 0;
        return;
    }
    // A tree stands on the ground: it turns only about Y and moves along the others
    const bool is_tree = editor->IsTreeSelected();
    auto can_rotate = [is_tree](int axis) { return !is_tree || axis == 1; };
    auto can_move = [is_tree](int axis) { return !is_tree || axis != 1; };

    Ogre::Camera* camera = App::GetCameraManager()->GetCamera();
    const Ogre::Matrix4 view_projection = camera->getProjectionMatrix() * camera->getViewMatrix();
    const ImVec2 screen_size = ImGui::GetIO().DisplaySize;
    const Ogre::Vector3 center = editor->GetSelectionPosition();
    auto project = [&view_projection, screen_size](Ogre::Vector3 const& world, ImVec2& out)
    {
        const Ogre::Vector4 clip = view_projection * Ogre::Vector4(world.x, world.y, world.z, 1.f);
        if (clip.w <= 0.1f)
            return false;
        out = ImVec2((clip.x / clip.w + 1.f) * 0.5f * screen_size.x, (1.f - clip.y / clip.w) * 0.5f * screen_size.y);
        return true;
    };

    // The rings keep their size on the screen
    const float distance = std::max(center.distance(camera->getDerivedPosition()), 1.f);
    const float radius = 150.f * distance * std::tan(camera->getFOVy().valueRadians() * 0.5f) / screen_size.y;

    const Ogre::Vector3 normals[3] = { Ogre::Vector3::UNIT_X, Ogre::Vector3::UNIT_Y, Ogre::Vector3::UNIT_Z };
    const Ogre::Vector3 first[3]   = { Ogre::Vector3::UNIT_Y, Ogre::Vector3::UNIT_Z, Ogre::Vector3::UNIT_X };
    const Ogre::Vector3 second[3]  = { Ogre::Vector3::UNIT_Z, Ogre::Vector3::UNIT_X, Ogre::Vector3::UNIT_Y };
    const ImU32 colors[3] = { IM_COL32(235, 70, 60, 255), IM_COL32(90, 205, 90, 255), IM_COL32(70, 130, 240, 255) };
    const ImVec2 mouse = ImGui::GetIO().MousePos;

    // Mouse angle on the plane of a ring
    auto mouse_angle = [&](int axis, float& out_angle)
    {
        const Ogre::Ray ray = camera->getCameraToViewportRay(mouse.x / screen_size.x, mouse.y / screen_size.y);
        const std::pair<bool, Ogre::Real> hit = ray.intersects(Ogre::Plane(normals[axis], center));
        if (!hit.first)
            return false;
        const Ogre::Vector3 offset = ray.getPoint(hit.second) - center;
        out_angle = std::atan2(offset.dotProduct(second[axis]), offset.dotProduct(first[axis]));
        return true;
    };

    // Which ring is under the mouse?
    int hovered = -1;
    float best = 7.f;
    const int SEGMENTS = 72;
    std::vector<ImVec2> points[3];
    std::vector<bool> visible[3];
    for (int axis = 0; axis < 3; axis++)
    {
        for (int i = 0; i <= SEGMENTS; i++)
        {
            const float t = Ogre::Math::TWO_PI * i / SEGMENTS;
            ImVec2 p;
            const bool ok = can_rotate(axis) && project(center + (first[axis] * std::cos(t) + second[axis] * std::sin(t)) * radius, p);
            points[axis].push_back(p);
            visible[axis].push_back(ok);
            if (i > 0 && ok && visible[axis][i - 1])
            {
                const ImVec2 a = points[axis][i - 1];
                const ImVec2 ab(p.x - a.x, p.y - a.y);
                const float length2 = std::max(ab.x * ab.x + ab.y * ab.y, 0.0001f);
                const float u = ImClamp(((mouse.x - a.x) * ab.x + (mouse.y - a.y) * ab.y) / length2, 0.f, 1.f);
                const float dx = mouse.x - (a.x + ab.x * u);
                const float dy = mouse.y - (a.y + ab.y * u);
                const float d = std::sqrt(dx * dx + dy * dy);
                if (d < best)
                {
                    best = d;
                    hovered = axis;
                }
            }
        }
    }

    // Arrows to move along an axis, and a square in the middle to move over the ground
    const float arrow_length = radius * 1.4f;
    ImVec2 arrow_end[3];
    bool arrow_visible[3];
    ImVec2 middle;
    const bool middle_visible = project(center, middle);
    int hovered_arrow = -1;
    float best_arrow = 8.f;
    for (int axis = 0; axis < 3; axis++)
    {
        arrow_visible[axis] = middle_visible && can_move(axis) && project(center + normals[axis] * arrow_length, arrow_end[axis]);
        if (!arrow_visible[axis])
            continue;
        const ImVec2 ab(arrow_end[axis].x - middle.x, arrow_end[axis].y - middle.y);
        const float length2 = std::max(ab.x * ab.x + ab.y * ab.y, 0.0001f);
        const float u = ImClamp(((mouse.x - middle.x) * ab.x + (mouse.y - middle.y) * ab.y) / length2, 0.f, 1.f);
        const float dx = mouse.x - (middle.x + ab.x * u);
        const float dy = mouse.y - (middle.y + ab.y * u);
        const float d = std::sqrt(dx * dx + dy * dy);
        if (d < best_arrow && u > 0.25f)
        {
            best_arrow = d;
            hovered_arrow = axis;
        }
    }
    const bool hovered_middle = middle_visible && std::abs(mouse.x - middle.x) < 9.f && std::abs(mouse.y - middle.y) < 9.f;

    // The ray under the mouse
    const Ogre::Ray mouse_ray = camera->getCameraToViewportRay(mouse.x / screen_size.x, mouse.y / screen_size.y);
    // Where on the line `center + t * normal` the mouse points to
    auto axis_param = [&](int axis, float& out_t)
    {
        const Ogre::Vector3 w0 = m_gizmo_start_position - mouse_ray.getOrigin();
        const float b = normals[axis].dotProduct(mouse_ray.getDirection());
        const float d0 = normals[axis].dotProduct(w0);
        const float e = mouse_ray.getDirection().dotProduct(w0);
        const float denominator = 1.f - b * b;
        if (denominator < 0.0001f)
            return false;
        out_t = (b * e - d0) / denominator;
        return true;
    };

    const bool dragging = (m_gizmo_axis != -1 || m_gizmo_move == 2);
    if (!dragging && !m_is_hovered && !this->IsDialogOpen() && ImGui::IsMouseClicked(0))
    {
        m_gizmo_start_position = center;
        if (hovered_middle)
        {
            m_gizmo_move = 2;
            m_gizmo_axis = 3;
            const std::pair<bool, Ogre::Real> hit = mouse_ray.intersects(Ogre::Plane(Ogre::Vector3::UNIT_Y, m_gizmo_start_position));
            m_gizmo_offset = hit.first ? m_gizmo_start_position - mouse_ray.getPoint(hit.second) : Ogre::Vector3::ZERO;
        }
        else if (hovered_arrow != -1 && axis_param(hovered_arrow, m_gizmo_start_param))
        {
            m_gizmo_move = 1;
            m_gizmo_axis = hovered_arrow;
        }
        else if (hovered != -1 && mouse_angle(hovered, m_gizmo_angle))
        {
            m_gizmo_move = 0;
            m_gizmo_axis = hovered;
            m_gizmo_total = 0.f;
            m_gizmo_start_rotation = editor->GetSelectionRotation();
        }
    }
    // Turned so far, in steps with Shift
    auto applied_angle = [this]
    {
        const float step = Ogre::Math::DegreesToRadians(15.f);
        return ImGui::GetIO().KeyShift ? std::round(m_gizmo_total / step) * step : m_gizmo_total;
    };
    if (m_gizmo_axis != -1)
    {
        if (!ImGui::IsMouseDown(0))
        {
            m_gizmo_axis = -1;
            m_gizmo_move = 0;
        }
        else if (m_gizmo_move == 2)
        {
            const std::pair<bool, Ogre::Real> hit = mouse_ray.intersects(Ogre::Plane(Ogre::Vector3::UNIT_Y, m_gizmo_start_position));
            if (hit.first)
            {
                Ogre::Vector3 target = mouse_ray.getPoint(hit.second) + m_gizmo_offset;
                if (ImGui::GetIO().KeyShift)
                {
                    target.x = std::round(target.x);
                    target.z = std::round(target.z);
                }
                editor->MoveSelection(target);
            }
        }
        else if (m_gizmo_move == 1)
        {
            float t;
            if (axis_param(m_gizmo_axis, t))
            {
                float distance = t - m_gizmo_start_param;
                if (ImGui::GetIO().KeyShift)
                {
                    distance = std::round(distance);
                }
                editor->MoveSelection(m_gizmo_start_position + normals[m_gizmo_axis] * distance);
            }
        }
        else
        {
            float angle;
            if (mouse_angle(m_gizmo_axis, angle))
            {
                float delta = angle - m_gizmo_angle;
                while (delta > Ogre::Math::PI)  { delta -= Ogre::Math::TWO_PI; }
                while (delta < -Ogre::Math::PI) { delta += Ogre::Math::TWO_PI; }
                m_gizmo_angle = angle;
                m_gizmo_total += delta;
            }
            editor->RotateSelection(Ogre::Quaternion(Ogre::Radian(applied_angle()), normals[m_gizmo_axis]), m_gizmo_start_rotation);
        }
    }

    ImDrawList* drawlist = GetImDummyFullscreenWindow("RoR_TerrainGizmo");
    for (int axis = 0; axis < 3; axis++)
    {
        const bool active = (m_gizmo_move == 0 && m_gizmo_axis == axis) || (m_gizmo_axis == -1 && hovered == axis && hovered_arrow == -1 && !hovered_middle);
        const ImU32 color = active ? IM_COL32(255, 220, 70, 255) : colors[axis];
        for (int i = 1; i <= SEGMENTS; i++)
        {
            if (visible[axis][i] && visible[axis][i - 1])
            {
                drawlist->AddLine(points[axis][i - 1], points[axis][i], color, active ? 4.f : 2.5f);
            }
        }
    }
    for (int axis = 0; axis < 3; axis++)
    {
        if (!arrow_visible[axis])
            continue;
        const bool active = (m_gizmo_move == 1 && m_gizmo_axis == axis) || (m_gizmo_axis == -1 && hovered_arrow == axis && !hovered_middle);
        const ImU32 color = active ? IM_COL32(255, 220, 70, 255) : colors[axis];
        drawlist->AddLine(middle, arrow_end[axis], color, active ? 4.f : 2.5f);
        const ImVec2 direction(arrow_end[axis].x - middle.x, arrow_end[axis].y - middle.y);
        const float length = std::max(std::sqrt(direction.x * direction.x + direction.y * direction.y), 1.f);
        const ImVec2 forward(direction.x / length, direction.y / length);
        const ImVec2 side(-forward.y, forward.x);
        drawlist->AddTriangleFilled(arrow_end[axis],
            ImVec2(arrow_end[axis].x - forward.x * 14.f + side.x * 6.f, arrow_end[axis].y - forward.y * 14.f + side.y * 6.f),
            ImVec2(arrow_end[axis].x - forward.x * 14.f - side.x * 6.f, arrow_end[axis].y - forward.y * 14.f - side.y * 6.f), color);
    }
    if (middle_visible)
    {
        const bool active = (m_gizmo_move == 2) || (m_gizmo_axis == -1 && hovered_middle);
        drawlist->AddRectFilled(ImVec2(middle.x - 6.f, middle.y - 6.f), ImVec2(middle.x + 6.f, middle.y + 6.f),
            active ? IM_COL32(255, 220, 70, 255) : IM_COL32(230, 230, 230, 255));
    }
    if (m_gizmo_axis != -1 && m_gizmo_move == 0)
    {
        const float degrees = Ogre::Math::RadiansToDegrees(applied_angle());
        const std::string text = fmt::format("{:+.0f}\xC2\xB0", degrees); // degree sign in UTF-8
        drawlist->AddText(ImVec2(mouse.x + 16.f, mouse.y + 12.f), IM_COL32(255, 255, 255, 255), text.c_str());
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
    // An object tool shows the object itself instead of a ring
    if ((mode == TerrainEditorMode::OBJECTS && !editor->GetPlacer().object_name.empty())
        || (mode == TerrainEditorMode::VEHICLES && !editor->GetPlacer().vehicle_name.empty()) || mode == TerrainEditorMode::RAILS)
        return;
    if (mode == TerrainEditorMode::ROADS && editor->GetRoadBuilder().IsMouseOnRoad())
        return;
    const bool uses_brush = mode == TerrainEditorMode::SHAPE || mode == TerrainEditorMode::PAINT || mode == TerrainEditorMode::TREES;
    const float radius = uses_brush ? editor->GetBrush().radius : 2.f;
    const bool square = uses_brush && editor->GetBrush().shape == TerrainBrushShape::SQUARE;

    Ogre::TerrainGroup* terrain_group = App::GetGameContext()->GetTerrain()->getGeometryManager()->getTerrainGroup();
    Ogre::Camera* camera = App::GetCameraManager()->GetCamera();
    const Ogre::Matrix4 view_projection = camera->getProjectionMatrix() * camera->getViewMatrix();
    const ImVec2 screen_size = ImGui::GetIO().DisplaySize;

    ImDrawList* drawlist = GetImDummyFullscreenWindow("RoR_TerrainBrush");
    const int SEGMENTS = 64;
    auto project = [&view_projection, screen_size](Ogre::Vector3 const& world, ImVec2& out)
    {
        const Ogre::Vector4 clip = view_projection * Ogre::Vector4(world.x, world.y, world.z, 1.f);
        if (clip.w <= 0.1f)
            return false;
        out = ImVec2((clip.x / clip.w + 1.f) * 0.5f * screen_size.x, (1.f - clip.y / clip.w) * 0.5f * screen_size.y);
        return true;
    };

    // The outer ring is the brush, the dashed inner one where the soft edge begins
    const float inner = radius * (1.f - editor->GetBrush().softness);
    const bool soft = uses_brush && mode != TerrainEditorMode::TREES && inner > 0.5f;
    for (int ring = 0; ring < (soft ? 2 : 1); ring++)
    {
    const float ring_radius = (ring == 0) ? radius : inner;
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
        const float x = center.x + dx * ring_radius;
        const float z = center.z + dz * ring_radius;
        const float y = terrain_group->getHeightAtWorldPosition(x, 0.f, z) + 0.2f;

        ImVec2 point;
        const bool visible = project(Ogre::Vector3(x, y, z), point);
        if (visible && previous_visible && (ring == 0 || i % 2 == 0))
        {
            drawlist->AddLine(previous, point, IM_COL32(255, 210, 60, ring == 0 ? 235 : 160), ring == 0 ? 3.f : 1.5f);
        }
        previous = point;
        previous_visible = visible;
    }
    }

    // While shaping: the height under the mouse and how much it changed since the button went down
    if (mode == TerrainEditorMode::SHAPE)
    {
        const float height = terrain_group->getHeightAtWorldPosition(center.x, 0.f, center.z);
        if (ImGui::IsMouseClicked(0))
            m_stroke_start_height = height;

        std::string text = fmt::format("{} {:.1f} m", std::string(_LC("TerrainEditor", "Height")), height);
        if (ImGui::IsMouseDown(0))
            text += fmt::format("\n{:+.1f} m", height - m_stroke_start_height);
        const ImVec2 pos(ImGui::GetIO().MousePos.x + ImGui::GetFontSize() * 2.f, ImGui::GetIO().MousePos.y);
        const ImVec2 size = ImGui::CalcTextSize(text.c_str());
        drawlist->AddRectFilled(ImVec2(pos.x - 6.f, pos.y - 4.f), ImVec2(pos.x + size.x + 6.f, pos.y + size.y + 4.f), IM_COL32(15, 15, 15, 230));
        drawlist->AddText(pos, IM_COL32(230, 230, 230, 255), text.c_str());
    }
}
