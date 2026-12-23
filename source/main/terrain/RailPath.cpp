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

#include "RailPath.h"

#include "ProceduralManager.h"

#include <algorithm>
#include <cmath>
#include <functional>

using namespace RoR;
using Ogre::Vector2;

static const float MAX_TURN = 2.6f;       // Radians in one curve
static const float STRAIGHT_ANGLE = 0.004f;
static const float SIDE_TOLERANCE = 0.01f; // Meters

static float GetTurn(Vector2 const& from, Vector2 const& to)
{
    return std::atan2(from.crossProduct(to), from.dotProduct(to));
}

/// How far the curve reaches to both sides of its corner
static float GetReach(float turn, RailCurve const& curve)
{
    return std::abs(turn) < STRAIGHT_ANGLE ? 0.f : ProceduralCorner::Make(turn, curve.radius, curve.has_transitions).tangent;
}

/// The smallest value up to `max` which is possible, or -1
static float FindSmallest(float max, std::function<bool(float)> const& is_possible)
{
    static const int NUM_STEPS = 150;

    for (int i = 1; i <= NUM_STEPS; i++)
    {
        float high = max * i / NUM_STEPS;
        if (!is_possible(high))
            continue;

        float low = max * (i - 1) / NUM_STEPS;
        for (int k = 0; k < 12; k++)
        {
            const float middle = (low + high) * 0.5f;
            (is_possible(middle) ? high : low) = middle;
        }
        return high;
    }
    return -1.f;
}

static bool FindCorner(Vector2 const& start, Vector2 const& heading, Vector2 const& target, RailCurve const& curve, RailPath& path)
{
    const Vector2 way = target - start;
    path.corners.clear();
    path.target = target;
    if (heading.dotProduct(way) > 0.f && std::abs(heading.crossProduct(way)) < SIDE_TOLERANCE)
        return true;

    const float distance = FindSmallest(way.length(), [&](float t)
    {
        const Vector2 rest = target - (start + heading * t);
        const float turn = GetTurn(heading, rest);
        const float reach = GetReach(turn, curve);
        return std::abs(turn) < MAX_TURN && reach <= t && reach <= rest.length();
    });
    if (distance < 0.f)
        return false;

    path.corners.push_back(start + heading * distance);
    return true;
}

RailPath RoR::FindRailPath(Vector2 const& start, Vector2 const& heading, Vector2 const& target, RailCurve const& curve)
{
    RailPath path;
    path.target = target;
    if (heading == Vector2::ZERO || FindCorner(start, heading, target, curve, path))
        return path;

    // Turn the target back towards the heading
    const Vector2 way = target - start;
    const float bearing = GetTurn(heading, way);
    auto get_target = [&](float part)
    {
        const float angle = bearing * part;
        const Vector2 side(-heading.y, heading.x);
        return start + (heading * std::cos(angle) + side * std::sin(angle)) * way.length();
    };
    float possible = 0.f, impossible = 1.f;
    for (int i = 0; i < 14; i++)
    {
        const float middle = (possible + impossible) * 0.5f;
        (FindCorner(start, heading, get_target(middle), curve, path) ? possible : impossible) = middle;
    }
    FindCorner(start, heading, get_target(possible), curve, path);
    path.is_wanted_target = false;
    return path;
}

bool RoR::FindRailPath(Vector2 const& start, Vector2 const& heading, Vector2 const& target, Vector2 const& target_heading, RailCurve const& curve, RailPath& path)
{
    path = RailPath();
    path.target = target;
    const Vector2 way = target - start;
    if (heading == Vector2::ZERO) // Seen from the other end this one is free
    {
        if (!FindCorner(target, -target_heading, start, curve, path))
            return false;

        path.target = target;
        return true;
    }

    const float cross = heading.crossProduct(target_heading);
    if (std::abs(cross) < STRAIGHT_ANGLE && heading.dotProduct(target_heading) > 0.f
        && heading.dotProduct(way) > 0.f && std::abs(heading.crossProduct(way)) < SIDE_TOLERANCE)
        return true;

    if (std::abs(cross) > STRAIGHT_ANGLE) // One curve where both lines meet
    {
        const float from_start = way.crossProduct(target_heading) / cross;
        const float to_target = heading.crossProduct(way) / cross;
        const float reach = GetReach(GetTurn(heading, target_heading), curve);
        if (from_start >= reach && to_target >= reach)
        {
            path.corners.push_back(start + heading * from_start);
            return true;
        }
    }

    const float distance = FindSmallest(way.length() * 1.5f, [&](float t)
    {
        const Vector2 middle = (target - target_heading * t) - (start + heading * t);
        const float turn = GetTurn(heading, middle), target_turn = GetTurn(middle, target_heading);
        const float reach = GetReach(turn, curve), target_reach = GetReach(target_turn, curve);
        return std::abs(turn) < MAX_TURN && std::abs(target_turn) < MAX_TURN && reach <= t && target_reach <= t && reach + target_reach <= middle.length();
    });
    if (distance < 0.f)
        return false;

    path.corners = { start + heading * distance, target - target_heading * distance };
    return true;
}

float RoR::GetNeededRadius(Vector2 const& start, Vector2 const& heading, Vector2 const& target)
{
    const Vector2 way = target - start;
    const float side = std::abs(heading.crossProduct(way));
    return side > SIDE_TOLERANCE ? way.squaredLength() / (2.f * side) : 0.f;
}
