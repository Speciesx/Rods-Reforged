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
/// @brief Tracks in the snow.

#pragma once

#include <Ogre.h>

#include <cstdint>
#include <unordered_map>
#include <vector>

namespace RoR {

/// @addtogroup Gfx
/// @{

/// How much the snow is pressed down, everywhere anything has touched it: a map in tiles with one point every 10 cm. The part
/// around the camera is in a texture which repeats itself, so only tiles which are new or have changed are copied to it.
/// The shaders make the shape from it, see RoR_SnowTrack() in RoRLib_Water.glsl; it has no effect on the physics.
class SnowTracks
{
public:
    SnowTracks();
    ~SnowTracks();

    Ogre::TexturePtr const& GetTexture() const { return m_texture; }

    /// For the shaders: centre (X, Z), 1 / size
    Ogre::Vector4 const& GetArea() const { return m_area; }

    /// Something `width` wide went from `from` to `to` (may be the same)
    /// @param side Level, along the width
    void Press(Ogre::Vector3 const& from, Ogre::Vector3 const& to, Ogre::Vector3 const& side, float width, float length);

    /// Something flat is in the snow, which is `snow_height` high. `heights`: of the corners above the ground
    void Imprint(Ogre::Vector3 const corners[3], float const heights[3], float snow_height);

    struct Tile
    {
        std::vector<uint8_t> points;                //!< 0 = untouched
        int                  filled = 0;            //!< See m_filled
        unsigned             version = 1;           //!< Changes with the points
        unsigned             drawn_version = 0;     //!< That in the texture
    };
    Tile const* FindTile(int x, int z) const;       //!< Around the camera, new snow is considered already
    static constexpr int TILE = 64;                  //!< Points per side
    static constexpr float POINT = 0.1f;            //!< Meters

    float GetPressed(Ogre::Vector3 const& position) const; //!< 0 = untouched, 1 = down to the ground
    void Fill(float amount); //!< New snow, 1 = all tracks are gone
    void Clear();
    void Update(Ogre::Vector3 const& camera_position); //!< Call it before the scene is rendered

private:
    static const int SLOTS = 32;                     //!< Tiles per side of the texture, a power of two. 205 m
    static const size_t MAX_TILES = 8192;           //!< 32 MB, about 50 km of road

    struct Slot
    {
        int64_t key = 0;
        bool    is_used = false;                    //!< Otherwise the texture is empty there
    };

    static int64_t MakeKey(int x, int z) { return (static_cast<int64_t>(x) << 32) ^ static_cast<uint32_t>(z); }
    Tile& GetOrAddTile(int64_t key);
    void ApplyFill(Tile& tile);
    void Upload(int slot_x, int slot_z, uint8_t const* points);

    std::unordered_map<int64_t, Tile> m_tiles;
    std::vector<Slot>    m_slots;
    std::vector<uint8_t> m_no_points;
    Ogre::TexturePtr     m_texture;
    Ogre::Vector4        m_area = Ogre::Vector4(1.0e6f, 1.0e6f, 1.f / (SLOTS * TILE * POINT), 0.f);
    float                m_fill_rest = 0.f;
    int                  m_filled = 0;              //!< Total of all snow since the start. Tiles catch up when they are used
};

/// @} // addtogroup Gfx

} // namespace RoR
