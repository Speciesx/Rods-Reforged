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

#include "RiverShape.h"

#include <OgreMath.h>

#include <algorithm>
#include <cmath>
#include <istream>
#include <ostream>
#include <type_traits>

using namespace RoR;
using Ogre::Math;
using Ogre::Vector2;
using Ogre::Vector3;

static const float SECTION_LENGTH = 1.5f;
static const float SMOOTHING_LENGTH = 15.f;  //!< To both sides: small bumps of the ground don't show in the bed
static const float BANK_LENGTH = 40.f;       //!< Then it gets steeper ...
static const float MAX_BANK_LENGTH = 80.f;   //!< ... and ends here at the latest
static const float EDGE_MARGIN = 3.f;        //!< The ground isn't known everywhere
static const float BANK_ROUGHNESS = 0.18f;   //!< Part of the distance to the bed
static const float MAX_BANK_ROUGHNESS = 2.f;
static const float BANK_ROUNDING = 0.25f;    //!< How much of the soft edge is missing at the top

/// Where in its pattern the river is; each has its own rhythm
enum RiverPattern { PATTERN_WIDTH_LEFT, PATTERN_WIDTH_RIGHT, PATTERN_ANGLE_LEFT, PATTERN_ANGLE_RIGHT, PATTERN_COUNT };

/// 0 - 1, always the same for the same numbers
static float GetRandom(int index, int pattern, uint32_t seed)
{
    uint32_t h = seed * 0x9E3779B1u + static_cast<uint32_t>(index) * 0x85EBCA77u + static_cast<uint32_t>(pattern) * 0xC2B2AE3Du;
    h = (h ^ (h >> 15)) * 0x2C1B3C6Du;
    h = (h ^ (h >> 12)) * 0x297A2D39u;
    return static_cast<float>((h ^ (h >> 15)) & 0xFFFFFFu) / 0xFFFFFF;
}

static float Smooth(float t)
{
    t = Math::Clamp(t, 0.f, 1.f);
    return t * t * (3.f - 2.f * t);
}

template <class GetValue>
static float InterpolateSteps(float x, GetValue get_value)
{
    const float index = std::floor(x);
    return Math::lerp(get_value(static_cast<int>(index)), get_value(static_cast<int>(index) + 1), Smooth(x - index));
}

/// Goes up and down between 0 and 1, `spacing` meters each, but never the same way twice
static float GetPattern(float along, float spacing, int pattern, uint32_t seed)
{
    const float x = along / spacing + GetRandom(-1000, pattern, seed) * 2.f;
    const float warp = InterpolateSteps(x / 3.f, [&](int i) { return GetRandom(i, pattern + PATTERN_COUNT, seed) - 0.5f; });
    const float wave = InterpolateSteps(x + warp, [&](int i)
    {
        const float random = GetRandom(i, pattern, seed) * 0.35f;
        return (i % 2 == 0) ? random : 1.f - random;
    });
    const float detail = InterpolateSteps(x * 4.f, [&](int i) { return GetRandom(i, pattern + 2 * PATTERN_COUNT, seed) - 0.5f; });
    return Math::Clamp(wave + detail * 0.08f, 0.f, 1.f);
}

float RoR::GetGroundNoise(float x, float z, float length)
{
    auto get_octave = [](float at_x, float at_z, int pattern)
    {
        const float column = std::floor(at_x), row = std::floor(at_z);
        auto get_corner = [&](int c, int r) { return GetRandom(static_cast<int>(column) + c, pattern, static_cast<uint32_t>(static_cast<int>(row) + r)); };
        const float part_x = Smooth(at_x - column), part_z = Smooth(at_z - row);
        return Math::lerp(Math::lerp(get_corner(0, 0), get_corner(1, 0), part_x), Math::lerp(get_corner(0, 1), get_corner(1, 1), part_x), part_z) * 2.f - 1.f;
    };
    // The second one is turned, so that no grid shows
    const float other_x = (x * 0.8f - z * 0.6f) * 2.7f, other_z = (x * 0.6f + z * 0.8f) * 2.7f;
    return get_octave(x / length, z / length, 100) * 0.65f + get_octave(other_x / length, other_z / length, 101) * 0.35f;
}

static float GetStretchedLength(float beside) //!< As if the bank had the same slope everywhere
{
    if (beside <= BANK_LENGTH)
        return std::max(0.f, beside);
    const float rest = std::min((beside - BANK_LENGTH) / (MAX_BANK_LENGTH - BANK_LENGTH), 0.99f);
    return BANK_LENGTH + (beside - BANK_LENGTH) / (1.f - rest);
}

/// How far the lower bank is above the water, at least
static float GetFreeboard(float depth)
{
    return std::min(depth * 0.25f, 0.5f);
}

float RiverHit::GetBankHeight() const
{
    return bed + GetStretchedLength(beside) * slope;
}

float RiverHit::GetBankPart(float ground) const
{
    return Math::Clamp((this->GetBankHeight() - bed) / std::max(ground - bed, 0.01f), 0.f, 1.f);
}

float RiverHit::Carve(float ground, float soft_edge) const
{
    static const float ROUNDNESS = 0.5f; // Hollow at the foot, bulging at the top

    if (!this->IsNear() || ground <= bed)
        return ground;

    const float bank = this->GetBankHeight();
    const float rounding = std::min(soft_edge * slope, ground - bed); // Doesn't reach down to the bed
    const float part = (rounding > 0.01f) ? std::max(0.f, 1.f - std::abs(ground - bank) / rounding) : 0.f;
    const float bank_part = this->GetBankPart(ground);
    return bed + (ground - bed) * Math::lerp(bank_part, Smooth(bank_part), ROUNDNESS) - part * part * rounding * BANK_ROUNDING;
}

RiverGrid RiverGrid::Crop(float left, float top, float step_x, float step_z, int size, Vector2 const& area_min, Vector2 const& area_max)
{
    auto crop = [size](float a, float b, int& first, int& count)
    {
        first = Math::Clamp(static_cast<int>(std::floor(std::min(a, b))), 0, size);
        count = std::max(0, Math::Clamp(static_cast<int>(std::ceil(std::max(a, b))) + 1, 0, size) - first);
    };
    RiverGrid grid = { left, top, step_x, step_z, 0, 0, 0, 0 };
    crop((area_min.x - left) / step_x, (area_max.x - left) / step_x, grid.first_column, grid.columns);
    crop((area_min.y - top) / step_z, (area_max.y - top) / step_z, grid.first_row, grid.rows);
    return grid;
}

/// Centripetal Catmull-Rom spline: goes through all points without loops or overshooting
static Vector2 GetCurvePoint(std::array<Vector2, 4> const& p, float part)
{
    std::array<float, 4> t = { 0.f };
    for (int i = 1; i < 4; i++) { t[i] = t[i - 1] + std::sqrt(std::max(p[i - 1].distance(p[i]), 0.01f)); }

    const float at = Math::lerp(t[1], t[2], part);
    auto mix = [at](Vector2 const& a, Vector2 const& b, float ta, float tb) { return a + (b - a) * ((at - ta) / (tb - ta)); };
    const Vector2 a1 = mix(p[0], p[1], t[0], t[1]), a2 = mix(p[1], p[2], t[1], t[2]), a3 = mix(p[2], p[3], t[2], t[3]);
    return mix(mix(a1, a2, t[0], t[2]), mix(a2, a3, t[1], t[3]), t[1], t[2]);
}

/// The mean of what is within the same distance to both sides, so the ends keep their value
static std::vector<float> SmoothAlong(std::vector<RiverSection> const& sections, std::vector<float> const& values)
{
    const int count = static_cast<int>(values.size());
    std::vector<float> smoothed(count);
    for (int i = 0; i < count; i++)
    {
        float sum = values[i];
        int num = 1;
        for (int k = 1; i - k >= 0 && i + k < count
            && sections[i].along - sections[i - k].along < SMOOTHING_LENGTH && sections[i + k].along - sections[i].along < SMOOTHING_LENGTH; k++)
        {
            sum += values[i - k] + values[i + k];
            num += 2;
        }
        smoothed[i] = sum / num;
    }
    return smoothed;
}

/// Lets the values go over into each other, but never above any of them
static std::vector<float> SmoothBelow(std::vector<RiverSection> const& sections, std::vector<float> const& values)
{
    const int count = static_cast<int>(values.size());
    std::vector<float> lowest = values;
    for (int i = 0; i < count; i++)
    {
        for (int k = i - 1; k >= 0 && sections[i].along - sections[k].along < SMOOTHING_LENGTH; k--) { lowest[i] = std::min(lowest[i], values[k]); }
        for (int k = i + 1; k < count && sections[k].along - sections[i].along < SMOOTHING_LENGTH; k++) { lowest[i] = std::min(lowest[i], values[k]); }
    }
    return SmoothAlong(sections, lowest);
}

static Vector2 GetPlaceBeside(RiverSection const& section, int side, float distance)
{
    const Vector2 outwards = Vector2(section.direction.y, -section.direction.x) * (side == 0 ? 1.f : -1.f);
    return Vector2(section.position.x, section.position.z) + outwards * distance;
}

RiverShape::RiverShape(std::vector<Vector2> const& points, RiverSettings const& settings, uint32_t seed, std::vector<float> const& marks, Surroundings const* surroundings)
{
    this->ComputeCourse(points);
    for (size_t i = 1; i < m_point_sections.size(); i++)
    {
        const float start = m_sections[m_point_sections[i - 1]].along;
        const float length = std::max(m_sections[m_point_sections[i]].along - start, 0.01f);
        for (int k = m_point_sections[i - 1]; k <= m_point_sections[i]; k++)
        {
            m_sections[k].mark = Math::lerp(marks[i - 1], marks[i], (m_sections[k].along - start) / length);
        }
    }

    // Wide rivers change more slowly
    const float spacing = Math::Clamp(settings.width.to * 3.f, 40.f, 150.f);
    for (RiverSection& section : m_sections)
    {
        auto get_value = [&](RiverRange const& range, RiverPattern pattern, float spacing_factor)
        {
            return Math::lerp(range.from, range.to, GetPattern(section.mark, spacing * spacing_factor, pattern, seed));
        };
        section.half_width = { get_value(settings.width, PATTERN_WIDTH_LEFT, 1.f) * 0.5f, get_value(settings.width, PATTERN_WIDTH_RIGHT, 1.15f) * 0.5f };
        section.edge = section.half_width;
    }
    this->ComputeBanks(settings, spacing, seed);

    if (!surroundings)
        return;

    this->ComputeHeights(settings, surroundings->get_natural_ground);
    for (RiverShape const* main : surroundings->main_rivers)
    {
        this->JoinRiver(*main);
    }
    for (RiverShape const* other : surroundings->other_rivers)
    {
        m_open_ends[0] |= other->Locate(points.front()).hit.beside < 0.f;
        m_open_ends[1] |= other->Locate(points.back()).hit.beside < 0.f;
    }
    this->ComputeEdges(settings, surroundings->get_ground);
    this->ComputeWater(settings);
    this->KeepWaterBetweenBanks(settings, surroundings->get_ground);
    for (RiverShape const* main : surroundings->main_rivers)
    {
        this->JoinWater(*main);
    }
}

template <class T>
static void WriteList(std::ostream& stream, std::vector<T> const& list)
{
    static_assert(std::is_trivially_copyable<T>::value, "Is written as it is in the memory");
    const uint32_t count = static_cast<uint32_t>(list.size());
    stream.write(reinterpret_cast<const char*>(&count), sizeof(count));
    stream.write(reinterpret_cast<const char*>(list.data()), static_cast<std::streamsize>(count * sizeof(T)));
}

template <class T>
static bool ReadList(std::istream& stream, std::vector<T>& list)
{
    static const uint32_t MAX_COUNT = 1000000;
    uint32_t count = 0;
    if (!stream.read(reinterpret_cast<char*>(&count), sizeof(count)) || count > MAX_COUNT)
        return false;
    list.resize(count);
    return count == 0 || stream.read(reinterpret_cast<char*>(list.data()), static_cast<std::streamsize>(count * sizeof(T))).good();
}

void RiverShape::Write(std::ostream& stream) const
{
    WriteList(stream, m_sections);
    WriteList(stream, m_point_sections);
    WriteList(stream, m_water_heights);
    const std::array<int32_t, 3> rest = { m_open_ends[0], m_open_ends[1], m_flow };
    stream.write(reinterpret_cast<const char*>(rest.data()), sizeof(rest));
}

bool RiverShape::Read(std::istream& stream, bool has_water)
{
    std::array<int32_t, 3> rest = {};
    if (!ReadList(stream, m_sections) || !ReadList(stream, m_point_sections)
        || (has_water && (!ReadList(stream, m_water_heights) || m_water_heights.size() != m_sections.size()))
        || !stream.read(reinterpret_cast<char*>(rest.data()), sizeof(rest)))
        return false;

    m_open_ends = { rest[0] != 0, rest[1] != 0 };
    m_flow = rest[2];
    const int count = static_cast<int>(m_sections.size());
    return count > 1 && std::all_of(m_point_sections.begin(), m_point_sections.end(), [count](int section) { return section >= 0 && section < count; });
}

void RiverShape::ComputeBanks(RiverSettings const& settings, float spacing, uint32_t seed)
{
    static const float BEND_LENGTH = 12.f; // To both sides; a bend begins and ends gradually

    // Length per height changes evenly; flat banks would end in spikes if the angle did
    const float flat_run = 1.f / std::tan(Math::DegreesToRadians(settings.angle.from));
    const float steep_run = 1.f / std::tan(Math::DegreesToRadians(settings.angle.to));
    const float tight_radius = std::max(40.f, settings.width.to * 3.f);
    const int count = static_cast<int>(m_sections.size());
    int before = 0, after = 0;
    std::vector<float> bends(count); // 1: tight, to the right in the direction of the river (`slope[1]`)
    std::vector<float> places;
    for (RiverSection const& section : m_sections) { places.push_back(section.along); }
    for (int i = 0; i < count; i++)
    {
        while (places[i] - places[before] > BEND_LENGTH) { before++; }
        while (after + 1 < count && places[after + 1] - places[i] < BEND_LENGTH) { after++; }
        Vector2 const& from = m_sections[before].direction;
        Vector2 const& to = m_sections[after].direction;
        const float turn = std::atan2(from.crossProduct(to), from.dotProduct(to));
        bends[i] = Math::Clamp(turn / std::max(places[after] - places[before], 1.f) * tight_radius, -1.f, 1.f);
    }
    bends = SmoothAlong(m_sections, bends);
    for (int i = 0; i < count; i++)
    {
        for (int side = 0; side < 2; side++)
        {
            const float outside = bends[i] * (side == 0 ? 0.5f : -0.5f);
            const float pattern = GetPattern(m_sections[i].mark, spacing * (side == 0 ? 1.3f : 1.5f), side == 0 ? PATTERN_ANGLE_LEFT : PATTERN_ANGLE_RIGHT, seed);
            const float steepness = Math::Clamp(0.5f + outside + (pattern - 0.5f) * (1.f - std::abs(outside)), 0.f, 1.f);
            m_sections[i].slope[side] = 1.f / Math::lerp(flat_run, steep_run, steepness);
        }
    }
}

void RiverShape::ComputeCourse(std::vector<Vector2> const& points)
{
    const int last = static_cast<int>(points.size()) - 1;
    auto add_section = [this](Vector2 const& place)
    {
        RiverSection section;
        section.position = Vector3(place.x, 0.f, place.y);
        if (!m_sections.empty())
        {
            Vector3 const& previous = m_sections.back().position;
            section.along = m_sections.back().along + place.distance(Vector2(previous.x, previous.z));
        }
        m_sections.push_back(section);
    };

    add_section(points[0]);
    m_point_sections.push_back(0);
    for (int i = 1; i <= last; i++)
    {
        Vector2 const& a = points[i - 1];
        Vector2 const& b = points[i];
        const std::array<Vector2, 4> corners = { (i > 1) ? points[i - 2] : a * 2.f - b, a, b, (i < last) ? points[i + 1] : b * 2.f - a };
        const int steps = std::max(1, static_cast<int>(std::ceil(a.distance(b) / SECTION_LENGTH)));
        for (int step = 1; step <= steps; step++)
        {
            add_section(GetCurvePoint(corners, static_cast<float>(step) / steps));
        }
        m_point_sections.push_back(static_cast<int>(m_sections.size()) - 1);
    }

    const int last_section = static_cast<int>(m_sections.size()) - 1;
    for (int i = 0; i <= last_section; i++)
    {
        const Vector3 path = m_sections[std::min(i + 1, last_section)].position - m_sections[std::max(i - 1, 0)].position;
        m_sections[i].direction = Vector2(path.x, path.z).normalisedCopy();
    }
}

void RiverShape::ComputeHeights(RiverSettings const& settings, GetHeight const& get_ground)
{
    static const float CLEARLY_HIGHER = 0.5f; // On flat ground the river flows as it was drawn

    std::vector<float> heights;
    for (int i = 0; i < static_cast<int>(m_sections.size()); i++)
    {
        RiverSection& section = m_sections[i];
        section.ground = get_ground(section.position.x, section.position.z);
        float height = section.ground;
        for (int side = 0; side < 2 && settings.water.exists; side++) // Across a slope, the bed must be deep enough for the lower bank to hold the water
        {
            const float depth = this->GetDepth(settings, i);
            const float bank_height = std::min(depth, depth * settings.water.level + GetFreeboard(depth) + settings.soft_edge * section.slope[side] * BANK_ROUNDING);
            const Vector2 edge = GetPlaceBeside(section, side, section.half_width[side] + bank_height / section.slope[side]);
            height = std::min(height, get_ground(edge.x, edge.y) + depth - bank_height);
        }
        heights.push_back(height);
    }

    std::vector<float> surface = SmoothAlong(m_sections, heights);
    if (settings.only_downhill)
    {
        const bool is_start_higher = surface.front() + CLEARLY_HIGHER >= surface.back();
        m_flow = is_start_higher ? 1 : -1;
        if (!is_start_higher) { std::reverse(surface.begin(), surface.end()); }
        for (size_t i = 1; i < surface.size(); i++) { surface[i] = std::min(surface[i], surface[i - 1]); }
        if (!is_start_higher) { std::reverse(surface.begin(), surface.end()); }
        surface = SmoothAlong(m_sections, surface);
    }
    for (size_t i = 0; i < m_sections.size(); i++)
    {
        m_sections[i].position.y = surface[i] - this->GetDepth(settings, static_cast<int>(i));
    }
}

float RiverShape::GetDepth(RiverSettings const& settings, int section) const
{
    const float part = m_sections[section].along / std::max(this->GetLength(), 0.01f);
    return Math::lerp(settings.depth.from, settings.depth.to, (m_flow < 0) ? 1.f - part : part);
}

void RiverShape::ComputeWater(RiverSettings const& settings)
{
    m_water_heights.clear();
    for (int i = 0; i < static_cast<int>(m_sections.size()); i++)
    {
        m_water_heights.push_back(m_sections[i].position.y + this->GetDepth(settings, i) * settings.water.level);
    }
}

void RiverShape::KeepWaterBetweenBanks(RiverSettings const& settings, GetHeight const& get_ground)
{
    static const float STEP = 1.f, MIN_DEPTH = 0.15f;

    const int count = static_cast<int>(m_sections.size());
    std::vector<float> depths;
    for (int i = 0; i < count; i++)
    {
        RiverSection const& section = m_sections[i];
        float depth = m_water_heights[i] - section.position.y;
        for (int side = 0; side < 2; side++)
        {
            float top = section.position.y; // Of the bank as it will be dug
            for (float beside = 0.f; beside <= section.edge[side] - section.half_width[side]; beside += STEP)
            {
                const Vector2 place = GetPlaceBeside(section, side, section.half_width[side] + beside);
                const RiverHit hit = { beside, section.position.y, section.slope[side] };
                top = std::max(top, hit.Carve(get_ground(place.x, place.y), settings.soft_edge));
            }
            depth = std::min(depth, top - GetFreeboard(this->GetDepth(settings, i)) - section.position.y);
        }
        depths.push_back(depth);
    }
    depths = SmoothBelow(m_sections, depths); // No steps
    for (int i = 0; i < count; i++) { m_water_heights[i] = m_sections[i].position.y + depths[i]; }
    for (int i = 1; i < count && m_flow != 0; i++)
    {
        const int here = (m_flow > 0) ? i : count - 1 - i;
        m_water_heights[here] = std::min(m_water_heights[here], m_water_heights[here - m_flow]);
    }
    for (int i = 0; i < count; i++)
    {
        m_water_heights[i] = std::max(m_water_heights[i], m_sections[i].position.y + MIN_DEPTH);
    }
}

RiverShape::Place RiverShape::Locate(Vector2 const& position) const
{
    Place nearest;
    float nearest_distance2 = std::numeric_limits<float>::max();
    for (size_t i = 1; i < m_sections.size(); i++)
    {
        RiverSection const& a = m_sections[i - 1];
        RiverSection const& b = m_sections[i];
        const Vector2 start(a.position.x, a.position.z);
        const Vector2 path = Vector2(b.position.x, b.position.z) - start;
        const float part = Math::Clamp((position - start).dotProduct(path) / std::max(path.squaredLength(), 0.0001f), 0.f, 1.f);
        const Vector2 middle = start + path * part;
        const float distance2 = middle.squaredDistance(position);
        if (distance2 >= nearest_distance2)
            continue;

        nearest_distance2 = distance2;
        const float distance = std::sqrt(distance2);
        const int side = (Math::lerp(a.direction, b.direction, part).crossProduct(position - middle) > 0.f) ? 1 : 0;
        nearest.middle = middle;
        nearest.hit = { distance - Math::lerp(a.half_width[side], b.half_width[side], part), Math::lerp(a.position.y, b.position.y, part),
            Math::lerp(a.slope[side], b.slope[side], part) };
        nearest.hit.water = m_water_heights.empty() ? nearest.hit.bed : Math::lerp(m_water_heights[i - 1], m_water_heights[i], part);
        nearest.is_inside = distance < Math::lerp(a.edge[side], b.edge[side], part);
    }
    return nearest;
}

std::vector<RiverShape::Place> RiverShape::LocateSections(RiverShape const& main) const
{
    std::vector<Place> places;
    for (RiverSection const& section : m_sections) { places.push_back(main.Locate(Vector2(section.position.x, section.position.z))); }
    return places;
}

void RiverShape::JoinRiver(RiverShape const& main)
{
    std::vector<float> beds;
    for (RiverSection const& section : m_sections) { beds.push_back(section.position.y); }
    this->JoinHeights(beds, this->LocateSections(main), &RiverHit::bed);
    for (size_t i = 0; i < m_sections.size(); i++) { m_sections[i].position.y = beds[i]; }
}

void RiverShape::JoinWater(RiverShape const& main)
{
    this->JoinHeights(m_water_heights, this->LocateSections(main), &RiverHit::water);
    for (size_t i = 0; i < m_sections.size(); i++) { m_water_heights[i] = std::max(m_water_heights[i], m_sections[i].position.y); }
}

void RiverShape::JoinHeights(std::vector<float>& heights, std::vector<Place> const& places, float RiverHit::* main_height) const
{
    static const float LENGTH = 20.f;       //!< In which the height goes over to the other one
    static const float LENGTH_PER_HEIGHT = 15.f;

    const std::vector<float> old_heights = heights;
    const int count = static_cast<int>(m_sections.size());

    auto is_joined = [&places](int i) { return places[i].hit.beside < 0.f; };
    auto fade_out = [&](int from, int step) // From the edge of the other river along this one
    {
        const float target = places[from].hit.*main_height;
        const float offset = target - old_heights[from];
        const bool is_upstream = step == -m_flow;
        if (m_flow != 0 && is_upstream == (offset > 0.f)) // Going back to the old height would be uphill
        {
            for (int i = from + step; i >= 0 && i < count && !is_joined(i); i += step)
            {
                heights[i] = is_upstream ? std::max(heights[i], target) : std::min(heights[i], target);
            }
            return;
        }
        const float length = std::max(LENGTH, std::abs(offset) * LENGTH_PER_HEIGHT);
        for (int i = from + step; i >= 0 && i < count && !is_joined(i); i += step)
        {
            const float distance = std::abs(m_sections[i].along - m_sections[from].along);
            if (distance > length)
                break;
            heights[i] += offset * Smooth(1.f - distance / length);
        }
    };
    for (int i = 0; i < count; i++)
    {
        if (!is_joined(i))
            continue;

        heights[i] = places[i].hit.*main_height;
        if (i > 0 && !is_joined(i - 1)) { fade_out(i, -1); }
        if (i < count - 1 && !is_joined(i + 1)) { fade_out(i, 1); }
    }
}

void RiverShape::ComputeEdges(RiverSettings const& settings, GetHeight const& get_ground)
{
    static const float STEP = 1.f;

    for (RiverSection& section : m_sections)
    {
        for (int side = 0; side < 2; side++)
        {
            RiverHit hit = { 0.f, section.position.y, section.slope[side] };
            for (; hit.beside < MAX_BANK_LENGTH; hit.beside += STEP)
            {
                const Vector2 place = GetPlaceBeside(section, side, section.half_width[side] + hit.beside);
                const float ground = get_ground(place.x, place.y);
                if (hit.GetBankHeight() >= ground + settings.soft_edge * hit.slope)
                    break;
            }
            section.edge[side] = section.half_width[side] + hit.beside;
        }
    }
}

float RiverShape::GetSlope() const
{
    return (m_sections.size() < 2) ? 0.f : std::abs(m_sections.front().position.y - m_sections.back().position.y) / std::max(this->GetLength(), 0.01f);
}

/// What of a section may be anywhere near
static float GetReach(RiverSection const& section)
{
    return std::max(section.edge[0], section.edge[1]) + EDGE_MARGIN;
}

void RiverShape::GetArea(Vector2& min, Vector2& max) const
{
    min = Vector2(std::numeric_limits<float>::max());
    max = -min;
    for (RiverSection const& section : m_sections)
    {
        const Vector2 place(section.position.x, section.position.z);
        const Vector2 reach(GetReach(section));
        min.makeFloor(place - reach);
        max.makeCeil(place + reach);
    }
}

std::vector<RiverHit> RiverShape::Measure(RiverGrid const& grid, std::vector<RiverShape const*> const& main_rivers) const
{
    static const float LEVEL_LENGTH = 8.f; // Meters beside the bed of the other river

    struct Nearest { float distance2 = std::numeric_limits<float>::max(); int section = 0; float part = 0.f; };
    std::vector<Nearest> nearest(static_cast<size_t>(grid.columns) * grid.rows);

    for (int i = 1; i < static_cast<int>(m_sections.size()); i++)
    {
        const Vector2 a(m_sections[i - 1].position.x, m_sections[i - 1].position.z);
        const Vector2 b(m_sections[i].position.x, m_sections[i].position.z);
        const Vector2 ab = b - a;
        const float length2 = std::max(ab.squaredLength(), 0.0001f);
        const Vector2 reach(std::max(GetReach(m_sections[i - 1]), GetReach(m_sections[i])));
        Vector2 area_min = a, area_max = a;
        area_min.makeFloor(b);
        area_max.makeCeil(b);
        area_min -= reach;
        area_max += reach;

        const RiverGrid part_grid = RiverGrid::Crop(grid.WorldX(0), grid.WorldZ(0), grid.step_x, grid.step_z, std::max(grid.columns, grid.rows), area_min, area_max);
        const int end_row = std::min(grid.rows, part_grid.first_row + part_grid.rows);
        const int end_column = std::min(grid.columns, part_grid.first_column + part_grid.columns);
        for (int row = part_grid.first_row; row < end_row; row++)
        {
            for (int column = part_grid.first_column; column < end_column; column++)
            {
                const Vector2 place(grid.WorldX(column), grid.WorldZ(row));
                const float part = Math::Clamp((place - a).dotProduct(ab) / length2, 0.f, 1.f);
                const float distance2 = (a + ab * part).squaredDistance(place);
                Nearest& found = nearest[static_cast<size_t>(row) * grid.columns + column];
                if (distance2 < found.distance2) { found = { distance2, i, part }; }
            }
        }
    }

    std::vector<RiverHit> hits(nearest.size());
    for (int row = 0; row < grid.rows; row++)
    {
        for (int column = 0; column < grid.columns; column++)
        {
            const size_t index = static_cast<size_t>(row) * grid.columns + column;
            Nearest const& found = nearest[index];
            if (found.section == 0)
                continue;

            RiverSection const& a = m_sections[found.section - 1];
            RiverSection const& b = m_sections[found.section];
            const Vector3 middle = Math::lerp(a.position, b.position, found.part);
            const Vector2 offset = Vector2(grid.WorldX(column), grid.WorldZ(row)) - Vector2(middle.x, middle.z);
            const Vector2 direction = Math::lerp(a.direction, b.direction, found.part);
            const float along = direction.dotProduct(offset);
            if ((m_open_ends[0] && found.section == 1 && found.part <= 0.f && along < 0.f)
                || (m_open_ends[1] && found.section == static_cast<int>(m_sections.size()) - 1 && found.part >= 1.f && along > 0.f))
                continue;

            const float distance = std::sqrt(found.distance2);
            // Around the ends one bank goes over into the other one
            const float right = (distance > 0.001f) ? Math::Clamp(direction.crossProduct(offset) / distance * 0.5f + 0.5f, 0.f, 1.f) : 0.5f;
            auto get_value = [&](std::array<float, 2> const& at_a, std::array<float, 2> const& at_b)
            {
                return Math::lerp(Math::lerp(at_a[0], at_b[0], found.part), Math::lerp(at_a[1], at_b[1], found.part), right);
            };
            if (distance <= std::max(GetReach(a), GetReach(b)))
            {
                float beside = distance - get_value(a.half_width, b.half_width);
                if (beside > 0.f) // Not like pressed with a template
                {
                    beside += std::min(beside * BANK_ROUGHNESS, MAX_BANK_ROUGHNESS) * GetGroundNoise(grid.WorldX(column), grid.WorldZ(row), 11.f);
                }
                hits[index] = { beside, middle.y, get_value(a.slope, b.slope),
                    Math::lerp(m_water_heights[found.section - 1], m_water_heights[found.section], found.part) };
            }
        }
    }

    // The section above only knows the height in the middle, the other bed also slopes from bank to bank
    for (RiverShape const* main : main_rivers)
    {
        Vector2 area_min, area_max;
        main->GetArea(area_min, area_max);
        for (size_t i = 0; i < hits.size(); i++)
        {
            const Vector2 place(grid.WorldX(static_cast<int>(i) % grid.columns), grid.WorldZ(static_cast<int>(i) / grid.columns));
            if (!hits[i].IsNear() || place.x < area_min.x || place.y < area_min.y || place.x > area_max.x || place.y > area_max.y)
                continue;

            const RiverHit other = main->Locate(place).hit;
            if (other.beside < LEVEL_LENGTH)
            {
                const float share = Smooth(1.f - std::max(other.beside, 0.f) / LEVEL_LENGTH);
                hits[i].bed = Math::lerp(hits[i].bed, other.bed, share);
                hits[i].water = Math::lerp(hits[i].water, other.water, share);
            }
        }
    }
    return hits;
}
