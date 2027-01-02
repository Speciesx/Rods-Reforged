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
/// @brief Where trees stand close together and where there are clearings (tree brush of the terrain editor).

#pragma once

#include <string>

namespace RoR {

/// @addtogroup Terrain
/// @{

/// Always the same at the same place, so strokes beside each other fit together
struct ForestPattern
{
    static constexpr float SMALLEST = 15.f, LARGEST = 300.f; //!< Of `size`

    float clearings = 0.3f; //!< 0 - 1, part of the area
    float size = 60.f;      //!< Meters, of the clearings and the groups of a species
    float grouping = 0.7f;  //!< 0 = all species mixed evenly, 1 = each one in groups of its own
    int   variant = 0;      //!< Another pattern

    /// 0 = clearing, 1 = inside the forest, at its edge between
    float GetCover(float x, float z) const;
    /// How close the plants stand, as a part of the density of the brush. Bushes grow where there is light
    static float GetDensity(float cover, bool is_bush);
    /// How often this species grows here, compared with the others
    float GetSpeciesShare(std::string const& species, float x, float z) const;
};

/// @} // addtogroup Terrain

} // namespace RoR
