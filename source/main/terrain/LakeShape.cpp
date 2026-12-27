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

#include "LakeShape.h"

#include <OgreMath.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <istream>
#include <ostream>
#include <queue>
#include <unordered_map>

using namespace RoR;
using Ogre::Math;
using Ogre::Vector2;

static const float MAX_SIZE = 4.0e6f;        //!< Square meters
static const float PIECE_LENGTH = 3.f;       //!< Of the shore
static const float MAX_REACH = 400.f;        //!< Further away from the shore the ground stays as it is
static const float REACH_MARGIN = 12.f;     //!< Next to where it's looked for, the ground may be higher
static const float FREEBOARD = 0.6f;         //!< The ground around the lake is so much higher than the water, at least
static const float DAM_WIDTH = 8.f;
static const float DAM_SLOPE = 0.4f, DAM_INNER_SLOPE = 0.5f;
static const float SHALLOW_SLOPE = 0.12f, BEACH_SLOPE = 0.1f;
static const float MAX_BESIDE = 1000.f;      //!< Of what is asked in the middle of a lake

std::vector<Vector2> LakeShape::MakeCurve(std::vector<Vector2> const& points)
{
    const size_t count = points.size();
    if (count < 3)
        return points;

    std::vector<Vector2> curve;
    for (size_t i = 0; i < count; i++)
    {
        const std::array<Vector2, 4> corners = { points[(i + count - 1) % count], points[i], points[(i + 1) % count], points[(i + 2) % count] };
        const int steps = std::max(1, static_cast<int>(std::ceil(corners[1].distance(corners[2]) / PIECE_LENGTH)));
        for (int step = 0; step < steps; step++) { curve.push_back(GetCurvePoint(corners, static_cast<float>(step) / steps)); }
    }
    return curve;
}

void LakeShape::SetShore(std::vector<Vector2> const& points)
{
    m_shore = ShoreLine(points);
    if (m_shore.GetSize() > MAX_SIZE) { m_shore = ShoreLine(); }
}

LakeShape LakeShape::Dig(std::vector<Vector2> const& points, LakeSettings& settings, GetHeight const& get_ground)
{
    LakeShape lake;
    lake.SetShore(MakeCurve(points));
    lake.m_lowest_shore = std::numeric_limits<float>::max();
    for (Vector2 const& place : lake.m_shore.GetPoints())
    {
        const float ground = get_ground(place.x, place.y);
        if (ground < lake.m_lowest_shore)
        {
            lake.m_lowest_shore = ground;
            lake.m_lowest_place = place;
        }
    }
    if (settings.is_level_automatic && !lake.IsEmpty()) { settings.level = std::max(0.f, lake.m_lowest_shore - FREEBOARD); }
    lake.m_settings = settings;
    lake.ComputeReach(get_ground);
    return lake;
}

/// Where the ground is as high as the water, around everything in `is_wet`: a line through the squares between four places each
static std::vector<Vector2> FindShore(int columns, int rows, std::function<bool(int, int)> const& is_wet, std::function<Vector2(int, int, int, int)> const& get_shore)
{
    // An edge between two neighbours is known by the first one and its direction (0: to the next column, 1: to the next row)
    auto get_edge = [columns](int column, int row, int direction) { return (static_cast<int64_t>(row) * columns + column) * 2 + direction; };
    std::unordered_map<int64_t, std::array<int64_t, 2>> next;
    auto connect = [&next](int64_t a, int64_t b)
    {
        for (auto const& ends : { std::make_pair(a, b), std::make_pair(b, a) })
        {
            auto added = next.insert({ ends.first, { ends.second, -1 } });
            if (!added.second) { added.first->second[1] = ends.second; }
        }
    };
    for (int row = 0; row + 1 < rows; row++)
    {
        for (int column = 0; column + 1 < columns; column++)
        {
            const std::array<bool, 4> wet = { is_wet(column, row), is_wet(column + 1, row), is_wet(column + 1, row + 1), is_wet(column, row + 1) };
            const std::array<int64_t, 4> edges = { get_edge(column, row, 0), get_edge(column + 1, row, 1), get_edge(column, row + 1, 0), get_edge(column, row, 1) };
            std::vector<int> crossed;
            for (int i = 0; i < 4; i++) { if (wet[i] != wet[(i + 1) % 4]) { crossed.push_back(i); } }
            if (crossed.size() == 2)
            {
                connect(edges[crossed[0]], edges[crossed[1]]);
            }
            else if (crossed.size() == 4) // Wet at two opposite corners, these stay apart
            {
                const int shift = wet[0] ? 3 : 0;
                connect(edges[shift], edges[(shift + 1) % 4]);
                connect(edges[(shift + 2) % 4], edges[(shift + 3) % 4]);
            }
        }
    }

    // The longest one, the others are islands
    std::vector<Vector2> longest;
    while (!next.empty())
    {
        std::vector<Vector2> line;
        const int64_t start = next.begin()->first;
        int64_t before = -1, here = start;
        do
        {
            const auto found = next.find(here);
            if (found == next.end())
                break;
            const std::array<int64_t, 2> ways = found->second;
            next.erase(found);
            const int column = static_cast<int>(here / 2 % columns), row = static_cast<int>(here / 2 / columns);
            line.push_back(here % 2 == 0 ? get_shore(column, row, column + 1, row) : get_shore(column, row, column, row + 1));
            const int64_t following = (ways[0] != before) ? ways[0] : ways[1];
            before = here;
            here = following;
        }
        while (here != start);
        if (line.size() > longest.size()) { longest = line; }
    }
    return longest;
}

LakeShape LakeShape::Fill(Vector2 const& place, LakeSettings& settings, float spacing, GetHeight const& get_ground, std::function<bool(float x, float z)> const& is_on_map)
{
    static const float LOWER = 0.02f;           // Not just a rounding error of the height map
    static const float MIN_DEPTH = 0.3f;

    LakeShape lake;
    lake.m_is_filled = true;

    // First down to the lowest place around, then the water rises: always the lowest neighbour is flooded next
    struct Cell { float height; int column, row; };
    auto is_higher = [](Cell const& a, Cell const& b) { return a.height > b.height; };
    auto get_key = [](int column, int row) { return (static_cast<uint64_t>(static_cast<uint32_t>(row)) << 32) | static_cast<uint32_t>(column); };
    auto get_place = [&place, spacing](int column, int row) { return place + Vector2(static_cast<float>(column), static_cast<float>(row)) * spacing; };
    auto get_height = [&](int column, int row) { const Vector2 at = get_place(column, row); return get_ground(at.x, at.y); };
    static const std::array<std::array<int, 2>, 4> NEIGHBOURS = { { { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } } };

    Cell lowest = { get_height(0, 0), 0, 0 };
    for (bool goes_on = true; goes_on;)
    {
        goes_on = false;
        const Cell from = lowest;
        for (auto const& step : NEIGHBOURS)
        {
            const Cell cell = { get_height(from.column + step[0], from.row + step[1]), from.column + step[0], from.row + step[1] };
            const Vector2 at = get_place(cell.column, cell.row);
            if (cell.height < lowest.height && is_on_map(at.x, at.y))
            {
                lowest = cell;
                goes_on = true;
            }
        }
    }

    const size_t max_count = static_cast<size_t>(MAX_SIZE / (spacing * spacing));
    std::priority_queue<Cell, std::vector<Cell>, decltype(is_higher)> waiting(is_higher);
    std::unordered_map<uint64_t, float> known; // Heights
    std::vector<Cell> flooded; // In their order
    waiting.push(lowest);
    known[get_key(lowest.column, lowest.row)] = lowest.height;
    float rim = lowest.height; // As high as the water had to be to get here
    Vector2 rim_place = place;
    bool runs_out = false;
    while (!waiting.empty())
    {
        const Cell cell = waiting.top();
        const Vector2 at = get_place(cell.column, cell.row);
        const bool is_over_rim = cell.height < rim - LOWER; // From here it runs down on the other side
        const bool is_in_hollow = cell.height >= lowest.height; // Just a small bump on the bottom was in the way
        if (!is_on_map(at.x, at.y) || flooded.size() >= max_count)
        {
            runs_out = settings.is_level_automatic ? false : rim < settings.level;
            break;
        }
        if (is_over_rim && (settings.is_level_automatic ? !is_in_hollow : rim >= settings.level))
            break;

        waiting.pop();
        flooded.push_back(cell);
        if (cell.height > rim)
        {
            rim = cell.height;
            rim_place = at;
        }
        for (auto const& step : NEIGHBOURS)
        {
            const int column = cell.column + step[0], row = cell.row + step[1];
            const auto added = known.insert({ get_key(column, row), 0.f });
            if (added.second)
            {
                added.first->second = get_height(column, row);
                waiting.push({ added.first->second, column, row });
            }
        }
    }
    if (settings.is_level_automatic) { settings.level = std::max(lowest.height, rim - FREEBOARD * 0.5f); }
    lake.m_settings = settings;
    lake.m_lowest_shore = rim;
    lake.m_lowest_place = rim_place;
    if (runs_out || settings.level < lowest.height + MIN_DEPTH)
        return lake;

    // The rim may be far away from the water
    std::unordered_map<uint64_t, bool> wet;
    int first_column = lowest.column, last_column = lowest.column, first_row = lowest.row, last_row = lowest.row;
    std::vector<Cell> way = { lowest };
    wet[get_key(lowest.column, lowest.row)] = true;
    while (!way.empty())
    {
        const Cell cell = way.back();
        way.pop_back();
        first_column = std::min(first_column, cell.column);
        last_column = std::max(last_column, cell.column);
        first_row = std::min(first_row, cell.row);
        last_row = std::max(last_row, cell.row);
        for (auto const& step : NEIGHBOURS)
        {
            const int column = cell.column + step[0], row = cell.row + step[1];
            const auto found = known.find(get_key(column, row));
            if (found != known.end() && found->second < settings.level && wet.insert({ found->first, true }).second) { way.push_back({ found->second, column, row }); }
        }
    }
    auto is_wet = [&](int column, int row) { return wet.count(get_key(first_column - 1 + column, first_row - 1 + row)) > 0; };
    auto get_shore = [&](int column_a, int row_a, int column_b, int row_b)
    {
        const float a = get_height(first_column - 1 + column_a, first_row - 1 + row_a), b = get_height(first_column - 1 + column_b, first_row - 1 + row_b);
        const float part = (std::abs(b - a) > 0.001f) ? Math::Clamp((settings.level - a) / (b - a), 0.05f, 0.95f) : 0.5f;
        return Math::lerp(get_place(first_column - 1 + column_a, first_row - 1 + row_a), get_place(first_column - 1 + column_b, first_row - 1 + row_b), part);
    };
    lake.SetShore(FindShore(last_column - first_column + 3, last_row - first_row + 3, is_wet, get_shore));
    return lake;
}

void LakeShape::ComputeReach(GetHeight const& get_ground)
{
    static const float STEP = 4.f;

    m_reach = MAX_REACH;
    float reach = 0.f;
    std::vector<Vector2> const& points = m_shore.GetPoints();
    for (size_t i = 0; i < points.size(); i++)
    {
        const Vector2 way = points[(i + 1) % points.size()] - points[(i + points.size() - 1) % points.size()];
        Vector2 outwards = Vector2(way.y, -way.x).normalisedCopy();
        if (this->IsInside(points[i] + outwards * 0.5f)) { outwards = -outwards; }
        float changed = 0.f; // Up to here. Where the bank has met the ground, it ends: behind it there may be another hill
        for (float distance = STEP; distance < MAX_REACH - REACH_MARGIN && distance - changed < REACH_MARGIN; distance += STEP)
        {
            const Vector2 place = points[i] + outwards * distance;
            const RiverHit hit = this->Locate(place);
            if (hit.beside < distance * 0.5f) // Another bay is nearer
                break;
            const float ground = get_ground(place.x, place.y);
            if (std::abs(this->GetGround(hit, ground) - ground) > 0.05f) { changed = distance; }
        }
        reach = std::max(reach, changed);
    }
    m_reach = reach + REACH_MARGIN;
}

void LakeShape::GetArea(Vector2& min, Vector2& max) const
{
    min = m_shore.GetMin() - Vector2(m_reach);
    max = m_shore.GetMax() + Vector2(m_reach);
}

RiverHit LakeShape::Locate(Vector2 const& place) const
{
    static const float NOISE_LENGTH = 90.f;
    static const float NOISE_REACH = 40.f; // Further away from the shore it's about as much up and down as here, the bank would get too rough

    RiverHit hit;
    hit.water = m_settings.level;
    // Further in, the floor is flat
    const float limit = m_settings.shallow_edge + m_settings.depth * 2.f / std::tan(Math::DegreesToRadians(std::max(m_settings.angle.from, 1.f)));
    hit.beside = m_shore.Locate(place, std::max({ limit, m_reach, REACH_MARGIN })).beside;
    const float distance = std::abs(hit.beside);
    const float noise = 0.8f * GetGroundNoise(place.x, place.y, NOISE_LENGTH) * std::min(1.f, NOISE_REACH / std::max(distance, 1.f));
    hit.slope = std::tan(Math::DegreesToRadians(Math::lerp(m_settings.angle.from, m_settings.angle.to, Math::Clamp(0.5f + noise, 0.f, 1.f))));
    const float flat = std::min(distance, m_settings.shallow_edge), rest = distance - flat;
    if (hit.beside < 0.f)
    {
        // Goes over into the flat floor
        const float depth = SHALLOW_SLOPE * flat + hit.slope * rest;
        const float rounding = std::max(m_settings.depth * 0.5f, 0.01f);
        const float over = Math::Clamp(0.5f + 0.5f * (depth - m_settings.depth) / rounding, 0.f, 1.f);
        hit.bed = m_settings.level - (Math::lerp(depth, m_settings.depth, over) - rounding * over * (1.f - over));
    }
    else
    {
        hit.bed = m_settings.level + BEACH_SLOPE * flat + hit.slope * rest;
    }
    return hit;
}

float LakeShape::GetGround(RiverHit const& hit, float ground) const
{
    static const float SOFT_EDGE = 3.f;

    if (m_is_filled || this->IsEmpty() || hit.beside >= m_reach)
        return ground;

    // The lower one of both, rounded where they meet
    const float rounding = SOFT_EDGE * Math::Clamp(hit.slope, 0.1f, 1.f) * Math::Clamp(std::abs(hit.beside) / 4.f, 0.f, 1.f);
    const float edge = std::max(rounding - std::abs(ground - hit.bed), 0.f);
    float height = std::min(ground, hit.bed) - (rounding > 0.01f ? edge * edge / (rounding * 4.f) : 0.f);
    if (m_settings.raises_ground)
    {
        float dam = m_settings.level;
        if (hit.beside < 0.f) { dam -= -hit.beside * std::max(hit.slope, DAM_INNER_SLOPE); }
        else                  { dam += std::min(hit.beside * 0.3f, FREEBOARD) - std::max(hit.beside - DAM_WIDTH, 0.f) * DAM_SLOPE; }
        height = std::max(height, dam);
    }
    return Math::lerp(ground, height, Math::Clamp((m_reach - hit.beside) / (REACH_MARGIN * 0.5f), 0.f, 1.f));
}

Vector2 LakeShape::MoveInside(Vector2 const& place, float distance) const
{
    const ShoreLine::Place here = m_shore.Locate(place, MAX_BESIDE);
    if (this->IsEmpty() || here.beside <= -distance || here.beside >= MAX_BESIDE)
        return place;

    // From the nearest shore into the lake
    Vector2 inwards = (here.nearest - place) * (here.beside < 0.f ? -1.f : 1.f);
    if (inwards.squaredLength() < 1.0e-4f)
    {
        std::vector<Vector2> const& points = m_shore.GetPoints();
        const auto nearest = std::min_element(points.begin(), points.end(),
            [&place](Vector2 const& a, Vector2 const& b) { return a.squaredDistance(place) < b.squaredDistance(place); });
        const size_t i = nearest - points.begin();
        const Vector2 way = points[(i + 1) % points.size()] - points[(i + points.size() - 1) % points.size()];
        inwards = Vector2(way.y, -way.x);
        if (!this->IsInside(here.nearest + inwards.normalisedCopy() * 0.5f)) { inwards = -inwards; }
    }
    inwards.normalise();
    for (float way = distance; way > 0.25f; way *= 0.5f)
    {
        if (this->IsInside(here.nearest + inwards * way))
            return here.nearest + inwards * way;
    }
    return here.nearest;
}

void LakeShape::Write(std::ostream& stream) const
{
    std::vector<Vector2> const& points = m_shore.GetPoints();
    const std::array<float, 4> values = { m_reach, m_lowest_shore, m_lowest_place.x, m_lowest_place.y };
    const std::array<uint32_t, 2> counts = { m_is_filled, static_cast<uint32_t>(points.size()) };
    stream.write(reinterpret_cast<const char*>(values.data()), sizeof(values));
    stream.write(reinterpret_cast<const char*>(counts.data()), sizeof(counts));
    for (Vector2 const& point : points)
    {
        const std::array<float, 2> place = { static_cast<float>(point.x), static_cast<float>(point.y) };
        stream.write(reinterpret_cast<const char*>(place.data()), sizeof(place));
    }
}

bool LakeShape::Read(std::istream& stream, LakeSettings const& settings)
{
    static const uint32_t MAX_COUNT = 1000000;

    std::array<float, 4> values = {};
    std::array<uint32_t, 2> counts = {};
    if (!stream.read(reinterpret_cast<char*>(values.data()), sizeof(values)) || !stream.read(reinterpret_cast<char*>(counts.data()), sizeof(counts))
        || counts[1] < 3 || counts[1] > MAX_COUNT)
        return false;

    std::vector<Vector2> points;
    for (uint32_t i = 0; i < counts[1]; i++)
    {
        std::array<float, 2> place = {};
        if (!stream.read(reinterpret_cast<char*>(place.data()), sizeof(place)))
            return false;
        points.push_back(Vector2(place[0], place[1]));
    }
    m_settings = settings;
    m_reach = values[0];
    m_lowest_shore = values[1];
    m_lowest_place = Vector2(values[2], values[3]);
    m_is_filled = counts[0] != 0;
    this->SetShore(points);
    return !this->IsEmpty();
}
