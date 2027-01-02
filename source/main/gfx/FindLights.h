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

#pragma once

#include <Ogre.h>

namespace RoR {

/// @addtogroup Gfx
/// @{

/// For those who fill the render queue themselves, with `SceneManager::setFindVisibleObjects(false)`: call it from
/// `RenderQueueListener::preRenderQueues()`. OGRE only looks for the lights together with the objects. Without this the objects
/// get those of the last frame, and some may be destroyed by now.
inline void FindLights(Ogre::SceneManager* scene_manager, Ogre::Camera* camera)
{
    struct Access: public Ogre::SceneManager
    {
        using Ogre::SceneManager::findLightsAffectingFrustum; // It's protected
    };
    (scene_manager->*(&Access::findLightsAffectingFrustum))(camera);
}

/// @} // addtogroup Gfx

} // namespace RoR
