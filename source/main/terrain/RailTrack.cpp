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

#include "RailTrack.h"

#include <OgreMath.h>
#include <fmt/format.h>

#include <algorithm>
#include <cmath>

using namespace RoR;
using Ogre::Vector3;

static const char* const BUFFER_STOP = "rail1t5mstrtbuffer";

/// Ends measured from the meshes
std::map<std::string, std::vector<RailEnd>> const& RoR::GetRailPieces()
{
    static const std::map<std::string, std::vector<RailEnd>> table = []
    {
        std::map<std::string, std::vector<RailEnd>> t;
        for (int length : {1, 5, 10, 50, 100})
        {
            const float half = length * 0.5f;
            t[fmt::format("rail1t{}mstrt", length)] = { {half, 0.f, 0.f}, {-half, 0.f, 180.f} };
        }
        t[BUFFER_STOP] = { {2.5f, 0.f, 0.f}, {-2.5f, 0.f, 180.f} };

        // Curves: start position, radius and angle
        struct Curve { const char* name; float start, radius, angle; };
        for (Curve const& c : { Curve{"rail1t75r10d", 0.f, 75.f, 10.f}, Curve{"rail1t75r45d", 31.07f, 75.f, 45.f},
                                Curve{"rail1t150r10d", 0.f, 150.f, 10.f}, Curve{"rail1t150r45d", 62.13f, 150.f, 45.f} })
        {
            const float rad = Ogre::Math::DegreesToRadians(c.angle);
            t[c.name] = { {c.start, 0.f, 0.f},
                          {c.start - c.radius * std::sin(rad), c.radius * (1.f - std::cos(rad)), 180.f + c.angle} };
        }
        t["rail1t500r10d"] = { {43.58f, 1.90f, -5.f}, {-43.58f, 1.90f, 185.f} };

        // Turnouts: toe, straight end, diverging end
        t[TURNOUT_LEFT] = { {10.2f, 0.f, 0.f}, {-16.8f, 0.f, 180.f}, {-16.8f, 1.83f, 186.34f} };
        t[TURNOUT_RIGHT] = { {10.2f, 0.f, 0.f}, {-16.8f, 0.f, 180.f}, {-16.8f, -1.83f, 173.66f} };
        return t;
    }();
    return table;
}

bool RoR::IsPlainTrack(std::string const& odef_name)
{
    const auto found = GetRailPieces().find(odef_name);
    return found != GetRailPieces().end() && found->second.size() == 2 && odef_name != BUFFER_STOP;
}

static Vector3 GetDirection(float heading)
{
    const float angle = Ogre::Math::DegreesToRadians(heading);
    return Vector3(std::cos(angle), 0.f, -std::sin(angle));
}

RailTrack RoR::MakeRailTrack(std::string const& odef_name, Vector3 const& position, Ogre::Quaternion const& orientation)
{
    static const float STEP = 1.f; // The rails of the tightest curve are 2 mm beside such a chord

    std::vector<RailEnd> const& ends = GetRailPieces().at(odef_name);
    const Vector3 start(ends[0].x, 0.f, ends[0].z);
    const Vector3 end(ends[1].x, 0.f, ends[1].z);

    // All curves are arcs
    const float turn = Ogre::Math::DegreesToRadians(std::remainder(ends[1].heading - ends[0].heading - 180.f, 360.f));
    const float chord = start.distance(end);
    RailTrack track = { start };
    if (std::abs(turn) > 0.001f)
    {
        const float radius = chord * 0.5f / std::sin(std::abs(turn) * 0.5f);
        const int num_steps = std::max(1, static_cast<int>(std::ceil(radius * std::abs(turn) / STEP)));
        for (int i = 1; i < num_steps; i++)
        {
            const float part = turn * i / num_steps;
            const float heading = ends[0].heading + 180.f + Ogre::Math::RadiansToDegrees(part * 0.5f);
            track.push_back(start + GetDirection(heading) * (2.f * radius * std::sin(std::abs(part) * 0.5f)));
        }
    }
    track.push_back(end);

    for (Vector3& point : track)
    {
        point = position + orientation * point;
    }
    return track;
}

std::vector<WorldRailEnd> RoR::GetRailEnds(std::string const& odef_name, Vector3 const& position, Ogre::Quaternion const& orientation)
{
    std::vector<WorldRailEnd> world_ends;
    for (RailEnd const& end : GetRailPieces().at(odef_name))
    {
        world_ends.push_back({ position + orientation * Vector3(end.x, 0.f, end.z), orientation * GetDirection(end.heading) });
    }
    return world_ends;
}

std::string RoR::GetSwitchName(std::string const& odef_name)
{
    return (odef_name == TURNOUT_LEFT || odef_name == TURNOUT_RIGHT) ? odef_name + ".fixed" : "";
}

bool RoR::IsSwitch(std::string const& vehicle_name)
{
    return vehicle_name == GetSwitchName(TURNOUT_LEFT) || vehicle_name == GetSwitchName(TURNOUT_RIGHT);
}

std::vector<RailTrack> RoR::MakeRailTracks(std::string const& odef_name, Vector3 const& position, Ogre::Quaternion const& orientation)
{
    const std::vector<WorldRailEnd> ends = GetRailEnds(odef_name, position, orientation);
    if (ends.size() == 2)
        return { MakeRailTrack(odef_name, position, orientation) };

    std::vector<RailTrack> tracks;
    for (size_t i = 1; i < ends.size(); i++) { tracks.push_back({ ends[0].position, ends[i].position }); }
    return tracks;
}

// ------------------------------------
// Places on tracks

static Ogre::Vector2 Flat(Vector3 const& v) { return Ogre::Vector2(v.x, v.z); }

namespace {

struct TrackLine
{
    Vector3 start, end;

    Vector3 GetDirection() const { return (end - start).normalisedCopy(); }
    Vector3 GetNearest(Ogre::Vector2 const& point) const //!< Seen from above
    {
        const Ogre::Vector2 path = Flat(end) - Flat(start);
        const float part = Ogre::Math::Clamp((point - Flat(start)).dotProduct(path) / std::max(path.squaredLength(), 0.0001f), 0.f, 1.f);
        return start + (end - start) * part;
    }
};

} // namespace

static std::vector<TrackLine> GetTrackLines(std::vector<RailTrack> const& tracks)
{
    std::vector<TrackLine> lines;
    for (RailTrack const& track : tracks)
    {
        for (size_t i = 1; i < track.size(); i++)
        {
            if (track[i].squaredDistance(track[i - 1]) > 0.0001f) { lines.push_back({ track[i - 1], track[i] }); }
        }
    }
    return lines;
}

bool RoR::FindStraightTrack(std::vector<RailTrack> const& tracks, std::function<Vector3(float height)> const& get_target, float range, TrackPlace& result)
{
    static const float SEARCH_RANGE = 60.f;    // For a straight part
    static const float SEARCH_STEP = 2.f;
    static const float STRAIGHT_LENGTH = 15.f; // To both sides, a locomotive needs that much
    static const float TOLERANCE = 0.08f;

    std::vector<TrackLine> lines = GetTrackLines(tracks);
    float nearest = range;
    Vector3 position, direction;
    bool is_found = false;
    for (TrackLine const& line : lines)
    {
        const Ogre::Vector2 target = Flat(get_target((line.start.y + line.end.y) * 0.5f));
        const Vector3 place = line.GetNearest(target);
        const float distance = Flat(place).distance(target);
        if (distance < nearest)
        {
            nearest = distance;
            position = place;
            direction = line.GetDirection();
            is_found = true;
        }
    }
    if (!is_found)
        return false;

    const Vector3 wanted = position;
    lines.erase(std::remove_if(lines.begin(), lines.end(), [&wanted](TrackLine const& line)
        { return Flat(line.GetNearest(Flat(wanted))).distance(Flat(wanted)) > SEARCH_RANGE + STRAIGHT_LENGTH; }), lines.end());
    auto is_straight = [&lines](Vector3 const& place, Vector3 const& along)
    {
        for (float offset : { -1.f, -0.5f, 0.5f, 1.f })
        {
            const Vector3 point = place + along * (offset * STRAIGHT_LENGTH);
            if (std::none_of(lines.begin(), lines.end(), [&point](TrackLine const& line) { return line.GetNearest(Flat(point)).distance(point) < TOLERANCE; }))
                return false;
        }
        return true;
    };
    if (!is_straight(position, direction))
    {
        float shortest = SEARCH_RANGE;
        for (TrackLine const& line : lines)
        {
            const Vector3 along = line.GetDirection();
            const int steps = static_cast<int>(line.end.distance(line.start) / SEARCH_STEP) + 1;
            for (int step = 0; step <= steps; step++)
            {
                const Vector3 place = line.start + (line.end - line.start) * (static_cast<float>(step) / steps);
                const float distance = place.distance(wanted);
                if (distance < shortest && is_straight(place, along))
                {
                    shortest = distance;
                    position = place;
                    direction = along;
                }
            }
        }
    }
    result = { position, direction };
    return true;
}

bool RoR::FindTrackUnder(std::vector<RailTrack> const& tracks, Vector3 const& position, Vector3 const& direction, TrackPlace& result)
{
    static const float TOLERANCE = 0.1f;
    static const float MIN_COSINE = 0.9994f; // 2 degrees

    float nearest = TOLERANCE;
    bool is_found = false;
    for (TrackLine const& line : GetTrackLines(tracks))
    {
        const Vector3 place = line.GetNearest(Flat(position));
        const float distance = place.distance(position);
        if (distance < nearest && std::abs(line.GetDirection().dotProduct(direction)) > MIN_COSINE)
        {
            nearest = distance;
            result = { place, line.GetDirection() };
            is_found = true;
        }
    }
    return is_found;
}

Vector3 RoR::GetTrackRotation(Vector3 const& direction)
{
    return Vector3(0.f, Ogre::Math::RadiansToDegrees(std::atan2(-direction.z, direction.x)),
        Ogre::Math::RadiansToDegrees(std::asin(Ogre::Math::Clamp(direction.y, -1.f, 1.f))));
}
