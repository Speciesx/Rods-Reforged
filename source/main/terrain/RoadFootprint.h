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
/// @brief Which part of the terrain is covered by roads.

#pragma once

#include <OgreVector.h>

#include <array>
#include <unordered_map>
#include <vector>

namespace RoR {

/// @addtogroup Terrain
/// @{

/// Seen from above, for looking up many places (grass)
class RoadFootprint
{
public:
    static constexpr float MAX_CLEARANCE = 5.f;

    struct Area { float min_x, min_z, max_x, max_z; };

    /// @param tree_clearance Between its edge and the trunk of a tree, up to `MAX_CLEARANCE`
    void AddStrip(Ogre::Vector3 const& start, Ogre::Vector3 const& end, float half_width, float tree_clearance);
    void AddTriangle(Ogre::Vector3 const& a, Ogre::Vector3 const& b, Ogre::Vector3 const& c, float margin, float tree_clearance);

    /// @param clearance Also this far beside the road, up to `MAX_CLEARANCE`
    bool Covers(float x, float z, float clearance) const;
    bool CoversTree(float x, float z) const;
    /// Around everything that only one of them has
    std::vector<Area> GetDifferences(RoadFootprint const& other) const;

private:
    struct Shape
    {
        std::array<Ogre::Vector2, 3> corners; //!< A strip is a triangle without area
        float                        margin = 0.f;
        float                        tree_clearance = 0.f;

        float GetDistance(Ogre::Vector2 const& point) const; //!< From the triangle, 0 inside
        Area  GetArea(float clearance) const;
        bool  operator<(Shape const& other) const;
    };

    void AddShape(Shape const& shape);

    std::vector<Shape>                         m_shapes;
    std::unordered_map<long long, std::vector<int>> m_cells; //!< Shapes near each cell of a grid
};

/// @} // addtogroup Terrain

} // namespace RoR
