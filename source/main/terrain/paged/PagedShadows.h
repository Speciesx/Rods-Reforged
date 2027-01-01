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

#pragma once

// Shadows on PagedGeometry vegetation (batched trees, grass): the shadow maps of RTSSManager, with the same quality
// preset and filter (resources/rtshader/SGXLib_IntegratedPSSM.glsl) as the ground, objects and vehicles.
// Only in the unified shaders (Direct3D 11, OpenGL 3+, Vulkan), see resources/paged/PagedShadows.glsl.
//
// 'receive_shadows off' of the material doesn't count here: nearly all grass has it, copied from the examples of
// PagedGeometry, which never could receive any.

#include <Ogre.h>

namespace PagedShadows {

/// Preprocessor defines for Default_fp.glsl, empty if there are no shadows.
Ogre::String Defines();

/// For names of generated materials: these are kept, but the shadow quality may change until the next terrain is loaded.
Ogre::String GetSignature();

/// Texture units and constants of a pass which has Default_fp.glsl with `Defines()`.
void SetupReceiver(Ogre::Pass* pass);

/// How far from the viewer something as low as grass is worth its shadow [m]. It gets lower and vanishes there.
/// 0 if there are no shadows.
float GetSmallCasterRange(float height);

/// Draws it only into the shadow maps, and only on those pages, which are nearer than `range`.
void LimitCaster(Ogre::MovableObject* object, float range);

/// Same casters as all other materials, see `RTSSManager::SetupShadowCaster()`.
void SetupCaster(Ogre::Material& material);

} // namespace PagedShadows
