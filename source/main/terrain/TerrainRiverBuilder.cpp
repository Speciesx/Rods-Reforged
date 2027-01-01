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

#include "TerrainRiverBuilder.h"

#include "Application.h"
#include "GameContext.h"
#include "Terrain.h"
#include "TerrainGeometryManager.h"
#include "TerrainHeightWriter.h"
#include "TerrainPageGrid.h"
#include "TerrainRoadBuilder.h"
#include "TerrainSculptor.h"
#include "TerrainTreePainter.h"
#include "Terrn2FileFormat.h"
#include "Wavefield.h"

#include <Terrain/OgreTerrainGroup.h>
#include <Terrain/OgreTerrainLayerBlendMap.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>
#include <limits>
#include <sstream>
#include <type_traits>

using namespace RoR;
using Ogre::Math;
using Ogre::Vector2;
using Ogre::Vector3;

static const float PICK_PIXELS = 14.f;
static const float DRAG_PIXELS = 5.f;      //!< Less is just a click
static const float MIN_DISTANCE = 3.f;     //!< Between two points
static const float BED_BLEND_LENGTH = 0.6f;  //!< Between the textures, meters
static const float BANK_BLEND_DEPTH = 0.5f;
static const float EDGE_HEIGHT = 1.f;
static const float GROUND_TOLERANCE = 0.1f; // Less deep doesn't count as river
static const float SNAP_LENGTH = 10.f;       // Meters beside a lake
static const float INSIDE_LENGTH = 5.f;      // So far in the lake is the end of a river then
static const float WHEEL_STEP = 0.25f;       // Meters
static const float WHEEL_DELAY = 0.3f;       // Seconds. A lake isn't dug again for each step of the wheel

struct TerrainRiverBuilder::RiverCommand: public TerrainEditCommand
{
    RiverCommand(RiverPtr const& changed_river, State const& old_state, State const& new_state):
        river(changed_river), before(old_state), after(new_state) {}

    void Undo() override { river->state = before; }
    void Redo() override { river->state = after; }

    RiverPtr river;
    State    before, after;
};

static std::vector<Ogre::Terrain*> GetPages()
{
    std::vector<Ogre::Terrain*> pages;
    Ogre::TerrainGroup::TerrainIterator itor = App::GetGameContext()->GetTerrain()->getGeometryManager()->getTerrainGroup()->getTerrainIterator();
    while (itor.hasMoreElements())
    {
        Ogre::Terrain* page = itor.getNext()->instance;
        if (page && page->isLoaded()) { pages.push_back(page); }
    }
    return pages;
}

static float GetGround(float x, float z)
{
    return App::GetGameContext()->GetTerrain()->getHeightAt(x, z);
}

static float GetSeaHeight()
{
    Wavefield* sea = App::GetGameContext()->GetTerrain()->getWater();
    return sea ? sea->GetStaticWaterHeight() : std::numeric_limits<float>::lowest();
}

void TerrainRiverBuilder::Update(TerrainEditorInput const& input, float dt)
{
    if (m_apply_delay > 0.f)
    {
        m_apply_delay -= dt;
        if (m_apply_delay <= 0.f) { this->ApplySettings(); }
    }
    if (m_drag_point >= 0)
    {
        if (input.held)
        {
            Vector2 const& start = m_river->state.points[m_drag_point];
            if (input.cursor_valid && (m_is_dragging || input.GetPixelDistance(Vector3(start.x, GetGround(start.x, start.y), start.y)) > DRAG_PIXELS))
            {
                m_is_dragging = true;
                m_drag_position = Vector2(input.cursor.x, input.cursor.z);
                if (!m_river->is_lake && this->IsEnd({ m_river, m_drag_point }))
                {
                    bool is_snapped = false;
                    m_drag_position = this->SnapToRiver(m_drag_position, is_snapped);
                }
            }
            this->UpdatePreview(input);
            return;
        }
        this->EndStroke();
    }
    if (input.finish)
    {
        this->FinishRiver();
    }

    m_hovered = this->FindPoint(input);
    if (input.pressed && m_is_lake_mode)
    {
        this->PressInLakeMode(input);
    }
    else if (input.pressed)
    {
        this->Press(input);
    }
    this->UpdatePreview(input);
}

void TerrainRiverBuilder::OnWheel(float direction)
{
    if (m_is_lake_mode && this->IsLakeFinished())
    {
        lake_settings.level = std::max(0.f, lake_settings.level + (direction > 0.f ? WHEEL_STEP : -WHEEL_STEP));
        lake_settings.is_level_automatic = false;
        m_apply_delay = WHEEL_DELAY;
    }
}

bool TerrainRiverBuilder::HasHandles(RiverPtr const& river) const
{
    if (river->is_lake != m_is_lake_mode)
        return false;
    return river == m_river || (river->is_lake ? river->state.lake != nullptr : river->state.points.size() > 1); // Else finished too early or removed
}

TerrainRiverBuilder::PointRef TerrainRiverBuilder::FindPoint(TerrainEditorInput const& input) const
{
    PointRef found;
    float nearest = PICK_PIXELS;
    for (RiverPtr const& river : m_rivers)
    {
        PointList const& points = river->state.points;
        if (!this->HasHandles(river))
            continue;

        for (int i = 0; i < static_cast<int>(points.size()); i++)
        {
            const float distance = input.GetPixelDistance(Vector3(points[i].x, GetGround(points[i].x, points[i].y), points[i].y));
            if (distance < nearest)
            {
                nearest = distance;
                found = { river, i };
            }
        }
    }
    return found;
}

TerrainRiverBuilder::PointRef TerrainRiverBuilder::FindRiver(Vector3 const& position, bool is_lake) const
{
    const Vector2 place(position.x, position.z);
    PointRef found;
    float nearest = std::numeric_limits<float>::max();
    for (RiverPtr const& river : m_rivers)
    {
        if (is_lake && river->state.lake && river->state.lake->IsInside(place)) { found.river = river; }
        if (is_lake || !river->state.shape)
            continue; // Finished too early or removed

        const RiverShape::Place located = river->state.shape->LocateWithArms(place);
        if (located.is_inside && located.hit.beside < nearest)
        {
            nearest = located.hit.beside;
            found.river = river;
        }
    }
    if (found.river)
    {
        PointList const& points = found.river->state.points;
        const auto point = std::min_element(points.begin(), points.end(),
            [&place](Vector2 const& a, Vector2 const& b) { return a.squaredDistance(place) < b.squaredDistance(place); });
        found.point = static_cast<int>(point - points.begin());
    }
    return found;
}

void TerrainRiverBuilder::SelectAt(Vector3 const& position)
{
    const PointRef ref = this->FindRiver(position, m_is_lake_mode);
    if (!ref.river)
        return;

    this->FinishRiver();
    this->ChooseLayers(); // For new rivers. Later it would change the layers of this one
    this->Select(ref);
    m_is_building = false;
}

bool TerrainRiverBuilder::IsEnd(PointRef const& ref) const
{
    return ref.point == 0 || ref.point == static_cast<int>(ref.river->state.points.size()) - 1;
}

void TerrainRiverBuilder::Select(PointRef const& ref)
{
    const bool is_other = m_river != ref.river;
    m_river = ref.river;
    m_selected_point = ref.point;
    if (m_river->is_lake)
    {
        if (is_other) { lake_settings = m_river->state.lake_settings; }
        m_is_building = !m_river->state.is_finished;
        m_builds_at_front = false;
        this->UpdateCut();
        return;
    }
    if (is_other) { settings = m_river->state.settings; }
    m_is_building = this->IsEnd(ref);
    m_builds_at_front = ref.point == 0 && m_river->state.points.size() > 1;
}

void TerrainRiverBuilder::MarkEnd(PointList const& points, std::vector<float>& marks, bool is_front)
{
    if (points.size() < 2)
        return;

    const size_t end = is_front ? 0 : points.size() - 1;
    const size_t next = is_front ? 1 : end - 1;
    marks[end] = marks[next] + points[next].distance(points[end]) * (is_front ? -1.f : 1.f);
}

Vector2 TerrainRiverBuilder::SnapToRiver(Vector2 const& place, bool& is_snapped) const
{
    is_snapped = false;
    for (RiverPtr const& river : m_rivers)
    {
        if (river->state.lake && river->state.lake->Locate(place).beside < SNAP_LENGTH)
        {
            is_snapped = true;
            return river->state.lake->MoveInside(place, INSIDE_LENGTH);
        }
        if (river == m_river || !river->state.shape)
            continue;

        const RiverShape::Place found = river->state.shape->Locate(place);
        if (found.is_inside)
        {
            is_snapped = true;
            return found.middle;
        }
    }
    return place;
}

void TerrainRiverBuilder::Press(TerrainEditorInput const& input)
{
    if (m_hovered.river)
    {
        this->Select(m_hovered);
        if (input.shift)
        {
            this->DeletePoint();
        }
        else
        {
            m_drag_point = m_hovered.point;
            m_is_dragging = false;
        }
        m_hovered = PointRef();
        return;
    }
    if (input.shift)
        return;

    if (!m_is_building)
    {
        m_river = std::make_shared<River>();
        m_river->state.settings = settings;
        m_river->state.seed = m_next_seed++;
        m_rivers.push_back(m_river);
        m_is_building = true;
        m_builds_at_front = false;
    }

    PointList points = m_river->state.points;
    bool is_snapped = false;
    const Vector2 place = this->SnapToRiver(Vector2(input.cursor.x, input.cursor.z), is_snapped);
    if (!points.empty() && (m_builds_at_front ? points.front() : points.back()).distance(place) < MIN_DISTANCE)
        return;

    State changed = m_river->state;
    changed.points.insert(m_builds_at_front ? changed.points.begin() : changed.points.end(), place);
    changed.marks.insert(m_builds_at_front ? changed.marks.begin() : changed.marks.end(), 0.f);
    MarkEnd(changed.points, changed.marks, m_builds_at_front);
    points = changed.points;
    this->Commit(changed);
    m_selected_point = m_builds_at_front ? 0 : static_cast<int>(points.size()) - 1;
    if (is_snapped && points.size() > 1)
    {
        m_is_building = false; // It has reached the other river or the lake
    }
}

void TerrainRiverBuilder::PressInLakeMode(TerrainEditorInput const& input)
{
    if (m_hovered.river)
    {
        const bool closes_shore = !input.shift && m_is_building && m_hovered.river == m_river && m_hovered.point == 0;
        if (!closes_shore || !this->CloseShore())
        {
            this->Select(m_hovered);
            if (input.shift)
            {
                this->DeletePoint();
            }
            else
            {
                m_drag_point = m_hovered.point;
                m_is_dragging = false;
            }
        }
        m_hovered = PointRef();
        return;
    }
    if (input.shift)
        return;

    const Vector2 place(input.cursor.x, input.cursor.z);
    if (m_river && !m_is_building)
    {
        const int piece = this->FindShorePiece(input);
        if (piece >= 0)
        {
            State changed = m_river->state;
            changed.points.insert(changed.points.begin() + piece + 1, place);
            changed.marks.push_back(0.f);
            this->Commit(changed);
            this->Select({ m_river, piece + 1 });
            return;
        }
    }
    if (!m_is_building)
    {
        m_river = std::make_shared<River>();
        m_river->is_lake = true;
        m_river->state.lake_settings = lake_settings;
        m_river->state.lake_settings.is_level_automatic = true;
        m_river->state.is_filled = fills_hollow;
        m_river->state.seed = m_next_seed++;
        // Below all rivers
        m_rivers.insert(std::find_if(m_rivers.begin(), m_rivers.end(), [](RiverPtr const& river) { return !river->is_lake; }), m_river);
    }

    State changed = m_river->state;
    if (!changed.points.empty() && changed.points.back().distance(place) < MIN_DISTANCE)
        return;
    changed.points.push_back(place);
    changed.marks.push_back(0.f);
    changed.is_finished = changed.is_filled;
    this->Commit(changed);
    this->Select({ m_river, static_cast<int>(changed.points.size()) - 1 });
}

int TerrainRiverBuilder::FindShorePiece(TerrainEditorInput const& input) const
{
    static const int STEPS = 24; // Between two points

    PointList const& points = m_river->state.points;
    if (m_river->state.is_filled || points.size() < 3)
        return -1;

    int found = -1;
    float nearest = PICK_PIXELS;
    const size_t count = points.size();
    for (size_t i = 0; i < count; i++)
    {
        const std::array<Vector2, 4> corners = { points[(i + count - 1) % count], points[i], points[(i + 1) % count], points[(i + 2) % count] };
        for (int step = 1; step < STEPS; step++)
        {
            const Vector2 place = GetCurvePoint(corners, static_cast<float>(step) / STEPS);
            const float distance = input.GetPixelDistance(Vector3(place.x, GetGround(place.x, place.y), place.y));
            if (distance < nearest)
            {
                nearest = distance;
                found = static_cast<int>(i);
            }
        }
    }
    return found;
}

void TerrainRiverBuilder::EndStroke()
{
    if (m_drag_point < 0)
        return;

    const int point = m_drag_point;
    m_drag_point = -1;
    if (m_is_dragging)
    {
        m_is_dragging = false;
        State changed = m_river->state;
        changed.points[point] = m_drag_position;
        if (!m_river->is_lake && this->IsEnd({ m_river, point })) { MarkEnd(changed.points, changed.marks, point == 0); }
        this->Commit(changed);
    }
}

void TerrainRiverBuilder::UpdatePreview(TerrainEditorInput const& input)
{
    m_preview = RiverShape();
    m_shore_preview.clear();
    if (!m_river)
        return;

    if (m_river->is_lake)
    {
        PointList shore = m_river->state.points;
        if (m_is_dragging && m_drag_point >= 0)
        {
            shore[m_drag_point] = m_drag_position;
        }
        else if (!m_is_building)
        {
            return;
        }
        else if (input.cursor_valid && !m_hovered.river)
        {
            shore.push_back(Vector2(input.cursor.x, input.cursor.z));
        }
        if (!m_river->state.is_filled) { m_shore_preview = LakeShape::MakeCurve(shore); }
        return;
    }

    State const& state = m_river->state;
    PointList points = state.points;
    std::vector<float> marks = state.marks;
    if (m_drag_point >= 0)
    {
        if (!m_is_dragging)
            return;
        points[m_drag_point] = m_drag_position;
        if (this->IsEnd({ m_river, m_drag_point })) { MarkEnd(points, marks, m_drag_point == 0); }
    }
    else if (m_is_building && input.cursor_valid && !input.shift && !m_hovered.river && !points.empty())
    {
        bool is_snapped = false;
        const Vector2 place = this->SnapToRiver(Vector2(input.cursor.x, input.cursor.z), is_snapped);
        if ((m_builds_at_front ? points.front() : points.back()).distance(place) < MIN_DISTANCE)
            return;
        points.insert(m_builds_at_front ? points.begin() : points.end(), place);
        marks.insert(m_builds_at_front ? marks.begin() : marks.end(), 0.f);
        MarkEnd(points, marks, m_builds_at_front);
    }
    else
    {
        return;
    }
    if (points.size() > 1)
    {
        RiverShape::Surroundings surroundings = this->GetSurroundings(m_river);
        surroundings.get_ground = nullptr;
        m_preview = RiverShape(points, state.settings, state.seed, marks, surroundings);
    }
}

// ------------------------------------
// File

static const char* const RIVER_FILE = "editor_rivers.dat";
static const uint32_t RIVER_FILE_MAGIC = 0x52565230; // The version is added to it
static const uint32_t RIVER_FILE_VERSION = 6; // 2: water, 3: delta, 4: its length, 5: lakes, 6: colours of the water

template <class T>
static void WriteValue(std::ostream& stream, T const& value)
{
    static_assert(std::is_trivially_copyable<T>::value, "Is written as it is in the memory");
    stream.write(reinterpret_cast<const char*>(&value), sizeof(value));
}

template <class T>
static bool ReadValue(std::istream& stream, T& value)
{
    return stream.read(reinterpret_cast<char*>(&value), sizeof(value)).good();
}

struct PageRef { Ogre::Terrain* page; int32_t x, y; };

static std::vector<PageRef> GetPageRefs()
{
    std::vector<PageRef> pages;
    Ogre::TerrainGroup::TerrainIterator itor = App::GetGameContext()->GetTerrain()->getGeometryManager()->getTerrainGroup()->getTerrainIterator();
    while (itor.hasMoreElements())
    {
        const Ogre::TerrainGroup::TerrainSlot* slot = itor.getNext();
        if (slot->instance && slot->instance->isLoaded()) { pages.push_back({ slot->instance, static_cast<int32_t>(slot->x), static_cast<int32_t>(slot->y) }); }
    }
    return pages;
}

static uint8_t ToByte(float value) { return static_cast<uint8_t>(Math::Clamp(value, 0.f, 1.f) * 255.f + 0.5f); } // Like in the saved blend maps

void TerrainRiverBuilder::WriteGround(std::ostream& stream, CarvedGround const& ground)
{
    const std::vector<PageRef> pages = GetPageRefs();
    auto write_page = [&](Ogre::Terrain* page, int size, int layer, size_t count)
    {
        const auto ref = std::find_if(pages.begin(), pages.end(), [page](PageRef const& other) { return other.page == page; });
        WriteValue(stream, ref != pages.end() ? ref->x : 0);
        WriteValue(stream, ref != pages.end() ? ref->y : 0);
        WriteValue(stream, static_cast<int32_t>(size));
        WriteValue(stream, static_cast<int32_t>(layer));
        WriteValue(stream, static_cast<uint32_t>(count));
    };
    WriteValue(stream, static_cast<uint32_t>(ground.heights.size()));
    for (auto const& pair : ground.heights)
    {
        write_page(pair.first, pair.first->getSize(), 0, pair.second.size());
        for (Carved const& vertex : pair.second) { WriteValue(stream, vertex); }
    }
    WriteValue(stream, static_cast<uint32_t>(ground.maps.size()));
    for (auto const& pair : ground.maps)
    {
        write_page(pair.first.first, pair.first.first->getLayerBlendMapSize(), pair.first.second, pair.second.size());
        for (Carved const& pixel : pair.second)
        {
            WriteValue(stream, static_cast<int32_t>(pixel.index));
            WriteValue(stream, std::array<uint8_t, 4>{ ToByte(pixel.original), ToByte(pixel.carved), static_cast<uint8_t>(pixel.edit != 0.f), 0 });
        }
    }
}

bool TerrainRiverBuilder::ReadGround(std::istream& stream, CarvedGround& ground)
{
    const std::vector<PageRef> pages = GetPageRefs();
    // The heights were rounded when they were saved. That's no change by hand
    const float height_step = App::GetGameContext()->GetTerrain()->getGeometryManager()->getSpec()->world_size_y / 65535.f + 0.0005f;

    for (bool is_height : {true, false})
    {
        uint32_t num_pages = 0;
        if (!ReadValue(stream, num_pages))
            return false;

        for (uint32_t p = 0; p < num_pages; p++)
        {
            int32_t x = 0, y = 0, size = 0, layer = 0;
            uint32_t count = 0;
            if (!ReadValue(stream, x) || !ReadValue(stream, y) || !ReadValue(stream, size) || !ReadValue(stream, layer) || !ReadValue(stream, count))
                return false;

            const auto ref = std::find_if(pages.begin(), pages.end(), [x, y](PageRef const& other) { return other.x == x && other.y == y; });
            if (ref == pages.end())
                return false;
            Ogre::Terrain* page = ref->page;
            if (is_height ? size != page->getSize() : (size != page->getLayerBlendMapSize() || layer < 1 || layer >= page->getLayerCount()))
                return false; // Not the same terrain any more

            const uint32_t max_count = static_cast<uint32_t>(size) * static_cast<uint32_t>(size);
            if (count > max_count)
                return false;
            std::vector<Carved>& list = is_height ? ground.heights[page] : ground.maps[{ page, layer }];
            list.resize(count);
            float const* blend = is_height ? nullptr : page->getLayerBlendMap(static_cast<Ogre::uint8>(layer))->getBlendPointer();
            for (Carved& carved : list)
            {
                if (is_height)
                {
                    if (!ReadValue(stream, carved))
                        return false;
                }
                else
                {
                    int32_t index = 0;
                    std::array<uint8_t, 4> values = {};
                    if (!ReadValue(stream, index) || !ReadValue(stream, values))
                        return false;
                    carved = { index, values[0] / 255.f, values[1] / 255.f, values[2] != 0 ? 1.f : 0.f };
                }
                if (carved.index < 0 || static_cast<uint32_t>(carved.index) >= max_count)
                    return false;

                if (is_height)
                {
                    const float height = page->getHeightAtPoint(carved.index % size, carved.index / size);
                    if (std::abs(height - carved.carved) < height_step) { carved.carved = height; }
                }
                else if (ToByte(blend[carved.index]) == ToByte(carved.carved))
                {
                    carved.carved = blend[carved.index];
                }
            }
        }
    }
    return true;
}

bool TerrainRiverBuilder::Save(std::string const& resource_group, std::string const& terrn2_filename) const
{
    std::vector<RiverPtr> rivers, lakes;
    for (RiverPtr const& river : m_rivers)
    {
        if (river->state.shape && river->state.ground) { rivers.push_back(river); }
        if (river->state.lake && river->state.ground) { lakes.push_back(river); }
    }
    Ogre::ResourceGroupManager& resources = Ogre::ResourceGroupManager::getSingleton();
    try
    {
        if (rivers.empty() && lakes.empty() && !resources.resourceExists(resource_group, RIVER_FILE))
            return true; // Nor did the water change

        // What isn't used isn't written, then older versions can read it, too
        const bool has_colours = std::any_of(rivers.begin(), rivers.end(), [](RiverPtr const& river) { return river->state.settings.water.colour.is_own; })
            || std::any_of(lakes.begin(), lakes.end(), [](RiverPtr const& lake) { return lake->state.lake_settings.colour.is_own; });
        const uint32_t version = has_colours ? 6 : lakes.empty() ? 4 : 5;
        std::ostringstream stream(std::ios::binary);
        WriteValue(stream, RIVER_FILE_MAGIC + version);
        WriteValue(stream, m_next_seed);
        WriteValue(stream, static_cast<uint32_t>(rivers.size()));
        for (RiverPtr const& river : rivers)
        {
            State const& state = river->state;
            RiverSettings const& s = state.settings;
            WriteValue(stream, std::array<float, 7>{ s.width.from, s.width.to, s.depth.from, s.depth.to, s.angle.from, s.angle.to, s.soft_edge });
            WriteValue(stream, std::array<int32_t, 3>{ s.only_downhill, s.bed_layer, s.bank_layer });
            WriteValue(stream, static_cast<int32_t>(s.water.exists));
            WriteValue(stream, std::array<float, 4>{ s.water.level, s.water.speed, s.water.clarity, s.water.foam });
            WriteValue(stream, std::array<int32_t, 2>{ s.has_delta, s.delta_arms });
            WriteValue(stream, s.delta_length);
            WriteValue(stream, state.seed);
            WriteValue(stream, static_cast<uint32_t>(state.points.size()));
            for (size_t i = 0; i < state.points.size(); i++) { WriteValue(stream, std::array<float, 3>{ state.points[i].x, state.points[i].y, state.marks[i] }); }
            state.shape->Write(stream);
            WriteGround(stream, *state.ground);
        }
        if (version >= 5) { WriteValue(stream, static_cast<uint32_t>(lakes.size())); }
        for (RiverPtr const& lake : lakes)
        {
            State const& state = lake->state;
            LakeSettings const& s = state.lake_settings;
            WriteValue(stream, std::array<float, 7>{ s.level, s.depth, s.angle.from, s.angle.to, s.shallow_edge, s.clarity, s.waves });
            WriteValue(stream, std::array<int32_t, 6>{ s.is_level_automatic, s.bed_layer, s.shore_layer, s.raises_ground, s.removes_trees, state.is_filled });
            WriteValue(stream, state.seed);
            WriteValue(stream, static_cast<uint32_t>(state.points.size()));
            for (Vector2 const& point : state.points) { WriteValue(stream, std::array<float, 2>{ static_cast<float>(point.x), static_cast<float>(point.y) }); }
            state.lake->Write(stream);
            WriteGround(stream, *state.ground);
        }
        if (has_colours)
        {
            auto write_colour = [&stream](WaterColour const& c) { WriteValue(stream, std::array<float, 4>{ c.is_own ? 1.f : 0.f, c.red, c.green, c.blue }); };
            for (RiverPtr const& lake : lakes) { write_colour(lake->state.lake_settings.colour); }
            for (RiverPtr const& river : rivers) { write_colour(river->state.settings.water.colour); }
        }
        const std::string data = stream.str();
        Ogre::DataStreamPtr file = resources.createResource(RIVER_FILE, resource_group, /*overwrite:*/true);
        if (file->write(data.data(), data.size()) == data.size())
            return this->SaveWater(resource_group, terrn2_filename);

        OGRE_EXCEPT(Ogre::Exception::ERR_CANNOT_WRITE_TO_FILE, std::string("Incomplete write of ") + RIVER_FILE, "TerrainRiverBuilder::Save");
    }
    catch (...)
    {
        RoR::HandleGenericException("Saving the rivers", HANDLEGENERICEXCEPTION_CONSOLE);
        return false;
    }
}

bool TerrainRiverBuilder::SaveWater(std::string const& resource_group, std::string const& terrn2_filename) const
{
    const InlandWater water = this->GetWater();
    std::string filename = App::GetGameContext()->GetTerrain()->GetDef()->rivers_file;
    if (filename.empty())
    {
        if (water.IsEmpty())
            return true;
        filename = terrn2_filename.substr(0, terrn2_filename.rfind('.')) + ".rivers";
    }

    const std::string text = water.Write();
    Ogre::DataStreamPtr file = Ogre::ResourceGroupManager::getSingleton().createResource(filename, resource_group, /*overwrite:*/true);
    if (file->write(text.data(), text.size()) != text.size())
    {
        OGRE_EXCEPT(Ogre::Exception::ERR_CANNOT_WRITE_TO_FILE, "Incomplete write of " + filename, "TerrainRiverBuilder::SaveWater");
    }
    file->close();
    return RegisterRiversFile(resource_group, terrn2_filename, filename);
}

InlandWater TerrainRiverBuilder::GetWater() const
{
    InlandWater inland = m_fixed_water;
    std::vector<RiverCourse>& courses = inland.rivers;
    for (RiverPtr const& river : m_rivers)
    {
        State const& state = river->state;
        if (state.lake)
        {
            inland.lakes.push_back({ state.lake->GetWaterHeight(), state.lake_settings.clarity, state.lake_settings.waves, state.lake->GetShore().GetPoints(),
                state.lake_settings.colour });
        }
        RiverWaterSettings const& water = state.settings.water;
        if (!state.shape || !water.exists)
            continue;

        auto add_course = [&courses, &water](RiverShape const& shape)
        {
            RiverCourse course;
            course.speed = water.speed;
            course.clarity = water.clarity;
            course.foam = water.foam;
            course.colour = water.colour;
            std::vector<RiverSection> const& sections = shape.GetSections();
            for (int i = 0; i < static_cast<int>(sections.size()); i++)
            {
                Vector3 const& bed = sections[i].position;
                course.sections.push_back({ Vector3(bed.x, shape.GetWaterHeight(i), bed.z), sections[i].edge });
            }
            if (shape.FlowsToFirst())
            {
                std::reverse(course.sections.begin(), course.sections.end());
                for (RiverCourse::Section& section : course.sections) { std::swap(section.reach[0], section.reach[1]); }
            }
            courses.push_back(course);
        };
        add_course(*state.shape);
        for (RiverShape const& arm : state.shape->GetArms()) { add_course(arm); }
    }
    return inland;
}

void TerrainRiverBuilder::ShowWater() const
{
    App::GetGameContext()->GetTerrain()->SetRivers(this->GetWater());
}

void TerrainRiverBuilder::Load(std::string const& resource_group)
{
    static const uint32_t MAX_POINTS = 10000;

    if (m_is_loaded)
        return;

    m_is_loaded = true;
    Ogre::ResourceGroupManager& resources = Ogre::ResourceGroupManager::getSingleton();
    m_fixed_water = App::GetGameContext()->GetTerrain()->GetRivers();
    if (!resources.resourceExists(resource_group, RIVER_FILE))
        return;

    std::vector<RiverPtr> rivers;
    uint32_t next_seed = 1;
    auto read = [&]
    {
        std::istringstream stream(resources.openResource(RIVER_FILE, resource_group)->getAsString(), std::ios::binary);
        uint32_t magic = 0, count = 0;
        if (!ReadValue(stream, magic) || magic <= RIVER_FILE_MAGIC || magic > RIVER_FILE_MAGIC + RIVER_FILE_VERSION
            || !ReadValue(stream, next_seed) || !ReadValue(stream, count))
            return false;

        const uint32_t version = magic - RIVER_FILE_MAGIC;
        const bool has_water = version >= 2, has_arms = version >= 3, has_delta_length = version >= 4;
        for (uint32_t r = 0; r < count; r++)
        {
            RiverPtr river = std::make_shared<River>();
            State& state = river->state;
            std::array<float, 7> values = {};
            std::array<int32_t, 3> choices = {};
            int32_t is_filled = 0; // Maps from before stay as they are
            std::array<int32_t, 2> delta = { 0, state.settings.delta_arms };
            RiverWaterSettings& water = state.settings.water;
            std::array<float, 4> look = { water.level, water.speed, water.clarity, water.foam };
            uint32_t num_points = 0;
            if (!ReadValue(stream, values) || !ReadValue(stream, choices)
                || (has_water && (!ReadValue(stream, is_filled) || !ReadValue(stream, look)))
                || (has_arms && !ReadValue(stream, delta))
                || (has_delta_length && !ReadValue(stream, state.settings.delta_length))
                || !ReadValue(stream, state.seed) || !ReadValue(stream, num_points)
                || num_points < 2 || num_points > MAX_POINTS)
                return false;

            state.settings.width = { values[0], values[1] };
            state.settings.depth = { values[2], values[3] };
            state.settings.angle = { values[4], values[5] };
            state.settings.soft_edge = values[6];
            state.settings.only_downhill = choices[0] != 0;
            state.settings.bed_layer = choices[1];
            state.settings.bank_layer = choices[2];
            water = { is_filled != 0, look[0], look[1], look[2], look[3] };
            state.settings.has_delta = delta[0] != 0;
            state.settings.delta_arms = delta[1];
            for (uint32_t i = 0; i < num_points; i++)
            {
                std::array<float, 3> point = {};
                if (!ReadValue(stream, point))
                    return false;
                state.points.push_back(Vector2(point[0], point[1]));
                state.marks.push_back(point[2]);
            }
            auto shape = std::make_shared<RiverShape>();
            auto ground = std::make_shared<CarvedGround>();
            if (!shape->Read(stream, has_water, has_arms) || shape->GetNumPoints() != static_cast<int>(num_points) || !ReadGround(stream, *ground))
                return false;
            if (!has_water) { shape->ComputeWater(state.settings); }
            state.shape = shape;
            state.ground = ground;
            rivers.push_back(river);
        }
        count = 0;
        if (version >= 5 && !ReadValue(stream, count))
            return false;
        for (uint32_t l = 0; l < count; l++)
        {
            RiverPtr river = std::make_shared<River>();
            river->is_lake = true;
            State& state = river->state;
            std::array<float, 7> values = {};
            std::array<int32_t, 6> choices = {};
            uint32_t num_points = 0;
            if (!ReadValue(stream, values) || !ReadValue(stream, choices) || !ReadValue(stream, state.seed) || !ReadValue(stream, num_points)
                || num_points < 1 || num_points > MAX_POINTS)
                return false;

            LakeSettings& s = state.lake_settings;
            s.level = values[0];
            s.depth = values[1];
            s.angle = { values[2], values[3] };
            s.shallow_edge = values[4];
            s.clarity = values[5];
            s.waves = values[6];
            s.is_level_automatic = choices[0] != 0;
            s.bed_layer = choices[1];
            s.shore_layer = choices[2];
            s.raises_ground = choices[3] != 0;
            s.removes_trees = choices[4] != 0;
            state.is_filled = choices[5] != 0;
            state.is_finished = true;
            for (uint32_t i = 0; i < num_points; i++)
            {
                std::array<float, 2> point = {};
                if (!ReadValue(stream, point))
                    return false;
                state.points.push_back(Vector2(point[0], point[1]));
                state.marks.push_back(0.f);
            }
            auto lake = std::make_shared<LakeShape>();
            auto ground = std::make_shared<CarvedGround>();
            if (!lake->Read(stream, s) || !ReadGround(stream, *ground))
                return false;
            state.lake = lake;
            state.ground = ground;
            rivers.insert(rivers.begin() + l, river); // Below all rivers
        }
        for (size_t i = 0; version >= 6 && i < rivers.size(); i++)
        {
            std::array<float, 4> values = {};
            if (!ReadValue(stream, values))
                return false;
            State& state = rivers[i]->state;
            WaterColour& colour = rivers[i]->is_lake ? state.lake_settings.colour : state.settings.water.colour;
            colour = { values[0] > 0.5f, values[1], values[2], values[3] };
        }
        return true;
    };
    try
    {
        if (read())
        {
            m_rivers = rivers; // They depend on each other, so all or none
            m_next_seed = next_seed;
            m_fixed_water = InlandWater();
        }
        else
        {
            LOG(fmt::format("[RoR|TerrainEditor] '{}' doesn't fit this terrain, its rivers and lakes can't be changed any more", RIVER_FILE));
        }
    }
    catch (...)
    {
        RoR::HandleGenericException("Loading the rivers");
    }
}

void TerrainRiverBuilder::ChooseLayers()
{
    if (m_are_layers_chosen)
        return;

    m_are_layers_chosen = true;
    const std::vector<std::string> names = m_painter.GetLayerNames();
    auto find = [&names](std::initializer_list<const char*> wanted)
    {
        for (const char* name : wanted) // The best one first
        {
            for (size_t i = 0; i < names.size(); i++)
            {
                if (names[i].find(name) != std::string::npos)
                    return static_cast<int>(i);
            }
        }
        return names.size() > 1 ? 1 : 0;
    };
    settings.bed_layer = find({ "gravel" });
    settings.bank_layer = find({ "dirt" });
    lake_settings.bed_layer = find({ "pebbles", "gravel", "sand" });
    lake_settings.shore_layer = find({ "rock", "scree", "dirt" });
}

void TerrainRiverBuilder::ApplySettings()
{
    this->EndStroke();
    m_apply_delay = 0.f;
    if (!m_river)
        return;

    State changed = m_river->state;
    changed.settings = settings;
    changed.lake_settings = lake_settings;
    if (m_river->is_lake ? !(lake_settings == m_river->state.lake_settings) : !(settings == m_river->state.settings))
    {
        this->Commit(changed);
    }
}

void TerrainRiverBuilder::DeletePoint()
{
    this->EndStroke();
    if (!m_river || m_selected_point < 0)
        return;

    State changed = m_river->state;
    changed.points.erase(changed.points.begin() + m_selected_point);
    changed.marks.erase(changed.marks.begin() + m_selected_point);
    if (m_river->is_lake && changed.points.size() < 3) { changed.is_finished = false; }
    this->Commit(changed);

    if (changed.points.empty())
    {
        this->Deselect();
        return;
    }
    const bool was_first = m_selected_point == 0;
    this->Select({ m_river, was_first ? 0 : m_selected_point - 1 });
}

bool TerrainRiverBuilder::CloseShore()
{
    if (!m_river || !m_river->is_lake || !m_is_building || m_river->state.points.size() < 3)
        return false;

    State changed = m_river->state;
    changed.is_finished = true;
    this->Commit(changed);
    this->Select({ m_river, 0 });
    return true;
}

std::vector<TerrainRiverBuilder::RiverPtr> TerrainRiverBuilder::GetWaters() const
{
    std::vector<RiverPtr> waters;
    std::copy_if(m_rivers.begin(), m_rivers.end(), std::back_inserter(waters), [](RiverPtr const& river) { return IsOnMap(river); });
    return waters;
}

std::vector<Vector2> TerrainRiverBuilder::GetOutline(RiverPtr const& river)
{
    if (river->state.lake && !river->state.lake->IsEmpty())
    {
        PointList outline = river->state.lake->GetShore().GetPoints();
        outline.push_back(outline.front());
        return outline;
    }
    if (!river->state.shape)
        return river->state.points;

    PointList outline;
    for (RiverSection const& section : river->state.shape->GetSections()) { outline.push_back(Vector2(section.position.x, section.position.z)); }
    return outline;
}

TerrainRiverBuilder::RiverPtr TerrainRiverBuilder::GetWaterAt(Vector3 const& position) const
{
    const RiverPtr river = this->FindRiver(position, /*is_lake:*/false).river;
    return river ? river : this->FindRiver(position, /*is_lake:*/true).river;
}

void TerrainRiverBuilder::DeleteWaters(std::vector<RiverPtr> const& waters)
{
    this->FinishRiver();
    this->Deselect();
    m_history.BeginGroup();
    for (RiverPtr const& river : waters)
    {
        if (!IsOnMap(river))
            continue;

        m_river = river;
        State changed = river->state;
        changed.points.clear();
        changed.marks.clear();
        changed.is_finished = false;
        this->Commit(changed);
    }
    m_history.EndGroup();
    this->Deselect();
}

void TerrainRiverBuilder::FinishRiver()
{
    this->EndStroke();
    if (!this->CloseShore()) { this->Deselect(); } // The settings of a new lake can still be changed
}

void TerrainRiverBuilder::Deactivate()
{
    this->EndStroke();
    if (m_apply_delay > 0.f) { this->ApplySettings(); }
    this->CloseShore();
    this->Deselect();
}

void TerrainRiverBuilder::Deselect()
{
    m_river = nullptr;
    m_selected_point = -1;
    m_is_building = false;
    m_builds_at_front = false;
    m_hovered = PointRef();
    m_preview = RiverShape();
    m_shore_preview.clear();
    m_apply_delay = 0.f;
}

void TerrainRiverBuilder::OnHistoryChanged()
{
    this->ShowWater();
    if (!m_river)
        return;

    const int count = static_cast<int>(m_river->state.points.size());
    m_apply_delay = 0.f;
    if (count == 0)
    {
        this->Deselect();
        return;
    }
    if (m_river->is_lake) { lake_settings = m_river->state.lake_settings; }
    else                  { settings = m_river->state.settings; }
    this->Select({ m_river, m_builds_at_front ? 0 : std::min(m_selected_point, count - 1) });
}

RiverSection const* TerrainRiverBuilder::GetSelectedSection() const
{
    RiverShape const* shape = this->GetShape();
    return (shape && m_selected_point >= 0) ? &shape->GetSectionAt(m_selected_point) : nullptr;
}

float TerrainRiverBuilder::GetSelectedWaterHeight() const
{
    return (this->GetSelectedSection() && m_river->state.settings.water.exists) ? this->GetShape()->GetWaterHeightAt(m_selected_point)
        : std::numeric_limits<float>::lowest();
}

bool TerrainRiverBuilder::EndsInWater() const
{
    RiverShape const* shape = this->GetShape();
    return shape && (shape->EndsInRiver() || shape->GetMouth().ground <= GetSeaHeight());
}

bool TerrainRiverBuilder::IsTooLow() const
{
    if (LakeShape const* lake = this->GetLake())
        return !lake->IsFilled() && lake->GetWaterHeight() < m_river->state.lake_settings.depth;

    RiverShape const* shape = this->GetShape();
    return shape && std::any_of(shape->GetSections().begin(), shape->GetSections().end(),
        [](RiverSection const& section) { return section.position.y < 0.f; });
}

std::vector<TerrainRiverBuilder::Handle> TerrainRiverBuilder::GetHandles() const
{
    std::vector<Handle> handles;
    for (RiverPtr const& river : m_rivers)
    {
        PointList const& points = river->state.points;
        const bool is_current = river == m_river;
        if (!this->HasHandles(river))
            continue;

        for (int i = 0; i < static_cast<int>(points.size()); i++)
        {
            const bool is_dragged = is_current && m_is_dragging && i == m_drag_point;
            handles.push_back({ is_dragged ? m_drag_position : points[i], is_dragged || (m_hovered.river == river && m_hovered.point == i),
                is_current && i == m_selected_point, is_current });
        }
    }
    return handles;
}

class TerrainRiverBuilder::PaintBuffer
{
public:
    float Get(TerrainPainter::MapKey const& key, int index) const
    {
        auto map = m_values.find(key);
        if (map != m_values.end())
        {
            auto value = map->second.find(index);
            if (value != map->second.end())
                return value->second;
        }
        return key.first->getLayerBlendMap(static_cast<Ogre::uint8>(key.second))->getBlendPointer()[index];
    }
    void Set(TerrainPainter::MapKey const& key, int index, float value) { m_values[key][index] = value; }

    TerrainPainter::Changes GetChanges() const
    {
        TerrainPainter::Changes changes;
        for (auto const& map : m_values)
        {
            std::vector<TerrainPainter::Pixel>& pixels = changes[map.first];
            for (auto const& value : map.second) { pixels.push_back({ value.first, value.second }); }
        }
        return changes;
    }

private:
    std::map<TerrainPainter::MapKey, std::unordered_map<int, float>> m_values;
};

void TerrainRiverBuilder::AddArea(State const& state, std::vector<Area>& areas)
{
    static const float BANK_MARGIN = 40.f; // A course doesn't know its banks and its delta yet

    Area area;
    float margin = BANK_MARGIN;
    if (state.lake)
    {
        state.lake->GetArea(area.min, area.max);
    }
    else if (state.shape && !state.shape->GetSections().empty())
    {
        state.shape->GetArea(area.min, area.max);
        if (state.settings.has_delta) { margin += state.settings.delta_length; }
    }
    else
    {
        return;
    }
    areas.push_back({ area.min - Vector2(margin), area.max + Vector2(margin) });
}

std::vector<TerrainRiverBuilder::RiverPtr> TerrainRiverBuilder::GetAffectedRivers(State const& changed) const
{
    std::vector<Area> areas;
    AddArea(changed, areas);
    AddArea(m_river->state, areas);

    std::vector<RiverPtr> affected;
    const auto current = std::find(m_rivers.begin(), m_rivers.end(), m_river);
    for (auto river = current; river != m_rivers.end(); ++river)
    {
        State const& state = (*river)->state;
        if (river == current || (!state.shape && !state.lake))
            continue;

        Area own;
        if (state.lake) { state.lake->GetArea(own.min, own.max); }
        else            { state.shape->GetArea(own.min, own.max); }
        const bool touches = std::any_of(areas.begin(), areas.end(), [&own](Area const& area)
            { return own.min.x < area.max.x && own.max.x > area.min.x && own.min.y < area.max.y && own.max.y > area.min.y; });
        if (touches)
        {
            affected.push_back(*river);
            AddArea(state, areas);
        }
    }
    return affected;
}

bool TerrainRiverBuilder::IsSameShape(State const& a, State const& b)
{
    RiverSettings river = a.settings;
    river.water = b.settings.water;
    river.water.exists = a.settings.water.exists;
    river.water.level = a.settings.water.level;
    LakeSettings lake = a.lake_settings;
    lake.clarity = b.lake_settings.clarity;
    lake.waves = b.lake_settings.waves;
    lake.colour = b.lake_settings.colour;
    return a.points == b.points && a.marks == b.marks && a.is_finished == b.is_finished && a.is_filled == b.is_filled
        && river == b.settings && lake == b.lake_settings;
}

void TerrainRiverBuilder::Commit(State changed)
{
    if (IsSameShape(m_river->state, changed)) // No need to dig
    {
        m_history.Push(std::make_unique<RiverCommand>(m_river, m_river->state, changed));
        m_river->state = changed;
        this->ShowWater();
        return;
    }

    // Only to know which others it touches
    State estimate = changed;
    estimate.shape = nullptr;
    estimate.lake = nullptr;
    if (m_river->is_lake)
    {
        if (changed.is_finished) { estimate.lake = MakeLake(estimate, this->GetGroundBefore(m_river)); }
    }
    else if (changed.points.size() > 1)
    {
        RiverShape::Surroundings surroundings = this->GetSurroundings(m_river);
        surroundings.get_ground = nullptr;
        estimate.shape = std::make_shared<RiverShape>(changed.points, changed.settings, changed.seed, changed.marks, surroundings);
    }
    std::vector<RiverPtr> rivers = { m_river };
    const std::vector<RiverPtr> affected = this->GetAffectedRivers(estimate);
    rivers.insert(rivers.end(), affected.begin(), affected.end());

    m_sculptor.EndStroke();
    m_painter.EndStroke();
    m_history.BeginGroup();

    // Out from the last one to the first one, then in again
    PaintBuffer paint;
    std::vector<State> old_states;
    std::vector<Edits> edits(rivers.size());
    for (RiverPtr const& river : rivers) { old_states.push_back(river->state); }
    for (size_t i = rivers.size(); i-- > 0;) { edits[i] = this->TakeOut(old_states[i], paint); }
    for (size_t i = 0; i < rivers.size(); i++)
    {
        State state = (i == 0) ? changed : old_states[i];
        for (size_t k = 0; k < i && !rivers[i]->is_lake; k++) // A river which flows into one of these stays there
        {
            FollowRiver(state.points, old_states[k], rivers[k]->state);
        }
        this->Dig(rivers[i], state, edits[i], paint);
        rivers[i]->state = state;
        m_history.Push(std::make_unique<RiverCommand>(rivers[i], old_states[i], state));
    }
    m_sculptor.FinishChanges();
    m_painter.ApplyChanges(paint.GetChanges());
    if (on_ground_changed) { on_ground_changed(); }
    m_history.EndGroup();
    this->ShowWater();
    if (m_river->is_lake) { lake_settings = m_river->state.lake_settings; } // The height may be automatic
}

TerrainRiverBuilder::Edits TerrainRiverBuilder::TakeOut(State const& state, PaintBuffer& paint)
{
    static const float TOLERANCE = 0.001f;

    Edits edits;
    if (!state.ground)
        return edits;

    std::vector<TerrainSculptor::Change> changes;
    for (auto const& pair : state.ground->heights)
    {
        Ogre::Terrain* page = pair.first;
        const int size = page->getSize();
        for (Carved const& vertex : pair.second)
        {
            const int x = vertex.index % size, y = vertex.index / size;
            const float edit = vertex.edit + page->getHeightAtPoint(x, y) - vertex.carved;
            if (std::abs(edit) > TOLERANCE)
            {
                const bool is_on_ground = vertex.original - (vertex.carved - vertex.edit) < GROUND_TOLERANCE;
                edits.heights[page][vertex.index] = { edit, is_on_ground };
            }
            changes.push_back({ page, x, y, vertex.original });
        }
    }
    m_sculptor.ApplyChanges(changes);

    // First all layers of a pixel which was painted by hand, they only make sense together
    for (auto const& pair : state.ground->maps)
    {
        Ogre::Terrain* page = pair.first.first;
        for (Carved const& pixel : pair.second)
        {
            if (pixel.edit == 0.f && paint.Get(pair.first, pixel.index) == pixel.carved)
                continue;

            std::vector<float>& values = edits.pixels[page][pixel.index];
            if (values.empty())
            {
                for (int layer = 1; layer < page->getLayerCount(); layer++) { values.push_back(paint.Get({ page, layer }, pixel.index)); }
            }
        }
    }
    for (auto const& pair : state.ground->maps)
    {
        for (Carved const& pixel : pair.second) { paint.Set(pair.first, pixel.index, pixel.original); }
    }
    return edits;
}

RiverShape::Surroundings TerrainRiverBuilder::GetSurroundings(RiverPtr const& river) const
{
    RiverShape::Surroundings surroundings;
    surroundings.get_ground = GetGround;
    surroundings.sea_height = GetSeaHeight();
    std::vector<RiverPtr> rivers_before;
    bool is_dug_before = true;
    for (RiverPtr const& other : m_rivers)
    {
        if (other == river)
        {
            is_dug_before = false;
        }
        else if (other->state.lake)
        {
            surroundings.lakes.push_back(other->state.lake.get());
        }
        else if (other->state.shape)
        {
            surroundings.other_rivers.push_back(other->state.shape.get());
            if (is_dug_before)
            {
                surroundings.main_rivers.push_back(other->state.shape.get());
                rivers_before.push_back(other);
            }
        }
    }
    // For rivers, the ground around a lake is as natural as any other one
    surroundings.get_natural_ground = [rivers_before](float x, float z) { return GetGroundWithout(x, z, rivers_before); };
    return surroundings;
}

void TerrainRiverBuilder::FollowRiver(PointList& points, State const& before, State const& after)
{
    if (points.empty())
        return;

    for (Vector2* end : { &points.front(), &points.back() })
    {
        if (before.shape && after.shape)
        {
            const RiverShape::Place place = before.shape->Locate(*end);
            if (place.hit.beside < 0.f) { *end += after.shape->GetPlaceAtMark(place.mark) - before.shape->GetPlaceAtMark(place.mark); }
        }
        else if (before.lake && after.lake && before.lake->IsInside(*end) && !after.lake->IsInside(*end))
        {
            *end = after.lake->MoveInside(*end, INSIDE_LENGTH);
        }
    }
}

std::shared_ptr<LakeShape const> TerrainRiverBuilder::MakeLake(State& state, LakeShape::GetHeight const& get_ground)
{
    LakeShape lake;
    if (state.is_filled)
    {
        const std::vector<Ogre::Terrain*> pages = GetPages();
        const float sea_height = GetSeaHeight();
        auto is_on_map = [&pages, &get_ground, sea_height](float x, float z)
        {
            return get_ground(x, z) > sea_height && std::any_of(pages.begin(), pages.end(), [x, z](Ogre::Terrain* page)
            {
                const PageGrid grid(page);
                return grid.Contains(grid.VertexX(x), grid.VertexY(z));
            });
        };
        if (!pages.empty() && !state.points.empty())
        {
            lake = LakeShape::Fill(state.points.front(), state.lake_settings, PageGrid(pages.front()).spacing, get_ground, is_on_map);
        }
    }
    else if (state.points.size() > 2)
    {
        lake = LakeShape::Dig(state.points, state.lake_settings, get_ground);
    }
    return lake.IsEmpty() ? nullptr : std::make_shared<LakeShape>(lake);
}

void TerrainRiverBuilder::Dig(RiverPtr const& river, State& state, Edits& edits, PaintBuffer& paint)
{
    state.shape = nullptr;
    state.lake = (river->is_lake && state.is_finished) ? MakeLake(state, GetGround) : nullptr;
    state.ground = nullptr;
    // Changes by hand on the ground beside the river don't depend on it
    auto apply_rest = [this, &edits]
    {
        std::vector<TerrainSculptor::Change> changes;
        for (auto const& page : edits.heights)
        {
            const int size = page.first->getSize();
            for (auto const& edit : page.second)
            {
                const int x = edit.first % size, y = edit.first / size;
                if (edit.second.is_on_ground) { changes.push_back({ page.first, x, y, page.first->getHeightAtPoint(x, y) + edit.second.change }); }
            }
        }
        m_sculptor.ApplyChanges(changes);
    };
    if (river->is_lake ? state.lake == nullptr : state.points.size() < 2)
    {
        apply_rest();
        for (auto const& page : edits.pixels)
        {
            for (auto const& pixel : page.second)
            {
                for (size_t i = 0; i < pixel.second.size(); i++) { paint.Set({ page.first, static_cast<int>(i) + 1 }, pixel.first, pixel.second[i]); }
            }
        }
        return;
    }

    const RiverShape::Surroundings surroundings = this->GetSurroundings(river);
    if (!river->is_lake) { state.shape = std::make_shared<RiverShape>(state.points, state.settings, state.seed, state.marks, surroundings); }

    // The textures depend on the ground before and after, so they are first
    auto ground = std::make_shared<CarvedGround>();
    const bool has_layers = m_painter.GetLayerNames().size() > 1;
    std::vector<TerrainSculptor::Change> changes;
    for (Ogre::Terrain* page : GetPages())
    {
        if (has_layers) { this->PaintPage(page, state, surroundings.main_rivers, edits, *ground, paint); }
        this->CarvePage(page, state, surroundings.main_rivers, edits, *ground);
        const int size = page->getSize();
        for (Carved const& vertex : ground->heights[page]) { changes.push_back({ page, vertex.index % size, vertex.index / size, vertex.carved }); }
    }
    m_sculptor.ApplyChanges(changes);
    apply_rest();
    state.ground = ground;

    this->ClearTrees(state);
}

void TerrainRiverBuilder::ClearTrees(State const& state)
{
    if (state.lake)
    {
        LakeShape const& lake = *state.lake;
        if (state.lake_settings.removes_trees)
        {
            m_tree_painter.DeleteTreesWhere([&lake](float x, float z) { return lake.IsInside(Vector2(x, z)) && GetGround(x, z) < lake.GetWaterHeight(); });
        }
        return;
    }

    std::vector<TerrainRoadBuilder::Segment> bed;
    auto add_bed = [&bed, &state](RiverShape const& shape)
    {
        std::vector<RiverSection> const& sections = shape.GetSections();
        for (size_t i = 1; i < sections.size(); i++)
        {
            RiverSection const& a = sections[i - 1];
            RiverSection const& b = sections[i];
            float half_width = std::max(b.half_width[0], b.half_width[1]);
            if (state.settings.water.exists) // No trees in it
            {
                const float depth = shape.GetWaterHeight(static_cast<int>(i)) - b.position.y;
                half_width = std::max(b.half_width[0] + depth / b.slope[0], b.half_width[1] + depth / b.slope[1]);
            }
            const Vector3 a_side = Vector3(-a.direction.y, 0.f, a.direction.x) * half_width;
            const Vector3 b_side = Vector3(-b.direction.y, 0.f, b.direction.x) * half_width;
            bed.push_back({ a.position, b.position, half_width, /*is_on_ground:*/true, 0, a_side, b_side });
        }
    };
    add_bed(*state.shape);
    for (RiverShape const& arm : state.shape->GetArms()) { add_bed(arm); }
    m_tree_painter.DeleteTreesOnRoad(bed);
}

LakeShape::GetHeight TerrainRiverBuilder::GetGroundBefore(RiverPtr const& river) const
{
    const std::vector<RiverPtr> taken_out(std::find(m_rivers.begin(), m_rivers.end(), river), m_rivers.end());
    return [taken_out](float x, float z) { return GetGroundWithout(x, z, taken_out); };
}

float TerrainRiverBuilder::GetGroundWithout(float x, float z, std::vector<RiverPtr> const& taken_out)
{
    Ogre::TerrainGroup* pages = App::GetGameContext()->GetTerrain()->getGeometryManager()->getTerrainGroup();
    long page_x = 0, page_y = 0;
    pages->convertWorldPositionToTerrainSlot(Vector3(x, 0.f, z), &page_x, &page_y);
    Ogre::Terrain* page = pages->getTerrain(page_x, page_y);
    if (page == nullptr || !page->isLoaded())
        return GetGround(x, z);
    const PageGrid grid(page);
    const float vertex_x = grid.VertexX(x), vertex_y = grid.VertexY(z);
    if (!grid.Contains(vertex_x, vertex_y))
        return GetGround(x, z);

    auto get_height = [&](int column, int row)
    {
        const int index = row * grid.size + column;
        for (RiverPtr const& river : taken_out)
        {
            if (!river->state.ground)
                continue;
            auto heights = river->state.ground->heights.find(page);
            if (heights == river->state.ground->heights.end())
                continue;
            auto found = std::lower_bound(heights->second.begin(), heights->second.end(), index, [](Carved const& c, int i) { return c.index < i; });
            if (found != heights->second.end() && found->index == index)
                return found->original; // The first one knows best
        }
        return page->getHeightAtPoint(column, row);
    };
    const int column = std::min(static_cast<int>(vertex_x), grid.size - 2), row = std::min(static_cast<int>(vertex_y), grid.size - 2);
    const float part_x = vertex_x - column, part_y = vertex_y - row;
    return Math::lerp(Math::lerp(get_height(column, row), get_height(column + 1, row), part_x),
        Math::lerp(get_height(column, row + 1), get_height(column + 1, row + 1), part_x), part_y);
}

void TerrainRiverBuilder::UpdateCut()
{
    static const int   SAMPLES = 120;
    static const float MARGIN = 0.12f; // Part of the length, on both sides

    m_cut = Cut();
    LakeShape const* lake = this->GetLake();
    if (!lake)
        return;

    PointList const& shore = lake->GetShore().GetPoints();
    const size_t step = std::max<size_t>(1, shore.size() / 200);
    Vector2 from = shore.front(), to = shore.front();
    for (size_t i = 0; i < shore.size(); i += step)
    {
        for (size_t k = i + step; k < shore.size(); k += step)
        {
            if (shore[i].squaredDistance(shore[k]) > from.squaredDistance(to))
            {
                from = shore[i];
                to = shore[k];
            }
        }
    }
    if (from.x > to.x) { std::swap(from, to); }
    const Vector2 margin = (to - from) * MARGIN;
    from -= margin;
    to += margin;
    m_cut.length = from.distance(to);
    const LakeShape::GetHeight get_ground_before = this->GetGroundBefore(m_river);
    for (int i = 0; i < SAMPLES; i++)
    {
        const Vector2 place = Math::lerp(from, to, static_cast<float>(i) / (SAMPLES - 1));
        m_cut.before.push_back(get_ground_before(place.x, place.y));
        m_cut.after.push_back(GetGround(place.x, place.y));
    }
}

static std::vector<RiverHit> MeasurePage(RiverShape const& shape, float left, float top, float step_x, float step_z, int size,
    std::vector<RiverShape const*> const& main_rivers, RiverGrid& grid)
{
    Vector2 area_min, area_max;
    shape.GetArea(area_min, area_max);
    grid = RiverGrid::Crop(left, top, step_x, step_z, size, area_min, area_max);
    return shape.Measure(grid, main_rivers);
}

static std::vector<RiverHit> MeasureLake(LakeShape const& lake, RiverGrid const& grid)
{
    std::vector<RiverHit> hits;
    hits.reserve(static_cast<size_t>(grid.columns) * grid.rows);
    for (int row = 0; row < grid.rows; row++)
    {
        for (int column = 0; column < grid.columns; column++) { hits.push_back(lake.Locate(Vector2(grid.WorldX(column), grid.WorldZ(row)))); }
    }
    return hits;
}

void TerrainRiverBuilder::CarvePage(Ogre::Terrain* page, State const& state, std::vector<RiverShape const*> const& main_rivers, Edits& edits, CarvedGround& ground) const
{
    const PageGrid page_grid(page);
    std::unordered_map<int, Edits::Height>& page_edits = edits.heights[page];
    RiverGrid grid;
    std::vector<RiverHit> hits;
    if (state.lake)
    {
        if (state.lake->IsFilled())
            return;

        Vector2 area_min, area_max;
        state.lake->GetArea(area_min, area_max);
        grid = RiverGrid::Crop(page_grid.left, page_grid.bottom, page_grid.spacing, -page_grid.spacing, page_grid.size, area_min, area_max);
        hits = MeasureLake(*state.lake, grid);
    }
    else
    {
        hits = MeasurePage(*state.shape, page_grid.left, page_grid.bottom, page_grid.spacing, -page_grid.spacing, page_grid.size, main_rivers, grid);
    }
    for (size_t i = 0; i < hits.size(); i++)
    {
        const int x = grid.first_column + static_cast<int>(i) % grid.columns;
        const int y = grid.first_row + static_cast<int>(i) / grid.columns;
        const int index = y * page_grid.size + x;
        const float original = page->getHeightAtPoint(x, y);
        float height = original;
        if (state.lake)
        {
            height = state.lake->GetGround(hits[i], original);
            if (height == original && hits[i].beside > 0.f)
                continue;
        }
        else
        {
            if (!hits[i].IsNear() || hits[i].GetBankHeight() > original + EDGE_HEIGHT)
                continue;
            height = hits[i].Carve(original, state.settings.soft_edge);
        }

        float edit = 0.f;
        auto found = page_edits.find(index);
        if (found != page_edits.end())
        {
            edit = found->second.change;
            page_edits.erase(found);
        }
        const float carved = std::max(0.f, height + edit); // Heightmaps can't store negative values
        ground.heights[page].push_back({ index, original, carved, edit });
    }
}

static float Fade(float value, float start, float length)
{
    const float t = Math::Clamp((value - start) / length, 0.f, 1.f);
    return 1.f - t * t * (3.f - 2.f * t);
}

/// Steep banks are bare up to the top. On flat ones what grows around the river reaches down until shortly above the water.
static float GetBankCover(RiverHit const& hit, bool has_water, float ground, float x, float z)
{
    static const float FLAT = 0.4f, STEEP = 0.9f; // Height per length
    static const float SHORE_HEIGHT = 0.3f, SHORE_LENGTH = 0.7f;

    const float noise = GetGroundNoise(x, z, 7.f);
    const float bare_part = Math::lerp(0.3f, 1.1f, Math::Clamp((hit.slope - FLAT) / (STEEP - FLAT), 0.f, 1.f));
    float cover = Fade(hit.GetBankPart(ground), bare_part - 0.15f + noise * 0.2f, 0.3f);
    const float water_height = std::max(has_water ? hit.water : std::numeric_limits<float>::lowest(), GetSeaHeight());
    if (water_height != std::numeric_limits<float>::lowest())
    {
        const float height = hit.Carve(ground, 0.f);
        cover = std::max(cover, Fade(height - water_height, SHORE_HEIGHT + noise * 0.25f, SHORE_LENGTH));
    }
    return cover;
}

/// How much of the textures is there, 0 - 1. The bed covers the bank
struct BankCover { float bank, bed; };

static BankCover GetRiverCover(RiverHit const& hit, bool has_water, float ground, float x, float z)
{
    const float depth = ground - std::min(ground, std::max(hit.bed, hit.GetBankHeight()));
    // Between the arms of a delta there is the same as on their bed
    const float sand = hit.is_delta ? Fade(hit.beside, 2.5f + GetGroundNoise(x, z, 9.f) * 2.f, 1.f) : 0.f;
    const float bank = std::max(sand, std::min(1.f, depth / BANK_BLEND_DEPTH) * GetBankCover(hit, has_water, ground, x, z));
    return { bank, std::max(sand, std::min(bank, Math::Clamp(0.5f - hit.beside / BED_BLEND_LENGTH, 0.f, 1.f))) };
}

/// Around a lake, only steep places are bare where the ground was dug off
static BankCover GetLakeCover(LakeShape const& lake, RiverHit const& hit, float shallow_edge, float ground, float x, float z)
{
    static const float STEEP = 0.5f, STEEP_LENGTH = 0.3f; // Height per length

    const float noise = GetGroundNoise(x, z, 9.f);
    const float bed = Fade(hit.beside, 0.5f + noise, 2.f);
    const float dug = std::min(1.f, std::abs(ground - lake.GetGround(hit, ground)) / BANK_BLEND_DEPTH);
    const float steep = (1.f - Fade(hit.slope + noise * 0.15f, STEEP, STEEP_LENGTH)) * (1.f - Fade(hit.beside, shallow_edge, 4.f));
    return { std::max(bed, dug * steep), bed };
}

void TerrainRiverBuilder::PaintPage(Ogre::Terrain* page, State const& state, std::vector<RiverShape const*> const& main_rivers, Edits const& edits, CarvedGround& ground, PaintBuffer& paint) const
{
    const int num_layers = page->getLayerCount();
    auto set_pixel = [&](int layer, int index, float value, bool is_edited)
    {
        const TerrainPainter::MapKey key(page, layer);
        ground.maps[key].push_back({ index, paint.Get(key, index), value, is_edited ? 1.f : 0.f });
        paint.Set(key, index, value);
    };

    static const std::unordered_map<int, std::vector<float>> NOTHING;
    const auto found_edits = edits.pixels.find(page);
    auto const& page_edits = (found_edits != edits.pixels.end()) ? found_edits->second : NOTHING;
    for (auto const& edit : page_edits)
    {
        for (int layer = 1; layer < num_layers; layer++) { set_pixel(layer, edit.first, edit.second[layer - 1], /*is_edited:*/true); }
    }

    // Image space is top-down, see `TerrainPainter::ApplyBrush()`
    const int size = page->getLayerBlendMapSize();
    const float texel = page->getWorldSize() / size;
    const float left = page->getPosition().x - page->getWorldSize() * 0.5f + texel * 0.5f;
    const float top = page->getPosition().z - page->getWorldSize() * 0.5f + texel * 0.5f;
    RiverGrid grid;
    std::vector<RiverHit> hits;
    if (state.lake)
    {
        Vector2 area_min, area_max;
        state.lake->GetArea(area_min, area_max);
        grid = RiverGrid::Crop(left, top, texel, texel, size, area_min, area_max);
        hits = MeasureLake(*state.lake, grid);
    }
    else
    {
        hits = MeasurePage(*state.shape, left, top, texel, texel, size, main_rivers, grid);
    }
    const int bank_layer = state.lake ? state.lake_settings.shore_layer : state.settings.bank_layer;
    const int bed_layer = state.lake ? state.lake_settings.bed_layer : state.settings.bed_layer;
    for (size_t i = 0; i < hits.size(); i++)
    {
        if (!hits[i].IsNear())
            continue;

        const int column = static_cast<int>(i) % grid.columns, row = static_cast<int>(i) / grid.columns;
        const int index = (grid.first_row + row) * size + grid.first_column + column;
        const float x = grid.WorldX(column), z = grid.WorldZ(row);
        const float height = GetGround(x, z);
        const BankCover cover = state.lake ? GetLakeCover(*state.lake, hits[i], state.lake_settings.shallow_edge, height, x, z)
            : GetRiverCover(hits[i], state.settings.water.exists, height, x, z);
        if (cover.bank <= 0.f || page_edits.count(index) > 0)
            continue;

        for (int layer = 1; layer < num_layers; layer++)
        {
            // Layer N covers everything below it: a texture shows if its layer is there and those above aren't
            auto apply = [layer](float value, int texture_layer, float share)
            {
                if (layer < texture_layer)
                    return value;
                return value + ((layer == texture_layer ? 1.f : 0.f) - value) * share;
            };
            float value = paint.Get({ page, layer }, index);
            value = apply(value, bank_layer, cover.bank);
            value = apply(value, bed_layer, cover.bed);
            set_pixel(layer, index, value, /*is_edited:*/false);
        }
    }
}
