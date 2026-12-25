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
#include <iterator>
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
    if (m_drag_point >= 0)
    {
        if (input.held)
        {
            Vector2 const& start = m_river->state.points[m_drag_point];
            if (input.cursor_valid && (m_is_dragging || input.GetPixelDistance(Vector3(start.x, GetGround(start.x, start.y), start.y)) > DRAG_PIXELS))
            {
                m_is_dragging = true;
                m_drag_position = Vector2(input.cursor.x, input.cursor.z);
                if (this->IsEnd({ m_river, m_drag_point }))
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
    if (input.pressed)
    {
        this->Press(input);
    }
    this->UpdatePreview(input);
}

TerrainRiverBuilder::PointRef TerrainRiverBuilder::FindPoint(TerrainEditorInput const& input) const
{
    PointRef found;
    float nearest = PICK_PIXELS;
    for (RiverPtr const& river : m_rivers)
    {
        PointList const& points = river->state.points;
        if (points.size() < 2 && river != m_river)
            continue; // Finished too early or removed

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

TerrainRiverBuilder::PointRef TerrainRiverBuilder::FindRiver(Vector3 const& position) const
{
    const Vector2 place(position.x, position.z);
    PointRef found;
    float nearest = std::numeric_limits<float>::max();
    for (RiverPtr const& river : m_rivers)
    {
        if (!river->state.shape)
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

void TerrainRiverBuilder::SelectRiverAt(Vector3 const& position)
{
    const PointRef ref = this->FindRiver(position);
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
    if (m_river != ref.river)
    {
        settings = ref.river->state.settings;
    }
    m_river = ref.river;
    m_selected_point = ref.point;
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

    points.insert(m_builds_at_front ? points.begin() : points.end(), place);
    std::vector<float> marks = m_river->state.marks;
    marks.insert(m_builds_at_front ? marks.begin() : marks.end(), 0.f);
    MarkEnd(points, marks, m_builds_at_front);
    this->Commit(points, marks, m_river->state.settings);
    m_selected_point = m_builds_at_front ? 0 : static_cast<int>(points.size()) - 1;
    if (is_snapped && points.size() > 1)
    {
        m_is_building = false; // It has reached the other river
    }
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
        PointList points = m_river->state.points;
        points[point] = m_drag_position;
        std::vector<float> marks = m_river->state.marks;
        if (this->IsEnd({ m_river, point })) { MarkEnd(points, marks, point == 0); }
        this->Commit(points, marks, m_river->state.settings);
    }
}

void TerrainRiverBuilder::UpdatePreview(TerrainEditorInput const& input)
{
    m_preview = RiverShape();
    if (!m_river)
        return;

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
static const uint32_t RIVER_FILE_VERSION = 4; // 2: water, 3: delta, 4: its length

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
    std::vector<RiverPtr> rivers;
    std::copy_if(m_rivers.begin(), m_rivers.end(), std::back_inserter(rivers),
        [](RiverPtr const& river) { return river->state.shape && river->state.ground; });
    Ogre::ResourceGroupManager& resources = Ogre::ResourceGroupManager::getSingleton();
    try
    {
        if (rivers.empty() && !resources.resourceExists(resource_group, RIVER_FILE))
            return true; // Nor did the water change

        std::ostringstream stream(std::ios::binary);
        WriteValue(stream, RIVER_FILE_MAGIC + RIVER_FILE_VERSION);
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
    const std::vector<RiverCourse> courses = this->GetCourses();
    std::string filename = App::GetGameContext()->GetTerrain()->GetDef()->rivers_file;
    if (filename.empty())
    {
        if (courses.empty())
            return true;
        filename = terrn2_filename.substr(0, terrn2_filename.rfind('.')) + ".rivers";
    }

    const std::string text = RiverCourse::Write(courses);
    Ogre::DataStreamPtr file = Ogre::ResourceGroupManager::getSingleton().createResource(filename, resource_group, /*overwrite:*/true);
    if (file->write(text.data(), text.size()) != text.size())
    {
        OGRE_EXCEPT(Ogre::Exception::ERR_CANNOT_WRITE_TO_FILE, "Incomplete write of " + filename, "TerrainRiverBuilder::SaveWater");
    }
    file->close();
    return RegisterRiversFile(resource_group, terrn2_filename, filename);
}

std::vector<RiverCourse> TerrainRiverBuilder::GetCourses() const
{
    std::vector<RiverCourse> courses = m_fixed_courses;
    for (RiverPtr const& river : m_rivers)
    {
        State const& state = river->state;
        RiverWaterSettings const& water = state.settings.water;
        if (!state.shape || !water.exists)
            continue;

        auto add_course = [&courses, &water](RiverShape const& shape)
        {
            RiverCourse course;
            course.speed = water.speed;
            course.clarity = water.clarity;
            course.foam = water.foam;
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
    return courses;
}

void TerrainRiverBuilder::ShowWater() const
{
    App::GetGameContext()->GetTerrain()->SetRivers(this->GetCourses());
}

void TerrainRiverBuilder::Load(std::string const& resource_group)
{
    static const uint32_t MAX_POINTS = 10000;

    if (m_is_loaded)
        return;

    m_is_loaded = true;
    Ogre::ResourceGroupManager& resources = Ogre::ResourceGroupManager::getSingleton();
    m_fixed_courses = App::GetGameContext()->GetTerrain()->GetRivers();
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
        return true;
    };
    try
    {
        if (read())
        {
            m_rivers = rivers; // They depend on each other, so all or none
            m_next_seed = next_seed;
            m_fixed_courses.clear();
        }
        else
        {
            LOG(fmt::format("[RoR|TerrainEditor] '{}' doesn't fit this terrain, its rivers can't be changed any more", RIVER_FILE));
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
    auto find = [&names](std::string const& name)
    {
        for (size_t i = 0; i < names.size(); i++)
        {
            if (names[i].find(name) != std::string::npos)
                return static_cast<int>(i);
        }
        return names.size() > 1 ? 1 : 0;
    };
    settings.bed_layer = find("gravel");
    settings.bank_layer = find("dirt");
}

void TerrainRiverBuilder::ApplySettings()
{
    this->EndStroke();
    if (m_river && !(settings == m_river->state.settings))
    {
        this->Commit(m_river->state.points, m_river->state.marks, settings);
    }
}

void TerrainRiverBuilder::DeletePoint()
{
    this->EndStroke();
    if (!m_river || m_selected_point < 0)
        return;

    PointList points = m_river->state.points;
    std::vector<float> marks = m_river->state.marks;
    points.erase(points.begin() + m_selected_point);
    marks.erase(marks.begin() + m_selected_point);
    this->Commit(points, marks, m_river->state.settings);

    if (points.empty())
    {
        this->FinishRiver();
        return;
    }
    const bool was_first = m_selected_point == 0;
    this->Select({ m_river, was_first ? 0 : m_selected_point - 1 });
}

void TerrainRiverBuilder::FinishRiver()
{
    this->EndStroke();
    m_river = nullptr;
    m_selected_point = -1;
    m_is_building = false;
    m_builds_at_front = false;
    m_hovered = PointRef();
    m_preview = RiverShape();
}

void TerrainRiverBuilder::OnHistoryChanged()
{
    this->ShowWater();
    if (!m_river)
        return;

    const int count = static_cast<int>(m_river->state.points.size());
    if (count == 0)
    {
        this->FinishRiver();
        return;
    }
    settings = m_river->state.settings;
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
        if (points.size() < 2 && !is_current)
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

std::vector<TerrainRiverBuilder::RiverPtr> TerrainRiverBuilder::GetAffectedRivers(RiverShape const& new_course, RiverSettings const& new_settings) const
{
    static const float BANK_MARGIN = 40.f; // The course doesn't know its banks and its delta yet
    const float margin = BANK_MARGIN + (new_settings.has_delta ? new_settings.delta_length : 0.f);

    struct Area { Vector2 min, max; };
    std::vector<Area> areas;
    auto add_area = [&areas, margin](RiverShape const& shape)
    {
        if (shape.GetSections().empty())
            return;
        Area area;
        shape.GetArea(area.min, area.max);
        areas.push_back({ area.min - Vector2(margin), area.max + Vector2(margin) });
    };
    add_area(new_course);
    if (m_river->state.shape) { add_area(*m_river->state.shape); }

    std::vector<RiverPtr> affected;
    const auto current = std::find(m_rivers.begin(), m_rivers.end(), m_river);
    for (auto river = current; river != m_rivers.end(); ++river)
    {
        if (river == current || !(*river)->state.shape)
            continue;

        Area own;
        (*river)->state.shape->GetArea(own.min, own.max);
        const bool touches = std::any_of(areas.begin(), areas.end(), [&own](Area const& area)
            { return own.min.x < area.max.x && own.max.x > area.min.x && own.min.y < area.max.y && own.max.y > area.min.y; });
        if (touches)
        {
            affected.push_back(*river);
            add_area(*(*river)->state.shape);
        }
    }
    return affected;
}

void TerrainRiverBuilder::Commit(PointList const& points, std::vector<float> const& marks, RiverSettings const& new_settings)
{
    State changed = m_river->state;
    changed.points = points;
    changed.settings = new_settings;
    changed.marks = marks;

    std::vector<RiverPtr> rivers = { m_river };
    RiverShape course;
    if (points.size() > 1)
    {
        RiverShape::Surroundings surroundings = this->GetSurroundings(m_river);
        surroundings.get_ground = nullptr;
        course = RiverShape(points, new_settings, changed.seed, marks, surroundings);
    }
    const std::vector<RiverPtr> affected = this->GetAffectedRivers(course, new_settings);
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
        for (size_t k = 0; k < i; k++) // A river which flows into one of these stays there
        {
            if (old_states[k].shape && rivers[k]->state.shape) { FollowRiver(state.points, *old_states[k].shape, *rivers[k]->state.shape); }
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

RiverShape::Surroundings TerrainRiverBuilder::GetSurroundings(RiverPtr const& river)
{
    RiverShape::Surroundings surroundings;
    surroundings.get_ground = GetGround;
    surroundings.get_natural_ground = [this](float x, float z) { return this->GetNaturalGround(x, z); };
    surroundings.sea_height = GetSeaHeight();
    bool is_dug_before = true;
    for (RiverPtr const& other : m_rivers)
    {
        if (other == river)
        {
            is_dug_before = false;
        }
        else if (other->state.shape)
        {
            surroundings.other_rivers.push_back(other->state.shape.get());
            if (is_dug_before) { surroundings.main_rivers.push_back(other->state.shape.get()); }
        }
    }
    m_dug_river = river;
    return surroundings;
}

void TerrainRiverBuilder::FollowRiver(PointList& points, RiverShape const& before, RiverShape const& after)
{
    if (points.empty())
        return;

    for (Vector2* end : { &points.front(), &points.back() })
    {
        const RiverShape::Place place = before.Locate(*end);
        if (place.hit.beside < 0.f) { *end += after.GetPlaceAtMark(place.mark) - before.GetPlaceAtMark(place.mark); }
    }
}

void TerrainRiverBuilder::Dig(RiverPtr const& river, State& state, Edits& edits, PaintBuffer& paint)
{
    state.shape = nullptr;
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
    if (state.points.size() < 2)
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
    state.shape = std::make_shared<RiverShape>(state.points, state.settings, state.seed, state.marks, surroundings);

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

float TerrainRiverBuilder::GetNaturalGround(float x, float z) const
{
    for (Ogre::Terrain* page : GetPages())
    {
        const PageGrid grid(page);
        const float vertex_x = grid.VertexX(x), vertex_y = grid.VertexY(z);
        if (!grid.Contains(vertex_x, vertex_y))
            continue;

        auto get_height = [&](int column, int row)
        {
            const int index = row * grid.size + column;
            for (RiverPtr const& river : m_rivers)
            {
                if (river == m_dug_river)
                    break; // The later ones aren't there now
                if (!river->state.ground)
                    continue;
                auto heights = river->state.ground->heights.find(page);
                if (heights == river->state.ground->heights.end())
                    continue;
                auto found = std::lower_bound(heights->second.begin(), heights->second.end(), index, [](Carved const& c, int i) { return c.index < i; });
                if (found != heights->second.end() && found->index == index)
                    return found->original; // The first river knows best
            }
            return page->getHeightAtPoint(column, row);
        };
        const int column = std::min(static_cast<int>(vertex_x), grid.size - 2), row = std::min(static_cast<int>(vertex_y), grid.size - 2);
        const float part_x = vertex_x - column, part_y = vertex_y - row;
        return Math::lerp(Math::lerp(get_height(column, row), get_height(column + 1, row), part_x),
            Math::lerp(get_height(column, row + 1), get_height(column + 1, row + 1), part_x), part_y);
    }
    return GetGround(x, z);
}

static std::vector<RiverHit> MeasurePage(RiverShape const& shape, float left, float top, float step_x, float step_z, int size,
    std::vector<RiverShape const*> const& main_rivers, RiverGrid& grid)
{
    Vector2 area_min, area_max;
    shape.GetArea(area_min, area_max);
    grid = RiverGrid::Crop(left, top, step_x, step_z, size, area_min, area_max);
    return shape.Measure(grid, main_rivers);
}

void TerrainRiverBuilder::CarvePage(Ogre::Terrain* page, State const& state, std::vector<RiverShape const*> const& main_rivers, Edits& edits, CarvedGround& ground) const
{
    const PageGrid page_grid(page);
    std::unordered_map<int, Edits::Height>& page_edits = edits.heights[page];
    RiverGrid grid;
    const std::vector<RiverHit> hits = MeasurePage(*state.shape, page_grid.left, page_grid.bottom, page_grid.spacing, -page_grid.spacing, page_grid.size, main_rivers, grid);
    for (size_t i = 0; i < hits.size(); i++)
    {
        const int x = grid.first_column + static_cast<int>(i) % grid.columns;
        const int y = grid.first_row + static_cast<int>(i) / grid.columns;
        const int index = y * page_grid.size + x;
        const float original = page->getHeightAtPoint(x, y);
        if (!hits[i].IsNear() || hits[i].GetBankHeight() > original + EDGE_HEIGHT)
            continue;

        float edit = 0.f;
        auto found = page_edits.find(index);
        if (found != page_edits.end())
        {
            edit = found->second.change;
            page_edits.erase(found);
        }
        const float carved = std::max(0.f, hits[i].Carve(original, state.settings.soft_edge) + edit); // Heightmaps can't store negative values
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
    const std::vector<RiverHit> hits = MeasurePage(*state.shape, left, top, texel, texel, size, main_rivers, grid);
    for (size_t i = 0; i < hits.size(); i++)
    {
        if (!hits[i].IsNear())
            continue;

        const int column = static_cast<int>(i) % grid.columns, row = static_cast<int>(i) / grid.columns;
        const int index = (grid.first_row + row) * size + grid.first_column + column;
        const float height = GetGround(grid.WorldX(column), grid.WorldZ(row));
        const float depth = height - std::min(height, std::max(hits[i].bed, hits[i].GetBankHeight()));
        // Between the arms of a delta there is the same as on their bed
        const float sand = hits[i].is_delta ? Fade(hits[i].beside, 2.5f + GetGroundNoise(grid.WorldX(column), grid.WorldZ(row), 9.f) * 2.f, 1.f) : 0.f;
        const float bank = std::max(sand, std::min(1.f, depth / BANK_BLEND_DEPTH) * GetBankCover(hits[i], state.settings.water.exists, height, grid.WorldX(column), grid.WorldZ(row)));
        const float bed = std::max(sand, std::min(bank, Math::Clamp(0.5f - hits[i].beside / BED_BLEND_LENGTH, 0.f, 1.f)));
        if (bank <= 0.f || page_edits.count(index) > 0)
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
            value = apply(value, state.settings.bank_layer, bank);
            value = apply(value, state.settings.bed_layer, bed);
            set_pixel(layer, index, value, /*is_edited:*/false);
        }
    }
}
