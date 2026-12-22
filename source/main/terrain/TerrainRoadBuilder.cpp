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

#include "TerrainRoadBuilder.h"

#include "Application.h"
#include "GameContext.h"
#include "ProceduralRoad.h"
#include "Terrain.h"
#include "TerrainTreePainter.h"

#include <algorithm>
#include <cmath>
#include <iterator>

using namespace RoR;
using Ogre::Vector3;

static const float PICK_DISTANCE = 3.f;
static const float ROAD_HEIGHT = 0.2f;  //!< Surface above the ground
static const float DRAG_STEP = 0.5f;    //!< Rebuilding the mesh and its collision isn't free
static const float AUTOMATIC_BRIDGE_HEIGHT = 4.f; //!< See `ProceduralRoad::addBlock()`

struct TerrainRoadBuilder::RoadCommand: public TerrainEditCommand
{
    RoadCommand(TerrainRoadBuilder& builder, ProceduralObjectPtr target, RoadState old_state, RoadState new_state):
        owner(builder), road(target), before(std::move(old_state)), after(std::move(new_state)) {}

    void Undo() override { this->Apply(before); }
    void Redo() override { this->Apply(after); }

    void Apply(RoadState const& state)
    {
        TerrainRoadBuilder::SetState(road, state);
        owner.m_changed_meshes.push_back(road); // Its shape depends on the ground, which may not be restored yet
    }

    TerrainRoadBuilder& owner;
    ProceduralObjectPtr road;
    RoadState           before;
    RoadState           after;
};

TerrainRoadBuilder::RoadState TerrainRoadBuilder::CopyState(ProceduralObjectPtr const& road)
{
    RoadState state;
    state.smoothing = road->smoothing_num_splits;
    state.collision = road->collision_enabled;
    for (ProceduralPointPtr const& point : road->points)
    {
        state.points.emplace_back(*point.GetRef());
    }
    return state;
}

void TerrainRoadBuilder::SetState(ProceduralObjectPtr road, RoadState const& state)
{
    road->smoothing_num_splits = state.smoothing;
    road->collision_enabled = state.collision;
    road->points.clear();
    for (ProceduralPoint const& point : state.points)
    {
        road->points.push_back(ProceduralPointPtr(new ProceduralPoint(point)));
    }
}

void TerrainRoadBuilder::RebuildChangedMeshes()
{
    for (ProceduralObjectPtr const& road : m_changed_meshes)
    {
        Refresh(road);
    }
    m_changed_meshes.clear();
}

float TerrainRoadBuilder::Segment::GetDistance(float x, float z) const
{
    const Ogre::Vector2 a(start.x, start.z);
    const Ogre::Vector2 ab(end.x - a.x, end.z - a.y);
    const float t = Ogre::Math::Clamp((Ogre::Vector2(x, z) - a).dotProduct(ab) / std::max(ab.squaredLength(), 0.01f), 0.f, 1.f);
    return (a + ab * t - Ogre::Vector2(x, z)).length() - half_width;
}

std::vector<TerrainRoadBuilder::Segment> TerrainRoadBuilder::GetSegments(ProceduralObjectPtr road)
{
    TerrainPtr terrain = App::GetGameContext()->GetTerrain();
    auto is_on_ground = [&terrain](ProceduralBlock const& block)
    {
        if (block.type == RoadType::ROAD_AUTOMATIC)
            return block.position.y - terrain->getHeightAt(block.position.x, block.position.z) < AUTOMATIC_BRIDGE_HEIGHT;
        return block.type != RoadType::ROAD_BRIDGE && block.type != RoadType::ROAD_MONORAIL;
    };

    std::vector<Segment> segments;
    const std::vector<ProceduralBlock> blocks = ProceduralManager::ComputeBlocks(road);
    for (size_t i = 1; i < blocks.size(); i++)
    {
        ProceduralBlock const& a = blocks[i - 1];
        ProceduralBlock const& b = blocks[i];
        if (b.point_index == 0)
            continue; // Smoothing repeats the first point

        segments.push_back({ a.position, b.position, std::max(a.width * 0.5f + a.bwidth, b.width * 0.5f + b.bwidth),
            is_on_ground(a) && is_on_ground(b), b.point_index });
    }
    return segments;
}

/// A road is part of the terrain once it has two points
void TerrainRoadBuilder::Refresh(ProceduralObjectPtr road)
{
    ProceduralManagerPtr manager = App::GetGameContext()->GetTerrain()->getProceduralManager();
    bool listed = false;
    for (int i = 0; i < manager->getNumObjects(); i++)
    {
        listed |= (manager->getObject(i) == road);
    }

    if (road->getNumPoints() < 2)
    {
        manager->deleteObjectMesh(road);
        manager->removeObject(road);
    }
    else if (listed)
    {
        manager->rebuildObjectMesh(road);
    }
    else
    {
        manager->addObject(road);
    }
}

/// Turns the changed point and those next to it along the road (local +X); the others keep the rotation given in the .tobj file
void TerrainRoadBuilder::AlignPoints(ProceduralObjectPtr road, int changed_point)
{
    const int count = road->getNumPoints();
    const int last = std::min(changed_point + 1, count - 1);
    for (int i = std::max(changed_point - 1, 0); i <= last && count > 1; i++)
    {
        const Vector3 direction = road->points[std::min(i + 1, count - 1)]->position - road->points[std::max(i - 1, 0)]->position;
        road->points[i]->rotation = Ogre::Quaternion(Ogre::Radian(std::atan2(-direction.z, direction.x)), Vector3::UNIT_Y);
    }
}

void TerrainRoadBuilder::Update(TerrainEditorInput const& input, float dt)
{
    if (m_drag_point >= 0)
    {
        if (!input.held)
        {
            this->EndStroke();
        }
        else if (input.cursor_valid)
        {
            const Vector3 target = input.cursor + Vector3(0.f, ROAD_HEIGHT, 0.f);
            if (m_road->points[m_drag_point]->position.distance(target) > DRAG_STEP)
            {
                m_road->points[m_drag_point]->position = target;
                AlignPoints(m_road, m_drag_point);
                Refresh(m_road);
            }
        }
        return;
    }

    if (!input.pressed)
        return;

    // Is there a point under the cursor? The current road first, then all others
    std::vector<ProceduralObjectPtr> roads;
    if (m_road) { roads.push_back(m_road); }
    ProceduralManagerPtr manager = App::GetGameContext()->GetTerrain()->getProceduralManager();
    for (int i = 0; i < manager->getNumObjects(); i++)
    {
        roads.push_back(manager->getObject(i));
    }
    for (ProceduralObjectPtr const& road : roads)
    {
        for (int i = 0; i < road->getNumPoints(); i++)
        {
            const Vector3 position = road->points[i]->position;
            if (Ogre::Vector2(position.x - input.cursor.x, position.z - input.cursor.z).length() > PICK_DISTANCE)
                continue;

            m_road = road;
            if (input.shift)
            {
                const RoadState before = CopyState(m_road);
                m_road->deletePoint(i);
                AlignPoints(m_road, i);
                this->Commit(m_road, before);
            }
            else
            {
                m_drag_point = i;
                m_drag_before = CopyState(m_road);
            }
            return;
        }
    }
    if (input.shift)
        return;

    if (!m_road)
    {
        m_road = ProceduralObjectPtr(new ProceduralObject());
        m_road->smoothing_num_splits = smoothing;
        m_road->collision_enabled = collision;
    }
    const RoadState before = CopyState(m_road);
    ProceduralPointPtr point(new ProceduralPoint());
    point->position = input.cursor + Vector3(0.f, ROAD_HEIGHT, 0.f);
    point->type = type;
    point->width = width;
    point->bwidth = border_width;
    point->bheight = border_height;
    point->pillartype = !pillars ? 0 : (type == RoadType::ROAD_MONORAIL ? 2 : 1);
    m_road->points.push_back(point);
    AlignPoints(m_road, m_road->getNumPoints() - 1);
    this->Commit(m_road, before);
}

void TerrainRoadBuilder::EndStroke()
{
    if (m_drag_point < 0)
        return;
    const bool moved = m_road->points[m_drag_point]->position != m_drag_before.points[m_drag_point].position;
    m_drag_point = -1;

    if (moved) // A mere click on a point is no change
    {
        this->Commit(m_road, m_drag_before);
    }
}

void TerrainRoadBuilder::Commit(ProceduralObjectPtr road, RoadState const& before, PointRange extra)
{
    if (std::find(m_edited_roads.begin(), m_edited_roads.end(), road) == m_edited_roads.end())
    {
        m_edited_roads.push_back(road);
    }
    const RoadState after = CopyState(road);
    m_history.BeginGroup();
    m_history.Push(std::make_unique<RoadCommand>(*this, road, before, after));

    // Which points differ? The road may be a long one of the map, the rest of it stays as its author made it.
    const int old_count = static_cast<int>(before.points.size());
    const int new_count = static_cast<int>(after.points.size());
    int same_front = 0, same_back = 0;
    if (before.smoothing == after.smoothing)
    {
        auto is_same = [](ProceduralPoint const& a, ProceduralPoint const& b)
        {
            return a.position == b.position && a.type == b.type && a.width == b.width && a.bwidth == b.bwidth;
        };
        const int common = std::min(old_count, new_count);
        while (same_front < common && is_same(before.points[same_front], after.points[same_front])) { same_front++; }
        while (same_back < common - same_front
            && is_same(before.points[old_count - 1 - same_back], after.points[new_count - 1 - same_back])) { same_back++; }
    }
    const bool is_changed = same_front < std::max(old_count, new_count);
    // A point shapes the segments up to two points away (smoothing)
    auto get_range = [same_front, same_back, is_changed, &extra](int count)
    {
        PointRange range = is_changed ? PointRange{ same_front - 1, count - same_back + 1 } : extra;
        if (extra.last >= extra.first)
        {
            range.first = std::min(range.first, extra.first);
            range.last = std::max(range.last, extra.last);
        }
        return range;
    };
    auto pick = [](std::vector<Segment> const& segments, PointRange range)
    {
        std::vector<Segment> picked;
        std::copy_if(segments.begin(), segments.end(), std::back_inserter(picked),
            [range](Segment const& s) { return s.point_index >= range.first && s.point_index <= range.last; });
        return picked;
    };
    auto add_beds = [](std::vector<Segment> const& segments, std::vector<TerrainSculptor::RoadBed>& beds)
    {
        const Vector3 depth(0.f, ROAD_HEIGHT, 0.f);
        for (Segment const& s : segments)
        {
            if (s.is_on_ground) { beds.push_back({ s.start - depth, s.end - depth, s.half_width }); }
        }
    };

    ProceduralObjectPtr old_road(new ProceduralObject());
    SetState(old_road, before);
    const std::vector<Segment> segments = GetSegments(road);
    const std::vector<Segment> changed = pick(segments, get_range(new_count));
    m_tree_painter.DeleteTreesOnRoad(changed);

    if (fit_ground)
    {
        std::vector<TerrainSculptor::RoadBed> beds, area, others;
        add_beds(segments, beds);
        add_beds(changed, area);
        add_beds(pick(GetSegments(old_road), get_range(old_count)), area);
        ProceduralManagerPtr manager = App::GetGameContext()->GetTerrain()->getProceduralManager();
        for (int i = 0; i < manager->getNumObjects(); i++)
        {
            if (manager->getObject(i) != road) { add_beds(GetSegments(manager->getObject(i)), others); }
        }
        m_sculptor.FitToRoad(beds, area, others, m_fitted_ground[road.GetRef()]);
    }
    m_history.EndGroup();
    Refresh(road); // Last, because its shape depends on the ground
}

void TerrainRoadBuilder::FitCurrentRoad()
{
    this->EndStroke();
    if (m_road && m_road->getNumPoints() > 1)
    {
        this->Commit(m_road, CopyState(m_road), {0, m_road->getNumPoints() - 1});
    }
}

void TerrainRoadBuilder::FollowGround(TerrainSculptor::GroundChange const& get_change)
{
    if (!fit_ground)
        return;

    ProceduralManagerPtr manager = App::GetGameContext()->GetTerrain()->getProceduralManager();
    for (int i = 0; i < manager->getNumObjects(); i++)
    {
        ProceduralObjectPtr road = manager->getObject(i);
        PointRange touched = { road->getNumPoints(), -1 };
        for (Segment const& segment : GetSegments(road))
        {
            if (!segment.is_on_ground)
                continue;

            const Vector3 path = segment.end - segment.start;
            const Vector3 side = Vector3(-path.z, 0.f, path.x).normalisedCopy() * segment.half_width;
            const int steps = std::max(1, static_cast<int>(path.length() / 2.f));
            for (int step = 0; step <= steps; step++)
            {
                const Vector3 center = segment.start + path * (static_cast<float>(step) / steps);
                if (get_change(center.x, center.z) != 0.f || get_change(center.x + side.x, center.z + side.z) != 0.f
                    || get_change(center.x - side.x, center.z - side.z) != 0.f)
                {
                    touched.first = std::min(touched.first, segment.point_index);
                    touched.last = std::max(touched.last, segment.point_index);
                    break;
                }
            }
        }
        if (touched.last < touched.first)
            continue;

        const RoadState before = CopyState(road);
        for (int p = touched.first - 1; p <= touched.last; p++)
        {
            ProceduralPointPtr point = road->points[p];
            if (point->type != RoadType::ROAD_BRIDGE && point->type != RoadType::ROAD_MONORAIL)
            {
                point->position.y += get_change(point->position.x, point->position.z);
            }
        }
        this->Commit(road, before, touched);
    }
}

void TerrainRoadBuilder::FinishRoad()
{
    this->EndStroke();
    m_road = ProceduralObjectPtr();
}

void TerrainRoadBuilder::DeleteRoad()
{
    this->EndStroke();
    if (!m_road)
        return;

    const RoadState before = CopyState(m_road);
    RoadState empty = before;
    empty.points.clear();
    SetState(m_road, empty);
    this->Commit(m_road, before);
    m_road = ProceduralObjectPtr();
}

void TerrainRoadBuilder::ApplySettings()
{
    this->EndStroke();
    if (!m_road)
        return;

    const RoadState before = CopyState(m_road);
    m_road->smoothing_num_splits = smoothing;
    m_road->collision_enabled = collision;
    for (ProceduralPointPtr& point : m_road->points)
    {
        point->type = type;
        point->width = width;
        point->bwidth = border_width;
        point->bheight = border_height;
        point->pillartype = !pillars ? 0 : (type == RoadType::ROAD_MONORAIL ? 2 : 1);
    }
    this->Commit(m_road, before);
}

void TerrainRoadBuilder::DeleteLastPoint()
{
    this->EndStroke();
    if (!m_road || m_road->getNumPoints() == 0)
        return;

    const RoadState before = CopyState(m_road);
    m_road->deletePoint(m_road->getNumPoints() - 1);
    AlignPoints(m_road, m_road->getNumPoints() - 1);
    this->Commit(m_road, before);
}
