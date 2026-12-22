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

#include <algorithm>
#include <cmath>

using namespace RoR;
using Ogre::Vector3;

static const float PICK_DISTANCE = 3.f;
static const float ROAD_HEIGHT = 0.2f;  //!< Surface above the ground
static const float DRAG_STEP = 0.5f;    //!< Rebuilding the mesh and its collision isn't free

struct TerrainRoadBuilder::RoadCommand: public TerrainEditCommand
{
    RoadCommand(ProceduralObjectPtr target, RoadState old_state, RoadState new_state):
        road(target), before(std::move(old_state)), after(std::move(new_state)) {}

    void Undo() override { TerrainRoadBuilder::SetState(road, before); }
    void Redo() override { TerrainRoadBuilder::SetState(road, after); }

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
                Refresh(m_road);
                this->Commit(before);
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
    Refresh(m_road);
    this->Commit(before);
}

void TerrainRoadBuilder::EndStroke()
{
    if (m_drag_point < 0)
        return;
    const bool moved = m_road->points[m_drag_point]->position != m_drag_before.points[m_drag_point].position;
    m_drag_point = -1;

    if (moved) // A mere click on a point is no change
    {
        this->Commit(m_drag_before);
    }
}

void TerrainRoadBuilder::Commit(RoadState const& before)
{
    if (std::find(m_edited_roads.begin(), m_edited_roads.end(), m_road) == m_edited_roads.end())
    {
        m_edited_roads.push_back(m_road);
    }
    m_history.Push(std::make_unique<RoadCommand>(m_road, before, CopyState(m_road)));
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
    this->Commit(before);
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
    Refresh(m_road);
    this->Commit(before);
}

void TerrainRoadBuilder::DeleteLastPoint()
{
    this->EndStroke();
    if (!m_road || m_road->getNumPoints() == 0)
        return;

    const RoadState before = CopyState(m_road);
    m_road->deletePoint(m_road->getNumPoints() - 1);
    AlignPoints(m_road, m_road->getNumPoints() - 1);
    Refresh(m_road);
    this->Commit(before);
}
