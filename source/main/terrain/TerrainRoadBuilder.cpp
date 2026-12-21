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

using namespace RoR;
using Ogre::Vector3;

static const float PICK_DISTANCE = 3.f;
static const float ROAD_HEIGHT = 0.2f;  //!< Surface above the ground
static const float DRAG_STEP = 0.5f;    //!< Rebuilding the mesh and its collision isn't free

struct TerrainRoadBuilder::RoadCommand: public TerrainEditCommand
{
    RoadCommand(ProceduralObjectPtr target, PointList old_points, PointList new_points):
        road(target), before(std::move(old_points)), after(std::move(new_points)) {}

    void Undo() override { TerrainRoadBuilder::SetPoints(road, before); }
    void Redo() override { TerrainRoadBuilder::SetPoints(road, after); }

    ProceduralObjectPtr road;
    PointList           before;
    PointList           after;
};

TerrainRoadBuilder::PointList TerrainRoadBuilder::CopyPoints(ProceduralObjectPtr const& road)
{
    PointList points;
    for (ProceduralPointPtr const& point : road->points)
    {
        points.emplace_back(*point.GetRef());
    }
    return points;
}

void TerrainRoadBuilder::SetPoints(ProceduralObjectPtr road, PointList const& points)
{
    road->points.clear();
    for (ProceduralPoint const& point : points)
    {
        road->points.push_back(ProceduralPointPtr(new ProceduralPoint(point)));
    }
    Refresh(road);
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

/// Turns each point towards its neighbours; the road runs along local +X
void TerrainRoadBuilder::AlignPoints(ProceduralObjectPtr road)
{
    const int count = road->getNumPoints();
    for (int i = 0; i < count && count > 1; i++)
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
                AlignPoints(m_road);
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
                const PointList before = CopyPoints(m_road);
                m_road->deletePoint(i);
                AlignPoints(m_road);
                Refresh(m_road);
                this->Commit(before);
            }
            else
            {
                m_drag_point = i;
                m_drag_before = CopyPoints(m_road);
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
        m_new_roads.push_back(m_road);
    }
    const PointList before = CopyPoints(m_road);
    ProceduralPointPtr point(new ProceduralPoint());
    point->position = input.cursor + Vector3(0.f, ROAD_HEIGHT, 0.f);
    point->type = type;
    point->width = width;
    point->bwidth = border_width;
    point->bheight = border_height;
    point->pillartype = !pillars ? 0 : (type == RoadType::ROAD_MONORAIL ? 2 : 1);
    m_road->points.push_back(point);
    AlignPoints(m_road);
    Refresh(m_road);
    this->Commit(before);
}

void TerrainRoadBuilder::EndStroke()
{
    if (m_drag_point < 0)
        return;
    const bool moved = m_road->points[m_drag_point]->position != m_drag_before[m_drag_point].position;
    m_drag_point = -1;

    if (moved) // A mere click on a point is no change
    {
        this->Commit(m_drag_before);
    }
}

void TerrainRoadBuilder::Commit(PointList const& before)
{
    m_history.Push(std::make_unique<RoadCommand>(m_road, before, CopyPoints(m_road)));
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

    const PointList before = CopyPoints(m_road);
    SetPoints(m_road, PointList());
    this->Commit(before);
    m_road = ProceduralObjectPtr();
}

void TerrainRoadBuilder::ApplySettings()
{
    this->EndStroke();
    if (!m_road)
        return;

    const PointList before = CopyPoints(m_road);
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
    Refresh(m_road);
    this->Commit(before);
}

void TerrainRoadBuilder::DeleteLastPoint()
{
    this->EndStroke();
    if (!m_road || m_road->getNumPoints() == 0)
        return;

    const PointList before = CopyPoints(m_road);
    m_road->deletePoint(m_road->getNumPoints() - 1);
    AlignPoints(m_road);
    Refresh(m_road);
    this->Commit(before);
}
