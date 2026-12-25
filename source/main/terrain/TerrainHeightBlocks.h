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
/// @brief Lowest and highest points of the terrain, for quick answers about large areas.

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace RoR {

/// @addtogroup Terrain
/// @{

/// The corners of the terrain. The rows go from high to low Z.
struct TerrainHeightGrid
{
    const float* heights = nullptr;
    int          size = 0;         //!< Corners per side
    float        spacing = 0.f;    //!< Meters
    float        first_x = 0.f, first_z = 0.f;
};

/// Square pieces of the terrain with their lowest and highest point. Thread-safe between changes.
class TerrainHeightBlocks
{
public:
    struct Range { float min, max; };

    void Build(TerrainHeightGrid const& grid);
    void Clear(); //!< All answers are "don't know" from now on
    bool IsEmpty() const { return m_ranges.empty(); }

    /// Also valid for places up to `MARGIN` around it. Null if unknown, or beside the terrain.
    Range const* Find(float x, float z) const;
    static constexpr float MARGIN = 4.f; //!< Meters

    void SetLevel(float level); //!< For `ReachesBelow()`
    /// Is there a place in this area, or close to it, where the ground is below the level? Beside the terrain it always is.
    bool ReachesBelow(float min_x, float min_z, float max_x, float max_z) const;

private:
    static constexpr int MAX_BLOCKS = 256; //!< Per side

    std::vector<Range>    m_ranges;     //!< Rows from low to high Z
    std::vector<uint32_t> m_num_below;  //!< How many there are before this column and row
    int                   m_blocks = 0; //!< Per side
    float                 m_block_size = 0.f, m_min_x = 0.f, m_min_z = 0.f, m_size = 0.f;
    float                 m_level = 0.f;
};

/// @} // addtogroup Terrain

} // namespace RoR
