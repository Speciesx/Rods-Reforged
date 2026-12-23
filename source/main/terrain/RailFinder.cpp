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

#include "RailFinder.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

using namespace RoR;
using Ogre::Vector3;

namespace {

/// Cut through the top of something narrow
struct Strip { float side, height; };

/// Middle between two rails
struct Track { float side, height; };

/// Looks along local X from its upper end
class Finder
{
public:
    explicit Finder(std::vector<Vector3> const& tops): m_tops(tops) {}

    /// `ends`: X is where the track ends
    void Run(std::vector<Vector3>& ends) const
    {
        static const float STEP = 0.25f;
        static const float MAX_DISTANCE = 30.f; // From the outermost part of the model
        static const float LENGTH = 1.f;        // The rails must run straight on

        float outermost = -std::numeric_limits<float>::max(), innermost = std::numeric_limits<float>::max();
        for (Vector3 const& corner : m_tops)
        {
            outermost = std::max(outermost, corner.x);
            innermost = std::min(innermost, corner.x);
        }
        const float last = std::max(outermost - MAX_DISTANCE, (outermost + innermost) * 0.5f);
        for (float x = outermost - 0.01f; x > last; x -= STEP)
        {
            for (Track const& track : this->FindTracks(x))
            {
                const bool is_known = std::any_of(ends.begin(), ends.end(), [&track](Vector3 const& end)
                    { return std::abs(end.z - track.side) < 0.5f && std::abs(end.y - track.height) < 1.f; });
                if (is_known || !this->HasTrack(x - LENGTH * 0.5f, track) || !this->HasTrack(x - LENGTH, track))
                    continue;

                float inside = x, outside = std::min(x + STEP, outermost);
                for (int i = 0; i < 8; i++)
                {
                    const float middle = (inside + outside) * 0.5f;
                    (this->HasTrack(middle, track) ? inside : outside) = middle;
                }
                ends.push_back(Vector3(inside, track.height, track.side));
            }
        }
    }

private:
    bool HasTrack(float x, Track const& wanted) const
    {
        const std::vector<Track> tracks = this->FindTracks(x);
        return std::any_of(tracks.begin(), tracks.end(), [&wanted](Track const& track)
            { return std::abs(track.side - wanted.side) < 0.02f && std::abs(track.height - wanted.height) < 0.05f; });
    }

    std::vector<Track> FindTracks(float x) const
    {
        static const float MIN_DISTANCE = 1.47f, MAX_DISTANCE = 1.56f; // 1.435 m between them, and their own width
        static const float MAX_HEIGHT_DIFFERENCE = 0.01f;

        const std::vector<Strip> rails = this->FindRails(x);
        std::vector<Track> tracks;
        for (size_t i = 0; i < rails.size(); i++)
        {
            for (size_t k = i + 1; k < rails.size(); k++)
            {
                const float distance = rails[k].side - rails[i].side;
                if (distance > MIN_DISTANCE && distance < MAX_DISTANCE && std::abs(rails[k].height - rails[i].height) < MAX_HEIGHT_DIFFERENCE)
                {
                    tracks.push_back({ (rails[i].side + rails[k].side) * 0.5f, (rails[i].height + rails[k].height) * 0.5f });
                }
            }
        }
        return tracks;
    }

    std::vector<Strip> FindRails(float x) const
    {
        static const float MIN_WIDTH = 0.03f, MAX_WIDTH = 0.13f;
        static const float GAP = 0.002f, SAME_HEIGHT = 0.01f;

        struct Part { float from, to, height; };
        std::vector<Part> parts;
        for (size_t i = 0; i + 2 < m_tops.size(); i += 3)
        {
            Part part = { std::numeric_limits<float>::max(), -std::numeric_limits<float>::max(), 0.f };
            int num_hits = 0;
            for (int k = 0; k < 3; k++)
            {
                Vector3 const& a = m_tops[i + k];
                Vector3 const& b = m_tops[i + (k + 1) % 3];
                if ((a.x < x) == (b.x < x))
                    continue;

                const Vector3 hit = a + (b - a) * ((x - a.x) / (b.x - a.x));
                part.from = std::min(part.from, hit.z);
                part.to = std::max(part.to, hit.z);
                part.height += hit.y * 0.5f;
                num_hits++;
            }
            if (num_hits == 2) { parts.push_back(part); }
        }
        std::sort(parts.begin(), parts.end(), [](Part const& a, Part const& b) { return a.from < b.from; });

        // Triangles next to each other are one surface
        std::vector<Part> surfaces;
        for (Part const& part : parts)
        {
            auto joined = std::find_if(surfaces.begin(), surfaces.end(), [&part](Part const& surface)
                { return part.from < surface.to + GAP && std::abs(part.height - surface.height) < SAME_HEIGHT; });
            if (joined != surfaces.end())
                joined->to = std::max(joined->to, part.to);
            else
                surfaces.push_back(part);
        }
        std::vector<Strip> rails;
        for (Part const& surface : surfaces)
        {
            const float width = surface.to - surface.from;
            if (width > MIN_WIDTH && width < MAX_WIDTH) { rails.push_back({ (surface.from + surface.to) * 0.5f, surface.height }); }
        }
        return rails;
    }

    std::vector<Vector3> const& m_tops;
};

} // namespace

std::vector<FoundRailEnd> RoR::FindRailEnds(std::vector<Vector3> const& triangles)
{
    static const float MAX_WIDTH = 0.3f; // Of a triangle on a rail, to the side; saves time

    std::vector<FoundRailEnd> found;
    for (Vector3 const& direction : { Vector3::UNIT_X, Vector3::NEGATIVE_UNIT_X, Vector3::UNIT_Z, Vector3::NEGATIVE_UNIT_Z })
    {
        const Vector3 side = direction.crossProduct(Vector3::UNIT_Y);
        std::vector<Vector3> tops;
        for (size_t i = 0; i + 2 < triangles.size(); i += 3)
        {
            std::array<Vector3, 3> corners;
            for (int k = 0; k < 3; k++)
            {
                Vector3 const& corner = triangles[i + k];
                corners[k] = Vector3(corner.dotProduct(direction), corner.y, corner.dotProduct(side));
            }
            const Vector3 normal = (triangles[i + 1] - triangles[i]).crossProduct(triangles[i + 2] - triangles[i]);
            const auto range = std::minmax({ corners[0].z, corners[1].z, corners[2].z });
            if (std::abs(normal.y) > 0.9f * normal.length() && range.second - range.first < MAX_WIDTH)
            {
                tops.insert(tops.end(), corners.begin(), corners.end());
            }
        }
        std::vector<Vector3> ends;
        if (!tops.empty()) { Finder(tops).Run(ends); }
        for (Vector3 const& end : ends)
        {
            found.push_back({ direction * end.x + Vector3(0.f, end.y, 0.f) + side * end.z, direction });
        }
    }
    return found;
}
