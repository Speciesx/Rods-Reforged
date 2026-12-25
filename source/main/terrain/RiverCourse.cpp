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

#include "RiverCourse.h"

#include <fmt/format.h>

#include <OgreMath.h>

#include <algorithm>
#include <limits>
#include <locale>
#include <sstream>

using namespace RoR;

float RiverCourse::GetHeight(float x, float z) const
{
    float height = NO_WATER;
    float nearest = std::numeric_limits<float>::max();
    for (size_t i = 0; i + 1 < sections.size(); i++)
    {
        Section const& from = sections[i];
        Section const& to = sections[i + 1];
        const Ogre::Vector2 way(to.surface.x - from.surface.x, to.surface.z - from.surface.z);
        const Ogre::Vector2 position(x - from.surface.x, z - from.surface.z);
        const float part = Ogre::Math::Clamp(position.dotProduct(way) / std::max(way.squaredLength(), 1.0e-6f), 0.f, 1.f);
        const float distance = position.distance(way * part);
        const int side = (position.x * way.y - position.y * way.x > 0.f) ? 0 : 1;
        if (distance < nearest && distance < Ogre::Math::lerp(from.reach[side], to.reach[side], part))
        {
            nearest = distance;
            height = Ogre::Math::lerp(from.surface.y, to.surface.y, part);
        }
    }
    return height;
}

std::string RiverCourse::Write(std::vector<RiverCourse> const& courses)
{
    std::string text = "; Water of the rivers, made by the terrain editor\n";
    for (RiverCourse const& course : courses)
    {
        text += fmt::format("river {:.3f} {:.3f} {:.3f}\n", course.speed, course.clarity, course.foam);
        for (Section const& section : course.sections)
        {
            text += fmt::format("{:.2f} {:.3f} {:.2f} {:.2f} {:.2f}\n",
                section.surface.x, section.surface.y, section.surface.z, section.reach[0], section.reach[1]);
        }
    }
    return text;
}

bool RiverCourse::Read(std::string const& text, std::vector<RiverCourse>& courses)
{
    std::istringstream lines(text);
    std::string line;
    while (std::getline(lines, line))
    {
        line.erase(std::min(line.find(';'), line.size()));
        if (line.find_first_not_of(" \t\r") == std::string::npos)
            continue;

        std::istringstream values(line);
        values.imbue(std::locale::classic());
        if (line.find("river") != std::string::npos)
        {
            RiverCourse course;
            std::string keyword;
            if (!(values >> keyword >> course.speed >> course.clarity >> course.foam) || keyword != "river")
                return false;
            courses.push_back(course);
        }
        else
        {
            Section section;
            if (courses.empty()
                || !(values >> section.surface.x >> section.surface.y >> section.surface.z >> section.reach[0] >> section.reach[1]))
                return false;
            courses.back().sections.push_back(section);
        }
    }
    return true;
}
