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

#include "LevelCrossing.h"

#include "ProceduralJunction.h"

#include <algorithm>
#include <cmath>

using namespace RoR;
using Ogre::Vector2;
using Ogre::Vector3;

// Cross-section, same as the crossing piece of the rail kit ('rail1t10mstrtcross')
static const float GROOVE_INNER = 0.549f; //!< From the centre of the track; room for the flange, then the rail
static const float GROOVE_OUTER = 0.808f;
static const float LEVEL_HALF_WIDTH = 1.7f;

static const float MAX_RAISE = 1.5f;      //!< More is a bridge for the rails
static const float MAX_LOWERING = 0.2f;   //!< The ground is this close under the road
static const float MAX_TRACK_DIFFERENCE = 0.06f; //!< Tracks beside each other
static const float MIN_ANGLE_SINE = 0.5f; //!< 30 degrees
static const float MAX_LENGTH = 40.f;     //!< Of the level part
static const float RAMP_SLOPE = 0.05f;    //!< On average; it begins and ends smoothly
static const float MAX_RAMP_SLOPE = 0.15f; //!< If there is no room for a longer ramp
static const float MIN_RAMP_LENGTH = 4.f;
static const float SIGN_DISTANCE = 0.8f;  //!< Before the level part
static const float SIGN_SIDE = 0.7f;      //!< Beside the tarmac

static Vector2 Flat(Vector3 const& v)
{
    return Vector2(v.x, v.z);
}

static float GetPointDistance(Vector2 const& point, Vector2 const& start, Vector2 const& end)
{
    const Vector2 direction = end - start;
    const float length2 = direction.squaredLength();
    const float t = (length2 > 0.f) ? Ogre::Math::Clamp((point - start).dotProduct(direction) / length2, 0.f, 1.f) : 0.f;
    return point.distance(start + direction * t);
}

/// Parts of both lines where they cross
static bool Intersect(Vector2 const& a, Vector2 const& a_end, Vector2 const& b, Vector2 const& b_end, float& part_a, float& part_b)
{
    const Vector2 da = a_end - a, db = b_end - b;
    const float cross = da.crossProduct(db);
    if (std::abs(cross) < 1e-6f)
        return false;

    part_a = (b - a).crossProduct(db) / cross;
    part_b = (b - a).crossProduct(da) / cross;
    return part_a >= 0.f && part_a <= 1.f && part_b >= 0.f && part_b <= 1.f;
}

static float GetLineDistance(Vector2 const& a, Vector2 const& a_end, Vector2 const& b, Vector2 const& b_end)
{
    float part_a, part_b;
    if (Intersect(a, a_end, b, b_end, part_a, part_b))
        return 0.f;

    return std::min({ GetPointDistance(a, b, b_end), GetPointDistance(a_end, b, b_end), GetPointDistance(b, a, a_end), GetPointDistance(b_end, a, a_end) });
}

static bool IsOnGround(ProceduralBlock const& block)
{
    return block.type != RoadType::ROAD_BRIDGE && block.type != RoadType::ROAD_MONORAIL;
}

static float GetHalfWidth(ProceduralBlock const& block)
{
    return block.width * 0.5f + block.bwidth;
}

/// Tracks near the crossing, at the same height
static bool IsNearTrack(ProceduralBlock const& block, std::vector<RailTrack> const& tracks)
{
    const Vector3 side = block.rotation * Vector3(0.f, 0.f, GetHalfWidth(block));
    const Vector2 left = Flat(block.position - side), right = Flat(block.position + side);
    for (RailTrack const& track : tracks)
    {
        for (size_t i = 1; i < track.size(); i++)
        {
            if (GetLineDistance(left, right, Flat(track[i - 1]), Flat(track[i])) < LEVEL_HALF_WIDTH)
                return true;
        }
    }
    return false;
}

static void AddGrooves(RailTrack const& track, Vector2 const& center, float radius, std::vector<RailGroove>& grooves)
{
    // To the side of each point; the pieces of a curve meet there
    std::vector<Vector2> normals;
    for (size_t i = 0; i < track.size(); i++)
    {
        const Vector2 before = (i > 0) ? (Flat(track[i]) - Flat(track[i - 1])).normalisedCopy() : Vector2::ZERO;
        const Vector2 after = (i + 1 < track.size()) ? (Flat(track[i + 1]) - Flat(track[i])).normalisedCopy() : Vector2::ZERO;
        const Vector2 along = (before + after).normalisedCopy();
        normals.push_back(Vector2(-along.y, along.x));
    }
    for (size_t i = 1; i < track.size(); i++)
    {
        const Vector2 a = Flat(track[i - 1]), b = Flat(track[i]);
        if (GetPointDistance(center, a, b) > radius)
            continue;

        for (float side : {-1.f, 1.f})
        {
            const float inner = side * GROOVE_INNER, outer = side * GROOVE_OUTER;
            grooves.push_back({ { a + normals[i - 1] * inner, b + normals[i] * inner, b + normals[i] * outer, a + normals[i - 1] * outer } });
        }
    }
}

static float Smooth(float t)
{
    t = Ogre::Math::Clamp(t, 0.f, 1.f);
    return t * t * (3.f - 2.f * t);
}

namespace {

/// Looks for the crossings of one road
class Finder
{
public:
    Finder(std::vector<ProceduralBlock> const& road, std::vector<RailTrack> const& tracks, std::vector<LevelCrossings::Range> const& fixed):
        m_road(road), m_length(ProceduralJunction::GetLength(road)), m_fixed(fixed)
    {
        Ogre::AxisAlignedBox area;
        for (ProceduralBlock const& block : road)
        {
            const Vector3 size(GetHalfWidth(block) + LEVEL_HALF_WIDTH);
            area.merge(block.position - size);
            area.merge(block.position + size);
        }
        for (RailTrack const& track : tracks)
        {
            Ogre::AxisAlignedBox track_area;
            for (Vector3 const& point : track) { track_area.merge(point); }
            if (area.intersects(track_area)) { m_tracks.push_back(track); }
        }
    }

    std::vector<LevelCrossing> Run()
    {
        if (m_tracks.empty())
            return {};

        float along = 0.f;
        for (size_t i = 1; i < m_road.size(); i++)
        {
            const Vector2 a = Flat(m_road[i - 1].position), b = Flat(m_road[i].position);
            const float length = a.distance(b);
            for (RailTrack const& track : m_tracks)
            {
                for (size_t k = 1; k < track.size(); k++)
                {
                    const Vector2 c = Flat(track[k - 1]), d = Flat(track[k]);
                    float part, track_part;
                    if (!Intersect(a, b, c, d, part, track_part))
                        continue;

                    const float sine = std::abs((b - a).crossProduct(d - c)) / (length * c.distance(d));
                    if (sine > MIN_ANGLE_SINE)
                    {
                        m_places.push_back({ along + length * part, Ogre::Math::lerp(track[k - 1].y, track[k].y, track_part) });
                    }
                }
            }
            along += length;
        }
        std::sort(m_places.begin(), m_places.end(), [](Place const& a, Place const& b) { return a.along < b.along; });

        for (Place const& place : m_places)
        {
            LevelCrossing crossing;
            if ((m_crossings.empty() || place.along > m_crossings.back().end) && this->MakeLevelPart(place, crossing)
                && this->AddRamps(crossing))
            {
                this->AddSigns(crossing);
                m_crossings.push_back(crossing);
            }
        }
        return m_crossings;
    }

private:
    struct Place { float along, height; };

    float GetHeight(float along) const
    {
        return ProceduralJunction::GetBlockAt(m_road, along).position.y;
    }

    bool MakeLevelPart(Place const& place, LevelCrossing& crossing) const
    {
        static const float STEP = 0.25f;

        const float raise = place.height - this->GetHeight(place.along);
        if (raise > MAX_RAISE || raise < -MAX_LOWERING)
            return false;

        std::vector<RailTrack> tracks;
        for (RailTrack const& track : m_tracks)
        {
            const bool has_same_height = std::all_of(track.begin(), track.end(),
                [&place](Vector3 const& point) { return std::abs(point.y - place.height) < MAX_TRACK_DIFFERENCE; });
            if (has_same_height) { tracks.push_back(track); }
        }

        crossing.height = place.height;
        crossing.start = crossing.end = place.along;
        while (IsNearTrack(ProceduralJunction::GetBlockAt(m_road, crossing.start), tracks))
        {
            crossing.start -= STEP;
            if (crossing.start < 0.f || place.along - crossing.start > MAX_LENGTH)
                return false;
        }
        while (IsNearTrack(ProceduralJunction::GetBlockAt(m_road, crossing.end), tracks))
        {
            crossing.end += STEP;
            if (crossing.end > m_length || crossing.end - crossing.start > MAX_LENGTH)
                return false;
        }
        for (LevelCrossings::Range const& range : m_fixed)
        {
            if (crossing.start < range.end && crossing.end > range.start)
                return false;
        }

        // All of it must be on the ground
        float along = 0.f;
        for (size_t i = 1; i < m_road.size(); i++)
        {
            const float start = along;
            along += Flat(m_road[i].position).distance(Flat(m_road[i - 1].position));
            if (start < crossing.end && along > crossing.start && !(IsOnGround(m_road[i - 1]) && IsOnGround(m_road[i])))
                return false;
        }

        if (tracks.empty())
            return false;

        crossing.start_offset = place.height - this->GetHeight(crossing.start);
        crossing.end_offset = place.height - this->GetHeight(crossing.end);

        const Vector2 center = Flat(ProceduralJunction::GetBlockAt(m_road, (crossing.start + crossing.end) * 0.5f).position);
        const float radius = (crossing.end - crossing.start) * 0.5f + GetHalfWidth(ProceduralJunction::GetBlockAt(m_road, place.along));
        for (RailTrack const& track : tracks)
        {
            AddGrooves(track, center, radius, crossing.grooves);
        }
        return true;
    }

    bool AddRamps(LevelCrossing& crossing)
    {
        static const float SMOOTH_FACTOR = 1.5f; // The steepest part of `Smooth()`

        // The road may also end on the ramp
        float room_before = 1e6f, room_after = 1e6f;
        for (LevelCrossings::Range const& range : m_fixed)
        {
            if (range.end <= crossing.start) { room_before = std::min(room_before, crossing.start - range.end); }
            if (range.start >= crossing.end) { room_after = std::min(room_after, range.start - crossing.end); }
        }

        auto get_length = [](float offset) { return std::max(MIN_RAMP_LENGTH, std::abs(offset) / RAMP_SLOPE); };
        auto fits = [](float offset, float room) { return std::abs(offset) * SMOOTH_FACTOR <= room * MAX_RAMP_SLOPE; };
        if (!fits(crossing.start_offset, room_before) || !fits(crossing.end_offset, room_after))
            return false;

        crossing.ramp_start = crossing.start - std::min(get_length(crossing.start_offset), room_before);
        crossing.ramp_end = crossing.end + std::min(get_length(crossing.end_offset), room_after);

        if (!m_crossings.empty() && m_crossings.back().ramp_end > crossing.ramp_start) // Straight on to the next one
        {
            LevelCrossing& last = m_crossings.back();
            if (last.end > crossing.start || !fits(last.end_offset - crossing.start_offset, crossing.start - last.end))
                return false;

            last.ramp_end = crossing.start;
            crossing.ramp_start = last.end;
        }
        return true;
    }

    void AddSigns(LevelCrossing& crossing) const
    {
        for (bool forward : {true, false})
        {
            const float along = forward ? crossing.start - SIGN_DISTANCE : crossing.end + SIGN_DISTANCE;
            if (along < 0.f || along > m_length)
                continue;

            const ProceduralBlock block = ProceduralJunction::GetBlockAt(m_road, along);
            const float other_along = forward ? crossing.start : crossing.end;
            Vector3 direction = ProceduralJunction::GetBlockAt(m_road, other_along).position - block.position;
            direction.y = 0.f;
            direction.normalise();
            const Vector3 right = direction.crossProduct(Vector3::UNIT_Y);
            Vector3 position = block.position + right * (block.width * 0.5f + SIGN_SIDE);
            position.y = crossing.height;
            crossing.signs.push_back({ position, direction });
        }
    }

    std::vector<ProceduralBlock> const&       m_road;
    const float                               m_length;
    std::vector<LevelCrossings::Range> const& m_fixed;
    std::vector<RailTrack>                    m_tracks; //!< Near the road
    std::vector<Place>                        m_places; //!< Where the centre lines cross
    std::vector<LevelCrossing>                m_crossings;
};

} // namespace

std::vector<LevelCrossing> LevelCrossings::Find(std::vector<ProceduralBlock> const& road, std::vector<RailTrack> const& tracks, std::vector<Range> const& fixed)
{
    return Finder(road, tracks, fixed).Run();
}

std::vector<float> LevelCrossings::GetCuts(std::vector<LevelCrossing> const& crossings)
{
    static const int RAMP_PIECES = 6;

    std::vector<float> cuts;
    for (LevelCrossing const& crossing : crossings)
    {
        for (int i = 0; i <= RAMP_PIECES; i++)
        {
            const float part = static_cast<float>(i) / RAMP_PIECES;
            for (float along : { Ogre::Math::lerp(crossing.ramp_start, crossing.start, part), Ogre::Math::lerp(crossing.end, crossing.ramp_end, part) })
            {
                if (along > 0.f) { cuts.push_back(along); }
            }
        }
    }
    return cuts;
}

void LevelCrossings::Apply(std::vector<LevelCrossing> const& crossings, std::vector<ProceduralBlock>& road)
{
    static const float TOLERANCE = 0.02f; // See `ProceduralJunction::InsertBlocks()`

    float along = 0.f;
    Vector3 previous = road.empty() ? Vector3::ZERO : road[0].position;
    for (ProceduralBlock& block : road)
    {
        along += Flat(block.position).distance(Flat(previous));
        previous = block.position;

        float offset = 0.f;
        float level = 0.f; // 1 = like the rails, 0 = as the road was built
        for (size_t i = 0; i < crossings.size(); i++)
        {
            LevelCrossing const& c = crossings[i];
            if (along >= c.start - TOLERANCE && along <= c.end + TOLERANCE)
            {
                offset = c.height - block.position.y;
                level = 1.f;
            }
            else if (along > c.end && i + 1 < crossings.size() && crossings[i + 1].ramp_start <= c.end && along < crossings[i + 1].start)
            {
                const float part = Smooth((along - c.end) / (crossings[i + 1].start - c.end));
                offset = Ogre::Math::lerp(c.end_offset, crossings[i + 1].start_offset, part);
                level = 1.f;
            }
            else if (along > c.ramp_start && along < c.start && !(i > 0 && c.ramp_start <= crossings[i - 1].end))
            {
                level = Smooth((along - c.ramp_start) / (c.start - c.ramp_start));
                offset = c.start_offset * level;
            }
            else if (along > c.end && along < c.ramp_end)
            {
                level = Smooth((c.ramp_end - along) / (c.ramp_end - c.end));
                offset = c.end_offset * level;
            }
            if (level > 0.f)
                break;
        }
        if (level <= 0.f)
            continue;

        block.position.y += offset;
        Vector3 across = block.rotation * Vector3::UNIT_Z;
        across.y = 0.f;
        const Ogre::Quaternion upright = Vector3::UNIT_Z.getRotationTo(across.normalisedCopy(), Vector3::UNIT_Y);
        block.rotation = Ogre::Quaternion::nlerp(level, block.rotation, upright, /*shortestPath:*/true);
        if (block.type != RoadType::ROAD_FLAT)
        {
            block.bheight *= 1.f - level; // A kerb would be in the way of the trains
        }
    }
}

void LevelCrossings::Describe(std::vector<LevelCrossing> const& crossings, std::vector<float>& description)
{
    for (LevelCrossing const& c : crossings)
    {
        description.insert(description.end(), { c.start, c.end, c.ramp_start, c.ramp_end, c.height, c.start_offset, c.end_offset });
        for (RailGroove const& groove : c.grooves)
        {
            for (Vector2 const& corner : groove.corners) { description.insert(description.end(), { corner.x, corner.y }); }
        }
    }
}
