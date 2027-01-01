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
#include <vector>

namespace Forests {

class BatchPage;

/// Trees drawn with hardware instancing: whatever their number, all trees of one kind need one draw call per material and
/// view, and their mesh is in memory only once. Each view (also each shadow map) gets just the trees it can see.
/// Trees which are drawn as a picture by the next detail level throw no shadow.
/// Meshes with manual LOD levels (see `MeshObject::AttachLodMeshes()`) change to a simpler shape in the distance, each tree on its own.
/// From 'gfx_tree_shadow_distance' on, the simplest shape does for the shadow.
class InstancedTrees: public Ogre::MovableObject
{
public:
    struct Kind;

    struct Tree
    {
        float              rows[3][4]; //!< Position, rotation and scale
        Ogre::ColourValue  colour;
        Ogre::Sphere       bounds;
    };

    struct Page
    {
        std::map<Kind*, std::vector<Tree>> trees;
        Ogre::AxisAlignedBox               bounds;
    };

    static bool IsSupported(); //!< By the render system
    static bool CanBeInstanced(Ogre::Entity* entity); //!< Not if its materials have own shaders
    static bool HasLeaves(Ogre::Material const& material);
    static bool HasLeaves(Ogre::Entity* entity); //!< If not, it's a rock or dead wood

    explicit InstancedTrees(PagedGeometry* paged_geometry); //!< For its first detail level
    ~InstancedTrees();

    void AddTree(Page& page, Ogre::Entity* entity, Ogre::Vector3 const& position, Ogre::Quaternion const& rotation,
        Ogre::Vector3 const& scale, Ogre::ColourValue const& colour);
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
    struct InstanceBuffer;
    class  Item;
    struct Level;

    Kind* GetKind(Ogre::Entity* entity);
    std::unique_ptr<Level> CreateLevel(Ogre::Entity* entity, bool is_flexible, bool has_normal_maps, bool has_simple_leaves);

    PagedGeometry*                                 m_paged_geometry;
    Ogre::SceneManager*                            m_scene_manager;
    Ogre::SceneNode*                               m_node = nullptr;
    std::map<Ogre::Entity*, std::unique_ptr<Kind>> m_kinds;
    std::vector<Page*>                             m_pages;
    Ogre::AxisAlignedBox                           m_bounds;
    Ogre::Camera*                                  m_camera = nullptr; //!< Of the current view
    Ogre::Vector3                                  m_origin = Ogre::Vector3::ZERO; //!< Near the viewer, so that the shaders get small numbers
    Ogre::LightList                                m_lights;
};

/// Hands its trees over to `InstancedTrees`, which is shared by all pages of a detail level:
/// `addDetailLevel<InstancedPage>(range, transition, Ogre::Any(std::shared_ptr<InstancedTrees>))`
class InstancedPage: public GeometryPage
{
public:
    InstancedPage();
    ~InstancedPage();

    void init(PagedGeometry* geom, const Ogre::Any& data) override;
    void addEntity(Ogre::Entity* entity, const Ogre::Vector3& position, const Ogre::Quaternion& rotation,
        const Ogre::Vector3& scale, const Ogre::ColourValue& colour) override;
    void build() override;
    void removeEntities() override;
    void setVisible(bool visible) override;
    void setFade(bool enabled, Ogre::Real visible_distance, Ogre::Real invisible_distance) override;

private:
    std::shared_ptr<InstancedTrees> m_instanced_trees;
    InstancedTrees::Page            m_page;
    std::unique_ptr<BatchPage>      m_batch_page; //!< For trees which can't be instanced
};

} // namespace Forests
