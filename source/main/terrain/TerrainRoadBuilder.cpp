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
#include "CameraManager.h"
#include "Collisions.h"
#include "GameContext.h"
#include "LevelCrossing.h"
#include "ProceduralRoad.h"
#include "RoadLanes.h"
#include "RailPath.h"
#include "Terrain.h"
#include "TerrainObjectManager.h"
#include "TerrainTreePainter.h"
#include "Wavefield.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <tuple>

using namespace RoR;
using Ogre::Vector3;

static const float SNAP_DISTANCE = 3.f;
static const float END_PICK_PIXELS = 14.f;
static const float POINT_PICK_PIXELS = 10.f;
static const float DRAG_PIXELS = 5.f;     //!< Less is just a click
static const float HANDLE_RANGE = 800.f;  //!< Of the other roads
static const int   MAX_BLOCKS = 850;      //!< See `ProceduralRoad::MAX_VERTEX`, with bridges and pillars; of roads with two lanes
static const float ROAD_HEIGHT = 0.2f;  //!< Surface above the ground
static const float BED_DEPTH = 0.25f;    //!< Of the ground under it; deeper than the border, so that this isn't half covered
static const float RAMP_END_DEPTH = 0.05f; //!< Of the surface, in the ground
static const float RAIL_HEIGHT = 0.4f;   //!< Same for the top of the rails
static const float RAIL_BED_DEPTH = 0.55f;
static const float TURNOUT_LENGTH = 27.f; //!< See `GetRailPieces()`
static const int   MAX_RAIL_BLOCKS = 600; //!< More vertices each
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

/// The original ground, needed to restore it once the road is gone. The heights have their own command.
struct TerrainRoadBuilder::FittedGroundCommand: public TerrainEditCommand
{
    typedef TerrainSculptor::FittedGround FittedGround;

    FittedGroundCommand(FittedGround& target, FittedGround const& old_ground): ground(target)
    {
        std::set_difference(old_ground.begin(), old_ground.end(), target.begin(), target.end(), std::inserter(before, before.end()), &IsLess);
        std::set_difference(target.begin(), target.end(), old_ground.begin(), old_ground.end(), std::inserter(after, after.end()), &IsLess);
    }

    void Undo() override { this->Replace(after, before); }
    void Redo() override { this->Replace(before, after); }

    void Replace(FittedGround const& from, FittedGround const& to)
    {
        for (auto const& vertex : from) { ground.erase(vertex.first); }
        for (auto const& vertex : to) { ground[vertex.first] = vertex.second; }
    }

    static bool IsLess(FittedGround::value_type const& a, FittedGround::value_type const& b)
    {
        return std::tie(a.first, a.second.original, a.second.fitted, a.second.steeper)
            < std::tie(b.first, b.second.original, b.second.fitted, b.second.steeper);
    }

    FittedGround& ground;
    FittedGround  before, after; //!< Only what differs
};

/// Those with four lanes need twice as much
static int CountBlocks(ProceduralObjectPtr const& road)
{
    int count = 0;
    for (ProceduralBlock const& block : ProceduralManager::ComputeBlocks(road)) { count += (block.lane_line > 0.f) ? 2 : 1; }
    return count;
}

TerrainRoadBuilder::RoadState TerrainRoadBuilder::CopyState(ProceduralObjectPtr const& road)
{
    RoadState state;
    state.smoothing = road->smoothing_num_splits;
    state.collision = road->collision_enabled;
    state.ramp_slope = road->ramp_slope;
    state.lane_transition = road->lane_transition;
    state.fork_markings = road->fork_markings;
    state.ramps = road->ramps;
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
    road->ramp_slope = state.ramp_slope;
    road->lane_transition = state.lane_transition;
    road->fork_markings = state.fork_markings;
    road->ramps = state.ramps;
    road->points.clear();
    for (ProceduralPoint const& point : state.points)
    {
        road->points.push_back(ProceduralPointPtr(new ProceduralPoint(point)));
    }
}

ProceduralObjectPtr TerrainRoadBuilder::MakeRoad(RoadState const& state)
{
    ProceduralObjectPtr road(new ProceduralObject());
    SetState(road, state);
    return road;
}

TerrainRoadBuilder::RoadState TerrainRoadBuilder::Reverse(RoadState state)
{
    const RoadState original = state;
    const size_t count = original.points.size();
    std::swap(state.ramps[0], state.ramps[1]);
    for (size_t i = 0; i < count; i++)
    {
        ProceduralPoint& point = state.points[i];
        point = original.points[count - 1 - i];
        point.rotation = point.rotation * Ogre::Quaternion(Ogre::Degree(180.f), Vector3::UNIT_Y);
        // The type is that of the piece leading to the point
        ProceduralPoint const& type_source = original.points[(i == 0) ? 0 : count - i];
        point.bridge_height = type_source.bridge_height;
        point.bridges.clear();
        for (auto bridge = type_source.bridges.rbegin(); bridge != type_source.bridges.rend(); ++bridge)
        {
            point.bridges.push_back({ 1.f - bridge->second, 1.f - bridge->first });
        }
        point.type = type_source.type;
        point.pillartype = type_source.pillartype;
        if (type_source.type == RoadType::ROAD_LEFT) { point.type = RoadType::ROAD_RIGHT; }
        if (type_source.type == RoadType::ROAD_RIGHT) { point.type = RoadType::ROAD_LEFT; }
    }
    return state;
}

void TerrainRoadBuilder::OnHistoryChanged()
{
    for (ProceduralObjectPtr const& road : m_changed_meshes)
    {
        Refresh(road);
    }
    m_changed_meshes.clear();

    m_selected_piece = -1;
    m_hovered_object = m_selected_object = TerrainEditorObjectPtr(); // It may be gone
    if (m_road && m_road->getNumPoints() == 0)
    {
        this->FinishRoad();
    }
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
        return IsOnGround(block.type);
    };

    const bool is_railway = ProceduralManager::IsRailway(road);
    std::vector<Segment> segments;
    const std::vector<ProceduralBlock> blocks = ProceduralManager::ComputeBlocks(road);
    for (size_t i = 1; i < blocks.size(); i++)
    {
        ProceduralBlock const& a = blocks[i - 1];
        ProceduralBlock const& b = blocks[i];
        if (b.point_index == 0)
            continue; // Smoothing repeats the first point

        const float a_width = a.width * 0.5f + a.bwidth;
        const float b_width = b.width * 0.5f + b.bwidth;
        const bool is_segment_on_ground = is_on_ground(a) && is_on_ground(b);
        segments.push_back({ a.position, b.position, std::max(a_width, b_width), is_segment_on_ground, b.point_index,
            a.rotation * Vector3(0.f, 0.f, a_width), b.rotation * Vector3(0.f, 0.f, b_width),
            !is_segment_on_ground && !road->points[b.point_index]->bridges.empty(), is_railway });
    }
    for (bool is_start : {true, false})
    {
        const std::vector<ProceduralBlock> ramp = ProceduralManager::ComputeRamp(road->ramps[is_start ? 0 : 1], blocks, is_start);
        if (ramp.empty())
            continue;

        ProceduralBlock previous = is_start ? blocks.front() : blocks.back();
        for (size_t i = 0; i < ramp.size(); i++)
        {
            const float half_width = previous.width * 0.5f + previous.bwidth;
            const Vector3 side = ramp[i].rotation * Vector3(0.f, 0.f, half_width);
            Segment segment = { previous.position, ramp[i].position, half_width, /*is_on_ground:*/true, is_start ? 1 : road->getNumPoints() - 1, side, side };
            segment.ramp_start = static_cast<float>(i) / ramp.size();
            segment.ramp_end = static_cast<float>(i + 1) / ramp.size();
            if (is_start) // In the direction of the road
            {
                std::swap(segment.start, segment.end);
                std::swap(segment.ramp_start, segment.ramp_end);
            }
            segments.insert(is_start ? segments.begin() : segments.end(), segment);
            previous = ramp[i];
        }
    }
    return segments;
}

static bool CanHaveBridges(ProceduralPointPtr const& point)
{
    return point->bridge_height > 0.f && point->type != RoadType::ROAD_BRIDGE && point->type != RoadType::ROAD_MONORAIL
        && point->type != RoadType::ROAD_AUTOMATIC; // Decides itself
}

void TerrainRoadBuilder::ClearBridges(ProceduralObjectPtr road, PointRange range)
{
    for (int i = std::max(range.first, 1); i <= std::min(range.last, road->getNumPoints() - 1); i++) { road->points[i]->bridges.clear(); }
}

std::vector<float> TerrainRoadBuilder::FindJunctionPlaces(ProceduralObjectPtr const& road, std::vector<ProceduralBlock> const& blocks)
{
    static const float MAX_DISTANCE = 0.5f;

    std::vector<float> places;
    ProceduralManagerPtr manager = App::GetGameContext()->GetTerrain()->getProceduralManager();
    for (int i = -1; i < manager->getNumObjects(); i++)
    {
        ProceduralObjectPtr other = (i < 0) ? road : manager->getObject(i); // It may not be listed yet
        if (other->getNumPoints() < 2 || (i >= 0 && other == road))
            continue;

        for (bool is_start : {true, false})
        {
            ProceduralPointPtr const& end = is_start ? other->points.front() : other->points.back();
            if (end->joined_half_width <= 0.f)
                continue;

            if (other == road) { places.push_back(is_start ? blocks.front().distance : blocks.back().distance); }
            const Ogre::Vector2 position(end->position.x, end->position.z);
            for (size_t b = 1; b < blocks.size(); b++)
            {
                if (other == road && blocks[b].point_index == GetEndPiece(road, is_start))
                    continue;

                const Ogre::Vector2 start(blocks[b - 1].position.x, blocks[b - 1].position.z);
                const Ogre::Vector2 path = Ogre::Vector2(blocks[b].position.x, blocks[b].position.z) - start;
                const float part = Ogre::Math::Clamp((position - start).dotProduct(path) / std::max(path.squaredLength(), 0.01f), 0.f, 1.f);
                const float height = Ogre::Math::lerp(blocks[b - 1].position.y, blocks[b].position.y, part);
                if ((start + path * part).distance(position) < MAX_DISTANCE && std::abs(height - end->position.y) < 2.f)
                {
                    places.push_back(Ogre::Math::lerp(blocks[b - 1].distance, blocks[b].distance, part));
                }
            }
        }
    }
    if (ProceduralManager::IsRailway(road)) // Level crossings, too
    {
        for (RoadCrossing const& crossing : FindRoadCrossings(road, { 1, road->getNumPoints() - 1 }))
        {
            if (!crossing.IsLevel())
                continue;

            const ProceduralJunction::Nearest nearest = ProceduralJunction::FindNearest(blocks, Vector3(crossing.place.x, 0.f, crossing.place.y));
            places.push_back(ProceduralJunction::GetBlockAt(blocks, nearest.along).distance);
        }
    }
    return places;
}

void TerrainRoadBuilder::UpdateBridges(ProceduralObjectPtr road, PointRange range) const
{
    this->PlaceBridges(road, range);
    this->PlaceRamps(road);
}

bool TerrainRoadBuilder::HasOtherRamps(ProceduralObjectPtr const& road, RoadState const& before)
{
    static const float TOLERANCE = 0.001f;

    return !std::equal(road->ramps.begin(), road->ramps.end(), before.ramps.begin(), [](ProceduralRamp const& a, ProceduralRamp const& b)
        { return std::abs(a.length - b.length) < TOLERANCE && std::abs(a.height - b.height) < TOLERANCE; });
}

void TerrainRoadBuilder::PlaceRamps(ProceduralObjectPtr road) const
{
    static const float MIN_LENGTH = 2.f, MAX_LENGTH = 40.f;
    static const float STEP = 0.25f;
    static const float SAME_PLACE = 1.f;
    static const float LENGTH_TOLERANCE = 1.f, HEIGHT_TOLERANCE = 0.1f;
    static const float MAX_ROAD_SLOPE = 0.3f;

    const std::array<ProceduralRamp, 2> old_ramps = road->ramps;
    road->ramps = {};
    if (road->ramp_slope <= 0.f || road->getNumPoints() < 2 || ProceduralManager::IsRailway(road) || IsClosed(road))
        return;

    const std::vector<ProceduralBlock> blocks = ProceduralManager::ComputeBlocks(road);
    ProceduralManagerPtr manager = App::GetGameContext()->GetTerrain()->getProceduralManager();
    for (bool is_start : {true, false})
    {
        ProceduralPointPtr const& point = is_start ? road->points.front() : road->points.back();
        ProceduralBlock const& end = is_start ? blocks.front() : blocks.back();
        ProceduralBlock const& next = is_start ? blocks[1] : blocks[blocks.size() - 2];
        if (point->joined_half_width > 0.f || !IsOnGround(end.type) || !IsOnGround(next.type) || end.type == RoadType::ROAD_AUTOMATIC)
            continue;

        bool goes_on = false; // As another road
        for (int i = 0; i < manager->getNumObjects(); i++)
        {
            ProceduralObjectPtr other = manager->getObject(i);
            if (other->getNumPoints() < 2 || other == road || ProceduralManager::IsRailway(other))
                continue;
            goes_on |= other->points.front()->position.distance(point->position) < SAME_PLACE || other->points.back()->position.distance(point->position) < SAME_PLACE;
        }
        if (goes_on)
            continue;

        // Its direction and how the road ends are found there
        const std::vector<ProceduralBlock> straight = ProceduralManager::ComputeRamp({ 1.f, end.position.y }, blocks, is_start);
        if (straight.empty())
            continue;
        Vector3 direction = straight.back().position - end.position;
        direction.y = 0.f;
        const Vector3 last_piece = end.position - next.position;
        const float road_slope = std::min(MAX_ROAD_SLOPE, std::abs(last_piece.y) / std::max(0.1f, Ogre::Vector2(last_piece.x, last_piece.z).length()));
        auto get_height = [&](float length)
        {
            const Vector3 place = end.position + direction * length;
            return TerrainSculptor::GetOriginalHeight(place.x, place.z, m_fitted_ground) - RAMP_END_DEPTH;
        };
        ProceduralRamp& ramp = road->ramps[is_start ? 0 : 1];
        for (float length = MIN_LENGTH; length <= MAX_LENGTH; length += STEP)
        {
            const float height = get_height(length);
            if (std::abs(height - end.position.y) <= (road->ramp_slope + road_slope) * length)
            {
                ramp = { length, height };
                break;
            }
        }
        // The ground may already be fitted to it, so that it looks slightly different now
        ProceduralRamp const& old_ramp = old_ramps[is_start ? 0 : 1];
        if (ramp.length > 0.f && old_ramp.length > 0.f && std::abs(ramp.length - old_ramp.length) <= LENGTH_TOLERANCE
            && std::abs(get_height(old_ramp.length) - old_ramp.height) < HEIGHT_TOLERANCE)
        {
            ramp = old_ramp;
        }
    }
}

void TerrainRoadBuilder::PlaceBridges(ProceduralObjectPtr road, PointRange range) const
{
    static const float JUNCTION_LENGTH = 15.f; // To both sides
    static const float STEP = 1.f;
    static const float WATER_DEPTH = 0.3f;    // A road across water never becomes a dam
    static const float MAX_EXTENSION = 10.f;  // Down to half of the height, so that the end isn't in the valley
    static const float MIN_ROAD_LENGTH = 10.f;  // Between two bridges
    static const float MIN_BRIDGE_LENGTH = 3.f;
    static const float POINT_DISTANCE = 1.5f; // Not both a ramp and a point

    const int count = road->getNumPoints();
    range.first = std::max(range.first, 1);
    range.last = std::min(range.last, count - 1);
    ClearBridges(road, range);
    if (range.last < range.first || !ProceduralManager::IsCurved(road)
        || std::none_of(road->points.begin() + 1, road->points.end(), [](ProceduralPointPtr const& point) { return CanHaveBridges(point); }))
        return;

    const std::vector<ProceduralBlock> blocks = ProceduralManager::ComputeBlocks(road);
    std::vector<float> places(count, 0.f); // Of the points
    for (ProceduralBlock const& block : blocks) { places[block.point_index] = block.distance; }

    const std::vector<float> junctions = FindJunctionPlaces(road, blocks);

    // How high is the road?
    struct Sample { float along, height, wanted_height; bool is_over_water; };
    std::vector<Sample> samples;
    Wavefield* water = App::GetGameContext()->GetTerrain()->getWater();
    for (size_t i = 1; i < blocks.size(); i++)
    {
        ProceduralBlock const& a = blocks[i - 1];
        ProceduralBlock const& b = blocks[i];
        ProceduralPointPtr const& point = road->points[b.point_index];
        const float wanted_height = CanHaveBridges(point) ? point->bridge_height : 0.f;
        const int steps = std::max(1, static_cast<int>(std::ceil((b.distance - a.distance) / STEP)));
        for (int step = 1; step <= steps; step++)
        {
            const float part = static_cast<float>(step) / steps;
            const Vector3 position = a.position + (b.position - a.position) * part;
            const float ground = TerrainSculptor::GetOriginalHeight(position.x, position.z, m_fitted_ground);
            const float water_height = water ? water->GetStaticWaterHeight() : 0.f;
            const float along = Ogre::Math::lerp(a.distance, b.distance, part);
            const bool is_at_junction = std::any_of(junctions.begin(), junctions.end(), [along](float place) { return std::abs(place - along) < JUNCTION_LENGTH; });
            samples.push_back({ along, position.y - ground, is_at_junction ? 0.f : wanted_height,
                water && ground < water_height - WATER_DEPTH && position.y > water_height });
        }
    }

    std::vector<std::pair<float, float>> bridges;
    const int num_samples = static_cast<int>(samples.size());
    for (int i = 0; i < num_samples; i++)
    {
        auto is_bridge = [&samples](int k) { return samples[k].wanted_height > 0.f && (samples[k].height > samples[k].wanted_height || samples[k].is_over_water); };
        if (!is_bridge(i))
            continue;

        int first = i, last = i;
        while (last + 1 < num_samples && is_bridge(last + 1)) { last++; }
        i = last;
        auto can_extend = [&samples](int k, int from)
        {
            return samples[k].wanted_height > 0.f && samples[k].height > samples[k].wanted_height * 0.5f
                && std::abs(samples[k].along - samples[from].along) < MAX_EXTENSION;
        };
        const int core_first = first, core_last = last;
        while (first > 0 && can_extend(first - 1, core_first)) { first--; }
        while (last + 1 < num_samples && can_extend(last + 1, core_last)) { last++; }

        float start = samples[std::max(0, first - 1)].along, end = samples[last].along;
        if (first == 0) { start = 0.f; }
        for (float place : places)
        {
            if (start < place && place < start + POINT_DISTANCE) { start = place - POINT_DISTANCE; }
            if (place < end && end < place + POINT_DISTANCE) { end = place + POINT_DISTANCE; }
        }
        start = std::max(start, 0.f);
        end = std::min(end, places.back());
        if (!bridges.empty() && start - bridges.back().second < MIN_ROAD_LENGTH)
            bridges.back().second = std::max(bridges.back().second, end);
        else if (end - start >= MIN_BRIDGE_LENGTH)
            bridges.push_back({ start, end });
    }

    for (int i = range.first; i <= range.last; i++)
    {
        ProceduralPointPtr const& point = road->points[i];
        const float length = std::max(places[i] - places[i - 1], 0.01f);
        for (std::pair<float, float> const& bridge : bridges)
        {
            const float start = Ogre::Math::Clamp((bridge.first - places[i - 1]) / length, 0.f, 1.f);
            const float end = Ogre::Math::Clamp((bridge.second - places[i - 1]) / length, 0.f, 1.f);
            if (CanHaveBridges(point) && (end - start) * length > 0.01f) { point->bridges.push_back({ start, end }); }
        }
    }
}

TerrainRoadBuilder::PointRange TerrainRoadBuilder::GetChangedBridges(ProceduralObjectPtr const& road, RoadState const& before)
{
    static const float TOLERANCE = 0.001f;

    PointRange changed = { road->getNumPoints(), -1 };
    for (int i = 1; i < road->getNumPoints(); i++)
    {
        auto const& old_bridges = before.points[i].bridges;
        auto const& new_bridges = road->points[i]->bridges;
        const bool is_same = std::equal(old_bridges.begin(), old_bridges.end(), new_bridges.begin(), new_bridges.end(),
            [](std::pair<float, float> const& a, std::pair<float, float> const& b)
            {
                return std::abs(a.first - b.first) < TOLERANCE && std::abs(a.second - b.second) < TOLERANCE;
            });
        if (!is_same)
        {
            changed.first = std::min(changed.first, i);
            changed.last = i;
        }
    }
    return changed;
}

void TerrainRoadBuilder::UpdateAllBridges()
{
    ProceduralManagerPtr manager = App::GetGameContext()->GetTerrain()->getProceduralManager();
    for (int i = 0; i < manager->getNumObjects(); i++)
    {
        ProceduralObjectPtr road = manager->getObject(i);
        const RoadState before = CopyState(road);
        this->UpdateBridges(road, { 1, road->getNumPoints() - 1 });
        PointRange changed = GetChangedBridges(road, before);
        if (HasOtherRamps(road, before)) { changed = { 0, road->getNumPoints() - 1 }; }
        if (changed.last >= changed.first)
            this->Commit(road, before, changed);
        else
            SetState(road, before);
    }
}

std::vector<TerrainRoadBuilder::ProfilePoint> TerrainRoadBuilder::GetProfile() const
{
    static const int MAX_POINTS = 250;

    std::vector<ProfilePoint> profile;
    if (!m_road || m_road->getNumPoints() < 2)
        return profile;

    const std::vector<Segment> segments = GetSegments(m_road);
    auto get_length = [](Segment const& s) { return Ogre::Vector2(s.end.x - s.start.x, s.end.z - s.start.z).length(); };
    float total = 0.f;
    for (Segment const& segment : segments) { total += get_length(segment); }
    const float step = std::max(1.f, total / MAX_POINTS);
    float along = 0.f;
    for (Segment const& segment : segments)
    {
        const float length = get_length(segment);
        const int steps = std::max(1, static_cast<int>(std::ceil(length / step)));
        for (int i = profile.empty() ? 0 : 1; i <= steps; i++)
        {
            const float part = static_cast<float>(i) / steps;
            const Vector3 position = segment.start + (segment.end - segment.start) * part;
            profile.push_back({ along + length * part, position.y, TerrainSculptor::GetOriginalHeight(position.x, position.z, m_fitted_ground), !segment.is_on_ground });
        }
        along += length;
    }
    return profile;
}

float TerrainRoadBuilder::GetBridgeLength(std::vector<Segment> const& segments)
{
    float length = 0.f;
    for (Segment const& segment : segments)
    {
        if (!segment.is_on_ground) { length += segment.start.distance(segment.end); }
    }
    return length;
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
    if (ProceduralManager::IsRailway(road) && road->getNumPoints() > 1)
    {
        manager->enableLevelCrossings({ ProceduralManager::GetRailTrack(road) });
    }
    manager->updateJunctions();
}

bool TerrainRoadBuilder::IsClosed(ProceduralObjectPtr const& road)
{
    const int count = road->getNumPoints();
    return count > 3 && road->points[0]->position.positionEquals(road->points[count - 1]->position, 0.01f);
}

bool TerrainRoadBuilder::IsEnd(ProceduralObjectPtr const& road, int point)
{
    return (point == 0 || point == road->getNumPoints() - 1) && !IsClosed(road);
}

/// Turns the changed point and those next to it along the road (local +X); the others keep the rotation given in the .tobj file
void TerrainRoadBuilder::AlignPoints(ProceduralObjectPtr road, int changed_point)
{
    const int count = road->getNumPoints();
    if (count < 2)
        return;

    const bool closed = IsClosed(road);
    for (int i : {changed_point - 1, changed_point, changed_point + 1})
    {
        int previous = std::max(i - 1, 0), next = std::min(i + 1, count - 1);
        if (closed) // Both ends are the same corner
        {
            i = (i + count - 1) % (count - 1);
            previous = (i == 0) ? count - 2 : i - 1;
            next = i + 1;
        }
        else if (i < 0 || i >= count)
        {
            continue;
        }
        const Vector3 direction = road->points[next]->position - road->points[previous]->position;
        road->points[i]->rotation = Ogre::Quaternion(Ogre::Radian(std::atan2(-direction.z, direction.x)), Vector3::UNIT_Y);
    }
    if (closed)
    {
        road->points[count - 1]->rotation = road->points[0]->rotation;
    }
}

std::vector<TerrainRoadBuilder::Segment> TerrainRoadBuilder::Pick(std::vector<Segment> const& segments, PointRange range)
{
    std::vector<Segment> picked;
    std::copy_if(segments.begin(), segments.end(), std::back_inserter(picked),
        [range](Segment const& s) { return s.point_index >= range.first && s.point_index <= range.last; });
    return picked;
}

std::vector<TerrainRoadBuilder::Segment> TerrainRoadBuilder::GetPiece(ProceduralObjectPtr const& road, int point)
{
    return (road && point > 0) ? Pick(GetSegments(road), {point, point}) : std::vector<Segment>();
}

// ------------------------------------
// Mouse

std::vector<ProceduralObjectPtr> TerrainRoadBuilder::GetRoads() const
{
    std::vector<ProceduralObjectPtr> roads;
    ProceduralManagerPtr manager = App::GetGameContext()->GetTerrain()->getProceduralManager();
    for (int i = 0; i < manager->getNumObjects(); i++)
    {
        roads.push_back(manager->getObject(i));
    }
    if (m_road && m_road->getNumPoints() == 1)
    {
        roads.push_back(m_road);
    }
    return roads;
}

std::vector<ProceduralObjectPtr> TerrainRoadBuilder::GetVisibleRoads() const
{
    std::vector<ProceduralObjectPtr> roads = this->GetRoads();
    roads.erase(std::remove_if(roads.begin(), roads.end(),
        [this](ProceduralObjectPtr const& road) { return ProceduralManager::IsRailway(road) != m_is_rail_mode; }), roads.end());
    return roads;
}

float TerrainRoadBuilder::GetHeightAboveGround() const
{
    return m_is_rail_mode ? RAIL_HEIGHT : ROAD_HEIGHT;
}

void TerrainRoadBuilder::UpdateHandles()
{
    if (m_is_rail_mode) { this->UpdateTrackEnds(); }
    m_handles.clear();
    const Vector3 camera = App::GetCameraManager()->GetCameraNode()->getPosition();
    for (ProceduralObjectPtr const& road : this->GetVisibleRoads())
    {
        const int count = road->getNumPoints();
        const int shown_count = IsClosed(road) ? count - 1 : count; // The last point of a ring is the first one
        for (int i = 0; i < shown_count; i++)
        {
            const bool is_end = IsEnd(road, i);
            if (road == m_road || (is_end && road->points[i]->position.distance(camera) < HANDLE_RANGE))
            {
                m_handles.push_back({road, i, is_end});
            }
        }
    }
}

void TerrainRoadBuilder::UpdateHover(TerrainEditorInput const& input)
{
    m_hovered_point = m_hovered_piece = m_snap_target = Handle();
    m_junction_target = JunctionTarget();
    m_track_end = TrackEnd();
    m_join_road = ProceduralObjectPtr();
    m_hovered_object = TerrainEditorObjectPtr();
    if (input.pixel_size <= 0.f)
        return;

    // The current road's points come first where several are close together
    float nearest = 1.f;
    for (Handle const& handle : m_handles)
    {
        if (m_is_building && handle.road != m_road && handle.road->points[handle.point]->joined_half_width > 0.f)
            continue; // Here the road under it is meant, to make a crossing

        float distance = input.GetPixelDistance(handle.road->points[handle.point]->position)
            / (handle.is_end ? END_PICK_PIXELS : POINT_PICK_PIXELS);
        if (distance > 1.f)
            continue;
        if (handle.road == m_road) { distance *= 0.25f; }
        if (distance < nearest)
        {
            nearest = distance;
            m_hovered_point = handle;
        }
    }
    if (m_is_building)
    {
        m_snap_target = this->FindSnapTarget(input);
        if (!m_snap_target.road && !m_hovered_point.road)
        {
            m_junction_target = this->FindJunctionTarget(input);
        }
    }
    if (m_is_rail_mode && !m_hovered_point.road && !m_snap_target.road) { m_track_end = this->FindTrackEnd(input); }
    if (m_hovered_point.road || m_snap_target.road || m_junction_target.main || m_track_end.direction != Vector3::ZERO)
        return;

    std::vector<ProceduralObjectPtr> roads = this->GetVisibleRoads();
    if (m_is_building) // The next point may well be on another road
    {
        roads.assign(1, m_road);
    }
    Vector3 position;
    m_hovered_piece = FindPiece(roads, input, position, Handle());
    m_hovered_place = position;

    if (m_is_rail_mode && m_is_building && m_road && m_road->getNumPoints() > 0)
    {
        // Into the side of a track, but not where it's just being built
        const Handle active_piece = { m_road, m_builds_at_front ? 1 : m_road->getNumPoints() - 1, false };
        const Handle piece = FindPiece(this->GetVisibleRoads(), input, position, active_piece);
        m_join_road = piece.road;
        m_join_place = position;
        if (piece.road && piece.road != m_road)
        {
            m_hovered_piece = piece;
            m_hovered_place = position;
        }
    }
    if (m_is_rail_mode && !m_is_building && !m_hovered_piece.road) { m_hovered_object = FindKitPiece(input); }
}

/// Where does the line of sight meet the plane of a segment?
/// @param nearest Distance from the eye, only nearer hits count
static bool HitSegment(Ogre::Ray const& ray, TerrainRoadBuilder::Segment const& segment, float& nearest, Vector3& position)
{
    const Vector3 path = segment.end - segment.start;
    const Ogre::Plane plane(Vector3(-path.z, 0.f, path.x).crossProduct(path), segment.start);
    const std::pair<bool, float> hit = ray.intersects(plane);
    if (!hit.first || hit.second >= nearest)
        return false;

    const Vector3 point = ray.getPoint(hit.second);
    if (segment.GetDistance(point.x, point.z) > 0.f)
        return false;

    nearest = hit.second;
    position = point;
    return true;
}

TerrainRoadBuilder::Handle TerrainRoadBuilder::FindPiece(std::vector<ProceduralObjectPtr> const& roads, TerrainEditorInput const& input, Vector3& position, Handle const& ignored)
{
    Handle piece;
    float nearest_hit = input.cursor_valid ? input.ray.getOrigin().distance(input.cursor) + 3.f : 1e6f;
    for (ProceduralObjectPtr const& road : roads)
    {
        for (Segment const& segment : GetSegments(road))
        {
            if ((road == ignored.road && segment.point_index == ignored.point) || segment.IsRamp()) // Building goes on there
                continue;

            if (HitSegment(input.ray, segment, nearest_hit, position)) { piece = {road, segment.point_index, false}; }
        }
    }
    return piece;
}

/// The end of a road near the mouse which the moved or next point could connect to
TerrainRoadBuilder::Handle TerrainRoadBuilder::FindSnapTarget(TerrainEditorInput const& input) const
{
    Handle target;
    float nearest = 1.f;
    auto consider = [&input, &target, &nearest](Handle const& handle)
    {
        const Vector3 position = handle.road->points[handle.point]->position;
        float distance = input.GetPixelDistance(position) / END_PICK_PIXELS;
        if (input.cursor_valid)
        {
            distance = std::min(distance, Ogre::Vector2(position.x - input.cursor.x, position.z - input.cursor.z).length() / SNAP_DISTANCE);
        }
        if (distance < nearest)
        {
            nearest = distance;
            target = handle;
        }
    };
    for (Handle const& handle : m_handles)
    {
        const bool is_junction = handle.road->points[handle.point]->joined_half_width > 0.f;
        if (handle.is_end && handle.road != m_road && !is_junction) { consider(handle); }
    }
    if (m_drag_point >= 0 && m_road->getNumPoints() > 3) // Enough for a ring
    {
        consider({m_road, (m_drag_point == 0) ? m_road->getNumPoints() - 1 : 0, true});
    }
    else if (m_drag_point < 0 && m_road && m_road->getNumPoints() > 2) // The next piece could close it
    {
        const int other_end = m_builds_at_front ? m_road->getNumPoints() - 1 : 0;
        if (IsEnd(m_road, other_end) && m_road->points[other_end]->joined_half_width <= 0.f)
        {
            consider({m_road, other_end, true});
        }
        if (target.road == m_road && !m_is_rail_mode) // Without room for the bends a click on that end builds on from there
        {
            ProceduralObjectPtr ring = MakeRoad(CopyState(m_road));
            this->CloseRing(ring, m_builds_at_front);
            if (CountTightCurves(ring) > CountTightCurves(m_road)) { target = Handle(); }
        }
    }
    return target;
}

/// Without the first and last meters, which belong to junctions
static std::vector<TerrainRoadBuilder::Segment> CutSegments(std::vector<TerrainRoadBuilder::Segment> const& segments, float start, float end)
{
    std::vector<float> lengths;
    float total = 0.f;
    for (TerrainRoadBuilder::Segment const& s : segments)
    {
        lengths.push_back(Ogre::Vector2(s.end.x - s.start.x, s.end.z - s.start.z).length());
        total += lengths.back();
    }
    std::vector<TerrainRoadBuilder::Segment> rest;
    float along = 0.f;
    for (size_t i = 0; i < segments.size(); i++)
    {
        const float length = std::max(lengths[i], 0.001f);
        const float from = Ogre::Math::Clamp((start - along) / length, 0.f, 1.f);
        const float to = Ogre::Math::Clamp((total - end - along) / length, 0.f, 1.f);
        along += lengths[i];
        if (from >= to)
            continue;

        TerrainRoadBuilder::Segment const& s = segments[i];
        TerrainRoadBuilder::Segment cut = s;
        cut.start = s.start + (s.end - s.start) * from;
        cut.end = s.start + (s.end - s.start) * to;
        cut.start_side = s.start_side + (s.end_side - s.start_side) * from;
        cut.end_side = s.start_side + (s.end_side - s.start_side) * to;
        rest.push_back(cut);
    }
    return rest;
}

TerrainRoadBuilder::JunctionTarget TerrainRoadBuilder::GetPlaceOnRoad(ProceduralObjectPtr const& main, Vector3 const& position, int ignored_piece)
{
    JunctionTarget target;
    std::vector<ProceduralBlock> blocks = ProceduralManager::ComputeResolvedBlocks(main);
    if (ignored_piece > 0 && !blocks.empty()) { blocks = ProceduralJunction::OtherPieces(blocks, ignored_piece == 1).blocks; }
    if (blocks.size() < 2)
        return target;

    const ProceduralJunction::Nearest nearest = ProceduralJunction::FindNearest(blocks, position);
    ProceduralBlock const& block = blocks[nearest.block];
    if (IsOnGround(block.type) && ProceduralJunction::IsBetweenEnds(blocks, nearest.along))
    {
        target = { main, nearest.position, block.width * 0.5f + block.bwidth };
    }
    return target;
}

TerrainRoadBuilder::JunctionTarget TerrainRoadBuilder::FindJunctionTarget(TerrainEditorInput const& input) const
{
    if (!IsOnGround(settings.type) || m_is_rail_mode || narrow_junction == NarrowJunction::NONE)
        return JunctionTarget(); // Crosses above

    const std::vector<ProceduralManager::Junction> junctions = App::GetGameContext()->GetTerrain()->getProceduralManager()->findJunctions();
    auto get_end = [](ProceduralManager::Junction const& junction)
    {
        return junction.road->points[junction.is_road_start ? 0 : junction.road->getNumPoints() - 1]->position;
    };

    // The road can also join itself, but not with the piece at this end
    const bool is_start = (m_drag_point >= 0) ? m_drag_point == 0 : m_builds_at_front;
    const Handle end_piece = { m_road, GetEndPiece(m_road, is_start), false };
    std::vector<ProceduralObjectPtr> roads = this->GetVisibleRoads();
    JunctionTarget target;
    while (!target.main)
    {
        Vector3 position;
        const Handle piece = FindPiece(roads, input, position, end_piece);
        if (!piece.road)
            return JunctionTarget();

        // In the mouth of a side road its main road is meant
        const bool is_in_mouth = std::any_of(junctions.begin(), junctions.end(), [&](ProceduralManager::Junction const& junction)
        {
            return junction.road == piece.road && (junction.road != m_road || junction.is_road_start != is_start)
                && Ogre::Vector2(get_end(junction).x - position.x, get_end(junction).z - position.z).length() < junction.mouth->road_cut;
        });
        if (!is_in_mouth) { target = GetPlaceOnRoad(piece.road, position, piece.road == m_road ? end_piece.point : -1); }
        roads.erase(std::remove(roads.begin(), roads.end(), piece.road), roads.end());
    }
    return SnapToJunction(target, m_road, is_start);
}

TerrainRoadBuilder::JunctionTarget TerrainRoadBuilder::SnapToJunction(JunctionTarget const& target, ProceduralObjectPtr const& road, bool is_road_start)
{
    static const float SAME_PLACE = 4.f;

    for (ProceduralManager::Junction const& junction : App::GetGameContext()->GetTerrain()->getProceduralManager()->findJunctions())
    {
        if (junction.main != target.main || (junction.road == road && junction.is_road_start == is_road_start))
            continue;

        const Vector3 end = junction.road->points[junction.is_road_start ? 0 : junction.road->getNumPoints() - 1]->position;
        if (end.distance(target.position) < SAME_PLACE)
            return GetPlaceOnRoad(target.main, end, target.main == road ? GetEndPiece(road, is_road_start) : -1);
    }
    return target;
}

bool TerrainRoadBuilder::CanJoin(ProceduralObjectPtr const& main, ProceduralObjectPtr const& road, bool is_road_start, ProceduralObjectPtr const& current)
{
    ProceduralMouth mouth;
    if (!ProceduralManager::ComputeMouth(main == current ? road : main, road, is_road_start, mouth))
        return false;

    for (ProceduralManager::Junction const& junction : App::GetGameContext()->GetTerrain()->getProceduralManager()->findJunctions())
    {
        const bool is_this_one = junction.road == current && junction.is_road_start == is_road_start;
        if (junction.main == main && !is_this_one && junction.mouth->Overlaps(mouth))
            return false;
    }
    return true;
}

float TerrainRoadBuilder::GetJunctionAngle(ProceduralObjectPtr const& main, ProceduralObjectPtr const& road, bool is_road_start)
{
    static const float REACH = 10.f; // The road may bend further away

    std::vector<ProceduralBlock> main_blocks = ProceduralManager::ComputeResolvedBlocks(main);
    const std::vector<ProceduralBlock> road_blocks = ProceduralManager::ComputeResolvedBlocks(road);
    if (main == road) { main_blocks = ProceduralJunction::OtherPieces(road_blocks, is_road_start).blocks; }
    if (main_blocks.size() < 2 || road_blocks.size() < 2)
        return 0.f;

    const float length = ProceduralJunction::GetLength(road_blocks);
    const Vector3 end = (is_road_start ? road_blocks.front() : road_blocks.back()).position;
    const Vector3 leaving = ProceduralJunction::GetBlockAt(road_blocks, is_road_start ? std::min(REACH, length) : std::max(length - REACH, 0.f)).position - end;
    const Vector3 main_way = ProceduralJunction::GetBlockAt(main_blocks, ProceduralJunction::FindNearest(main_blocks, end).along).rotation * Vector3::UNIT_X;
    const Ogre::Vector2 a(leaving.x, leaving.z), b(main_way.x, main_way.z);
    return Ogre::Radian(std::atan2(std::abs(a.crossProduct(b)), std::abs(a.dotProduct(b)))).valueDegrees();
}

bool TerrainRoadBuilder::BendEnd(ProceduralObjectPtr const& main, ProceduralObjectPtr road, bool is_road_start)
{
    static const float MEETING_ANGLE = 80.f, MAX_RADIUS = 15.f, STRAIGHT = 1.f, MAX_RISE = 0.06f;

    const int count = road->getNumPoints();
    if (count < 2 || GetJunctionAngle(main, road, is_road_start) > FORK_ANGLE + 1.f)
        return false;

    ProceduralPointPtr end = road->points[is_road_start ? 0 : count - 1];
    ProceduralPointPtr next = road->points[is_road_start ? 1 : count - 2];
    std::vector<ProceduralBlock> main_blocks = ProceduralManager::ComputeResolvedBlocks(main);
    if (main == road) { main_blocks = ProceduralJunction::OtherPieces(main_blocks, is_road_start).blocks; }
    if (main_blocks.size() < 2)
        return false;

    const Vector3 main_way = ProceduralJunction::GetBlockAt(main_blocks, ProceduralJunction::FindNearest(main_blocks, end->position).along).rotation * Vector3::UNIT_X;
    const Vector3 along = Vector3(main_way.x, 0.f, main_way.z).normalisedCopy();
    const Vector3 across(-along.z, 0.f, along.x);
    const Vector3 leaving = next->position - end->position;
    const float angle = Ogre::Degree(MEETING_ANGLE).valueRadians();
    const Vector3 way = across * (leaving.dotProduct(across) >= 0.f ? std::sin(angle) : -std::sin(angle))
        + along * (leaving.dotProduct(along) >= 0.f ? std::cos(angle) : -std::cos(angle));

    ProceduralPointPtr bend(new ProceduralPoint(is_road_start ? *next.GetRef() : *end.GetRef())); // The type is that of the piece before it
    bend->comments.clear();
    bend->joined_half_width = 0.f;
    bend->curve_radius = std::max(std::min(std::max(end->curve_radius, 1.f), MAX_RADIUS), end->width * 0.5f + end->bwidth);
    const int index = is_road_start ? 1 : count - 1;
    road->points.insert(road->points.begin() + index, bend);

    // As near as the bend and the corners of the junction permit
    float mouth_length = end->joined_half_width + end->width;
    for (int step = 0; step < 3; step++)
    {
        bend->position = end->position + way * (mouth_length + STRAIGHT);
        for (int i = 0; i < 4; i++)
        {
            const Vector3 before = bend->position - next->position;
            const float turn = std::acos(Ogre::Math::Clamp(-Ogre::Vector2(before.x, before.z).normalisedCopy().dotProduct(Ogre::Vector2(way.x, way.z)), -0.9f, 1.f));
            bend->position = end->position + way * (mouth_length + STRAIGHT + bend->curve_radius * std::tan(turn * 0.5f));
        }
        AlignPoints(road, index);
        ProceduralMouth mouth;
        if (!ProceduralManager::ComputeMouth(main, road, is_road_start, mouth))
            break;
        mouth_length = mouth.road_cut;
    }
    const float distance = Ogre::Vector2(bend->position.x - end->position.x, bend->position.z - end->position.z).length();
    const float ground = App::GetGameContext()->GetTerrain()->getHeightAt(bend->position.x, bend->position.z) + ROAD_HEIGHT;
    bend->position.y = Ogre::Math::Clamp(ground, end->position.y - distance * MAX_RISE, end->position.y + distance * MAX_RISE);
    return true;
}

bool TerrainRoadBuilder::BendForks(ProceduralObjectPtr road) const
{
    if (!m_road || m_is_rail_mode)
        return false;

    const RoadState before = CopyState(m_road);
    bool is_bent = false;
    for (bool is_start : { true, false })
    {
        ProceduralPointPtr const& end = m_road->points[is_start ? 0 : m_road->getNumPoints() - 1];
        ProceduralObjectPtr main = end->joined_half_width > 0.f ? App::GetGameContext()->GetTerrain()->getProceduralManager()->findMainRoad(m_road, is_start) : ProceduralObjectPtr();
        if (!main)
            continue;

        ProceduralObjectPtr const& joined = main == m_road ? road : main;
        if (BendEnd(joined, road, is_start))
        {
            is_bent = true;
            if (!CanJoin(main, road, is_start, m_road))
                return false;
        }
    }
    return is_bent && !HasMoreTightCurves(road, before) && !this->IsTooSteep(road, GetSteepestSlope(m_road));
}

bool TerrainRoadBuilder::HasFork() const
{
    if (!m_road || m_is_rail_mode)
        return false;

    const std::vector<ProceduralManager::Junction> junctions = App::GetGameContext()->GetTerrain()->getProceduralManager()->findJunctions();
    return std::any_of(junctions.begin(), junctions.end(), [this](ProceduralManager::Junction const& junction)
    {
        return junction.road == m_road && junction.mouth->is_fork;
    });
}

bool TerrainRoadBuilder::CanBendForks() const
{
    return m_road && this->BendForks(MakeRoad(CopyState(m_road)));
}

void TerrainRoadBuilder::BendForks()
{
    this->EndStroke();
    if (!m_road)
        return;

    const RoadState before = CopyState(m_road);
    ProceduralObjectPtr bent = MakeRoad(before);
    if (this->BendForks(bent))
    {
        m_selected_piece = -1;
        SetState(m_road, CopyState(bent));
        this->UpdateBridges(m_road, { 0, m_road->getNumPoints() - 1 });
        this->Commit(m_road, before);
    }
}

/// The tarmac between the two roads
std::vector<TerrainRoadBuilder::Segment> TerrainRoadBuilder::GetMouthSegments(ProceduralMouth const& mouth)
{
    std::vector<Segment> segments;
    std::vector<Vector3> const& a = mouth.edges[0].points;
    std::vector<Vector3> const& b = mouth.edges[1].points;
    for (size_t i = 1; i < a.size(); i++)
    {
        const Vector3 start_side = (b[i - 1] - a[i - 1]) * 0.5f;
        const Vector3 end_side = (b[i] - a[i]) * 0.5f;
        segments.push_back({ a[i - 1] + start_side, a[i] + end_side, std::max(start_side.length(), end_side.length()), true, 0, start_side, end_side });
    }
    return segments;
}

void TerrainRoadBuilder::UpdatePreview(TerrainEditorInput const& input)
{
    m_preview = Preview();
    if (this->CanBranchOff(input))
    {
        const Settings shown_settings = settings;
        settings = this->GetNewRoadSettings();
        if (m_is_rail_mode)
            this->UpdateRailPreview(input);
        else
            this->UpdateBranchPreview(input);
        settings = shown_settings;
        return;
    }
    if (m_is_rail_mode)
    {
        this->UpdateRailPreview(input);
        return;
    }
    const bool is_on_terrain = input.cursor_valid && !this->IsMouseOnRoad();
    if (!m_is_building || !m_road || input.shift || (!is_on_terrain && !m_snap_target.road && !m_junction_target.main))
        return;

    if (m_snap_target.road == m_road)
    {
        ProceduralObjectPtr ring = MakeRoad(CopyState(m_road));
        this->CloseRing(ring, m_builds_at_front);
        const int last = ring->getNumPoints() - 1;
        this->UpdateBridges(ring, { 1, last });
        const std::vector<Segment> segments = GetSegments(ring);
        m_preview.segments = Pick(segments, m_builds_at_front ? PointRange{1, 2} : PointRange{last - 1, last});
        m_preview.snaps = true;
        m_preview.slope = GetSlopes(ring)[m_builds_at_front ? 1 : last];
        m_preview.is_too_steep = this->IsTooSteep(ring, GetSteepestSlope(m_road));
        m_preview.is_possible = !m_preview.is_too_steep && CountBlocks(ring) < MAX_BLOCKS;
        return;
    }

    // The points further away don't matter
    RoadState state = CopyState(m_road);
    const size_t count = state.points.size();
    if (count > 4 && m_junction_target.main != m_road)
    {
        if (m_builds_at_front)
            state.points.resize(4);
        else
            state.points.erase(state.points.begin(), state.points.end() - 4);
    }

    PointRange changed;
    int num_added = 1;
    if (m_snap_target.road)
    {
        const Joined joined = this->Join(state, m_builds_at_front, CopyState(m_snap_target.road), m_snap_target.point == 0, /*is_same_point:*/false);
        state = joined.state;
        changed = {joined.joint, joined.joint + 1};
        m_preview.snaps = true;
    }
    ProceduralObjectPtr road = MakeRoad(state);
    if (!m_snap_target.road)
    {
        const JunctionTarget target = m_junction_target;
        this->ExtendRoad(road, m_builds_at_front, target.main ? target.position : input.cursor + Vector3(0.f, ROAD_HEIGHT, 0.f), target.half_width);
        const bool is_start = m_builds_at_front && m_road->getNumPoints() > 0;
        if (target.main)
        {
            ProceduralObjectPtr const& main = (target.main == m_road) ? road : target.main;
            m_preview.junction_angle = GetJunctionAngle(main, road, is_start);
            if (narrow_junction == NarrowJunction::TURN_OFF) { num_added += BendEnd(main, road, is_start) ? 1 : 0; }
        }
        const int last = road->getNumPoints() - 1;
        changed = m_builds_at_front ? PointRange{0, 1 + num_added} : PointRange{last - num_added, last};
    }
    this->UpdateBridges(road, changed);
    m_preview.segments = Pick(GetSegments(road), changed);

    int old_tight_curves = CountTightCurves(m_road);
    if (m_snap_target.road) { old_tight_curves += CountTightCurves(m_snap_target.road); }
    float old_slope = GetSteepestSlope(m_road);
    if (m_snap_target.road) { old_slope = std::max(old_slope, GetSteepestSlope(m_snap_target.road)); }
    m_preview.slope = GetSlopes(road)[m_snap_target.road ? changed.last : (m_builds_at_front ? 1 : changed.last)];
    m_preview.is_too_steep = this->IsTooSteep(road, old_slope);
    m_preview.is_possible = CountTightCurves(road) <= old_tight_curves && !m_preview.is_too_steep
        && CountBlocks(m_road) < MAX_BLOCKS;
    if (m_junction_target.main)
    {
        m_preview.snaps = true;
        const bool is_start = m_builds_at_front && m_road->getNumPoints() > 0;
        m_preview.is_possible = m_preview.is_possible && CanJoin(m_junction_target.main, road, is_start, m_road);
        if (!m_preview.is_possible && !m_preview.is_too_steep) { m_preview.refusal = (num_added == 1 && m_preview.junction_angle < FORK_ANGLE) ? Refusal::NARROW_ANGLE : Refusal::NO_ROOM; }
        if (m_preview.is_possible) { this->ShowMouth(m_junction_target.main == m_road ? road : m_junction_target.main, road, is_start); }
    }
}

void TerrainRoadBuilder::ShowMouth(ProceduralObjectPtr const& main, ProceduralObjectPtr const& road, bool is_road_start)
{
    ProceduralMouth mouth;
    if (!ProceduralManager::ComputeMouth(main, road, is_road_start, mouth))
        return;

    const std::vector<Segment> surface = GetMouthSegments(mouth);
    m_preview.segments = CutSegments(m_preview.segments, is_road_start ? mouth.road_cut : 0.f, is_road_start ? 0.f : mouth.road_cut);
    m_preview.segments.insert(m_preview.segments.end(), surface.begin(), surface.end());
}

TerrainRoadBuilder::Settings TerrainRoadBuilder::GetNewRoadSettings() const
{
    if (!m_has_loaded_settings)
        return settings;

    Settings result = m_new_road_settings;
    if (m_is_rail_mode) // Never those of the selected track
    {
        result.curve_radius = settings.curve_radius;
        result.has_transitions = settings.has_transitions;
    }
    return result;
}

ProceduralObjectPtr TerrainRoadBuilder::MakeNewRoad() const
{
    ProceduralObjectPtr road(new ProceduralObject());
    road->collision_enabled = settings.collision;
    road->ramp_slope = settings.GetRampSlope();
    road->lane_transition = settings.lane_transition;
    road->fork_markings = settings.fork_markings;
    return road;
}

ProceduralObjectPtr TerrainRoadBuilder::MakeBranch(Vector3 const& cursor) const
{
    ProceduralObjectPtr road = this->MakeNewRoad();
    this->AddPoint(road, /*at_front:*/false, m_branch_start.position, m_branch_start.half_width);
    this->ExtendRoad(road, /*at_front:*/false, cursor + Vector3(0.f, ROAD_HEIGHT, 0.f));
    if (narrow_junction == NarrowJunction::TURN_OFF) { BendEnd(m_branch_start.main, road, /*is_road_start:*/true); }
    return road;
}

void TerrainRoadBuilder::UpdateBranchPreview(TerrainEditorInput const& input)
{
    m_branch_start = IsOnGround(settings.type) ? GetPlaceOnRoad(m_road, m_selected_place) : JunctionTarget();
    if (!m_branch_start.main) // On a bridge or at an end
        return;

    m_branch_start = SnapToJunction(m_branch_start, ProceduralObjectPtr(), /*is_road_start:*/true);
    ProceduralObjectPtr road = this->MakeBranch(input.cursor);
    const int last = road->getNumPoints() - 1;
    this->UpdateBridges(road, { 0, last });
    m_preview.junction_angle = GetJunctionAngle(m_road, road, /*is_road_start:*/true);
    m_preview.is_branch = m_preview.snaps = true;
    m_preview.segments = Pick(GetSegments(road), { 1, last });
    m_preview.slope = GetSteepestSlope(road);
    m_preview.is_too_steep = this->IsTooSteep(road, 0.f);
    m_preview.is_possible = !m_preview.is_too_steep && CountTightCurves(road) == 0 && CanJoin(m_road, road, /*is_road_start:*/true, ProceduralObjectPtr());
    if (!m_preview.is_possible && !m_preview.is_too_steep) { m_preview.refusal = (last == 1 && m_preview.junction_angle < FORK_ANGLE) ? Refusal::NARROW_ANGLE : Refusal::NO_ROOM; }
    if (m_preview.is_possible) { this->ShowMouth(m_road, road, /*is_road_start:*/true); }
}

/// One undo step
void TerrainRoadBuilder::BranchOff(Vector3 const& cursor)
{
    ProceduralObjectPtr main = m_road;
    this->FinishRoad();
    if (m_is_rail_mode)
    {
        const Turnout turnout = m_branch_turnout;
        m_history.BeginGroup();
        this->StartRailway(turnout.branch);
        const RoadState before = CopyState(m_road);
        this->ExtendRailway(m_road, m_builds_at_front, cursor + Vector3(0.f, RAIL_HEIGHT, 0.f));
        this->Commit(m_road, before);
        this->InsertTurnout(main, turnout); // Last, the ground there stays as the whole track left it
        m_history.EndGroup();
        return;
    }
    m_road = this->MakeBranch(cursor);
    m_is_building = true;
    m_applied_settings = settings;
    RoadState nothing = CopyState(m_road);
    nothing.points.clear();
    this->Commit(m_road, nothing);
}

void TerrainRoadBuilder::Update(TerrainEditorInput const& input, float dt)
{
    if (input.cursor_valid) { m_mouse_position = input.cursor; }
    this->UpdateHandles();
    if (m_drag_point >= 0)
    {
        m_preview = Preview();
        if (input.held)
        {
            this->Drag(input);
            return;
        }
        const bool is_click = !m_is_dragging;
        const int point = m_drag_point;
        this->EndStroke();
        if (is_click && IsEnd(m_road, point))
        {
            m_builds_at_front = (point == 0 && m_road->getNumPoints() > 1);
            m_is_building = true;
        }
        this->UpdateHandles();
    }
    if (input.finish && (m_is_building || m_selected_piece > 0))
    {
        this->FinishRoad();
        this->UpdateHandles();
    }

    this->UpdateHover(input);
    if (input.pressed)
    {
        this->UpdatePreview(input); // Is it possible?
        this->Press(input);
        this->UpdateHandles();
        this->UpdateHover(input);
    }
    this->UpdatePreview(input);
}

void TerrainRoadBuilder::Press(TerrainEditorInput const& input)
{
    const int old_selected_piece = m_selected_piece;
    const bool had_object = m_selected_object != nullptr;
    m_selected_piece = -1;
    m_selected_object = TerrainEditorObjectPtr();

    if (input.shift)
    {
        if (m_hovered_point.road)
        {
            this->DeletePoint(m_hovered_point.road, m_hovered_point.point);
        }
        return;
    }

    if (m_preview.is_branch)
    {
        if (m_preview.is_possible)
            this->BranchOff(input.cursor);
        else
            m_selected_piece = old_selected_piece;
        return;
    }
    if (!m_preview.is_possible || (m_is_rail_mode && this->PressRail(input, /*is_deselected:*/old_selected_piece != -1 || had_object)))
        return;

    if (m_snap_target.road)
    {
        const Handle target = m_snap_target;
        if (target.road == m_road)
        {
            const RoadState before = CopyState(m_road);
            this->CloseRing(m_road, m_builds_at_front);
            this->Commit(m_road, before);
        }
        else if (CanMerge(m_road, target.road))
        {
            this->Merge(CopyState(m_road), m_builds_at_front, target, /*is_same_point:*/false);
        }
        else // Then it ends there
        {
            const RoadState before = CopyState(m_road);
            this->AddPoint(m_road, m_builds_at_front, target.road->points[target.point]->position);
            this->Commit(m_road, before);
        }
        m_is_building = false;
    }
    else if (m_junction_target.main)
    {
        const RoadState before = CopyState(m_road);
        const bool is_start = m_builds_at_front && m_road->getNumPoints() > 0;
        this->ExtendRoad(m_road, m_builds_at_front, m_junction_target.position, m_junction_target.half_width);
        if (narrow_junction == NarrowJunction::TURN_OFF) { BendEnd(m_junction_target.main, m_road, is_start); }
        this->Commit(m_road, before);
        m_is_building = false;
    }
    else if (m_hovered_point.road)
    {
        if (m_hovered_point.road != m_road)
        {
            this->SelectRoad(m_hovered_point.road, m_hovered_point.point);
        }
        m_drag_point = m_hovered_point.point;
        m_drag_before = CopyState(m_road);
        m_drag_start = m_drag_target = m_road->points[m_drag_point]->position;
        m_is_dragging = m_is_drag_bent = false;
        m_is_end_dragged = IsEnd(m_road, m_drag_point);
    }
    else if (m_hovered_piece.road)
    {
        const Handle piece = m_hovered_piece;
        if (piece.road != m_road)
        {
            this->SelectRoad(piece.road, piece.point);
        }
        m_is_building = false;
        if (input.double_click)
            this->InsertPoint(piece, input.cursor);
        else
        {
            m_selected_piece = piece.point;
            m_selected_place = m_hovered_place;
        }
    }
    else if (m_is_building || old_selected_piece == -1) // Else the click only deselects
    {
        if (!m_is_building)
        {
            this->FinishRoad(); // The last one
            m_road = this->MakeNewRoad();
            m_builds_at_front = false;
            m_is_building = true;
            m_applied_settings = settings;
        }
        const RoadState before = CopyState(m_road);
        this->ExtendRoad(m_road, m_builds_at_front, input.cursor + Vector3(0.f, ROAD_HEIGHT, 0.f));
        this->Commit(m_road, before);
    }
}

void TerrainRoadBuilder::Drag(TerrainEditorInput const& input)
{
    m_is_dragging |= input.GetPixelDistance(m_drag_start) > END_PICK_PIXELS + DRAG_PIXELS;
    if (!m_is_dragging)
        return;

    // Connecting tracks needs curves, see `ExtendRailway()`
    m_snap_target = (m_is_end_dragged && !m_is_rail_mode) ? this->FindSnapTarget(input) : Handle();
    m_junction_target = (m_is_end_dragged && !m_snap_target.road) ? this->FindJunctionTarget(input) : JunctionTarget();
    if (!m_snap_target.road && !m_junction_target.main && !input.cursor_valid)
        return;

    Vector3 target = input.cursor + Vector3(0.f, this->GetHeightAboveGround(), 0.f);
    if (m_snap_target.road)
        target = m_snap_target.road->points[m_snap_target.point]->position;
    else if (m_junction_target.main)
        target = m_junction_target.position;
    if (m_snap_target.road ? m_road->points[m_drag_point]->position == target : m_drag_target.distance(target) <= DRAG_STEP)
        return;
    m_drag_target = target;

    const RoadState last_state = CopyState(m_road);
    const int last_point = m_drag_point;
    const bool was_bent = m_is_drag_bent;
    if (m_is_drag_bent)
    {
        if (m_drag_point > 0) { m_drag_point--; }
        m_road->points.erase(m_road->points.begin() + std::max(m_drag_point, 1));
        m_is_drag_bent = false;
    }
    const bool moves_ring = IsClosed(MakeRoad(m_drag_before));
    m_road->points[m_drag_point]->position = target;
    m_road->points[m_drag_point]->joined_half_width = m_junction_target.half_width;
    if (moves_ring && m_drag_point == 0)
    {
        m_road->points[m_road->getNumPoints() - 1]->position = target;
    }
    AlignPoints(m_road, m_drag_point);
    if (m_junction_target.main && narrow_junction == NarrowJunction::TURN_OFF)
    {
        m_is_drag_bent = BendEnd(m_junction_target.main, m_road, m_drag_point == 0);
        if (m_is_drag_bent && m_drag_point > 0) { m_drag_point++; }
    }
    if (!m_snap_target.road && !m_junction_target.main)
    {
        ProceduralPointPtr first = m_road->points.front();
        ProceduralPointPtr last = m_road->points.back();
        const bool is_ring_corner = moves_ring && m_drag_point == 0;
        this->LimitSlope(m_road, is_ring_corner ? std::vector<int>{0, m_road->getNumPoints() - 1} : std::vector<int>{m_drag_point});
        if (is_ring_corner)
        {
            first->position.y = last->position.y = (first->position.y + last->position.y) * 0.5f;
        }
    }

    bool is_possible = !HasMoreTightCurves(m_road, m_drag_before) && !this->IsTooSteep(m_road, GetSteepestSlope(MakeRoad(m_drag_before)));
    if (is_possible && m_snap_target.road && m_snap_target.road != m_road && CanMerge(m_road, m_snap_target.road))
    {
        const Joined joined = this->Join(CopyState(m_road), m_drag_point == 0 && m_road->getNumPoints() > 1,
            CopyState(m_snap_target.road), m_snap_target.point == 0, /*is_same_point:*/true);
        is_possible = CountTightCurves(MakeRoad(joined.state)) <= CountTightCurves(m_road) + CountTightCurves(m_snap_target.road);
    }
    if (is_possible && m_junction_target.main)
    {
        is_possible = CanJoin(m_junction_target.main, m_road, m_drag_point == 0, m_road);
    }
    if (!is_possible) // The point stays where there was room for the bend
    {
        SetState(m_road, last_state);
        m_drag_point = last_point;
        m_is_drag_bent = was_bent;
        m_snap_target = Handle();
        m_junction_target = JunctionTarget();
        return;
    }
    this->UpdateBridges(m_road, moves_ring ? PointRange{ 1, m_road->getNumPoints() - 1 } : PointRange{ m_drag_point - (m_is_drag_bent ? 2 : 1), m_drag_point + 2 });
    Refresh(m_road);
}

void TerrainRoadBuilder::EndStroke()
{
    if (m_drag_point < 0)
        return;

    const int point = m_drag_point;
    const Handle target = m_snap_target;
    const bool moved = m_road->getNumPoints() != static_cast<int>(m_drag_before.points.size())
        || m_road->points[point]->position != m_drag_before.points[point].position;
    m_is_drag_bent = false;
    m_drag_point = -1;
    m_is_dragging = false;
    m_snap_target = Handle();
    m_junction_target = JunctionTarget();
    if (!moved) // A mere click on a point is no change
        return;

    if (target.road && target.road != m_road && CanMerge(m_road, target.road))
        this->Merge(m_drag_before, point == 0 && m_road->getNumPoints() > 1, target, /*is_same_point:*/true);
    else
        this->Commit(m_road, m_drag_before);
    if (IsClosed(m_road))
    {
        m_is_building = false;
    }
}

void TerrainRoadBuilder::Deactivate()
{
    this->EndStroke();
    m_hovered_point = m_hovered_piece = m_snap_target = Handle();
    m_junction_target = JunctionTarget();
    m_track_end = TrackEnd();
    m_hovered_object = m_selected_object = TerrainEditorObjectPtr();
    m_preview = Preview();
}

bool TerrainRoadBuilder::IsActiveEnd(Handle const& handle) const
{
    return m_is_building && handle.road == m_road && handle.point == this->GetActivePoint();
}

/// `point`: the one that was clicked, its settings are shown
void TerrainRoadBuilder::SelectRoad(ProceduralObjectPtr road, int point)
{
    m_road = road;
    m_is_building = false;
    m_builds_at_front = false;
    m_selected_piece = -1;
    if (!m_has_loaded_settings)
    {
        m_new_road_settings = settings;
        m_has_loaded_settings = true;
    }

    // The first point has no piece leading to it
    ProceduralPointPtr source = road->points[Ogre::Math::Clamp(point, std::min(1, road->getNumPoints() - 1), road->getNumPoints() - 1)];
    settings.type = source->type;
    // Without any bridge the road doesn't say whether it should have pillars
    const bool can_have_pillars = !IsOnGround(source->type) || source->type == RoadType::ROAD_AUTOMATIC || source->bridge_height > 0.f;
    settings.pillars = can_have_pillars ? source->pillartype != 0 : m_new_road_settings.pillars;
    settings.pillars |= m_is_rail_mode; // Has no such option
    settings.auto_bridges = source->bridge_height > 0.f;
    if (settings.auto_bridges) { settings.bridge_height = source->bridge_height; }
    settings.collision = road->collision_enabled;
    settings.fork_markings = road->fork_markings;
    settings.lanes = source->lanes;
    settings.lane_transition = road->lane_transition;
    settings.has_ramps = road->ramp_slope > 0.f;
    if (settings.has_ramps) { settings.ramp_slope = road->ramp_slope; }
    if (source->width > 0.f) // May be left out for the automatic type
    {
        settings.width = source->width;
        settings.border_width = source->bwidth;
        settings.border_height = source->bheight;
    }
    if (source->curve_radius > 0.f && !m_is_rail_mode) // Else it's from a map; what is added to it becomes round
    {
        settings.curve_radius = source->curve_radius;
    }
    m_applied_settings = settings;
}

// ------------------------------------
// Changes

void TerrainRoadBuilder::ApplyType(ProceduralPoint& point) const
{
    point.type = settings.type;
    point.pillartype = !settings.pillars ? 0 : (settings.type == RoadType::ROAD_MONORAIL ? 2 : 1);
    point.bridge_height = settings.auto_bridges ? settings.bridge_height : 0.f;
}

void TerrainRoadBuilder::RoundCorner(ProceduralPoint& point) const
{
    point.joined_half_width = 0.f;
    if (point.curve_radius <= 0.f)
    {
        point.curve_radius = settings.curve_radius;
    }
}

int TerrainRoadBuilder::CountTightCurves(ProceduralObjectPtr const& road)
{
    if (road->smoothing_num_splits > 0)
        return 0;

    const std::vector<ProceduralCorner> corners = ProceduralManager::ComputeCorners(road);
    int count = 0;
    for (size_t i = 0; i < corners.size(); i++)
    {
        ProceduralPointPtr const& point = road->points[i];
        const float min_radius = IsRailway(point->type) ? point->curve_radius - 0.1f : point->width * 0.5f + point->bwidth - 0.01f;
        if (corners[i].turn != 0.f && corners[i].radius < min_radius) { count++; }
    }
    return count;
}

bool TerrainRoadBuilder::HasMoreTightCurves(ProceduralObjectPtr const& road, RoadState const& before)
{
    return CountTightCurves(road) > CountTightCurves(MakeRoad(before));
}

void TerrainRoadBuilder::AddPoint(ProceduralObjectPtr road, bool at_front, Vector3 const& position, float joined_half_width) const
{
    ProceduralPointPtr point(new ProceduralPoint());
    point->position = position;
    point->lanes = settings.lanes;
    point->width = settings.width;
    point->bwidth = settings.border_width;
    point->bheight = settings.border_height;
    point->curve_radius = settings.curve_radius;
    point->joined_half_width = joined_half_width;
    point->has_transitions = m_is_rail_mode && settings.has_transitions;
    this->ApplyType(*point.GetRef());
    if (at_front && road->getNumPoints() > 0)
    {
        this->ApplyType(*road->points[0].GetRef()); // The new piece leads to it
        this->RoundCorner(*road->points[0].GetRef());
        road->points.insert(road->points.begin(), point);
        AlignPoints(road, 0);
    }
    else
    {
        if (road->getNumPoints() > 1) // Else it's still an end, which may join another road
        {
            this->RoundCorner(*road->points.back().GetRef());
        }
        road->points.push_back(point);
        AlignPoints(road, road->getNumPoints() - 1);
    }
}

/// From the active end to the other one, both are the same corner then
void TerrainRoadBuilder::CloseRing(ProceduralObjectPtr road, bool at_front) const
{
    ProceduralPointPtr other_end = at_front ? road->points.back() : road->points.front();
    this->RoundCorner(*other_end.GetRef());
    this->AddPoint(road, at_front, other_end->position);
    ProceduralPointPtr added = at_front ? road->points.front() : road->points.back();
    added->lanes = other_end->lanes;
    added->width = other_end->width;
    added->bwidth = other_end->bwidth;
    added->bheight = other_end->bheight;
    added->curve_radius = other_end->curve_radius;
    this->LimitSlope(road, {at_front ? 1 : road->getNumPoints() - 2});
}

std::vector<float> TerrainRoadBuilder::GetSlopes(ProceduralObjectPtr const& road)
{
    std::vector<float> slopes(std::max(road->getNumPoints(), 1), 0.f);
    const std::vector<ProceduralBlock> blocks = ProceduralManager::ComputeBlocks(road);
    for (size_t i = 1; i < blocks.size(); i++)
    {
        const Vector3 path = blocks[i].position - blocks[i - 1].position;
        const float length = Ogre::Vector2(path.x, path.z).length();
        if (length > 0.05f)
        {
            slopes[blocks[i].point_index] = std::max(slopes[blocks[i].point_index], std::abs(path.y) / length);
        }
    }
    return slopes;
}

float TerrainRoadBuilder::GetSteepestSlope(ProceduralObjectPtr const& road)
{
    const std::vector<float> slopes = GetSlopes(road);
    return *std::max_element(slopes.begin(), slopes.end());
}

/// Pieces which were too steep before don't count
bool TerrainRoadBuilder::IsTooSteep(ProceduralObjectPtr const& road, float slope_before) const
{
    static const float TOLERANCE = 0.005f;
    return limit_slope && GetSteepestSlope(road) > std::max(max_slope, slope_before) + TOLERANCE;
}

void TerrainRoadBuilder::LimitSlope(ProceduralObjectPtr road, std::vector<int> const& movable_points) const
{
    const int count = road->getNumPoints();
    if (!limit_slope || count < 2)
        return;

    std::vector<bool> is_movable(count, false);
    for (int point : movable_points)
    {
        is_movable[point] = road->points[point]->joined_half_width <= 0.f;
    }

    // Bends make pieces shorter and junctions need level ends, so the possible difference in height depends on the shape
    for (int attempt = 0; attempt < 8; attempt++)
    {
        const std::vector<float> slopes = GetSlopes(road);
        std::vector<float> lengths(count, 0.f);
        const std::vector<ProceduralBlock> blocks = ProceduralManager::ComputeBlocks(road);
        for (size_t i = 1; i < blocks.size(); i++)
        {
            const Vector3 path = blocks[i].position - blocks[i - 1].position;
            lengths[blocks[i].point_index] += Ogre::Vector2(path.x, path.z).length();
        }

        bool is_done = true;
        std::vector<float> max_differences(count, 0.f);
        for (int i = 1; i < count; i++)
        {
            const float difference = std::abs(road->points[i]->position.y - road->points[i - 1]->position.y);
            const float average = difference / std::max(lengths[i], 0.1f);
            const float excess = (average > 0.001f) ? std::max(1.f, slopes[i] / average) : 1.f;
            max_differences[i] = max_slope * lengths[i] / excess;
            if (slopes[i] > max_slope * 1.005f && (is_movable[i] || is_movable[i - 1])) { is_done = false; }
        }
        if (is_done)
            return;

        for (int pass = 0; pass < 200; pass++)
        {
            float largest_change = 0.f;
            for (int i = 1; i < count; i++)
            {
                float& a = road->points[i - 1]->position.y;
                float& b = road->points[i]->position.y;
                const float excess = std::abs(b - a) - max_differences[i];
                if (excess <= 0.f || (!is_movable[i] && !is_movable[i - 1]))
                    continue;

                const float change = (b > a ? excess : -excess) / ((is_movable[i] && is_movable[i - 1]) ? 2.f : 1.f);
                if (is_movable[i - 1]) { a += change; }
                if (is_movable[i]) { b -= change; }
                largest_change = std::max(largest_change, std::abs(change));
            }
            if (largest_change < 0.001f)
                break;
        }
    }
}

void TerrainRoadBuilder::ExtendRoad(ProceduralObjectPtr road, bool at_front, Vector3 const& position, float joined_half_width) const
{
    this->AddPoint(road, at_front, position, joined_half_width);
    const int count = road->getNumPoints();
    const int added = at_front ? 0 : count - 1;
    this->LimitSlope(road, {added});
    if (count > 2)
    {
        this->LimitSlope(road, {added, at_front ? 1 : count - 2});
    }
}

void TerrainRoadBuilder::FlattenCurrentRoad()
{
    this->EndStroke();
    if (!m_road)
        return;

    const RoadState before = CopyState(m_road);
    const bool is_ring = IsClosed(m_road);
    std::vector<int> points;
    for (int i = 0; i < m_road->getNumPoints(); i++) { points.push_back(i); }
    for (int pass = 0; pass < (is_ring ? 20 : 1); pass++)
    {
        this->LimitSlope(m_road, points);
        if (is_ring) // Both ends are the same corner
        {
            float& first = m_road->points.front()->position.y;
            float& last = m_road->points.back()->position.y;
            first = last = (first + last) * 0.5f;
        }
    }
    this->Commit(m_road, before);
}

/// Between two points, on the centre line
void TerrainRoadBuilder::InsertPoint(Handle const& piece, Vector3 const& cursor)
{
    const RoadState before = CopyState(m_road);
    ProceduralPoint const& a = before.points[piece.point - 1];
    ProceduralPoint const& b = before.points[piece.point];

    float nearest = std::numeric_limits<float>::max();
    Vector3 position = (a.position + b.position) * 0.5f;
    for (Segment const& segment : GetPiece(m_road, piece.point))
    {
        const Vector3 path = segment.end - segment.start;
        const Vector3 flat(path.x, 0.f, path.z);
        const float t = Ogre::Math::Clamp((cursor - segment.start).dotProduct(flat) / std::max(flat.squaredLength(), 0.01f), 0.f, 1.f);
        const Vector3 candidate = segment.start + path * t;
        const float distance = Ogre::Vector2(candidate.x - cursor.x, candidate.z - cursor.z).length();
        if (distance < nearest)
        {
            nearest = distance;
            position = candidate;
        }
    }
    const float length = std::max(a.position.distance(b.position), 0.01f);
    const float progress = Ogre::Math::Clamp(a.position.distance(position) / length, 0.f, 1.f);

    ProceduralPointPtr point(new ProceduralPoint(b));
    point->position = position;
    point->width = Ogre::Math::lerp(a.width, b.width, progress);
    point->bwidth = Ogre::Math::lerp(a.bwidth, b.bwidth, progress);
    point->bheight = Ogre::Math::lerp(a.bheight, b.bheight, progress);
    if (a.lanes != b.lanes) // The road gets wider before the new point if there's room, else after it
    {
        ProceduralPoint const& two = (a.lanes == 2) ? a : b;
        ProceduralPoint const& four = (a.lanes == 2) ? b : a;
        ProceduralPoint const& same = (two.position.distance(position) >= m_road->lane_transition) ? four : two;
        point->lanes = same.lanes;
        point->width = same.width;
        point->bwidth = same.bwidth;
        point->bheight = same.bheight;
    }
    point->comments.clear();
    this->RoundCorner(*point.GetRef());
    m_road->points.insert(m_road->points.begin() + piece.point, point);
    AlignPoints(m_road, piece.point);
    if (HasMoreTightCurves(m_road, before)) // In the middle of a bend
    {
        SetState(m_road, before);
        return;
    }
    this->Commit(m_road, before);
}

void TerrainRoadBuilder::DeletePoint(ProceduralObjectPtr road, int point)
{
    const RoadState before = CopyState(road);
    if (IsClosed(road) && (point == 0 || road->getNumPoints() == 4)) // Open afterwards
    {
        road->deletePoint(road->getNumPoints() - 1); // The same place
    }
    road->deletePoint(point);
    AlignPoints(road, point);
    this->Commit(road, before);
    if (m_road && m_road->getNumPoints() == 0)
    {
        this->FinishRoad();
    }
}

void TerrainRoadBuilder::DeleteEndPoint()
{
    this->EndStroke();
    m_selected_piece = -1;
    if (m_road && m_road->getNumPoints() > 0)
    {
        this->DeletePoint(m_road, this->GetActivePoint());
    }
}

void TerrainRoadBuilder::DeleteSelectedPiece()
{
    this->EndStroke();
    if (m_selected_object)
    {
        this->DeleteKitPiece(m_selected_object);
        return;
    }
    if (!m_road || m_selected_piece < 1 || m_selected_piece >= m_road->getNumPoints())
        return;

    const int piece = m_selected_piece;
    const RoadState before = CopyState(m_road);
    RoadState front = before, back = before;
    front.points.assign(before.points.begin(), before.points.begin() + piece);
    back.points.assign(before.points.begin() + piece, before.points.end());
    if (IsClosed(m_road)) // Then it's still in one piece
    {
        back.points.insert(back.points.end(), front.points.begin() + 1, front.points.end());
        front.points.clear();
    }
    if (front.points.size() < 2) { front.points.clear(); }
    if (back.points.size() < 2) { back.points.clear(); }

    m_history.BeginGroup();
    std::vector<RoadPart> parts;
    if (!front.points.empty() && !back.points.empty())
    {
        ProceduralObjectPtr second = MakeRoad(back);
        second->custom_material = m_road->custom_material;
        second->custom_groundmodel = m_road->custom_groundmodel;
        second->level_crossings = m_road->level_crossings;
        second->fork_markings = m_road->fork_markings;
        second->ramps = {};
        AlignPoints(second, 0);
        RoadState nothing = back;
        nothing.points.clear();
        this->PushChange(second, nothing);
        parts.push_back({second, {0, 1}});
        SetState(m_road, front);
        AlignPoints(m_road, piece - 1);
        parts.push_back({m_road, {piece - 1, piece - 1}});
    }
    else
    {
        SetState(m_road, front.points.empty() ? back : front);
        const int last = m_road->getNumPoints() - 1;
        AlignPoints(m_road, 0);
        AlignPoints(m_road, last);
        parts.push_back({m_road, {0, 1}});
        parts.push_back({m_road, {last, last}});
    }
    this->PushChange(m_road, before);
    std::vector<Segment> old_segments = Pick(GetSegments(MakeRoad(before)), {piece - 1, piece + 1});
    RoadState nothing = before;
    nothing.points.clear();
    std::vector<ChangedRoad> changed = {{m_road, before}};
    if (parts.front().road != m_road) { changed.push_back({parts.front().road, nothing}); }
    this->MoveJoinedRoads(changed, parts, old_segments);
    for (ChangedRoad const& road : changed) { this->PushBridges(road.road, { 0, -1 }); } // The new ends get ramps
    this->PrepareGround(parts, old_segments);
    m_history.EndGroup();
    RefreshAll(parts);

    m_selected_piece = -1;
    m_is_building = false;
    if (m_road->getNumPoints() == 0)
    {
        this->FinishRoad();
    }
}

void TerrainRoadBuilder::DeletePieces(std::vector<Handle> pieces)
{
    const bool was_rail_mode = m_is_rail_mode;
    m_history.BeginGroup();
    while (!pieces.empty())
    {
        const ProceduralObjectPtr road = pieces.front().road;
        std::vector<int> points;
        for (Handle const& piece : pieces)
        {
            if (piece.road == road && piece.point > 0 && piece.point < road->getNumPoints()) { points.push_back(piece.point); }
        }
        pieces.erase(std::remove_if(pieces.begin(), pieces.end(), [&road](Handle const& piece) { return piece.road == road; }), pieces.end());
        if (points.empty())
            continue;

        this->SetRailMode(ProceduralManager::IsRailway(road)); // Each has its own settings
        this->FinishRoad();
        this->SelectRoad(road, points.front());
        if (static_cast<int>(points.size()) == road->getNumPoints() - 1)
        {
            this->DeleteRoad();
            continue;
        }

        // From the end: what is before a deleted piece stays in this road, with the same numbers
        std::sort(points.begin(), points.end(), std::greater<int>());
        const int old_count = road->getNumPoints();
        const bool was_ring = IsClosed(road);
        for (size_t i = 0; i < points.size() && road->getNumPoints() > 1; i++)
        {
            // A ring begins behind its first deleted piece afterwards
            m_selected_piece = (was_ring && i > 0) ? old_count - points[0] + points[i] - 1 : points[i];
            this->DeleteSelectedPiece();
        }
        this->FinishRoad();
    }
    m_history.EndGroup();
    this->SetRailMode(was_rail_mode);
}

void TerrainRoadBuilder::DeleteRoad()
{
    this->EndStroke();
    if (!m_road)
        return;

    const RoadState before = CopyState(m_road);
    m_road->points.clear();
    this->Commit(m_road, before);
    this->FinishRoad();
}

void TerrainRoadBuilder::FinishRoad()
{
    this->EndStroke();
    settings = this->GetNewRoadSettings();
    m_has_loaded_settings = false;
    m_road = ProceduralObjectPtr();
    m_start = TrackEnd();
    m_is_building = false;
    m_builds_at_front = false;
    m_selected_piece = -1;
    m_selected_object = TerrainEditorObjectPtr();
}

void TerrainRoadBuilder::SetLanes(int lanes)
{
    settings.lanes = lanes;
    settings.width = (lanes == 4) ? RoadLanes::WIDTH_OF_FOUR : RoadLanes::WIDTH_OF_TWO;
}

bool TerrainRoadBuilder::HasLaneTransition() const
{
    return m_road && std::any_of(m_road->points.begin(), m_road->points.end(), [this](ProceduralPointPtr const& point) { return point->lanes != m_road->points[0]->lanes; });
}

void TerrainRoadBuilder::ApplySettings()
{
    this->EndStroke();
    if (!m_road)
        return;

    const Settings old_settings = m_applied_settings;
    m_applied_settings = settings;
    const bool is_new_radius = settings.curve_radius != old_settings.curve_radius && !m_is_rail_mode;

    const RoadState before = CopyState(m_road);
    const bool had_sharp_bends = this->HasSharpBends();
    m_road->collision_enabled = settings.collision;
    m_road->fork_markings = settings.fork_markings;
    const bool has_new_transition = m_road->lane_transition != settings.lane_transition && this->HasLaneTransition();
    m_road->lane_transition = settings.lane_transition;
    const bool has_new_lanes = settings.lanes != old_settings.lanes;
    const bool has_new_ramps = std::abs(m_road->ramp_slope - settings.GetRampSlope()) > 0.0005f;
    if (has_new_ramps)
    {
        m_road->ramp_slope = settings.GetRampSlope();
        m_road->ramps = {};
    }
    if (is_new_radius)
    {
        m_road->smoothing_num_splits = 0; // The curves replace it
    }
    for (ProceduralPointPtr& point : m_road->points)
    {
        if (settings.type != old_settings.type || settings.pillars != old_settings.pillars
            || settings.auto_bridges != old_settings.auto_bridges || settings.bridge_height != old_settings.bridge_height)
        {
            this->ApplyType(*point.GetRef());
        }
        // Where a road has both, the width is that of the kind which is shown
        if (has_new_lanes || (settings.width != old_settings.width && point->lanes == settings.lanes) || point->width <= 0.f)
        {
            if (has_new_lanes) { point->lanes = settings.lanes; }
            point->width = settings.width;
            point->bwidth = settings.border_width;
            point->bheight = settings.border_height;
        }
        if (is_new_radius)
        {
            point->curve_radius = settings.curve_radius;
        }
    }
    if (!had_sharp_bends && HasMoreTightCurves(m_road, before)) // As far as there is room
    {
        SetState(m_road, before);
        settings = m_applied_settings = old_settings;
        return;
    }
    this->Commit(m_road, before, (has_new_ramps || has_new_transition) ? PointRange{ 0, m_road->getNumPoints() - 1 } : PointRange{ 0, -1 });
}

bool TerrainRoadBuilder::HasSharpBends() const
{
    return m_road && m_road->getNumPoints() > 2 && (m_road->smoothing_num_splits > 0
        || std::any_of(m_road->points.begin(), m_road->points.end(), [](ProceduralPointPtr const& point) { return point->curve_radius <= 0.f; }));
}

void TerrainRoadBuilder::RoundCurrentRoad()
{
    this->EndStroke();
    if (!m_road)
        return;

    const RoadState before = CopyState(m_road);
    m_road->smoothing_num_splits = 0;
    for (ProceduralPointPtr& point : m_road->points)
    {
        point->curve_radius = settings.curve_radius;
    }
    this->Commit(m_road, before);
}

/// Only roads whose look and shape is the same all along
bool TerrainRoadBuilder::CanMerge(ProceduralObjectPtr const& a, ProceduralObjectPtr const& b)
{
    return a->custom_material == b->custom_material
        && a->custom_groundmodel == b->custom_groundmodel
        && a->collision_enabled == b->collision_enabled
        && a->smoothing_num_splits == b->smoothing_num_splits
        && CountBlocks(a) + CountBlocks(b) < MAX_BLOCKS;
}

TerrainRoadBuilder::Joined TerrainRoadBuilder::Join(RoadState const& road, bool at_front, RoadState const& other, bool other_at_front, bool is_same_point) const
{
    // Both in the same direction; `road` keeps its own
    const RoadState turned = (at_front == other_at_front) ? Reverse(other) : other;
    RoadState const& first = at_front ? turned : road;
    RoadState const& second = at_front ? road : turned;

    Joined joined;
    joined.state = first;
    joined.state.ramp_slope = road.ramp_slope;
    joined.state.fork_markings = road.fork_markings;
    joined.state.lane_transition = road.lane_transition;
    joined.state.ramps = { first.ramps[0], second.ramps[1] };
    joined.joint = static_cast<int>(first.points.size()) - 1;
    if (is_same_point && first.points.back().lanes > second.points.front().lanes) // It gets wider behind the point with two lanes
    {
        ProceduralPoint& joint = joined.state.points[joined.joint];
        joint.lanes = second.points.front().lanes;
        joint.width = second.points.front().width;
        joint.bwidth = second.points.front().bwidth;
        joint.bheight = second.points.front().bheight;
    }
    joined.state.points.insert(joined.state.points.end(), second.points.begin() + (is_same_point ? 1 : 0), second.points.end());
    this->RoundCorner(joined.state.points[joined.joint]);
    if (!is_same_point)
    {
        this->ApplyType(joined.state.points[joined.joint + 1]); // The new piece leads to it
        this->RoundCorner(joined.state.points[joined.joint + 1]);
    }
    return joined;
}

void TerrainRoadBuilder::Merge(RoadState const& before, bool at_front, Handle const& other_end, bool is_same_point)
{
    ProceduralObjectPtr other = other_end.road;
    const RoadState other_before = CopyState(other);
    const Joined joined = this->Join(CopyState(m_road), at_front, other_before, other_end.point == 0, is_same_point);

    m_history.BeginGroup();
    SetState(m_road, joined.state);
    AlignPoints(m_road, joined.joint);
    if (!is_same_point)
    {
        AlignPoints(m_road, joined.joint + 1);
    }
    other->points.clear();
    ClearBridges(m_road, { joined.joint - 1, joined.joint + 3 });
    this->PushChange(m_road, before);
    this->PushChange(other, other_before);

    // The rest of both roads stays as it is
    const int old_count = static_cast<int>(before.points.size());
    const PointRange old_range = at_front ? PointRange{0, 2} : PointRange{old_count - 2, old_count};
    std::vector<RoadPart> parts = {{m_road, {joined.joint - 1, joined.joint + 3}}, {other, {0, -1}}};
    std::vector<Segment> old_segments = Pick(GetSegments(MakeRoad(before)), old_range);
    this->MoveJoinedRoads({{m_road, before}, {other, other_before}}, parts, old_segments);
    this->PushBridges(m_road, { joined.joint - 1, joined.joint + 3 });
    this->PrepareGround(parts, old_segments);
    m_history.EndGroup();
    RefreshAll(parts);
}

void TerrainRoadBuilder::PushChange(ProceduralObjectPtr road, RoadState const& before)
{
    if (std::find(m_edited_roads.begin(), m_edited_roads.end(), road) == m_edited_roads.end())
    {
        m_edited_roads.push_back(road);
    }
    m_history.Push(std::make_unique<RoadCommand>(*this, road, before, CopyState(road)));
}

void TerrainRoadBuilder::PushBridges(ProceduralObjectPtr road, PointRange range)
{
    const RoadState before = CopyState(road);
    this->UpdateBridges(road, range);
    if (GetChangedBridges(road, before).last > 0 || HasOtherRamps(road, before)) { this->PushChange(road, before); }
}

void TerrainRoadBuilder::Commit(ProceduralObjectPtr road, RoadState const& before, PointRange extra, bool keeps_steep_ground)
{
    AttachEnds(road, before);
    const RoadState after = CopyState(road);

    // Which points differ? The road may be a long one of the map, the rest of it stays as its author made it.
    const int old_count = static_cast<int>(before.points.size());
    const int new_count = static_cast<int>(after.points.size());
    int same_front = 0, same_back = 0;
    if (before.smoothing == after.smoothing)
    {
        auto is_same = [](ProceduralPoint const& a, ProceduralPoint const& b)
        {
            return a.position == b.position && a.type == b.type && a.lanes == b.lanes && a.width == b.width && a.bwidth == b.bwidth
                && a.curve_radius == b.curve_radius && a.bridge_height == b.bridge_height && a.joined_half_width == b.joined_half_width;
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
    ClearBridges(road, get_range(new_count)); // Else the roads which join it could lose it
    m_history.BeginGroup();
    this->PushChange(road, before);
    std::vector<RoadPart> parts = {{road, get_range(new_count)}};
    std::vector<Segment> old_segments = Pick(GetSegments(MakeRoad(before)), get_range(old_count));
    this->MoveJoinedRoads({{road, before}}, parts, old_segments);
    this->PushBridges(road, get_range(new_count));
    this->PrepareGround(parts, old_segments, keeps_steep_ground);
    if (is_changed && old_count > 1 && ProceduralManager::IsRailway(road) && move_trains)
    {
        const ProceduralObjectPtr old_road = MakeRoad(before);
        move_trains({ ProceduralManager::GetRailTrack(old_road) }, [&](Vector3 const& place) { return FollowRoad(old_road, road, place); });
    }
    m_history.EndGroup();
    RefreshAll(parts); // Last, because their shape depends on the ground
}

void TerrainRoadBuilder::RefreshAll(std::vector<RoadPart> const& parts)
{
    std::vector<ProceduralObjectPtr> done;
    for (RoadPart const& part : parts)
    {
        if (std::find(done.begin(), done.end(), part.road) == done.end())
        {
            Refresh(part.road);
            done.push_back(part.road);
        }
    }
}

void TerrainRoadBuilder::AttachEnds(ProceduralObjectPtr road, RoadState const& before)
{
    ProceduralObjectPtr old_road = MakeRoad(before);
    ProceduralManagerPtr manager = App::GetGameContext()->GetTerrain()->getProceduralManager();
    for (bool is_start : {true, false})
    {
        if (road->getNumPoints() == 0)
            return;

        const int point = is_start ? 0 : road->getNumPoints() - 1;
        ProceduralPointPtr end = road->points[point];
        if (end->joined_half_width <= 0.f)
            continue;

        // If it joins itself and was moved elsewhere, the end moves along
        const int end_piece = GetEndPiece(road, is_start);
        const int old_end_piece = GetEndPiece(old_road, is_start);
        if (old_road->getNumPoints() > 2 && (is_start ? old_road->points.front() : old_road->points.back())->position == end->position
            && ProceduralJunction::FindNearest(ProceduralJunction::OtherPieces(ProceduralManager::ComputeBlocks(old_road), is_start).blocks, end->position).distance < 0.05f)
        {
            const Vector3 position = FollowRoad(old_road, road, end->position, old_end_piece);
            const JunctionTarget place = GetPlaceOnRoad(road, position, end_piece);
            if (place.main) { end->position = place.position; }
        }

        ProceduralObjectPtr main = manager->findMainRoad(road, is_start);
        const JunctionTarget target = main ? GetPlaceOnRoad(main, end->position, main == road ? end_piece : -1) : JunctionTarget();
        end->joined_half_width = target.half_width;
        if (target.main)
        {
            end->position = target.position;
            AlignPoints(road, point);
            if (!CanJoin(main, road, is_start, road)) { end->joined_half_width = 0.f; }
        }
    }
}

Vector3 TerrainRoadBuilder::FollowRoad(ProceduralObjectPtr const& before, ProceduralObjectPtr const& after, Vector3 const& position, int ignored_piece)
{
    if (before->getNumPoints() != after->getNumPoints())
        return position;

    auto get_piece = [](std::vector<ProceduralBlock> const& blocks, int piece)
    {
        std::vector<ProceduralBlock> picked;
        for (size_t i = 1; i < blocks.size(); i++)
        {
            if (blocks[i].point_index != piece)
                continue;
            if (picked.empty()) { picked.push_back(blocks[i - 1]); }
            picked.push_back(blocks[i]);
        }
        return picked;
    };
    const std::vector<ProceduralBlock> old_blocks = ProceduralManager::ComputeBlocks(before);
    const std::vector<ProceduralBlock> new_blocks = ProceduralManager::ComputeBlocks(after);
    float nearest_distance = std::numeric_limits<float>::max();
    Vector3 new_position = position;
    for (int piece = 1; piece < before->getNumPoints(); piece++)
    {
        const std::vector<ProceduralBlock> old_piece = get_piece(old_blocks, piece);
        std::vector<ProceduralBlock> new_piece = get_piece(new_blocks, piece);
        const ProceduralJunction::Nearest nearest = ProceduralJunction::FindNearest(old_piece, position);
        if (piece == ignored_piece || new_piece.empty() || nearest.distance >= nearest_distance)
            continue;

        nearest_distance = nearest.distance;
        const float progress = nearest.along / std::max(ProceduralJunction::GetLength(old_piece), 0.01f);
        const int index = ProceduralJunction::InsertBlocks(new_piece, { progress * ProceduralJunction::GetLength(new_piece) })[0];
        new_position = new_piece[index].position;
    }
    return new_position;
}

void TerrainRoadBuilder::MoveJoinedRoads(std::vector<ChangedRoad> const& changed, std::vector<RoadPart>& parts, std::vector<Segment>& old_segments, int depth)
{
    static const int MAX_DEPTH = 3; // Two roads may join each other
    static const float TOLERANCE = 0.3f;

    if (depth == MAX_DEPTH)
        return;

    std::vector<std::vector<ProceduralBlock>> old_blocks;
    for (ChangedRoad const& road : changed)
    {
        old_blocks.push_back(ProceduralManager::ComputeBlocks(MakeRoad(road.before)));
    }

    std::vector<ChangedRoad> moved;
    for (ProceduralObjectPtr const& road : this->GetRoads())
    {
        const RoadState before = CopyState(road);
        for (bool is_start : {true, false})
        {
            const int point = is_start ? 0 : road->getNumPoints() - 1;
            if (road->getNumPoints() < 2 || road->points[point]->joined_half_width <= 0.f)
                continue;

            const Vector3 position = road->points[point]->position;
            int main = -1;
            ProceduralJunction::Nearest old_place;
            for (size_t i = 0; i < changed.size(); i++)
            {
                const ProceduralJunction::Nearest nearest = ProceduralJunction::FindNearest(old_blocks[i], position);
                if (changed[i].road != road && nearest.distance < TOLERANCE && nearest.distance < old_place.distance
                    && ProceduralJunction::IsBetweenEnds(old_blocks[i], nearest.along)
                    && std::abs(nearest.position.y - position.y) < ROAD_HEIGHT)
                {
                    main = static_cast<int>(i);
                    old_place = nearest;
                }
            }
            if (main == -1)
                continue;

            const Vector3 new_position = FollowRoad(MakeRoad(changed[main].before), changed[main].road, position);
            JunctionTarget target;
            float nearest_distance = std::numeric_limits<float>::max();
            for (ChangedRoad const& candidate : changed)
            {
                const JunctionTarget place = GetPlaceOnRoad(candidate.road, new_position, candidate.road == road ? GetEndPiece(road, is_start) : -1);
                const float distance = place.position.distance(new_position);
                if (place.main && distance < nearest_distance)
                {
                    nearest_distance = distance;
                    target = place;
                }
            }
            road->points[point]->joined_half_width = target.half_width; // 0 if there's no road any more
            if (target.main)
            {
                road->points[point]->position = target.position;
                AlignPoints(road, point);
                if (!CanJoin(target.main, road, is_start, road)) { road->points[point]->joined_half_width = 0.f; }
            }
            ProceduralPoint const& old_point = before.points[point];
            if (old_point.position == road->points[point]->position && old_point.joined_half_width == road->points[point]->joined_half_width)
                continue;

            const PointRange range = is_start ? PointRange{0, 2} : PointRange{point - 1, point};
            const std::vector<Segment> old_part = Pick(GetSegments(MakeRoad(before)), range);
            old_segments.insert(old_segments.end(), old_part.begin(), old_part.end());
            parts.push_back({road, range});
            if (moved.empty() || moved.back().road != road) { moved.push_back({road, before}); }
        }
    }
    for (ChangedRoad const& road : moved)
    {
        const int last = road.road->getNumPoints() - 1;
        ClearBridges(road.road, { 1, 2 });
        ClearBridges(road.road, { last - 1, last });
        this->PushChange(road.road, road.before);
    }
    if (!moved.empty())
    {
        this->MoveJoinedRoads(moved, parts, old_segments, depth + 1);
    }
    for (ChangedRoad const& road : moved)
    {
        const int last = road.road->getNumPoints() - 1;
        this->PushBridges(road.road, { 1, 2 });
        this->PushBridges(road.road, { last - 1, last });
    }
}

void TerrainRoadBuilder::PrepareGround(std::vector<RoadPart> const& changed, std::vector<Segment> const& old_segments, bool keeps_steep_ground)
{
    const Vector3 depth(0.f, BED_DEPTH, 0.f), rail_depth(0.f, RAIL_BED_DEPTH, 0.f);
    auto add_beds = [&depth, &rail_depth](std::vector<Segment> const& segments, std::vector<TerrainSculptor::RoadBed>& beds, bool has_slopes, int rank,
        bool with_bridges = true, int road_index = -1)
    {
        for (Segment const& s : segments)
        {
            Vector3 const& bed_depth = s.is_railway ? rail_depth : depth;
            // At the end of a ramp the ground stays as it was
            const Vector3 ramp_depth = bed_depth + Vector3(0.f, RAMP_END_DEPTH, 0.f);
            const Vector3 start = s.start - bed_depth + ramp_depth * s.ramp_start, end = s.end - bed_depth + ramp_depth * s.ramp_end;
            if (s.is_on_ground || with_bridges) { beds.push_back({ start, end, s.half_width, has_slopes, rank, !s.is_on_ground, s.is_automatic_bridge, road_index }); }
        }
    };
    auto contains = [](std::vector<ProceduralObjectPtr> const& roads, ProceduralObjectPtr const& road)
    {
        return std::find(roads.begin(), roads.end(), road) != roads.end();
    };

    // Junctions are found between listed roads
    ProceduralManagerPtr manager = App::GetGameContext()->GetTerrain()->getProceduralManager();
    std::vector<ProceduralObjectPtr> listed_roads = this->GetRoads();
    std::vector<ProceduralObjectPtr> changed_roads;
    for (RoadPart const& part : changed)
    {
        if (part.road->getNumPoints() > 1 && !contains(listed_roads, part.road))
        {
            manager->addObject(part.road);
            listed_roads.push_back(part.road);
        }
        if (!contains(changed_roads, part.road)) { changed_roads.push_back(part.road); }
    }
    const std::vector<ProceduralManager::Junction> junctions = manager->findJunctions();

    std::vector<TerrainSculptor::RoadBed> beds, old_beds, area, others;
    add_beds(old_segments, area, false, 0);
    for (RoadPart const& part : changed)
    {
        const std::vector<Segment> changed_segments = Pick(GetSegments(part.road), part.range);
        m_tree_painter.DeleteTreesOnRoad(changed_segments);
        add_beds(changed_segments, area, false, 0);
    }

    // Roads which meet the changed ones are fitted together with them
    std::vector<ProceduralObjectPtr> group = changed_roads;
    std::vector<ProceduralManager::Junction> group_junctions;
    for (ProceduralManager::Junction const& junction : junctions)
    {
        if (!contains(changed_roads, junction.main) && !contains(changed_roads, junction.road))
            continue;

        group_junctions.push_back(junction);
        if (!contains(group, junction.main)) { group.push_back(junction.main); }
        if (!contains(group, junction.road)) { group.push_back(junction.road); }
        m_tree_painter.DeleteTreesOnRoad(GetMouthSegments(*junction.mouth));
    }
    if (!fit_ground)
        return;

    // The main road decides about the height, then the mouth, then the side road
    std::map<ProceduralObject*, int> ranks;
    for (size_t pass = 0; pass < 3; pass++)
    {
        for (ProceduralManager::Junction const& junction : group_junctions)
        {
            if (junction.road == junction.main)
                continue;

            int& rank = ranks[junction.road.GetRef()];
            rank = std::max(rank, ranks[junction.main.GetRef()] + 2);
        }
    }
    for (size_t i = 0; i < group.size(); i++)
    {
        ProceduralObjectPtr const& road = group[i];
        const int road_index = static_cast<int>(i);
        float start = 0.f, end = 0.f;
        for (ProceduralManager::Junction const& junction : junctions)
        {
            if (junction.road == road) { (junction.is_road_start ? start : end) = junction.mouth->road_cut; }
        }
        const std::vector<Segment> segments = CutSegments(GetSegments(road), start, end);
        const int rank = ranks[road.GetRef()];
        int first_piece = 1, last_piece = road->getNumPoints() - 1;
        for (ProceduralManager::Junction const& junction : junctions)
        {
            if (junction.road == road && junction.main == road) // Joins itself: that end counts as a side road
            {
                const int piece = GetEndPiece(road, junction.is_road_start);
                add_beds(Pick(segments, {piece, piece}), beds, false, rank + 2, /*with_bridges:*/true, road_index);
                if (junction.is_road_start) { first_piece++; } else { last_piece--; }
            }
        }
        add_beds(Pick(segments, {first_piece, last_piece}), beds, false, rank, /*with_bridges:*/true, road_index);

        // Before the change; the other pieces were the same
        std::vector<Segment> old_road = GetSegments(road);
        for (RoadPart const& part : changed)
        {
            if (part.road != road)
                continue;
            old_road.erase(std::remove_if(old_road.begin(), old_road.end(),
                [&part](Segment const& s) { return s.point_index >= part.range.first && s.point_index <= part.range.last; }), old_road.end());
        }
        if (road == changed.front().road) { old_road.insert(old_road.end(), old_segments.begin(), old_segments.end()); }
        if (keeps_steep_ground) { add_beds(old_road, old_beds, false, 0, /*with_bridges:*/true, road_index); }
    }
    for (ProceduralManager::Junction const& junction : group_junctions)
    {
        ProceduralMouth const& mouth = *junction.mouth;
        const int rank = ranks[junction.road.GetRef()] + (junction.road == junction.main ? 1 : -1);
        const float half_width = junction.road->points[junction.is_road_start ? 0 : junction.road->getNumPoints() - 1]->bwidth + 0.5f;
        for (std::array<int, 3> const& triangle : mouth.triangles)
        {
            for (int i = 0; i < 3; i++)
            {
                beds.push_back({ mouth.outline[triangle[i]] - depth, mouth.outline[triangle[(i + 1) % 3]] - depth, half_width, false, rank });
            }
        }
        for (size_t i = 0; i < mouth.edges[0].points.size(); i++)
        {
            area.push_back({ mouth.edges[0].points[i] - depth, mouth.edges[1].points[i] - depth, half_width, false, rank });
        }
    }
    for (ProceduralObjectPtr const& road : listed_roads)
    {
        if (!contains(group, road)) { add_beds(GetSegments(road), others, contains(m_fitted_roads, road), 0, /*with_bridges:*/false); }
    }
    TerrainObjectManager* objects = App::GetGameContext()->GetTerrain()->getObjectManager();
    for (TerrainEditorObjectPtr const& object : objects->GetEditorObjects())
    {
        if (GetRailPieces().count(object->name) == 0)
            continue;

        for (RailTrack const& track : MakeRailTracks(object->name, object->position, TerrainObjectManager::CalcObjectOrientation(object->rotation, /*mode_standard:*/true)))
        {
            for (size_t i = 1; i < track.size(); i++)
            {
                others.push_back({ track[i - 1] - rail_depth, track[i] - rail_depth, settings.RAIL_HALF_WIDTH, /*has_slopes:*/true });
            }
        }
    }
    for (ProceduralObjectPtr const& road : changed_roads)
    {
        if (!contains(m_fitted_roads, road)) { m_fitted_roads.push_back(road); }
    }
    const TerrainSculptor::FittedGround old_ground = m_fitted_ground;
    m_sculptor.FitToRoad(beds, old_beds, area, others, m_fitted_ground);
    m_history.Push(std::make_unique<FittedGroundCommand>(m_fitted_ground, old_ground));
}

void TerrainRoadBuilder::FitCurrentRoad()
{
    this->EndStroke();
    if (m_road && m_road->getNumPoints() > 1)
    {
        this->Commit(m_road, CopyState(m_road), {0, m_road->getNumPoints() - 1}, /*keeps_steep_ground:*/false);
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
            if (!segment.is_on_ground && road->points[segment.point_index]->bridges.empty())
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
            if (point->joined_half_width <= 0.f && IsOnGround(point->type) && !IsRailway(point->type)) // Railways stay smooth
            {
                point->position.y += get_change(point->position.x, point->position.z);
            }
        }
        this->Commit(road, before, touched);
    }
}

// ------------------------------------
// Railways

static const Ogre::Vector2 GetPlan(Vector3 const& v) { return Ogre::Vector2(v.x, v.z); }

TerrainRoadBuilder::RailLimits TerrainRoadBuilder::GetRailLimits(RailClass rail_class)
{
    // The slopes of the German rules (EBO). Their radii (300 and 180 m) need more room than maps have: the sharpest one is that of the rail kit
    switch (rail_class)
    {
    case RailClass::MAIN:   return { 150.f, 0.0125f };
    case RailClass::BRANCH: return { 100.f, 0.04f };
    default:                return { 75.f, 0.04f };
    }
}

void TerrainRoadBuilder::SetRailClass(RailClass rail_class)
{
    m_rail_class = rail_class;
    settings.curve_radius = GetRailLimits(rail_class).min_radius;
    max_slope = GetRailLimits(rail_class).max_slope;
}

void TerrainRoadBuilder::SetRailMode(bool is_rail_mode)
{
    if (is_rail_mode == m_is_rail_mode)
        return;

    this->FinishRoad();
    m_is_rail_mode = is_rail_mode;
    const ModeSettings current = { settings, limit_slope, max_slope };
    settings = m_other_settings.settings;
    limit_slope = m_other_settings.limit_slope;
    max_slope = m_other_settings.max_slope;
    m_other_settings = current;
    if (is_rail_mode)
    {
        settings.type = RoadType::ROAD_RAIL;
        settings.border_width = 0.75f;
        settings.width = (Settings::RAIL_HALF_WIDTH - settings.border_width) * 2.f;
        settings.border_height = 0.f;
        limit_slope = true;
    }
    m_track_ends.clear();
}

/// Free ends of the rail pieces, and of rails in objects near the mouse
void TerrainRoadBuilder::UpdateTrackEnds()
{
    static const float SAME_PLACE = 0.5f;

    m_track_ends.clear();
    std::vector<Vector3> taken;
    for (ProceduralObjectPtr const& road : this->GetVisibleRoads())
    {
        if (road->getNumPoints() > 1)
        {
            taken.push_back(road->points.front()->position);
            taken.push_back(road->points.back()->position);
        }
    }
    TerrainObjectManager* objects = App::GetGameContext()->GetTerrain()->getObjectManager();
    std::vector<WorldRailEnd> ends;
    for (TerrainEditorObjectPtr const& object : objects->GetEditorObjects())
    {
        const bool is_piece = GetRailPieces().count(object->name) > 0;
        const std::vector<WorldRailEnd> object_ends = is_piece
            ? GetRailEnds(object->name, object->position, TerrainObjectManager::CalcObjectOrientation(object->rotation, /*mode_standard:*/true))
            : this->FindEndsInObject(object);
        ends.insert(ends.end(), object_ends.begin(), object_ends.end());
    }
    for (size_t i = 0; i < ends.size(); i++)
    {
        bool is_free = std::none_of(taken.begin(), taken.end(), [&](Vector3 const& other) { return other.distance(ends[i].position) < SAME_PLACE; });
        for (size_t k = 0; k < ends.size() && is_free; k++)
        {
            is_free = k == i || ends[k].position.distance(ends[i].position) > SAME_PLACE;
        }
        if (is_free)
        {
            const Vector3 direction = Vector3(ends[i].direction.x, 0.f, ends[i].direction.z).normalisedCopy();
            m_track_ends.push_back({ ends[i].position, direction });
        }
    }
}

std::vector<WorldRailEnd> TerrainRoadBuilder::FindEndsInObject(TerrainEditorObjectPtr const& object)
{
    static const float RANGE = 60.f; // Reading a large model takes a moment

    if (!object->static_object_node || object->static_object_node->numAttachedObjects() == 0 || object->position.distance(m_mouse_position) > RANGE)
        return {};

    Ogre::MovableObject* attached = object->static_object_node->getAttachedObject(0);
    if (attached->getMovableType() != Ogre::MOT_ENTITY)
        return {};

    // Shapes are compared in the object's own size and the usual orientation
    Ogre::MeshPtr mesh = static_cast<Ogre::Entity*>(attached)->getMesh();
    const Vector3 scale = object->static_object_node->getScale();
    const Ogre::Quaternion orientation = object->static_object_node->getOrientation();
    const Ogre::Quaternion upright = object->mode_standard ? Ogre::Quaternion::IDENTITY : Ogre::Quaternion(Ogre::Degree(-90.f), Vector3::UNIT_X);
    const std::string key = fmt::format("{} {} {} {} {}", mesh->getName(), scale.x, scale.y, scale.z, object->mode_standard);
    auto found = m_ends_in_meshes.find(key);
    if (found == m_ends_in_meshes.end())
    {
        TerrainObjectManager* objects = App::GetGameContext()->GetTerrain()->getObjectManager();
        found = m_ends_in_meshes.emplace(key, FindRailEnds(objects->GetMeshTriangles(mesh, scale, object->mode_standard))).first;
        LOG(fmt::format("[RoR|TerrainEditor] '{}': {} ends of rails found", mesh->getName(), found->second.size()));
    }

    std::vector<WorldRailEnd> ends;
    const Ogre::Quaternion turn = orientation * upright.Inverse();
    for (FoundRailEnd const& end : found->second)
    {
        ends.push_back({ object->static_object_node->getPosition() + turn * end.position, turn * end.direction });
    }
    return ends;
}

TerrainRoadBuilder::TrackEnd TerrainRoadBuilder::FindTrackEnd(TerrainEditorInput const& input) const
{
    TrackEnd target;
    float nearest = 1.f;
    for (TrackEnd const& end : m_track_ends)
    {
        if (m_road && m_road->getNumPoints() == 1 && end.position.distance(m_road->points[0]->position) < SNAP_DISTANCE)
            continue; // Began there

        float distance = input.GetPixelDistance(end.position) / END_PICK_PIXELS;
        if (input.cursor_valid)
        {
            distance = std::min(distance, GetPlan(end.position).distance(GetPlan(input.cursor)) / SNAP_DISTANCE);
        }
        if (distance < nearest)
        {
            nearest = distance;
            target = end;
        }
    }
    return target;
}

Ogre::Vector2 TerrainRoadBuilder::GetTrackHeading(ProceduralObjectPtr const& road, bool at_front) const
{
    const int count = road->getNumPoints();
    if (count > 1)
    {
        const int end = at_front ? 0 : count - 1, next = at_front ? 1 : count - 2;
        return (GetPlan(road->points[end]->position) - GetPlan(road->points[next]->position)).normalisedCopy();
    }
    if (count == 1 && m_start.direction != Vector3::ZERO && m_start.position.positionEquals(road->points[0]->position, 0.01f))
        return GetPlan(m_start.direction).normalisedCopy();
    return Ogre::Vector2::ZERO;
}

float TerrainRoadBuilder::RoadCrossing::GetWantedRailHeight() const
{
    static const float MAX_RAISE = 1.f, FLYOVER = 3.5f, UNDERPASS = 4.5f;

    const float above = rail_height - road_height;
    if (above > FLYOVER || above < -UNDERPASS)
        return rail_height;
    return road_height + Ogre::Math::Clamp(above, 0.f, MAX_RAISE);
}

bool TerrainRoadBuilder::RoadCrossing::IsLevel() const
{
    static const float MAX_DIFFERENCE = 1.5f;
    return std::abs(rail_height - road_height) < MAX_DIFFERENCE;
}

/// Is there also enough room for the ramps, and is the angle good all the way across?
bool TerrainRoadBuilder::CanBuildLevelCrossings(ProceduralObjectPtr const& railway, std::vector<RoadCrossing> const& crossings)
{
    const std::vector<RailTrack> tracks = { ProceduralManager::GetRailTrack(railway) };
    return std::all_of(crossings.begin(), crossings.end(), [&tracks](RoadCrossing const& crossing)
    {
        if (!crossing.IsLevel())
            return true;

        const std::vector<ProceduralBlock> blocks = ProceduralManager::ComputeBlocks(crossing.road);
        const float along = ProceduralJunction::FindNearest(blocks, Vector3(crossing.place.x, 0.f, crossing.place.y)).along;
        const std::vector<LevelCrossing> built = LevelCrossings::Find(blocks, tracks, {});
        return std::any_of(built.begin(), built.end(), [along](LevelCrossing const& other) { return other.Contains(along); });
    });
}

std::vector<TerrainRoadBuilder::RoadCrossing> TerrainRoadBuilder::FindRoadCrossings(ProceduralObjectPtr const& railway, PointRange pieces)
{
    const std::vector<Segment> rails = Pick(GetSegments(railway), pieces);
    std::vector<RoadCrossing> crossings;
    ProceduralManagerPtr manager = App::GetGameContext()->GetTerrain()->getProceduralManager();
    for (int i = 0; i < manager->getNumObjects(); i++)
    {
        ProceduralObjectPtr road = manager->getObject(i);
        if (road->getNumPoints() < 2 || ProceduralManager::IsRailway(road))
            continue;

        for (Segment const& segment : GetSegments(road))
        {
            if (!segment.is_on_ground)
                continue;

            const Ogre::Vector2 a = GetPlan(segment.start), road_way = GetPlan(segment.end) - a;
            for (Segment const& rail : rails)
            {
                const Ogre::Vector2 b = GetPlan(rail.start), rail_way = GetPlan(rail.end) - b;
                const float cross = road_way.crossProduct(rail_way);
                if (std::abs(cross) < 1e-6f)
                    continue;

                const float road_part = (b - a).crossProduct(rail_way) / cross, rail_part = (b - a).crossProduct(road_way) / cross;
                if (road_part < 0.f || road_part > 1.f || rail_part < 0.f || rail_part > 1.f)
                    continue;

                RoadCrossing crossing;
                crossing.road = road;
                crossing.place = b + rail_way * rail_part;
                crossing.piece = rail.point_index;
                crossing.rail_height = Ogre::Math::lerp(rail.start.y, rail.end.y, rail_part);
                crossing.road_height = Ogre::Math::lerp(segment.start.y, segment.end.y, road_part);
                crossings.push_back(crossing);
            }
        }
    }
    return crossings;
}

TerrainRoadBuilder::Extension TerrainRoadBuilder::ExtendRailway(ProceduralObjectPtr road, bool at_front, Vector3 const& target, Vector3 const& target_heading) const
{
    static const float MIN_LENGTH = 3.f;

    Extension extension;
    const Vector3 start = at_front ? road->points.front()->position : road->points.back()->position;
    const RailCurve curve = { settings.curve_radius, settings.has_transitions };
    const Ogre::Vector2 heading = this->GetTrackHeading(road, at_front);
    const bool has_fixed_end = target_heading != Vector3::ZERO;
    if (GetPlan(start).distance(GetPlan(target)) < MIN_LENGTH)
        return extension;

    RailPath path;
    if (!has_fixed_end)
        path = FindRailPath(GetPlan(start), heading, GetPlan(target), curve);
    else if (!FindRailPath(GetPlan(start), heading, GetPlan(target), GetPlan(target_heading).normalisedCopy(), curve, path))
    {
        extension.refusal = Refusal::NO_ROOM;
        return extension;
    }
    extension.is_wanted_target = path.is_wanted_target;

    // The corners lie between both ends, the last point on the ground
    std::vector<Vector3> places;
    float length = 0.f;
    std::vector<float> lengths;
    Ogre::Vector2 previous = GetPlan(start);
    std::vector<Ogre::Vector2> route = path.corners;
    route.push_back(path.target);
    for (Ogre::Vector2 const& place : route)
    {
        length += previous.distance(place);
        lengths.push_back(length);
        previous = place;
    }
    const float end_height = path.is_wanted_target ? target.y
        : App::GetGameContext()->GetTerrain()->getHeightAt(path.target.x, path.target.y) + RAIL_HEIGHT;
    for (size_t i = 0; i < route.size(); i++)
    {
        this->AddPoint(road, at_front, Vector3(route[i].x, Ogre::Math::lerp(start.y, end_height, lengths[i] / length), route[i].y));
    }
    // The first new point, inserted ones move the others
    int added = static_cast<int>(route.size());
    auto get_first = [&]() { return at_front ? 0 : road->getNumPoints() - added; };
    std::vector<ProceduralPointPtr> held; // Have the height which something else needs
    if (has_fixed_end) { held.push_back(at_front ? road->points.front() : road->points.back()); }
    auto is_held = [&held](ProceduralPointPtr const& point)
    {
        return std::any_of(held.begin(), held.end(), [&point](ProceduralPointPtr const& other) { return other.GetRef() == point.GetRef(); });
    };
    auto limit_slope = [&]()
    {
        std::vector<int> movable;
        for (int i = get_first(); i < get_first() + added; i++)
        {
            if (!is_held(road->points[i])) { movable.push_back(i); }
        }
        this->LimitSlope(road, movable);
    };
    limit_slope();

    // Where a road is crossed, the rails must be about as high as that: the road only gets a small ramp
    static const int MAX_ATTEMPTS = 12;
    static const float TOLERANCE = 0.05f;
    static const float MIN_DISTANCE = 5.f; // Between points
    std::vector<std::pair<Ogre::Vector2, ProceduralPointPtr>> crossing_points;
    bool has_bad_crossing = false;
    for (int attempt = 0; attempt <= MAX_ATTEMPTS; attempt++)
    {
        const int offset = at_front ? 1 : 0; // From the points to the pieces
        const PointRange pieces = { get_first() + offset, get_first() + added - 1 + offset };
        has_bad_crossing = false;
        bool is_changed = false;
        for (RoadCrossing const& crossing : FindRoadCrossings(road, pieces))
        {
            const float error = crossing.GetWantedRailHeight() - crossing.rail_height;
            has_bad_crossing |= std::abs(error) > TOLERANCE * 2.f;
            if (std::abs(error) < TOLERANCE || is_changed || attempt == MAX_ATTEMPTS)
                continue;

            auto known = std::find_if(crossing_points.begin(), crossing_points.end(),
                [&crossing](std::pair<Ogre::Vector2, ProceduralPointPtr> const& other) { return other.first.distance(crossing.place) < MIN_DISTANCE; });
            ProceduralPointPtr point = (known != crossing_points.end()) ? known->second : ProceduralPointPtr();
            if (point == nullptr)
            {
                const int next = crossing.piece;
                const Ogre::Vector2 a = GetPlan(road->points[next - 1]->position), b = GetPlan(road->points[next]->position);
                const Ogre::Vector2 along = (b - a).normalisedCopy();
                const float part = (crossing.place - a).dotProduct(along);
                const bool is_straight = std::abs(along.crossProduct(crossing.place - a)) < 0.02f;
                if (is_straight && part > MIN_DISTANCE && part < a.distance(b) - MIN_DISTANCE)
                {
                    point = ProceduralPointPtr(new ProceduralPoint(*road->points[next].GetRef()));
                    point->position = Vector3(crossing.place.x, crossing.rail_height, crossing.place.y);
                    point->joined_half_width = 0.f;
                    point->bridges.clear();
                    road->points.insert(road->points.begin() + next, point);
                    AlignPoints(road, next);
                    added++;
                }
                else // In a bend: its corner is the nearest place with a height of its own
                {
                    const bool is_first_nearer = part < a.distance(b) * 0.5f;
                    for (int i : { is_first_nearer ? next - 1 : next, is_first_nearer ? next : next - 1 })
                    {
                        const bool is_new = i >= get_first() && i < get_first() + added;
                        if (point == nullptr && is_new && !is_held(road->points[i])) { point = road->points[i]; }
                    }
                }
                if (point == nullptr)
                    continue;
                held.push_back(point);
                crossing_points.push_back({ crossing.place, point });
            }
            point->position.y += error;
            is_changed = true; // The others may have moved, too
        }
        if (!is_changed)
        {
            has_bad_crossing |= !CanBuildLevelCrossings(road, FindRoadCrossings(road, pieces));
            break;
        }
        limit_slope();
    }
    for (int i = get_first(); i < get_first() + added; i++) { extension.points.push_back(i); }

    const std::vector<float> slopes = GetSlopes(road);
    extension.is_possible = !has_bad_crossing;
    if (has_bad_crossing) { extension.refusal = Refusal::CROSSING; }
    for (int point : extension.points)
    {
        if (slopes[at_front ? point + 1 : point] > max_slope + 0.0015f)
        {
            extension.is_possible = false;
            extension.refusal = Refusal::SLOPE;
        }
    }
    return extension;
}

void TerrainRoadBuilder::UpdateRailPreview(TerrainEditorInput const& input)
{
    const bool has_end = m_track_end.direction != Vector3::ZERO;
    const bool is_on_terrain = input.cursor_valid && !this->IsMouseOnRoad();
    const bool is_branch = this->CanBranchOff(input);
    if (is_branch)
    {
        if (!this->FindBranchTurnout(input.cursor + Vector3(0.f, RAIL_HEIGHT, 0.f)))
        {
            m_preview.is_possible = false;
            m_preview.refusal = Refusal::NO_STRAIGHT_TRACK;
            return;
        }
        m_preview.is_branch = true;
    }
    else if (!m_is_building || !m_road || m_road->getNumPoints() == 0 || input.shift || (!is_on_terrain && !m_snap_target.road && !has_end && !m_join_road))
        return;

    RoadState state = CopyState(m_road);
    if (is_branch)
    {
        ProceduralObjectPtr branch = this->MakeNewRoad();
        this->AddPoint(branch, /*at_front:*/false, m_branch_turnout.branch.position);
        state = CopyState(branch);
    }
    if (state.points.size() > 4) // The points further away don't matter
    {
        if (m_builds_at_front)
            state.points.resize(4);
        else
            state.points.erase(state.points.begin(), state.points.end() - 4);
    }
    ProceduralObjectPtr road = MakeRoad(state);
    const Vector3 start = m_builds_at_front ? state.points.front().position : state.points.back().position;
    const Ogre::Vector2 heading = this->GetTrackHeading(road, m_builds_at_front);

    Vector3 target = input.cursor + Vector3(0.f, RAIL_HEIGHT, 0.f), target_heading = Vector3::ZERO;
    if (m_snap_target.road)
    {
        const bool is_other_front = m_snap_target.point == 0;
        const Ogre::Vector2 outwards = this->GetTrackHeading(m_snap_target.road, is_other_front);
        target = m_snap_target.road->points[m_snap_target.point]->position;
        target_heading = -Vector3(outwards.x, 0.f, outwards.y);
    }
    else if (has_end)
    {
        target = m_track_end.position;
        target_heading = -m_track_end.direction;
    }
    else if (m_join_road)
    {
        float shortest = Ogre::Math::POS_INFINITY;
        const std::vector<Turnout> turnouts = this->FindTurnouts(m_join_road, m_join_place);
        for (Turnout const& turnout : turnouts)
        {
            ProceduralObjectPtr candidate = MakeRoad(state);
            if (!this->ExtendRailway(candidate, m_builds_at_front, turnout.branch.position, -turnout.branch.direction).is_possible)
                continue;

            const float length = ProceduralJunction::GetLength(ProceduralManager::ComputeBlocks(candidate));
            if (length < shortest)
            {
                shortest = length;
                m_join_turnout = turnout;
            }
        }
        if (shortest == Ogre::Math::POS_INFINITY)
        {
            if (m_join_road != m_road) // On its own pieces a click selects them
            {
                m_preview.is_possible = false;
                m_preview.refusal = turnouts.empty() ? Refusal::NO_STRAIGHT_TRACK : Refusal::NO_ROOM;
            }
            m_join_road = ProceduralObjectPtr();
            return;
        }
        target = m_join_turnout.branch.position;
        target_heading = -m_join_turnout.branch.direction;
    }
    m_preview.snaps = is_branch || target_heading != Vector3::ZERO;
    const Extension extension = this->ExtendRailway(road, m_builds_at_front, target, target_heading);
    m_preview.is_possible = extension.is_possible;
    m_preview.refusal = extension.refusal;
    if (extension.points.empty())
        return;

    const int offset = m_builds_at_front ? 1 : 0; // From the points to the pieces
    const PointRange pieces = { extension.points.front() + offset, extension.points.back() + offset };
    this->UpdateBridges(road, pieces);
    m_preview.segments = Pick(GetSegments(road), pieces);
    const std::vector<float> slopes = GetSlopes(road);
    for (int piece = pieces.first; piece <= pieces.last; piece++) { m_preview.slope = std::max(m_preview.slope, slopes[piece]); }
    m_preview.is_too_steep = extension.refusal == Refusal::SLOPE;

    if (!extension.is_wanted_target)
    {
        // The arc which the mouse asks for
        const Ogre::Vector2 way = GetPlan(target) - GetPlan(start);
        const float radius = GetNeededRadius(GetPlan(start), heading, GetPlan(target));
        const float turn = 2.f * std::atan2(heading.crossProduct(way), heading.dotProduct(way));
        m_preview.refused_radius = radius;
        TerrainPtr terrain = App::GetGameContext()->GetTerrain();
        const int steps = 32;
        for (int i = 0; i <= steps && radius > 0.f; i++)
        {
            const float angle = turn * i / steps;
            const Ogre::Vector2 side = Ogre::Vector2(-heading.y, heading.x) * (turn > 0.f ? 1.f : -1.f);
            const Ogre::Vector2 place = GetPlan(start) + (heading * std::sin(std::abs(angle)) + side * (1.f - std::cos(angle))) * radius;
            m_preview.refused.push_back(Vector3(place.x, terrain->getHeightAt(place.x, place.y) + RAIL_HEIGHT, place.y));
        }
    }
}

bool TerrainRoadBuilder::FindBranchTurnout(Vector3 const& target)
{
    // First of all it has to be possible, then it should end where the mouse is
    static const float IMPOSSIBLE = 1e6f, MISSED = 10.f;

    float best = Ogre::Math::POS_INFINITY;
    for (Turnout const& turnout : this->FindTurnouts(m_road, m_selected_place))
    {
        m_start = turnout.branch;
        ProceduralObjectPtr branch = this->MakeNewRoad();
        this->AddPoint(branch, /*at_front:*/false, turnout.branch.position);
        const bool is_possible = this->ExtendRailway(branch, /*at_front:*/false, target).is_possible;
        const float score = (is_possible ? 0.f : IMPOSSIBLE) + ProceduralJunction::GetLength(ProceduralManager::ComputeBlocks(branch))
            + GetPlan(branch->points.back()->position).distance(GetPlan(target)) * MISSED;
        if (score < best)
        {
            best = score;
            m_branch_turnout = turnout;
        }
    }
    m_start = m_branch_turnout.branch;
    return best < Ogre::Math::POS_INFINITY;
}

void TerrainRoadBuilder::StartRailway(TrackEnd const& start)
{
    m_road = this->MakeNewRoad();
    m_builds_at_front = false;
    m_is_building = true;
    m_applied_settings = settings;
    m_start = start;
    const RoadState before = CopyState(m_road);
    this->AddPoint(m_road, false, start.position);
    this->Commit(m_road, before);
}

/// @return False if the click means something else
bool TerrainRoadBuilder::PressRail(TerrainEditorInput const& input, bool is_deselected)
{
    const bool has_end = m_track_end.direction != Vector3::ZERO;
    if (!m_is_building)
    {
        if (has_end)
        {
            this->FinishRoad();
            this->StartRailway(m_track_end);
        }
        else if (m_hovered_object)
        {
            const TerrainEditorObjectPtr object = m_hovered_object;
            this->FinishRoad();
            m_selected_object = object;
        }
        else if (!m_hovered_point.road && !m_hovered_piece.road && !is_deselected)
        {
            this->FinishRoad();
            this->StartRailway({ input.cursor + Vector3(0.f, RAIL_HEIGHT, 0.f), Vector3::ZERO });
        }
        else
            return m_hovered_point.road == nullptr && m_hovered_piece.road == nullptr;
        return true;
    }
    if (!m_snap_target.road && !m_join_road && (m_hovered_point.road || m_hovered_piece.road))
        return false;

    if (static_cast<int>(ProceduralManager::ComputeBlocks(m_road).size()) > MAX_RAIL_BLOCKS) // The mesh would get too large: go on with a new one
    {
        const Ogre::Vector2 heading = this->GetTrackHeading(m_road, m_builds_at_front);
        const Vector3 position = m_builds_at_front ? m_road->points.front()->position : m_road->points.back()->position;
        this->StartRailway({ position, Vector3(heading.x, 0.f, heading.y) });
    }
    if (m_join_road)
    {
        this->JoinWithTurnout();
        return true;
    }

    const RoadState before = CopyState(m_road);
    if (m_snap_target.road)
    {
        const Handle target = m_snap_target;
        const Ogre::Vector2 outwards = this->GetTrackHeading(target.road, target.point == 0);
        this->ExtendRailway(m_road, m_builds_at_front, target.road->points[target.point]->position, -Vector3(outwards.x, 0.f, outwards.y));
        if (target.road != m_road && CanMerge(m_road, target.road))
            this->Merge(before, m_builds_at_front && before.points.size() > 1, target, /*is_same_point:*/true);
        else
            this->Commit(m_road, before);
        m_is_building = false;
        return true;
    }
    if (has_end)
    {
        this->ExtendRailway(m_road, m_builds_at_front, m_track_end.position, -m_track_end.direction);
        m_is_building = false;
    }
    else
    {
        this->ExtendRailway(m_road, m_builds_at_front, input.cursor + Vector3(0.f, RAIL_HEIGHT, 0.f));
    }
    this->Commit(m_road, before);
    return true;
}

std::vector<TerrainRoadBuilder::Turnout> TerrainRoadBuilder::FindTurnouts(ProceduralObjectPtr const& road, Vector3 const& place) const
{
    static const float TOE = 10.2f; // See `GetRailPieces()`
    static const float MAX_SHIFT = 60.f;
    static const float TOLERANCE = 0.01f;

    std::vector<Turnout> turnouts;
    const std::vector<ProceduralBlock> blocks = ProceduralManager::ComputeBlocks(road);
    const float total = ProceduralJunction::GetLength(blocks);
    const float wanted = ProceduralJunction::FindNearest(blocks, place).along - TURNOUT_LENGTH * 0.5f;
    auto is_straight = [&](float start)
    {
        if (start < 0.f || start + TURNOUT_LENGTH > total)
            return false;

        const Vector3 a = ProceduralJunction::GetBlockAt(blocks, start).position, b = ProceduralJunction::GetBlockAt(blocks, start + TURNOUT_LENGTH).position;
        for (int i = 0; i <= 9; i++)
        {
            const ProceduralBlock block = ProceduralJunction::GetBlockAt(blocks, start + TURNOUT_LENGTH * i / 9.f);
            if (!block.position.positionEquals(a + (b - a) * (i / 9.f), TOLERANCE) || !IsOnGround(block.type))
                return false;
        }
        return true;
    };
    float start = -1.f;
    for (float shift = 0.f; shift <= MAX_SHIFT && start < 0.f; shift += 1.f)
    {
        if (is_straight(wanted + shift)) { start = wanted + shift; }
        else if (is_straight(wanted - shift)) { start = wanted - shift; }
    }
    if (start < 0.f)
        return turnouts;

    for (bool to_left : {true, false})
    {
        for (bool is_reversed : {false, true})
        {
            Turnout turnout;
            turnout.start = start;
            turnout.from = ProceduralJunction::GetBlockAt(blocks, start);
            turnout.to = ProceduralJunction::GetBlockAt(blocks, start + TURNOUT_LENGTH);
            turnout.to_left = to_left;
            turnout.is_reversed = is_reversed;
            // The toe lies in local +X
            const Vector3 forward = (turnout.to.position - turnout.from.position).normalisedCopy();
            const Vector3 toe = is_reversed ? forward : -forward;
            turnout.position = (is_reversed ? turnout.to.position : turnout.from.position) - toe * TOE;
            turnout.rotation = Vector3(0.f, Ogre::Math::RadiansToDegrees(std::atan2(-toe.z, toe.x)),
                Ogre::Math::RadiansToDegrees(std::asin(Ogre::Math::Clamp(toe.y, -1.f, 1.f))));
            turnout.odef_name = to_left ? TURNOUT_LEFT : TURNOUT_RIGHT;
            const WorldRailEnd end = GetRailEnds(turnout.odef_name, turnout.position,
                TerrainObjectManager::CalcObjectOrientation(turnout.rotation, /*mode_standard:*/true))[2];
            turnout.branch = { end.position, Vector3(end.direction.x, 0.f, end.direction.z).normalisedCopy() };
            turnouts.push_back(turnout);
        }
    }
    return turnouts;
}

/// The track is cut there, the ground stays as it left it
void TerrainRoadBuilder::InsertTurnout(ProceduralObjectPtr road, Turnout const& turnout)
{
    // The first point of each piece which stays
    const float start = turnout.start;
    const std::vector<ProceduralBlock> blocks = ProceduralManager::ComputeBlocks(road);
    std::vector<float> places(road->getNumPoints(), 0.f);
    float along = 0.f;
    for (size_t i = 1; i < blocks.size(); i++)
    {
        along += GetPlan(blocks[i].position).distance(GetPlan(blocks[i - 1].position));
        places[blocks[i].point_index] = along;
    }

    const RoadState before = CopyState(road);
    auto make_end = [&before](ProceduralBlock const& block, int piece)
    {
        ProceduralPoint point(before.points[piece]);
        point.position = block.position;
        point.rotation = block.rotation;
        point.bridges.clear();
        point.comments.clear();
        return point;
    };
    const int last = static_cast<int>(before.points.size()) - 1;
    RoadState front = before, back = before;
    front.points.clear();
    back.points.clear();
    int from_piece = last, to_piece = last;
    for (int i = last; i > 0; i--)
    {
        if (places[i] >= start) { from_piece = i; }
        if (places[i] >= start + TURNOUT_LENGTH) { to_piece = i; }
    }
    static const float MIN_REST = 0.5f;
    for (int i = 0; i < from_piece; i++) { front.points.push_back(before.points[i]); }
    if (start - places[from_piece - 1] > MIN_REST) { front.points.push_back(make_end(turnout.from, from_piece)); }
    else { front.points.back().position = turnout.from.position; }
    if (places[to_piece] - start - TURNOUT_LENGTH > MIN_REST) { back.points.push_back(make_end(turnout.to, to_piece)); }
    for (int i = to_piece; i <= last; i++) { back.points.push_back(before.points[i]); }
    if (places[to_piece] - start - TURNOUT_LENGTH <= MIN_REST) { back.points.front().position = turnout.to.position; }
    if (IsClosed(road)) // Then it's still in one piece
    {
        back.points.insert(back.points.end(), front.points.begin() + 1, front.points.end());
        front.points.clear();
    }
    if (front.points.size() < 2) { front.points.clear(); }
    if (back.points.size() < 2) { back.points.clear(); }

    m_history.BeginGroup();
    std::vector<ProceduralObjectPtr> changed = { road };
    if (!front.points.empty() && !back.points.empty())
    {
        ProceduralObjectPtr second = MakeRoad(back);
        second->custom_material = road->custom_material;
        second->custom_groundmodel = road->custom_groundmodel;
        RoadState nothing = back;
        nothing.points.clear();
        this->PushChange(second, nothing);
        changed.push_back(second);
    }
    SetState(road, front.points.empty() ? back : front);
    this->PushChange(road, before);
    place_object(turnout.odef_name, turnout.position, turnout.rotation);
    m_history.EndGroup();
    for (ProceduralObjectPtr const& part : changed) { Refresh(part); }
}

bool TerrainRoadBuilder::PlaceTurnout(bool to_left, bool is_reversed)
{
    this->EndStroke();
    if (!this->CanPlaceTurnout() || !place_object)
        return false;

    for (Turnout const& turnout : this->FindTurnouts(m_road, m_selected_place))
    {
        if (turnout.to_left == to_left && turnout.is_reversed == is_reversed)
        {
            this->InsertTurnout(m_road, turnout);
            this->FinishRoad();
            this->StartRailway(turnout.branch);
            return true;
        }
    }
    return false;
}

void TerrainRoadBuilder::JoinWithTurnout()
{
    const Turnout wanted = m_join_turnout;
    ProceduralObjectPtr main = m_join_road;
    const RoadState before = CopyState(m_road);
    m_history.BeginGroup();
    this->ExtendRailway(m_road, m_builds_at_front, wanted.branch.position, -wanted.branch.direction);
    this->Commit(m_road, before);
    // Searched again: if the track joins itself, its points have changed
    for (Turnout const& turnout : this->FindTurnouts(main, (wanted.from.position + wanted.to.position) * 0.5f))
    {
        if (turnout.to_left == wanted.to_left && turnout.branch.position.positionEquals(wanted.branch.position, 0.05f))
        {
            this->InsertTurnout(main, turnout);
            break;
        }
    }
    m_history.EndGroup();
    this->FinishRoad();
}

int TerrainRoadBuilder::GetPieceAt(ProceduralObjectPtr const& road, Vector3 const& position)
{
    float nearest = Ogre::Math::POS_INFINITY;
    int piece = 1;
    for (Segment const& segment : GetSegments(road))
    {
        const float distance = segment.GetDistance(position.x, position.z);
        if (distance < nearest)
        {
            nearest = distance;
            piece = segment.point_index;
        }
    }
    return piece;
}

void TerrainRoadBuilder::SelectPieceAt(ProceduralObjectPtr road, Vector3 const& position)
{
    this->FinishRoad();
    const int piece = GetPieceAt(road, position);
    this->SelectRoad(road, piece);
    m_selected_piece = piece;
    m_selected_place = position;
}

std::vector<TerrainRoadBuilder::Segment> TerrainRoadBuilder::GetKitSegments(TerrainEditorObjectPtr const& object)
{
    std::vector<Segment> segments;
    if (GetRailPieces().count(object->name) == 0)
        return segments;

    for (RailTrack const& track : MakeRailTracks(object->name, object->position, TerrainObjectManager::CalcObjectOrientation(object->rotation, /*mode_standard:*/true)))
    {
        for (size_t i = 1; i < track.size(); i++)
        {
            const Vector3 path = track[i] - track[i - 1];
            const Vector3 side = Vector3(-path.z, 0.f, path.x).normalisedCopy() * Settings::RAIL_HALF_WIDTH;
            segments.push_back({ track[i - 1], track[i], Settings::RAIL_HALF_WIDTH, /*is_on_ground:*/true, /*point_index:*/0, side, side, false, /*is_railway:*/true });
        }
    }
    return segments;
}

TerrainEditorObjectPtr TerrainRoadBuilder::FindKitPiece(TerrainEditorInput const& input)
{
    TerrainEditorObjectPtr found;
    float nearest = input.cursor_valid ? input.ray.getOrigin().distance(input.cursor) + 3.f : 1e6f;
    Vector3 position;
    for (TerrainEditorObjectPtr const& object : App::GetGameContext()->GetTerrain()->getObjectManager()->GetEditorObjects())
    {
        for (Segment const& segment : GetKitSegments(object))
        {
            if (HitSegment(input.ray, segment, nearest, position)) { found = object; }
        }
    }
    return found;
}

TerrainRoadBuilder::Handle TerrainRoadBuilder::FindRailwayEnd(Vector3 const& position) const
{
    static const float SAME_PLACE = 0.1f;

    for (ProceduralObjectPtr const& road : this->GetVisibleRoads())
    {
        const int last = road->getNumPoints() - 1;
        for (int point : {0, last})
        {
            if (last > 0 && road->points[point]->position.positionEquals(position, SAME_PLACE)) { return { road, point, true }; }
        }
    }
    return Handle();
}

bool TerrainRoadBuilder::IsTurnoutSelected() const
{
    return m_selected_object && !GetSwitchName(m_selected_object->name).empty();
}

void TerrainRoadBuilder::DeleteKitPiece(TerrainEditorObjectPtr object)
{
    const std::vector<WorldRailEnd> ends = GetRailEnds(object->name, object->position,
        TerrainObjectManager::CalcObjectOrientation(object->rotation, /*mode_standard:*/true));
    this->FinishRoad();
    m_history.BeginGroup();
    delete_object(object);

    // A turnout: the track goes straight on again, only the branch ends here
    if (ends.size() == 3)
    {
        const Handle toe = this->FindRailwayEnd(ends[0].position), heel = this->FindRailwayEnd(ends[1].position);
        if (toe.road && heel.road)
        {
            const bool at_front = toe.point == 0;
            this->SelectRoad(toe.road, at_front ? 1 : toe.point); // The new piece gets its settings
            const RoadState before = CopyState(m_road);
            if (heel.road != toe.road && CanMerge(toe.road, heel.road))
                this->Merge(before, at_front, heel, /*is_same_point:*/false);
            else
            {
                if (heel.road == toe.road)
                    this->CloseRing(m_road, at_front);
                else // Too long for one mesh
                    this->AddPoint(m_road, at_front, heel.road->points[heel.point]->position);
                this->Commit(m_road, before);
            }
        }
    }
    m_history.EndGroup();
    this->FinishRoad();
}
