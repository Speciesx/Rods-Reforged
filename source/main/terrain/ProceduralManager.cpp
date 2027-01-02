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
#include "GameContext.h"
#include "GfxScene.h"
#include "LevelCrossing.h"
#include "ProceduralJunction.h"
#include "ProceduralRoad.h"
#include "RoadLanes.h"
#include "RTSSManager.h"
#include "Terrain.h"
#include "TerrainObjectManager.h"
#include "WetSurface.h"

#include <algorithm>
#include <cmath>
#include <set>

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
    for (auto const& entry : m_road_materials)
    {
        MaterialManager::getSingleton().remove(entry.second);
    }
}

MaterialPtr ProceduralManager::getRoadMaterial(MaterialPtr const& original, bool is_marking)
{
    MaterialPtr& material = m_road_materials[original->getGroup() + "/" + original->getName() + (is_marking ? "/marking" : "")];
    if (!material)
    {
        // Not shared between terrains, the shaders depend on their settings
        static int counter = 0;
        material = RTSSManager::CloneMaterial(*original, fmt::format("RoadSystem-Material-{}", counter++));
        // Markings are 1 cm above the tarmac. Only without reversed Z, the depth buffer can't tell them apart from an airplane.
        // No other depth bias: it would hide what lies on the road, like zebra crossings. Also see `KeepGroundBehindObjects()`
        if (is_marking && !Root::getSingleton().getRenderSystem()->isReverseDepthBufferEnabled())
        {
            for (Technique* technique : material->getTechniques())
            {
                for (Pass* pass : technique->getPasses())
                {
                    pass->setDepthBias(pass->getDepthBiasConstant() + 2.f, pass->getDepthBiasSlopeScale() + 2.f);
                }
            }
        }
        App::GetGameContext()->GetTerrain()->getRTSSManager()->EnableRTSS(material);
        WetSurface::Enable(material);
    }
    return material;
}

void ProceduralManager::buildFarRoads()
{
    if (!App::gfx_static_objects->getBool() || m_far_revision == m_revision)
        return;
    m_far_revision = m_revision;

    std::set<ProceduralRoad*> known_roads;
    for (auto const& entry : m_far_blocks)
    {
        for (ProceduralRoadPtr const& road : entry.second.roads) { known_roads.insert(road.GetRef()); }
    }

    std::map<FarBlockKey, std::vector<ProceduralRoadPtr>> new_roads;
    for (ProceduralObjectPtr const& object : pObjects)
    {
        if (!object->road || object->road->getEntity() == nullptr || known_roads.count(object->road.GetRef()) > 0)
            continue;

        const AxisAlignedBox& bounds = object->road->getMesh()->getBounds();
        const float BLOCK_SIZE = TerrainObjectManager::STATIC_BLOCK_SIZE;
        if (!bounds.isFinite() || std::max(bounds.getSize().x, bounds.getSize().z) > BLOCK_SIZE)
            continue; // The block would almost never be far away

        const Vector3 centre = bounds.getCenter();
        new_roads[FarBlockKey(Math::IFloor(centre.x / BLOCK_SIZE), Math::IFloor(centre.z / BLOCK_SIZE))].push_back(object->road);
    }

    for (auto& entry : new_roads)
    {
        std::vector<ProceduralRoadPtr>& roads = entry.second;
        auto found = m_far_blocks.find(entry.first);
        if (found != m_far_blocks.end())
        {
            clearFarBlock(found->second);
            roads.insert(roads.end(), found->second.roads.begin(), found->second.roads.end());
            m_far_blocks.erase(found);
        }
        if (roads.size() < 2)
            continue; // Nothing to put together

        FarBlock block;
        block.roads = roads;
        for (ProceduralRoadPtr const& road : roads) { block.bounds.merge(road->getMesh()->getBounds()); }
        const std::string name = fmt::format("FarRoads/{}/{}/{}", static_cast<void*>(this), entry.first.first, entry.first.second);
        block.geometry = TerrainObjectManager::CreateFarGeometry(name, block.bounds, /*cast_shadows:*/true, [&roads](StaticGeometry* geometry)
            {
                for (ProceduralRoadPtr const& road : roads) { geometry->addEntity(road->getEntity(), Vector3::ZERO); }
            });
        if (block.geometry != nullptr)
        {
            m_far_blocks[entry.first] = block;
        }
    }
    LOG(fmt::format("[RoR|ProceduralManager] {} roads, far ones are drawn in {} blocks", pObjects.size(), m_far_blocks.size()));
}

void ProceduralManager::updateFarRoads(Vector3 const& camera_position)
{
    for (auto& entry : m_far_blocks)
    {
        FarBlock& block = entry.second;
        const bool is_far = TerrainObjectManager::IsBlockFar(block.bounds, camera_position, block.is_far);
        if (is_far != block.is_far)
        {
            block.is_far = is_far;
            TerrainObjectManager::SetInScene(block.geometry, is_far);
            for (ProceduralRoadPtr const& road : block.roads) { road->setInScene(!is_far); }
        }
    }
}

void ProceduralManager::clearFarBlock(FarBlock& block)
{
    for (ProceduralRoadPtr const& road : block.roads) { road->setInScene(true); }
    App::GetGfxScene()->GetSceneManager()->destroyStaticGeometry(block.geometry);
    block.geometry = nullptr;
}

void ProceduralManager::clearFarRoads()
{
    for (auto& entry : m_far_blocks) { clearFarBlock(entry.second); }
    m_far_blocks.clear();
    m_far_revision = -1;
}

void ProceduralManager::removeFromFarBlock(ProceduralRoadPtr const& road)
{
    for (auto it = m_far_blocks.begin(); it != m_far_blocks.end(); ++it)
    {
        std::vector<ProceduralRoadPtr> const& roads = it->second.roads;
        if (std::find(roads.begin(), roads.end(), road) != roads.end())
        {
            clearFarBlock(it->second);
            m_far_blocks.erase(it);
            return;
        }
    }
}

void ProceduralManager::queueFarRoads(Camera* camera, RenderQueue* queue)
{
    VisibleObjectsBoundsInfo bounds;
    for (auto const& entry : m_far_blocks)
    {
        if (!entry.second.is_far)
            continue; // The roads are in the scene

        for (auto const& region : entry.second.geometry->getRegions())
        {
            if (camera->isVisible(region.second->getWorldBoundingBox(true)))
            {
                queue->processVisibleObject(region.second, camera, false, &bounds);
            }
        }
    }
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
    m_revision++;
}

void ProceduralManager::deleteObjectMesh(ProceduralObjectPtr po)
{
    if (po->road)
    {
        // loaded already, delete (unreference) old object
        this->removeFromFarBlock(po->road);
        po->road = ProceduralRoadPtr();
    }
}

void ProceduralManager::removeObject(ProceduralObjectPtr po)
{
    for (size_t i = 0; i < pObjects.size(); i++)
    {
        if (pObjects[i] == po)
        {
            if (po->road)
            {
                this->removeFromFarBlock(po->road);
            }
            pObjects.erase(pObjects.begin() + i);
            m_revision++;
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

Vector2 ProceduralCorner::GetPlace(float distance, float& angle) const
{
    auto get_spiral_place = [this](float s) // Its curvature grows evenly
    {
        const float a = s * s / (2.f * radius * transition); // Series of the Fresnel integrals
        return Vector2(s * (1.f - a * a / 10.f + a * a * a * a / 216.f), s * a * (1.f / 3.f - a * a / 42.f + a * a * a * a / 1320.f));
    };
    if (distance < transition)
    {
        angle = distance * distance / (2.f * radius * transition);
        return get_spiral_place(distance);
    }
    const float spiral_angle = transition / (2.f * radius);
    angle = spiral_angle + (distance - transition) / radius;
    const Vector2 start = (transition > 0.f) ? get_spiral_place(transition) : Vector2::ZERO;
    return start + Vector2(std::sin(angle) - std::sin(spiral_angle), std::cos(spiral_angle) - std::cos(angle)) * radius;
}

ProceduralCorner ProceduralCorner::Make(float turn, float radius, bool has_transitions)
{
    ProceduralCorner corner;
    corner.turn = turn;
    corner.radius = radius;
    if (turn == 0.f || radius <= 0.f)
        return corner;

    if (!has_transitions)
    {
        corner.tangent = radius * std::tan(std::abs(turn) * 0.5f);
        return corner;
    }
    corner.transition = std::min(Math::Clamp(radius * 0.15f, 20.f, 100.f), radius * std::abs(turn));
    float angle;
    const Vector2 middle = corner.GetPlace(corner.GetLength() * 0.5f, angle);
    corner.tangent = middle.x + middle.y * std::tan(std::abs(turn) * 0.5f);
    return corner;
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
        corners[i] = ProceduralCorner::Make(corners[i].turn, radius, po->points[i]->has_transitions);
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
            const float scale = corners[i].tangent / wanted[i].tangent;
            corners[i].radius = wanted[i].radius * scale;
            corners[i].transition = wanted[i].transition * scale;
        }
    }
    return corners;
}

/// Of a road which isn't a bridge itself; meters from its start
struct BridgeSpan
{
    static constexpr float RAMP_LENGTH = 1.f; //!< Where the borders of the road become those of the bridge
    static constexpr float PILLAR_DISTANCE = 10.f;

    float start, end;

    bool Contains(float place) const { return place > start + 0.05f && place < end - 0.05f; }
    std::vector<float> GetPillars() const
    {
        std::vector<float> places;
        const int count = static_cast<int>(std::round((end - start) / PILLAR_DISTANCE));
        for (int i = 1; i < count; i++) { places.push_back(Math::lerp(start, end, static_cast<float>(i) / count)); }
        return places;
    }
    std::vector<float> GetBlocks() const
    {
        std::vector<float> places = this->GetPillars();
        const float ramp = std::min(RAMP_LENGTH, (end - start) / 3.f);
        places.insert(places.end(), { start, start + ramp, end - ramp, end });
        return places;
    }
};

static std::vector<BridgeSpan> FindBridges(ProceduralObjectPtr const& po, std::vector<float> const& lengths, bool is_ring)
{
    static const float TOLERANCE = 0.1f; // Bridges may go on after a point

    std::vector<BridgeSpan> bridges;
    float piece_start = 0.f;
    for (size_t i = 0; i < lengths.size(); i++)
    {
        for (std::pair<float, float> const& part : po->points[i + 1]->bridges)
        {
            const BridgeSpan bridge = { piece_start + part.first * lengths[i], piece_start + part.second * lengths[i] };
            if (!bridges.empty() && bridge.start - bridges.back().end < TOLERANCE)
                bridges.back().end = bridge.end;
            else
                bridges.push_back(bridge);
        }
        piece_start += lengths[i];
    }
    if (is_ring && !bridges.empty() && bridges.front().start < TOLERANCE && bridges.back().end > piece_start - TOLERANCE)
    {
        bridges.front().start -= BridgeSpan::PILLAR_DISTANCE; // It goes on at the other end
        bridges.back().end += BridgeSpan::PILLAR_DISTANCE;
    }
    return bridges;
}

static ProceduralBlock MakePointBlock(ProceduralPointPtr const& pp, int index)
{
    ProceduralBlock block = { pp->position, pp->rotation, pp->type, pp->width, pp->bwidth, pp->bheight, pp->pillartype, index };
    if (pp->lanes == 4 && pp->type != RoadType::ROAD_MONORAIL)
    {
        block.lane_blend = 1.f;
        block.lane_line = RoadLanes::GetLaneLine(pp->width);
    }
    return block;
}

/// Corners become arcs, changes of the slope vertical curves. Between those the road is straight and only needs blocks for pillars.
static std::vector<ProceduralBlock> ComputeCurvedBlocks(ProceduralObjectPtr po)
{
    static const float ARC_STEP = Degree(6.f).valueRadians();
    const bool is_railway = ProceduralManager::IsRailway(po);
    const float SLOPE_STEP = is_railway ? 0.002f : 0.03f; // Change of the slope from block to block
    const float VERTICAL_RADIUS = is_railway ? 2000.f : 150.f; // Neither a jump nor a bump at usual speeds
    static const float RAIL_TOLERANCE = 0.003f;  // From the exact curve
    static const float MIN_BLOCK_LENGTH = 0.3f;
    static const float LANE_STEP = 3.f;          // Where the road gets wider
    static const float PILLAR_DISTANCE = 10.f;
    static const float MONORAIL_STEP = 4.f;      // Only every fifth block has a pillar

    const int count = po->getNumPoints();
    const int num_pieces = count - 1;
    const bool is_ring = IsRing(po);
    const std::vector<Vector2> directions = ComputeDirections(po);
    const std::vector<ProceduralCorner> corners = ProceduralManager::ComputeCorners(po);

    // Length of each piece from the middle of one arc to the middle of the next
    std::vector<float> lengths(num_pieces), slopes(num_pieces);
    auto get_half_arc = [&corners](int i) { return corners[i].GetLength() * 0.5f; };
    for (int i = 0; i < num_pieces; i++)
    {
        const float straight = GetPlanPosition(po, i).distance(GetPlanPosition(po, i + 1)) - corners[i].tangent - corners[i + 1].tangent;
        lengths[i] = std::max(0.01f, get_half_arc(i) + std::max(0.f, straight) + get_half_arc(i + 1));
    }

    // At a junction the road gets level, and stays so on the last meters: that's where the cross-section of the main road is
    struct LevelEnd { float length = 0.f, reach = 0.f; };
    LevelEnd level_start, level_end;
    if (!is_ring)
    {
        const bool joins_at_start = po->points[0]->joined_half_width > 0.f;
        const bool joins_at_end = po->points[count - 1]->joined_half_width > 0.f;
        auto level = [&](LevelEnd& end, int point, int piece, int num_ends)
        {
            const float joined = std::min(po->points[point]->joined_half_width, lengths[piece] * 0.4f);
            const float rest = lengths[piece] - joined * num_ends;
            const float slope = std::abs(po->points[piece + 1]->position.y - po->points[piece]->position.y) / rest;
            end.reach = std::min(VERTICAL_RADIUS * slope * 0.6f, rest * 0.3f / num_ends);
            end.length = joined + end.reach;
        };
        const int num_ends = (num_pieces == 1 && joins_at_start && joins_at_end) ? 2 : 1;
        if (joins_at_start) { level(level_start, 0, 0, num_ends); }
        if (joins_at_end) { level(level_end, count - 1, num_pieces - 1, num_ends); }
    }
    auto get_level_start = [&](int piece) { return (piece == 0) ? level_start : LevelEnd(); };
    auto get_level_end = [&](int piece) { return (piece == num_pieces - 1) ? level_end : LevelEnd(); };
    for (int i = 0; i < num_pieces; i++)
    {
        slopes[i] = (po->points[i + 1]->position.y - po->points[i]->position.y)
            / (lengths[i] - get_level_start(i).length - get_level_end(i).length);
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
        const LevelEnd start = get_level_start(i), end = get_level_end(i);
        const float length = lengths[i] - start.length - start.reach - end.length - end.reach;
        reaches[i] = std::min(reaches[i], ShareDistance(wanted_reaches[i], wanted_reaches[i + 1], length));
        reaches[i + 1] = std::min(reaches[i + 1], ShareDistance(wanted_reaches[i + 1], wanted_reaches[i], length));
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

    auto get_height = [&](int piece, float station)
    {
        const LevelEnd start = get_level_start(piece), end = get_level_end(piece);
        const float slope = slopes[piece];
        float height = po->points[piece]->position.y
            + slope * Math::Clamp(station - start.length, 0.f, lengths[piece] - start.length - end.length)
            + get_rounding(piece, station) + get_rounding(piece + 1, lengths[piece] - station);
        const float start_rest = start.reach - std::abs(station - start.length);
        const float end_rest = end.reach - std::abs(lengths[piece] - station - end.length);
        if (start.reach > 0.01f && start_rest > 0.f) { height += slope * start_rest * start_rest / (4.f * start.reach); }
        if (end.reach > 0.01f && end_rest > 0.f) { height -= slope * end_rest * end_rest / (4.f * end.reach); }
        return height;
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
            float angle;
            const Vector2 place = c.GetPlace(half_arc - distance, angle);
            const Vector2 side = Vector2(-heading.y, heading.x) * (turn > 0.f ? 1.f : -1.f);
            position += heading * place.x + side * place.y;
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

    const std::vector<BridgeSpan> bridges = FindBridges(po, lengths, is_ring);
    std::vector<ProceduralBlock> blocks;
    std::vector<float> places; // Of the blocks, meters from the start
    auto add_block = [&](ProceduralBlock const& block, float place)
    {
        blocks.push_back(block);
        places.push_back(place);
        const bool is_on_bridge = std::any_of(bridges.begin(), bridges.end(), [place](BridgeSpan const& b) { return b.Contains(place); });
        if (is_on_bridge && IsOnGround(block.type))
        {
            blocks.back().type = is_railway ? RoadType::ROAD_RAIL_BRIDGE : RoadType::ROAD_BRIDGE;
            blocks.back().pillartype = 0; // See below
        }
    };
    float since_pillar = 0.f;
    auto add_point = [&](int i)
    {
        ProceduralPointPtr pp = po->points[i];
        ProceduralBlock block = MakePointBlock(pp, i);
        if (pp->curve_radius > 0.f)
        {
            place_block(block, i, 0.f, /*is_forward:*/i == 0);
            block.position.y = pp->position.y + get_rounding(i, 0.f);
        }
        block.distance = piece_start * texture_scale;
        add_block(block, piece_start);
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
                const float step = is_railway ? std::sqrt(8.f * RAIL_TOLERANCE * corners[end].radius) : ARC_STEP * corners[end].radius;
                add_stations(half_arc, static_cast<int>(std::ceil(half_arc / step - 0.001f)), end == i);
            }
            if (reaches[end] > 0.01f)
            {
                add_stations(reaches[end], static_cast<int>(std::ceil(std::abs(slope_changes[end]) * 0.5f / SLOPE_STEP)), end == i);
            }
        }
        for (bool is_start : {true, false})
        {
            const LevelEnd level = is_start ? get_level_start(i) : get_level_end(i);
            if (level.reach > 0.01f)
            {
                const int steps = static_cast<int>(std::ceil(std::abs(slopes[i]) / SLOPE_STEP));
                for (int step = 0; step <= steps; step++)
                {
                    const float distance = level.length - level.reach + 2.f * level.reach * step / steps;
                    stations.push_back(is_start ? distance : length - distance);
                }
            }
        }
        ProceduralPointPtr a = po->points[i];
        ProceduralPointPtr b = po->points[i + 1];
        float pillar_distance = PILLAR_DISTANCE;
        if (b->pillartype > 0 && (b->type == RoadType::ROAD_BRIDGE || b->type == RoadType::ROAD_MONORAIL))
        {
            const int steps = std::max(1, static_cast<int>(std::round(length / (b->type == RoadType::ROAD_BRIDGE ? PILLAR_DISTANCE : MONORAIL_STEP))));
            pillar_distance = length / steps - MIN_BLOCK_LENGTH;
            for (int step = 1; step < steps; step++) { stations.push_back(length * step / steps); }
        }
        const bool has_lane_change = a->lanes != b->lanes;
        const bool gets_wider = b->lanes == 4;
        const float lane_transition = std::min(std::max(po->lane_transition, 1.f), length);
        if (has_lane_change)
        {
            const int steps = Math::Clamp(static_cast<int>(std::ceil(lane_transition / LANE_STEP)), 6, 30);
            add_stations(lane_transition, steps, /*from_start:*/gets_wider);
        }
        for (BridgeSpan const& bridge : bridges)
        {
            for (float place : bridge.GetBlocks())
            {
                if (place > piece_start && place < piece_start + length) { stations.push_back(place - piece_start); }
            }
        }
        std::sort(stations.begin(), stations.end());

        float previous = 0.f;
        for (float station : stations)
        {
            if (station - previous < MIN_BLOCK_LENGTH || length - station < MIN_BLOCK_LENGTH)
                continue;

            const float progress = station / length;
            ProceduralBlock block;
            const bool is_near_start = station < get_half_arc(i);
            place_block(block, is_near_start ? i : i + 1, is_near_start ? station : length - station, is_near_start);
            block.position.y = get_height(i, station);
            block.type = b->type;
            block.width = Math::lerp(a->width, b->width, progress);
            block.bwidth = Math::lerp(a->bwidth, b->bwidth, progress);
            block.bheight = Math::lerp(a->bheight, b->bheight, progress);
            if (has_lane_change)
            {
                RoadLanes::SetLanes(block, *(gets_wider ? a : b).GetRef(), *(gets_wider ? b : a).GetRef(), (gets_wider ? station : length - station) / lane_transition);
            }
            else if (b->lanes == 4 && b->type != RoadType::ROAD_MONORAIL)
            {
                block.lane_blend = 1.f;
                block.lane_line = RoadLanes::GetLaneLine(block.width);
            }
            block.point_index = i + 1;
            block.distance = (piece_start + station) * texture_scale;
            since_pillar += station - previous;
            if (b->type == RoadType::ROAD_MONORAIL || since_pillar >= pillar_distance)
            {
                block.pillartype = b->pillartype;
                since_pillar = 0.f;
            }
            add_block(block, piece_start + station);
            previous = station;
        }
        piece_start += length;
        add_point(i + 1);
    }

    // A pillar stands at the block before
    for (BridgeSpan const& bridge : bridges)
    {
        for (float place : bridge.GetPillars())
        {
            const size_t next = std::upper_bound(places.begin(), places.end(), place + 0.05f) - places.begin();
            if (next < blocks.size() && (blocks[next].type == RoadType::ROAD_BRIDGE || blocks[next].type == RoadType::ROAD_RAIL_BRIDGE))
            {
                blocks[next].pillartype = po->points[blocks[next].point_index]->pillartype;
            }
        }
    }
    return blocks;
}

bool ProceduralManager::IsCurved(ProceduralObjectPtr const& po)
{
    return po->smoothing_num_splits == 0 && po->getNumPoints() > 1
        && std::any_of(po->points.begin(), po->points.end(), [](ProceduralPointPtr const& pp) { return pp->curve_radius > 0.f; });
}

std::vector<ProceduralBlock> ProceduralManager::ComputeRamp(ProceduralRamp const& ramp, std::vector<ProceduralBlock> const& blocks, bool is_start)
{
    static const float BLOCK_LENGTH = 1.f;
    static const int MIN_BLOCKS = 4;
    static const float MIN_DISTANCE = 0.05f; // Smoothing repeats the first point
    static const float MAX_ROAD_SLOPE = 0.3f;

    std::vector<ProceduralBlock> result;
    if (ramp.length <= 0.f || blocks.size() < 2)
        return result;

    const ProceduralBlock end = is_start ? blocks.front() : blocks.back();
    Vector3 outwards = Vector3::ZERO;
    for (size_t i = 1; i < blocks.size() && outwards == Vector3::ZERO; i++)
    {
        const Vector3 path = end.position - blocks[is_start ? i : blocks.size() - 1 - i].position;
        if (Vector2(path.x, path.z).length() > MIN_DISTANCE) { outwards = path; }
    }
    if (outwards == Vector3::ZERO)
        return result;

    const float horizontal = Vector2(outwards.x, outwards.z).length();
    const float road_slope = Math::Clamp(outwards.y / horizontal, -MAX_ROAD_SLOPE, MAX_ROAD_SLOPE);
    // The last block of a bend already has the direction in which the road ends
    Vector3 direction = end.rotation * Vector3::UNIT_X;
    direction.y = 0.f;
    direction.normalise();
    const float same_way = direction.dotProduct(outwards) / horizontal;
    direction = (std::abs(same_way) > 0.7f) ? direction * (same_way > 0.f ? 1.f : -1.f) : Vector3(outwards.x, 0.f, outwards.z) / horizontal;

    // It begins as steep as the road
    const float drop = ramp.height - end.position.y, start_tangent = road_slope * ramp.length, end_tangent = drop * 1.2f;
    const int count = std::max(MIN_BLOCKS, static_cast<int>(std::ceil(ramp.length / BLOCK_LENGTH)));
    for (int i = 1; i <= count; i++)
    {
        const float t = static_cast<float>(i) / count, t2 = t * t, t3 = t2 * t;
        ProceduralBlock block = end;
        block.position += direction * (ramp.length * t);
        block.position.y = end.position.y + (t3 - 2.f * t2 + t) * start_tangent + (3.f * t2 - 2.f * t3) * drop + (t3 - t2) * end_tangent;
        if (block.type != RoadType::ROAD_FLAT) { block.bheight *= 1.f - t; } // The kerb ends, too
        block.pillartype = 0;
        if (end.distance >= 0.f) { block.distance += (is_start ? -1.f : 1.f) * ramp.length * t; }
        result.push_back(block);
    }
    return result;
}

std::vector<ProceduralBlock> ProceduralManager::ComputeBlocks(ProceduralObjectPtr po)
{
    if (IsCurved(po))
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
        const ProceduralBlock point_block = MakePointBlock(pp, i_point);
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
                    if (prev_pp->lanes != pp->lanes && i_seg < num_segments)
                    {
                        const bool gets_wider = pp->lanes == 4;
                        RoadLanes::SetLanes(block, *(gets_wider ? prev_pp : pp).GetRef(), *(gets_wider ? pp : prev_pp).GetRef(), gets_wider ? progress : 1.f - progress);
                    }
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

std::vector<ProceduralBlock> ProceduralManager::ComputeResolvedBlocks(ProceduralObjectPtr po)
{
    std::vector<ProceduralBlock> blocks = ComputeBlocks(po);
    for (ProceduralBlock& block : blocks) { ProceduralRoad::ResolveType(block); }
    return blocks;
}

ProceduralObjectPtr ProceduralManager::findMainRoad(ProceduralObjectPtr po, bool is_start)
{
    static const float MAX_DISTANCE = 0.3f;
    static const float MAX_HEIGHT = 2.f; // Less than a bridge

    ProceduralObjectPtr main;
    if (po->getNumPoints() < 2 || IsRailway(po))
        return main;

    const Vector3 position = po->points[is_start ? 0 : po->getNumPoints() - 1]->position;
    float nearest_distance = MAX_DISTANCE;
    for (ProceduralObjectPtr const& other : pObjects)
    {
        if (IsRailway(other))
            continue;

        // Quick check: a road stays near its points
        Ogre::AxisAlignedBox area;
        for (ProceduralPointPtr const& point : other->points) { area.merge(point->position); }
        if (area.isNull() || !Ogre::AxisAlignedBox(area.getMinimum() - Vector3(20.f), area.getMaximum() + Vector3(20.f)).contains(position))
            continue;

        std::vector<ProceduralBlock> blocks = ComputeBlocks(other);
        if (other == po) { blocks = ProceduralJunction::OtherPieces(blocks, is_start).blocks; }
        const ProceduralJunction::Nearest nearest = ProceduralJunction::FindNearest(blocks, position);
        if (nearest.distance < nearest_distance && std::abs(nearest.position.y - position.y) < MAX_HEIGHT
            && ProceduralJunction::IsBetweenEnds(blocks, nearest.along))
        {
            nearest_distance = nearest.distance;
            main = other;
        }
    }
    return main;
}

bool ProceduralManager::ComputeMouth(ProceduralObjectPtr main, ProceduralObjectPtr road, bool is_road_start, ProceduralMouth& mouth)
{
    const std::vector<ProceduralBlock> main_blocks = ComputeResolvedBlocks(main);
    const std::vector<ProceduralBlock> road_blocks = ComputeResolvedBlocks(road);
    if (main_blocks.size() < 2 || road_blocks.size() < 2 || !IsOnGround((is_road_start ? road_blocks[1] : road_blocks.back()).type))
        return false;

    const std::vector<ProceduralBlock> joined_blocks = (main == road) ? ProceduralJunction::OtherPieces(road_blocks, is_road_start).blocks : main_blocks;
    const ProceduralJunction::Nearest nearest =
        ProceduralJunction::FindNearest(joined_blocks, (is_road_start ? road_blocks.front() : road_blocks.back()).position);
    if (joined_blocks.empty() || !IsOnGround(joined_blocks[nearest.block].type))
        return false;

    return (main == road)
        ? ProceduralJunction::ComputeMouthWithItself(road_blocks, is_road_start, mouth)
        : ProceduralJunction::ComputeMouth(main_blocks, road_blocks, is_road_start, mouth);
}

std::vector<ProceduralManager::Junction> ProceduralManager::findJunctions()
{
    std::vector<Junction> junctions;
    for (ProceduralObjectPtr const& road : pObjects)
    {
        for (bool is_start : {true, false})
        {
            if (road->getNumPoints() < 2 || road->points[is_start ? 0 : road->getNumPoints() - 1]->joined_half_width <= 0.f)
                continue;

            Junction junction = { this->findMainRoad(road, is_start), road, is_start, std::make_shared<ProceduralMouth>() };
            if (!junction.main || !ComputeMouth(junction.main, road, is_start, *junction.mouth))
                continue;

            const bool overlaps = std::any_of(junctions.begin(), junctions.end(), [&junction](Junction const& other)
            {
                return other.main == junction.main && other.mouth->Overlaps(*junction.mouth);
            });
            if (!overlaps) { junctions.push_back(junction); }
        }
    }
    return junctions;
}

/// Made with the terrain editor or enabled there; how older maps look and drive stays as their authors made it
static bool HasLevelCrossings(ProceduralObjectPtr const& po)
{
    if (ProceduralManager::IsRailway(po))
        return false;

    return po->level_crossings
        || std::any_of(po->points.begin(), po->points.end(), [](ProceduralPointPtr const& point) { return point->curve_radius > 0.f; });
}

std::vector<LevelCrossing> ProceduralManager::findLevelCrossings(ProceduralObjectPtr po, std::vector<Junction> const& junctions) const
{
    if (m_all_rail_tracks.empty() || po->getNumPoints() < 2 || !HasLevelCrossings(po))
        return {};

    const std::vector<ProceduralBlock> blocks = ComputeResolvedBlocks(po);
    const float length = ProceduralJunction::GetLength(blocks);
    std::vector<LevelCrossings::Range> fixed;
    for (Junction const& junction : junctions)
    {
        ProceduralMouth const& mouth = *junction.mouth;
        if (junction.main == po)
        {
            if (mouth.main_start <= mouth.main_end)
            {
                fixed.push_back({ mouth.main_start, mouth.main_end });
            }
            else // Around the start of a ring
            {
                fixed.push_back({ mouth.main_start, length });
                fixed.push_back({ 0.f, mouth.main_end });
            }
        }
        if (junction.road == po)
        {
            fixed.push_back(junction.is_road_start ? LevelCrossings::Range{ 0.f, mouth.road_cut } : LevelCrossings::Range{ length - mouth.road_cut, length });
        }
    }
    if (ProceduralJunction::IsRing(blocks)) // Both ends must fit together
    {
        fixed.push_back({ 0.f, 0.f });
        fixed.push_back({ length, length });
    }
    return LevelCrossings::Find(blocks, m_all_rail_tracks, fixed);
}

void ProceduralManager::enableLevelCrossings(std::vector<RailTrack> const& tracks)
{
    for (ProceduralObjectPtr const& po : pObjects)
    {
        if (!IsRailway(po) && !HasLevelCrossings(po) && po->getNumPoints() > 1)
        {
            po->level_crossings = !LevelCrossings::Find(ComputeResolvedBlocks(po), tracks, {}).empty();
        }
    }
}

std::vector<float> ProceduralManager::DescribeJunctions(ProceduralObjectPtr po, std::vector<Junction> const& junctions, std::vector<LevelCrossing> const& crossings)
{
    std::vector<float> description;
    LevelCrossings::Describe(crossings, description);

    // Walls and pillars reach down to the ground
    for (ProceduralBlock const& block : ComputeResolvedBlocks(po))
    {
        for (float side : {-1.f, 0.f, 1.f})
        {
            const Vector3 edge = block.position + block.rotation * Vector3(0.f, 0.f, side * (block.width * 0.5f + block.bwidth));
            description.push_back(App::GetGameContext()->GetTerrain()->getHeightAt(edge.x, edge.z));
        }
    }
    for (Junction const& junction : junctions)
    {
        if (junction.main != po && junction.road != po)
            continue;

        description.push_back((junction.main == po ? 1.f : 0.f) + (junction.road == po ? 2.f : 0.f));
        description.push_back(junction.is_road_start ? 1.f : 2.f);
        description.push_back(junction.mouth->main_lane_blend);
        description.push_back(junction.mouth->road_lane_blend);
        for (ProceduralMouth::Edge const& edge : junction.mouth->edges)
        {
            for (Vector3 const& point : { edge.points.front(), edge.points.back(), edge.outward.front(), edge.outward.back() })
            {
                description.insert(description.end(), point.ptr(), point.ptr() + 3);
            }
        }
    }
    return description;
}

RailTrack ProceduralManager::GetRailTrack(ProceduralObjectPtr po)
{
    RailTrack track;
    for (ProceduralBlock const& block : ComputeBlocks(po)) { track.push_back(block.position); }
    return track;
}

void ProceduralManager::collectRailTracks()
{
    m_all_rail_tracks = m_rail_tracks;
    for (ProceduralObjectPtr const& po : pObjects)
    {
        if (!IsRailway(po))
            continue;

        RailTrack track;
        for (ProceduralBlock const& block : ComputeBlocks(po))
        {
            track.push_back(block.position);
            if (!IsOnGround(block.type))
            {
                track.pop_back();
                if (track.size() > 1) { m_all_rail_tracks.push_back(track); }
                track.clear();
            }
        }
        if (track.size() > 1) { m_all_rail_tracks.push_back(track); }
    }
}

void ProceduralManager::updateJunctions()
{
    this->collectRailTracks();
    const std::vector<Junction> junctions = this->findJunctions();
    for (ProceduralObjectPtr const& po : pObjects)
    {
        if (DescribeJunctions(po, junctions, this->findLevelCrossings(po, junctions)) != po->built_junctions)
        {
            this->buildMesh(po, junctions);
        }
    }
}

void ProceduralManager::rebuildObjectMesh(ProceduralObjectPtr po)
{
    this->collectRailTracks();
    this->buildMesh(po, this->findJunctions());
}

/// Where a road ends at a junction the texture begins or ends, which is between two dashes of the centre line
static void FitTextureToEnds(std::vector<ProceduralBlock>& blocks, float start, float end, bool fit_start, bool fit_end)
{
    static const float TEXTURE_LENGTH = 10.f;

    float scale = 1.f;
    if (fit_start && fit_end && end - start > TEXTURE_LENGTH * 0.5f)
    {
        scale = std::max(1.f, std::round((end - start) / TEXTURE_LENGTH)) * TEXTURE_LENGTH / (end - start);
    }
    const float fixed = fit_start ? start : end;
    const float shift = std::ceil(fixed / TEXTURE_LENGTH + 1.f) * TEXTURE_LENGTH; // A multiple which leaves no distance negative
    for (ProceduralBlock& block : blocks)
    {
        block.distance = std::max(0.f, shift + (block.distance - fixed) * scale);
    }
}

std::vector<std::vector<std::vector<Vector2>>> ProceduralManager::ComputeLaneMarkings(ProceduralObjectPtr po, std::vector<Junction> const& junctions,
    std::vector<ProceduralBlock> const& blocks, std::vector<float> const& along, float road_start, float road_end)
{
    static const float CORNER_PART = 3.f; // Of an opening, nobody turns there

    std::vector<RoadLanes::Range> openings;
    std::array<RoadLanes::JoinedEnd, 2> ends;
    bool has_markings = std::any_of(blocks.begin(), blocks.end(), [](ProceduralBlock const& block) { return block.lane_line > 0.f; });
    for (Junction const& junction : junctions)
    {
        ProceduralMouth const& mouth = *junction.mouth;
        if (junction.main == po)
        {
            const float start = mouth.main_start + CORNER_PART, end = mouth.main_end - CORNER_PART;
            if (mouth.main_start <= mouth.main_end)
                openings.push_back({ start, end });
            else // Around the start of a ring
            {
                openings.push_back({ start, road_end });
                openings.push_back({ 0.f, end });
            }
        }
        if (junction.road == po)
        {
            RoadLanes::JoinedEnd& end = ends[junction.is_road_start ? 0 : 1];
            end.is_joined = true;
            end.is_fork = mouth.is_fork;
            end.is_main_wide = mouth.main_lane_blend > 0.f;
            end.is_crossing = std::any_of(junctions.begin(), junctions.end(), [&junction](Junction const& other)
            {
                const float middle = (junction.mouth->main_start + junction.mouth->main_end) * 0.5f;
                return other.main == junction.main && other.mouth->main_side != junction.mouth->main_side && other.mouth->Contains(middle);
            });
            has_markings |= end.is_main_wide;
        }
    }
    if (!has_markings)
        return std::vector<std::vector<RoadLanes::Shape>>(blocks.size());

    return RoadLanes::ComputeMarkings(blocks, along, { road_start, road_end }, openings, ends);
}

void ProceduralManager::buildMesh(ProceduralObjectPtr po, std::vector<Junction> const& junctions)
{
    m_revision++;
    if (po->road)
        this->deleteObjectMesh(po);

    po->road = new ProceduralRoad(po->custom_groundmodel);
    po->road->setCollisionEnabled(po->collision_enabled);
    const std::vector<LevelCrossing> crossings = this->findLevelCrossings(po, junctions);
    po->built_junctions = DescribeJunctions(po, junctions, crossings);

    std::vector<ProceduralBlock> blocks = ComputeBlocks(po);
    const float length = ProceduralJunction::GetLength(blocks);
    float road_start = 0.f, road_end = length; // The rest belongs to junctions
    std::vector<float> cuts;
    for (Junction const& junction : junctions)
    {
        if (junction.main == po)
        {
            cuts.push_back(junction.mouth->main_start);
            cuts.push_back(junction.mouth->main_end);
        }
        if (junction.road == po)
        {
            (junction.is_road_start ? road_start : road_end) = junction.is_road_start ? junction.mouth->road_cut : length - junction.mouth->road_cut;
        }
    }
    const std::vector<float> crossing_cuts = LevelCrossings::GetCuts(crossings);
    cuts.insert(cuts.end(), crossing_cuts.begin(), crossing_cuts.end());
    if (!cuts.empty() && blocks[0].distance < 0.f) // Cutting a piece would start the texture anew
    {
        float distance = 0.f;
        for (size_t i = 0; i < blocks.size(); i++)
        {
            if (i > 0) { distance += blocks[i].position.distance(blocks[i - 1].position); }
            blocks[i].distance = distance;
        }
    }
    cuts.push_back(road_start);
    cuts.push_back(road_end);
    const std::vector<int> cut_indices = ProceduralJunction::InsertBlocks(blocks, cuts);
    if ((road_start > 0.f || road_end < length) && blocks[0].distance >= 0.f)
    {
        FitTextureToEnds(blocks, blocks[cut_indices[cut_indices.size() - 2]].distance, blocks[cut_indices.back()].distance, road_start > 0.f, road_end < length);
    }
    if (!crossings.empty())
    {
        for (ProceduralBlock& block : blocks) // While the road is at its own height
        {
            ProceduralRoad::ResolveType(block);
        }
        LevelCrossings::Apply(crossings, blocks);
    }
    std::vector<ProceduralBlock> start_ramp, end_ramp;
    if (road_start <= 0.f) { start_ramp = ComputeRamp(po->ramps[0], blocks, /*is_start:*/true); }
    if (road_end >= length) { end_ramp = ComputeRamp(po->ramps[1], blocks, /*is_start:*/false); }
    std::reverse(start_ramp.begin(), start_ramp.end());
    blocks.insert(blocks.begin(), start_ramp.begin(), start_ramp.end());
    blocks.insert(blocks.end(), end_ramp.begin(), end_ramp.end());
    if (!start_ramp.empty() && blocks[0].distance < 0.f && blocks[start_ramp.size()].distance >= 0.f)
    {
        const float shift = std::ceil(-blocks[0].distance / 10.f) * 10.f; // The texture repeats after 10 m
        for (ProceduralBlock& block : blocks) { block.distance += shift; }
    }

    std::vector<float> places; // Of the blocks, meters along the road
    for (size_t i = 0; i < blocks.size(); i++)
    {
        places.push_back(i == 0 ? (start_ramp.empty() ? 0.f : -po->ramps[0].length)
            : places.back() + Vector2(blocks[i].position.x, blocks[i].position.z).distance(Vector2(blocks[i - 1].position.x, blocks[i - 1].position.z)));
    }
    const std::vector<std::vector<RoadLanes::Shape>> markings = ComputeLaneMarkings(po, junctions, blocks, places,
        start_ramp.empty() ? road_start : places.front(), end_ramp.empty() ? road_end : places.back());

    static const float TOLERANCE = 0.02f;
    for (size_t i = 0; i < blocks.size(); i++)
    {
        ProceduralBlock const& block = blocks[i];
        const bool is_ramp = i < start_ramp.size() || i >= blocks.size() - end_ramp.size();
        const float along = places[i], previous = places[i > 0 ? i - 1 : 0];
        if (!is_ramp && (along < road_start - TOLERANCE || along > road_end + TOLERANCE))
            continue;

        const float middle = (previous + along) * 0.5f;
        std::vector<RailGroove> const* grooves = nullptr;
        for (LevelCrossing const& crossing : crossings)
        {
            if (crossing.Contains(middle)) { grooves = &crossing.grooves; }
        }
        po->road->setRailGrooves(grooves);

        bool is_open[2] = {}; // Local -Z, +Z
        for (Junction const& junction : junctions)
        {
            if (junction.main == po && junction.mouth->Contains(middle))
            {
                is_open[junction.mouth->main_side > 0 ? 1 : 0] = true;
            }
        }
        po->road->setOpenSides(is_open[0], is_open[1]);
        po->road->setDistance(block.distance);
        po->road->setLanes(block.lane_blend, block.lane_line);
        po->road->setMarkings(&markings[i]);
        po->road->addBlock(block.position, block.rotation, block.type, block.width, block.bwidth, block.bheight, block.pillartype);
    }

    po->road->setRailGrooves(nullptr);
    po->road->setMarkings(nullptr);
    for (LevelCrossing const& crossing : crossings)
    {
        for (LevelCrossing::Sign const& sign : crossing.signs) { po->road->addCrossingSign(sign.position, sign.direction); }
    }

    for (Junction const& junction : junctions)
    {
        if (junction.road == po)
        {
            std::vector<ProceduralBlock> main_blocks = ComputeBlocks(junction.main);
            const std::vector<int> main_cuts = ProceduralJunction::InsertBlocks(main_blocks, { junction.mouth->main_start, junction.mouth->main_end });
            std::vector<ProceduralBlock> road_blocks = ComputeBlocks(po);
            const std::vector<int> road_cuts = ProceduralJunction::InsertBlocks(road_blocks, { junction.is_road_start ? road_start : road_end });
            po->road->addMouth(*junction.mouth, road_blocks[road_cuts[0]], { main_blocks[main_cuts[0]], main_blocks[main_cuts[1]] }, po->fork_markings);
        }
    }
    po->road->finish(pGroupingSceneNode, po->custom_material);
}

void ProceduralManager::addObject(ProceduralObjectPtr po)
{
    this->buildMesh(po, {}); // Junctions see `updateJunctions()`
    pObjects.push_back(po);
}

void ProceduralManager::logDiagnostics()
{
    Log("[RoR] Procedural road diagnostic.\n"
        "    types: 0=ROAD_AUTOMATIC, 1=ROAD_FLAT, 2=ROAD_LEFT, 3=ROAD_RIGHT, 4=ROAD_BOTH, 5=ROAD_BRIDGE, 6=ROAD_MONORAIL, 7=ROAD_RAIL\n"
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
