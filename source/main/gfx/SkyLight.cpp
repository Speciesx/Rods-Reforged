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

#include "SkyLight.h"

#include "FindLights.h"

#include <algorithm>
#include <string>
#include <vector>

using namespace RoR;

SkyLight::SkyLight(SkyX::SkyX* skyx, Ogre::SceneManager* scene_manager, Ogre::ColourValue const& initial_colour):
    m_skyx(skyx),
    m_scene_manager(scene_manager)
{
    Ogre::TextureManager& textures = Ogre::TextureManager::getSingleton();
    m_target = textures.createManual("RoR/SkyLight/Target", Ogre::RGN_DEFAULT, Ogre::TEX_TYPE_CUBE_MAP,
        SIZE, SIZE, 0, Ogre::PF_BYTE_RGBA, Ogre::TU_RENDERTARGET);
    m_texture = textures.createManual("RoR/SkyLight", Ogre::RGN_DEFAULT, Ogre::TEX_TYPE_CUBE_MAP,
        SIZE, SIZE, Ogre::MIP_UNLIMITED, Ogre::PF_BYTE_RGBA, Ogre::TU_STATIC_WRITE_ONLY | Ogre::TU_AUTOMIPMAP);

    // The terrain is drawn while the map loads, before the first update
    std::vector<Ogre::uint8> pixels(SIZE * SIZE * 4);
    Ogre::PixelBox box(SIZE, SIZE, 1, Ogre::PF_BYTE_RGBA, pixels.data());
    Ogre::ColourValue colour = initial_colour.saturateCopy();
    colour.a = 1.f;
    for (int i = 0; i < SIZE * SIZE; i++)
    {
        Ogre::PixelUtil::packColour(colour, Ogre::PF_BYTE_RGBA, &pixels[i * 4]);
    }
    for (int face = 0; face < NUM_FACES; face++)
    {
        m_texture->getBuffer(face)->blitFromMemory(box);
    }

    // The faces +Z and -Z are swapped, cube maps are left-handed
    const Ogre::Vector3 DIRECTIONS[NUM_FACES] = {
        Ogre::Vector3::UNIT_X, Ogre::Vector3::NEGATIVE_UNIT_X, Ogre::Vector3::UNIT_Y, Ogre::Vector3::NEGATIVE_UNIT_Y,
        Ogre::Vector3::NEGATIVE_UNIT_Z, Ogre::Vector3::UNIT_Z };
    for (int face = 0; face < NUM_FACES; face++)
    {
        m_cameras[face] = m_scene_manager->createCamera("SkyLightCamera-" + std::to_string(face));
        m_cameras[face]->setAspectRatio(1.f);
        m_cameras[face]->setFOVy(Ogre::Degree(90));
        m_camera_nodes[face] = m_scene_manager->getRootSceneNode()->createChildSceneNode();
        m_camera_nodes[face]->setFixedYawAxis(false);
        m_camera_nodes[face]->attachObject(m_cameras[face]);
        m_camera_nodes[face]->setDirection(DIRECTIONS[face], Ogre::Node::TS_WORLD);

        Ogre::RenderTarget* target = m_target->getBuffer(face)->getRenderTarget();
        target->setAutoUpdated(false);
        Ogre::Viewport* viewport = target->addViewport(m_cameras[face]);
        viewport->setOverlaysEnabled(false);
        viewport->setShadowsEnabled(false);
        viewport->setSkiesEnabled(false);
    }
}

SkyLight::~SkyLight()
{
    SkyX::VClouds::VClouds* clouds = m_skyx->getVCloudsManager()->getVClouds();
    for (int face = 0; face < NUM_FACES; face++)
    {
        if (clouds != nullptr) { clouds->unregisterCamera(m_cameras[face]); }
        m_target->getBuffer(face)->getRenderTarget()->removeAllViewports();
        m_camera_nodes[face]->detachAllObjects();
        m_scene_manager->destroyCamera(m_cameras[face]);
        m_scene_manager->destroySceneNode(m_camera_nodes[face]);
    }
    Ogre::TextureManager::getSingleton().remove(m_target);
    Ogre::TextureManager::getSingleton().remove(m_texture);
}

void SkyLight::Update(float dt, Ogre::Camera* main_camera, Ogre::ColourValue const& below_horizon)
{
    m_time += dt;
    if (!m_is_used || (m_is_complete && m_time < FACE_INTERVAL))
        return;

    m_is_used = false;
    m_time = 0.f;

    m_scene_manager->addRenderQueueListener(this);
    m_scene_manager->setFindVisibleObjects(false);
    const int num_faces = m_is_complete ? 1 : NUM_FACES;
    for (int i = 0; i < num_faces; i++)
    {
        this->RenderFace(m_next_face, main_camera, below_horizon);
        m_next_face = (m_next_face + 1) % NUM_FACES;
    }
    m_scene_manager->setFindVisibleObjects(true);
    m_scene_manager->removeRenderQueueListener(this);
    m_is_complete = true;

    // The clouds are a mesh made for one camera. No time has passed for the main one, the wind must not blow twice.
    SkyX::VCloudsManager* clouds = m_skyx->getVCloudsManager();
    if (clouds->isCreated())
    {
        clouds->getVClouds()->notifyCameraRender(main_camera, 0.f);
    }
}

void SkyLight::RenderFace(int face, Ogre::Camera* main_camera, Ogre::ColourValue const& below_horizon)
{
    m_active_camera = m_cameras[face];
    m_active_camera->setNearClipDistance(main_camera->getNearClipDistance());
    m_active_camera->setFarClipDistance(main_camera->getFarClipDistance()); // SkyX sizes its dome by it
    m_camera_nodes[face]->setPosition(main_camera->getDerivedPosition());

    Ogre::RenderTarget* target = m_target->getBuffer(face)->getRenderTarget();
    target->getViewport(0)->setBackgroundColour(below_horizon);
    this->CopyCloudOffsets(main_camera);
    m_skyx->notifyCameraRender(m_active_camera);
    target->update();
    m_active_camera = nullptr;

    const Ogre::Box box(0, 0, SIZE, SIZE);
    m_texture->getBuffer(face)->blit(m_target->getBuffer(face), box, box);
}

void SkyLight::CopyCloudOffsets(Ogre::Camera* main_camera)
{
    // SkyX keeps the position of the cloud field per camera, counted from where that camera was at first
    SkyX::VCloudsManager* clouds = m_skyx->getVCloudsManager();
    if (!clouds->isCreated())
        return;

    clouds->getVClouds()->registerCamera(m_active_camera);
    std::vector<SkyX::VClouds::VClouds::CameraData>& all_data = clouds->getVClouds()->_getCamerasData();
    auto find = [&all_data](Ogre::Camera* camera)
    {
        return std::find_if(all_data.begin(), all_data.end(),
            [camera](SkyX::VClouds::VClouds::CameraData const& data) { return data.camera == camera; });
    };
    const auto main_data = find(main_camera);
    if (main_data != all_data.end())
    {
        const auto own_data = find(m_active_camera);
        *own_data = *main_data;
        own_data->camera = m_active_camera;
    }
}

void SkyLight::preRenderQueues()
{
    if (m_active_camera == nullptr)
        return;

    FindLights(m_scene_manager, m_active_camera);

    Ogre::VisibleObjectsBoundsInfo bounds;
    auto add = [this, &bounds](Ogre::SceneNode* node)
    {
        node->_findVisibleObjects(m_active_camera, m_scene_manager->getRenderQueue(), &bounds, true, false, false);
    };
    add(m_skyx->getMeshManager()->getSceneNode());
    add(m_skyx->getMoonManager()->getMoonSceneNode());
    if (m_skyx->getVCloudsManager()->isCreated())
    {
        add(m_skyx->getVCloudsManager()->getVClouds()->getGeometryManager()->getSceneNode());
    }
}
