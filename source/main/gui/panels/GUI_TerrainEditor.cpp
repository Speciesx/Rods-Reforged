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
#include "GUI_TerrainEditorWidgets.h"
#include "PlatformUtils.h"
#include "GUIManager.h"
#include "GUIUtils.h"
#include "Language.h"
#include "Terrain.h"
#include "TerrainEditor.h"
#include "TerrainGeometryManager.h"
#include "TerrainGroundConverter.h"
#include "TerrainLandscaper.h"
#include "TerrainObjectManager.h"
#include "TerrainObjectPlacer.h"
#include "TerrainPainter.h"
#include "TerrainPicker.h"
#include "TerrainRiverBuilder.h"
#include "TerrainRoadBuilder.h"
#include "TerrainSculptor.h"
#include "TerrainSelection.h"
#include "TerrainTreePainter.h"
#include "TerrainGrassPainter.h"
#include "Terrn2FileFormat.h"
#include "Wavefield.h"

#include <algorithm>
#include <iterator>
#include <cmath>
#include <limits>
#include <vector>

using namespace RoR;
using namespace RoR::GUI;

// Note: `_LC()` points into a temporary string. Pass it directly to a function, never store the pointer.

static TerrainEditor* GetEditor()
{
    return App::GetGameContext()->GetTerrain()->GetTerrainEditor();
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

/// Both ends of a range side by side. Moving one beyond the other takes that along
static bool RangeSlider(const char* label, RiverRange& range, float min, float max, const char* format)
{
    ImGui::PushID(label);
    ImGui::TextUnformatted(label);
    const float width = ColumnWidth(2);
    ImGui::PushItemWidth(width);
    if (ImGui::SliderFloat("##from", &range.from, min, max, fmt::format("{} {}", _LC("TerrainEditor", "from"), format).c_str()))
        range.to = std::max(range.from, range.to);
    bool is_finished = ImGui::IsItemDeactivatedAfterEdit();
    ImGui::SameLine();
    if (ImGui::SliderFloat("##to", &range.to, min, max, fmt::format("{} {}", _LC("TerrainEditor", "to"), format).c_str()))
        range.from = std::min(range.from, range.to);
    is_finished |= ImGui::IsItemDeactivatedAfterEdit();
    ImGui::PopItemWidth();
    ImGui::PopID();
    return is_finished;
}

static bool PercentSlider(const char* label, const char* id, float& value, float min_percent)
{
    float percent = value * 100.f;
    const bool is_finished = Slider(label, id, percent, min_percent, 100.f, "%.0f %%");
    value = percent / 100.f;
    return is_finished;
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

enum ObjectCategory { CATEGORY_ALL, CATEGORY_BUILDINGS, CATEGORY_AIRPORT, CATEGORY_SIGNS, CATEGORY_RAIL, CATEGORY_ROAD,
                      CATEGORY_HARBOUR, CATEGORY_SERVICE, CATEGORY_OWN, CATEGORY_MAP, CATEGORY_COUNT };

/// Guessed from the file name; objects of no group are only listed under 'All'
/// @param name Lowercase
static bool IsInCategory(std::string const& name, int category)
{
    auto has = [&name](std::initializer_list<const char*> words)
    {
        return std::any_of(words.begin(), words.end(), [&name](const char* w) { return name.find(w) != std::string::npos; });
    };
    const bool is_sign = has({"sign", "speedlimit", "billboard", "trafficlight"});
    switch (category)
    {
    case CATEGORY_BUILDINGS: return !is_sign
        && !has({"fence", "lot", "sidewalk", "ground", "pylon", "-light", "light-", "parkinglight", "dumpster", "decal", "road", "bridge", "rail", "spawn", "construction"})
        && has({"build", "bld", "house", "hall", "office", "store", "shop", "mall", "highrise", "skyscraper", "hospital", "school", "terminal", "hotel", "church",
            "garage", "station", "depart", "dealer", "center", "hangar", "tower", "factory", "shack", "dome", "elevator", "home"});
    case CATEGORY_AIRPORT:
    {
        const size_t size = name.find_first_not_of("0123456789x"); // '40mthreshold', '640x320mairportgrass'
        return (size != 0 && size != std::string::npos && name[size] == 'm')
            || has({"hangar", "runway", "taxiway", "tower", "airport", "apron", "windsock", "papi", "helipad"});
    }
    case CATEGORY_SIGNS:   return is_sign;
    case CATEGORY_RAIL:    return name.compare(0, 4, "rail") == 0;
    case CATEGORY_ROAD:    return !is_sign && !has({"rail", "runway", "taxiway"}) && has({"road", "bridge", "highwaypiece", "offramp", "sidewalk"});
    case CATEGORY_HARBOUR: return has({"dock", "marina", "crane", "buoy", "pier", "harbo", "ferry"});
    case CATEGORY_SERVICE: return !is_sign && has({"shop", "station", "garage", "fuel", "repair", "spawn", "load", "dealer", "car-wash", "car_wash"});
    default:               return false;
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
    this->DrawToolbar();

    switch (editor->GetMode())
    {
    case TerrainEditorMode::SHAPE:   this->DrawShapeWindow(); break;
    case TerrainEditorMode::LANDSCAPE: this->DrawLandscapeWindow(); this->DrawLandscapeArea(); break;
    case TerrainEditorMode::GROUNDS: this->DrawGroundConverter(); break;
    case TerrainEditorMode::RIVER:   this->DrawRiverWindow(); this->DrawRiverSection(); break;
    case TerrainEditorMode::LAKE:    this->DrawLakeWindow(); this->DrawLakeCut(); break;
    case TerrainEditorMode::PAINT:   this->DrawPaintWindow(); break;
    case TerrainEditorMode::OBJECTS: this->DrawObjectBrowser(); this->DrawPlacementWindow(); break;
    case TerrainEditorMode::VEHICLES: this->DrawVehicleBrowser(); this->DrawVehicleWindow(); break;
    case TerrainEditorMode::ROADS:   this->DrawRoadWindow(); this->DrawRoadProfile(); break;
    case TerrainEditorMode::RAILS:   this->DrawRailWindow(); break;
    case TerrainEditorMode::RAILWAY: this->DrawRailwayWindow(); this->DrawRoadProfile(); break;
    case TerrainEditorMode::TREES:   this->DrawTreeWindow(); break;
    case TerrainEditorMode::GRASS:   this->DrawGrassWindow(); break;
    default:                         this->DrawSelectWindow(); break;
    }

    this->DrawMapWindow();
    this->DrawHintBar();
    this->DrawCursorOutline();
    this->DrawVehicleOutline();
    this->DrawSelectionBoxes();
    this->DrawRoadHandles();
    this->DrawRiverHandles();
    this->DrawRotationGizmo();
    this->UpdateSelecting();
    switch (m_dialog)
    {
    case Dialog::SAVE:
    case Dialog::SAVE_AS: this->DrawSaveDialog(); break;
    case Dialog::WATER:   this->DrawWaterDialog(); break;
    case Dialog::EXPORT:  this->DrawExportDialog(); break;
    case Dialog::GROUND_PICTURE:
    case Dialog::GROUND_APPLY: this->DrawGroundWarnings(); break;
    default:              break;
    }
    m_map_selector.Draw();
    ImGui::PopStyleColor();
}

void TerrainEditorPanel::UpdateSelecting()
{
    static const float MIN_SIZE = 6.f; // Pixels

    TerrainEditor* editor = GetEditor();
    if (!editor->IsSelecting() || m_gizmo_axis != -1 || this->IsDialogOpen()) // A handle took the click
    {
        m_is_rectangle_begun = false;
        return;
    }
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    if (!ImGui::GetIO().WantCaptureMouse && ImGui::IsMouseClicked(0))
    {
        m_is_rectangle_begun = true;
        m_rectangle_start = Ogre::Vector2(mouse.x, mouse.y);
    }
    if (!m_is_rectangle_begun)
        return;

    const ImVec2 min(std::min(mouse.x, m_rectangle_start.x), std::min(mouse.y, m_rectangle_start.y));
    const ImVec2 max(std::max(mouse.x, m_rectangle_start.x), std::max(mouse.y, m_rectangle_start.y));
    const bool is_click = max.x - min.x < MIN_SIZE && max.y - min.y < MIN_SIZE;
    if (!ImGui::IsMouseDown(0))
    {
        m_is_rectangle_begun = false;
        if (is_click)
            editor->RequestSelect(m_rectangle_start, ImGui::GetIO().KeyShift);
        else
            editor->RequestSelectRectangle(Ogre::Vector2(min.x, min.y), Ogre::Vector2(max.x, max.y), ImGui::GetIO().KeyShift);
    }
    else if (!is_click)
    {
        ImDrawList* drawlist = GetImDummyFullscreenWindow("RoR_TerrainSelectionRectangle");
        ImVec4 fill = COLOR_SELECTION;
        fill.w = 0.15f;
        drawlist->AddRectFilled(min, max, ImGui::GetColorU32(fill));
        drawlist->AddRect(min, max, ImGui::GetColorU32(COLOR_SELECTION), 0.f, ImDrawCornerFlags_All, 1.5f);
    }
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
    if (Toggle(_LC("TerrainEditor", "Landscape"), mode == TerrainEditorMode::LANDSCAPE, size))
        editor->SetMode(TerrainEditorMode::LANDSCAPE);
    if (Toggle(_LC("TerrainEditor", "Rivers"), mode == TerrainEditorMode::RIVER, size))
    {
        editor->SetMode(TerrainEditorMode::RIVER);
        editor->GetRiverBuilder().ChooseLayers();
    }
    if (Toggle(_LC("TerrainEditor", "Lakes"), mode == TerrainEditorMode::LAKE, size))
    {
        editor->SetMode(TerrainEditorMode::LAKE);
        editor->GetRiverBuilder().ChooseLayers();
    }
    if (Toggle(_LC("TerrainEditor", "Paint"), mode == TerrainEditorMode::PAINT || mode == TerrainEditorMode::GROUNDS, size))
        editor->SetMode(TerrainEditorMode::PAINT);
    if (Toggle(_LC("TerrainEditor", "Objects"), mode == TerrainEditorMode::OBJECTS, size))
        editor->SetMode(TerrainEditorMode::OBJECTS);
    if (Toggle(_LC("TerrainEditor", "Vehicles"), mode == TerrainEditorMode::VEHICLES, size))
        editor->SetMode(TerrainEditorMode::VEHICLES);
    if (Toggle(_LC("TerrainEditor", "Roads"), mode == TerrainEditorMode::ROADS, size))
        editor->SetMode(TerrainEditorMode::ROADS);
    if (Toggle(_LC("TerrainEditor", "Rails"), mode == TerrainEditorMode::RAILS || mode == TerrainEditorMode::RAILWAY, size))
        editor->SetMode(m_prefers_railway ? TerrainEditorMode::RAILWAY : TerrainEditorMode::RAILS);
    if (Toggle(_LC("TerrainEditor", "Trees"), mode == TerrainEditorMode::TREES, size))
        editor->SetMode(TerrainEditorMode::TREES);
    if (Toggle(_LC("TerrainEditor", "Grass"), mode == TerrainEditorMode::GRASS, size))
        editor->SetMode(TerrainEditorMode::GRASS);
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
    const bool is_open = this->BeginToolWindow(_LC("TerrainEditor", "Brush: shape terrain"), 1.f, 19.f, /*from_right:*/true);
    if (is_open)
    {
        const ImVec2 half(ColumnWidth(2), 0.f);
        auto mode_button = [&](const char* label, TerrainSculptMode mode)
        {
            if (Toggle(label, sculptor.mode == mode, half)) { sculptor.mode = mode; }
        };
        mode_button(_LC("TerrainEditor", "Raise"), TerrainSculptMode::RAISE);
        ImGui::SameLine();
        mode_button(_LC("TerrainEditor", "Lower"), TerrainSculptMode::LOWER);
        mode_button(_LC("TerrainEditor", "Smooth"), TerrainSculptMode::SMOOTH);
        ImGui::SameLine();
        mode_button(_LC("TerrainEditor", "Flatten"), TerrainSculptMode::FLATTEN);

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
        bool stays = !sculptor.move_objects;
        if (ImGui::Checkbox(_LC("TerrainEditor", "Objects stay, don't move with the ground"), &stays)) { sculptor.move_objects = !stays; }
    }
    this->EndWindow();
}

void TerrainEditorPanel::DrawLandscapeWindow()
{
    TerrainLandscaper& landscaper = GetEditor()->GetLandscaper();
    const float em = ImGui::GetFontSize();
    if (this->BeginToolWindow(_LC("TerrainEditor", "Generate a landscape"), 1.f, 22.f, /*from_right:*/true))
    {
        static const std::array<TerrainLandscaper::Picture, static_cast<int>(LandscapeKind::COUNT)> PICTURES = {
            TerrainLandscaper::DrawKind(LandscapeKind::HILLS), TerrainLandscaper::DrawKind(LandscapeKind::MOUNTAINS),
            TerrainLandscaper::DrawKind(LandscapeKind::DUNES), TerrainLandscaper::DrawKind(LandscapeKind::CANYON) };
        const float card_width = ColumnWidth(4);
        auto kind_card = [&](const char* id, std::string const& label, LandscapeKind kind)
        {
            TerrainLandscaper::Picture const& picture = PICTURES[static_cast<int>(kind)];
            if (this->Card(label, label, m_thumbnails.GetPixels(id, 1, picture.pixels, picture.width, picture.height),
                    landscaper.kind == kind, card_width, card_width))
            {
                landscaper.kind = kind;
            }
        };
        kind_card("landscape_hills", _LC("TerrainEditor", "Hills"), LandscapeKind::HILLS);
        ImGui::SameLine();
        kind_card("landscape_mountains", _LC("TerrainEditor", "Mountains"), LandscapeKind::MOUNTAINS);
        ImGui::SameLine();
        kind_card("landscape_dunes", _LC("TerrainEditor", "Dunes"), LandscapeKind::DUNES);
        ImGui::SameLine();
        kind_card("landscape_canyon", _LC("TerrainEditor", "Canyon"), LandscapeKind::CANYON);

        const ImVec2 half(ColumnWidth(2), 0.f);
        if (Toggle(_LC("TerrainEditor", "Whole map"), landscaper.is_whole_map, half))
            landscaper.is_whole_map = true;
        ImGui::SameLine();
        if (Toggle(_LC("TerrainEditor", "Draw an area"), !landscaper.is_whole_map, half))
            landscaper.is_whole_map = false;

        const TerrainLandscaper::Area area = landscaper.GetArea();
        LandscapeSettings& settings = landscaper.GetSettings();
        if (area.IsLargeEnough())
        {
            TerrainLandscaper::Picture const& preview = landscaper.GetPreview();
            const float box = ImGui::GetContentRegionAvailWidth(), box_height = box * 0.62f;
            const ImVec2 corner = ImGui::GetCursorScreenPos();
            ImGui::Dummy(ImVec2(box, box_height));
            ImDrawList* drawlist = ImGui::GetWindowDrawList();
            drawlist->AddRectFilled(corner, ImVec2(corner.x + box, corner.y + box_height), IM_COL32(30, 32, 35, 255));
            if (Ogre::TexturePtr texture = m_thumbnails.GetPixels("landscape", preview.id, preview.pixels, preview.width, preview.height))
            {
                const float scale = std::min(box / preview.width, box_height / preview.height);
                const ImVec2 size(preview.width * scale, preview.height * scale);
                const ImVec2 min(corner.x + (box - size.x) * 0.5f, corner.y + (box_height - size.y) * 0.5f);
                drawlist->AddImage(reinterpret_cast<ImTextureID>(texture->getHandle()), min, ImVec2(min.x + size.x, min.y + size.y));
            }
            ImGui::TextDisabled(_LC("TerrainEditor", "%.0f x %.0f m, %.0f m from the lowest to the highest place"), area.GetSize().x, area.GetSize().y, settings.height);
        }
        else
        {
            ImGui::TextWrapped("%s", _LC("TerrainEditor", "Drag a rectangle on the map with the left mouse button, at least 60 m wide."));
        }

        if (ImGui::Button("<", ImVec2(em * 2.f, 0.f)))
            settings.variant = (settings.variant > 1) ? settings.variant - 1 : 999;
        ImGui::SameLine();
        const std::string number = fmt::format("{} {}###variant", std::string(_LC("TerrainEditor", "Another landscape: No.")), settings.variant);
        if (ImGui::Button(number.c_str(), ImVec2(ImGui::GetContentRegionAvailWidth() - em * 2.f - ImGui::GetStyle().ItemSpacing.x, 0.f)))
            settings.variant = settings.variant % 999 + 1;
        ImGui::SameLine();
        if (ImGui::Button(">", ImVec2(em * 2.f, 0.f)))
            settings.variant = settings.variant % 999 + 1;

        Slider(_LC("TerrainEditor", "Height"), "##height", settings.height, LandscapeSettings::SMALLEST_HEIGHT, LandscapeSettings::LARGEST_HEIGHT, "%.0f m", 2.f);
        Slider(_LC("TerrainEditor", "Width of the mountains"), "##width", settings.width, LandscapeSettings::SMALLEST_WIDTH, LandscapeSettings::LARGEST_WIDTH, "%.0f m", 2.f);
        PercentSlider(_LC("TerrainEditor", "Plains and valleys"), "##plains", settings.plains, 0.f);
        if (settings.HasRidges())
            PercentSlider(_LC("TerrainEditor", "Sharp ridges"), "##ridges", settings.ridges, 0.f);
        if (settings.HasErosion())
            PercentSlider(_LC("TerrainEditor", "Erosion by water"), "##erosion", settings.erosion, 0.f);

        ImGui::Checkbox(_LC("TerrainEditor", "Paint the grounds, too"), &landscaper.paints);
        ImGui::Checkbox("##keeps_built", &landscaper.keeps_built);
        ImGui::SameLine();
        ImGui::TextWrapped("%s", _LC("TerrainEditor", "Leave out roads, rails, water and buildings"));

        ImGui::Separator();
        if (landscaper.IsComputing())
        {
            ImGui::TextColored(COLOR_UNSAVED, "%s", _LC("TerrainEditor", "The landscape is being computed..."));
        }
        else
        {
            const bool is_applied = landscaper.IsApplied();
            ImGui::PushItemFlag(ImGuiItemFlags_Disabled, !is_applied);
            ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * (is_applied ? 1.f : 0.5f));
            if (ImGui::Button(_LC("TerrainEditor", "Discard"), half))
                GetEditor()->RequestUndo();
            ImGui::PopStyleVar();
            ImGui::PopItemFlag();
            ImGui::SameLine();
            if (Toggle(_LC("TerrainEditor", "Apply"), area.IsLargeEnough(), half))
                landscaper.Apply();
            ImGui::TextDisabled("%s", is_applied
                ? _LC("TerrainEditor", "Applying again replaces this landscape")
                : _LC("TerrainEditor", "Can be undone in one step"));
        }
    }
    this->EndWindow();
}

void TerrainEditorPanel::DrawLandscapeArea()
{
    static const int STEPS = 48; // Of each side

    TerrainLandscaper& landscaper = GetEditor()->GetLandscaper();
    if (landscaper.is_whole_map)
        return;

    const TerrainLandscaper::Area area = landscaper.GetArea();
    const ImU32 color = area.IsLargeEnough() ? IM_COL32(255, 210, 60, 235) : IM_COL32(235, 90, 70, 235);
    ImDrawList* drawlist = GetImDummyFullscreenWindow("RoR_TerrainLandscapeArea");
    const Ogre::Vector2 corners[] = { area.min, { area.max.x, area.min.y }, area.max, { area.min.x, area.max.y }, area.min };
    for (int side = 0; side < 4 && area.GetSize() != Ogre::Vector2::ZERO; side++)
    {
        Ogre::Vector3 previous;
        for (int step = 0; step <= STEPS; step++)
        {
            const Ogre::Vector2 place = corners[side] + (corners[side + 1] - corners[side]) * (static_cast<float>(step) / STEPS);
            const Ogre::Vector3 point(place.x, App::GetGameContext()->GetTerrain()->getHeightAt(place.x, place.y) + 0.3f, place.y);
            if (step > 0) { DrawWorldLine(drawlist, previous, point, color, 2.5f); }
            previous = point;
        }
    }
}

bool TerrainEditorPanel::DrawLayerCombo(const char* label, int& layer)
{
    static const int COLUMNS = 3;

    const std::vector<std::string> layers = GetEditor()->GetPainter().GetLayerNames();
    if (layer < 0 || layer >= static_cast<int>(layers.size()))
        return false;

    const float em = ImGui::GetFontSize();
    auto draw_swatch = [this, em](std::string const& name, ImVec2 const& min, float size)
    {
        ImDrawList* drawlist = ImGui::GetWindowDrawList();
        const ImVec2 max(min.x + size, min.y + size);
        if (Ogre::TexturePtr texture = m_thumbnails.GetSwatch(name))
            drawlist->AddImage(reinterpret_cast<ImTextureID>(texture->getHandle()), min, max);
        drawlist->AddRect(min, max, IM_COL32(120, 120, 120, 255));
    };

    ImGui::PushID(label);
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    if (ImGui::Button("##layer", ImVec2(-1.f, em * 3.2f)))
        ImGui::OpenPopup("layers");
    draw_swatch(layers[layer], ImVec2(pos.x + em * 0.3f, pos.y + em * 0.3f), em * 2.6f);
    ImGui::GetWindowDrawList()->AddText(ImVec2(pos.x + em * 3.6f, pos.y + em * 0.4f), ImGui::GetColorU32(ImGuiCol_Text), label);
    ImGui::GetWindowDrawList()->AddText(ImVec2(pos.x + em * 3.6f, pos.y + em * 1.6f), ImGui::GetColorU32(ImGuiCol_TextDisabled), LayerName(layers[layer]).c_str());

    bool is_changed = false;
    if (ImGui::BeginPopup("layers"))
    {
        ImGui::TextUnformatted(label);
        const ImVec2 size(em * 5.6f, em * 6.f);
        for (int i = 0; i < static_cast<int>(layers.size()); i++)
        {
            if (i % COLUMNS != 0)
                ImGui::SameLine();
            ImGui::PushID(i);
            const ImVec2 card = ImGui::GetCursorScreenPos();
            if (Toggle("##card", i == layer, size))
            {
                is_changed = (i != layer);
                layer = i;
                ImGui::CloseCurrentPopup();
            }
            draw_swatch(layers[i], ImVec2(card.x + em * 0.7f, card.y + em * 0.3f), em * 4.2f);
            ImGui::GetWindowDrawList()->AddText(ImVec2(card.x + em * 0.4f, card.y + em * 4.7f), ImGui::GetColorU32(ImGuiCol_Text), LayerName(layers[i]).c_str());
            ImGui::PopID();
        }
        ImGui::EndPopup();
    }
    ImGui::PopID();
    return is_changed;
}

void TerrainEditorPanel::DrawRiverWindow()
{
    if (this->BeginToolWindow(_LC("TerrainEditor", "Rivers"), 1.f, 19.f, /*from_right:*/true))
    {
        this->DrawRiverSettings();
    }
    this->EndWindow();
}

/// Colour and transparency of a river or lake
bool TerrainEditorPanel::DrawWaterLook(WaterColour& colour, float& clarity)
{
    static const float MIN_CLARITY = 0.1f, MAX_CLARITY = 30.f; // Meters
    bool is_changed = Slider(_LC("TerrainEditor", "Transparency: clear down to"), "##water_clarity", clarity, MIN_CLARITY, MAX_CLARITY, "%.1f m", 3.f);

    ImGui::TextUnformatted(_LC("TerrainEditor", "Colour of the water"));
    const ImVec2 half(ColumnWidth(2), 0.f);
    for (bool is_own : { false, true })
    {
        if (is_own)
            ImGui::SameLine();
        if (Toggle(is_own ? _LC("TerrainEditor", "Own colour") : _LC("TerrainEditor", "Like the sea"), colour.is_own == is_own, half) && colour.is_own != is_own)
        {
            colour.is_own = is_own;
            is_changed = true;
        }
    }
    if (!colour.is_own)
        return is_changed;

    struct Preset { std::string name; float red, green, blue; };
    const Preset presets[] = {
        { _LC("TerrainEditor", "Mountain water"), 0.10f, 0.30f, 0.32f }, { _LC("TerrainEditor", "Turquoise"), 0.08f, 0.44f, 0.45f },
        { _LC("TerrainEditor", "Deep blue"), 0.03f, 0.13f, 0.28f }, { _LC("TerrainEditor", "Green"), 0.11f, 0.21f, 0.09f },
        { _LC("TerrainEditor", "Bog"), 0.09f, 0.06f, 0.03f }, { _LC("TerrainEditor", "Mud"), 0.34f, 0.25f, 0.15f } };
    const ImVec2 size(ColumnWidth(IM_ARRAYSIZE(presets)), ImGui::GetFrameHeight());
    for (int i = 0; i < IM_ARRAYSIZE(presets); i++)
    {
        Preset const& preset = presets[i];
        if (i > 0)
            ImGui::SameLine();
        ImGui::PushID(i);
        if (ImGui::ColorButton("##water_preset", ImVec4(preset.red, preset.green, preset.blue, 1.f), ImGuiColorEditFlags_NoTooltip, size))
        {
            colour = { true, preset.red, preset.green, preset.blue };
            is_changed = true;
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", preset.name.c_str());
        ImGui::PopID();
    }

    float values[3] = { colour.red, colour.green, colour.blue };
    ImGui::PushItemWidth(-1.f);
    if (ImGui::ColorEdit3("##water_colour", values))
    {
        colour = { true, values[0], values[1], values[2] };
        m_is_water_colour_changed = true;
    }
    ImGui::PopItemWidth();
    if (m_is_water_colour_changed && !ImGui::IsAnyItemActive()) // The water is made again, so not in each frame
    {
        m_is_water_colour_changed = false;
        is_changed = true;
    }
    return is_changed;
}

void TerrainEditorPanel::DrawRiverSettings()
{
    TerrainRiverBuilder& builder = GetEditor()->GetRiverBuilder();
    RiverSettings& settings = builder.settings;

    bool is_changed = RangeSlider(_LC("TerrainEditor", "Width of the bed"), settings.width, 1.f, 60.f, "%.0f m");
    is_changed |= RangeSlider(_LC("TerrainEditor", "Depth, increases downstream"), settings.depth, 0.5f, 20.f, "%.1f m");
    is_changed |= RangeSlider(_LC("TerrainEditor", "Angle of the banks"), settings.angle, 10.f, 80.f, "%.0f\xC2\xB0");
    is_changed |= Slider(_LC("TerrainEditor", "Soft edge at the top"), "##soft_edge", settings.soft_edge, 0.f, 5.f, "%.1f m");
    if (GetEditor()->GetPainter().GetLayerNames().size() > 1)
    {
        ImGui::TextUnformatted(_LC("TerrainEditor", "Textures"));
        is_changed |= this->DrawLayerCombo(_LC("TerrainEditor", "River bed"), settings.bed_layer);
        is_changed |= this->DrawLayerCombo(_LC("TerrainEditor", "Banks"), settings.bank_layer);
    }
    is_changed |= ImGui::Checkbox(_LC("TerrainEditor", "Runs only downhill"), &settings.only_downhill);

    RiverWaterSettings& water = settings.water;
    is_changed |= ImGui::Checkbox(_LC("TerrainEditor", "With water"), &water.exists);
    if (water.exists)
    {
        is_changed |= PercentSlider(_LC("TerrainEditor", "Water level"), "##water_level", water.level, 5.f);
        is_changed |= Slider(_LC("TerrainEditor", "Current, faster downhill"), "##water_speed", water.speed, 0.f, 5.f, "%.1f m/s");
        is_changed |= this->DrawWaterLook(water.colour, water.clarity);
        is_changed |= PercentSlider(_LC("TerrainEditor", "Foam"), "##water_foam", water.foam, 0.f);
    }
    if (builder.EndsInWater())
    {
        bool is_off = false; // Can't be changed
        ImGui::PushItemFlag(ImGuiItemFlags_Disabled, true);
        ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * 0.5f);
        ImGui::Checkbox(_LC("TerrainEditor", "Delta at the end (flows into water)"), &is_off);
        ImGui::PopStyleVar();
        ImGui::PopItemFlag();
    }
    else
    {
        is_changed |= ImGui::Checkbox(_LC("TerrainEditor", "Delta at the end"), &settings.has_delta);
        if (settings.has_delta)
        {
            ImGui::TextUnformatted(_LC("TerrainEditor", "Arms of the delta"));
            ImGui::PushItemWidth(-1.f);
            ImGui::SliderInt("##delta_arms", &settings.delta_arms, RiverSettings::MIN_DELTA_ARMS, RiverSettings::MAX_DELTA_ARMS);
            ImGui::PopItemWidth();
            is_changed |= ImGui::IsItemDeactivatedAfterEdit();
            is_changed |= Slider(_LC("TerrainEditor", "Length of the delta"), "##delta_length", settings.delta_length,
                RiverSettings::MIN_DELTA_LENGTH, RiverSettings::MAX_DELTA_LENGTH, "%.0f m");
        }
    }
    if (is_changed)
    {
        builder.ApplySettings();
    }
    if (builder.IsTooLow())
    {
        ImGui::TextColored(COLOR_UNSAVED, "%s", _LC("TerrainEditor", "The ground can't go below 0 m here"));
    }

    const ImVec2 half(ColumnWidth(2), 0.f);
    if (ImGui::Button(_LC("TerrainEditor", "Delete point"), half))
        builder.DeletePoint();
    ImGui::SameLine();
    if (Toggle(_LC("TerrainEditor", "Done"), builder.HasRiver(), half))
        builder.FinishRiver();
}

void TerrainEditorPanel::DrawRiverSection()
{
    TerrainRiverBuilder& builder = GetEditor()->GetRiverBuilder();
    RiverSection const* section = builder.GetSelectedSection();
    if (!section)
        return;

    const float em = ImGui::GetFontSize();
    ImGui::SetNextWindowPos(ImVec2(em * 0.85f, ImGui::GetIO().DisplaySize.y - em * 15.f), ImGuiCond_FirstUseEver);
    ImGui::Begin(_LC("TerrainEditor", "Cut at the selected point"), nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse);

    const float depth = std::max(0.f, section->ground - section->position.y);
    const float width = section->half_width[0] + section->half_width[1];
    const float left_bank = depth / section->slope[0], right_bank = depth / section->slope[1];

    // To scale
    const ImVec2 size(em * 19.f, em * 7.f);
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    ImGui::Dummy(size);
    ImDrawList* drawlist = ImGui::GetWindowDrawList();
    const float scale = std::min(size.x * 0.86f / (width + left_bank + right_bank), size.y * 0.6f / std::max(depth, 0.1f));
    const float top = pos.y + em * 1.2f, bottom = top + depth * scale;
    const float left_edge = pos.x + (size.x - (width + left_bank + right_bank) * scale) * 0.5f;
    const float bed_left = left_edge + left_bank * scale, bed_right = bed_left + width * scale, right_edge = bed_right + right_bank * scale;
    const ImU32 earth = IM_COL32(75, 58, 42, 255), white = IM_COL32(255, 255, 255, 255), yellow = IM_COL32(255, 210, 60, 255);
    const float floor = pos.y + size.y;
    drawlist->AddRectFilled(ImVec2(pos.x, bottom), ImVec2(pos.x + size.x, floor), earth);
    drawlist->AddRectFilled(ImVec2(pos.x, top), ImVec2(left_edge, bottom), earth);
    drawlist->AddRectFilled(ImVec2(right_edge, top), ImVec2(pos.x + size.x, bottom), earth);
    drawlist->AddTriangleFilled(ImVec2(left_edge, top), ImVec2(bed_left, bottom), ImVec2(left_edge, bottom), earth);
    drawlist->AddTriangleFilled(ImVec2(right_edge, top), ImVec2(right_edge, bottom), ImVec2(bed_right, bottom), earth);

    Wavefield* sea = App::GetGameContext()->GetTerrain()->getWater();
    const float river_height = builder.GetSelectedWaterHeight();
    const bool has_water = sea || river_height != std::numeric_limits<float>::lowest();
    const float water_depth = has_water ? std::max(river_height, sea ? sea->GetStaticWaterHeight() : river_height) - section->position.y : 0.f;
    if (water_depth > 0.f)
    {
        const float part = std::min(1.f, water_depth / std::max(depth, 0.1f));
        const ImVec2 corners[4] = {
            ImVec2(bed_left - left_bank * scale * part, bottom - depth * scale * part), ImVec2(bed_right + right_bank * scale * part, bottom - depth * scale * part),
            ImVec2(bed_right, bottom), ImVec2(bed_left, bottom) };
        drawlist->AddConvexPolyFilled(corners, 4, IM_COL32(63, 126, 166, 255));
    }
    const ImVec2 outline[6] = { ImVec2(pos.x, top), ImVec2(left_edge, top), ImVec2(bed_left, bottom), ImVec2(bed_right, bottom), ImVec2(right_edge, top), ImVec2(pos.x + size.x, top) };
    drawlist->AddPolyline(outline, 6, IM_COL32(170, 160, 140, 255), false, 3.f);

    const float middle = (bed_left + bed_right) * 0.5f;
    drawlist->AddLine(ImVec2(middle, top), ImVec2(middle, bottom), white);
    drawlist->AddText(ImVec2(middle + em * 0.3f, top), white, fmt::format("{:.1f} m", depth).c_str());
    auto draw_centered = [&](float x, ImU32 color, std::string const& text)
    {
        drawlist->AddText(ImVec2(x - ImGui::CalcTextSize(text.c_str()).x * 0.5f, bottom + em * 0.3f), color, text.c_str());
    };
    auto get_angle = [&](int side) { return fmt::format("{:.0f}\xC2\xB0", Ogre::Math::RadiansToDegrees(std::atan(section->slope[side]))); };
    draw_centered(middle, white, fmt::format("{:.1f} m", width));
    draw_centered(std::max(pos.x + em, bed_left - em * 2.f), yellow, get_angle(0));
    draw_centered(std::min(pos.x + size.x - em, bed_right + em * 2.f), yellow, get_angle(1));

    if (!has_water)
        ImGui::TextDisabled("%s", _LC("TerrainEditor", "This map has no water"));
    else if (water_depth > 0.f)
        ImGui::TextColored(COLOR_GOOD, "%s %.1f m", _LC("TerrainEditor", "Depth of the water here:"), water_depth);
    else
        ImGui::TextColored(COLOR_UNSAVED, "%s %.1f m", _LC("TerrainEditor", "Dry, above the water by"), -water_depth);
    if (RiverShape const* shape = builder.GetShape())
        ImGui::Text("%s %.0f m, %s %.1f %%", _LC("TerrainEditor", "Length"), shape->GetLength(), _LC("TerrainEditor", "slope"), shape->GetSlope() * 100.f);
    this->EndWindow();
}

void TerrainEditorPanel::DrawLakeWindow()
{
    if (this->BeginToolWindow(_LC("TerrainEditor", "Lakes"), 1.f, 19.f, /*from_right:*/true))
    {
        this->DrawLakeSettings();
    }
    this->EndWindow();
}

void TerrainEditorPanel::DrawLakeSettings()
{
    static const float LEVEL_RANGE = 50.f; // Meters, up and down from the lowest place of the shore

    TerrainRiverBuilder& builder = GetEditor()->GetRiverBuilder();
    LakeSettings& settings = builder.lake_settings;
    LakeShape const* lake = builder.GetLake();
    const bool is_finished = builder.IsLakeFinished();
    const bool is_hollow = lake ? lake->IsFilled() : builder.fills_hollow;
    const ImVec2 half(ColumnWidth(2), 0.f);
    if (!builder.HasRiver())
    {
        if (Toggle(_LC("TerrainEditor", "Draw shore"), !builder.fills_hollow, half)) { builder.fills_hollow = false; }
        ImGui::SameLine();
        if (Toggle(_LC("TerrainEditor", "Fill hollow"), builder.fills_hollow, half)) { builder.fills_hollow = true; }
        ImGui::TextWrapped("%s", builder.fills_hollow ? _LC("TerrainEditor", "Click into a hollow, the water rises up to its lowest rim")
            : _LC("TerrainEditor", "Set points around the lake and click the first one again"));
    }

    bool is_changed = false;
    if (is_finished)
    {
        const float middle = lake ? lake->GetLowestShore() : settings.level;
        if (Slider(_LC("TerrainEditor", "Water level"), "##lake_level", settings.level, std::max(0.f, middle - LEVEL_RANGE), middle + LEVEL_RANGE, "%.1f m"))
        {
            settings.is_level_automatic = false;
            is_changed = true;
        }
        is_changed |= ImGui::Checkbox(_LC("TerrainEditor", "As high as the ground allows"), &settings.is_level_automatic);
    }
    if (!is_hollow)
    {
        is_changed |= Slider(_LC("TerrainEditor", "Depth in the middle"), "##lake_depth", settings.depth, 0.5f, 60.f, "%.1f m", 2.f);
        is_changed |= RangeSlider(_LC("TerrainEditor", "Angle of the shore"), settings.angle, 5.f, 70.f, "%.0f\xC2\xB0");
        is_changed |= Slider(_LC("TerrainEditor", "Shallow edge"), "##lake_edge", settings.shallow_edge, 0.f, 40.f, "%.0f m");
    }
    if (GetEditor()->GetPainter().GetLayerNames().size() > 1)
    {
        ImGui::TextUnformatted(_LC("TerrainEditor", "Textures"));
        is_changed |= this->DrawLayerCombo(_LC("TerrainEditor", "Lake bed"), settings.bed_layer);
        if (!is_hollow) { is_changed |= this->DrawLayerCombo(_LC("TerrainEditor", "Steep shore"), settings.shore_layer); }
    }
    is_changed |= this->DrawWaterLook(settings.colour, settings.clarity);
    is_changed |= PercentSlider(_LC("TerrainEditor", "Waves"), "##lake_waves", settings.waves, 0.f);
    if (!is_hollow)
    {
        is_changed |= ImGui::Checkbox(_LC("TerrainEditor", "Raise the ground where it's too low"), &settings.raises_ground);
    }
    is_changed |= ImGui::Checkbox(_LC("TerrainEditor", "Remove trees in the water"), &settings.removes_trees);
    if (is_changed)
    {
        builder.ApplySettings();
        lake = builder.GetLake();
    }

    if (lake)
    {
        const Ogre::Vector2 extent = lake->GetShore().GetMax() - lake->GetShore().GetMin();
        ImGui::TextColored(COLOR_GOOD, "%.2f ha, %.0f x %.0f m", lake->GetShore().GetSize() / 10000.f, std::max(extent.x, extent.y), std::min(extent.x, extent.y));
        if (!is_hollow && !settings.raises_ground && lake->GetWaterHeight() > lake->GetLowestShore())
        {
            ImGui::TextColored(COLOR_UNSAVED, "%s", _LC("TerrainEditor", "The shore is lower than the water"));
        }
    }
    else if (is_finished)
    {
        ImGui::PushTextWrapPos(0.f);
        ImGui::TextColored(COLOR_UNSAVED, "%s", _LC("TerrainEditor", "No lake here: the water would run out, or it would be larger than 400 ha"));
        ImGui::PopTextWrapPos();
    }
    if (builder.IsTooLow())
    {
        ImGui::TextColored(COLOR_UNSAVED, "%s", _LC("TerrainEditor", "The ground can't go below 0 m here"));
    }
    if (builder.HasRiver())
    {
        if (ImGui::Button(is_hollow ? _LC("TerrainEditor", "Delete lake") : _LC("TerrainEditor", "Delete point"), half))
            builder.DeletePoint();
        ImGui::SameLine();
        if (Toggle(is_finished ? _LC("TerrainEditor", "Done") : _LC("TerrainEditor", "Close shore"), true, half))
            builder.FinishRiver();
    }
}

void TerrainEditorPanel::DrawLakeCut()
{
    TerrainRiverBuilder& builder = GetEditor()->GetRiverBuilder();
    TerrainRiverBuilder::Cut const& cut = builder.GetLakeCut();
    LakeShape const* lake = builder.GetLake();
    if (!lake || cut.after.size() < 2)
        return;

    const float em = ImGui::GetFontSize();
    ImGui::SetNextWindowPos(ImVec2(em * 0.85f, ImGui::GetIO().DisplaySize.y - em * 13.f), ImGuiCond_FirstUseEver);
    ImGui::Begin(_LC("TerrainEditor", "Cut through the lake"), nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse);
    const ImVec2 size(em * 22.f, em * 7.f);
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    ImGui::Dummy(size);

    // Heights are drawn larger than lengths, the water is in the middle
    const float water = lake->GetWaterHeight();
    const float lowest = std::min(water, *std::min_element(cut.after.begin(), cut.after.end()));
    const float half_height = std::max(water - lowest, 1.f) * 1.3f;
    const float bottom = pos.y + size.y;
    auto get_place = [&](std::vector<float> const& heights, size_t i)
    {
        const float part = Ogre::Math::Clamp((heights[i] - water + half_height) / (2.f * half_height), 0.f, 1.f);
        return ImVec2(pos.x + size.x * i / (heights.size() - 1), bottom - part * size.y);
    };
    ImDrawList* drawlist = ImGui::GetWindowDrawList();
    const ImU32 earth = IM_COL32(75, 58, 42, 255), white = IM_COL32(255, 255, 255, 255);
    const float surface = bottom - size.y * 0.5f;
    for (size_t i = 1; i < cut.after.size(); i++)
    {
        const ImVec2 a = get_place(cut.after, i - 1), b = get_place(cut.after, i);
        const bool is_wet = std::max(a.y, b.y) > surface && a.x > pos.x + size.x * 0.05f && b.x < pos.x + size.x * 0.95f;
        if (is_wet) { drawlist->AddRectFilled(ImVec2(a.x, surface), ImVec2(b.x, bottom), IM_COL32(63, 126, 166, 255)); }
        const ImVec2 corners[4] = { a, b, ImVec2(b.x, bottom), ImVec2(a.x, bottom) };
        drawlist->AddConvexPolyFilled(corners, 4, earth);
        drawlist->AddLine(a, b, IM_COL32(170, 160, 140, 255), 2.f);
        if (i % 2 == 0) { drawlist->AddLine(get_place(cut.before, i - 1), get_place(cut.before, i), IM_COL32(170, 160, 140, 160), 1.5f); }
    }
    drawlist->AddText(ImVec2(pos.x + size.x * 0.5f - em * 1.5f, surface - em * 1.2f), white, fmt::format("{:.1f} m", water).c_str());
    ImGui::Text("%s %.0f m, %s %.1f m", _LC("TerrainEditor", "Length"), cut.length, _LC("TerrainEditor", "depth"), water - lowest);
    this->EndWindow();
}

void TerrainEditorPanel::DrawPaintWindow()
{
    TerrainPainter& painter = GetEditor()->GetPainter();
    if (this->BeginToolWindow(_LC("TerrainEditor", "Brush: paint texture"), 1.f, 20.f, /*from_right:*/true))
    {
        const std::vector<std::string> layers = painter.GetLayerNames();
        if (GetEditor()->GetGroundConverter().CanConvert() && Toggle(_LC("TerrainEditor", "Change the grounds to PBR ..."), true, ImVec2(-1.f, 0.f)))
        {
            GetEditor()->SetMode(TerrainEditorMode::GROUNDS);
        }
        if (layers.size() < 2)
        {
            ImGui::TextWrapped("%s", _LC("TerrainEditor", "This terrain has no texture layers to paint."));
        }
        else
        {
            const bool is_physically_based = painter.IsPhysicallyBased();
            const int max_layers = painter.GetMaxLayers();
            ImGui::TextUnformatted(_LC("TerrainEditor", "Layers of this map"));
            ImGui::SameLine();
            ImGui::TextColored(static_cast<int>(layers.size()) < max_layers ? COLOR_GOOD : COLOR_UNSAVED, "%d / %d", static_cast<int>(layers.size()), max_layers);
            if (is_physically_based)
                ImGui::TextDisabled(_LC("TerrainEditor", "With PBR: up to %d layers"), max_layers);
            else
            {
                ImGui::TextDisabled(_LC("TerrainEditor", "Without PBR: up to %d layers"), max_layers);
                ImGui::TextDisabled(_LC("TerrainEditor", "(relief only up to %d layers)"), painter.GetMaxLayers(/*with_relief:*/true));
                ImGui::TextDisabled(_LC("TerrainEditor", "(new maps with PBR: %d)"), TerrainPainter::GetMaxPhysicallyBasedLayers());
            }
            const float em = ImGui::GetFontSize();
            const bool compact = layers.size() > 5; // Name and note share a line
            const float swatch = em * (compact ? 1.8f : 3.f);
            auto draw_ground = [this, em, compact, swatch](std::string const& texture_name, bool selected, std::string const& note)
            {
                ImGui::PushID(texture_name.c_str());
                const ImVec2 pos = ImGui::GetCursorScreenPos();
                const bool is_clicked = Toggle("##layer", selected, ImVec2(ImGui::GetContentRegionAvailWidth(), swatch + em * 0.6f));
                ImDrawList* drawlist = ImGui::GetWindowDrawList();
                const ImVec2 min(pos.x + em * 0.3f, pos.y + em * 0.3f);
                const ImVec2 max(min.x + swatch, min.y + swatch);
                Ogre::TexturePtr texture = m_thumbnails.GetSwatch(texture_name);
                if (texture)
                    drawlist->AddImage(reinterpret_cast<ImTextureID>(texture->getHandle()), min, max);
                drawlist->AddRect(min, max, IM_COL32(120, 120, 120, 255));
                const ImU32 white = ImGui::GetColorU32(ImGuiCol_Text);
                drawlist->AddText(ImVec2(max.x + em * 0.7f, min.y + em * 0.4f), white, LayerName(texture_name).c_str());
                drawlist->AddText(ImVec2(max.x + em * (compact ? 9.f : 0.7f), min.y + em * (compact ? 0.4f : 1.6f)), ImGui::GetColorU32(ImGuiCol_TextDisabled), note.c_str());
                ImGui::PopID();
                return is_clicked;
            };
            for (int i = 0; i < static_cast<int>(layers.size()); i++)
            {
                const bool selected = painter.layer == i;
                const std::string note = (i == 0) ? _LC("TerrainEditor", "base layer") : selected ? _LC("TerrainEditor", "selected") : "";
                ImGui::PushID(i); // A map can have a texture twice
                if (draw_ground(layers[i], selected, note)) { painter.layer = i; }
                ImGui::PopID();
            }

            const std::vector<GameGround> missing = painter.GetMissingGrounds();
            if (!missing.empty()) { ImGui::TextUnformatted(_LC("TerrainEditor", "Not in this map yet")); }
            else if (painter.IsFull()) { ImGui::TextDisabled("%s", _LC("TerrainEditor", "This map has no room for more grounds")); }
            for (GameGround const& ground : missing)
            {
                if (draw_ground(ground.GetLayer().diffusespecular_filename, false, _LC("TerrainEditor", "click to add"))) { painter.AddGround(ground); }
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

static void BeginWarning(const char* id, float height)
{
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.29f, 0.23f, 0.05f, 1.f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.85f, 0.65f, 0.13f, 1.f));
    ImGui::BeginChild(id, ImVec2(0.f, height), true, ImGuiWindowFlags_NoScrollbar);
}

static void EndWarning()
{
    ImGui::EndChild();
    ImGui::PopStyleColor(2);
}

void TerrainEditorPanel::DrawGroundConverter()
{
    TerrainEditor* editor = GetEditor();
    TerrainGroundConverter& converter = editor->GetGroundConverter();
    if (!converter.Open())
    {
        editor->SetMode(TerrainEditorMode::PAINT);
        return;
    }

    this->DrawGroundLine();
    const float em = ImGui::GetFontSize();
    if (this->BeginToolWindow(_LC("TerrainEditor", "Change the grounds to PBR"), 1.f, 36.f, /*from_right:*/true))
    {
        std::vector<TerrainGroundConverter::Row> const rows = converter.GetRows(); // A copy, they may change below
        ImGui::TextDisabled(_LC("TerrainEditor", "This map has %d grounds without PBR. The suggestions go by their names."), static_cast<int>(rows.size()));
        const float swatch = em * 3.f;
        auto draw_swatch = [this, swatch](std::string const& texture_name)
        {
            const ImVec2 min = ImGui::GetCursorScreenPos(), max(min.x + swatch, min.y + swatch);
            if (Ogre::TexturePtr texture = m_thumbnails.GetSwatch(texture_name))
                ImGui::GetWindowDrawList()->AddImage(reinterpret_cast<ImTextureID>(texture->getHandle()), min, max);
            ImGui::GetWindowDrawList()->AddRect(min, max, IM_COL32(120, 120, 120, 255));
            ImGui::Dummy(ImVec2(swatch, swatch));
        };
        const float left = ImGui::GetCursorPosX();
        for (int i = 0; i < static_cast<int>(rows.size()); i++)
        {
            TerrainGroundConverter::Row const& row = rows[i];
            ImGui::PushID(i);
            draw_swatch(row.texture);
            ImGui::SameLine();
            ImGui::BeginGroup();
            ImGui::TextUnformatted(LayerName(row.texture).c_str());
            ImGui::TextDisabled(_LC("TerrainEditor", "%.0f %% of the map"), row.share * 100.f);
            ImGui::EndGroup();
            ImGui::SameLine(left + em * 15.5f);
            ImGui::BeginGroup();
            ImGui::Dummy(ImVec2(0.f, em * 0.8f));
            ImGui::TextDisabled("->");
            ImGui::EndGroup();
            ImGui::SameLine(left + em * 17.f);
            const std::string new_texture = row.ground.empty() ? row.texture : fmt::format("pbr_{}.dds", row.ground);
            draw_swatch(new_texture);
            ImGui::SameLine();
            ImGui::BeginGroup();
            ImGui::PushItemWidth(-1.f);
            const std::string keep = _LC("TerrainEditor", "Keep the old texture");
            if (ImGui::BeginCombo("##ground", row.ground.empty() ? keep.c_str() : row.ground.c_str()))
            {
                if (ImGui::Selectable(keep.c_str(), row.ground.empty())) { converter.SetGround(i, ""); }
                for (GameGround const& ground : GetGameGrounds())
                {
                    if (ImGui::Selectable(ground.name.c_str(), ground.name == row.ground) && ground.name != row.ground)
                    {
                        if (row.is_picture && row.ground.empty())
                        {
                            m_picture_row = i;
                            m_picture_ground = ground.name;
                            m_dialog = Dialog::GROUND_PICTURE;
                        }
                        else
                        {
                            converter.SetGround(i, ground.name);
                        }
                    }
                }
                ImGui::EndCombo();
            }
            ImGui::PopItemWidth();
            if (row.is_picture && row.ground.empty())
                ImGui::TextColored(COLOR_UNSAVED, "%s", _LC("TerrainEditor", "One big picture, better keep it"));
            else if (converter.IsShared(i))
                ImGui::TextColored(COLOR_UNSAVED, "%s", _LC("TerrainEditor", "! Used twice, the edge vanishes"));
            else if (row.sinking == TerrainGroundConverter::Sinking::ALWAYS)
                ImGui::TextColored(COLOR_UNSAVED, "%s", _LC("TerrainEditor", "! Wheels sink in deeper"));
            else if (row.sinking == TerrainGroundConverter::Sinking::IF_WET)
                ImGui::TextColored(COLOR_UNSAVED, "%s", _LC("TerrainEditor", "! Wheels sink in when it's wet"));
            else if (row.ground.empty())
                ImGui::TextDisabled("%s", _LC("TerrainEditor", "gets a plain surface"));
            ImGui::EndGroup();
            ImGui::Separator();
            ImGui::PopID();
        }

        BeginWarning("##notes", em * 6.6f);
        ImGui::TextColored(COLOR_SELECTION, "%s", _LC("TerrainEditor", "Please note"));
        ImGui::BulletText("%s", _LC("TerrainEditor", "The colours and the mood of the map change"));
        ImGui::BulletText("%s", _LC("TerrainEditor", "Only Rods Reforged shows PBR grounds"));
        ImGui::BulletText("%s", _LC("TerrainEditor", "An installed map stays as it is, saving makes a project"));
        EndWarning();
        ImGui::TextDisabled("%s", _LC("TerrainEditor", "How the grounds blend into each other stays as it was painted."));

        const ImVec2 third(ColumnWidth(3), 0.f);
        if (ImGui::Button(_LC("TerrainEditor", "Reset suggestions"), third))
            converter.UseSuggestions();
        ImGui::SameLine();
        const bool is_cancelled = ImGui::Button(_LC("TerrainEditor", "Cancel"), third);
        ImGui::SameLine();
        if (Toggle(_LC("TerrainEditor", "Change ..."), true, third))
            m_dialog = Dialog::GROUND_APPLY;
        if (is_cancelled)
            editor->SetMode(TerrainEditorMode::PAINT);
    }
    this->EndWindow();

    if (m_dialog == Dialog::GROUND_APPLY && !App::sim_editor_pbr_warning->getBool())
    {
        m_dialog = Dialog::NONE;
        if (converter.Apply()) { editor->SetMode(TerrainEditorMode::PAINT); }
    }
}

void TerrainEditorPanel::DrawGroundWarnings()
{
    TerrainEditor* editor = GetEditor();
    TerrainGroundConverter& converter = editor->GetGroundConverter();
    const float em = ImGui::GetFontSize();
    std::vector<TerrainGroundConverter::Row> const& rows = converter.GetRows();
    if (!converter.IsOpen() || (m_dialog == Dialog::GROUND_PICTURE && m_picture_row >= static_cast<int>(rows.size())))
    {
        m_dialog = Dialog::NONE;
        return;
    }

    if (m_dialog == Dialog::GROUND_PICTURE)
    {
        const bool open = this->BeginDialog(_LC("TerrainEditor", "! This ground is one big picture"), 44.f);
        const float width = ColumnWidth(2), height = width * 0.6f;
        const ImVec2 start = ImGui::GetCursorScreenPos();
        ImDrawList* drawlist = ImGui::GetWindowDrawList();
        if (Ogre::TexturePtr picture = m_thumbnails.GetSwatch(rows[m_picture_row].texture))
            drawlist->AddImage(reinterpret_cast<ImTextureID>(picture->getHandle()), start, ImVec2(start.x + width, start.y + height));
        if (Ogre::TexturePtr ground = m_thumbnails.GetSwatch(fmt::format("pbr_{}.dds", m_picture_ground)))
        {
            const float tile = height / 3.f, x = start.x + width + ImGui::GetStyle().ItemSpacing.x;
            drawlist->PushClipRect(ImVec2(x, start.y), ImVec2(x + width, start.y + height), true);
            for (int i = 0; i < 18; i++)
            {
                const ImVec2 min(x + (i % 6) * tile, start.y + (i / 6) * tile);
                drawlist->AddImage(reinterpret_cast<ImTextureID>(ground->getHandle()), min, ImVec2(min.x + tile, min.y + tile));
            }
            drawlist->PopClipRect();
        }
        ImGui::Dummy(ImVec2(width, height));
        ImGui::Columns(2, nullptr, false);
        ImGui::TextWrapped("%s", _LC("TerrainEditor", "Now: roads, fields and woods may be painted into it"));
        ImGui::NextColumn();
        ImGui::TextWrapped("%s", _LC("TerrainEditor", "Replaced: all of that is gone"));
        ImGui::Columns(1);
        BeginWarning("##keep", em * 3.f);
        ImGui::TextColored(COLOR_SELECTION, "%s", _LC("TerrainEditor", "Better keep the old picture. It can be painted over with PBR grounds later."));
        EndWarning();
        const ImVec2 half(ColumnWidth(2), 0.f);
        const bool is_replaced = ImGui::Button(_LC("TerrainEditor", "Replace it anyway"), half);
        ImGui::SameLine();
        const bool is_kept = Toggle(_LC("TerrainEditor", "Keep the old picture"), true, half);
        this->EndWindow();
        if (is_replaced || is_kept || !open) { m_dialog = Dialog::NONE; }
        if (is_replaced) { converter.SetGround(m_picture_row, m_picture_ground); }
        return;
    }

    const bool open = this->BeginDialog(_LC("TerrainEditor", "! Change the grounds?"), 32.f);
    const int num_kept = static_cast<int>(std::count_if(rows.begin(), rows.end(), [](TerrainGroundConverter::Row const& row) { return row.ground.empty(); }));
    ImGui::Text(_LC("TerrainEditor", "%d textures are replaced, %d stay."), static_cast<int>(rows.size()) - num_kept, num_kept);
    std::vector<std::string> notes = { _LC("TerrainEditor", "The map looks different afterwards") };
    for (int i = 0; i < static_cast<int>(rows.size()); i++)
    {
        if (rows[i].sinking == TerrainGroundConverter::Sinking::ALWAYS)
            notes.push_back(fmt::format("{}: {}", rows[i].ground, std::string(_LC("TerrainEditor", "vehicles sink in deeper there"))));
        else if (rows[i].sinking == TerrainGroundConverter::Sinking::IF_WET)
            notes.push_back(fmt::format("{}: {}", rows[i].ground, std::string(_LC("TerrainEditor", "vehicles sink in there when it's wet"))));
        if (rows[i].is_picture && !rows[i].ground.empty())
            notes.push_back(fmt::format("{}: {}", LayerName(rows[i].texture), std::string(_LC("TerrainEditor", "what is painted on it gets lost"))));
    }
    notes.push_back(_LC("TerrainEditor", "Only Rods Reforged shows the new grounds"));
    std::sort(notes.begin() + 1, notes.end() - 1);
    notes.erase(std::unique(notes.begin(), notes.end()), notes.end());
    BeginWarning("##changes", ImGui::GetTextLineHeightWithSpacing() * notes.size() + em * 1.2f);
    for (std::string const& note : notes) { ImGui::BulletText("%s", note.c_str()); }
    EndWarning();
    ImGui::TextWrapped("%s", _LC("TerrainEditor", "It's one undo step. An installed map stays as it is, saving makes a project."));
    bool is_hidden = !App::sim_editor_pbr_warning->getBool();
    if (ImGui::Checkbox(_LC("TerrainEditor", "Don't show this again"), &is_hidden)) { App::sim_editor_pbr_warning->setVal(!is_hidden); }
    const ImVec2 half(ColumnWidth(2), 0.f);
    const bool is_cancelled = ImGui::Button(_LC("TerrainEditor", "Cancel"), half);
    ImGui::SameLine();
    const bool is_applied = Toggle(_LC("TerrainEditor", "Change"), true, half);
    this->EndWindow();
    if (is_cancelled || is_applied || !open) { m_dialog = Dialog::NONE; }
    if (is_applied && converter.Apply()) { editor->SetMode(TerrainEditorMode::PAINT); }
}

void TerrainEditorPanel::DrawGroundLine()
{
    static const float GRAB_DISTANCE = 14.f; // Pixels

    TerrainGroundConverter& converter = GetEditor()->GetGroundConverter();
    const ImVec2 screen = ImGui::GetIO().DisplaySize, mouse = ImGui::GetIO().MousePos;
    const float em = ImGui::GetFontSize();
    const float x = converter.line * screen.x;
    const bool is_near = std::abs(mouse.x - x) < GRAB_DISTANCE && !ImGui::GetIO().WantCaptureMouse && !this->IsDialogOpen();
    if (is_near && ImGui::IsMouseClicked(0)) { m_is_line_dragged = true; }
    if (!ImGui::IsMouseDown(0)) { m_is_line_dragged = false; }
    if (m_is_line_dragged) { converter.line = Ogre::Math::Clamp(mouse.x / screen.x, 0.02f, 0.98f); }

    ImDrawList* drawlist = GetImDummyFullscreenWindow("RoR_TerrainGroundLine");
    const ImU32 white = IM_COL32(255, 255, 255, 255), dark = IM_COL32(20, 20, 20, 225);
    const ImVec2 handle(x, screen.y * 0.55f);
    const float radius = (is_near || m_is_line_dragged) ? em * 1.3f : em * 1.1f;
    drawlist->AddLine(ImVec2(x, 0.f), ImVec2(x, screen.y), white, 3.f);
    drawlist->AddCircleFilled(handle, radius, white, 32);
    for (float side : { -1.f, 1.f })
    {
        drawlist->AddTriangleFilled(ImVec2(handle.x + side * em * 0.75f, handle.y), ImVec2(handle.x + side * em * 0.2f, handle.y - em * 0.4f),
            ImVec2(handle.x + side * em * 0.2f, handle.y + em * 0.4f), dark);
    }
    auto draw_label = [&](std::string const& text, bool is_left)
    {
        const ImVec2 size = ImGui::CalcTextSize(text.c_str());
        const ImVec2 min(is_left ? x - size.x - em * 2.f : x + em, screen.y - em * 7.f);
        drawlist->AddRectFilled(min, ImVec2(min.x + size.x + em, min.y + size.y + em * 0.8f), dark);
        drawlist->AddText(ImVec2(min.x + em * 0.5f, min.y + em * 0.4f), white, text.c_str());
    };
    draw_label(_LC("TerrainEditor", "Before"), true);
    draw_label(_LC("TerrainEditor", "With PBR grounds"), false);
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

void TerrainEditorPanel::UpdateObjectList()
{
    TerrainObjectPlacer& placer = GetEditor()->GetPlacer();
    std::vector<std::string> const& names = placer.GetObjectNames();
    if (placer.GetObjectListId() == m_object_list_id)
        return;

    m_object_list_id = placer.GetObjectListId();
    m_objects.clear();
    m_objects_in_category.fill(0);
    const std::vector<std::string> buildings = TerrainObjectPlacer::GetOwnObjectNames(TerrainObjectPlacer::BUILDINGS_FOLDER); // Sorted
    for (std::string const& name : names)
    {
        Object object = { name, name, 0u };
        Ogre::StringUtil::toLowerCase(object.search_text);
        for (int c = 0; c < CATEGORY_COUNT; c++)
        {
            const bool is_in_category = c == CATEGORY_ALL || IsInCategory(object.search_text, c)
                || (c == CATEGORY_BUILDINGS && std::binary_search(buildings.begin(), buildings.end(), name))
                || (c == CATEGORY_OWN && placer.IsOwnObject(name))
                || (c == CATEGORY_MAP && placer.IsMapObject(name));
            if (is_in_category)
            {
                object.categories |= 1u << c;
                m_objects_in_category[c]++;
            }
        }
        m_objects.push_back(object);
    }
    std::sort(m_objects.begin(), m_objects.end(), [](Object const& a, Object const& b) { return a.search_text < b.search_text; });
}

void TerrainEditorPanel::DrawObjectBrowser()
{
    this->UpdateObjectList();
    static const int COLUMNS = 4, ROWS = 3; // Rows in view
    TerrainObjectPlacer& placer = GetEditor()->GetPlacer();
    const float em = ImGui::GetFontSize();
    const std::string title = fmt::format("{} - {} {}###terrain_objects",
        std::string(_LC("TerrainEditor", "Object browser")), m_objects.size(), std::string(_LC("TerrainEditor", "objects")));
    if (this->BeginToolWindow(title.c_str(), 12.6f, 38.f, /*from_right:*/false))
    {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(_LC("TerrainEditor", "Search"));
        ImGui::SameLine();
        ImGui::PushItemWidth(-1.f);
        ImGui::InputText("##search", m_search, sizeof(m_search));
        ImGui::PopItemWidth();

        const std::string categories[CATEGORY_COUNT] = {
            _LC("TerrainEditor", "All"), _LC("TerrainEditor", "Buildings"), _LC("TerrainEditor", "Airport"), _LC("TerrainEditor", "Signs"),
            _LC("TerrainEditor", "Rail"), _LC("TerrainEditor", "Road"), _LC("TerrainEditor", "Harbour"),
            _LC("TerrainEditor", "Service"), _LC("TerrainEditor", "Own"), _LC("TerrainEditor", "From this map") };
        const float right_edge = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvailWidth();
        for (int c = 0; c < CATEGORY_COUNT; c++)
        {
            const std::string label = fmt::format("{} {}", categories[c], m_objects_in_category[c]);
            const float width = ImGui::CalcTextSize(label.c_str()).x + ImGui::GetStyle().FramePadding.x * 2.f;
            if (c > 0 && ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + width < right_edge)
                ImGui::SameLine();
            if (Toggle(label.c_str(), m_category == c))
            {
                m_category = c;
            }
        }

        std::vector<std::string const*> shown;
        std::string search = m_search;
        Ogre::StringUtil::toLowerCase(search);
        for (Object const& object : m_objects)
        {
            if ((object.categories & (1u << m_category)) && object.search_text.find(search) != std::string::npos)
            {
                shown.push_back(&object.name);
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

/// For a new object or vehicle. With Ctrl + click on the slider an angle can be typed
static void DrawPlacementRotation(TerrainObjectPlacer& placer)
{
    Slider(_LC("TerrainEditor", "Rotation"), "##placement_yaw", placer.yaw, 0.f, 360.f, "%.1f\xC2\xB0");
    const ImVec2 quarter(ColumnWidth(4), 0.f);
    for (float step : { -15.f, -1.f, 1.f, 15.f })
    {
        if (step != -15.f)
            ImGui::SameLine();
        if (ImGui::Button(fmt::format("{:+.0f}", step).c_str(), quarter))
            placer.RotateFinely(step);
    }
    if (ImGui::Button(_LC("TerrainEditor", "Random"), ImVec2(-1.f, 0.f)))
        placer.yaw = Ogre::Math::RangeRandom(0.f, 360.f);
}

void TerrainEditorPanel::DrawPlacementWindow()
{
    TerrainObjectPlacer& placer = GetEditor()->GetPlacer();
    const bool is_selecting = GetEditor()->IsSelecting();
    const std::string title = is_selecting ? fmt::format("{}###terrain_placement", std::string(_LC("TerrainEditor", "Select objects")))
        : fmt::format("{}: {}###terrain_placement", std::string(_LC("TerrainEditor", "Place")), placer.object_name);
    const bool is_open = this->BeginToolWindow(title.c_str(), 1.f, 19.f, /*from_right:*/true);
    if (is_open && is_selecting)
    {
        ImGui::TextWrapped("%s", _LC("TerrainEditor", "To place an object, pick it in the list. Without one, a click selects what is already there"));
        this->DrawSelectionSettings();
    }
    else if (is_open)
    {
        DrawPlacementRotation(placer);
        ImGui::Checkbox(_LC("TerrainEditor", "Keep on the ground"), &placer.keep_on_ground);
        ImGui::Checkbox(_LC("TerrainEditor", "Tilt with the slope"), &placer.tilt_to_slope);
        ImGui::Checkbox(_LC("TerrainEditor", "Dock to roads"), &placer.snap_to_roads);
        ImGui::Checkbox(_LC("TerrainEditor", "Dock to other objects"), &placer.snap_to_objects);
        ImGui::Checkbox(_LC("TerrainEditor", "Remove trees and grass there"), &placer.clear_vegetation);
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
                        const bool afloat = entry->driveable == BOAT && App::GetGameContext()->GetTerrain()->HasWater();
                        placer.snap_to_tracks = entry->fext == "train";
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
        if (!placer.IsVehicleOnTrack())
        {
            DrawPlacementRotation(placer);
        }
        else if (ImGui::Button(_LC("TerrainEditor", "Turn around"), ImVec2(-1.f, 0.f)))
        {
            placer.Rotate(180.f); // Just turns it around
        }
        ImGui::Checkbox(_LC("TerrainEditor", "Snap to tracks (trains)"), &placer.snap_to_tracks);
        if (placer.IsVehicleOnTrack())
        {
            ImGui::TextColored(COLOR_GOOD, "%s", _LC("TerrainEditor", "Stands on the track"));
        }
        else if (placer.snap_to_tracks)
        {
            ImGui::TextWrapped("%s", _LC("TerrainEditor", "Hold it over a track"));
        }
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
    TerrainObjectPlacer const& placer = editor->GetPlacer();
    const bool is_on_track = placer.IsVehicleOnTrack();
    const float half_length = is_on_track ? 10.f : 4.f, half_width = is_on_track ? 1.5f : 1.3f;
    center = placer.GetVehiclePosition();
    const Ogre::Quaternion rotation = is_on_track ? TerrainObjectManager::CalcObjectOrientation(placer.GetVehicleRotation(), /*mode_standard:*/true)
        : Ogre::Quaternion(Ogre::Degree(placer.yaw), Ogre::Vector3::UNIT_Y);
    Ogre::TerrainGroup* terrain_group = App::GetGameContext()->GetTerrain()->getGeometryManager()->getTerrainGroup();
    auto on_ground = [&](float forward, float side)
    {
        Ogre::Vector3 point = center + rotation * Ogre::Vector3(-forward, 0.f, side); // Vehicles face -X
        if (!is_on_track) { point.y = std::max(center.y, terrain_group->getHeightAtWorldPosition(point.x, 0.f, point.z)); }
        point.y += 0.2f;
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

static void DrawBox(ImDrawList* drawlist, TerrainEditorBox const& bounds)
{
    if (!bounds.box.isFinite())
        return;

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

void TerrainEditorPanel::DrawSelectionBoxes()
{
    if (!GetEditor()->IsSelecting() || !GetEditor()->HasSelection())
        return;

    ImDrawList* drawlist = GetImDummyFullscreenWindow("RoR_TerrainSelection");
    const std::vector<TerrainEditorBox> boxes = GetEditor()->GetSelectionBoxes();
    static const size_t MAX_BOXES = 150, MAX_DOTS = 2000; // The list has room for 65536 corners
    const ImU32 color = ImGui::GetColorU32(COLOR_SELECTION);
    for (size_t i = 0; i < std::min(boxes.size(), MAX_DOTS); i++)
    {
        ImVec2 middle;
        if (boxes.size() <= MAX_BOXES)
            DrawBox(drawlist, boxes[i]);
        else if (boxes[i].box.isFinite() && ProjectToScreen(boxes[i].transform * boxes[i].box.getCenter(), middle))
            drawlist->AddCircleFilled(middle, 4.f, color, 8);
    }

    TerrainSelection const& group = GetEditor()->GetGroup();
    for (TerrainSelection::RoadPiece const& piece : group.road_pieces) { DrawRoadPiece(drawlist, piece.segments, color, IM_COL32(255, 210, 60, 70)); }
    for (TerrainRiverBuilder::RiverPtr const& river : group.waters)
    {
        static const float LIFT = 1.f; // Above the water of most rivers
        const std::vector<Ogre::Vector2> outline = TerrainRiverBuilder::GetOutline(river);
        auto get_point = [&outline](size_t i)
        {
            return Ogre::Vector3(outline[i].x, App::GetGameContext()->GetTerrain()->getHeightAt(outline[i].x, outline[i].y) + LIFT, outline[i].y);
        };
        for (size_t i = 1; i < outline.size(); i++) { DrawWorldLine(drawlist, get_point(i - 1), get_point(i), color, 4.f); }
    }
}

void TerrainEditorPanel::DrawRoadHandles()
{
    TerrainEditor* editor = GetEditor();
    if (editor->GetMode() != TerrainEditorMode::ROADS && editor->GetMode() != TerrainEditorMode::RAILWAY)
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

    if (!preview.segments.empty() || preview.refusal != TerrainRoadBuilder::Refusal::NONE)
    {
        std::string text = builder.IsRailMode()
            ? fmt::format("{} {:.1f} \xE2\x80\xB0", std::string(_LC("TerrainEditor", "Slope")), preview.slope * 1000.f)
            : fmt::format("{} {:.0f} %", std::string(_LC("TerrainEditor", "Slope")), preview.slope * 100.f);
        const float bridge_length = TerrainRoadBuilder::GetBridgeLength(preview.segments);
        if (bridge_length > 0.f)
            text += fmt::format("\n{} {:.0f} m", std::string(_LC("TerrainEditor", "Bridge")), bridge_length);
        if (preview.junction_angle > 0.f)
            text += fmt::format("\n{} {:.0f}\xC2\xB0", std::string(_LC("TerrainEditor", "Junction")), preview.junction_angle);
        if (preview.refused_radius > 0.f)
            text += fmt::format("\n{}: {:.0f} m, {} {:.0f} m", std::string(_LC("TerrainEditor", "Too tight at the mouse")), preview.refused_radius,
                std::string(_LC("TerrainEditor", "possible from")), builder.settings.curve_radius);
        if (preview.is_too_steep)
            text += std::string("\n") + _LC("TerrainEditor", "Too steep");
        else if (preview.refusal == TerrainRoadBuilder::Refusal::CROSSING)
            text += std::string("\n") + _LC("TerrainEditor", "No level crossing possible here (height or angle)");
        else if (preview.refusal == TerrainRoadBuilder::Refusal::NO_STRAIGHT_TRACK)
            text += std::string("\n") + _LC("TerrainEditor", "A turnout needs 27 m of straight track on the ground");
        else if (preview.refusal == TerrainRoadBuilder::Refusal::NARROW_ANGLE)
            text += std::string("\n") + _LC("TerrainEditor", "No room for a fork here; set junctions to \"Turn off\"");
        else if (!preview.is_possible)
            text += std::string("\n") + _LC("TerrainEditor", "Not enough room");
        const ImVec2 pos(ImGui::GetIO().MousePos.x + ImGui::GetFontSize() * 2.f, ImGui::GetIO().MousePos.y);
        const ImVec2 size = ImGui::CalcTextSize(text.c_str());
        drawlist->AddRectFilled(ImVec2(pos.x - 6.f, pos.y - 4.f), ImVec2(pos.x + size.x + 6.f, pos.y + size.y + 4.f), IM_COL32(15, 15, 15, 230));
        drawlist->AddText(pos, preview.is_possible ? IM_COL32(230, 230, 230, 255) : IM_COL32(255, 130, 120, 255), text.c_str());
    }

    if (editor->GetMode() == TerrainEditorMode::RAILWAY) { this->DrawRailwayHandles(); }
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

void TerrainEditorPanel::DrawRiverHandles()
{
    static const float MIN_PIXELS = 3.f; // Far away, the sections are closer together than that

    TerrainEditor* editor = GetEditor();
    if (editor->GetMode() != TerrainEditorMode::RIVER && editor->GetMode() != TerrainEditorMode::LAKE)
        return;

    const ImU32 yellow = IM_COL32(255, 210, 60, 255), white = IM_COL32(255, 255, 255, 255);
    TerrainRiverBuilder& builder = editor->GetRiverBuilder();
    ImDrawList* drawlist = GetImDummyFullscreenWindow("RoR_TerrainRiver");
    TerrainPtr terrain = App::GetGameContext()->GetTerrain();

    // Along the river on the ground, `get_offset`: meters to the right of the middle
    auto draw_line = [&](RiverShape const& shape, ImU32 color, float thickness, bool is_dashed, auto get_offset)
    {
        ImVec2 last;
        bool has_last = false;
        int index = 0;
        for (RiverSection const& section : shape.GetSections())
        {
            const float offset = get_offset(section);
            Ogre::Vector3 place(section.position.x - section.direction.y * offset, 0.f, section.position.z + section.direction.x * offset);
            place.y = terrain->getHeightAt(place.x, place.z);
            ImVec2 screen;
            const bool is_visible = ProjectToScreen(place, screen);
            const bool is_last_section = &section == &shape.GetSections().back();
            if (is_visible && has_last && !is_last_section && Ogre::Vector2(screen.x - last.x, screen.y - last.y).squaredLength() < MIN_PIXELS * MIN_PIXELS)
                continue;
            if (is_visible && has_last && !(is_dashed && index % 2 != 0))
                drawlist->AddLine(last, screen, color, thickness);
            last = screen;
            has_last = is_visible;
            index++;
        }
    };
    auto draw_bed = [&](RiverShape const& shape)
    {
        draw_line(shape, IM_COL32(255, 255, 255, 160), 1.5f, true, [](RiverSection const& s) { return -s.half_width[0]; });
        draw_line(shape, IM_COL32(255, 255, 255, 160), 1.5f, true, [](RiverSection const& s) { return s.half_width[1]; });
        draw_line(shape, yellow, 2.5f, false, [](RiverSection const&) { return 0.f; });
        for (RiverShape const& arm : shape.GetArms()) { draw_line(arm, yellow, 1.5f, true, [](RiverSection const&) { return 0.f; }); }
    };
    // The shore is where the water is, not on the ground below
    auto draw_shore = [&](std::vector<Ogre::Vector2> const& shore, ImU32 color, float thickness, bool is_dashed, float water)
    {
        ImVec2 last;
        bool has_last = false;
        for (size_t i = 0; i <= shore.size() && shore.size() > 1; i++)
        {
            Ogre::Vector2 const& place = shore[i % shore.size()];
            ImVec2 screen;
            const bool is_visible = ProjectToScreen(Ogre::Vector3(place.x, std::max(water, terrain->getHeightAt(place.x, place.y)), place.y), screen);
            if (is_visible && has_last && i < shore.size() && Ogre::Vector2(screen.x - last.x, screen.y - last.y).squaredLength() < MIN_PIXELS * MIN_PIXELS)
                continue;
            if (is_visible && has_last && !(is_dashed && i % 4 >= 2)) { drawlist->AddLine(last, screen, color, thickness); }
            last = screen;
            has_last = is_visible;
        }
    };
    if (!builder.GetShorePreview().empty())
    {
        draw_shore(builder.GetShorePreview(), IM_COL32(110, 220, 110, 255), 2.5f, true, std::numeric_limits<float>::lowest());
    }
    else if (LakeShape const* lake = builder.GetLake())
    {
        draw_shore(lake->GetShore().GetPoints(), yellow, 2.5f, false, lake->GetWaterHeight());
        ImVec2 screen;
        Ogre::Vector2 const& lowest = lake->GetLowestPlace();
        if (ProjectToScreen(Ogre::Vector3(lowest.x, terrain->getHeightAt(lowest.x, lowest.y), lowest.y), screen))
        {
            const std::string text = fmt::format("{} {:.1f} m", _LC("TerrainEditor", "Lowest place of the shore:"), lake->GetLowestShore());
            drawlist->AddCircle(screen, 6.f, yellow, 24, 2.f);
            drawlist->AddText(ImVec2(screen.x + 12.f, screen.y - ImGui::GetFontSize() * 0.5f), yellow, text.c_str());
        }
    }

    RiverShape const& preview = builder.GetPreview();
    if (!preview.GetSections().empty())
    {
        draw_bed(preview);
    }
    else if (RiverShape const* shape = builder.GetShape())
    {
        draw_line(*shape, IM_COL32(255, 255, 255, 215), 2.f, false, [](RiverSection const& s) { return -s.edge[0]; });
        draw_line(*shape, IM_COL32(255, 255, 255, 215), 2.f, false, [](RiverSection const& s) { return s.edge[1]; });
        draw_bed(*shape);
    }

    for (TerrainRiverBuilder::Handle const& handle : builder.GetHandles())
    {
        ImVec2 center;
        const Ogre::Vector3 place(handle.position.x, terrain->getHeightAt(handle.position.x, handle.position.y), handle.position.y);
        if (!ProjectToScreen(place, center))
            continue;

        const float radius = (handle.is_current ? 8.f : 6.f) + (handle.is_hovered ? 3.f : 0.f);
        drawlist->AddCircleFilled(center, radius + 2.f, IM_COL32(20, 20, 20, 220), 24);
        drawlist->AddCircleFilled(center, radius, handle.is_hovered || handle.is_selected ? white : yellow, 24);
        if (handle.is_selected)
        {
            drawlist->AddCircle(center, radius + 5.f, yellow, 32, 2.5f);
        }
    }
}

/// The current road from the side; heights are drawn larger than lengths
void TerrainEditorPanel::DrawRoadProfile()
{
    const std::vector<TerrainRoadBuilder::ProfilePoint> profile = GetEditor()->GetRoadBuilder().GetProfile();
    if (profile.size() < 2)
        return;

    const float em = ImGui::GetFontSize();
    ImGui::SetNextWindowPos(ImVec2(em * 0.85f, ImGui::GetIO().DisplaySize.y - em * 14.f), ImGuiCond_FirstUseEver);
    ImGui::Begin(_LC("TerrainEditor", "Height profile"), nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse);

    const ImVec2 size(em * 19.f, em * 7.f);
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    ImGui::Dummy(size);
    ImDrawList* drawlist = ImGui::GetWindowDrawList();

    float lowest = profile.front().ground, highest = lowest;
    for (TerrainRoadBuilder::ProfilePoint const& point : profile)
    {
        lowest = std::min({ lowest, point.ground, point.road });
        highest = std::max({ highest, point.ground, point.road });
    }
    const float total = std::max(profile.back().along, 1.f);
    const float scale_x = size.x / total;
    const float scale_y = std::min(size.y * 0.6f / std::max(highest - lowest, 0.1f), scale_x * 10.f);
    const float bottom = pos.y + size.y;
    auto get_place = [&](float along, float height) { return ImVec2(pos.x + along * scale_x, bottom - em - (height - lowest) * scale_y); };

    const ImU32 earth = IM_COL32(75, 58, 42, 255), grass = IM_COL32(127, 174, 69, 255), white = IM_COL32(255, 255, 255, 255), yellow = IM_COL32(255, 210, 60, 255);
    for (size_t i = 1; i < profile.size(); i++)
    {
        const ImVec2 a = get_place(profile[i - 1].along, profile[i - 1].ground), b = get_place(profile[i].along, profile[i].ground);
        const ImVec2 corners[4] = { a, b, ImVec2(b.x, bottom), ImVec2(a.x, bottom) };
        drawlist->AddConvexPolyFilled(corners, 4, earth);
        drawlist->AddLine(a, b, grass, 3.f);
    }
    float bridge_start = -1.f, bridge_length = 0.f;
    int num_bridges = 0;
    for (size_t i = 1; i < profile.size(); i++)
    {
        const bool is_bridge = profile[i].is_bridge;
        drawlist->AddLine(get_place(profile[i - 1].along, profile[i - 1].road), get_place(profile[i].along, profile[i].road), is_bridge ? white : yellow, is_bridge ? 5.f : 2.5f);
        if (is_bridge && bridge_start < 0.f) { bridge_start = profile[i - 1].along; }
        if (bridge_start >= 0.f && (!is_bridge || i + 1 == profile.size()))
        {
            const float bridge_end = is_bridge ? profile[i].along : profile[i - 1].along;
            const std::string text = fmt::format("{:.0f} m", bridge_end - bridge_start);
            const ImVec2 middle = get_place((bridge_start + bridge_end) * 0.5f, highest);
            drawlist->AddText(ImVec2(middle.x - ImGui::CalcTextSize(text.c_str()).x * 0.5f, middle.y - em * 1.4f), white, text.c_str());
            bridge_length += bridge_end - bridge_start;
            num_bridges++;
            bridge_start = -1.f;
        }
    }

    ImGui::Text("%s %.0f m", _LC("TerrainEditor", "Length"), total);
    if (num_bridges > 0)
    {
        ImGui::SameLine();
        ImGui::TextColored(COLOR_GOOD, "%s %d (%.0f m)", _LC("TerrainEditor", "Bridges:"), num_bridges, bridge_length);
    }
    this->EndWindow();
}

/// @return True if the settings of the road were changed
bool TerrainEditorPanel::DrawJunctionSettings()
{
    TerrainRoadBuilder& builder = GetEditor()->GetRoadBuilder();
    typedef TerrainRoadBuilder::NarrowJunction NarrowJunction;
    const std::pair<NarrowJunction, std::string> kinds[] = {
        {NarrowJunction::FORK, _LC("TerrainEditor", "Fork")}, {NarrowJunction::TURN_OFF, _LC("TerrainEditor", "Turn off")},
        {NarrowJunction::NONE, _LC("TerrainEditor", "Don't connect")} };
    ImGui::Text("%s (< %d\xC2\xB0)", _LC("TerrainEditor", "Narrow junctions"), static_cast<int>(TerrainRoadBuilder::FORK_ANGLE));
    const ImVec2 half(ColumnWidth(2), 0.f);
    for (int i = 0; i < IM_ARRAYSIZE(kinds); i++)
    {
        if (i == 1)
            ImGui::SameLine();
        if (Toggle(kinds[i].second.c_str(), builder.narrow_junction == kinds[i].first, half))
            builder.narrow_junction = kinds[i].first;
    }

    const bool has_fork = builder.HasFork();
    if (has_fork)
    {
        if (!builder.CanBendForks())
            ImGui::TextDisabled("%s", _LC("TerrainEditor", "No room to turn off here"));
        else if (ImGui::Button(_LC("TerrainEditor", "Turn off instead"), ImVec2(-1.f, 0.f)))
            builder.BendForks();
    }
    bool changed = false;
    if (has_fork || builder.narrow_junction == NarrowJunction::FORK)
    {
        changed |= ImGui::CheckboxFlags(_LC("TerrainEditor", "Hatched area"), &builder.settings.fork_markings, FORK_HATCHED_AREA);
        changed |= ImGui::CheckboxFlags(_LC("TerrainEditor", "Dashed edge line"), &builder.settings.fork_markings, FORK_MAIN_EDGE);
    }
    return changed;
}

void TerrainEditorPanel::DrawRoadWindow()
{
    TerrainEditor* editor = GetEditor();
    TerrainRoadBuilder& builder = editor->GetRoadBuilder();
    if (this->BeginToolWindow(_LC("TerrainEditor", "Road building"), 12.6f, 19.f, /*from_right:*/false))
    {
        const ImVec2 half(ColumnWidth(2), 0.f);
        ProceduralObjectPtr road = builder.GetCurrentRoad();
        TerrainRoadBuilder::Settings& settings = builder.settings;
        bool changed = false;
        const bool can_have_lanes = settings.type != RoadType::ROAD_MONORAIL;
        if (can_have_lanes)
        {
            ImGui::Text("%s", _LC("TerrainEditor", "Lanes"));
            for (int lanes : { 2, 4 })
            {
                if (lanes == 4)
                    ImGui::SameLine();
                if (Toggle(fmt::format("{}##lanes", lanes).c_str(), settings.lanes == lanes, half) && settings.lanes != lanes)
                {
                    builder.SetLanes(lanes);
                    changed = true;
                }
            }
        }
        ImGui::Text("%s (%s %d)", _LC("TerrainEditor", "Type"), _LC("TerrainEditor", "points:"), road ? road->getNumPoints() : 0);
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

        changed |= Slider(_LC("TerrainEditor", "Width"), "##width", settings.width, settings.lanes == 4 ? 10.f : 2.f, 40.f, "%.0f m");
        if (can_have_lanes)
        {
            changed |= Slider(_LC("TerrainEditor", "Transition between 2 and 4 lanes"), "##lane_transition", settings.lane_transition, 10.f, 100.f, "%.0f m");
        }
        settings.curve_radius = std::max(settings.curve_radius, settings.GetMinRadius());
        changed |= Slider(_LC("TerrainEditor", "Radius"), "##radius", settings.curve_radius, settings.GetMinRadius(), 100.f, "%.0f m");
        const bool is_road_on_ground = settings.type != RoadType::ROAD_AUTOMATIC && settings.type != RoadType::ROAD_BRIDGE
            && settings.type != RoadType::ROAD_MONORAIL;
        if (is_road_on_ground)
        {
            changed |= ImGui::Checkbox(_LC("TerrainEditor", "Automatic bridges"), &settings.auto_bridges);
            if (settings.auto_bridges)
            {
                changed |= Slider(_LC("TerrainEditor", "Bridge from (above the ground)"), "##bridge_height", settings.bridge_height, 1.f, 15.f, "%.1f m");
            }
        }
        if (is_road_on_ground)
        {
            changed |= ImGui::Checkbox(_LC("TerrainEditor", "Ramps at open ends"), &settings.has_ramps);
            if (settings.has_ramps)
            {
                float percent = settings.ramp_slope * 100.f;
                changed |= Slider(_LC("TerrainEditor", "Slope of the ramps"), "##ramp_slope", percent, 3.f, 25.f, "%.0f %%");
                settings.ramp_slope = percent / 100.f;
            }
        }
        if (IsOnGround(settings.type))
        {
            changed |= this->DrawJunctionSettings();
        }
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

/// @return True if the tool was changed
bool TerrainEditorPanel::DrawRailTabs(bool is_railway)
{
    const ImVec2 half(ColumnWidth(2), 0.f);
    const bool to_kit = Toggle(_LC("TerrainEditor", "Rail kit"), !is_railway, half) && is_railway;
    ImGui::SameLine();
    const bool to_railway = Toggle(_LC("TerrainEditor", "Rails 2.0"), is_railway, half) && !is_railway;
    if (to_kit || to_railway)
    {
        m_prefers_railway = to_railway;
        GetEditor()->SetMode(to_railway ? TerrainEditorMode::RAILWAY : TerrainEditorMode::RAILS);
    }
    return to_kit || to_railway;
}

void TerrainEditorPanel::DrawRailwayWindow()
{
    TerrainEditor* editor = GetEditor();
    TerrainRoadBuilder& builder = editor->GetRoadBuilder();
    if (this->BeginToolWindow(_LC("TerrainEditor", "Rails"), 1.f, 20.f, /*from_right:*/true) && !this->DrawRailTabs(/*is_railway:*/true))
    {
        const ImVec2 half(ColumnWidth(2), 0.f), third(ColumnWidth(3), 0.f);
        ProceduralObjectPtr track = builder.GetCurrentRoad();
        TerrainRoadBuilder::Settings& settings = builder.settings;
        bool changed = false;

        ImGui::Text("%s (%s %d)", _LC("TerrainEditor", "Line"), _LC("TerrainEditor", "points:"), track ? track->getNumPoints() : 0);
        const std::pair<TerrainRoadBuilder::RailClass, std::string> classes[] = {
            {TerrainRoadBuilder::RailClass::MAIN, _LC("TerrainEditor", "Main line")},
            {TerrainRoadBuilder::RailClass::BRANCH, _LC("TerrainEditor", "Branch line")},
            {TerrainRoadBuilder::RailClass::INDUSTRIAL, _LC("TerrainEditor", "Works")} };
        for (int i = 0; i < IM_ARRAYSIZE(classes); i++)
        {
            if (i > 0) { ImGui::SameLine(); }
            if (Toggle(classes[i].second.c_str(), builder.GetRailClass() == classes[i].first, third)) { builder.SetRailClass(classes[i].first); }
        }
        const TerrainRoadBuilder::RailLimits limits = TerrainRoadBuilder::GetRailLimits(builder.GetRailClass());
        settings.curve_radius = std::max(settings.curve_radius, limits.min_radius);
        Slider(fmt::format("{} ({} {:.0f} m)", std::string(_LC("TerrainEditor", "Radius")), std::string(_LC("TerrainEditor", "at least")), limits.min_radius).c_str(),
            "##rail_radius", settings.curve_radius, limits.min_radius, 2000.f, "%.0f m", 2.f);
        float slope = builder.max_slope * 1000.f;
        Slider(fmt::format("{} ({} {:.1f} \xE2\x80\xB0)", std::string(_LC("TerrainEditor", "Steepest slope")), std::string(_LC("TerrainEditor", "at most")), limits.max_slope * 1000.f).c_str(),
            "##rail_slope", slope, 0.f, limits.max_slope * 1000.f, "%.1f \xE2\x80\xB0");
        builder.max_slope = std::min(slope / 1000.f, limits.max_slope);
        ImGui::Checkbox(_LC("TerrainEditor", "Transition curves"), &settings.has_transitions);
        ImGui::TextDisabled("%s", _LC("TerrainEditor", "These apply to the next pieces"));
        ImGui::Separator();

        changed |= ImGui::Checkbox(_LC("TerrainEditor", "Automatic bridges"), &settings.auto_bridges);
        if (settings.auto_bridges)
        {
            changed |= Slider(_LC("TerrainEditor", "Bridge from (above the ground)"), "##bridge_height", settings.bridge_height, 1.f, 15.f, "%.1f m");
        }
        changed |= ImGui::Checkbox(_LC("TerrainEditor", "Collision"), &settings.collision);
        const bool fit_now = ImGui::Checkbox(_LC("TerrainEditor", "Make embankments and cuttings"), &builder.fit_ground) && builder.fit_ground;
        if (changed && track) { builder.ApplySettings(); }
        if (fit_now) { builder.FitCurrentRoad(); }

        if (builder.CanPlaceTurnout())
        {
            ImGui::Separator();
            ImGui::TextUnformatted(_LC("TerrainEditor", "Turnout in the selected piece"));
            const bool to_left = ImGui::Button(_LC("TerrainEditor", "To the left"), half);
            ImGui::SameLine();
            const bool to_right = ImGui::Button(_LC("TerrainEditor", "To the right"), half);
            ImGui::Checkbox(_LC("TerrainEditor", "In the other direction"), &m_is_turnout_reversed);
            if (to_left || to_right) { m_has_turnout_failed = !builder.PlaceTurnout(to_left, m_is_turnout_reversed); }
            if (m_has_turnout_failed)
            {
                ImGui::TextColored(COLOR_UNSAVED, "%s", _LC("TerrainEditor", "Needs 27 m of straight track on the ground"));
            }
        }
        else
        {
            m_has_turnout_failed = false;
            if (builder.IsTurnoutSelected())
            {
                ImGui::TextUnformatted(_LC("TerrainEditor", "Turnout"));
                ImGui::TextDisabled("%s %s / %s", _LC("TerrainEditor", "In the game, on foot beside it:"),
                    App::GetInputEngine()->getEventCommandTrimmed(EV_COMMANDS_01).c_str(), App::GetInputEngine()->getEventCommandTrimmed(EV_COMMANDS_02).c_str());
            }
            else
            {
                ImGui::TextDisabled("%s", _LC("TerrainEditor", "Click on a track, then beside it: branches off with a turnout"));
            }
        }

        const bool has_piece = !builder.GetSelectedPiece().empty();
        if (has_piece && ImGui::Button(_LC("TerrainEditor", "Delete piece"), half))
            builder.DeleteSelectedPiece();
        if (!has_piece && ImGui::Button(_LC("TerrainEditor", "Delete point"), half))
            builder.DeleteEndPoint();
        ImGui::SameLine();
        if (Toggle(_LC("TerrainEditor", "Done"), track != nullptr, half) && track)
            editor->RequestFinishRoad();
    }
    this->EndWindow();
}

/// Ends of other rails, and why the track doesn't reach the mouse
void TerrainEditorPanel::DrawRailwayHandles()
{
    const ImU32 green = IM_COL32(110, 220, 110, 255), red = IM_COL32(255, 90, 77, 255), white = IM_COL32(255, 255, 255, 255);
    TerrainRoadBuilder& builder = GetEditor()->GetRoadBuilder();
    ImDrawList* drawlist = GetImDummyFullscreenWindow("RoR_TerrainRoad");
    const Ogre::Vector3 camera = App::GetCameraManager()->GetCameraNode()->getPosition();
    for (TerrainRoadBuilder::TrackEnd const& end : builder.GetTrackEnds())
    {
        ImVec2 center;
        if (end.position.distance(camera) > 800.f || !ProjectToScreen(end.position, center))
            continue;

        const bool is_hovered = end.position == builder.GetHoveredTrackEnd().position && builder.GetHoveredTrackEnd().direction != Ogre::Vector3::ZERO;
        drawlist->AddCircleFilled(center, is_hovered ? 14.f : 9.f, IM_COL32(20, 20, 20, 220), 24);
        drawlist->AddCircleFilled(center, is_hovered ? 12.f : 7.f, is_hovered ? white : green, 24);
    }

    std::vector<Ogre::Vector3> const& refused = builder.GetPreview().refused;
    for (size_t i = 1; i < refused.size(); i += 2)
    {
        ImVec2 a, b;
        if (ProjectToScreen(refused[i - 1], a) && ProjectToScreen(refused[i], b)) { drawlist->AddLine(a, b, red, 4.f); }
    }
}

void TerrainEditorPanel::DrawRailWindow()
{
    TerrainObjectPlacer& placer = GetEditor()->GetPlacer();
    const float em = ImGui::GetFontSize();
    if (this->BeginToolWindow(_LC("TerrainEditor", "Rail kit"), 1.f, 20.f, /*from_right:*/true) && !this->DrawRailTabs(/*is_railway:*/false))
    {
        struct Piece { const char* odef; std::string label; };
        struct Group { std::string title; std::vector<Piece> pieces; };
        auto length = [](int meters) { return fmt::format("{} m", meters); };
        auto curve = [](int radius, int angle) { return fmt::format("R {} m, {}\xC2\xB0", radius, angle); };
        const Group groups[] = {
            { _LC("TerrainEditor", "Straight track"), {
                {"rail1t1mstrt", length(1)}, {"rail1t5mstrt", length(5)}, {"rail1t10mstrt", length(10)},
                {"rail1t50mstrt", length(50)}, {"rail1t100mstrt", length(100)} } },
            { _LC("TerrainEditor", "Curves"), {
                {"rail1t75r10d", curve(75, 10)}, {"rail1t75r45d", curve(75, 45)}, {"rail1t150r10d", curve(150, 10)},
                {"rail1t150r45d", curve(150, 45)}, {"rail1t500r10d", curve(500, 10)} } },
            { _LC("TerrainEditor", "Switches"), {
                {"rail1tPnt190r634dL", _LC("TerrainEditor", "Switch left")}, {"rail1tPnt190r634dR", _LC("TerrainEditor", "Switch right")} } },
            { _LC("TerrainEditor", "Station and end of track"), {
                {"railplatform1t10m", _LC("TerrainEditor", "Platform")}, {"rail1t5mstrtbuffer", _LC("TerrainEditor", "Buffer stop")} } } };

        ImGui::BeginChild("pieces", ImVec2(0.f, em * 18.f));
        const float width = ColumnWidth(2);
        for (Group const& group : groups)
        {
            ImGui::TextDisabled("%s", group.title.c_str());
            for (size_t i = 0; i < group.pieces.size(); i++)
            {
                if (i % 2 != 0)
                    ImGui::SameLine();
                const std::string name = group.pieces[i].odef;
                Ogre::TexturePtr preview;
                if (ImGui::IsRectVisible(ImVec2(width, em * 6.f)))
                    preview = m_thumbnails.Get(name);
                if (this->Card(name, group.pieces[i].label, preview, placer.IsRailInHand() && placer.rail_name == name, width, em * 4.5f))
                {
                    placer.rail_name = name;
                    placer.TakeRail();
                }
            }
            ImGui::Spacing();
        }
        ImGui::EndChild();

        ImGui::TextColored(COLOR_GOOD, "%s", _LC("TerrainEditor", "Snaps to the end of a track"));
        ImGui::TextDisabled("%s", _LC("TerrainEditor", "Across a road: becomes a level crossing"));
        Slider(_LC("TerrainEditor", "Rotation of a free piece"), "##rail_yaw", placer.yaw, 0.f, 360.f, "%.0f");
        const ImVec2 half(ColumnWidth(2), 0.f);
        if (ImGui::Button(_LC("TerrainEditor", "Mirror"), half))
            placer.MirrorRail();
        ImGui::SameLine();
        if (ImGui::Button(_LC("TerrainEditor", "Remove last piece"), half))
            placer.RemoveLast();
        if (Toggle(_LC("TerrainEditor", "Done"), placer.IsRailInHand(), ImVec2(-1.f, 0.f)) && placer.IsRailInHand())
            placer.FinishTrack();
    }
    this->EndWindow();
}

/// @param types Of trees or grass
template <typename T> static void DrawSpeciesHeader(std::vector<T>& types)
{
    const auto count = std::count_if(types.begin(), types.end(), [](T const& type) { return type.selected; });
    ImGui::Text("%s: %d", _LC("TerrainEditor", "Selected species"), static_cast<int>(count));
    if (ImGui::Button(_LC("TerrainEditor", "Deselect all"), ImVec2(-1.f, 0.f)))
    {
        for (T& type : types) { type.selected = false; }
    }
}

/// From above, around the place: the darker the closer the trees are, a colour for each species
static void DrawForestPattern(TerrainTreePainter& painter, Ogre::Vector3 const& center, float brush_radius)
{
    static const int COLUMNS = 48, ROWS = 24;
    static const float COLORS[][3] = { {46, 110, 50}, {24, 92, 84}, {110, 112, 30}, {128, 76, 34}, {70, 78, 120}, {120, 54, 74} }; // Repeated if there are more species
    static const float GROUND[3] = { 150, 172, 104 };

    std::vector<TerrainTreePainter::TreeType const*> selected;
    for (TerrainTreePainter::TreeType const& type : painter.GetTreeTypes())
    {
        if (type.selected) { selected.push_back(&type); }
    }
    const float cell = ImGui::GetContentRegionAvail().x / COLUMNS;
    const ImVec2 corner = ImGui::GetCursorScreenPos(), size(cell * COLUMNS, cell * ROWS);
    ImGui::Dummy(size);
    const float width = std::max(painter.pattern.size * 5.f, brush_radius * 2.5f); // In the world
    const float step = width / COLUMNS;
    ImDrawList* drawlist = ImGui::GetWindowDrawList();
    drawlist->PushClipRect(corner, ImVec2(corner.x + size.x, corner.y + size.y), true);
    for (int i = 0; i < COLUMNS * ROWS; i++)
    {
        const int column = i % COLUMNS, row = i / COLUMNS;
        const float x = center.x + (column + 0.5f - COLUMNS * 0.5f) * step, z = center.z + (row + 0.5f - ROWS * 0.5f) * step;
        const float cover = painter.pattern.GetCover(x, z);
        size_t strongest = 0;
        float highest = -1.f;
        for (size_t s = 0; s < selected.size(); s++)
        {
            const float share = painter.pattern.GetSpeciesShare(selected[s]->mesh, x, z) * ForestPattern::GetDensity(cover, selected[s]->is_bush);
            if (share > highest)
            {
                highest = share;
                strongest = s;
            }
        }
        const float strength = (cover > 0.f && !selected.empty()) ? 0.45f + 0.55f * cover : 0.f;
        float const* color = COLORS[strongest % (sizeof(COLORS) / sizeof(COLORS[0]))];
        int mixed[3];
        for (int c = 0; c < 3; c++) { mixed[c] = static_cast<int>(GROUND[c] + (color[c] - GROUND[c]) * strength); }
        const ImVec2 min(corner.x + column * cell, corner.y + row * cell);
        drawlist->AddRectFilled(min, ImVec2(min.x + cell + 0.5f, min.y + cell + 0.5f), IM_COL32(mixed[0], mixed[1], mixed[2], 255));
    }
    drawlist->AddCircle(ImVec2(corner.x + size.x * 0.5f, corner.y + size.y * 0.5f), brush_radius / step * cell, IM_COL32(255, 255, 255, 220), 48, 1.5f);
    drawlist->PopClipRect();
    ImGui::TextDisabled(_LC("TerrainEditor", "%.0f m across, around the mouse"), width);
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
        std::vector<TerrainTreePainter::TreeType>& types = painter.GetTreeTypes();
        DrawSpeciesHeader(types);
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(_LC("TerrainEditor", "Search"));
        ImGui::SameLine();
        ImGui::PushItemWidth(-1.f);
        ImGui::InputText("##tree_search", m_tree_search, sizeof(m_tree_search));
        ImGui::PopItemWidth();
        std::string search = m_tree_search;
        Ogre::StringUtil::toLowerCase(search);
        const float row_height = em * 5.4f + ImGui::GetStyle().ItemSpacing.y; // See `Card()`
        ImGui::BeginChild("##species", ImVec2(0.f, row_height * 3.f + ImGui::GetTextLineHeightWithSpacing()));
        const float width = ColumnWidth(3);
        for (const bool bushes : {false, true})
        {
            int column = 0;
            for (TerrainTreePainter::TreeType& type : types)
            {
                std::string search_text = type.name + " " + type.mesh;
                Ogre::StringUtil::toLowerCase(search_text);
                if (type.is_bush != bushes || search_text.find(search) == std::string::npos)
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
        if (Toggle(_LC("TerrainEditor", "Evenly"), !painter.is_natural, half))
            painter.is_natural = false;
        ImGui::SameLine();
        if (Toggle(_LC("TerrainEditor", "Natural forest"), painter.is_natural, half))
            painter.is_natural = true;
        if (painter.is_natural)
        {
            ForestPattern& pattern = painter.pattern;
            PercentSlider(_LC("TerrainEditor", "Clearings"), "##clearings", pattern.clearings, 0.f);
            pattern.clearings = std::min(pattern.clearings, 0.9f);
            Slider(_LC("TerrainEditor", "Size of clearings and groups"), "##pattern_size", pattern.size, ForestPattern::SMALLEST, ForestPattern::LARGEST, "%.0f m", 2.f);
            PercentSlider(_LC("TerrainEditor", "Species in groups"), "##grouping", pattern.grouping, 0.f);
            GetEditor()->GetCursor(m_forest_center);
            DrawForestPattern(painter, m_forest_center, GetEditor()->GetBrush().radius);
            if (ImGui::Button(_LC("TerrainEditor", "Another pattern"), ImVec2(-1.f, 0.f)))
                pattern.variant = (pattern.variant + 1) % 100;
        }
        ImGui::TextUnformatted(_LC("TerrainEditor", "Scale from - to"));
        ImGui::PushItemWidth(-1.f);
        ImGui::DragFloatRange2("##scale", &painter.scale_min, &painter.scale_max, 0.01f, 0.2f, 3.f, "%.2f", "%.2f");
        ImGui::PopItemWidth();
        Slider(_LC("TerrainEditor", "Only up to a slope of"), "##slope", painter.max_slope, 5.f, 80.f, "%.0f");
        ImGui::Checkbox(_LC("TerrainEditor", "Rotate randomly"), &painter.random_yaw);
        ImGui::Checkbox(_LC("TerrainEditor", "Not on roads and buildings"), &painter.avoid_roads);
        ImGui::Checkbox(_LC("TerrainEditor", "Allow in water"), &painter.allow_in_water);
        ImGui::Checkbox(_LC("TerrainEditor", "Trunk collision (where the map has it)"), &painter.trunk_collision);
        ImGui::TextColored(COLOR_GOOD, "%s", _LC("TerrainEditor", "Height always follows the ground"));
    }
    this->EndWindow();
}

void TerrainEditorPanel::DrawGrassWindow()
{
    TerrainGrassPainter& painter = GetEditor()->GetGrassPainter();
    const float em = ImGui::GetFontSize();
    if (this->BeginToolWindow(_LC("TerrainEditor", "Brush: grass"), 1.f, 20.f, /*from_right:*/true))
    {
        const ImVec2 half(ColumnWidth(2), 0.f);
        if (Toggle(_LC("TerrainEditor", "Sow"), !painter.erase, half))
            painter.erase = false;
        ImGui::SameLine();
        if (Toggle(_LC("TerrainEditor", "Mow"), painter.erase, half))
            painter.erase = true;

        if (App::gfx_vegetation_mode->getEnum<GfxVegetation>() == GfxVegetation::NONE)
        {
            ImGui::TextWrapped("%s", _LC("TerrainEditor", "Vegetation is switched off in the settings, grass is invisible."));
        }
        std::vector<TerrainGrassPainter::GrassType>& types = painter.GetTypes();
        DrawSpeciesHeader(types);
        const float row_height = em * 4.6f + ImGui::GetStyle().ItemSpacing.y; // See `Card()`
        ImGui::BeginChild("##grass", ImVec2(0.f, row_height * 4.f));
        const float width = ColumnWidth(3);
        TerrainGrassPainter::GrassType const* first = nullptr;
        for (size_t i = 0; i < types.size(); i++)
        {
            TerrainGrassPainter::GrassType& type = types[i];
            if (i % 3 != 0)
                ImGui::SameLine();
            Ogre::TexturePtr preview;
            if (!type.preview.empty() && ImGui::IsRectVisible(ImVec2(width, em * 4.6f)))
                preview = m_thumbnails.GetPicture(type.preview);
            if (this->Card(type.def.material_name, type.label, preview, type.selected, width, em * 3.2f))
                type.selected = !type.selected;
            if (type.selected && first == nullptr)
                first = &type;
        }
        ImGui::EndChild();

        this->DrawBrushSettings(nullptr);
        PercentSlider(_LC("TerrainEditor", "Density"), "##density", painter.density, 5.f);

        // The grass is built again, so not on each step of the slider
        if (!m_is_grass_look_dragged && first != nullptr)
        {
            m_grass_height = first->height;
            m_grass_wind = first->wind;
        }
        float height = m_grass_height * 100.f, wind = m_grass_wind * 100.f;
        bool is_finished = Slider(_LC("TerrainEditor", "Height, on the whole map"), "##height", height,
            TerrainGrassPainter::FACTOR_MIN * 100.f, TerrainGrassPainter::FACTOR_MAX * 100.f, "%.0f %%");
        m_is_grass_look_dragged = ImGui::IsItemActive();
        is_finished |= Slider(_LC("TerrainEditor", "Wind, on the whole map"), "##wind", wind, 0.f, TerrainGrassPainter::WIND_MAX * 100.f, "%.0f %%");
        m_is_grass_look_dragged |= ImGui::IsItemActive();
        m_grass_height = Ogre::Math::Clamp(height / 100.f, TerrainGrassPainter::FACTOR_MIN, TerrainGrassPainter::FACTOR_MAX);
        m_grass_wind = Ogre::Math::Clamp(wind / 100.f, 0.f, TerrainGrassPainter::WIND_MAX);
        if (is_finished) { painter.SetLook(m_grass_height, m_grass_wind); }

        if (painter.erase)
        {
            ImGui::Checkbox(_LC("TerrainEditor", "Mow only the selected species"), &painter.only_selected);
        }
        else
        {
            ImGui::Checkbox(_LC("TerrainEditor", "Not under buildings and objects"), &painter.avoid_objects);
        }
        if (painter.HasNothingGrown())
        {
            ImGui::PushStyleColor(ImGuiCol_Text, COLOR_UNSAVED);
            ImGui::TextWrapped("%s", _LC("TerrainEditor", "Nothing grew there: the place is too steep, under water or built over."));
            ImGui::PopStyleColor();
        }
        ImGui::TextColored(COLOR_GOOD, "%s", _LC("TerrainEditor", "Roads and railways always stay free"));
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
    ImGui::TextWrapped("%s", _LC("TerrainEditor", "Left mouse: select an object, vehicle, tree, road or river"));
    ImGui::TextWrapped("%s", _LC("TerrainEditor", "Rectangle: selects all of these"));
    this->DrawSelectionSettings();
    this->EndWindow();
}

void TerrainEditorPanel::DrawSelectionSettings()
{
    TerrainEditor* editor = GetEditor();
    ImGui::TextWrapped("%s", _LC("TerrainEditor", "Draw a rectangle to select several things, Shift adds or takes away"));
    ImGui::TextWrapped("%s", _LC("TerrainEditor", "Drag the arrows or the square to move it, a ring to rotate it (Shift: steps)"));
    ImGui::Checkbox(_LC("TerrainEditor", "Dock paved areas to each other, trains to tracks"), &m_is_dock_wanted);
    if (editor->HasSelection())
    {
        ImGui::TextWrapped("%s: %s", _LC("TerrainEditor", "Selected"), editor->GetSelectionName().c_str());
        std::vector<TerrainEditorObjectPtr> objects = editor->GetSelectedObjects();
        objects.erase(std::remove_if(objects.begin(), objects.end(),
            [](TerrainEditorObjectPtr const& object) { return !TerrainObjectPlacer::CanClearVegetation(object); }), objects.end());
        if (!objects.empty())
        {
            bool clears_vegetation = std::all_of(objects.begin(), objects.end(), [](TerrainEditorObjectPtr const& object) { return object->clears_vegetation; });
            if (ImGui::Checkbox(_LC("TerrainEditor", "Remove trees and grass there"), &clears_vegetation))
            {
                editor->SetSelectionClearsVegetation(clears_vegetation);
            }
        }
        TerrainSelection const& group = editor->GetGroup();
        if (!group.road_pieces.empty() || !group.waters.empty())
        {
            ImGui::TextWrapped("%s", _LC("TerrainEditor", "Roads, rails and water can be deleted together with the rest, but stay when it's moved."));
        }
        if (ImGui::Button(_LC("TerrainEditor", "Delete")))
        {
            editor->DeleteSelection();
        }
        ImGui::SameLine();
        if (ImGui::Button(_LC("TerrainEditor", "Deselect all")))
        {
            editor->ClearSelectedObject();
        }
    }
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
    // Many trees may have to be loaded, so not on each step of the slider
    if (!m_is_view_distance_dragged) { m_view_distance = App::sim_editor_view_distance->getFloat(); }
    if (Slider(_LC("TerrainEditor", "View distance of trees and objects"), "##view_distance", m_view_distance, 1.f, 10.f, "%.1f x"))
    {
        App::sim_editor_view_distance->setVal(m_view_distance);
    }
    m_is_view_distance_dragged = ImGui::IsItemActive();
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

    if (MenuItem(_LC("TerrainEditor", "New empty map ...")))
    {
        m_map_selector.OpenNewMap();
        return true;
    }
    if (MenuItem(_LC("TerrainEditor", "Load map ...")))
    {
        m_map_selector.OpenList();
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
                m_map_selector.OpenList(entry); // Asks what to do with the changes
            else
                TerrainEditorMapSelector::LoadMap(entry, /*save_first:*/false);
            return true;
        }
    }
    ImGui::Separator();

    if (MenuItem(_LC("TerrainEditor", "Water ...")))
    {
        m_dialog = Dialog::WATER;
        return true;
    }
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

bool TerrainEditorPanel::BeginDialog(const char* title, float width_em)
{
    DimScreen();
    return BeginDialogWindow(title, ImGui::GetFontSize() * width_em, ImGui::GetIO().DisplaySize.x * 0.5f);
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
    ImGui::BulletText("%s", _LC("TerrainEditor", "Objects, vehicles, rails, trees, grass and roads (.tobj)"));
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

void TerrainEditorPanel::DrawWaterDialog()
{
    TerrainEditor* editor = GetEditor();
    TerrainPtr terrain = App::GetGameContext()->GetTerrain();
    const float em = ImGui::GetFontSize();
    const float width = em * 26.f;
    const bool open = BeginDialogWindow(_LC("TerrainEditor", "Water"), width, ImGui::GetIO().DisplaySize.x - width * 0.5f - em); // The water stays in view

    bool has_water = terrain->GetDef()->has_water;
    float height = terrain->GetDef()->water_height;
    const Ogre::Vector3 camera = App::GetCameraManager()->GetCameraNode()->getPosition();
    const float ground = terrain->getHeightAt(camera.x, camera.z);
    if (ImGui::Checkbox(_LC("TerrainEditor", "This map has water"), &has_water))
    {
        if (has_water && height <= 0.f) // Never had any
        {
            height = std::max(0.f, ground - 5.f);
        }
        editor->RequestWater(has_water, height, /*is_finished:*/true);
    }
    if (has_water)
    {
        const float max_height = std::max(static_cast<float>(terrain->getGeometryManager()->getSpec()->world_size_y), height);
        const bool is_finished = Slider(_LC("TerrainEditor", "Water level"), "##water_level", height, 0.f, max_height, "%.1f m", 2.f);
        if (is_finished || height != terrain->GetDef()->water_height)
        {
            editor->RequestWater(has_water, height, is_finished);
        }
    }
    ImGui::TextDisabled("%s: %.1f m", _LC("TerrainEditor", "Ground below the camera"), ground);
    if (App::gfx_water_mode->getEnum<GfxWaterMode>() == GfxWaterMode::NONE)
    {
        ImGui::TextColored(COLOR_UNSAVED, "%s", _LC("TerrainEditor", "Water is switched off in the game settings."));
    }
    ImGui::Spacing();
    if (ImGui::Button(_LC("TerrainEditor", "Close"), ImVec2(em * 6.f, 0.f)) || !open)
    {
        m_dialog = Dialog::NONE;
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
    switch (GetEditor()->IsSelecting() ? TerrainEditorMode::SELECT : GetEditor()->GetMode())
    {
    case TerrainEditorMode::SHAPE:
        Hint(lmb.c_str(), _LC("TerrainEditor", "apply"), true);
        Hint("Shift", _LC("TerrainEditor", "invert"));
        Hint("Ctrl + wheel", _LC("TerrainEditor", "size"));
        break;
    case TerrainEditorMode::LANDSCAPE:
        if (GetEditor()->GetLandscaper().is_whole_map)
        {
            Hint("Ctrl + Z", _LC("TerrainEditor", "undo the landscape"), true);
        }
        else
        {
            Hint(_LC("TerrainEditor", "Drag"), _LC("TerrainEditor", "draw the area"), true);
            Hint("Ctrl + Z", _LC("TerrainEditor", "undo the landscape"));
        }
        break;
    case TerrainEditorMode::RIVER:
        Hint(lmb.c_str(), _LC("TerrainEditor", "set or pick point"), true);
        Hint(_LC("TerrainEditor", "Drag"), _LC("TerrainEditor", "move point"));
        Hint("Shift + click", _LC("TerrainEditor", "remove point"));
        if (GetEditor()->GetRiverBuilder().HasRiver())
        {
            Hint(_LC("TerrainEditor", "Middle mouse"), _LC("TerrainEditor", "finish or deselect river"));
        }
        break;
    case TerrainEditorMode::LAKE:
        Hint(lmb.c_str(), GetEditor()->GetRiverBuilder().fills_hollow && !GetEditor()->GetRiverBuilder().HasRiver()
            ? _LC("TerrainEditor", "fill the hollow") : _LC("TerrainEditor", "set or pick point"), true);
        Hint(_LC("TerrainEditor", "Drag"), _LC("TerrainEditor", "move point"));
        Hint("Shift + click", _LC("TerrainEditor", "remove point"));
        if (GetEditor()->GetRiverBuilder().IsLakeFinished())
        {
            Hint("Ctrl + wheel", _LC("TerrainEditor", "water level"));
        }
        if (GetEditor()->GetRiverBuilder().HasRiver())
        {
            Hint(_LC("TerrainEditor", "Middle mouse"), _LC("TerrainEditor", "close or deselect lake"));
        }
        break;
    case TerrainEditorMode::GROUNDS:
        Hint(_LC("TerrainEditor", "Drag the line"), _LC("TerrainEditor", "compare before and after"), true);
        break;
    case TerrainEditorMode::PAINT:
        Hint(lmb.c_str(), _LC("TerrainEditor", "paint"), true);
        Hint("Shift", _LC("TerrainEditor", "erase"));
        Hint("Ctrl + wheel", _LC("TerrainEditor", "size"));
        Hint("Alt + click", _LC("TerrainEditor", "pick layer"));
        break;
    case TerrainEditorMode::OBJECTS:
        Hint(lmb.c_str(), _LC("TerrainEditor", "place"), true);
        Hint(_LC("TerrainEditor", "Wheel"), GetEditor()->GetPlacer().IsSurfaceDocked() ? _LC("TerrainEditor", "other side") : GetEditor()->GetPlacer().IsObjectSnapped()
            ? _LC("TerrainEditor", "quarter turn") : _LC("TerrainEditor", "rotate"));
        Hint("Alt + wheel", _LC("TerrainEditor", "rotate finely"));
        Hint(_LC("TerrainEditor", "Middle mouse"), _LC("TerrainEditor", "put away"));
        Hint("Ctrl + wheel", _LC("TerrainEditor", "height"));
        Hint("Del / Shift + click", _LC("TerrainEditor", "delete"));
        break;
    case TerrainEditorMode::VEHICLES:
        Hint(lmb.c_str(), _LC("TerrainEditor", "place"), true);
        Hint(_LC("TerrainEditor", "Wheel"), GetEditor()->GetPlacer().IsVehicleOnTrack() ? _LC("TerrainEditor", "turn around") : _LC("TerrainEditor", "rotate"));
        Hint("Alt + wheel", _LC("TerrainEditor", "rotate finely"));
        Hint(_LC("TerrainEditor", "Middle mouse"), _LC("TerrainEditor", "put away"));
        Hint("Del / Shift + click", _LC("TerrainEditor", "delete"));
        break;
    case TerrainEditorMode::RAILS:
        if (!GetEditor()->GetPlacer().IsRailInHand())
        {
            Hint(lmb.c_str(), _LC("TerrainEditor", "new track"), true);
            Hint("Shift + click", _LC("TerrainEditor", "delete"));
            break;
        }
        Hint(lmb.c_str(), _LC("TerrainEditor", "set piece"), true);
        if (GetEditor()->GetPlacer().IsRailSnapped())
        {
            Hint(_LC("TerrainEditor", "Wheel"), _LC("TerrainEditor", "other end"));
        }
        else
        {
            Hint(_LC("TerrainEditor", "Wheel"), _LC("TerrainEditor", "rotate"));
            Hint("Alt + wheel", _LC("TerrainEditor", "rotate finely"));
        }
        Hint(_LC("TerrainEditor", "Middle mouse"), _LC("TerrainEditor", "finish track"));
        Hint("Del / Shift + click", _LC("TerrainEditor", "delete"));
        break;
    case TerrainEditorMode::ROADS:
    case TerrainEditorMode::RAILWAY:
        if (!GetEditor()->GetRoadBuilder().GetSelectedPiece().empty())
        {
            Hint("Del", _LC("TerrainEditor", "delete piece"), true);
            if (GetEditor()->GetRoadBuilder().GetCurrentRoad())
            {
                Hint(lmb.c_str(), _LC("TerrainEditor", "on the terrain: branch off here"));
                Hint(_LC("TerrainEditor", "Double click"), _LC("TerrainEditor", "insert point"));
                Hint(_LC("TerrainEditor", "Middle mouse"), _LC("TerrainEditor", "deselect"));
            }
            break;
        }
        Hint(lmb.c_str(), _LC("TerrainEditor", "set point, pick end or piece"), true);
        Hint(_LC("TerrainEditor", "Drag"), _LC("TerrainEditor", "move point"));
        Hint("Shift + click", _LC("TerrainEditor", "remove point"));
        if (GetEditor()->GetRoadBuilder().IsBuilding())
        {
            Hint(_LC("TerrainEditor", "Middle mouse"), _LC("TerrainEditor", "finish road"));
        }
        break;
    case TerrainEditorMode::TREES:
        Hint(lmb.c_str(), _LC("TerrainEditor", "plant"), true);
        Hint("Shift", _LC("TerrainEditor", "remove"));
        Hint("Ctrl + wheel", _LC("TerrainEditor", "size"));
        break;
    case TerrainEditorMode::GRASS:
        Hint(lmb.c_str(), _LC("TerrainEditor", "sow"), true);
        Hint("Shift", _LC("TerrainEditor", "mow"));
        Hint("Ctrl + wheel", _LC("TerrainEditor", "size"));
        break;
    default:
        Hint(lmb.c_str(), _LC("TerrainEditor", "select"), true);
        Hint(_LC("TerrainEditor", "Drag"), _LC("TerrainEditor", "select several"));
        Hint("Shift", _LC("TerrainEditor", "add"));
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
    if (!editor->IsSelecting() || !editor->CanMoveSelection())
    {
        m_gizmo_axis = -1;
        m_gizmo_move = 0;
        return;
    }
    // A tree stands on the ground: it turns only about Y and moves along the others. Several objects also stay upright
    const bool is_tree = editor->IsTreeSelected(), is_upright = is_tree || editor->IsGroupSelected();
    auto can_rotate = [is_upright](int axis) { return !is_upright || axis == 1; };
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
        m_gizmo_start_rotation = editor->GetSelectionRotation();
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
                editor->DockSelection(m_gizmo_start_rotation, m_is_dock_wanted && !ImGui::GetIO().KeyShift);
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
                editor->DockSelection(m_gizmo_start_rotation, m_is_dock_wanted && m_gizmo_axis != 1 && !ImGui::GetIO().KeyShift); // Not while changing the height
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
    if (editor->IsSelecting() || !editor->GetCursor(center))
        return;

    const TerrainEditorMode mode = editor->GetMode();
    // An object tool shows the object itself instead of a ring
    if ((mode == TerrainEditorMode::OBJECTS && !editor->GetPlacer().object_name.empty())
        || (mode == TerrainEditorMode::VEHICLES && !editor->GetPlacer().vehicle_name.empty())
        || (mode == TerrainEditorMode::RAILS && editor->GetPlacer().IsRailInHand()))
        return;
    if ((mode == TerrainEditorMode::LANDSCAPE && editor->GetLandscaper().is_whole_map) || mode == TerrainEditorMode::GROUNDS)
        return;
    if ((mode == TerrainEditorMode::ROADS || mode == TerrainEditorMode::RAILWAY) && editor->GetRoadBuilder().IsMouseOnRoad())
        return;
    if ((mode == TerrainEditorMode::RIVER || mode == TerrainEditorMode::LAKE) && editor->GetRiverBuilder().IsMouseOnPoint())
        return;
    const bool uses_brush = mode == TerrainEditorMode::SHAPE || mode == TerrainEditorMode::PAINT || mode == TerrainEditorMode::TREES || mode == TerrainEditorMode::GRASS;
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
