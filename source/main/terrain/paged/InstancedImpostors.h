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

#include "PagedGeometry.h"

#include <Ogre.h>

#include <map>
#include <memory>
#include <utility>
#include <vector>

namespace Forests {

class ImpostorPage;

/// Pictures of distant trees (see `ImpostorTexture`) drawn with hardware instancing: whatever their number, all trees of
/// one kind need one draw call per view, so they can be seen across the whole map.
/// The shader turns each picture to the viewer, picks the side of the tree which is seen and lights it.
class InstancedImpostors: public Ogre::MovableObject
{
public:
    struct Kind;

    /// As the shader reads it, see Impostor_vp.glsl
    struct Picture
    {
        float         centre[3];
        float         turn;         //!< Of the tree, 0 - 1
        float         half_size[2]; //!< Width, height
        unsigned char colour[4];    //!< The last one is how much of the picture is there
    };

    struct Page
    {
        std::map<Kind*, std::vector<Picture>> pictures;
        Ogre::AxisAlignedBox                  bounds;
        std::pair<int, int>                   block; //!< Where `AddPage()` put it
    };

    /// The pages of a large square together. Distant trees come from here: maps have tens of thousands of pages and kinds in them,
    /// going through all of them for each view takes much longer than copying some pictures more.
    struct Block
    {
        std::vector<Page*>                    pages;
        std::map<Kind*, std::vector<Picture>> pictures; //!< Of all of them
        Ogre::AxisAlignedBox                  bounds;
        bool                                  is_outdated = true;
    };

    explicit InstancedImpostors(PagedGeometry* paged_geometry); //!< For its last detail level
    ~InstancedImpostors();

    void AddTree(Page& page, ImpostorPage* impostor_page, Ogre::Entity* entity, Ogre::Vector3 const& position,
        Ogre::Quaternion const& rotation, Ogre::Vector3 const& scale, Ogre::ColourValue const& colour);
    void AddPage(Page* page); //!< Once it has all its trees
    void RemovePage(Page* page);

    // MovableObject
    const Ogre::String& getMovableType() const override;
    const Ogre::AxisAlignedBox& getBoundingBox() const override;
    Ogre::Real getBoundingRadius() const override;
    void _notifyCurrentCamera(Ogre::Camera* camera) override;
    void _updateRenderQueue(Ogre::RenderQueue* queue) override;
    void visitRenderables(Ogre::Renderable::Visitor* visitor, bool debug_renderables) override;

private:
    Kind* GetKind(ImpostorPage* impostor_page, Ogre::Entity* entity);
    static void UpdateBlock(Block& block);

    PagedGeometry*                                 m_paged_geometry;
    Ogre::SceneManager*                            m_scene_manager;
    Ogre::SceneNode*                               m_node = nullptr;
    std::map<Ogre::Entity*, std::unique_ptr<Kind>> m_kinds;
    std::map<std::pair<int, int>, Block>           m_blocks;
    Ogre::AxisAlignedBox                           m_bounds;
    Ogre::Camera*                                  m_camera = nullptr; //!< Of the current view
    Ogre::LightList                                m_lights;           //!< Only the sun
};

} // namespace Forests
