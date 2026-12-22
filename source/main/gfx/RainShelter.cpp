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

#include "RainShelter.h"

#include "Application.h"
#include "GameContext.h"
#include "Terrain.h"
#include "TerrainObjectManager.h"

#include <cmath>

using namespace RoR;

static const char* SCHEME = "RoRRainShelter";
static const float NOTHING_HERE = -30000.f; // The texture has 16 bit floats

RainShelter::RainShelter(Ogre::SceneManager* scene_manager):
    m_scene_manager(scene_manager)
{
    m_texture = Ogre::TextureManager::getSingleton().createManual("RoR/RainShelter", Ogre::RGN_DEFAULT, Ogre::TEX_TYPE_2D,
        PIXELS, PIXELS, 0, Ogre::PF_FLOAT16_R, Ogre::TU_RENDERTARGET);
    m_material = Ogre::MaterialManager::getSingleton().getByName("RoR/RainShelter/Height");
    m_nothing = Ogre::MaterialManager::getSingleton().getByName("RoR/RainShelter/Nothing");
    m_material->load();
    m_nothing->load();

    m_camera = m_scene_manager->createCamera("RainShelterCamera");
    m_camera->setProjectionType(Ogre::PT_ORTHOGRAPHIC);
    m_camera->setOrthoWindow(SIZE, SIZE);
    m_camera->setNearClipDistance(1.f);
    m_camera->setFarClipDistance(2.f * DEPTH);
    m_camera->setUseRenderingDistance(false);
    m_camera->setLodBias(1000.f); // It looks from far away, but needs the exact shapes
    m_camera_node = m_scene_manager->getRootSceneNode()->createChildSceneNode();
    m_camera_node->setOrientation(Ogre::Quaternion(Ogre::Degree(-90), Ogre::Vector3::UNIT_X)); // Down, right = +X, bottom = +Z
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

    Ogre::MaterialManager::getSingleton().addListener(this, SCHEME);
}

RainShelter::~RainShelter()
{
    Ogre::MaterialManager::getSingleton().removeListener(this, SCHEME);
    m_texture->getBuffer()->getRenderTarget()->removeAllViewports();
    m_camera_node->detachAllObjects();
    m_scene_manager->destroyCamera(m_camera);
    m_scene_manager->destroySceneNode(m_camera_node);
    Ogre::TextureManager::getSingleton().remove(m_texture);
}

void RainShelter::Update(float dt, Ogre::Vector3 const& camera_position)
{
    m_time += dt;
    if (!m_is_used)
        return;
    m_is_used = false;

    const Ogre::Vector2 centre(std::round(camera_position.x / STEP) * STEP, std::round(camera_position.z / STEP) * STEP);
    const bool has_moved = centre.x != m_area.x || centre.y != m_area.y || std::abs(camera_position.y - m_area.w) > 0.25f * DEPTH;
    if (!has_moved && m_time < INTERVAL)
        return;

    m_time = 0.f;
    if (has_moved)
    {
        m_area = Ogre::Vector4(centre.x, centre.y, 1.f / SIZE, camera_position.y);
        m_camera_node->setPosition(centre.x, camera_position.y + DEPTH, centre.y);
        for (Ogre::MaterialPtr const& material : { m_material, m_nothing })
        {
            material->getTechnique(0)->getPass(0)->getVertexProgramParameters()->setNamedConstant("baseHeight", m_area.w);
        }
    }

    m_scene_manager->addRenderQueueListener(this);
    m_scene_manager->setFindVisibleObjects(false);
    m_texture->getBuffer()->getRenderTarget()->update();
    m_scene_manager->setFindVisibleObjects(true);
    m_scene_manager->removeRenderQueueListener(this);
}

void RainShelter::preRenderQueues()
{
    App::GetGameContext()->GetTerrain()->getObjectManager()->QueueStaticObjects(m_camera, m_scene_manager->getRenderQueue());
}

Ogre::Technique* RainShelter::handleSchemeNotFound(unsigned short scheme_index, const Ogre::String& scheme_name,
    Ogre::Material* original, unsigned short lod_index, const Ogre::Renderable* renderable)
{
    // Alpha test: leaves, fences. Rain gets through.
    const bool is_solid = original->getTechnique(0)->getNumPasses() > 0
        && original->getTechnique(0)->getPass(0)->getAlphaRejectFunction() == Ogre::CMPF_ALWAYS_PASS;
    return (is_solid ? m_material : m_nothing)->getTechnique(0);
}
