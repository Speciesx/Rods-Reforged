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

#include "WaterProbe.h"

#include "Hydrax.h"

using namespace Ogre;
using namespace RoR;

static const RenderQueueGroupID PROBE_QUEUE = RENDER_QUEUE_SKIES_LATE; // After the ground, the vehicles and the vegetation

static const ::Hydrax::RttManager::RttType RENDER_TARGETS[] = {
    ::Hydrax::RttManager::RTT_REFLECTION, ::Hydrax::RttManager::RTT_REFRACTION, ::Hydrax::RttManager::RTT_DEPTH };

static MaterialPtr FetchProbeMaterial()
{
    MaterialPtr material = MaterialManager::getSingleton().getByName("RoR/WaterProbe", RGN_DEFAULT);
    if (!material)
    {
        material = MaterialManager::getSingleton().create("RoR/WaterProbe", RGN_DEFAULT);
        material->setReceiveShadows(false);
        Pass* pass = material->getTechnique(0)->getPass(0);
        pass->setLightingEnabled(false);
        pass->setFog(true); // None
        pass->setColourWriteEnabled(false);
        pass->setDepthWriteEnabled(false);
        pass->setDepthBias(2.f, 2.f); // The water itself is already there
        pass->setCullingMode(CULL_NONE);
        pass->setManualCullingMode(MANUAL_CULL_NONE);
    }
    return material;
}

WaterProbe::WaterProbe(::Hydrax::Hydrax* hydrax):
    m_hydrax(hydrax)
{
    RenderSystem* render_system = Root::getSingleton().getRenderSystem();
    if (!render_system->getCapabilities()->hasCapability(RSC_HWOCCLUSION))
        return;

    m_query = render_system->createHardwareOcclusionQuery();
    this->setMaterial(FetchProbeMaterial());
    this->setBoundingBox(AxisAlignedBox::BOX_INFINITE);
    this->setCastShadows(false);
    this->setRenderQueueGroup(PROBE_QUEUE);
    m_node = hydrax->getSceneManager()->getRootSceneNode()->createChildSceneNode();
    m_node->attachObject(this);
}

WaterProbe::~WaterProbe()
{
    if (m_node != nullptr)
    {
        m_node->detachAllObjects();
        m_hydrax->getSceneManager()->destroySceneNode(m_node);
    }
    if (m_query != nullptr)
    {
        Root::getSingleton().getRenderSystem()->destroyHardwareOcclusionQuery(m_query);
    }
}

void WaterProbe::Update()
{
    if (!m_hydrax->isCreated() || !m_hydrax->isVisible())
        return; // There are no render targets

    if (m_query == nullptr || m_hydrax->_isCurrentFrameUnderwater())
    {
        m_unseen_frames = 0;
    }
    else if (this->HasCameraJumped())
    {
        m_unseen_frames = 0; // Another view, the answer to come is for the old one
    }
    else if (m_is_waiting && !m_query->isStillOutstanding())
    {
        unsigned int num_pixels = 0;
        m_query->pullOcclusionQuery(&num_pixels);
        m_is_waiting = false;
        m_unseen_frames = (num_pixels > 0) ? 0 : std::min(m_unseen_frames + 1, static_cast<int>(FRAMES_UNTIL_UNSEEN));
    }

    this->ApplyToRenderTargets();
}

bool WaterProbe::HasCameraJumped()
{
    const float MAX_DISTANCE = 10.f;
    const float MIN_COSINE = 0.94f; // 20 degrees
    const Vector3 position = m_hydrax->getCamera()->getDerivedPosition();
    const Vector3 direction = m_hydrax->getCamera()->getDerivedDirection();
    const bool has_jumped = position.squaredDistance(m_last_position) > MAX_DISTANCE * MAX_DISTANCE
        || direction.dotProduct(m_last_direction) < MIN_COSINE;
    m_last_position = position;
    m_last_direction = direction;
    return has_jumped;
}

void WaterProbe::ApplyToRenderTargets()
{
    // Mirrors may still show water. One picture at a time is brought up to date, so that they follow the time of day.
    const unsigned long REFRESH_INTERVAL = 1000; // Milliseconds
    const unsigned long now = Root::getSingleton().getTimer()->getMilliseconds();
    const bool is_seen = this->IsWaterSeen();
    const bool is_refresh_due = !is_seen && now - m_last_refresh > REFRESH_INTERVAL;
    if (is_refresh_due)
    {
        m_last_refresh = now;
        m_refreshed_target = (m_refreshed_target + 1) % 3;
    }

    for (int i = 0; i < 3; i++)
    {
        m_hydrax->getRttManager()->setActive(RENDER_TARGETS[i], is_seen || (is_refresh_due && i == m_refreshed_target));
    }
}

void WaterProbe::_updateRenderQueue(RenderQueue* queue)
{
    // Only in the picture itself: Hydrax hides the water in its own ones, shadow maps and mirrors have other cameras
    if (!m_is_waiting && mCamera == m_hydrax->getCamera() && m_hydrax->isCreated() && m_hydrax->isVisible()
        && !m_hydrax->_isCurrentFrameUnderwater() && m_hydrax->getMesh()->getEntity()->getVisible())
    {
        queue->addRenderable(this, PROBE_QUEUE);
    }
}

void WaterProbe::getRenderOperation(RenderOperation& op)
{
    m_hydrax->getMesh()->getEntity()->getSubEntity(0)->getRenderOperation(op);
    op.srcRenderable = this;
}

void WaterProbe::getWorldTransforms(Matrix4* transform) const
{
    m_hydrax->getMesh()->getEntity()->getSubEntity(0)->getWorldTransforms(transform);
}

bool WaterProbe::preRender(SceneManager* scene_manager, RenderSystem* render_system)
{
    if (m_is_waiting)
        return false;

    m_is_counting = true;
    m_query->beginOcclusionQuery();
    return true;
}

void WaterProbe::postRender(SceneManager* scene_manager, RenderSystem* render_system)
{
    if (m_is_counting)
    {
        m_query->endOcclusionQuery();
        m_is_counting = false;
        m_is_waiting = true;
    }
}
