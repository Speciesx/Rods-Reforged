/*
    This source file is part of Rigs of Rods
    Copyright 2005-2012 Pierre-Michel Ricordel
    Copyright 2007-2012 Thomas Fischer
    Copyright 2013-2022 Petr Ohlidal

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

#include "ProceduralManager.h"

#include "Application.h"
#include "ProceduralRoad.h"

#include <algorithm>
#include <cmath>

using namespace Ogre;
using namespace RoR;

#pragma region ProceduralObject

ProceduralPointPtr ProceduralObject::getPoint(int pos)
{
    if (pos >= 0 && pos < (int)points.size())
    {
        return points[pos];
    }
    else
    {
        return ProceduralPointPtr();
    }
}

void ProceduralObject::insertPoint(int pos, ProceduralPointPtr p)
{
    if (pos >= 0 && pos < (int)points.size())
    {
        points.insert(points.begin() + pos, p);
    }
}

void ProceduralObject::deletePoint(int pos)
{
    if (pos >= 0 && pos < (int)points.size())
    {
        points.erase(points.begin() + pos);
    }
}

#pragma endregion

#pragma region ProceduralManager

ProceduralManager::ProceduralManager(Ogre::SceneNode* groupingSceneNode)
    : pGroupingSceneNode(groupingSceneNode)
{
}

ProceduralManager::~ProceduralManager()
{
    this->removeAllObjects();
}

ProceduralObjectPtr ProceduralManager::getObject(int pos)
{
    if (pos >= 0 && pos < (int)pObjects.size())
    {
        return pObjects[pos];
    }
    else
    {
        return ProceduralObjectPtr();
    }
}

void ProceduralManager::removeAllObjects()
{
    for (ProceduralObjectPtr obj : pObjects)
    {
        this->deleteObjectMesh(obj);
    }
    pObjects.clear(); // delete (unreference) all objects.
}

void ProceduralManager::deleteObjectMesh(ProceduralObjectPtr po)
{
    if (po->road)
    {
        // loaded already, delete (unreference) old object
        po->road = ProceduralRoadPtr();
    }
}

void ProceduralManager::removeObject(ProceduralObjectPtr po)
{
    for (size_t i = 0; i < pObjects.size(); i++)
    {
        if (pObjects[i] == po)
        {
            pObjects.erase(pObjects.begin() + i);
        }
    }
}

/// If two things need parts of the same distance: each gets half of it, and what the other one doesn't need
static float ShareDistance(float wanted, float wanted_by_other, float distance)
{
    return std::max(0.f, std::min(wanted, std::max(distance * 0.5f, distance - wanted_by_other)));
}

static Vector2 GetPlanPosition(ProceduralObjectPtr const& po, int point)
{
    return Vector2(po->points[point]->position.x, po->points[point]->position.z);
}

/// The first and last point of a ring are the same corner
static bool IsRing(ProceduralObjectPtr const& po)
{
    const size_t count = po->points.size();
    return count > 3 && po->points[0]->position.positionEquals(po->points[count - 1]->position, 0.01f);
}

/// Directions of the pieces, horizontally
static std::vector<Vector2> ComputeDirections(ProceduralObjectPtr const& po)
{
    std::vector<Vector2> directions;
    for (int i = 0; i + 1 < po->getNumPoints(); i++)
    {
        Vector2 direction = GetPlanPosition(po, i + 1) - GetPlanPosition(po, i);
        if (direction.normalise() < 0.01f)
        {
            direction = directions.empty() ? Vector2::UNIT_X : directions.back();
        }
        directions.push_back(direction);
    }
    return directions;
}

std::vector<ProceduralCorner> ProceduralManager::ComputeCorners(ProceduralObjectPtr po)
{
    static const float MIN_TURN = 0.005f; // Straight on
    static const float MAX_TURN = 3.1f;   // Back again

    const int count = po->getNumPoints();
    const bool is_ring = IsRing(po);
    const std::vector<Vector2> directions = ComputeDirections(po);
    std::vector<ProceduralCorner> corners(count);
    for (int i = 0; i < count; i++)
    {
        const float radius = po->points[i]->curve_radius;
        if (radius <= 0.f || (!is_ring && (i == 0 || i == count - 1)))
            continue;

        const Vector2 from = directions[(i == 0) ? count - 2 : i - 1];
        const Vector2 to = directions[(i == count - 1) ? 0 : i];
        corners[i].turn = std::atan2(from.crossProduct(to), from.dotProduct(to));
        if (std::abs(corners[i].turn) < MIN_TURN) { corners[i].turn = 0.f; }
        corners[i].turn = Math::Clamp(corners[i].turn, -MAX_TURN, MAX_TURN);
        corners[i].tangent = radius * std::tan(std::abs(corners[i].turn) * 0.5f);
    }

    const std::vector<ProceduralCorner> wanted = corners;
    for (int i = 0; i + 1 < count; i++)
    {
        const float distance = GetPlanPosition(po, i).distance(GetPlanPosition(po, i + 1));
        corners[i].tangent = std::min(corners[i].tangent, ShareDistance(wanted[i].tangent, wanted[i + 1].tangent, distance));
        corners[i + 1].tangent = std::min(corners[i + 1].tangent, ShareDistance(wanted[i + 1].tangent, wanted[i].tangent, distance));
    }
    if (is_ring)
    {
        corners[0].tangent = corners[count - 1].tangent = std::min(corners[0].tangent, corners[count - 1].tangent);
    }
    for (int i = 0; i < count; i++)
    {
        if (corners[i].turn != 0.f)
        {
            corners[i].radius = corners[i].tangent / std::tan(std::abs(corners[i].turn) * 0.5f);
        }
    }
    return corners;
}

/// Corners become arcs, changes of the slope vertical curves. Between those the road is straight and needs no blocks.
static std::vector<ProceduralBlock> ComputeCurvedBlocks(ProceduralObjectPtr po)
{
    static const float ARC_STEP = Degree(6.f).valueRadians();
    static const float SLOPE_STEP = 0.03f;       // Change of the slope from block to block
    static const float VERTICAL_RADIUS = 150.f;  // Neither a jump nor a bump at usual speeds
    static const float MIN_BLOCK_LENGTH = 0.3f;
    static const float PILLAR_DISTANCE = 10.f;

    const int count = po->getNumPoints();
    const int num_pieces = count - 1;
    const bool is_ring = IsRing(po);
    const std::vector<Vector2> directions = ComputeDirections(po);
    const std::vector<ProceduralCorner> corners = ProceduralManager::ComputeCorners(po);

    // Length of each piece from the middle of one arc to the middle of the next
    std::vector<float> lengths(num_pieces), slopes(num_pieces);
    auto get_half_arc = [&corners](int i) { return corners[i].radius * std::abs(corners[i].turn) * 0.5f; };
    for (int i = 0; i < num_pieces; i++)
    {
        const float straight = GetPlanPosition(po, i).distance(GetPlanPosition(po, i + 1)) - corners[i].tangent - corners[i + 1].tangent;
        lengths[i] = std::max(0.01f, get_half_arc(i) + std::max(0.f, straight) + get_half_arc(i + 1));
        slopes[i] = (po->points[i + 1]->position.y - po->points[i]->position.y) / lengths[i];
    }

    // The vertical curves: parabolas which reach equally far to both sides of the point
    std::vector<float> slope_changes(count, 0.f), wanted_reaches(count, 0.f);
    for (int i = 0; i < count; i++)
    {
        if (po->points[i]->curve_radius > 0.f && (is_ring || (i > 0 && i < count - 1)))
        {
            slope_changes[i] = slopes[(i == count - 1) ? 0 : i] - slopes[(i == 0) ? num_pieces - 1 : i - 1];
            wanted_reaches[i] = VERTICAL_RADIUS * std::abs(slope_changes[i]) * 0.5f;
        }
    }
    std::vector<float> reaches = wanted_reaches;
    for (int i = 0; i < num_pieces; i++)
    {
        reaches[i] = std::min(reaches[i], ShareDistance(wanted_reaches[i], wanted_reaches[i + 1], lengths[i]));
        reaches[i + 1] = std::min(reaches[i + 1], ShareDistance(wanted_reaches[i + 1], wanted_reaches[i], lengths[i]));
    }
    if (is_ring)
    {
        reaches[0] = reaches[count - 1] = std::min(reaches[0], reaches[count - 1]);
    }
    auto get_rounding = [&](int i, float distance) // How far the road is above or below the sharp bend
    {
        const float rest = reaches[i] - distance;
        return (reaches[i] > 0.01f && rest > 0.f) ? slope_changes[i] * rest * rest / (4.f * reaches[i]) : 0.f;
    };

    // `distance` from the middle of the arc, forwards or backwards
    auto place_block = [&](ProceduralBlock& block, int corner, float distance, bool is_forward)
    {
        ProceduralCorner const& c = corners[corner];
        const float half_arc = get_half_arc(corner);
        const Vector2 straight = directions[is_forward ? corner : corner - 1] * (is_forward ? 1.f : -1.f); // Away from the point
        const float turn = (is_forward ? -c.turn : c.turn); // Seen from the straight end towards the point
        Vector2 position = GetPlanPosition(po, corner) + straight * (c.tangent + std::max(0.f, distance - half_arc));
        Vector2 heading = -straight;
        if (distance < half_arc && c.radius > 0.f)
        {
            const float angle = (half_arc - distance) / c.radius;
            const Vector2 side = Vector2(-heading.y, heading.x) * (turn > 0.f ? 1.f : -1.f);
            position += (heading * std::sin(angle) + side * (1.f - std::cos(angle))) * c.radius;
            heading = heading * std::cos(angle) + side * std::sin(angle);
        }
        if (is_forward) { heading = -heading; }
        block.position.x = position.x;
        block.position.z = position.y;
        block.rotation = Quaternion(Radian(std::atan2(-heading.y, heading.x)), Vector3::UNIT_Y);
    };

    // The texture repeats every 10 m, in a ring it must fit
    float total_length = 0.f;
    for (float length : lengths) { total_length += length; }
    const float texture_scale = is_ring ? std::max(1.f, std::round(total_length / 10.f)) * 10.f / total_length : 1.f;
    float piece_start = 0.f;

    std::vector<ProceduralBlock> blocks;
    float since_pillar = 0.f;
    auto add_point = [&](int i)
    {
        ProceduralPointPtr pp = po->points[i];
        ProceduralBlock block = { pp->position, pp->rotation, pp->type, pp->width, pp->bwidth, pp->bheight, pp->pillartype, i };
        if (pp->curve_radius > 0.f)
        {
            place_block(block, i, 0.f, /*is_forward:*/i == 0);
            block.position.y = pp->position.y + get_rounding(i, 0.f);
        }
        block.distance = piece_start * texture_scale;
        blocks.push_back(block);
        since_pillar = 0.f;
    };

    add_point(0);
    for (int i = 0; i < num_pieces; i++)
    {
        const float length = lengths[i];
        std::vector<float> stations;
        auto add_stations = [&stations, length](float reach, int steps, bool from_start)
        {
            for (int step = 1; step <= steps; step++)
            {
                const float distance = reach * step / steps;
                stations.push_back(from_start ? distance : length - distance);
            }
        };
        for (int end : {i, i + 1})
        {
            const float half_arc = get_half_arc(end);
            if (half_arc > 0.f)
            {
                add_stations(half_arc, static_cast<int>(std::ceil(std::abs(corners[end].turn) * 0.5f / ARC_STEP)), end == i);
            }
            if (reaches[end] > 0.01f)
            {
                add_stations(reaches[end], static_cast<int>(std::ceil(std::abs(slope_changes[end]) * 0.5f / SLOPE_STEP)), end == i);
            }
        }
        std::sort(stations.begin(), stations.end());

        ProceduralPointPtr a = po->points[i];
        ProceduralPointPtr b = po->points[i + 1];
        float previous = 0.f;
        for (float station : stations)
        {
            if (station - previous < MIN_BLOCK_LENGTH || length - station < MIN_BLOCK_LENGTH)
                continue;

            const float progress = station / length;
            ProceduralBlock block;
            const bool is_near_start = station < get_half_arc(i);
            place_block(block, is_near_start ? i : i + 1, is_near_start ? station : length - station, is_near_start);
            block.position.y = a->position.y + slopes[i] * station + get_rounding(i, station) + get_rounding(i + 1, length - station);
            block.type = b->type;
            block.width = Math::lerp(a->width, b->width, progress);
            block.bwidth = Math::lerp(a->bwidth, b->bwidth, progress);
            block.bheight = Math::lerp(a->bheight, b->bheight, progress);
            block.point_index = i + 1;
            block.distance = (piece_start + station) * texture_scale;
            since_pillar += station - previous;
            if (b->type == RoadType::ROAD_MONORAIL || since_pillar >= PILLAR_DISTANCE)
            {
                block.pillartype = b->pillartype;
                since_pillar = 0.f;
            }
            blocks.push_back(block);
            previous = station;
        }
        piece_start += length;
        add_point(i + 1);
    }
    return blocks;
}

std::vector<ProceduralBlock> ProceduralManager::ComputeBlocks(ProceduralObjectPtr po)
{
    if (po->smoothing_num_splits == 0 && po->getNumPoints() > 1
        && std::any_of(po->points.begin(), po->points.end(), [](ProceduralPointPtr& pp) { return pp->curve_radius > 0.f; }))
    {
        return ComputeCurvedBlocks(po);
    }

    std::vector<ProceduralBlock> blocks;
    Ogre::SimpleSpline spline;
    if (po->smoothing_num_splits > 0)
    {
        // Init smoothing
        spline.setAutoCalculate(false);
        for (ProceduralPointPtr& pp : po->points)
        {
            spline.addPoint(pp->position);
        }
        spline.recalcTangents();
    }

    for (int i_point = 0; i_point < po->getNumPoints(); i_point++)
    {
        ProceduralPointPtr pp = po->getPoint(i_point);
        const ProceduralBlock point_block = { pp->position, pp->rotation, pp->type, pp->width, pp->bwidth, pp->bheight, pp->pillartype, i_point };
        if (po->smoothing_num_splits > 0)
        {
            const int num_segments = po->smoothing_num_splits + 1;

            // smoothing on
            for (int i_seg = 1; i_seg <= num_segments; i_seg++)
            {
                ProceduralBlock block = point_block;
                if (i_point != 0)
                {
                    const float progress = static_cast<float>(i_seg) / static_cast<float>(num_segments);
                    ProceduralPointPtr prev_pp = po->getPoint(i_point - 1);

                    block.position = spline.interpolate(i_point - 1, progress);
                    block.rotation = Quaternion::nlerp(progress, prev_pp->rotation, pp->rotation);
                    block.width = Math::lerp(prev_pp->width, pp->width, progress);
                    block.bwidth = Math::lerp(prev_pp->bwidth, pp->bwidth, progress);
                    block.bheight = Math::lerp(prev_pp->bheight, pp->bheight, progress);
                }
                blocks.push_back(block);
            }
        }
        else
        {
            // smoothing off
            blocks.push_back(point_block);
        }
    }
    return blocks;
}

void ProceduralManager::rebuildObjectMesh(ProceduralObjectPtr po)
{
    if (po->road)
        this->deleteObjectMesh(po);

    po->road = new ProceduralRoad(po->custom_groundmodel);
    po->road->setCollisionEnabled(po->collision_enabled);

    for (ProceduralBlock const& block : ComputeBlocks(po))
    {
        po->road->setDistance(block.distance);
        po->road->addBlock(block.position, block.rotation, block.type, block.width, block.bwidth, block.bheight, block.pillartype);
    }
    po->road->finish(pGroupingSceneNode, po->custom_material);
}

void ProceduralManager::addObject(ProceduralObjectPtr po)
{
    rebuildObjectMesh(po);
    pObjects.push_back(po);
}

void ProceduralManager::logDiagnostics()
{
    Log("[RoR] Procedural road diagnostic.\n"
        "    types: 0=ROAD_AUTOMATIC, 1=ROAD_FLAT, 2=ROAD_LEFT, 3=ROAD_RIGHT, 4=ROAD_BOTH, 5=ROAD_BRIDGE, 6=ROAD_MONORAIL\n"
        "    pillartypes: 0=none, 1=road bridge, 2=monorail");
    for (int i=0; i< (int) pObjects.size(); ++i)
    {
        LogFormat("~~~~~~ ProceduralObject %d ~~~~~~", i);
        ProceduralObjectPtr& po=pObjects[i];
        for (int j = 0; j<(int)po->points.size(); ++j)
        {
            ProceduralPointPtr& pp = po->points[j];
            LogFormat("\t Point [%d] posXYZ %f %f %f, type %d, width %f, bwidth %f, bheight %f, pillartype %i",
                                j,   pp->position.x, pp->position.y, pp->position.z,
                                                   pp->type, pp->width, pp->bwidth, pp->bheight, pp->pillartype);
        }
    }
}

#pragma endregion
