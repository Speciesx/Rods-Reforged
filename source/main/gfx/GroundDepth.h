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
/// Depth of the ground and of the water.

#pragma once

#include <OgreMaterial.h>
#include <OgrePass.h>
#include <OgreTechnique.h>

namespace RoR {

/// @addtogroup Gfx
/// @{

/// Keeps the ground behind everything which lies flat on it, like roads, pavements or zebra crossings: they are just a few cm above it,
/// or even below it where the distant ground is drawn with less detail. Those things don't need a depth bias of their own then. With one,
/// they would be in front of each other, too, and not only in front of the ground.
///
/// Every water needs exactly the same: the bias grows with the distance, seen from an airplane it's several meters after a few km.
/// The ground would be behind the water then, although it's higher.
inline void KeepGroundBehindObjects(Ogre::Material& material)
{
    for (Ogre::Technique* technique : material.getTechniques())
    {
        for (Ogre::Pass* pass : technique->getPasses())
        {
            pass->setDepthBias(-1.f, -2.f);
        }
    }
}

/// @}   //addtogroup Gfx

} // namespace RoR
