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
/// @brief The heights of objects, seen from above.

#pragma once

#include <Ogre.h>

#include <functional>
#include <string>

namespace RoR {

/// @addtogroup Gfx
/// @{

/// A texture with the height of the topmost surface at each point: what is clearly lower has something above it.
/// See RoR_OpenSky() in RoRLib_Water.glsl.
class HeightMap: public Ogre::RenderQueueListener, public Ogre::MaterialManager::Listener
{
public:
    /// Adds the objects to the render queue
    typedef std::function<void(Ogre::Camera*, Ogre::RenderQueue*)> QueueFunction;

    /// @param has_foliage Whether things with alpha test let rain and snow through
    HeightMap(std::string const& name, Ogre::SceneManager* scene_manager, int pixels, bool has_foliage);
    ~HeightMap();

    Ogre::TexturePtr const& GetTexture() const { return m_texture; }

    /// @param centre The height in the map counts from there
    /// @param orientation Y is up. In the texture, right is +X and down is +Z
    /// @param size Meters per side
    /// @param depth Meters above and below the centre
    void Draw(Ogre::Vector3 const& centre, Ogre::Quaternion const& orientation, float size, float depth, QueueFunction const& queue_objects);

    // Internal
    void preRenderQueues() override;
    Ogre::Technique* handleSchemeNotFound(unsigned short scheme_index, const Ogre::String& scheme_name,
        Ogre::Material* original, unsigned short lod_index, const Ogre::Renderable* renderable) override;

private:
    Ogre::SceneManager*  m_scene_manager;
    Ogre::TexturePtr     m_texture;
    Ogre::MaterialPtr    m_material;                //!< Draws the height
    Ogre::MaterialPtr    m_nothing;                 //!< For foliage
    Ogre::Camera*        m_camera = nullptr;
    Ogre::SceneNode*     m_camera_node = nullptr;
    QueueFunction const* m_queue_objects = nullptr; //!< While it draws
    bool                 m_has_foliage;
};

/// @} // addtogroup Gfx

} // namespace RoR
