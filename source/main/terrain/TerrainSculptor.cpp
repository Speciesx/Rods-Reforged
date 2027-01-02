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

#include "TerrainSculptor.h"

#include "Actor.h"
#include "ActorManager.h"
#include "GameContext.h"
#include "Terrain.h"
#include "TerrainGeometryManager.h"
#include "TerrainObjectManager.h"
#include "TerrainPageGrid.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_map>

using namespace RoR;
using namespace Ogre;

static const float  RAISE_SPEED = 30.f;       //!< m/s at full strength
static const float  BLEND_SPEED = 20.f;       //!< Smooth/flatten: share of the difference applied per second at full strength
static const float  ROAD_SLOPE = 0.5f;        //!< Of the ground beside roads, height per length
static const float  ROAD_SLOPE_LENGTH = 40.f; //!< At most, then it gets steeper
static const float  BRIDGE_CLEARANCE = 1.5f;  //!< Ground which sticks out more than this isn't cut away

struct TerrainSculptor::HeightCommand: public TerrainEditCommand
{
    HeightCommand(TerrainSculptor& sculptor, std::vector<PageEdit> page_edits, bool with_objects):
        owner(sculptor), pages(std::move(page_edits)), moved_objects(with_objects) {}

    void Undo() override { this->Apply(true); }
    void Redo() override { this->Apply(false); }

    void Apply(bool undo)
    {
        for (PageEdit const& edit : pages)
        {
            owner.WritePage(edit, undo ? edit.before : edit.after);
        }
        TerrainSculptor::LiftActorsAboveGround(pages, undo);
        if (moved_objects)
        {
            TerrainSculptor::MoveObjectsWithGround(pages, undo);
        }
    }

    TerrainSculptor&      owner;
    std::vector<PageEdit> pages;
    bool                  moved_objects;
};

void TerrainSculptor::Update(TerrainEditorInput const& input, float dt)
{
    if (input.pressed)
    {
        m_stroke_active = true;
        m_flatten_height = input.cursor.y;
    }

    if (!input.held)
    {
        this->EndStroke();
    }
    else if (m_stroke_active && input.cursor_valid)
    {
        this->ApplyBrush(input.cursor, input.shift, std::min(dt, 0.1f));
    }
}

float TerrainSculptor::GetRaiseSpeed() { return RAISE_SPEED; }

void TerrainSculptor::ApplyBrush(Vector3 const& center, bool invert, float dt)
{
    TerrainGeometryManager* geometry = App::GetGameContext()->GetTerrain()->getGeometryManager();
    Ogre::TerrainGroup* group = geometry->getTerrainGroup();

    TerrainSculptMode tool = mode;
    if (invert && tool == TerrainSculptMode::RAISE)
        tool = TerrainSculptMode::LOWER;
    else if (invert && tool == TerrainSculptMode::LOWER)
        tool = TerrainSculptMode::RAISE;

    std::vector<Change> changes;

    // First compute all new heights from the unchanged terrain, then write them (matters for smoothing)
    Ogre::TerrainGroup::TerrainIterator itor = group->getTerrainIterator();
    while (itor.hasMoreElements())
    {
        Ogre::Terrain* page = itor.getNext()->instance;
        if (!page || !page->isLoaded())
            continue;

        const PageGrid grid(page);
        const int x0 = std::max(0, static_cast<int>(std::ceil(grid.VertexX(center.x - m_brush.radius))));
        const int x1 = std::min(grid.size - 1, static_cast<int>(std::floor(grid.VertexX(center.x + m_brush.radius))));
        const int y0 = std::max(0, static_cast<int>(std::ceil(grid.VertexY(center.z + m_brush.radius))));
        const int y1 = std::min(grid.size - 1, static_cast<int>(std::floor(grid.VertexY(center.z - m_brush.radius))));

        for (int y = y0; y <= y1; y++)
        {
            for (int x = x0; x <= x1; x++)
            {
                const float wx = grid.WorldX(x);
                const float wz = grid.WorldZ(y);
                const float weight = m_brush.GetWeight(center, wx, wz);
                if (weight <= 0.f)
                    continue;

                const float height = page->getHeightAtPoint(x, y);
                float result = height;
                switch (tool)
                {
                case TerrainSculptMode::RAISE:
                    result = height + weight * m_brush.strength * RAISE_SPEED * dt;
                    break;
                case TerrainSculptMode::LOWER:
                    result = height - weight * m_brush.strength * RAISE_SPEED * dt;
                    break;
                case TerrainSculptMode::FLATTEN:
                    result = height + (m_flatten_height - height) * std::min(1.f, weight * m_brush.strength * BLEND_SPEED * dt);
                    break;
                case TerrainSculptMode::SMOOTH:
                {
                    float sum = 0.f;
                    for (int dy = -1; dy <= 1; dy++)
                    {
                        for (int dx = -1; dx <= 1; dx++)
                        {
                            const int nx = x + dx;
                            const int ny = y + dy;
                            sum += grid.Contains(nx, ny) ? page->getHeightAtPoint(nx, ny)
                                : group->getHeightAtWorldPosition(grid.WorldX(nx), 0.f, grid.WorldZ(ny));
                        }
                    }
                    result = height + (sum / 9.f - height) * std::min(1.f, weight * m_brush.strength * BLEND_SPEED * dt);
                    break;
                }
                }

                result = std::max(0.f, result); // Heightmaps can't store negative values
                if (result != height)
                {
                    changes.push_back({page, x, y, result});
                }
            }
        }
    }

    this->ApplyChanges(changes);
}

void TerrainSculptor::ApplyChanges(std::vector<Change> const& changes)
{
    if (changes.empty())
        return;

    m_unsaved_heights = true;
    for (Change const& change : changes)
    {
        const Ogre::Rect vertex(change.x, change.y, change.x + 1, change.y + 1);
        if (m_stroke_heights.find(change.page) == m_stroke_heights.end())
        {
            float const* data = change.page->getHeightData();
            const size_t count = static_cast<size_t>(change.page->getSize()) * change.page->getSize();
            m_stroke_heights[change.page].assign(data, data + count);
            m_stroke_rects[change.page] = vertex;
        }
        else
        {
            m_stroke_rects[change.page].merge(vertex);
        }
        change.page->setHeightAtPoint(change.x, change.y, change.height);
    }

    for (auto& pair : m_stroke_rects)
    {
        pair.first->updateGeometry();
    }
    App::GetGameContext()->GetTerrain()->getGeometryManager()->NotifyHeightsEdited();
}

void TerrainSculptor::EndStroke()
{
    if (!m_stroke_active)
        return;
    m_stroke_active = false;
    this->FinishShaping();
}

void TerrainSculptor::FinishShaping()
{
    m_history.BeginGroup();
    const std::vector<PageEdit> edits = this->FinishEdit();
    if (!edits.empty() && on_brush_finished)
    {
        on_brush_finished([&edits](float x, float z) { return GetGroundChange(edits, /*undone:*/false, x, z); });
    }
    m_history.EndGroup();
}

std::vector<TerrainSculptor::PageEdit> TerrainSculptor::FinishEdit()
{
    std::vector<PageEdit> edits;
    for (auto& pair : m_stroke_rects)
    {
        PageEdit edit;
        edit.page = pair.first;
        edit.rect = pair.second;
        const int size = edit.page->getSize();
        std::vector<float> const& original = m_stroke_heights[edit.page];
        float const* current = edit.page->getHeightData();
        for (int y = edit.rect.top; y < edit.rect.bottom; y++)
        {
            edit.before.insert(edit.before.end(), &original[y * size + edit.rect.left], &original[y * size] + edit.rect.right);
            edit.after.insert(edit.after.end(), current + y * size + edit.rect.left, current + y * size + edit.rect.right);
        }
        edit.page->update(); // Normals, light map and composite map
        this->AddChangedArea(edit);
        edits.push_back(std::move(edit));
    }
    m_stroke_rects.clear();
    m_stroke_heights.clear();

    if (edits.empty())
        return edits;

    LiftActorsAboveGround(edits, /*undone:*/false);
    if (move_objects)
    {
        MoveObjectsWithGround(edits, /*undone:*/false);
    }
    m_history.Push(std::make_unique<HeightCommand>(*this, edits, move_objects));
    return edits;
}

struct BedHit
{
    float distance; //!< From the edge, negative on the road bed
    float height;
    Ogre::Vector2 center;
};

static BedHit MeasureBed(TerrainSculptor::RoadBed const& bed, float x, float z)
{
    const Ogre::Vector2 a(bed.start.x, bed.start.z);
    const Ogre::Vector2 ab(bed.end.x - a.x, bed.end.z - a.y);
    const float t = Ogre::Math::Clamp((Ogre::Vector2(x, z) - a).dotProduct(ab) / std::max(ab.squaredLength(), 0.01f), 0.f, 1.f);
    const Ogre::Vector2 center = a + ab * t;
    return { (center - Ogre::Vector2(x, z)).length() - bed.half_width, bed.start.y + (bed.end.y - bed.start.y) * t, center };
}

static bool AreNear(TerrainSculptor::RoadBed const& a, TerrainSculptor::RoadBed const& b, float distance)
{
    auto apart = [distance](float a1, float a2, float b1, float b2)
    {
        return std::min(a1, a2) - distance > std::max(b1, b2) || std::min(b1, b2) - distance > std::max(a1, a2);
    };
    return !apart(a.start.x, a.end.x, b.start.x, b.end.x) && !apart(a.start.z, a.end.z, b.start.z, b.end.z);
}

static bool IsAsFitted(TerrainSculptor::FittedVertex const& vertex, float height)
{
    return std::abs(vertex.fitted - height) < 0.001f;
}

/// If the ground was shaped otherwise after the road, that counts
static float GetOriginalHeight(TerrainSculptor::FittedVertex const& vertex, float height)
{
    return IsAsFitted(vertex, height) ? vertex.original : height;
}

float TerrainSculptor::GetOriginalHeight(float x, float z, FittedGround const& fitted)
{
    Ogre::TerrainGroup::TerrainIterator itor = App::GetGameContext()->GetTerrain()->getGeometryManager()->getTerrainGroup()->getTerrainIterator();
    while (!fitted.empty() && itor.hasMoreElements())
    {
        Ogre::Terrain* page = itor.getNext()->instance;
        if (!page || !page->isLoaded())
            continue;

        const PageGrid grid(page);
        const float vertex_x = grid.VertexX(x), vertex_y = grid.VertexY(z);
        if (!grid.Contains(vertex_x, vertex_y))
            continue;

        auto get_height = [&](int column, int row)
        {
            const float height = page->getHeightAtPoint(column, row);
            auto found = fitted.find({ page, row * grid.size + column });
            return found != fitted.end() ? ::GetOriginalHeight(found->second, height) : height;
        };
        const int column = std::min(static_cast<int>(vertex_x), grid.size - 2), row = std::min(static_cast<int>(vertex_y), grid.size - 2);
        const float part_x = vertex_x - column, part_y = vertex_y - row;
        return Ogre::Math::lerp(Ogre::Math::lerp(get_height(column, row), get_height(column + 1, row), part_x),
            Ogre::Math::lerp(get_height(column, row + 1), get_height(column + 1, row + 1), part_x), part_y);
    }
    return App::GetGameContext()->GetTerrain()->getHeightAt(x, z);
}

/// What a road wants from the ground at one place
struct RoadShape
{
    bool  is_bed = false;
    float bed_height = 0.f;
    Ogre::Vector2 center = Ogre::Vector2::ZERO; //!< The nearest place on the road, if there's any limit
    float lowest = -std::numeric_limits<float>::max(); //!< Beside the bed: at most a slope away from its height
    float highest = std::numeric_limits<float>::max();
};

static RoadShape MeasureRoad(std::vector<TerrainSculptor::RoadBed const*> const& road, std::vector<TerrainSculptor::RoadBed const*> const& bridges,
    std::vector<TerrainSculptor::RoadBed const*> const& others, float x, float z, float margin, float spacing)
{
    RoadShape shape;
    auto limit = [&shape](float bed_y, float beside)
    {
        if (beside > 0.f && beside < ROAD_SLOPE_LENGTH)
        {
            const float difference = beside * ROAD_SLOPE / (1.f - beside / ROAD_SLOPE_LENGTH);
            shape.lowest = std::max(shape.lowest, bed_y - difference);
            shape.highest = std::min(shape.highest, bed_y + difference);
        }
    };

    std::map<int, float> bridge_distances; // To the centre line, for each road
    for (TerrainSculptor::RoadBed const* bridge : bridges)
    {
        if (!bridge->keeps_ground)
            continue;
        const float distance = MeasureBed(*bridge, x, z).distance + bridge->half_width;
        auto entry = bridge_distances.emplace(bridge->road_index, distance).first;
        entry->second = std::min(entry->second, distance);
    }

    float nearest = std::numeric_limits<float>::max();
    int nearest_rank = std::numeric_limits<int>::max();
    std::map<int, std::pair<float, float>> nearest_of_ranks; // Distance and height
    for (TerrainSculptor::RoadBed const* bed : road)
    {
        const BedHit hit = MeasureBed(*bed, x, z);
        auto bridge = bridge_distances.find(bed->road_index);
        if (bridge != bridge_distances.end()
            && Ogre::Math::Sqr(hit.distance + bed->half_width) > Ogre::Math::Sqr(bridge->second) + Ogre::Math::Sqr(spacing))
            continue; // The road ended before the bridge
        const float beside = hit.distance - margin;
        const int rank = (hit.distance <= 0.f) ? bed->rank : std::numeric_limits<int>::max(); // Beside all roads only the distance counts
        if (rank < nearest_rank || (rank == nearest_rank && beside < nearest))
        {
            nearest_rank = rank;
            nearest = beside;
            shape.bed_height = hit.height;
            shape.center = hit.center;
        }
        limit(hit.height, beside);
        if (beside <= 0.f)
        {
            auto entry = nearest_of_ranks.emplace(bed->rank, std::make_pair(beside, hit.height)).first;
            if (beside < entry->second.first) { entry->second = { beside, hit.height }; }
        }
    }
    shape.is_bed = nearest <= 0.f;
    if (shape.is_bed) // The triangles around this place reach below everything which meets here
    {
        for (auto const& entry : nearest_of_ranks) { shape.bed_height = std::min(shape.bed_height, entry.second.second); }
    }

    for (TerrainSculptor::RoadBed const* bed : others)
    {
        if (bed->has_slopes)
        {
            const BedHit hit = MeasureBed(*bed, x, z);
            limit(hit.height, hit.distance - margin);
        }
    }
    return shape;
}

void TerrainSculptor::FitToRoad(std::vector<RoadBed> const& road, std::vector<RoadBed> const& old_road, std::vector<RoadBed> const& changed,
    std::vector<RoadBed> const& others, FittedGround& fitted)
{
    this->EndStroke();

    std::vector<Change> changes;
    Ogre::TerrainGroup::TerrainIterator itor = App::GetGameContext()->GetTerrain()->getGeometryManager()->getTerrainGroup()->getTerrainIterator();
    while (itor.hasMoreElements())
    {
        Ogre::Terrain* page = itor.getNext()->instance;
        if (!page || !page->isLoaded())
            continue;

        const PageGrid grid(page);
        // The ground is a grid: the vertices next to the road must be level, too, or the triangles between cut into it
        const float margin = grid.spacing * 1.5f;
        std::vector<bool> is_done(static_cast<size_t>(grid.size) * grid.size, false);
        struct Steepness
        {
            bool          is_measured = false;
            bool          is_behind = false; //!< Beside the road; there may be a steep place between
            float         steeper = 0.f;
            Ogre::Vector2 center;
        };
        std::unordered_map<int, Steepness> steepness;
        for (RoadBed const& area : changed)
        {
            const float reach = area.half_width + margin + ROAD_SLOPE_LENGTH;
            auto find_near = [&area, reach, margin](std::vector<RoadBed> const& beds, bool is_bridge)
            {
                std::vector<RoadBed const*> found;
                for (RoadBed const& bed : beds)
                {
                    if (bed.is_bridge == is_bridge && AreNear(bed, area, reach + bed.half_width + margin + ROAD_SLOPE_LENGTH)) { found.push_back(&bed); }
                }
                return found;
            };
            const std::vector<RoadBed const*> near_road = find_near(road, false), near_bridges = find_near(road, true);
            const std::vector<RoadBed const*> near_old_road = find_near(old_road, false), near_old_bridges = find_near(old_road, true);
            const std::vector<RoadBed const*> near_others = find_near(others, false);

            // How far the ground was beyond the usual slope beside the old road
            auto measure_steepness = [&](int x, int y)
            {
                Steepness& result = steepness[y * grid.size + x];
                if (result.is_measured)
                    return result;

                result.is_measured = true;
                const float height = page->getHeightAtPoint(x, y);
                auto known = fitted.find({page, y * grid.size + x});
                if (known != fitted.end() && IsAsFitted(known->second, height))
                {
                    result.steeper = known->second.steeper;
                    return result;
                }
                const RoadShape shape = MeasureRoad(near_old_road, near_old_bridges, near_others, grid.WorldX(x), grid.WorldZ(y), margin, grid.spacing);
                if (shape.lowest <= shape.highest && !near_old_road.empty())
                {
                    result.steeper = height - Ogre::Math::Clamp(height, shape.lowest, shape.highest);
                    result.is_behind = !shape.is_bed;
                    result.center = shape.center;
                }
                return result;
            };
            // Behind a steep place it counts, too, else there would be a ditch behind the edge of a cliff
            auto get_steeper = [&](int x, int y)
            {
                const Steepness place = measure_steepness(x, y);
                float steeper = place.steeper;
                if (!place.is_behind)
                    return steeper;

                const Ogre::Vector2 here(static_cast<float>(x), static_cast<float>(y));
                const Ogre::Vector2 path = Ogre::Vector2(grid.VertexX(place.center.x), grid.VertexY(place.center.y)) - here;
                const int steps = std::min(static_cast<int>(path.length()), static_cast<int>(ROAD_SLOPE_LENGTH / grid.spacing));
                for (int step = 1; step <= steps; step++)
                {
                    const Ogre::Vector2 vertex = here + path.normalisedCopy() * static_cast<float>(step);
                    const int vx = static_cast<int>(std::lround(vertex.x)), vy = static_cast<int>(std::lround(vertex.y));
                    if (vx < 0 || vy < 0 || vx >= grid.size || vy >= grid.size)
                        break;
                    const float other = measure_steepness(vx, vy).steeper;
                    if (std::abs(other) > std::abs(steeper)) { steeper = other; }
                }
                return steeper;
            };

            const int x0 = std::max(0, static_cast<int>(std::ceil(grid.VertexX(std::min(area.start.x, area.end.x) - reach))));
            const int x1 = std::min(grid.size - 1, static_cast<int>(std::floor(grid.VertexX(std::max(area.start.x, area.end.x) + reach))));
            const int y0 = std::max(0, static_cast<int>(std::ceil(grid.VertexY(std::max(area.start.z, area.end.z) + reach))));
            const int y1 = std::min(grid.size - 1, static_cast<int>(std::floor(grid.VertexY(std::min(area.start.z, area.end.z) - reach))));
            for (int y = y0; y <= y1; y++)
            {
                for (int x = x0; x <= x1; x++)
                {
                    const int index = y * grid.size + x;
                    const float wx = grid.WorldX(x);
                    const float wz = grid.WorldZ(y);
                    if (is_done[index] || MeasureBed(area, wx, wz).distance >= margin + ROAD_SLOPE_LENGTH)
                        continue;
                    is_done[index] = true;

                    if (std::any_of(near_others.begin(), near_others.end(),
                        [wx, wz, margin](RoadBed const* bed) { return MeasureBed(*bed, wx, wz).distance <= margin; }))
                    {
                        continue; // The road which was there first keeps its ground
                    }

                    const float height = page->getHeightAtPoint(x, y);
                    float original = height;
                    const float steeper = get_steeper(x, y);
                    auto known = fitted.find({page, index});
                    if (known != fitted.end())
                    {
                        original = ::GetOriginalHeight(known->second, height);
                        fitted.erase(known);
                    }

                    RoadShape shape = MeasureRoad(near_road, near_bridges, near_others, wx, wz, margin, grid.spacing);
                    shape.highest += std::max(0.f, steeper);
                    shape.lowest += std::min(0.f, steeper);

                    float result = original;
                    if (shape.is_bed)
                        result = shape.bed_height;
                    else if (shape.lowest > shape.highest) // Between two parts of the road at different heights
                        result = (shape.lowest + shape.highest) * 0.5f;
                    else
                        result = Ogre::Math::Clamp(original, shape.lowest, shape.highest);
                    for (RoadBed const* bridge : near_bridges)
                    {
                        const BedHit hit = MeasureBed(*bridge, wx, wz);
                        if (hit.distance <= margin && result < hit.height + BRIDGE_CLEARANCE) { result = std::min(result, hit.height); }
                    }
                    result = std::max(0.f, result);

                    if (result != original || steeper != 0.f)
                    {
                        fitted[{page, index}] = {original, result, steeper};
                    }
                    if (result != height)
                    {
                        changes.push_back({page, x, y, result});
                    }
                }
            }
        }
    }

    this->ApplyChanges(changes);
    this->FinishEdit();
}

void TerrainSculptor::AddChangedArea(PageEdit const& edit)
{
    const PageGrid grid(edit.page);
    // The ground slopes up to the next vertices, which didn't change
    m_changed_areas.push_back({ grid.WorldX(edit.rect.left - 1), grid.WorldZ(edit.rect.bottom), grid.WorldX(edit.rect.right), grid.WorldZ(edit.rect.top - 1) });
}

void TerrainSculptor::WritePage(PageEdit const& edit, std::vector<float> const& heights)
{
    size_t i = 0;
    for (int y = edit.rect.top; y < edit.rect.bottom; y++)
    {
        for (int x = edit.rect.left; x < edit.rect.right; x++)
        {
            edit.page->setHeightAtPoint(x, y, heights[i++]);
        }
    }
    m_unsaved_heights = true;
    this->AddChangedArea(edit);
    edit.page->update();
    App::GetGameContext()->GetTerrain()->getGeometryManager()->NotifyHeightsEdited();
}

void TerrainSculptor::LiftActorsAboveGround(std::vector<PageEdit> const& edits, bool undone)
{
    ActorManager* actor_manager = App::GetGameContext()->GetActorManager();
    actor_manager->SyncWithSimThread();

    for (ActorPtr& actor : actor_manager->GetActors())
    {
        float lift = 0.f;
        for (int i = 0; i < actor->ar_num_nodes; i++)
        {
            if (actor->ar_nodes[i].nd_no_ground_contact)
                continue;

            const Ogre::Vector3 pos = actor->ar_nodes[i].AbsPosition;
            for (PageEdit const& edit : edits)
            {
                const PageGrid grid(edit.page);
                const int x = static_cast<int>(std::floor(grid.VertexX(pos.x) + 0.5f));
                const int y = static_cast<int>(std::floor(grid.VertexY(pos.z) + 0.5f));
                if (x < edit.rect.left || x >= edit.rect.right || y < edit.rect.top || y >= edit.rect.bottom)
                    continue;

                const size_t index = static_cast<size_t>((y - edit.rect.top) * (edit.rect.right - edit.rect.left) + (x - edit.rect.left));
                const float old_height = undone ? edit.after[index] : edit.before[index];
                const float new_height = undone ? edit.before[index] : edit.after[index];
                if (new_height > old_height)
                {
                    const float ground = App::GetGameContext()->GetTerrain()->getHeightAt(pos.x, pos.z);
                    lift = std::max(lift, ground - pos.y);
                }
            }
        }

        if (lift > 0.05f)
        {
            actor->resetPosition(actor->ar_nodes[0].AbsPosition + Ogre::Vector3(0.f, lift + 0.05f, 0.f), /*setInitPosition:*/false);
        }
    }
}

float TerrainSculptor::GetGroundChange(std::vector<PageEdit> const& edits, bool undone, float world_x, float world_z)
{
    for (PageEdit const& edit : edits)
    {
        const PageGrid grid(edit.page);
        const float vx = grid.VertexX(world_x);
        const float vy = grid.VertexY(world_z);
        if (!grid.Contains(vx, vy))
            continue;

        // Bilinear sample of the height change, which is zero outside the edited rectangle
        auto change_at = [&edit, undone](int x, int y)
        {
            if (x < edit.rect.left || x >= edit.rect.right || y < edit.rect.top || y >= edit.rect.bottom)
                return 0.f;
            const size_t i = static_cast<size_t>((y - edit.rect.top) * (edit.rect.right - edit.rect.left) + (x - edit.rect.left));
            return undone ? edit.before[i] - edit.after[i] : edit.after[i] - edit.before[i];
        };
        const int x0 = static_cast<int>(vx);
        const int y0 = static_cast<int>(vy);
        const float fx = vx - x0;
        const float fy = vy - y0;
        const float change = (change_at(x0, y0) * (1.f - fx) + change_at(x0 + 1, y0) * fx) * (1.f - fy)
            + (change_at(x0, y0 + 1) * (1.f - fx) + change_at(x0 + 1, y0 + 1) * fx) * fy;
        if (std::abs(change) > 0.01f)
            return change;
    }
    return 0.f;
}

void TerrainSculptor::MoveObjectsWithGround(std::vector<PageEdit> const& edits, bool undone)
{
    TerrainObjectManager* objects = App::GetGameContext()->GetTerrain()->getObjectManager();
    for (TerrainEditorObjectPtr& object : objects->GetEditorObjects())
    {
        const bool is_vehicle = object->special_object_type != TObjSpecialObject::NONE
            && App::GetGameContext()->GetActorManager()->GetActorById(object->actor_instance_id) != ActorManager::ACTORPTR_NULL;
        if (object->tobj_cache_id < 0 || (!object->static_object_node && !is_vehicle))
            continue;

        const Ogre::Vector3 pos = object->getPosition();
        const float change = GetGroundChange(edits, undone, pos.x, pos.z);
        bool is_touched = change != 0.f;
        if (is_vehicle) // It is put on the ground again, also if that only changed under some of the wheels
        {
            static const float VEHICLE_REACH = 5.f;
            for (float x : {-VEHICLE_REACH, 0.f, VEHICLE_REACH})
            {
                for (float z : {-VEHICLE_REACH, 0.f, VEHICLE_REACH})
                {
                    is_touched |= GetGroundChange(edits, undone, pos.x + x, pos.z + z) != 0.f;
                }
            }
        }
        if (is_touched)
        {
            object->setPosition(pos + Ogre::Vector3(0.f, change, 0.f));
        }
    }
}
