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
/// @brief The shape of a river bed: a curve through points with banks on both sides. Doesn't touch the terrain.

#pragma once

#include <OgreVector.h>

#include <array>
#include <cstdint>
#include <functional>
#include <limits>
#include <vector>

namespace RoR {

/// @addtogroup Terrain
/// @{

/// Changes along the river between both values, always in the same way for the same river
struct RiverRange
{
    float from, to;

    bool operator==(RiverRange const& other) const { return from == other.from && to == other.to; }
};

struct RiverSettings
{
    RiverRange width = { 5.f, 18.f };  //!< Meters, of the bed. The banks move independently
    RiverRange depth = { 2.f, 4.4f };  //!< Meters
    RiverRange angle = { 20.f, 50.f }; //!< Degrees, of each bank
    float      soft_edge = 1.f;        //!< Meters, where the bank meets the ground
    bool       only_downhill = true;   //!< Cuts through hills instead of running over them
    int        bed_layer = 0;          //!< Texture layers of the terrain
    int        bank_layer = 0;

    bool operator==(RiverSettings const& other) const
    {
        return width == other.width && depth == other.depth && angle == other.angle && soft_edge == other.soft_edge
            && only_downhill == other.only_downhill && bed_layer == other.bed_layer && bank_layer == other.bank_layer;
    }
};

/// A cross-section. Arrays: left, right, looking from the first point to the last one
struct RiverSection
{
    Ogre::Vector3        position = Ogre::Vector3::ZERO;  //!< On the bed
    Ogre::Vector2        direction = Ogre::Vector2::ZERO; //!< X, Z
    float                along = 0.f;      //!< Meters from the first point
    float                ground = 0.f;     //!< Height before
    std::array<float, 2> half_width = {};
    std::array<float, 2> slope = {};       //!< Of the bank, height per length
    std::array<float, 2> edge = {};        //!< Meters from the middle to where the bank meets the ground
};

/// Of a place beside or in the river
struct RiverHit
{
    float beside = std::numeric_limits<float>::max(); //!< Meters from the edge of the bed, negative on it. `max()`: too far away
    float bed = 0.f;                                  //!< Height
    float slope = 0.f;

    bool IsNear() const { return beside != std::numeric_limits<float>::max(); }
    float GetBankHeight() const; //!< Of the bank without the ground
    float Carve(float ground, float soft_edge) const; //!< Never higher than the ground
};

/// Places in the world in rows and columns
struct RiverGrid
{
    float left, top;       //!< World X, Z of column and row 0
    float step_x, step_z;  //!< May be negative
    int   first_column, first_row, columns, rows;

    float WorldX(int column) const { return left + (first_column + column) * step_x; }
    float WorldZ(int row) const { return top + (first_row + row) * step_z; }
    /// Only the part of a square grid which the river may reach
    static RiverGrid Crop(float left, float top, float step_x, float step_z, int size, Ogre::Vector2 const& area_min, Ogre::Vector2 const& area_max);
};

class RiverShape
{
public:
    typedef std::function<float(float x, float z)> GetHeight;

    RiverShape() {}
    /// @param points X, Z; at least two
    /// @param seed Another river changes its width, depth and banks in another way
    /// @param start Meters: where in this pattern the first point is
    /// @param get_ground Empty: only the course and width, for a preview
    RiverShape(std::vector<Ogre::Vector2> const& points, RiverSettings const& settings, uint32_t seed, float start, GetHeight const& get_ground);

    std::vector<RiverSection> const& GetSections() const { return m_sections; }
    RiverSection const& GetSectionAt(int point) const { return m_sections[m_point_sections[point]]; }
    float GetLength() const { return m_sections.empty() ? 0.f : m_sections.back().along; }
    float GetSlope() const; //!< Of the bed, height per length

    void GetArea(Ogre::Vector2& min, Ogre::Vector2& max) const; //!< X, Z
    std::vector<RiverHit> Measure(RiverGrid const& grid) const; //!< Row by row

private:
    void ComputeCourse(std::vector<Ogre::Vector2> const& points);
    void ComputeHeights(RiverSettings const& settings, GetHeight const& get_ground, std::vector<float> const& depths);
    void ComputeEdges(RiverSettings const& settings, GetHeight const& get_ground);

    std::vector<RiverSection> m_sections;
    std::vector<int>          m_point_sections;
};

/// @} // addtogroup Terrain

} // namespace RoR
