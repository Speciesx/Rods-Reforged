/*
    This source file is part of Rigs of Rods
    Copyright 2026 Rigs of Rods contributors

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

/// @file
/// @brief Generated materials tell ambient occlusion how much of their colour is light of the sky.
///
/// The shader side is in RoRLib_SkyShare.glsl. Vegetation, water and the physically based ground have shaders of their own, which do the same.

#pragma once

#include <Ogre.h>

namespace Ogre { namespace RTShader { class RenderState; } }

namespace RoR {

class SkyShare
{
public:
    static constexpr const char* LOCAL_PARAMETER = "skyShare"; //!< A stage which does the lighting by itself leaves the share there

    /// Only where the alpha isn't needed to blend with what's behind.
    static bool IsPossible(Ogre::Pass const& pass);

    static void AddShaderStage(Ogre::RTShader::RenderState* render_state);
};

} // namespace RoR
