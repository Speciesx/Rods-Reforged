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

/// @file
/// @brief The outline of a lake.

#pragma once

#include <OgreVector.h>

#include <vector>

namespace RoR {

/// @addtogroup Terrain
/// @{

/// A closed line, seen from above. The game asks for each corner of the water and for each blade of grass where it is,
/// so only the pieces of the line which are near are looked at.
class ShoreLine
{
public:
    struct Place
    {
        float         beside = 0.f; //!< Meters from the shore, negative in the lake
        Ogre::Vector2 nearest = Ogre::Vector2::ZERO; //!< On the shore. Only set if that is nearer than the limit
    };

    ShoreLine() = default;
    explicit ShoreLine(std::vector<Ogre::Vector2> const& points); //!< X, Z. The last one is connected with the first one

    std::vector<Ogre::Vector2> const& GetPoints() const { return m_points; }
    Ogre::Vector2 const& GetMin() const { return m_min; }
    Ogre::Vector2 const& GetMax() const { return m_max; }
    float GetSize() const; //!< Square meters
    bool  IsInside(Ogre::Vector2 const& place) const;
    Place Locate(Ogre::Vector2 const& place, float limit) const; //!< Further away, `beside` is the limit

private:
    int  GetColumn(float x) const;
    int  GetRow(float z) const;
    bool IsCell(int column, int row) const { return column >= 0 && row >= 0 && column < m_columns && row < m_rows; }
    Ogre::Vector2 GetCentre(int column, int row) const;

    struct Cell
    {
        std::vector<int> pieces;            //!< Which may reach into it. Each is the first of two points
        bool             is_inside = false; //!< Its centre
    };

    std::vector<Ogre::Vector2> m_points;
    Ogre::Vector2              m_min = Ogre::Vector2::ZERO, m_max = Ogre::Vector2::ZERO;
    int                        m_columns = 0, m_rows = 0;
    std::vector<Cell>          m_cells; //!< Row by row
};

/// @} // addtogroup Terrain

} // namespace RoR
