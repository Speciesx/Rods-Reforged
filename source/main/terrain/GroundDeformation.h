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
/// @brief Soft ground which vehicles press down.

#pragma once

#include <Ogre.h>

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace RoR {

/// @addtogroup Terrain
/// @{

/// How a kind of ground gives way. Sinkage after Bekker: pressure = stiffness * depth ^ exponent
struct SoilProperties
{
    float max_depth = 0.f;      //!< Meters, how far the load alone can press it down
    float dig_depth = 0.f;      //!< Meters, how far spinning wheels get. Below is solid ground
    float stiffness = 1000.f;   //!< kPa, the pressure which presses it down by one meter
    float exponent = 1.f;
    float slope = 40.f;         //!< Degrees, steeper walls of a rut collapse
    float digging = 0.f;        //!< Cubic meters a spinning wheel removes per megajoule of friction
    float bulge = 0.f;          //!< Part of the pressed volume which comes up again next to the track
    float dirt = 0.f;           //!< 0 = looks the same below the surface, 1 = bare earth, as under grass
    float stickiness = 0.f;     //!< 0 - 1, the part of a tyre it covers, see `WheelMud`
    Ogre::Vector3 colour = Ogre::Vector3::ZERO; //!< When it's wet, RGB
    bool  is_wet_only = false;  //!< Hard unless soaked
    bool  is_snow = false;      //!< Everything else is frozen below lying snow

    void SetDepth(float depth) { max_depth = depth; dig_depth = depth; }
    void ScaleDepth(float factor); //!< Within what `GroundDeformation` can store
    bool IsHard() const { return max_depth <= 0.f && dig_depth <= 0.f; }
    /// By a word in the name of a ground model or texture. `is_known` = false if there is none, then the ground is hard.
    static SoilProperties FromName(std::string const& name, bool& is_known);
    /// Soaked (`wetness` = 1) ground is softer, and some is hard without water
    SoilProperties WithWater(float wetness) const;
    /// Frozen: it carries every load, but spinning wheels still get into it
    SoilProperties BelowSnow(float lying_snow) const;
};

/// The shape of the ground, where it isn't the one of the map anymore: heights in tiles with one point every 10 cm, the same
/// grid as `SnowTracks`. Ruts have an effect on the physics. What bulges up next to them doesn't: it's loose and carries nothing.
///
/// It's changed on the main thread while the physics doesn't run, and may be read by any thread the rest of the time.
class GroundDeformation
{
public:
    static constexpr int TILE = 64;              //!< Points per side
    static constexpr float POINT = 0.1f;        //!< Meters
    static constexpr float TILE_SIZE = TILE * POINT;
    static constexpr float MAX_DEPTH = 5.f;     //!< Meters
    static constexpr float UNITS = 6000.f;      //!< Stored heights per meter, see RoRLib_Ground.glsl

    struct Tile
    {
        std::vector<int16_t> heights;           //!< Below 0 = pressed down
        std::vector<uint8_t> dirt;              //!< See `SoilProperties`
        std::vector<uint16_t> loose;            //!< The upper part of `heights` which was moved there, it can be pushed on
        unsigned             version = 1;       //!< Changes with the content
        unsigned             last_use = 0;
    };

    /// @param min, max Corners (X, Z) of the ground which can change
    GroundDeformation(Ogre::Vector2 const& min, Ogre::Vector2 const& max);

    float GetDepth(float x, float z) const;     //!< Meters below the ground of the map, 0 on what bulges up
    bool  IsTouched(float x, float z) const;    //!< Quick test, false = everything is flat around there

    /// A wheel or something else round
    struct Roller
    {
        Ogre::Vector3 from = Ogre::Vector3::ZERO;    //!< Went from here (centre)
        Ogre::Vector3 to = Ogre::Vector3::ZERO;      //!< to here
        Ogre::Vector3 axis = Ogre::Vector3::UNIT_X;  //!< Level
        float width = 0.2f;
        float radius = 0.3f;                         //!< 0 = flat below
        float depth = 0.f;                           //!< Of its lowest point, below the ground of the map. It can't dig in what is out of its reach
        float load = 0.f;                            //!< N
        float friction_energy = 0.f;                 //!< J, by slipping
        bool  has_free_left = true;                  //!< Nothing lies on the ground there, which would vanish below the bulge
        bool  has_free_right = true;                 //!< On the side `axis` points to
    };
    void Roll(Roller const& roller, SoilProperties const& soil, float dt);
    /// Something which isn't round lies or slides there. `depth`: like that of `Roller`. `pressure`: Pa
    void Press(Ogre::Vector3 const& from, Ogre::Vector3 const& to, float size, float depth, float pressure, float friction_energy, SoilProperties const& soil, float dt);
    /// Something which isn't round moves on and takes away what is in front of it
    struct Cutter
    {
        Ogre::Vector3 position = Ogre::Vector3::ZERO;
        Ogre::Vector3 velocity = Ogre::Vector3::ZERO;
        float width = 0.3f;
        float depth = 0.f;                           //!< Below the ground of the map
    };
    void Cut(Cutter const& cutter, SoilProperties const& soil, float dt);
    /// A lower edge which goes across its way and pushes the earth along
    struct Blade
    {
        struct Point
        {
            Ogre::Vector2 position = Ogre::Vector2::ZERO; //!< X, Z
            float depth = 0.f;                       //!< Below the ground of the map
            float load = 0.f;                        //!< N, 0 = doesn't touch the ground there
        };
        std::vector<Point> points;                   //!< From one side to the other
        Ogre::Vector2 direction = Ogre::Vector2::UNIT_X;
        float speed = 0.f;                           //!< Meters per second
    };
    /// @return N, which the earth in front of it resists with
    float Push(Blade const& blade, SoilProperties const& soil, float dt);
    /// Pushes the ground below a triangle down to it, but its corners only get deeper by `Press()`.
    /// `heights`: of the corners above the ground of the map. `speed`: level, m/s
    void Imprint(Ogre::Vector3 const corners[3], float const heights[3], float speed, SoilProperties const& soil, float dt);
    /// Liquid ground: the wheel is `depth` below the surface already
    void Displace(Roller const& roller, float depth, SoilProperties const& soil);

    bool IsEmpty() const { return m_tiles.empty(); }
    Tile const* FindTile(int x, int z) const;
    Ogre::Vector2 const& GetMin() const { return m_min; }
    Ogre::Vector2 const& GetMax() const { return m_max; }

    /// Forgets the oldest tiles if there are too many, or `all`. Not below `vehicles`, they would be in the ground then.
    void CleanUp(std::vector<Ogre::AxisAlignedBox> const& vehicles, bool all);

    static float ComputeSinkage(SoilProperties const& soil, float pressure); //!< Pa -> m

    /// How far a point is outside of a triangle, 0 or less = inside
    static float GetDistanceOutside(Ogre::Vector2 const& point, Ogre::Vector2 const& a, Ogre::Vector2 const& b, Ogre::Vector2 const& c);

private:
    static const size_t MAX_TILES = 4096;       //!< 80 MB, about 26 km of track

    /// A part of the map as a simple field to work on
    struct Area
    {
        int min_x = 0, min_z = 0, size_x = 0, size_z = 0;
        std::vector<float> heights;
        std::vector<float> dirt;
        std::vector<float> solid;                //!< Heights without what is loose
        float& Height(int x, int z) { return heights[(z - min_z) * size_x + (x - min_x)]; }
        float& Dirt(int x, int z) { return dirt[(z - min_z) * size_x + (x - min_x)]; }
    };

    static int64_t MakeKey(int x, int z) { return (static_cast<int64_t>(x) << 32) ^ static_cast<uint32_t>(z); }
    bool Load(Ogre::Vector2 const& min, Ogre::Vector2 const& max);     //!< To `m_area`
    void Store();                                                      //!< What has changed
    float GetDiggingDepth(float carried, float pressure, SoilProperties const& soil) const;
    void LimitSlopes(std::vector<float>& field, float degrees) const;
    void Collapse(SoilProperties const& soil);                         //!< Walls which are too steep
    void RollOver(Roller const& roller, SoilProperties const& soil, float contact_length, float sinkage, float part, float max_step, float digging);
    float GetHeightOfPoint(int x, int z) const;

    std::unordered_map<int64_t, Tile> m_tiles;
    Area          m_area;
    Ogre::Vector2 m_min;
    Ogre::Vector2 m_max;
    unsigned      m_use_counter = 0;
};

/// @} // addtogroup Terrain

} // namespace RoR
