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

#include "ShoreLine.h"

#include <OgreMath.h>

#include <algorithm>
#include <cmath>
#include <limits>

using namespace RoR;
using Ogre::Math;
using Ogre::Vector2;

static const float CELL_SIZE = 16.f; // Meters

/// Which side of the line from `a` to `b` this is
static bool IsLeft(Vector2 const& a, Vector2 const& b, Vector2 const& place)
{
    return (static_cast<double>(b.x) - a.x) * (static_cast<double>(place.y) - a.y) - (static_cast<double>(b.y) - a.y) * (static_cast<double>(place.x) - a.x) > 0.0;
}

ShoreLine::ShoreLine(std::vector<Vector2> const& points): m_points(points)
{
    if (points.size() < 3)
    {
        m_points.clear();
        return;
    }

    m_min = m_max = points.front();
    for (Vector2 const& point : points)
    {
        m_min.makeFloor(point);
        m_max.makeCeil(point);
    }
    m_columns = this->GetColumn(m_max.x) + 1;
    m_rows = this->GetRow(m_max.y) + 1;
    m_cells.resize(static_cast<size_t>(m_columns) * m_rows);

    std::vector<std::vector<float>> crossings(m_rows); // X, where the line crosses the middle of a row
    for (size_t i = 0; i < points.size(); i++)
    {
        Vector2 const& a = points[i];
        Vector2 const& b = points[(i + 1) % points.size()];
        const int first_row = this->GetRow(std::min(a.y, b.y)), last_row = this->GetRow(std::max(a.y, b.y));
        for (int row = first_row; row <= last_row; row++)
        {
            for (int column = this->GetColumn(std::min(a.x, b.x)); column <= this->GetColumn(std::max(a.x, b.x)); column++)
            {
                m_cells[static_cast<size_t>(row) * m_columns + column].pieces.push_back(static_cast<int>(i));
            }
            const float z = this->GetCentre(0, row).y;
            if ((a.y > z) != (b.y > z)) { crossings[row].push_back(a.x + (b.x - a.x) * (z - a.y) / (b.y - a.y)); }
        }
    }
    for (int row = 0; row < m_rows; row++)
    {
        for (int column = 0; column < m_columns; column++)
        {
            const float x = this->GetCentre(column, row).x;
            const auto count = std::count_if(crossings[row].begin(), crossings[row].end(), [x](float crossing) { return crossing < x; });
            m_cells[static_cast<size_t>(row) * m_columns + column].is_inside = count % 2 != 0;
        }
    }
}

int ShoreLine::GetColumn(float x) const { return static_cast<int>(std::floor((x - m_min.x) / CELL_SIZE)); }

int ShoreLine::GetRow(float z) const { return static_cast<int>(std::floor((z - m_min.y) / CELL_SIZE)); }

Vector2 ShoreLine::GetCentre(int column, int row) const
{
    return m_min + Vector2(static_cast<float>(column) + 0.5f, static_cast<float>(row) + 0.5f) * CELL_SIZE;
}

float ShoreLine::GetSize() const
{
    double size = 0.0;
    for (size_t i = 0; i < m_points.size(); i++)
    {
        const Vector2 a = m_points[i] - m_min, b = m_points[(i + 1) % m_points.size()] - m_min;
        size += static_cast<double>(a.x) * b.y - static_cast<double>(b.x) * a.y;
    }
    return static_cast<float>(std::abs(size) * 0.5);
}

bool ShoreLine::IsInside(Vector2 const& place) const
{
    const int column = this->GetColumn(place.x), row = this->GetRow(place.y);
    if (!this->IsCell(column, row))
        return false;

    // Each time the shore is crossed on the way to the centre, it changes
    Cell const& cell = m_cells[static_cast<size_t>(row) * m_columns + column];
    const Vector2 centre = this->GetCentre(column, row);
    bool is_inside = cell.is_inside;
    for (int i : cell.pieces)
    {
        Vector2 const& a = m_points[i];
        Vector2 const& b = m_points[(static_cast<size_t>(i) + 1) % m_points.size()];
        if (IsLeft(place, centre, a) != IsLeft(place, centre, b) && IsLeft(a, b, place) != IsLeft(a, b, centre)) { is_inside = !is_inside; }
    }
    return is_inside;
}

ShoreLine::Place ShoreLine::Locate(Vector2 const& place, float limit) const
{
    Place found;
    found.beside = limit;
    if (m_points.empty())
        return found;

    float nearest2 = limit * limit;
    const int column = this->GetColumn(place.x), row = this->GetRow(place.y);
    auto search = [&](int c, int r)
    {
        if (!this->IsCell(c, r))
            return;
        for (int i : m_cells[static_cast<size_t>(r) * m_columns + c].pieces)
        {
            Vector2 const& a = m_points[i];
            const Vector2 way = m_points[(static_cast<size_t>(i) + 1) % m_points.size()] - a;
            const Vector2 on_shore = a + way * Math::Clamp((place - a).dotProduct(way) / std::max(way.squaredLength(), 1.0e-6f), 0.f, 1.f);
            const float distance2 = on_shore.squaredDistance(place);
            if (distance2 < nearest2)
            {
                nearest2 = distance2;
                found.nearest = on_shore;
            }
        }
    };
    // Cells in squares around the place. Those outside can't have anything nearer than the squares within them are wide
    const int skipped = std::max({ 0, -column, -row, column - m_columns + 1, row - m_rows + 1 });
    for (int ring = skipped; std::max(0.f, (ring - 1) * CELL_SIZE) <= std::sqrt(nearest2); ring++)
    {
        for (int i = -ring; i <= ring; i++)
        {
            search(column + i, row - ring);
            if (ring > 0) { search(column + i, row + ring); }
        }
        for (int i = -ring + 1; i < ring; i++)
        {
            search(column - ring, row + i);
            search(column + ring, row + i);
        }
    }
    found.beside = std::sqrt(nearest2) * (this->IsInside(place) ? -1.f : 1.f);
    return found;
}
