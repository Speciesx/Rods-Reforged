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

#include "RoadFootprint.h"

#include <OgreMath.h>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <tuple>

using namespace RoR;
using Ogre::Vector2;
using Ogre::Vector3;

static const float CELL_SIZE = 10.f;

static int GetCell(float position)
{
    return static_cast<int>(std::floor(position / CELL_SIZE));
}

static long long GetCellKey(int x, int z)
{
    return (static_cast<long long>(x) << 32) ^ static_cast<unsigned int>(z);
}

float RoadFootprint::Shape::GetDistance(Vector2 const& point) const
{
    float nearest = Ogre::Math::POS_INFINITY;
    bool has_left = false, has_right = false;
    for (int i = 0; i < 3; i++)
    {
        const Vector2 side = corners[(i + 1) % 3] - corners[i];
        const Vector2 to_point = point - corners[i];
        const float length_sq = side.squaredLength();
        const float t = length_sq > 0.f ? Ogre::Math::Clamp(to_point.dotProduct(side) / length_sq, 0.f, 1.f) : 0.f;
        nearest = std::min(nearest, (to_point - side * t).length());

        const float turn = side.crossProduct(to_point);
        has_left |= turn >= 0.f;
        has_right |= turn <= 0.f;
    }
    const float area = (corners[1] - corners[0]).crossProduct(corners[2] - corners[0]);
    const bool is_inside = area != 0.f && !(has_left && has_right);
    return is_inside ? 0.f : nearest;
}

RoadFootprint::Area RoadFootprint::Shape::GetArea(float clearance) const
{
    const float reach = margin + clearance;
    return {
        std::min({corners[0].x, corners[1].x, corners[2].x}) - reach, std::min({corners[0].y, corners[1].y, corners[2].y}) - reach,
        std::max({corners[0].x, corners[1].x, corners[2].x}) + reach, std::max({corners[0].y, corners[1].y, corners[2].y}) + reach };
}

bool RoadFootprint::Shape::operator<(Shape const& other) const
{
    auto get_values = [](Shape const& s)
    {
        return std::make_tuple(s.corners[0].x, s.corners[0].y, s.corners[1].x, s.corners[1].y, s.corners[2].x, s.corners[2].y, s.margin, s.tree_clearance);
    };
    return get_values(*this) < get_values(other);
}

void RoadFootprint::AddStrip(Vector3 const& start, Vector3 const& end, float half_width, float tree_clearance)
{
    this->AddTriangle(start, end, end, half_width, tree_clearance);
}

void RoadFootprint::AddTriangle(Vector3 const& a, Vector3 const& b, Vector3 const& c, float margin, float tree_clearance)
{
    Shape shape;
    shape.corners = { Vector2(a.x, a.z), Vector2(b.x, b.z), Vector2(c.x, c.z) };
    shape.margin = margin;
    shape.tree_clearance = std::min(tree_clearance, MAX_CLEARANCE);
    this->AddShape(shape);
}

void RoadFootprint::AddShape(Shape const& shape)
{
    const int index = static_cast<int>(m_shapes.size());
    m_shapes.push_back(shape);

    const Area area = shape.GetArea(MAX_CLEARANCE);
    for (int x = GetCell(area.min_x); x <= GetCell(area.max_x); x++)
    {
        for (int z = GetCell(area.min_z); z <= GetCell(area.max_z); z++)
        {
            m_cells[GetCellKey(x, z)].push_back(index);
        }
    }
}

bool RoadFootprint::Covers(float x, float z, float clearance) const
{
    const auto cell = m_cells.find(GetCellKey(GetCell(x), GetCell(z)));
    if (cell == m_cells.end())
        return false;

    const Vector2 point(x, z);
    const float reach = std::min(clearance, MAX_CLEARANCE);
    return std::any_of(cell->second.begin(), cell->second.end(),
        [this, &point, reach](int index) { return m_shapes[index].GetDistance(point) < m_shapes[index].margin + reach; });
}

bool RoadFootprint::CoversTree(float x, float z) const
{
    const auto cell = m_cells.find(GetCellKey(GetCell(x), GetCell(z)));
    if (cell == m_cells.end())
        return false;

    const Vector2 point(x, z);
    return std::any_of(cell->second.begin(), cell->second.end(),
        [this, &point](int index) { return m_shapes[index].GetDistance(point) < m_shapes[index].margin + m_shapes[index].tree_clearance; });
}

std::vector<RoadFootprint::Area> RoadFootprint::GetDifferences(RoadFootprint const& other) const
{
    std::vector<Shape> mine = m_shapes, others = other.m_shapes, differences;
    std::sort(mine.begin(), mine.end());
    std::sort(others.begin(), others.end());
    std::set_symmetric_difference(mine.begin(), mine.end(), others.begin(), others.end(), std::back_inserter(differences));

    std::vector<Area> areas;
    for (Shape const& shape : differences)
    {
        areas.push_back(shape.GetArea(MAX_CLEARANCE));
    }
    return areas;
}
