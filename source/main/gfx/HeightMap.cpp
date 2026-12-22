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

#include "HeightMap.h"

#include "Application.h"

using namespace RoR;

static const char* SCHEME = "RoRHeightMap";
static const float NOTHING_HERE = -30000.f; // The texture has 16 bit floats

HeightMap::HeightMap(std::string const& name, Ogre::SceneManager* scene_manager, int pixels, bool has_foliage):
    m_scene_manager(scene_manager),
    m_has_foliage(has_foliage)
{
    m_texture = Ogre::TextureManager::getSingleton().createManual(name, Ogre::RGN_DEFAULT, Ogre::TEX_TYPE_2D,
        pixels, pixels, 0, Ogre::PF_FLOAT16_R, Ogre::TU_RENDERTARGET);
    m_material = Ogre::MaterialManager::getSingleton().getByName("RoR/HeightMap/Height");
    m_nothing = Ogre::MaterialManager::getSingleton().getByName("RoR/HeightMap/Nothing");
    m_material->load();
    m_nothing->load();

    m_camera = m_scene_manager->createCamera(name + "/Camera");
    m_camera->setProjectionType(Ogre::PT_ORTHOGRAPHIC);
    m_camera->setUseRenderingDistance(false);
    m_camera->setLodBias(1000.f); // It looks from far away, but needs the exact shapes
    m_camera_node = m_scene_manager->getRootSceneNode()->createChildSceneNode();
    m_camera_node->attachObject(m_camera);

    Ogre::RenderTarget* target = m_texture->getBuffer()->getRenderTarget();
    target->setAutoUpdated(false);
    Ogre::Viewport* viewport = target->addViewport(m_camera);
    viewport->setBackgroundColour(Ogre::ColourValue(NOTHING_HERE, 0.f, 0.f, 0.f));
    viewport->setOverlaysEnabled(false);
    viewport->setShadowsEnabled(false);
    viewport->setSkiesEnabled(false);
    viewport->setMaterialScheme(SCHEME);
    viewport->setVisibilityMask(DEPTHMAP_ENABLED); // No particles
}

HeightMap::~HeightMap()
{
    m_texture->getBuffer()->getRenderTarget()->removeAllViewports();
    m_camera_node->detachAllObjects();
    m_scene_manager->destroyCamera(m_camera);
    m_scene_manager->destroySceneNode(m_camera_node);
    Ogre::TextureManager::getSingleton().remove(m_texture);
}

void HeightMap::Draw(Ogre::Vector3 const& centre, Ogre::Quaternion const& orientation, float size, float depth, QueueFunction const& queue_objects)
{
    const Ogre::Vector3 up = orientation.yAxis();
    m_camera->setOrthoWindow(size, size);
    m_camera->setNearClipDistance(0.5f);
    m_camera->setFarClipDistance(2.f * depth + 0.5f);
    m_camera_node->setPosition(centre + up * (depth + 0.5f));
    m_camera_node->setOrientation(orientation * Ogre::Quaternion(Ogre::Degree(-90), Ogre::Vector3::UNIT_X)); // Down
    const Ogre::Vector4 plane(up.x, up.y, up.z, -up.dotProduct(centre));
    for (Ogre::MaterialPtr const& material : { m_material, m_nothing })
    {
        material->getTechnique(0)->getPass(0)->getVertexProgramParameters()->setNamedConstant("basePlane", plane);
    }

    m_queue_objects = &queue_objects;
    Ogre::MaterialManager::getSingleton().addListener(this, SCHEME);
    m_scene_manager->addRenderQueueListener(this);
    m_scene_manager->setFindVisibleObjects(false);
    m_texture->getBuffer()->getRenderTarget()->update();
    m_scene_manager->setFindVisibleObjects(true);
    m_scene_manager->removeRenderQueueListener(this);
    Ogre::MaterialManager::getSingleton().removeListener(this, SCHEME);
    m_queue_objects = nullptr;
}

void HeightMap::preRenderQueues()
{
    (*m_queue_objects)(m_camera, m_scene_manager->getRenderQueue());
}

Ogre::Technique* HeightMap::handleSchemeNotFound(unsigned short scheme_index, const Ogre::String& scheme_name,
    Ogre::Material* original, unsigned short lod_index, const Ogre::Renderable* renderable)
{
    // The render queue only prepares the material, because another one is drawn. OGRE doesn't compile a prepared material
    // again after the shader generator has changed it, and it would turn white.
    original->load();

    // Alpha test: leaves, fences. Rain gets through.
    const bool is_solid = !m_has_foliage || (original->getTechnique(0)->getNumPasses() > 0
        && original->getTechnique(0)->getPass(0)->getAlphaRejectFunction() == Ogre::CMPF_ALWAYS_PASS);
    return (is_solid ? m_material : m_nothing)->getTechnique(0);
}
