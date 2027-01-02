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
/// @brief Pixel shaders only compute the lights which reach the object.
///
/// All shaders have room for `LightSelection::GetMaxLights()` lights, and a place in the list costs the same whether a
/// light is in it, whether it reaches the pixel or not. So each object is told before it is drawn which places it can
/// skip: the empty ones, and lights too far away or shining elsewhere. This holds for every view (mirrors, water, maps).
///
/// The places to skip are bits, in the four numbers of a custom parameter of the object. Objects without the parameter
/// skip nothing. The shader side is in RoRLib_LightReach.glsl.

#pragma once

#include <Ogre.h>

namespace Ogre { namespace RTShader { class RenderState; } }

namespace RoR {

class LightReach: public Ogre::RenderObjectListener
{
public:
    static const size_t PARAMETER = 7101; //!< Index of the custom parameter. OGRE's terrain and SkyX use others.

    /// Render systems without fixed function pipeline; the others have few lights and no integers in shaders.
    static bool IsSupported();

    /// Tells each object of the scene its lights.
    static void Install(Ogre::SceneManager* scene_manager);

    /// Makes the lighting stages of generated materials use it.
    /// `is_light_limited`: nothing gets brighter than its texture. For all but the terrain, see RoRLib_LightLimit.glsl
    static void AddShaderStage(Ogre::RTShader::RenderState* render_state, bool is_light_limited);

    void notifyRenderSingleObject(Ogre::Renderable* renderable, const Ogre::Pass* pass, const Ogre::AutoParamDataSource* source,
        const Ogre::LightList* lights, bool suppress_render_state_changes) override;

private:
    Ogre::SceneManager*  m_scene_manager = nullptr;
    unsigned long        m_last_frame = 0;
};

} // namespace RoR
