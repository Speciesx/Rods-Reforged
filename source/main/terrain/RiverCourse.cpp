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
#include <cmath>
#include <limits>
#include <locale>
#include <sstream>

using namespace RoR;

static const float CELL_SIZE = 32.f; // Meters

static int GetCell(float coord) { return static_cast<int>(std::floor(coord / CELL_SIZE)); }

static uint64_t GetCellKey(int x, int z) { return (static_cast<uint64_t>(static_cast<uint32_t>(x)) << 32) | static_cast<uint32_t>(z); }

RiverHeights::RiverHeights(InlandWater const& water)
{
    for (LakeWater const& lake : water.lakes) { m_lakes.push_back({ ShoreLine(lake.shore), lake.height }); }

    std::vector<RiverCourse> const& courses = water.rivers;
    for (size_t river = 0; river < courses.size(); river++)
    {
        std::vector<RiverCourse::Section> const& sections = courses[river].sections;
        for (size_t i = 0; i + 1 < sections.size(); i++)
        {
            RiverCourse::Section const& from = sections[i];
            RiverCourse::Section const& to = sections[i + 1];
            const float reach = std::max({ from.reach[0], from.reach[1], to.reach[0], to.reach[1] });
            const int last_x = GetCell(std::max(from.surface.x, to.surface.x) + reach);
            const int last_z = GetCell(std::max(from.surface.z, to.surface.z) + reach);
            for (int x = GetCell(std::min(from.surface.x, to.surface.x) - reach); x <= last_x; x++)
            {
                for (int z = GetCell(std::min(from.surface.z, to.surface.z) - reach); z <= last_z; z++)
                {
                    m_cells[GetCellKey(x, z)].push_back({ river, from, to });
                }
            }
        }
    }
}

float RiverHeights::GetHeight(float x, float z) const
{
    float highest = RiverCourse::NO_WATER;
    for (Lake const& lake : m_lakes)
    {
        if (lake.height > highest && lake.shore.IsInside(Ogre::Vector2(x, z))) { highest = lake.height; }
    }
    const auto cell = m_cells.find(GetCellKey(GetCell(x), GetCell(z)));
    if (cell == m_cells.end())
        return highest;

    float height = RiverCourse::NO_WATER; // Of the current river
    float nearest = std::numeric_limits<float>::max();
    size_t river = cell->second.front().river;
    for (Piece const& piece : cell->second) // Those of a river are in a row
    {
        if (piece.river != river)
        {
            highest = std::max(highest, height);
            height = RiverCourse::NO_WATER;
            nearest = std::numeric_limits<float>::max();
            river = piece.river;
        }
        RiverCourse::Section const& from = piece.from;
        RiverCourse::Section const& to = piece.to;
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
    return std::max(highest, height);
}

static std::string WriteColour(WaterColour const& colour)
{
    return colour.is_own ? fmt::format(" {:.3f} {:.3f} {:.3f}", colour.red, colour.green, colour.blue) : std::string();
}

/// At the end of a line; it may be missing
static WaterColour ReadColour(std::istringstream& values)
{
    WaterColour colour;
    colour.is_own = static_cast<bool>(values >> colour.red >> colour.green >> colour.blue);
    return colour.is_own ? colour : WaterColour();
}

std::string InlandWater::Write() const
{
    std::string text = "; Water of the rivers and lakes, made by the terrain editor\n";
    for (RiverCourse const& course : rivers)
    {
        text += fmt::format("river {:.3f} {:.3f} {:.3f}{}\n", course.speed, course.clarity, course.foam, WriteColour(course.colour));
        for (RiverCourse::Section const& section : course.sections)
        {
            text += fmt::format("{:.2f} {:.3f} {:.2f} {:.2f} {:.2f}\n",
                section.surface.x, section.surface.y, section.surface.z, section.reach[0], section.reach[1]);
        }
    }
    for (LakeWater const& lake : lakes)
    {
        text += fmt::format("lake {:.3f} {:.3f} {:.3f}{}\n", lake.height, lake.clarity, lake.waves, WriteColour(lake.colour));
        for (Ogre::Vector2 const& place : lake.shore) { text += fmt::format("{:.2f} {:.2f}\n", place.x, place.y); }
    }
    return text;
}

bool InlandWater::Read(std::string const& text)
{
    bool is_lake = false; // Of the current lines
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
            course.colour = ReadColour(values);
            rivers.push_back(course);
            is_lake = false;
        }
        else if (line.find("lake") != std::string::npos)
        {
            LakeWater lake;
            std::string keyword;
            if (!(values >> keyword >> lake.height >> lake.clarity >> lake.waves) || keyword != "lake")
                return false;
            lake.colour = ReadColour(values);
            lakes.push_back(lake);
            is_lake = true;
        }
        else if (is_lake)
        {
            Ogre::Vector2 place;
            if (!(values >> place.x >> place.y))
                return false;
            lakes.back().shore.push_back(place);
        }
        else
        {
            RiverCourse::Section section;
            if (rivers.empty()
                || !(values >> section.surface.x >> section.surface.y >> section.surface.z >> section.reach[0] >> section.reach[1]))
                return false;
            rivers.back().sections.push_back(section);
        }
    }
    return true;
}
