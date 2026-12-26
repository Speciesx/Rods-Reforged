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

#include "SurfaceDock.h"

#include <OgreMath.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <map>
#include <set>
#include <utility>

using namespace RoR;
using Ogre::Vector2;
using Ogre::Vector3;

static const float MIN_LENGTH = 1.f;    //!< Of an edge
static const float MAX_SLOPE = 0.05f;   //!< Of an edge which counts as level

static Vector2 Flat(Vector3 const& v) { return Vector2(v.x, v.z); }

static Vector2 GetDirection(SurfaceEdge const& edge) { return Flat(edge.end - edge.start).normalisedCopy(); }

static float GetFlatLength(SurfaceEdge const& edge) { return Flat(edge.end - edge.start).length(); }

static bool IsLevel(SurfaceEdge const& edge) { return std::abs(edge.end.y - edge.start.y) <= MAX_SLOPE * GetFlatLength(edge); }

// ------------------------------------
// Edges of a mesh

typedef std::array<int, 3> Corner; //!< Welded: seams of textures split the corners

static bool IsInside(Vector2 const& point, Vector2 const& a, Vector2 const& b, Vector2 const& c)
{
    const float ab = (b - a).crossProduct(point - a), bc = (c - b).crossProduct(point - b), ca = (a - c).crossProduct(point - c);
    return (ab >= 0.f && bc >= 0.f && ca >= 0.f) || (ab <= 0.f && bc <= 0.f && ca <= 0.f);
}

/// Joins those which go on straight
static void JoinEdges(std::vector<SurfaceEdge>& edges)
{
    static const float SAME_PLACE = 0.03f, STRAIGHT = 0.9998f;

    for (size_t i = 0; i < edges.size();)
    {
        const Vector3 direction = (edges[i].end - edges[i].start).normalisedCopy();
        const auto next = std::find_if(edges.begin(), edges.end(), [&](SurfaceEdge const& other)
        {
            return &other != &edges[i] && other.start.positionEquals(edges[i].end, SAME_PLACE)
                && direction.dotProduct((other.end - other.start).normalisedCopy()) > STRAIGHT;
        });
        if (next == edges.end())
        {
            i++;
            continue;
        }
        edges[i].end = next->end;
        edges.erase(next);
        i = 0; // The indices have changed
    }
}

bool RoR::IsFlatPiece(Vector3 const& low, Vector3 const& high)
{
    static const float MAX_SURFACE_HEIGHT = 0.6f; // Above the origin, or it's a roof
    static const float MAX_HEIGHT_SHARE = 0.25f;  // Of the size

    return std::abs(high.y) <= MAX_SURFACE_HEIGHT && high.y - low.y <= MAX_HEIGHT_SHARE * std::max(high.x - low.x, high.z - low.z);
}

std::vector<SurfaceEdge> RoR::FindSurfaceEdges(std::vector<Vector3> const& triangles)
{
    static const size_t MAX_TRIANGLES = 20000, MAX_EDGES = 400; // Paved pieces are simple
    static const float  WELD = 0.02f;
    static const float  MIN_UP = 0.2f;              // Of the normal. The sides of slabs don't count
    static const float  LEVEL = 0.55f;              // Below the highest place: there may be kerbs
    static const float  OUTSIDE = 0.3f;             // Where the mesh must not go on

    if (triangles.size() < 3 || triangles.size() / 3 > MAX_TRIANGLES)
        return {};

    Vector3 low = triangles[0], high = triangles[0];
    for (Vector3 const& corner : triangles)
    {
        low.makeFloor(corner);
        high.makeCeil(corner);
    }
    if (!IsFlatPiece(low, high))
        return {};

    struct Side { SurfaceEdge edge; int count = 0; };
    std::vector<size_t> faces;
    std::set<std::array<Corner, 3>> known_faces; // Some are there twice, to be seen from both sides
    std::map<std::pair<Corner, Corner>, Side> sides;
    for (size_t i = 0; i + 2 < triangles.size(); i += 3)
    {
        Vector3 const* corners = &triangles[i];
        const Vector3 normal = (corners[1] - corners[0]).crossProduct(corners[2] - corners[0]).normalisedCopy();
        std::array<Corner, 3> welded;
        for (int k = 0; k < 3; k++)
        {
            for (int axis = 0; axis < 3; axis++) { welded[k][axis] = static_cast<int>(std::lround(corners[k][axis] / WELD)); }
        }
        std::array<Corner, 3> sorted = welded;
        std::sort(sorted.begin(), sorted.end());
        if (!(std::abs(normal.y) >= MIN_UP) || sorted[0] == sorted[1] || sorted[1] == sorted[2] || !known_faces.insert(sorted).second)
            continue;

        faces.push_back(i);
        for (int k = 0; k < 3; k++)
        {
            const int next = (k + 1) % 3;
            Side& side = sides[std::minmax(welded[k], welded[next])];
            side.count++;
            const Vector2 along = Flat(corners[next] - corners[k]), inside = Flat(corners[(k + 2) % 3] - corners[k]);
            const bool is_inside_left = along.x * inside.y - along.y * inside.x < 0.f; // X to the right, Z towards the viewer
            side.edge = is_inside_left ? SurfaceEdge{ corners[k], corners[next] } : SurfaceEdge{ corners[next], corners[k] };
        }
    }

    std::vector<SurfaceEdge> edges;
    for (auto const& pair : sides)
    {
        SurfaceEdge const& edge = pair.second.edge;
        const float bottom = std::min(edge.start.y, edge.end.y), top = std::max(edge.start.y, edge.end.y);
        const bool is_at_surface = IsLevel(edge) ? bottom >= high.y - LEVEL : top >= high.y - LEVEL;
        if (pair.second.count != 1 || !is_at_surface || GetFlatLength(edge) < WELD)
            continue;

        const Vector2 direction = GetDirection(edge);
        const Vector2 outside = (Flat(edge.start) + Flat(edge.end)) * 0.5f + Vector2(-direction.y, direction.x) * OUTSIDE;
        const bool goes_on = std::any_of(faces.begin(), faces.end(), [&](size_t face)
            { return IsInside(outside, Flat(triangles[face]), Flat(triangles[face + 1]), Flat(triangles[face + 2])); });
        if (!goes_on) { edges.push_back(edge); }
    }
    if (edges.size() > MAX_EDGES)
        return {};

    JoinEdges(edges);
    std::vector<SurfaceEdge> result;
    for (SurfaceEdge const& edge : edges)
    {
        const bool is_underside = std::any_of(edges.begin(), edges.end(), [&edge](SurfaceEdge const& other) // Of a slab
        {
            return other.start.y > edge.start.y + WELD && Flat(other.start).positionEquals(Flat(edge.start), WELD) && Flat(other.end).positionEquals(Flat(edge.end), WELD);
        });
        if (!is_underside && GetFlatLength(edge) >= MIN_LENGTH) { result.push_back(edge); }
    }
    return result;
}

// ------------------------------------
// Docking

/// Same as an object with the rotation (0, yaw, 0)
static Vector3 Turn(Vector3 const& v, float yaw)
{
    const float angle = Ogre::Math::DegreesToRadians(yaw);
    const float c = std::cos(angle), s = std::sin(angle);
    return Vector3(c * v.x + s * v.z, v.y, c * v.z - s * v.x);
}

static float GetYaw(Vector2 const& direction) { return Ogre::Math::RadiansToDegrees(std::atan2(-direction.y, direction.x)); }

static float NormalizeAngle(float degrees) { return degrees - 360.f * std::round(degrees / 360.f); }

/// The parts of a level edge where no other piece is, as distances from its start. Of others it's all or nothing
static std::vector<std::pair<float, float>> GetFreeParts(SurfaceEdge const& edge, std::vector<SurfaceEdge> const& others)
{
    static const float SAME_PLACE = 0.15f, OPPOSITE = -0.999f;

    const Vector2 direction = GetDirection(edge), across(-direction.y, direction.x);
    const float length = GetFlatLength(edge);
    std::vector<std::pair<float, float>> parts = { { 0.f, length } };
    for (SurfaceEdge const& other : others)
    {
        const Vector2 to_end = Flat(other.end - edge.start), to_start = Flat(other.start - edge.start);
        if (&other == &edge || GetDirection(other).dotProduct(direction) > OPPOSITE
            || std::abs(to_end.dotProduct(across)) > SAME_PLACE || std::abs(to_start.dotProduct(across)) > SAME_PLACE)
            continue;
        const float from = to_end.dotProduct(direction), to = to_start.dotProduct(direction);
        const float height = edge.start.y + (edge.end.y - edge.start.y) * Ogre::Math::Clamp(from / length, 0.f, 1.f);
        if (IsLevel(edge) != IsLevel(other) || (IsLevel(edge) && std::abs(other.end.y - height) > SAME_PLACE))
            continue;

        std::vector<std::pair<float, float>> rest;
        for (std::pair<float, float> const& part : parts)
        {
            if (to <= part.first || from >= part.second)
            {
                rest.push_back(part);
                continue;
            }
            if (from - part.first >= MIN_LENGTH) { rest.push_back({ part.first, from }); }
            if (part.second - to >= MIN_LENGTH) { rest.push_back({ to, part.second }); }
        }
        parts = std::move(rest);
    }
    return parts;
}

/// Where the middle of the own edge goes. The ends meet, or both middles
static float AlignMiddle(float wanted, float width, std::pair<float, float> const& part)
{
    static const float MAX_ALIGN = 5.f;

    const float first = part.first + width * 0.5f, last = part.second - width * 0.5f;
    float best = (part.first + part.second) * 0.5f;
    for (float place : { first, last })
    {
        if (std::abs(place - wanted) < std::abs(best - wanted)) { best = place; }
    }
    const bool has_room = first < last;
    return (has_room && std::abs(best - wanted) > std::min(MAX_ALIGN, width * 0.25f)) ? Ogre::Math::Clamp(wanted, first, last) : best;
}

struct Match
{
    SurfaceEdge const* edge;
    float              turn; //!< Of the object, degrees
};

/// Own edges which fit, the one with the smallest turn first
static std::vector<Match> FindMatches(std::vector<SurfaceEdge> const& own, SurfaceEdge const& other, SurfaceDockQuery const& query)
{
    static const float SAME_SLOPE = 0.15f; // Meters, of the length and the height

    std::vector<Match> matches;
    for (SurfaceEdge const& edge : own)
    {
        const bool fits = IsLevel(other) ? IsLevel(edge) : (!IsLevel(edge) && std::abs(GetFlatLength(edge) - GetFlatLength(other)) <= SAME_SLOPE
            && std::abs((edge.end.y - edge.start.y) + (other.end.y - other.start.y)) <= SAME_SLOPE);
        const float turn = NormalizeAngle(GetYaw(-GetDirection(other)) - GetYaw(GetDirection(edge)) - query.yaw);
        if (fits && std::abs(turn) <= query.max_turn) { matches.push_back({ &edge, turn }); }
    }
    std::stable_sort(matches.begin(), matches.end(), [](Match const& a, Match const& b) { return std::abs(a.turn) < std::abs(b.turn); });
    return matches;
}

/// @param pointed_at The middle of the edge goes to the mouse, else the object does
static SurfaceDock Attach(Match const& match, SurfaceEdge const& other, std::pair<float, float> const& part, SurfaceDockQuery const& query, bool pointed_at)
{
    SurfaceDock dock;
    dock.yaw = NormalizeAngle(query.yaw + match.turn);
    const Vector3 middle = Turn((match.edge->start + match.edge->end) * 0.5f, dock.yaw); // From the origin of the object
    const float wanted = Flat(query.position + (pointed_at ? Vector3::ZERO : middle) - other.start).dotProduct(GetDirection(other));
    const float place = AlignMiddle(wanted, GetFlatLength(*match.edge), part);
    dock.position = other.start + (other.end - other.start) * (place / GetFlatLength(other)) - middle;
    dock.distance = Flat(dock.position - query.position).length();
    return dock;
}

bool RoR::FindSurfaceDock(std::vector<SurfaceEdge> const& own, std::vector<SurfaceEdge> const& others, SurfaceDockQuery const& query, SurfaceDock& dock)
{
    static const float SLOPE_HANDICAP = 0.5f; // The surface matters more than its slopes
    static const float TOLERANCE = 0.15f;

    // The place is chosen first: it stays when the object is attached with another side
    SurfaceEdge const* target = nullptr;
    std::pair<float, float> target_part;
    bool is_pointed_at = false;
    float nearest = std::numeric_limits<float>::max();
    for (SurfaceEdge const& other : others)
    {
        const std::vector<Match> matches = FindMatches(own, other, query);
        if (matches.empty())
            continue;

        const bool is_level = IsLevel(other);
        const float length = GetFlatLength(other);
        for (std::pair<float, float> const& part : GetFreeParts(other, others))
        {
            const bool is_gap = part.first > 0.f || part.second < length; // Between other pieces
            if (is_gap && GetFlatLength(*matches[0].edge) > part.second - part.first + TOLERANCE)
                continue;

            const SurfaceDock attached = Attach(matches[0], other, part, query, false);
            if (std::abs(attached.position.y - query.position.y) > query.max_height)
                continue;

            const Vector2 from_start = Flat(query.position - other.start), direction = GetDirection(other);
            const float along = from_start.dotProduct(direction);
            const float to_edge = std::abs(from_start.crossProduct(direction));
            const bool pointed_at = query.is_pointing && is_level && along > part.first && along < part.second && to_edge < attached.distance;
            const float distance = pointed_at ? to_edge : attached.distance;
            if (distance > query.max_distance || distance + (is_level ? 0.f : SLOPE_HANDICAP) >= nearest)
                continue;

            nearest = distance + (is_level ? 0.f : SLOPE_HANDICAP);
            target = &other;
            target_part = part;
            is_pointed_at = pointed_at;
        }
    }
    if (target == nullptr)
        return false;

    const std::vector<Match> matches = FindMatches(own, *target, query);
    const int count = static_cast<int>(matches.size());
    dock = Attach(matches[((query.choice % count) + count) % count], *target, target_part, query, is_pointed_at);
    return true;
}
