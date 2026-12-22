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
/// @brief Rain on roads and terrain objects.

#pragma once

#include <Ogre.h>

namespace RoR {

/// @addtogroup Gfx
/// @{

/// A stage for the generated shaders of ordinary (not physically based) materials: in rain, and where waves reach them,
/// they get darker and reflect the sky and the lights. Level ones have puddles, too, and snow stays on them. The same happens to the physically
/// based ground, see `TerrainPbrMaterial`.
/// How wet it is comes from `SkyXManager`. Dry surfaces look the same as without it.
///
/// Only for things which stand still in the open. Materials with own shaders, without lighting, transparent ones and
/// foliage (alpha test) stay dry, and so does everything without SkyX or on render systems of the fixed function era.
class WetSurface
{
public:
    static void Install();                              //!< Call it once the shader generator has its scheme
    static void Enable(Ogre::MaterialPtr const& material); //!< Call it for each user of the material, it may be shared
};

/// @} // addtogroup Gfx

} // namespace RoR
