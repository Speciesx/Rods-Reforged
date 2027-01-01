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
/// @brief The shape of a lake: a basin in a drawn shore, or a hollow which is already there. Doesn't touch the terrain.

#pragma once

#include "RiverShape.h"
#include "ShoreLine.h"

#include <iosfwd>
#include <limits>
#include <vector>

namespace RoR {

/// @addtogroup Terrain
/// @{

struct LakeSettings
{
    float      level = 0.f;              //!< Height of the water in the world
    bool       is_level_automatic = true; //!< As high as the water can be without running out
    float      depth = 8.f;              //!< Meters below the water, in the middle
    RiverRange angle = { 10.f, 35.f };   //!< Degrees, of the ground above and below the shore
    float      shallow_edge = 8.f;       //!< Meters to both sides of the shore where it's nearly flat
    int        bed_layer = 0;            //!< Texture layers of the terrain
    int        shore_layer = 0;
    float      clarity = 4.f;            //!< See `RiverWaterSettings`
    float      waves = 0.3f;             //!< 0 - 1
    WaterColour colour;
    bool       raises_ground = true;     //!< Where the ground around the lake is lower than its water
    bool       removes_trees = true;     //!< Those in the water

    bool operator==(LakeSettings const& other) const
    {
        return level == other.level && is_level_automatic == other.is_level_automatic && depth == other.depth && angle == other.angle
            && shallow_edge == other.shallow_edge && bed_layer == other.bed_layer && shore_layer == other.shore_layer
            && clarity == other.clarity && waves == other.waves && colour == other.colour && raises_ground == other.raises_ground && removes_trees == other.removes_trees;
    }
};

class LakeShape
{
public:
    typedef RiverShape::GetHeight GetHeight;

    LakeShape() = default;
    /// @param points X, Z of the shore, at least three. Changes `settings.level` if it's automatic
    static LakeShape Dig(std::vector<Ogre::Vector2> const& points, LakeSettings& settings, GetHeight const& get_ground);
    /// All ground around `place` which is lower than the water and connected with it. Changes `settings.level` if it's automatic
    /// @param spacing Meters between two heights of the terrain
    /// @param is_on_map The water must not reach the edge of the map
    static LakeShape Fill(Ogre::Vector2 const& place, LakeSettings& settings, float spacing, GetHeight const& get_ground, std::function<bool(float x, float z)> const& is_on_map);
    static std::vector<Ogre::Vector2> MakeCurve(std::vector<Ogre::Vector2> const& points); //!< Closed, through all points

    bool  IsEmpty() const { return m_shore.GetPoints().empty(); } //!< There can't be a lake: the water would run out, or it's too large
    bool  IsFilled() const { return m_is_filled; } //!< Leaves the ground as it is
    ShoreLine const& GetShore() const { return m_shore; }
    float GetWaterHeight() const { return m_settings.level; }
    float GetLowestShore() const { return m_lowest_shore; } //!< Height of the ground there. The water would run out if it was higher
    Ogre::Vector2 const& GetLowestPlace() const { return m_lowest_place; }
    void  GetArea(Ogre::Vector2& min, Ogre::Vector2& max) const; //!< X, Z, with the ground around it which changes

    bool  IsInside(Ogre::Vector2 const& place) const { return m_shore.IsInside(place); }
    /// Like for a river; `bed` is the ground of the lake or the bank as it's made, not reaching up to the ground
    RiverHit Locate(Ogre::Vector2 const& place) const;
    float GetGround(RiverHit const& hit, float ground) const; //!< How high the ground is with the lake. `hit`: of this place
    Ogre::Vector2 MoveInside(Ogre::Vector2 const& place, float distance) const; //!< To the nearest place which is so far from the shore, or as far as there is room

    void Write(std::ostream& stream) const;
    bool Read(std::istream& stream, LakeSettings const& settings); //!< False if the data is damaged

private:
    void SetShore(std::vector<Ogre::Vector2> const& points);
    void ComputeReach(GetHeight const& get_ground);

    LakeSettings  m_settings;
    ShoreLine     m_shore;
    bool          m_is_filled = false;
    float         m_reach = 0.f; //!< Meters beside the shore where the ground changes
    float         m_lowest_shore = 0.f;
    Ogre::Vector2 m_lowest_place = Ogre::Vector2::ZERO;
};

/// @} // addtogroup Terrain

} // namespace RoR
