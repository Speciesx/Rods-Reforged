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

#include "RiverCourse.h"

#include <OgreVector.h>

#include <array>
#include <cstdint>
#include <functional>
#include <iosfwd>
#include <limits>
#include <vector>

namespace RoR {

/// @addtogroup Terrain
/// @{

/// Changes along the river between both values, always in the same way for the same river. The banks are steep on the outside of bends, where
/// the water would cut into them, and flat on the inside. Only the depth changes evenly from one to the
/// other: ups and downs of the bed would look like waves
struct RiverRange
{
    float from, to;

    bool operator==(RiverRange const& other) const { return from == other.from && to == other.to; }
};

/// What fills the bed
struct RiverWaterSettings
{
    bool  exists = true;
    float level = 0.7f;    //!< Part of the depth
    float speed = 1.f;     //!< Meters per second where it's nearly flat. Faster where it's steep
    float clarity = 2.5f;  //!< Meters. Deeper, the bed can hardly be seen
    float foam = 0.6f;     //!< 0 - 1, in rapids and at the shore
    WaterColour colour;

    bool operator==(RiverWaterSettings const& other) const
    {
        return exists == other.exists && level == other.level && speed == other.speed && clarity == other.clarity && foam == other.foam
            && colour == other.colour;
    }
};

struct RiverSettings
{
    RiverRange width = { 5.f, 18.f };  //!< Meters, of the bed. The banks move independently
    RiverRange depth = { 2.f, 4.4f };  //!< Meters, at the start and the end. `only_downhill`: at the higher and the lower end
    RiverRange angle = { 20.f, 50.f }; //!< Degrees, of each bank
    float      soft_edge = 1.f;        //!< Meters, where the bank meets the ground
    bool       only_downhill = true;   //!< Cuts through hills instead of running over them
    int        bed_layer = 0;          //!< Texture layers of the terrain
    int        bank_layer = 0;
    RiverWaterSettings water;
    bool       has_delta = false;      //!< At the end, unless it flows into other water
    int        delta_arms = 5;
    float      delta_length = 50.f;    //!< Meters, of the longest arm
    static constexpr int   MIN_DELTA_ARMS = 2, MAX_DELTA_ARMS = 8;
    static constexpr float MIN_DELTA_LENGTH = 20.f, MAX_DELTA_LENGTH = 300.f;

    bool operator==(RiverSettings const& other) const
    {
        return width == other.width && depth == other.depth && angle == other.angle && soft_edge == other.soft_edge
            && only_downhill == other.only_downhill && bed_layer == other.bed_layer && bank_layer == other.bank_layer
            && water == other.water && has_delta == other.has_delta && delta_arms == other.delta_arms
            && delta_length == other.delta_length;
    }
};

/// A cross-section. Arrays: left, right, looking from the first point to the last one
struct RiverSection
{
    Ogre::Vector3        position = Ogre::Vector3::ZERO;  //!< On the bed
    Ogre::Vector2        direction = Ogre::Vector2::ZERO; //!< X, Z
    float                along = 0.f;      //!< Meters from the first point
    float                mark = 0.f;       //!< Same, but in the pattern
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
    float water = 0.f;                                //!< Height its water has, or would have
    bool  is_delta = false;                           //!< In or beside an arm of the delta

    bool IsNear() const { return beside != std::numeric_limits<float>::max(); }
    float GetBankHeight() const; //!< Of the bank without the ground
    float GetBankPart(float ground) const; //!< How far up the bank this is: 0 = at the bed, 1 = where it meets the ground
    float Carve(float ground, float soft_edge) const; //!< Never higher than the ground
};

/// -1 to 1, changes over `length` meters and also over shorter distances. Always the same at the same place
float GetGroundNoise(float x, float z, float length);

/// Goes through all points without loops or overshooting. `part`: 0 - 1, from the second to the third one
Ogre::Vector2 GetCurvePoint(std::array<Ogre::Vector2, 4> const& p, float part);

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

class LakeShape;

class RiverShape
{
public:
    typedef std::function<float(float x, float z)> GetHeight;

    struct Surroundings
    {
        GetHeight get_natural_ground; //!< Before there were any rivers: decides about the height
        GetHeight get_ground;         //!< As it is now. Null: only the course and width, for a preview
        std::vector<RiverShape const*> main_rivers;  //!< Where this one meets them, it takes on their height
        std::vector<RiverShape const*> other_rivers; //!< An end in one of these is open, without a bank around it. Includes `main_rivers`
        std::vector<LakeShape const*>  lakes; //!< A river which begins or ends in one has the height of its water there
        float     sea_height = std::numeric_limits<float>::lowest();
    };
    /// The nearest place of a river
    struct Place
    {
        Ogre::Vector2 middle = Ogre::Vector2::ZERO; //!< X, Z
        RiverHit      hit;            //!< `beside` is also set far away
        bool          is_inside = false; //!< On the bed or its banks
        float         along = 0.f;    //!< Like in the sections
        float         mark = 0.f;
    };

    RiverShape() {}
    /// @param points X, Z; at least two
    /// @param seed Another river changes its width and banks in another way
    /// @param marks For each point, where in this pattern it is, in meters. So the rest of a river stays as it is when a point moves
    /// An end in one of the lakes is shortened, the current doesn't go on through the whole lake.
    /// An end in one of the `main_rivers` turns into the direction of its current, and runs along its bank for a while
    RiverShape(std::vector<Ogre::Vector2> const& points, RiverSettings const& settings, uint32_t seed, std::vector<float> const& marks, Surroundings const& surroundings);

    std::vector<RiverSection> const& GetSections() const { return m_sections; } //!< Without the delta
    std::vector<RiverShape> const& GetArms() const { return m_arms; } //!< Of the delta, away from the river
    RiverSection const& GetSectionAt(int point) const { return m_sections[m_point_sections[point]]; }
    int   GetNumPoints() const { return static_cast<int>(m_point_sections.size()); }
    float GetLength() const { return m_sections.empty() ? 0.f : m_sections.back().along; }
    float GetSlope() const; //!< Of the bed, height per length
    float GetWaterHeight(int section) const { return m_water_heights[section]; } //!< Not in a preview
    float GetWaterHeightAt(int point) const { return m_water_heights[m_point_sections[point]]; }
    bool  FlowsToFirst() const { return m_flow < 0; } //!< Against the order of the sections
    RiverSection const& GetMouth() const { return this->FlowsToFirst() ? m_sections.front() : m_sections.back(); }
    bool  EndsInRiver() const { return m_open_ends[this->FlowsToFirst() ? 0 : 1]; }
    Ogre::Vector2 GetPlaceAtMark(float mark) const; //!< In the middle
    void  ComputeWater(RiverSettings const& settings); //!< Without the influence of other rivers, for files from before there was water

    void Write(std::ostream& stream) const;
    bool Read(std::istream& stream, bool has_water, bool has_arms); //!< False if the data is damaged. `has_water`: else, `ComputeWater()` is needed

    void GetArea(Ogre::Vector2& min, Ogre::Vector2& max) const; //!< X, Z. With the delta
    Place Locate(Ogre::Vector2 const& position) const; //!< Without the delta
    Place LocateWithArms(Ogre::Vector2 const& position) const;
    /// @param main_rivers Near their beds the height goes over into theirs
    /// @return Row by row
    std::vector<RiverHit> Measure(RiverGrid const& grid, std::vector<RiverShape const*> const& main_rivers) const;

private:
    void ComputeBanks(RiverSettings const& settings, float spacing, uint32_t seed);
    /// Where the river joins or leaves another one: it runs along the bank there, which makes the other one wider
    struct Junction
    {
        std::vector<Ogre::Vector2> points;      //!< Away from the river, in place of its end. Empty: there is none
        std::vector<float>         half_widths;
    };
    static Junction FindLake(std::vector<Ogre::Vector2> const& points, bool is_last, RiverSettings const& settings, Surroundings const& surroundings);
    static Junction FindJunction(std::vector<Ogre::Vector2> const& points, bool is_last, RiverSettings const& settings, Surroundings const& surroundings);
    void ComputeCourse(std::vector<Ogre::Vector2> const& points, std::array<Junction, 2> const& junctions, std::vector<float>& fixed_widths, std::vector<float>& fixed_shares);
    void MakeDelta(RiverSettings const& settings, uint32_t seed, GetHeight const& get_ground);
    bool MakeArm(std::vector<Ogre::Vector2> const& points, std::vector<float> const& half_widths, float water_height, float depth, RiverSettings const& settings, GetHeight const& get_ground);
    float GetWaterHeightNear(Ogre::Vector2 const& position) const;
    void ComputeHeights(RiverSettings const& settings, GetHeight const& get_ground);
    void JoinRiver(RiverShape const& main);
    void JoinWater(RiverShape const& main);
    void KeepWaterBetweenBanks(RiverSettings const& settings, Surroundings const& surroundings);
    void JoinLake(LakeShape const& lake, RiverSettings const& settings, bool is_water);
    std::vector<Place> LocateSections(RiverShape const& main) const;
    void JoinHeights(std::vector<float>& heights, std::vector<Place> const& places, float RiverHit::* main_height) const;
    float GetDepth(RiverSettings const& settings, int section) const;
    void ComputeEdges(RiverSettings const& settings, GetHeight const& get_ground);

    std::vector<RiverSection> m_sections;
    std::vector<int>          m_point_sections;
    std::vector<float>        m_water_heights; //!< Of the sections
    std::vector<RiverShape>   m_arms;
    std::array<bool, 2>       m_open_ends = {}; //!< First, last
    int                       m_flow = 0;       //!< Down to the last (1) or the first section (-1), 0: may go up and down
};

/// @} // addtogroup Terrain

} // namespace RoR
