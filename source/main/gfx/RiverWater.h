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
/// @brief The picture of the water in rivers and lakes.

#pragma once

#include "ForwardDeclarations.h"
#include "RiverCourse.h"

#include <Ogre.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace RoR {

/// @addtogroup Gfx
/// @{

/// One surface for the water of all rivers and lakes, a grid along them. How deep it is comes from the terrain, so the water ends where the banks
/// come out of it. Where rivers meet, their heights and currents go over into each other.
/// The shaders (RoRRiver_vp.glsl, RoRRiver_fp.glsl) move the waves along with the current.
///
/// Where a river gets down to the sea it fades away, and the waves of the sea are calm there: see `GetWaveScale()`.
/// The physics uses the same surface, see `Find()`.
class RiverWater
{
public:
    /// The surroundings, as they are now
    struct Scene
    {
        std::function<float(float x, float z)> get_ground;
        float                sea_height = NO_SEA;
        Ogre::Vector3        water_colour = Ogre::Vector3::ZERO; //!< That of the sea, as bright as it is seen
        float                water_brightness = 1.f;             //!< For water with its own colour, less by night
        Ogre::ColourValue    sky_colour;                         //!< Reflected if there is no `sky`
        Ogre::TexturePtr     sky;                                //!< Cube map, see `SkyLight`
    };
    static constexpr float NO_SEA = -1.0e6f;

    /// The water at a place in the world
    struct Place
    {
        bool          is_water = false;
        float         height = RiverCourse::NO_WATER;
        Ogre::Vector3 current = Ogre::Vector3::ZERO; //!< Meters per second. Gets weaker where the river ends
        float         clarity = 0.f;                 //!< See `RiverWaterSettings`
        Ogre::Vector4 tint = Ogre::Vector4::ZERO;    //!< Its own colour, multiplied by how much of it there is (w). The rest is that of the sea
    };

    explicit RiverWater(Ogre::SceneManager* scene_manager);
    ~RiverWater();

    void SetWater(InlandWater const& water) { m_water = water; m_is_outdated = true; m_rebuild_time = 0; }
    void NotifyHeightsEdited();
    bool NeedsRebuild(float sea_height) const; //!< Nobody may call `GetWaveScale()` during the next `Update()`
    void Update(Scene const& scene); //!< Call it before the scene is rendered

    /// How much of the height of their waves the sea has here, 0 - 1. Thread-safe between updates
    float GetWaveScale(float x, float z) const;

    bool HasWater() const { return !m_squares.empty(); }
    /// Not below the bed of the river, there may be a tunnel. Thread-safe between updates
    Place Find(Ogre::Vector3 const& position) const;

private:
    class Chunk;
    struct Vertex;
    struct Surface; //!< A river or lake on its way to the graphics card
    /// `GetWaveScale()` for a part of the world, in between it's interpolated
    struct WaveScaleMap
    {
        Ogre::Vector2      min = Ogre::Vector2::ZERO; //!< X, Z
        float              cell = 1.f;
        int                columns = 0, rows = 0;
        std::vector<float> values;
    };

    /// What `Find()` needs, at the corners of the grid
    struct Sample
    {
        float         height = 0.f, ground = 0.f;
        float         cover = 0.f; //!< 0: no water
        float         clarity = 0.f;
        Ogre::Vector4 tint = Ogre::Vector4::ZERO;
        Ogre::Vector3 current = Ogre::Vector3::ZERO;
    };
    /// Squares of the grid, those without a river aren't stored
    struct SquareMap
    {
        int              first_column = 0, first_row = 0, columns = 0, rows = 0;
        float            cell = 1.f;     //!< Meters
        std::vector<int> numbers;        //!< In `m_squares`, or -1
    };

    void Rebuild(Scene const& scene);
    void MakeChunks(std::vector<Surface> const& surfaces, Scene const& scene);
    void AddSquare(int column, int row, std::vector<Vertex> const& grid, std::vector<Ogre::Vector2> const& currents, Scene const& scene);
    /// @param current What moves things in the water. In a lake only its waves move
    static Vertex MakeVertex(Ogre::Vector2 const& place, std::vector<Surface> const& surfaces, std::vector<size_t> const& near_surfaces, Scene const& scene, Ogre::Vector2& current);
    void CalmSea(std::vector<Surface> const& surfaces, float sea_height);

    Ogre::SceneManager*                 m_scene_manager;
    InlandWater                         m_water;
    std::vector<std::unique_ptr<Chunk>> m_chunks;
    WaveScaleMap                        m_wave_scale;
    SquareMap                           m_square_map;
    std::vector<std::vector<Sample>>    m_squares;
    float                               m_sea_height = NO_SEA; //!< When the surfaces were made
    bool                                m_is_outdated = false;
    uint64_t                            m_rebuild_time = 0;    //!< Not earlier. Milliseconds, also while the simulation is paused
};

/// @} // addtogroup Gfx

} // namespace RoR
