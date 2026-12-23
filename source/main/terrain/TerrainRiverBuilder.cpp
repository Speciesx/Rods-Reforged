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
#include "TerrainPageGrid.h"
#include "TerrainRoadBuilder.h"
#include "TerrainSculptor.h"
#include "TerrainTreePainter.h"

#include <Terrain/OgreTerrainGroup.h>
#include <Terrain/OgreTerrainLayerBlendMap.h>

#include <algorithm>
#include <cmath>

using namespace RoR;
using Ogre::Math;
using Ogre::Vector2;
using Ogre::Vector3;

static const float PICK_PIXELS = 14.f;
static const float DRAG_PIXELS = 5.f;      //!< Less is just a click
static const float MIN_DISTANCE = 3.f;     //!< Between two points
static const float BED_BLEND_LENGTH = 0.6f;  //!< Between the textures, meters
static const float BANK_BLEND_DEPTH = 0.5f;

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
    const Vector2 place(input.cursor.x, input.cursor.z);
    if (!points.empty() && (m_builds_at_front ? points.front() : points.back()).distance(place) < MIN_DISTANCE)
        return;

    float start = m_river->state.start;
    points.insert(m_builds_at_front ? points.begin() : points.end(), place);
    if (m_builds_at_front)
    {
        start -= RiverShape(points, settings, 0, 0.f, nullptr).GetSectionAt(1).along;
    }
    this->Commit(points, m_river->state.settings, start);
    m_selected_point = m_builds_at_front ? 0 : static_cast<int>(points.size()) - 1;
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
        this->Commit(points, m_river->state.settings, m_river->state.start);
    }
}

void TerrainRiverBuilder::UpdatePreview(TerrainEditorInput const& input)
{
    m_preview = RiverShape();
    if (!m_river)
        return;

    State const& state = m_river->state;
    PointList points = state.points;
    float start = state.start;
    if (m_drag_point >= 0)
    {
        if (!m_is_dragging)
            return;
        points[m_drag_point] = m_drag_position;
    }
    else if (m_is_building && input.cursor_valid && !input.shift && !m_hovered.river && !points.empty())
    {
        const Vector2 place(input.cursor.x, input.cursor.z);
        if ((m_builds_at_front ? points.front() : points.back()).distance(place) < MIN_DISTANCE)
            return;
        points.insert(m_builds_at_front ? points.begin() : points.end(), place);
        if (m_builds_at_front)
        {
            start -= RiverShape(points, state.settings, 0, 0.f, nullptr).GetSectionAt(1).along;
        }
    }
    else
    {
        return;
    }
    if (points.size() > 1)
    {
        m_preview = RiverShape(points, state.settings, state.seed, start, nullptr);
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
        this->Commit(m_river->state.points, settings, m_river->state.start);
    }
}

void TerrainRiverBuilder::DeletePoint()
{
    this->EndStroke();
    if (!m_river || m_selected_point < 0)
        return;

    PointList points = m_river->state.points;
    float start = m_river->state.start;
    if (m_selected_point == 0 && points.size() > 1)
    {
        start += RiverShape(points, settings, 0, 0.f, nullptr).GetSectionAt(1).along;
    }
    points.erase(points.begin() + m_selected_point);
    this->Commit(points, m_river->state.settings, start);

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

void TerrainRiverBuilder::Commit(PointList const& points, RiverSettings const& new_settings, float start)
{
    const State before = m_river->state;
    State after = before;
    after.points = points;
    after.settings = new_settings;
    after.start = start;

    m_history.BeginGroup();
    this->Carve(after);
    m_history.Push(std::make_unique<RiverCommand>(m_river, before, after));
    m_history.EndGroup();
    m_river->state = after;
}

void TerrainRiverBuilder::Carve(State& state)
{
    m_sculptor.EndStroke();
    const std::shared_ptr<CarvedGround const> old_ground = state.ground;
    if (old_ground)
    {
        this->RestoreGround(*old_ground);
    }

    state.shape = nullptr;
    state.ground = nullptr;
    TerrainPainter::Changes paint;
    auto ground = std::make_shared<CarvedGround>();
    if (state.points.size() > 1)
    {
        state.shape = std::make_shared<RiverShape>(state.points, state.settings, state.seed, state.start, GetGround);
    }

    // The textures depend on the ground before and after, so they are first
    const bool has_layers = m_painter.GetLayerNames().size() > 1;
    const std::vector<Ogre::Terrain*> pages = GetPages();
    for (Ogre::Terrain* page : pages)
    {
        if (has_layers) { this->PaintPage(page, state, old_ground.get(), *ground, paint); }
    }
    if (state.shape)
    {
        for (Ogre::Terrain* page : pages) { this->CarvePage(page, *state.shape, state.settings, *ground); }

        std::vector<TerrainSculptor::Change> changes;
        for (auto const& pair : ground->heights)
        {
            const int size = pair.first->getSize();
            for (Carved const& vertex : pair.second) { changes.push_back({ pair.first, vertex.index % size, vertex.index / size, vertex.carved }); }
        }
        m_sculptor.ApplyChanges(changes);
        state.ground = ground;

        std::vector<TerrainRoadBuilder::Segment> bed;
        std::vector<RiverSection> const& sections = state.shape->GetSections();
        for (size_t i = 1; i < sections.size(); i++)
        {
            RiverSection const& a = sections[i - 1];
            RiverSection const& b = sections[i];
            const float half_width = std::max(b.half_width[0], b.half_width[1]);
            const Vector3 a_side = Vector3(-a.direction.y, 0.f, a.direction.x) * half_width;
            const Vector3 b_side = Vector3(-b.direction.y, 0.f, b.direction.x) * half_width;
            bed.push_back({ a.position, b.position, half_width, /*is_on_ground:*/true, 0, a_side, b_side });
        }
        m_tree_painter.DeleteTreesOnRoad(bed);
    }
    m_sculptor.FinishChanges();
    m_painter.ApplyChanges(paint);
}

void TerrainRiverBuilder::RestoreGround(CarvedGround const& ground)
{
    std::vector<TerrainSculptor::Change> changes;
    for (auto const& pair : ground.heights)
    {
        Ogre::Terrain* page = pair.first;
        const int size = page->getSize();
        for (Carved const& vertex : pair.second)
        {
            const int x = vertex.index % size, y = vertex.index / size;
            if (page->getHeightAtPoint(x, y) == vertex.carved) { changes.push_back({ page, x, y, vertex.original }); }
        }
    }
    m_sculptor.ApplyChanges(changes);
}

static std::vector<RiverHit> MeasurePage(RiverShape const& shape, float left, float top, float step_x, float step_z, int size, RiverGrid& grid)
{
    Vector2 area_min, area_max;
    shape.GetArea(area_min, area_max);
    grid = RiverGrid::Crop(left, top, step_x, step_z, size, area_min, area_max);
    return shape.Measure(grid);
}

void TerrainRiverBuilder::CarvePage(Ogre::Terrain* page, RiverShape const& shape, RiverSettings const& river_settings, CarvedGround& ground) const
{
    const PageGrid page_grid(page);
    RiverGrid grid;
    const std::vector<RiverHit> hits = MeasurePage(shape, page_grid.left, page_grid.bottom, page_grid.spacing, -page_grid.spacing, page_grid.size, grid);
    for (size_t i = 0; i < hits.size(); i++)
    {
        const int x = grid.first_column + static_cast<int>(i) % grid.columns;
        const int y = grid.first_row + static_cast<int>(i) / grid.columns;
        const float original = page->getHeightAtPoint(x, y);
        const float carved = std::max(0.f, hits[i].Carve(original, river_settings.soft_edge)); // Heightmaps can't store negative values
        if (carved < original)
        {
            ground.heights[page].push_back({ y * page_grid.size + x, original, carved });
        }
    }
}

void TerrainRiverBuilder::PaintPage(Ogre::Terrain* page, State const& state, CarvedGround const* old_ground, CarvedGround& ground, TerrainPainter::Changes& changes) const
{
    struct Pixel { int index; float bank, bed; }; // Share of the textures
    std::vector<Pixel> pixels;
    const int size = page->getLayerBlendMapSize();
    if (state.shape)
    {
        // Image space is top-down, see `TerrainPainter::ApplyBrush()`
        const float texel = page->getWorldSize() / size;
        const float left = page->getPosition().x - page->getWorldSize() * 0.5f + texel * 0.5f;
        const float top = page->getPosition().z - page->getWorldSize() * 0.5f + texel * 0.5f;
        RiverGrid grid;
        const std::vector<RiverHit> hits = MeasurePage(*state.shape, left, top, texel, texel, size, grid);
        for (size_t i = 0; i < hits.size(); i++)
        {
            if (!hits[i].IsNear())
                continue;

            const int column = static_cast<int>(i) % grid.columns, row = static_cast<int>(i) / grid.columns;
            const float height = GetGround(grid.WorldX(column), grid.WorldZ(row));
            const float depth = height - std::min(height, std::max(hits[i].bed, hits[i].GetBankHeight()));
            const float bank = std::min(1.f, depth / BANK_BLEND_DEPTH);
            const float bed = std::min(bank, Math::Clamp(0.5f - hits[i].beside / BED_BLEND_LENGTH, 0.f, 1.f));
            if (bank > 0.f)
            {
                pixels.push_back({ (grid.first_row + row) * size + grid.first_column + column, bank, bed });
            }
        }
    }

    const int num_layers = page->getLayerCount();
    for (int layer = 1; layer < num_layers; layer++)
    {
        // Layer N covers everything below it: a texture shows if its layer is there and those above aren't
        auto apply = [layer](float value, int texture_layer, float share)
        {
            if (layer < texture_layer)
                return value;
            return value + ((layer == texture_layer ? 1.f : 0.f) - value) * share;
        };

        const TerrainPainter::MapKey key(page, layer);
        float const* current = page->getLayerBlendMap(static_cast<Ogre::uint8>(layer))->getBlendPointer();
        static const std::vector<Carved> NOTHING;
        std::vector<Carved> const* old_values = &NOTHING;
        if (old_ground)
        {
            auto found = old_ground->maps.find(key);
            if (found != old_ground->maps.end()) { old_values = &found->second; }
        }

        // Both lists are sorted: what the river had painted before gets back its texture or a new one
        std::vector<TerrainPainter::Pixel>& new_values = changes[key];
        std::vector<Carved>& carved = ground.maps[key];
        auto old_value = old_values->begin();
        auto pixel = pixels.begin();
        while (old_value != old_values->end() || pixel != pixels.end())
        {
            const bool has_old = old_value != old_values->end() && (pixel == pixels.end() || old_value->index <= pixel->index);
            const bool has_new = pixel != pixels.end() && (old_value == old_values->end() || pixel->index <= old_value->index);
            const int index = has_new ? pixel->index : old_value->index;
            const float original = (has_old && current[index] == old_value->carved) ? old_value->original : current[index];
            float value = original;
            if (has_new)
            {
                value = apply(value, state.settings.bank_layer, pixel->bank);
                value = apply(value, state.settings.bed_layer, pixel->bed);
                if (value != original) { carved.push_back({ index, original, value }); }
                ++pixel;
            }
            if (has_old) { ++old_value; }
            if (value != current[index]) { new_values.push_back({ index, value }); }
        }
    }
}
