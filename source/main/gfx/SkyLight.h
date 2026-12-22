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
/// @brief The sky as a light source: a small cube map of the sky for physically based materials.

#pragma once

#include "gfx/skyx/SkyX.h"

#include <Ogre.h>

namespace RoR {

/// @addtogroup Gfx
/// @{

/// Renders SkyX's dome, moon and clouds - nothing else of the scene - into a cube map. Its mipmaps are the blurred sky that
/// rough surfaces reflect. The sky changes slowly, so there is only one face at a time, a few per second, and none at all
/// while nothing on the screen uses it (see `MarkUsed()`).
class SkyLight: public Ogre::RenderQueueListener
{
public:
    SkyLight(SkyX::SkyX* skyx, Ogre::SceneManager* scene_manager, Ogre::ColourValue const& initial_colour);
    ~SkyLight();

    /// Look it up in world space with Z negated (left-handed, like every cube map).
    Ogre::TexturePtr const& GetTexture() const { return m_texture; }

    /// To be called whenever something with this texture is drawn.
    void MarkUsed() { m_is_used = true; }

    /// Call it before the scene is rendered.
    /// @param below_horizon Fills the lower half, where SkyX draws nothing.
    void Update(float dt, Ogre::Camera* main_camera, Ogre::ColourValue const& below_horizon);

    void preRenderQueues() override; //!< Puts the sky into the empty render queue

private:
    static const int NUM_FACES = 6;
    static const int SIZE = 128;                    //!< Pixels
    static constexpr float FACE_INTERVAL = 0.1f;    //!< Seconds

    void RenderFace(int face, Ogre::Camera* main_camera, Ogre::ColourValue const& below_horizon);
    void CopyCloudOffsets(Ogre::Camera* main_camera);

    SkyX::SkyX*         m_skyx;
    Ogre::SceneManager* m_scene_manager;
    Ogre::TexturePtr    m_target;                       //!< Rendered to. OGRE makes no mipmaps for render targets...
    Ogre::TexturePtr    m_texture;                      //!< ... but for textures copied to, so this is what the materials use
    Ogre::Camera*       m_cameras[NUM_FACES] = {};
    Ogre::SceneNode*    m_camera_nodes[NUM_FACES] = {};
    Ogre::Camera*       m_active_camera = nullptr;      //!< Only while rendering
    int                 m_next_face = 0;
    float               m_time = 0.f;                   //!< Since the last face
    bool                m_is_used = false;
    bool                m_is_complete = false;          //!< All faces have been rendered once
};

/// @} // addtogroup Gfx

} // namespace RoR
