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

#include "GUI_TerrainEditorMapSelector.h"

#include "ContentManager.h"
#include "GameContext.h"
#include "GUI_TerrainEditorWidgets.h"
#include "GUIUtils.h"
#include "Language.h"
#include "PlatformUtils.h"
#include "Terrain.h"
#include "TerrainEditorTool.h"
#include "Utils.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <iterator>

using namespace RoR;
using namespace RoR::GUI;

// Note: `_LC()` points into a temporary string. Pass it directly to a function, never store the pointer.

static bool IsTerrainLoaded()
{
    return App::app_state->getEnum<AppState>() == AppState::SIMULATION;
}

static int GetUnsavedCount()
{
    return IsTerrainLoaded() ? App::GetGameContext()->GetTerrain()->GetTerrainEditor()->GetHistory().GetUnsavedCount() : 0;
}

/// Each message is only processed if the one before was successful, i.e. if the present map could be saved
static void LeavePresentMap(std::vector<Message>& messages, bool save_first)
{
    if (!IsTerrainLoaded())
        return;

    if (save_first)
    {
        messages.push_back(Message(MSG_EDI_SAVE_TERRN_CHANGES_REQUESTED));
    }
    messages.push_back(Message(MSG_SIM_UNLOAD_TERRN_REQUESTED));
}

static void SendMessages(std::vector<Message> const& messages)
{
    App::GetGameContext()->PushMessage(messages.front());
    for (size_t i = 1; i < messages.size(); i++)
    {
        App::GetGameContext()->ChainMessage(messages[i]);
    }
}

void TerrainEditorMapSelector::LoadMap(CacheEntryPtr const& entry, bool save_first)
{
    std::vector<Message> messages;
    LeavePresentMap(messages, save_first);
    if (!entry->resource_group.empty()) // The files may have changed since they were loaded
    {
        messages.push_back(Message(MSG_EDI_RELOAD_BUNDLE_REQUESTED, new CacheEntryPtr(entry)));
    }
    messages.push_back(Message(MSG_SIM_LOAD_TERRN_REQUESTED, App::GetCacheSystem()->GetQualifiedFilename(entry)));
    messages.push_back(Message(MSG_EDI_ENTER_TERRN_EDITOR_REQUESTED));
    SendMessages(messages);
}

void TerrainEditorMapSelector::Open(Page page)
{
    if (m_page == Page::NONE)
    {
        m_thumbnails.Clear(); // Not while they are on the screen
    }
    m_page = page;
}

void TerrainEditorMapSelector::OpenList(CacheEntryPtr const& selected)
{
    this->RefreshList();
    m_selected = selected;
    m_is_delete_asked = false;
    const bool has_projects = std::any_of(m_maps.begin(), m_maps.end(), [](MapItem const& item) { return item.is_project; });
    m_filter = (has_projects && (!selected || selected->resource_bundle_type == "FileSystem")) ? MAPS_PROJECTS : MAPS_ALL;
    this->Open(Page::LIST);
    m_was_list_open = true;
}

void TerrainEditorMapSelector::OpenNewMap()
{
    m_was_list_open = (m_page == Page::LIST);
    App::GetContentManager()->AddResourcePack(ContentManager::ResourcePack::TERRAIN_EDITOR); // Pictures of the grounds
    m_name[0] = '\0';
    this->Open(Page::NEW_MAP);
}

void TerrainEditorMapSelector::GoBack()
{
    if (m_page == Page::LIST && m_is_delete_asked)
        m_is_delete_asked = false;
    else if (m_page == Page::NEW_MAP && m_was_list_open)
        m_page = Page::LIST;
    else
        this->Close();
}

bool TerrainEditorMapSelector::Draw(float min_x)
{
    m_thumbnails.NewFrame();
    switch (m_page)
    {
    case Page::LIST:    return this->DrawList(min_x);
    case Page::NEW_MAP: return this->DrawNewMap(min_x);
    default:            return false;
    }
}

void TerrainEditorMapSelector::RefreshList()
{
    m_maps.clear();
    CacheQuery query;
    query.cqy_filter_type = LT_Terrain;
    App::GetCacheSystem()->Query(query);
    for (CacheQueryResult const& result : query.cqy_results)
    {
        CacheEntryPtr const& entry = result.cqr_entry;
        MapItem item;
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
        m_maps.push_back(item);
    }
    std::sort(m_maps.begin(), m_maps.end(), [](MapItem const& a, MapItem const& b) { return a.time > b.time; });
}

static std::string FormatTime(std::time_t time)
{
    char text[40] = "";
    if (std::tm const* local = std::localtime(&time))
    {
        std::strftime(text, sizeof(text), "%Y-%m-%d %H:%M", local);
    }
    return text;
}

/// Fills the frame as far as the proportions allow
static void DrawPicture(ImDrawList* drawlist, Ogre::TexturePtr const& picture, ImVec2 const& min, ImVec2 const& max)
{
    drawlist->AddRectFilled(min, max, IM_COL32(64, 69, 76, 255));
    if (picture)
    {
        const float scale = std::min((max.x - min.x) / picture->getWidth(), (max.y - min.y) / picture->getHeight());
        const ImVec2 size(picture->getWidth() * scale, picture->getHeight() * scale);
        const ImVec2 pos((min.x + max.x - size.x) * 0.5f, (min.y + max.y - size.y) * 0.5f);
        drawlist->AddImage(reinterpret_cast<ImTextureID>(picture->getHandle()), pos, ImVec2(pos.x + size.x, pos.y + size.y));
    }
}

/// A clickable frame for whatever is drawn onto it
static bool Frame(const char* id, ImVec2 const& size, bool selected)
{
    const ImVec2 min = ImGui::GetCursorScreenPos();
    const ImVec2 max(min.x + size.x, min.y + size.y);
    const bool clicked = ImGui::InvisibleButton(id, size);
    ImDrawList* drawlist = ImGui::GetWindowDrawList();
    drawlist->AddRectFilled(min, max, selected ? IM_COL32(27, 76, 112, 255) : (ImGui::IsItemHovered() ? IM_COL32(45, 45, 45, 255) : IM_COL32(28, 28, 28, 255)));
    drawlist->AddRect(min, max, selected ? ImGui::GetColorU32(COLOR_SELECTION) : IM_COL32(51, 51, 51, 255));
    return clicked;
}

static void DrawCenteredText(ImDrawList* drawlist, float center_x, float y, ImU32 color, std::string const& text)
{
    drawlist->AddText(ImVec2(center_x - ImGui::CalcTextSize(text.c_str()).x * 0.5f, y), color, text.c_str());
}

bool TerrainEditorMapSelector::BeginPage(const char* title, float width_em, float min_x)
{
    const float em = ImGui::GetFontSize();
    const float screen_width = ImGui::GetIO().DisplaySize.x;
    const float width = std::min(em * width_em, screen_width);
    const float center_x = std::min(std::max(screen_width * 0.5f, min_x + em + width * 0.5f), screen_width - width * 0.5f);
    if (IsTerrainLoaded()) // In the main menu, the other buttons can still be used
    {
        DimScreen();
    }
    return BeginDialogWindow(title, width, center_x);
}

/// The bottom line of both pages; asks what to do with unsaved changes of the present map
TerrainEditorMapSelector::Choice TerrainEditorMapSelector::DrawButtons(const char* label, const char* label_without_saving,
    const char* label_with_saving, bool is_enabled, bool open)
{
    const float em = ImGui::GetFontSize();
    const int num_unsaved = GetUnsavedCount();
    if (num_unsaved > 0)
    {
        ImGui::TextColored(COLOR_UNSAVED, "%d %s", num_unsaved, _LC("TerrainEditor", "unsaved changes"));
    }
    ImGui::Spacing();

    if (!open)
    {
        this->Close();
    }
    const bool can_go_back = m_page == Page::NEW_MAP && m_was_list_open;
    if (ImGui::Button(can_go_back || !IsTerrainLoaded() ? _LC("TerrainEditor", "Back") : _LC("TerrainEditor", "Cancel"), ImVec2(em * 6.f, 0.f)))
    {
        this->GoBack();
    }

    Choice choice = Choice::NONE;
    const ImVec2 button(em * 12.f, 0.f);
    if (num_unsaved > 0)
    {
        AlignRight(button.x * 2.f + ImGui::GetStyle().ItemSpacing.x);
        if (ImGui::Button(label_without_saving, button))
            choice = Choice::GO;
        ImGui::SameLine();
        if (Toggle(label_with_saving, is_enabled, button))
            choice = Choice::SAVE_AND_GO;
    }
    else
    {
        AlignRight(button.x);
        if (Toggle(label, is_enabled, button))
            choice = Choice::GO;
    }
    return is_enabled ? choice : Choice::NONE;
}

void TerrainEditorMapSelector::DrawShortcuts()
{
    const float em = ImGui::GetFontSize();
    const ImVec2 size(ColumnWidth(2), em * 4.4f);
    const ImU32 text_color = ImGui::GetColorU32(ImGuiCol_Text);
    const ImU32 weak_color = ImGui::GetColorU32(ImGuiCol_TextDisabled);
    ImDrawList* drawlist = ImGui::GetWindowDrawList();

    ImVec2 pos = ImGui::GetCursorScreenPos();
    if (Frame("##new_map", size, false))
    {
        this->OpenNewMap();
    }
    ImVec2 image_max(pos.x + em * 6.6f, pos.y + size.y - 6.f);
    drawlist->AddRectFilled(ImVec2(pos.x + 6.f, pos.y + 6.f), image_max, IM_COL32(79, 116, 64, 255));
    const ImVec2 center((pos.x + 6.f + image_max.x) * 0.5f, (pos.y + 6.f + image_max.y) * 0.5f);
    drawlist->AddRectFilled(ImVec2(center.x - em * 0.8f, center.y - em * 0.12f), ImVec2(center.x + em * 0.8f, center.y + em * 0.12f), text_color);
    drawlist->AddRectFilled(ImVec2(center.x - em * 0.12f, center.y - em * 0.8f), ImVec2(center.x + em * 0.12f, center.y + em * 0.8f), text_color);
    drawlist->AddText(ImVec2(image_max.x + em, pos.y + em * 0.9f), text_color, _LC("TerrainEditor", "New empty map"));
    drawlist->AddText(ImVec2(image_max.x + em, pos.y + em * 2.3f), weak_color, _LC("TerrainEditor", "Choose size, water and ground"));

    auto latest = std::find_if(m_maps.begin(), m_maps.end(), [](MapItem const& item) { return item.is_project; });
    if (latest == m_maps.end())
        return;

    ImGui::SameLine();
    pos = ImGui::GetCursorScreenPos();
    if (Frame("##go_on", size, false))
    {
        m_selected = latest->entry;
        LoadMap(m_selected, /*save_first:*/false);
        this->Close();
    }
    image_max = ImVec2(pos.x + em * 6.6f, pos.y + size.y - 6.f);
    DrawPicture(drawlist, m_thumbnails.GetPreview(latest->entry->filecachename), ImVec2(pos.x + 6.f, pos.y + 6.f), image_max);
    drawlist->PushClipRect(pos, ImVec2(pos.x + size.x - 4.f, pos.y + size.y), true);
    const std::string title = fmt::format("{}: {}", _LC("TerrainEditor", "Go on with"), latest->entry->dname);
    drawlist->AddText(ImVec2(image_max.x + em, pos.y + em * 0.9f), text_color, title.c_str());
    const std::string time = fmt::format("{}: {}", _LC("TerrainEditor", "Last changed"), FormatTime(latest->time));
    drawlist->AddText(ImVec2(image_max.x + em, pos.y + em * 2.3f), weak_color, time.c_str());
    drawlist->PopClipRect();
}

bool TerrainEditorMapSelector::DrawListRow(MapItem const& item, float width, float height)
{
    const float em = ImGui::GetFontSize();
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const ImVec2 max(pos.x + width, pos.y + height);
    const bool selected = item.entry == m_selected;
    ImGui::PushID(item.entry->number);
    const bool clicked = Frame("##row", ImVec2(width, height), selected);
    ImGui::PopID();

    ImDrawList* drawlist = ImGui::GetWindowDrawList();
    const ImVec2 image_max(pos.x + em * 5.4f, max.y - 4.f);
    DrawPicture(drawlist, m_thumbnails.GetPreview(item.entry->filecachename), ImVec2(pos.x + 4.f, pos.y + 4.f), image_max);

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
    drawlist->AddText(ImVec2(max.x - em * 8.5f, pos.y + em * 1.1f), text_color, FormatTime(item.time).c_str());
    return clicked;
}

void TerrainEditorMapSelector::DrawDeleteQuestion(bool open)
{
    const float em = ImGui::GetFontSize();
    ImGui::PushStyleColor(ImGuiCol_Text, COLOR_UNSAVED);
    ImGui::TextWrapped("%s '%s'", _LC("TerrainEditor", "Really delete this project?"), m_selected->dname.c_str());
    ImGui::PopStyleColor();
    ImGui::TextWrapped("%s: %s", HAS_TRASH ? _LC("TerrainEditor", "Its folder goes to the recycle bin") : _LC("TerrainEditor", "Its folder is deleted for good"),
        GetShortPath(m_selected->resource_bundle_path).c_str());
    ImGui::Spacing();

    const ImVec2 button(em * 8.f, 0.f);
    ImGui::Dummy(ImVec2(0.f, 0.f));
    AlignRight(button.x * 2.f + ImGui::GetStyle().ItemSpacing.x);
    if (ImGui::Button(_LC("TerrainEditor", "Yes, delete"), button))
    {
        // Not while it's being drawn. The entry is marked as deleted then
        App::GetGameContext()->PushMessage(Message(MSG_EDI_DELETE_PROJECT_REQUESTED, new CacheEntryPtr(m_selected)));
        m_is_delete_asked = false;
    }
    ImGui::SameLine();
    if (Toggle(_LC("TerrainEditor", "No"), true, button))
    {
        m_is_delete_asked = false;
    }
    if (!open)
    {
        this->Close();
    }
}

bool TerrainEditorMapSelector::DrawList(float min_x)
{
    m_maps.erase(std::remove_if(m_maps.begin(), m_maps.end(), [](MapItem const& item) { return item.entry->deleted; }), m_maps.end());
    if (m_selected && m_selected->deleted)
    {
        m_selected = nullptr;
    }

    const float em = ImGui::GetFontSize();
    const bool is_main_menu = !IsTerrainLoaded();
    const bool open = this->BeginPage(is_main_menu ? _LC("TerrainEditor", "Terrain editor: select a map") : _LC("TerrainEditor", "Load map"),
        is_main_menu ? 62.f : 56.f, min_x);

    if (is_main_menu) // The editor has them in its 'Map' menu
    {
        this->DrawShortcuts();
        ImGui::Separator();
        if (m_page == Page::NONE)
        {
            ImGui::End();
            return true; // Going on with the latest one
        }
    }

    const int num_projects = static_cast<int>(std::count_if(m_maps.begin(), m_maps.end(), [](MapItem const& item) { return item.is_project; }));
    const int num_all = static_cast<int>(m_maps.size());
    const std::pair<std::string, int> filters[MAPS_COUNT] = {
        {_LC("TerrainEditor", "Projects"), num_projects}, {_LC("TerrainEditor", "ZIP maps"), num_all - num_projects}, {_LC("TerrainEditor", "All"), num_all} };
    for (int i = 0; i < MAPS_COUNT; i++)
    {
        if (Toggle(fmt::format("{} {}###filter{}", filters[i].first, filters[i].second, i).c_str(), m_filter == i))
        {
            m_filter = i;
        }
        ImGui::SameLine();
    }
    ImGui::TextUnformatted(_LC("TerrainEditor", "Search"));
    ImGui::SameLine();
    ImGui::PushItemWidth(-1.f);
    ImGui::InputText("##search_terrain", m_search, sizeof(m_search));
    ImGui::PopItemWidth();

    std::string search = m_search;
    Ogre::StringUtil::toLowerCase(search);
    std::vector<MapItem const*> shown;
    for (MapItem const& item : m_maps)
    {
        const bool fits = m_filter == MAPS_ALL || item.is_project == (m_filter == MAPS_PROJECTS);
        if (fits && item.search_text.find(search) != std::string::npos)
        {
            shown.push_back(&item);
        }
    }

    bool is_double_click = false;
    const float row_height = em * 3.4f;
    const float row_step = row_height + ImGui::GetStyle().ItemSpacing.y;
    ImGui::BeginChild("##terrains", ImVec2(0.f, std::min(row_step * 7.f, ImGui::GetIO().DisplaySize.y * (is_main_menu ? 0.45f : 0.55f))));
    const float width = ImGui::GetContentRegionAvailWidth();
    ImGuiListClipper clipper(static_cast<int>(shown.size()), row_step);
    while (clipper.Step())
    {
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; i++)
        {
            if (this->DrawListRow(*shown[i], width, row_height))
            {
                m_selected = shown[i]->entry;
                m_is_delete_asked = false;
            }
            if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0))
            {
                m_selected = shown[i]->entry;
                is_double_click = true;
            }
        }
    }
    clipper.End();
    ImGui::EndChild();
    ImGui::TextDisabled("%s", _LC("TerrainEditor", "A ZIP map stays unchanged. Saving it for the first time makes a project of its own."));

    if (m_is_delete_asked && m_selected)
    {
        this->DrawDeleteQuestion(open);
        ImGui::End();
        return false;
    }
    if (m_selected && m_selected->resource_bundle_type == "FileSystem")
    {
        if (!TerrainEditor::CanDeleteProject(m_selected))
            ImGui::TextDisabled("%s", _LC("TerrainEditor", "This map can't be deleted: it is open, or not in the folder 'editor_projects'."));
        else if (ImGui::Button(_LC("TerrainEditor", "Delete project ...")))
            m_is_delete_asked = true;
    }
    Choice choice = this->DrawButtons(is_main_menu ? _LC("TerrainEditor", "Open in the editor") : _LC("TerrainEditor", "Load"),
        _LC("TerrainEditor", "Load without saving"), _LC("TerrainEditor", "Save and load"), m_selected != nullptr, open);
    if (is_double_click && GetUnsavedCount() == 0)
    {
        choice = Choice::GO;
    }
    if (choice != Choice::NONE)
    {
        LoadMap(m_selected, choice == Choice::SAVE_AND_GO);
        this->Close();
    }
    ImGui::End();
    return choice != Choice::NONE;
}

/// A cut through the ground: flat, with a hollow or with a hill
static void DrawCut(ImDrawList* drawlist, ImVec2 const& min, ImVec2 const& max, float hill, float ground, float water)
{
    const float height = max.y - min.y;
    drawlist->AddRectFilled(min, max, IM_COL32(134, 180, 220, 255));
    if (water > 0.f)
    {
        drawlist->AddRectFilled(ImVec2(min.x, max.y - height * water), max, IM_COL32(47, 111, 156, 255));
    }
    const int steps = 48;
    for (int i = 0; i < steps; i++)
    {
        const float x = ((i + 0.5f) / steps - 0.5f) * 6.f; // The hill is about 2 wide
        const float top = max.y - height * (ground + hill * std::exp(-x * x * x * x));
        const float x0 = min.x + (max.x - min.x) * i / steps;
        const float x1 = min.x + (max.x - min.x) * (i + 1) / steps;
        drawlist->AddRectFilled(ImVec2(x0, top), ImVec2(x1, max.y), IM_COL32(106, 139, 69, 255));
        drawlist->AddRectFilled(ImVec2(x0, std::min(top + height * 0.12f, max.y)), ImVec2(x1, max.y), IM_COL32(113, 80, 58, 255));
    }
}

TerrainEditorMapSelector::Water TerrainEditorMapSelector::GetWater() const
{
    if (!m_new_map.has_water)
        return WATER_NONE;
    return m_new_map.water_height > m_new_map.ground_height ? WATER_SEA : WATER_LAKES;
}

void TerrainEditorMapSelector::ChooseWater(Water water)
{
    if (water == this->GetWater())
        return; // Keeps the heights

    m_new_map.has_water = water != WATER_NONE;
    if (!m_new_map.has_water || (water == this->GetWater() && m_new_map.water_height != m_new_map.ground_height))
        return;

    if (water == WATER_SEA)
    {
        m_new_map.water_height = std::min(m_new_map.ground_height + 30, NewMapRequest::MAX_HEIGHT);
        m_new_map.ground_height = std::min(m_new_map.ground_height, m_new_map.water_height - 1);
    }
    else
    {
        m_new_map.water_height = std::max(m_new_map.ground_height - 5, 0);
        m_new_map.ground_height = std::max(m_new_map.ground_height, m_new_map.water_height + 1);
    }
}

void TerrainEditorMapSelector::DrawWaterCards()
{
    const Water present = this->GetWater();
    const float em = ImGui::GetFontSize();
    const ImVec2 size(ColumnWidth(WATER_COUNT), em * 6.6f);
    const std::string titles[WATER_COUNT] = { _LC("TerrainEditor", "No water"), _LC("TerrainEditor", "Lakes"), _LC("TerrainEditor", "Sea") };
    const std::string hints[WATER_COUNT] = { _LC("TerrainEditor", "Only land"), _LC("TerrainEditor", "Dig to make lakes"), _LC("TerrainEditor", "Raise the ground for islands") };
    for (int i = 0; i < WATER_COUNT; i++)
    {
        const ImVec2 pos = ImGui::GetCursorScreenPos();
        if (Frame(fmt::format("##water{}", i).c_str(), size, present == i))
        {
            this->ChooseWater(static_cast<Water>(i));
        }
        ImDrawList* drawlist = ImGui::GetWindowDrawList();
        const ImVec2 min(pos.x + 4.f, pos.y + 4.f);
        const ImVec2 max(pos.x + size.x - 4.f, pos.y + em * 3.6f);
        switch (i)
        {
        case WATER_LAKES: DrawCut(drawlist, min, max, -0.45f, 0.6f, 0.42f); break;
        case WATER_SEA:   DrawCut(drawlist, min, max, 0.6f, 0.2f, 0.55f); break;
        default:          DrawCut(drawlist, min, max, 0.f, 0.5f, 0.f); break;
        }
        DrawCenteredText(drawlist, pos.x + size.x * 0.5f, pos.y + em * 3.8f, ImGui::GetColorU32(ImGuiCol_Text), titles[i]);
        DrawCenteredText(drawlist, pos.x + size.x * 0.5f, pos.y + em * 5.1f, ImGui::GetColorU32(ImGuiCol_TextDisabled), hints[i]);
        if (i < WATER_COUNT - 1)
        {
            ImGui::SameLine();
        }
    }
}

/// Name and number in one line, the slider below. True if changed
static bool HeightInput(const char* label, const char* id, ImVec4 const& color, int& height, float width)
{
    const float field_width = ImGui::GetFontSize() * 4.5f;
    ImGui::PushID(id);
    const float x = ImGui::GetCursorPosX();
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(color, "%s", label);
    ImGui::SameLine();
    ImGui::SetCursorPosX(x + width - field_width);
    ImGui::PushItemWidth(field_width);
    bool is_changed = ImGui::InputScalar("##number", ImGuiDataType_S32, &height, nullptr, nullptr, "%d m");
    ImGui::PopItemWidth();
    ImGui::PushItemWidth(width);
    is_changed |= ImGui::SliderInt("##slider", &height, 0, NewMapRequest::MAX_HEIGHT, "");
    ImGui::PopItemWidth();
    ImGui::PopID();
    height = std::min(std::max(height, 0), NewMapRequest::MAX_HEIGHT); // Anything can be typed in
    return is_changed;
}

/// From one height to another, with a head at the end and also at the start if there's nothing solid
static void DrawArrow(ImDrawList* drawlist, float x, float from, float to, bool both_ends)
{
    const ImU32 color = IM_COL32(255, 255, 255, 255);
    const float head = 4.f;
    drawlist->AddLine(ImVec2(x, from), ImVec2(x, to), color);
    drawlist->AddLine(ImVec2(x, to), ImVec2(x - head, to - head), color);
    drawlist->AddLine(ImVec2(x, to), ImVec2(x + head, to - head), color);
    if (both_ends)
    {
        drawlist->AddLine(ImVec2(x, from), ImVec2(x - head, from + head), color);
        drawlist->AddLine(ImVec2(x, from), ImVec2(x + head, from + head), color);
    }
}

/// A cut through the new map, the heights are to scale
static void DrawHeightsCut(ImDrawList* drawlist, ImVec2 const& min, ImVec2 const& max, NewMapRequest const& map)
{
    const ImU32 GRASS = IM_COL32(106, 139, 69, 255);
    const ImU32 GROUND_TEXT = IM_COL32(169, 208, 111, 255);
    const ImU32 WATER_TEXT = IM_COL32(142, 203, 255, 255);

    const float em = ImGui::GetFontSize();
    const float ground = static_cast<float>(map.ground_height);
    const float water = map.has_water ? static_cast<float>(map.water_height) : ground;
    const bool is_sea = water > ground;
    const float zero_y = max.y - em * 0.6f;
    const float scale = (zero_y - min.y) / std::max(std::max(ground, water) * 1.6f, 40.f); // Pixels per meter
    auto to_y = [zero_y, scale](float height) { return zero_y - height * scale; };

    // The hill with the start, or a dug lake
    const float left = min.x + em * 3.6f; // The numbers are beside it
    const float width = max.x - left;
    const float middle = is_sea ? water + 2.f : map.has_water ? water * 0.5f : ground;
    drawlist->PushClipRect(min, max, true);
    drawlist->AddRectFilled(ImVec2(left, min.y), max, IM_COL32(134, 180, 220, 255));
    if (map.has_water)
    {
        drawlist->AddRectFilled(ImVec2(left, to_y(water)), max, IM_COL32(47, 111, 156, 255));
    }
    const int steps = 96;
    for (int i = 0; i < steps; i++)
    {
        const float distance = std::abs((i + 0.5f) / steps - 0.6f);
        const float slope = std::min(std::max((distance - 0.05f) / 0.15f, 0.f), 1.f);
        const float top = to_y(ground + (middle - ground) * (1.f - slope * slope * (3.f - 2.f * slope)));
        const ImVec2 bottom_right(left + width * (i + 1) / steps, max.y);
        drawlist->AddRectFilled(ImVec2(left + width * i / steps, top), bottom_right, GRASS);
        drawlist->AddRectFilled(ImVec2(left + width * i / steps, std::min(top + em * 0.4f, zero_y)), bottom_right, IM_COL32(113, 80, 58, 255));
    }
    drawlist->AddRectFilled(ImVec2(left, zero_y), max, IM_COL32(43, 43, 43, 255));
    if (map.has_water)
    {
        drawlist->AddLine(ImVec2(left, to_y(water)), ImVec2(max.x, to_y(water)), WATER_TEXT);
    }

    // How much room there is, in lines that don't cover each other
    const float text_x = left + em * 1.6f;
    const float arrow_x = left + em * 0.9f;
    auto draw_text = [drawlist, em, text_x](float y, std::string const& text)
    {
        drawlist->AddText(ImVec2(text_x + 1.f, y - em * 0.5f + 1.f), IM_COL32(0, 0, 0, 160), text.c_str()); // It may be in front of the sky
        drawlist->AddText(ImVec2(text_x, y - em * 0.5f), IM_COL32(255, 255, 255, 255), text.c_str());
    };
    const float dig_y = std::min((to_y(ground) + zero_y) * 0.5f + em * 0.2f, zero_y - em * 0.6f);
    draw_text(dig_y,
        fmt::format(fmt::runtime(_LC("TerrainEditor", "{} m to dig down")), map.ground_height));
    if (zero_y - to_y(ground) > em)
    {
        DrawArrow(drawlist, arrow_x, to_y(ground) + em * 0.5f, zero_y - 2.f, false);
    }
    if (is_sea)
    {
        const float depth_y = std::min((to_y(water) + to_y(ground)) * 0.5f, dig_y - em * 1.1f);
        draw_text(depth_y,
            fmt::format(fmt::runtime(_LC("TerrainEditor", "{} m deep")), map.water_height - map.ground_height));
        if (to_y(ground) - to_y(water) > em)
        {
            DrawArrow(drawlist, arrow_x, to_y(water) + 3.f, to_y(ground) - 3.f, true);
        }
    }

    const ImVec2 start(left + width * (is_sea ? 0.6f : 0.85f), to_y(is_sea ? middle : ground) - 4.f);
    drawlist->AddCircleFilled(start, 4.f, IM_COL32(255, 210, 60, 255));
    drawlist->AddCircle(start, 4.5f, IM_COL32(34, 34, 34, 255));
    drawlist->AddText(ImVec2(start.x + em * 0.6f, start.y - em * 1.1f), IM_COL32(29, 29, 29, 255),
        is_sea ? _LC("TerrainEditor", "Start on the island") : _LC("TerrainEditor", "Start"));

    // The numbers move apart if the heights are close to each other
    auto draw_number = [&](float height, float text_y, ImU32 color)
    {
        const std::string text = fmt::format("{:.0f} m", height);
        drawlist->AddLine(ImVec2(left - em * 0.6f, to_y(height)), ImVec2(left, to_y(height)), color, 2.f);
        drawlist->AddText(ImVec2(left - em * 0.8f - ImGui::CalcTextSize(text.c_str()).x, text_y - em * 0.5f), color, text.c_str());
    };
    float last_y = zero_y;
    draw_number(0.f, last_y, IM_COL32(168, 168, 168, 255));
    std::pair<float, ImU32> numbers[] = { { ground, GROUND_TEXT }, { water, WATER_TEXT } };
    if (water < ground)
    {
        std::swap(numbers[0], numbers[1]);
    }
    for (std::pair<float, ImU32> const& number : numbers)
    {
        if (number.first == 0.f || (number.second == WATER_TEXT && !map.has_water))
            continue;
        last_y = std::min(to_y(number.first), last_y - em);
        draw_number(number.first, last_y, number.second);
    }
    drawlist->PopClipRect();
}

void TerrainEditorMapSelector::DrawHeights()
{
    const float em = ImGui::GetFontSize();
    const float spacing = em;
    const float available = ImGui::GetContentRegionAvailWidth();
    const float input_width = (available - spacing) * 0.42f;
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const float height = em * 8.2f;

    // At the same height, water and ground would show through each other everywhere: the moved one stops before or jumps over
    const int side = (this->GetWater() == WATER_SEA) ? 1 : -1;
    ImGui::BeginGroup();
    if (HeightInput(_LC("TerrainEditor", "Height of the ground"), "ground_height", ImVec4(0.66f, 0.82f, 0.44f, 1.f), m_new_map.ground_height, input_width)
        && m_new_map.has_water && m_new_map.ground_height == m_new_map.water_height)
    {
        m_new_map.ground_height -= side;
    }
    if (!m_new_map.has_water)
    {
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + input_width);
        ImGui::TextDisabled("%s", _LC("TerrainEditor", "Water can be added later in the 'Map' menu"));
        ImGui::PopTextWrapPos();
    }
    else if (HeightInput(_LC("TerrainEditor", "Height of the water"), "water_height", ImVec4(0.56f, 0.8f, 1.f, 1.f), m_new_map.water_height, input_width)
        && m_new_map.ground_height == m_new_map.water_height)
    {
        m_new_map.water_height += side;
    }
    ImGui::TextDisabled("%s", fmt::format(fmt::runtime(_LC("TerrainEditor", "0 to {} m above zero")), NewMapRequest::MAX_HEIGHT).c_str());
    ImGui::EndGroup();

    DrawHeightsCut(ImGui::GetWindowDrawList(), ImVec2(pos.x + input_width + spacing, pos.y), ImVec2(pos.x + available, pos.y + height), m_new_map);
    ImGui::SetCursorScreenPos(pos);
    ImGui::Dummy(ImVec2(available, height));
}

void TerrainEditorMapSelector::DrawGroundCards()
{
    const std::pair<const char*, std::string> grounds[] = { // Like in `TerrainEditor::CreateFlatMap()`
        { "grass", _LC("TerrainEditor", "Grass") }, { "sand", _LC("TerrainEditor", "Sand") }, { "rock", _LC("TerrainEditor", "Rock") },
        { "dirt", _LC("TerrainEditor", "Dirt") }, { "drygrass", _LC("TerrainEditor", "Dry grass") }, { "forest", _LC("TerrainEditor", "Leaves") },
        { "gravel", _LC("TerrainEditor", "Gravel") }, { "mud", _LC("TerrainEditor", "Mud") }, { "snow", _LC("TerrainEditor", "Snow") },
        { "ice", _LC("TerrainEditor", "Ice") }, { "asphalt", _LC("TerrainEditor", "Asphalt") }, { "concrete", _LC("TerrainEditor", "Concrete") },
        { "field", _LC("TerrainEditor", "Field") }, { "scree", _LC("TerrainEditor", "Scree") }, { "pebbles", _LC("TerrainEditor", "Pebbles") },
        { "wetsand", _LC("TerrainEditor", "Wet sand") }, { "moss", _LC("TerrainEditor", "Moss") }, { "clay", _LC("TerrainEditor", "Clay") },
        { "cobble", _LC("TerrainEditor", "Cobbles") }, { "ballast", _LC("TerrainEditor", "Ballast") }, { "autumn", _LC("TerrainEditor", "Autumn") } };
    const float em = ImGui::GetFontSize();
    const int count = static_cast<int>(std::size(grounds));
    const int columns = (count + 2) / 3; // In three rows
    const ImVec2 size(ColumnWidth(columns), em * 4.6f);
    for (int i = 0; i < count; i++)
    {
        const ImVec2 pos = ImGui::GetCursorScreenPos();
        if (Frame(fmt::format("##ground{}", i).c_str(), size, m_new_map.ground == grounds[i].first))
        {
            m_new_map.ground = grounds[i].first;
        }
        ImDrawList* drawlist = ImGui::GetWindowDrawList();
        const ImVec2 max(pos.x + size.x - 4.f, pos.y + em * 3.f);
        const std::string texture = fmt::format("{}{}.dds", App::sim_editor_pbr_ground->getBool() ? "pbr_" : "ground_", grounds[i].first);
        if (Ogre::TexturePtr picture = m_thumbnails.GetSwatch(texture))
            drawlist->AddImage(reinterpret_cast<ImTextureID>(picture->getHandle()), ImVec2(pos.x + 4.f, pos.y + 4.f), max);
        drawlist->PushClipRect(pos, ImVec2(pos.x + size.x, pos.y + size.y), true);
        DrawCenteredText(drawlist, pos.x + size.x * 0.5f, pos.y + em * 3.3f, ImGui::GetColorU32(ImGuiCol_Text), grounds[i].second);
        drawlist->PopClipRect();
        if (i % columns < columns - 1 && i < count - 1)
        {
            ImGui::SameLine();
        }
    }
}

bool TerrainEditorMapSelector::DrawNewMap(float min_x)
{
    const bool open = this->BeginPage(_LC("TerrainEditor", "New empty map"), 52.f, min_x);

    ImGui::TextUnformatted(_LC("TerrainEditor", "Name of the map"));
    ImGui::PushItemWidth(-1.f);
    ImGui::InputTextWithHint("##map_name", "FlatMap", m_name, sizeof(m_name));
    ImGui::PopItemWidth();
    ImGui::Spacing();

    ImGui::TextUnformatted(_LC("TerrainEditor", "Size"));
    const int sizes[] = { 1024, 2048, 4096, 8192 };
    const ImVec2 button(ColumnWidth(4), ImGui::GetFontSize() * 2.f);
    for (int size : sizes)
    {
        if (size != sizes[0])
            ImGui::SameLine();
        if (Toggle(fmt::format("{0} x {0} km", size / 1024).c_str(), m_new_map.size == size, button))
            m_new_map.size = size;
    }
    if (m_new_map.size > 4096)
        ImGui::TextDisabled("%s", _LC("TerrainEditor", "One height every 4 m: small ditches and edges get coarse. Loading takes longer."));
    else
        ImGui::TextDisabled("%s", _LC("TerrainEditor", "One height every 2 m"));
    ImGui::Spacing();

    ImGui::TextUnformatted(_LC("TerrainEditor", "Water"));
    this->DrawWaterCards();
    this->DrawHeights();
    ImGui::Spacing();

    ImGui::TextUnformatted(_LC("TerrainEditor", "Ground at the beginning"));
    this->DrawGroundCards();
    ImGui::TextDisabled("%s", _LC("TerrainEditor", "All of them can be painted in the editor."));
    DrawGCheckbox(App::sim_editor_pbr_ground, _LC("TerrainEditor", "PBR ground (depth, roughness and wet spots)"));

    const Choice choice = this->DrawButtons(_LC("TerrainEditor", "Create and open"),
        _LC("TerrainEditor", "Go on without saving"), _LC("TerrainEditor", "Save and go on"), /*is_enabled:*/true, open);
    if (choice != Choice::NONE)
    {
        m_new_map.name = m_name;
        m_new_map.is_pbr = App::sim_editor_pbr_ground->getBool();
        std::vector<Message> messages;
        LeavePresentMap(messages, choice == Choice::SAVE_AND_GO);
        messages.push_back(Message(MSG_EDI_NEW_FLAT_MAP_REQUESTED, new NewMapRequest(m_new_map)));
        SendMessages(messages);
        this->Close();
    }
    ImGui::End();
    return choice != Choice::NONE;
}
