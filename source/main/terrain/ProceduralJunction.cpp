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

#include "ProceduralJunction.h"

#include <algorithm>
#include <cmath>

using namespace RoR;
using Ogre::Vector2;
using Ogre::Vector3;

static const float CORNER_RADIUS = 6.f;
static const float MIN_ANGLE_SINE = 0.7f;      // 45 degrees
static const float END_CLEARANCE = 1.f;        // Of the main road, meters
static const float SEARCH_STEP = 0.25f;
static const float ROW_LENGTH = 1.f;

static Vector2 Flat(Vector3 const& v) { return Vector2(v.x, v.z); }

/// Where the tarmac ends, `part` of its width further inside
static Vector3 GetTarmacEdge(ProceduralBlock const& block, int side, float part = 0.f)
{
    return block.position + block.rotation * Vector3(0.f, 0.f, side * block.width * (0.5f - part));
}

static ProceduralBlock Interpolate(ProceduralBlock const& a, ProceduralBlock const& b, float progress)
{
    ProceduralBlock block = b; // The type is that of the piece
    block.position = a.position + (b.position - a.position) * progress;
    block.rotation = Ogre::Quaternion::nlerp(progress, a.rotation, b.rotation, /*shortestPath:*/true);
    block.width = Ogre::Math::lerp(a.width, b.width, progress);
    block.bwidth = Ogre::Math::lerp(a.bwidth, b.bwidth, progress);
    block.bheight = Ogre::Math::lerp(a.bheight, b.bheight, progress);
    block.distance = Ogre::Math::lerp(a.distance, b.distance, progress);
    block.pillartype = 0;
    return block;
}

ProceduralBlock ProceduralJunction::GetBlockAt(std::vector<ProceduralBlock> const& blocks, float distance)
{
    float start = 0.f;
    for (size_t i = 1; i < blocks.size(); i++)
    {
        const float length = Flat(blocks[i - 1].position).distance(Flat(blocks[i].position));
        if (length > 0.f && distance <= start + length)
        {
            return Interpolate(blocks[i - 1], blocks[i], std::max(0.f, distance - start) / length);
        }
        start += length;
    }
    return blocks.back();
}

float ProceduralJunction::GetLength(std::vector<ProceduralBlock> const& blocks)
{
    float length = 0.f;
    for (size_t i = 1; i < blocks.size(); i++)
    {
        length += Flat(blocks[i - 1].position).distance(Flat(blocks[i].position));
    }
    return length;
}

std::vector<int> ProceduralJunction::InsertBlocks(std::vector<ProceduralBlock>& blocks, std::vector<float> const& distances)
{
    static const float SAME_PLACE = 0.01f;

    std::vector<int> indices;
    for (float distance : distances)
    {
        float start = 0.f;
        int index = static_cast<int>(blocks.size()) - 1;
        for (size_t i = 1; i < blocks.size(); i++)
        {
            const float length = Flat(blocks[i - 1].position).distance(Flat(blocks[i].position));
            if (distance <= start + SAME_PLACE)
            {
                index = static_cast<int>(i) - 1;
                break;
            }
            if (distance < start + length - SAME_PLACE)
            {
                const ProceduralBlock block = Interpolate(blocks[i - 1], blocks[i], (distance - start) / length);
                blocks.insert(blocks.begin() + i, block);
                index = static_cast<int>(i);
                for (int& other : indices)
                {
                    if (other >= index) { other++; }
                }
                break;
            }
            start += length;
        }
        indices.push_back(index);
    }
    return indices;
}

ProceduralJunction::Nearest ProceduralJunction::FindNearest(std::vector<ProceduralBlock> const& blocks, Vector3 const& position)
{
    Nearest nearest;
    float start = 0.f;
    for (size_t i = 1; i < blocks.size(); i++)
    {
        const Vector2 path = Flat(blocks[i].position) - Flat(blocks[i - 1].position);
        const float length = path.length();
        if (length <= 0.f)
            continue;

        const float progress = Ogre::Math::Clamp((Flat(position) - Flat(blocks[i - 1].position)).dotProduct(path) / (length * length), 0.f, 1.f);
        const Vector3 candidate = blocks[i - 1].position + (blocks[i].position - blocks[i - 1].position) * progress;
        const float distance = Flat(candidate).distance(Flat(position));
        if (distance < nearest.distance)
        {
            nearest = { distance, start + length * progress, static_cast<int>(i), candidate };
        }
        start += length;
    }
    return nearest;
}

bool ProceduralJunction::IsRing(std::vector<ProceduralBlock> const& blocks)
{
    return blocks.size() > 3 && blocks.front().position.positionEquals(blocks.back().position, 0.05f);
}

bool ProceduralJunction::IsBetweenEnds(std::vector<ProceduralBlock> const& blocks, float along)
{
    return IsRing(blocks) || (along > END_CLEARANCE && along < GetLength(blocks) - END_CLEARANCE);
}

/// The same ring, beginning somewhere else
static std::vector<ProceduralBlock> RotateRing(std::vector<ProceduralBlock> blocks, float start)
{
    const int first = ProceduralJunction::InsertBlocks(blocks, { start })[0];
    std::vector<ProceduralBlock> rotated(blocks.begin() + first, blocks.end());
    rotated.insert(rotated.end(), blocks.begin() + 1, blocks.begin() + first + 1); // The first one is the same as the last
    return rotated;
}

bool ProceduralMouth::Contains(float along) const
{
    if (main_start > main_end)
        return along > main_start || along < main_end;

    return along > main_start && along < main_end;
}

bool ProceduralMouth::Overlaps(ProceduralMouth const& other) const
{
    return main_side == other.main_side
        && (main_start == other.main_start || this->Contains(other.main_start) || other.Contains(main_start));
}

ProceduralJunction::OtherPieces::OtherPieces(std::vector<ProceduralBlock> const& road, bool is_start)
{
    const int end_piece = is_start ? 1 : road.back().point_index;
    for (size_t i = 1; i < road.size(); i++)
    {
        const float length = Flat(road[i - 1].position).distance(Flat(road[i].position));
        if (road[i].point_index == end_piece || road[i].point_index == 0)
        {
            if (is_start) { start += length; }
            continue;
        }
        if (blocks.empty()) { blocks.push_back(road[i - 1]); }
        blocks.push_back(road[i]);
    }
}

bool ProceduralJunction::ComputeMouthWithItself(std::vector<ProceduralBlock> const& road, bool is_road_start, ProceduralMouth& mouth)
{
    if (road.size() < 2)
        return false;

    const OtherPieces main(road, is_road_start);
    if (!ComputeMouth(main.blocks, road, is_road_start, mouth))
        return false;

    mouth.main_start += main.start;
    mouth.main_end += main.start;
    const float length = GetLength(road);
    return is_road_start ? mouth.road_cut < mouth.main_start : length - mouth.road_cut > mouth.main_end;
}

/// The edge of the main road as a line
struct EdgeLine
{
    std::vector<Vector3> points;
    std::vector<Vector2> outward;
    std::vector<float>   along; //!< Meters on the centre line

    EdgeLine(std::vector<ProceduralBlock> const& main, int side)
    {
        float distance = 0.f;
        for (size_t i = 0; i < main.size(); i++)
        {
            if (i > 0) { distance += Flat(main[i - 1].position).distance(Flat(main[i].position)); }
            points.push_back(GetTarmacEdge(main[i], side));
            outward.push_back(Flat(main[i].rotation * Vector3(0.f, 0.f, static_cast<float>(side))));
            along.push_back(distance);
        }
    }

    struct Hit
    {
        float   distance = 1e6f; //!< Positive outside
        float   along = 0.f;
        Vector3 position = Vector3::ZERO;
    };

    Hit Measure(Vector2 const& position) const
    {
        Hit hit;
        float nearest = 1e6f;
        for (size_t i = 1; i < points.size(); i++)
        {
            const Vector2 path = Flat(points[i]) - Flat(points[i - 1]);
            const float progress = Ogre::Math::Clamp(
                (position - Flat(points[i - 1])).dotProduct(path) / std::max(path.squaredLength(), 1e-6f), 0.f, 1.f);
            const Vector3 candidate = points[i - 1] + (points[i] - points[i - 1]) * progress;
            const float distance = Flat(candidate).distance(position);
            if (distance < nearest)
            {
                nearest = distance;
                const bool is_outside = (position - Flat(candidate)).dotProduct(outward[i - 1] + outward[i]) >= 0.f;
                hit = { is_outside ? distance : -distance, Ogre::Math::lerp(along[i - 1], along[i], progress), candidate };
            }
        }
        return hit;
    }
};

/// Same number of points on each edge, evenly spread
static std::vector<Vector3> Resample(std::vector<Vector3> const& line, int count)
{
    std::vector<float> lengths(1, 0.f);
    for (size_t i = 1; i < line.size(); i++)
    {
        lengths.push_back(lengths.back() + Flat(line[i]).distance(Flat(line[i - 1])));
    }
    std::vector<Vector3> result;
    size_t segment = 1;
    for (int i = 0; i < count; i++)
    {
        const float distance = lengths.back() * i / (count - 1);
        while (segment + 1 < line.size() && lengths[segment] < distance) { segment++; }
        const float length = std::max(lengths[segment] - lengths[segment - 1], 1e-6f);
        const float progress = Ogre::Math::Clamp((distance - lengths[segment - 1]) / length, 0.f, 1.f);
        result.push_back(line[segment - 1] + (line[segment] - line[segment - 1]) * progress);
    }
    return result;
}

/// Seen from above, only between the given corners
static std::vector<std::array<int, 3>> Triangulate(std::vector<Vector3> const& outline)
{
    const int count = static_cast<int>(outline.size());
    std::vector<Vector2> points;
    for (Vector3 const& point : outline) { points.push_back(Flat(point)); }
    auto get_area = [&points](int a, int b, int c) { return (points[b] - points[a]).crossProduct(points[c] - points[a]); };

    float outline_area = 0.f;
    for (int i = 0; i < count; i++) { outline_area += points[i].crossProduct(points[(i + 1) % count]); }
    const float sign = outline_area >= 0.f ? 1.f : -1.f;

    // Cut off one corner after the other
    std::vector<std::array<int, 3>> triangles;
    std::vector<int> rest;
    for (int i = 0; i < count; i++) { rest.push_back(i); }
    while (rest.size() > 2)
    {
        const size_t size = rest.size();
        size_t best = size;
        float best_quality = 0.f;
        for (size_t i = 0; i < size; i++)
        {
            const int a = rest[(i + size - 1) % size], b = rest[i], c = rest[(i + 1) % size];
            const float area = get_area(a, b, c) * sign;
            const float longest = std::max({ points[a].squaredDistance(points[b]), points[b].squaredDistance(points[c]), points[c].squaredDistance(points[a]) });
            const float quality = area / std::max(longest, 1e-6f);
            if (quality <= best_quality)
                continue;

            const bool is_free = std::none_of(rest.begin(), rest.end(), [&](int p)
            {
                return p != a && p != b && p != c
                    && get_area(a, b, p) * sign > 1e-4f && get_area(b, c, p) * sign > 1e-4f && get_area(c, a, p) * sign > 1e-4f;
            });
            if (is_free)
            {
                best = i;
                best_quality = quality;
            }
        }
        if (best == size)
            break; // Only corners on a line are left

        triangles.push_back({ rest[(best + size - 1) % size], rest[best], rest[(best + 1) % size] });
        rest.erase(rest.begin() + best);
    }

    // Swap the common edge of two triangles where that avoids long thin ones (Delaunay)
    for (int pass = 0; pass < 10; pass++)
    {
        bool is_changed = false;
        for (size_t i = 0; i < triangles.size(); i++)
        {
            for (size_t j = i + 1; j < triangles.size(); j++)
            {
                for (int corner = 0; corner < 3; corner++)
                {
                    const int a = triangles[i][corner], b = triangles[i][(corner + 1) % 3], c = triangles[i][(corner + 2) % 3];
                    int d = -1;
                    for (int k = 0; k < 3; k++)
                    {
                        if (triangles[j][k] == c && triangles[j][(k + 1) % 3] == b) { d = triangles[j][(k + 2) % 3]; }
                    }
                    if (d == -1 || get_area(a, b, d) * sign <= 1e-4f || get_area(a, d, c) * sign <= 1e-4f)
                        continue;

                    const Vector2 ab = points[b] - points[a], ac = points[c] - points[a];
                    const Vector2 db = points[b] - points[d], dc = points[c] - points[d];
                    const float angle_a = std::atan2(std::abs(ab.crossProduct(ac)), ab.dotProduct(ac));
                    const float angle_d = std::atan2(std::abs(db.crossProduct(dc)), db.dotProduct(dc));
                    if (angle_a + angle_d > Ogre::Math::PI + 0.001f)
                    {
                        triangles[i] = { a, b, d };
                        triangles[j] = { a, d, c };
                        is_changed = true;
                        break;
                    }
                }
            }
        }
        if (!is_changed)
            break;
    }
    return triangles;
}

/// The main road has two ends here
static bool ComputeMouthBetweenEnds(std::vector<ProceduralBlock> const& main, std::vector<ProceduralBlock> const& road_blocks, bool is_road_start, ProceduralMouth& mouth)
{

    // Walk along the side road, away from the main road
    std::vector<ProceduralBlock> road = road_blocks;
    if (!is_road_start) { std::reverse(road.begin(), road.end()); }
    const float road_length = ProceduralJunction::GetLength(road);
    const float main_length = ProceduralJunction::GetLength(main);

    const ProceduralJunction::Nearest center = ProceduralJunction::FindNearest(main, road[0].position);
    const Vector2 main_z = Flat(ProceduralJunction::GetBlockAt(main, center.along).rotation * Vector3::UNIT_Z);
    const float main_width = ProceduralJunction::GetBlockAt(main, center.along).width;
    const float reach = std::min(main_width, road_length);
    const Vector2 leaving = Flat(ProceduralJunction::GetBlockAt(road, reach).position) - Flat(road[0].position);
    mouth.main_side = leaving.dotProduct(main_z) >= 0.f ? 1 : -1;
    const EdgeLine main_edge(main, mouth.main_side);

    // The corners: circles which touch the edges of both roads
    struct Corner
    {
        int      road_side = 1;
        float    road_distance = -1.f; //!< Where the circle touches the side road
        Vector2  center;
        EdgeLine::Hit main;
    };
    std::array<Corner, 2> corners;
    for (int i = 0; i < 2; i++)
    {
        Corner& corner = corners[i];
        corner.road_side = (i == 0) ? 1 : -1;
        auto get_center = [&](float distance)
        {
            const ProceduralBlock block = ProceduralJunction::GetBlockAt(road, distance);
            return Flat(block.position + block.rotation * Vector3(0.f, 0.f, corner.road_side * (block.width * 0.5f + CORNER_RADIUS)));
        };
        if (main_edge.Measure(get_center(0.f)).distance >= CORNER_RADIUS)
            return false; // The side road runs along the main road

        for (float distance = SEARCH_STEP; distance <= road_length; distance += SEARCH_STEP)
        {
            if (main_edge.Measure(get_center(distance)).distance < CORNER_RADIUS)
                continue;

            float low = distance - SEARCH_STEP, high = distance;
            for (int step = 0; step < 12; step++)
            {
                const float middle = (low + high) * 0.5f;
                (main_edge.Measure(get_center(middle)).distance < CORNER_RADIUS ? low : high) = middle;
            }
            corner.road_distance = high;
            corner.center = get_center(high);
            corner.main = main_edge.Measure(corner.center);
            break;
        }
        if (corner.road_distance < 0.f)
            return false; // The side road is too short
    }
    if (corners[0].main.along > corners[1].main.along) { std::swap(corners[0], corners[1]); }

    mouth.main_start = corners[0].main.along;
    mouth.main_end = corners[1].main.along;
    mouth.road_cut = std::max(corners[0].road_distance, corners[1].road_distance);
    if (mouth.main_start < END_CLEARANCE || mouth.main_end > main_length - END_CLEARANCE || mouth.main_end - mouth.main_start < 1.f
        || mouth.road_cut > road_length - END_CLEARANCE)
        return false;

    const Vector2 road_z = Flat(ProceduralJunction::GetBlockAt(road, mouth.road_cut * 0.5f).rotation * Vector3::UNIT_Z);
    if (std::abs(road_z.dotProduct(main_z)) > MIN_ANGLE_SINE)
        return false;

    // The edges: along the side road, then around the corner
    const ProceduralBlock cut = ProceduralJunction::GetBlockAt(road, mouth.road_cut);
    std::vector<ProceduralBlock> road_end = road; // Only this piece: further away it may pass by here again
    const int cut_index = ProceduralJunction::InsertBlocks(road_end, { mouth.road_cut })[0];
    road_end.resize(std::max(cut_index, 1) + 1);
    float longest = 0.f;
    std::array<std::vector<Vector3>, 2> lines;
    for (int i = 0; i < 2; i++)
    {
        Corner const& corner = corners[i];
        const int steps = std::max(1, static_cast<int>(std::ceil((mouth.road_cut - corner.road_distance) / ROW_LENGTH)));
        for (int step = 0; step <= steps; step++)
        {
            const float distance = Ogre::Math::lerp(mouth.road_cut, corner.road_distance, static_cast<float>(step) / steps);
            lines[i].push_back(GetTarmacEdge(ProceduralJunction::GetBlockAt(road, distance), corner.road_side));
        }
        const Vector3 from = lines[i].back();
        const Vector2 a = Flat(from) - corner.center;
        const Vector2 b = Flat(corner.main.position) - corner.center;
        const float sweep = std::atan2(a.crossProduct(b), a.dotProduct(b));
        const EdgeLine road_edge(road_end, corner.road_side);
        const int arc_steps = std::max(2, static_cast<int>(std::ceil(std::abs(sweep) / Ogre::Degree(5.f).valueRadians())));
        for (int step = 1; step <= arc_steps; step++)
        {
            const float progress = static_cast<float>(step) / arc_steps;
            const float angle = sweep * progress;
            const Vector2 position = corner.center + Vector2(a.x * std::cos(angle) - a.y * std::sin(angle), a.x * std::sin(angle) + a.y * std::cos(angle));
            const float smooth = progress * progress * (3.f - 2.f * progress);
            // Beside each road it's as high as that road there, or a narrow strip between them would be steep
            const float height = Ogre::Math::lerp(road_edge.Measure(position).position.y, main_edge.Measure(position).position.y, smooth);
            lines[i].push_back(Vector3(position.x, height, position.y));
        }
        float length = 0.f;
        for (size_t p = 1; p < lines[i].size(); p++) { length += lines[i][p].distance(lines[i][p - 1]); }
        longest = std::max(longest, length);
    }

    const int num_rows = std::max(4, static_cast<int>(std::ceil(longest / ROW_LENGTH))) + 1;
    std::vector<ProceduralBlock> main_blocks = main;
    const std::vector<int> main_indices = ProceduralJunction::InsertBlocks(main_blocks, { mouth.main_start, mouth.main_end });
    for (int i = 0; i < 2; i++)
    {
        ProceduralMouth::Edge& edge = mouth.edges[i];
        ProceduralBlock const& main_block = main_blocks[main_indices[i]];
        edge.points = Resample(lines[i], num_rows);
        edge.points.back() = GetTarmacEdge(main_block, mouth.main_side);
        edge.inner.clear();
        edge.outward.clear();
        for (int row = 0; row < num_rows; row++)
        {
            Vector2 outward;
            if (row == 0)
                outward = Flat(cut.rotation * Vector3(0.f, 0.f, static_cast<float>(corners[i].road_side)));
            else if (row == num_rows - 1)
                outward = Flat(main_block.rotation * Vector3(0.f, 0.f, static_cast<float>(mouth.main_side)));
            else
            {
                const Vector2 path = Flat(edge.points[row + 1]) - Flat(edge.points[row - 1]);
                outward = Vector2(-path.y, path.x).normalisedCopy();
                if (outward.dotProduct(corners[i].center - Flat(edge.points[row])) < 0.f) { outward = -outward; }
            }
            const float line_width = Ogre::Math::lerp(cut.width, main_block.width, static_cast<float>(row) / (num_rows - 1)) * ProceduralJunction::EDGE_LINE_PART;
            edge.outward.push_back(Vector3(outward.x, 0.f, outward.y));
            edge.inner.push_back(edge.points[row] - edge.outward.back() * line_width);
        }

        // Both roads may be banked: at the ends the line begins on their surface
        const Vector3 cut_inner = GetTarmacEdge(cut, corners[i].road_side, ProceduralJunction::EDGE_LINE_PART);
        const Vector3 main_inner = GetTarmacEdge(main_block, mouth.main_side, ProceduralJunction::EDGE_LINE_PART);
        const float cut_rise = cut_inner.y - edge.inner.front().y;
        const float main_rise = main_inner.y - edge.inner.back().y;
        for (int row = 0; row < num_rows; row++)
        {
            edge.inner[row].y += Ogre::Math::lerp(cut_rise, main_rise, static_cast<float>(row) / (num_rows - 1));
        }
        edge.inner.front() = cut_inner;
        edge.inner.back() = main_inner;
    }

    // The edges must not cross
    for (int row = 0; row < num_rows; row++)
    {
        const Vector2 across = Flat(mouth.edges[1].inner[row]) - Flat(mouth.edges[0].inner[row]);
        const Vector2 across_road = Flat(mouth.edges[1].inner[0]) - Flat(mouth.edges[0].inner[0]);
        if (across.dotProduct(across_road) <= 0.f)
            return false;
    }

    // The surface: up one edge, along the main road with a corner wherever that has one, and down the other edge
    mouth.outline = mouth.edges[0].inner;
    for (int i = main_indices[0] + 1; i < main_indices[1]; i++)
    {
        mouth.outline.push_back(GetTarmacEdge(main_blocks[i], mouth.main_side, ProceduralJunction::EDGE_LINE_PART));
    }
    mouth.outline.insert(mouth.outline.end(), mouth.edges[1].inner.rbegin(), mouth.edges[1].inner.rend());
    mouth.main_line = { mouth.edges[0].inner.back(), mouth.edges[1].inner.back() };
    mouth.triangles = Triangulate(mouth.outline);
    return !mouth.triangles.empty();
}

bool ProceduralJunction::ComputeMouth(std::vector<ProceduralBlock> const& main, std::vector<ProceduralBlock> const& road, bool is_road_start, ProceduralMouth& mouth)
{
    if (main.size() < 2 || road.size() < 2)
        return false;

    if (!IsRing(main))
        return ComputeMouthBetweenEnds(main, road, is_road_start, mouth);

    // Let the ring begin on the opposite side, so that it's one piece at the junction
    const float length = GetLength(main);
    const Nearest place = FindNearest(main, (is_road_start ? road.front() : road.back()).position);
    const float start = std::fmod(place.along + length * 0.5f, length);
    if (!ComputeMouthBetweenEnds(RotateRing(main, start), road, is_road_start, mouth))
        return false;

    mouth.main_start = std::fmod(mouth.main_start + start, length);
    mouth.main_end = std::fmod(mouth.main_end + start, length);
    return true;
}
