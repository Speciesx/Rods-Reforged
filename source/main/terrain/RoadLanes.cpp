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

#include "RoadLanes.h"

#include "ProceduralJunction.h"

#include <algorithm>
#include <cmath>
#include <limits>

using namespace RoR;
using Ogre::Vector2;
using Ogre::Vector3;

static const float FULL = 0.999f; // All four lanes are as wide as they get

float RoadLanes::GetEdgeStrip(ProceduralBlock const& block)
{
    return Ogre::Math::lerp(block.width, WIDTH_OF_TWO, block.lane_blend) * ProceduralJunction::EDGE_LINE_PART;
}

float RoadLanes::GetLaneLine(float width)
{
    return (width * 0.5f - WIDTH_OF_TWO * ProceduralJunction::EDGE_LINE_PART) * 0.5f;
}

void RoadLanes::SetLanes(ProceduralBlock& block, ProceduralPoint const& two, ProceduralPoint const& four, float progress)
{
    const float t = Ogre::Math::Clamp(progress, 0.f, 1.f);
    block.lane_blend = t * t * (3.f - 2.f * t);
    block.lane_line = GetLaneLine(four.width);
    block.width = Ogre::Math::lerp(two.width, four.width, block.lane_blend);
    block.bwidth = Ogre::Math::lerp(two.bwidth, four.bwidth, block.lane_blend);
    block.bheight = Ogre::Math::lerp(two.bheight, four.bheight, block.lane_blend);
}

// ------------------------------------
// Arrows: X to the right, Y forwards, in meters on a lane of the usual width

typedef std::vector<RoadLanes::Shape> ArrowShape;

static const float ARROW_LENGTH = 6.f;

static void AddStraightArrow(ArrowShape& arrow)
{
    arrow.push_back({ {-0.13f, 0.f}, {0.13f, 0.f}, {0.13f, 4.1f}, {-0.13f, 4.1f} });
    arrow.push_back({ {-0.48f, 4.1f}, {0.48f, 4.1f}, {0.f, 6.f} });
}

/// @param side 1 = right, -1 = left
/// @param height Of the middle of its tip
static void AddTurnArrow(ArrowShape& arrow, float side, float height)
{
    const float bend = height - 0.515f, low = height - 0.185f, high = height + 0.185f;
    arrow.push_back({ {-0.13f, 0.f}, {0.13f, 0.f}, {0.13f, bend}, {-0.13f, bend} });
    arrow.push_back({ {-0.13f * side, bend}, {0.13f * side, bend}, {0.4f * side, low}, {0.2f * side, high} });
    arrow.push_back({ {0.2f * side, high}, {0.4f * side, low}, {0.9f * side, low}, {0.9f * side, high} });
    arrow.push_back({ {0.85f * side, height - 0.715f}, {1.8f * side, height}, {0.85f * side, height + 0.715f} });
}

/// For the middle of a lane: as much room on its left as on its right
static void Center(ArrowShape& arrow)
{
    float left = std::numeric_limits<float>::max(), right = std::numeric_limits<float>::lowest();
    for (RoadLanes::Shape const& part : arrow)
    {
        for (Vector2 const& point : part) { left = std::min(left, point.x); right = std::max(right, point.x); }
    }
    for (RoadLanes::Shape& part : arrow)
    {
        for (Vector2& point : part) { point.x -= (left + right) * 0.5f; }
    }
}

static ArrowShape GetTurnArrow(float side, bool also_straight)
{
    static const float HEIGHT = 3.965f;
    static const float HEIGHT_BELOW_STRAIGHT = 2.2f; // Well below the other tip, from a car both are seen at a flat angle

    ArrowShape arrow;
    if (also_straight) { AddStraightArrow(arrow); }
    AddTurnArrow(arrow, side, also_straight ? HEIGHT_BELOW_STRAIGHT : HEIGHT);
    Center(arrow);
    return arrow;
}

/// Into the lane on the left
static ArrowShape GetMergeArrow()
{
    ArrowShape arrow = { { {-0.13f, 0.f}, {0.13f, 0.f}, {-1.12f, 4.8f}, {-1.42f, 4.65f} }, { {-1.87f, 3.9f}, {-1.8f, 6.4f}, {-0.52f, 4.45f} } };
    Center(arrow);
    return arrow;
}

// ------------------------------------

namespace {

/// Offsets are to the right of the way from the first to the last block
class LanePainter
{
public:
    LanePainter(std::vector<ProceduralBlock> const& blocks, std::vector<float> const& along):
        m_blocks(blocks), m_along(along), m_shapes(blocks.size()) {}

    /// `dash` = 0 for no gaps
    void AddLine(RoadLanes::Range range, float offset, float width, float dash = 0.f, float gap = 0.f)
    {
        if (dash <= 0.f)
        {
            this->AddStroke(range, offset, width);
            return;
        }
        for (float start = range.start; start < range.end; start += dash + gap)
        {
            this->AddStroke({ start, std::min(start + dash, range.end) }, offset, width);
        }
    }

    /// Of two lanes, over the dashes in the texture
    void AddCenterLine(RoadLanes::Range range)
    {
        for (size_t i = 1; i < m_blocks.size(); i++)
        {
            const RoadLanes::Range part = { std::max(range.start, m_along[i - 1]), std::min(range.end, m_along[i]) };
            if (part.end - part.start < 0.01f)
                continue;

            ProceduralBlock const& block = m_blocks[i];
            const Vector3 way = block.position - m_blocks[i - 1].position, side = block.rotation * Vector3::UNIT_Z;
            const float sign = Vector2(way.x, way.z).crossProduct(Vector2(side.x, side.z)) >= 0.f ? 1.f : -1.f;
            this->AddStroke(part, RoadLanes::CENTER_LINE_PLACE * block.width * sign, RoadLanes::CENTER_LINE_PART * block.width);
        }
    }

    /// @param is_forward Else it's for those who drive towards the start of the road
    void AddArrow(ArrowShape const& arrow, float place, float offset, float scale, bool is_forward)
    {
        static const float REACH = 8.f;

        Vector2 position, forward;
        if (!this->GetPlace(place, offset, position, forward))
            return;

        if (!is_forward) { forward = -forward; }
        const Vector2 right(-forward.y, forward.x);
        for (RoadLanes::Shape const& part : arrow)
        {
            RoadLanes::Shape shape;
            for (Vector2 const& point : part) { shape.push_back(position + right * (point.x * scale) + forward * (point.y * scale)); }
            for (size_t i = 1; i < m_blocks.size(); i++)
            {
                if (m_along[i] > place - REACH && m_along[i - 1] < place + REACH) { m_shapes[i].push_back(shape); }
            }
        }
    }

    std::vector<std::vector<RoadLanes::Shape>> const& GetShapes() const { return m_shapes; }

private:
    /// To the right, from the centre line at this block
    static Vector2 GetRight(ProceduralBlock const& block, Vector2 const& way)
    {
        const Vector3 side = block.rotation * Vector3::UNIT_Z;
        const Vector2 right(side.x, side.z);
        return way.crossProduct(right) >= 0.f ? right : -right;
    }

    bool GetPlace(float place, float offset, Vector2& position, Vector2& forward) const
    {
        for (size_t i = 1; i < m_blocks.size(); i++)
        {
            const float length = m_along[i] - m_along[i - 1];
            if (length < 0.001f || place < m_along[i - 1] || place > m_along[i])
                continue;

            const Vector2 a(m_blocks[i - 1].position.x, m_blocks[i - 1].position.z), b(m_blocks[i].position.x, m_blocks[i].position.z);
            const float progress = (place - m_along[i - 1]) / length;
            const Vector2 right = Ogre::Math::lerp(GetRight(m_blocks[i - 1], b - a), GetRight(m_blocks[i], b - a), progress);
            position = a + (b - a) * progress + right * offset;
            forward = Vector2(right.y, -right.x).normalisedCopy();
            return true;
        }
        return false;
    }

    /// Follows the road, like its mesh
    void AddStroke(RoadLanes::Range range, float offset, float width)
    {
        for (size_t i = 1; i < m_blocks.size(); i++)
        {
            const float start = m_along[i - 1], length = m_along[i] - start;
            const float from = std::max(range.start, start), to = std::min(range.end, m_along[i]);
            if (length < 0.001f || to - from < 0.01f)
                continue;

            const Vector2 a(m_blocks[i - 1].position.x, m_blocks[i - 1].position.z), b(m_blocks[i].position.x, m_blocks[i].position.z);
            const Vector2 right_a = GetRight(m_blocks[i - 1], b - a), right_b = GetRight(m_blocks[i], b - a);
            auto get_point = [&](float place, float side)
            {
                const Vector2 at_a = a + right_a * side, at_b = b + right_b * side;
                return at_a + (at_b - at_a) * ((place - start) / length);
            };
            const float left = offset - width * 0.5f, right = offset + width * 0.5f;
            m_shapes[i].push_back({ get_point(from, left), get_point(to, left), get_point(to, right), get_point(from, right) });
        }
    }

    std::vector<ProceduralBlock> const&        m_blocks;
    std::vector<float> const&                  m_along;
    std::vector<std::vector<RoadLanes::Shape>> m_shapes;
};

/// A part of the road with four lanes, also where it gets that wide
struct WidePart
{
    RoadLanes::Range all, full; //!< Meters along the road
    float lane_line = 0.f;
    float outer_width = 0.f;    //!< Of the lanes at the sides
};

} // namespace

static std::vector<WidePart> FindWideParts(std::vector<ProceduralBlock> const& blocks, std::vector<float> const& along, RoadLanes::Range road)
{
    std::vector<WidePart> parts;
    bool is_wide = false;
    for (size_t i = 1; i < blocks.size(); i++)
    {
        ProceduralBlock const& a = blocks[i - 1];
        ProceduralBlock const& b = blocks[i];
        if (along[i] <= road.start || along[i - 1] >= road.end)
            continue;

        const bool was_wide = is_wide;
        is_wide = std::max(a.lane_line, b.lane_line) > 0.f;
        if (!is_wide)
            continue;

        if (!was_wide) { parts.push_back({ { along[i - 1], along[i] }, { 1e6f, -1e6f } }); }
        WidePart& part = parts.back();
        part.all.end = along[i];
        for (size_t j : { i - 1, i })
        {
            if (blocks[j].lane_blend < FULL)
                continue;
            part.full = { std::min(part.full.start, along[j]), std::max(part.full.end, along[j]) };
            part.lane_line = blocks[j].lane_line;
            part.outer_width = blocks[j].width * 0.5f - RoadLanes::GetEdgeStrip(blocks[j]) - blocks[j].lane_line;
        }
    }
    parts.erase(std::remove_if(parts.begin(), parts.end(), [](WidePart const& part) { return part.full.start > part.full.end; }), parts.end());
    for (WidePart& part : parts)
    {
        part.all = { std::max(part.all.start, road.start), std::min(part.all.end, road.end) };
        part.full = { std::max(part.full.start, road.start), std::min(part.full.end, road.end) };
    }
    return parts;
}

static std::vector<RoadLanes::Range> CutOpenings(RoadLanes::Range range, std::vector<RoadLanes::Range> const& openings)
{
    std::vector<RoadLanes::Range> parts = { range };
    for (RoadLanes::Range const& opening : openings)
    {
        std::vector<RoadLanes::Range> rest;
        for (RoadLanes::Range const& part : parts)
        {
            if (opening.end <= part.start || opening.start >= part.end)
            {
                rest.push_back(part);
                continue;
            }
            if (opening.start > part.start) { rest.push_back({ part.start, opening.start }); }
            if (opening.end < part.end) { rest.push_back({ opening.end, part.end }); }
        }
        parts.swap(rest);
    }
    return parts;
}

std::vector<std::vector<RoadLanes::Shape>> RoadLanes::ComputeMarkings(std::vector<ProceduralBlock> const& blocks, std::vector<float> const& along,
    Range road, std::vector<Range> const& openings, std::array<JoinedEnd, 2> const& ends)
{
    static const float SOLID_BEFORE_WIDENING = 15.f; // The centre line with two lanes
    static const float SOLID_AT_JUNCTION = 17.5f;    // Ends with the second dash of the texture
    static const float LANE_SOLID = 14.f;            // At a junction, for those who wait there
    static const float SHORT_DASH = 1.5f;            // Where a lane begins
    static const float SHORT_DASHES_PART = 0.35f;    // Of the widening
    static const float TURN_ARROW_PLACE = 16.f;      // Its rear end, from the junction
    static const float MERGE_ARROW_PLACES[] = { 12.f, 25.f }; // Before the lane ends

    LanePainter painter(blocks, along);
    const std::vector<WidePart> parts = FindWideParts(blocks, along, road);

    auto add_center_line = [&](Range range)
    {
        for (Range const& part : CutOpenings(range, openings)) { painter.AddCenterLine(part); }
    };

    for (WidePart const& part : parts)
    {
        for (Range const& range : CutOpenings(part.all, openings))
        {
            painter.AddLine(range, DOUBLE_LINE_OFFSET, DOUBLE_LINE_WIDTH);
            painter.AddLine(range, -DOUBLE_LINE_OFFSET, DOUBLE_LINE_WIDTH);
        }

        const float scale = std::min(1.f, std::min(part.lane_line, part.outer_width) / GetLaneLine(WIDTH_OF_FOUR));
        const float outer_lane = part.lane_line + part.outer_width * 0.5f;
        std::array<Range, 2> lane_lines = { part.full, part.full }; // On the left and right side of the way
        const float full_length = part.full.end - part.full.start;
        for (bool is_start : { true, false })
        {
            JoinedEnd const& end = ends[is_start ? 0 : 1];
            const float inwards = is_start ? 1.f : -1.f; // Into the part with four lanes
            const float border = is_start ? part.full.start : part.full.end;
            const float widening = is_start ? part.full.start - part.all.start : part.all.end - part.full.end;
            const float side_in = is_start ? 1.f : -1.f; // Of those who drive into this part, the others come towards the end
            auto make_range = [inwards](float from, float to) { return inwards > 0.f ? Range{ from, to } : Range{ to, from }; };

            if (widening > 0.1f)
            {
                const float short_dashes = std::floor(widening * SHORT_DASHES_PART / (SHORT_DASH * 2.f)) * SHORT_DASH * 2.f;
                if (short_dashes > 0.f) // Then a gap, and the long ones
                {
                    painter.AddLine(make_range(border - inwards * short_dashes, border - inwards * SHORT_DASH), side_in * part.lane_line,
                        LANE_LINE_WIDTH, SHORT_DASH, SHORT_DASH);
                }
                for (float place : MERGE_ARROW_PLACES)
                {
                    if (place + ARROW_LENGTH < full_length)
                        painter.AddArrow(GetMergeArrow(), border + inwards * (place + ARROW_LENGTH * scale), -side_in * outer_lane, scale, !is_start);
                }
                const float outside = border - inwards * widening;
                const Range before = make_range(std::max(road.start, std::min(road.end, outside - inwards * SOLID_BEFORE_WIDENING)), outside);
                if (before.end - before.start > 0.1f) { add_center_line(before); }
            }
            else if (end.is_joined && !end.is_fork && full_length > LANE_SOLID)
            {
                // Coming towards the junction: the lanes are fixed
                const float solid_end = border + inwards * LANE_SOLID;
                painter.AddLine(make_range(border, solid_end), -side_in * part.lane_line, LANE_LINE_WIDTH);
                Range& lane_line = lane_lines[is_start ? 0 : 1];
                (is_start ? lane_line.start : lane_line.end) = solid_end + inwards * LANE_DASH;
                if (full_length > TURN_ARROW_PLACE + 2.f)
                {
                    painter.AddArrow(GetTurnArrow(-1.f, end.is_crossing), border + inwards * TURN_ARROW_PLACE, -side_in * part.lane_line * 0.5f, scale, !is_start);
                    painter.AddArrow(GetTurnArrow(1.f, end.is_crossing), border + inwards * TURN_ARROW_PLACE, -side_in * outer_lane, scale, !is_start);
                }
            }
        }
        for (int i = 0; i < 2; i++)
        {
            if (lane_lines[i].end > lane_lines[i].start)
                painter.AddLine(lane_lines[i], (i == 0 ? -1.f : 1.f) * part.lane_line, LANE_LINE_WIDTH, LANE_DASH, LANE_GAP);
        }
    }

    // Two lanes which end at four
    for (bool is_start : { true, false })
    {
        JoinedEnd const& end = ends[is_start ? 0 : 1];
        if (!end.is_joined || end.is_fork || !end.is_main_wide)
            continue;

        Range range = is_start ? Range{ road.start, std::min(road.end, road.start + SOLID_AT_JUNCTION) }
            : Range{ std::max(road.start, road.end - SOLID_AT_JUNCTION), road.end };
        for (WidePart const& part : parts)
        {
            if (is_start && part.all.end > range.start) { range.end = std::min(range.end, part.all.start); }
            if (!is_start && part.all.start < range.end) { range.start = std::max(range.start, part.all.end); }
        }
        if (range.end - range.start > 0.1f) { add_center_line(range); }
    }
    return painter.GetShapes();
}
