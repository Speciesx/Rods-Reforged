/*
    This source file is part of Rigs of Rods
    Copyright 2005-2012 Pierre-Michel Ricordel
    Copyright 2007-2012 Thomas Fischer
    Copyright 2013-2026 Petr Ohlidal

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

#include "AmbientOcclusion.h"

#include <OgreCompositorManager.h>

using namespace RoR;

static const float FADE_START = 50.f; // m
static const float FADE_END = 90.f;

static Ogre::Pass* FindPass(Ogre::String const& material_name)
{
    Ogre::MaterialPtr material = Ogre::MaterialManager::getSingleton().getByName(material_name);
    if (material == nullptr)
    {
        return nullptr;
    }
    material->load();
    return (material->getNumSupportedTechniques() != 0) ? material->getSupportedTechnique(0)->getPass(0) : nullptr;
}

bool AmbientOcclusion::IsSupported()
{
    const Ogre::String name = Ogre::Root::getSingleton().getRenderSystem()->getName();
    return name.find("Direct3D11") != Ogre::String::npos || name.find("OpenGL 3+") != Ogre::String::npos;
}

AmbientOcclusion::AmbientOcclusion(Ogre::SceneManager* scene_manager, Ogre::uint8 first_queue_after)
    : m_scene_manager(scene_manager)
    , m_first_queue_after(first_queue_after)
{
    m_scene_manager->addRenderQueueListener(this);
}

AmbientOcclusion::~AmbientOcclusion()
{
    m_scene_manager->removeRenderQueueListener(this);
    this->DestroyTargets();
}

void AmbientOcclusion::Update(Ogre::CompositorInstance* scene, int quality, float strength, float sky_share)
{
    m_scene = scene;
    m_strength = strength;
    m_sky_share = sky_share;
    if (scene == nullptr)
    {
        return;
    }

    // The queue must exist to get the event, even if nothing was ever put into it
    m_scene_manager->getRenderQueue()->getQueueGroup(m_first_queue_after);

    quality = Ogre::Math::Clamp(quality, 1, MAX_QUALITY);
    Ogre::RenderTarget* target = scene->getRenderTarget("rt_scene");
    if (quality != m_quality || m_distance.texture == nullptr
        || m_distance.texture->getWidth() != target->getWidth() || m_distance.texture->getHeight() != target->getHeight())
    {
        this->CreateTargets(target->getWidth(), target->getHeight(), quality);
    }
}

AmbientOcclusion::Target AmbientOcclusion::CreateTarget(const char* name, Ogre::uint32 width, Ogre::uint32 height, Ogre::PixelFormat format)
{
    Target target;
    target.texture = Ogre::TextureManager::getSingleton().createManual(name, Ogre::RGN_INTERNAL, Ogre::TEX_TYPE_2D,
        width, height, 0, format, Ogre::TU_RENDERTARGET);
    Ogre::RenderTarget* render_target = target.texture->getBuffer()->getRenderTarget();
    render_target->setAutoUpdated(false);
    render_target->setDepthBufferPool(Ogre::RBP_NONE);
    target.viewport = render_target->addViewport(nullptr);
    target.viewport->setOverlaysEnabled(false);
    return target;
}

void AmbientOcclusion::CreateTargets(Ogre::uint32 width, Ogre::uint32 height, int quality)
{
    this->DestroyTargets();

    static const char* const MATERIALS[MAX_QUALITY] = { "RoR/Ssao/Low", "RoR/Ssao/Medium", "RoR/Ssao/High" };
    m_quality = quality;
    m_distance_pass = FindPass("RoR/Ssao/Depth");
    m_occlusion_pass = FindPass(MATERIALS[quality - 1]);
    m_blur_pass = FindPass("RoR/Ssao/Blur");
    m_apply_pass = FindPass("RoR/Ssao/Apply");

    const Ogre::uint32 scale = (quality == MAX_QUALITY) ? 1 : 2;
    m_distance = this->CreateTarget("RoR/Ssao/distance", width, height, Ogre::PF_FLOAT32_R);
    m_occlusion = this->CreateTarget("RoR/Ssao/occlusion", (width + scale - 1) / scale, (height + scale - 1) / scale, Ogre::PF_FLOAT16_GR);
    m_light = this->CreateTarget("RoR/Ssao/light", width, height, Ogre::PF_R8);

    if (m_distance_pass != nullptr && m_occlusion_pass != nullptr && m_blur_pass != nullptr && m_apply_pass != nullptr)
    {
        m_occlusion_pass->getTextureUnitState(0)->setTexture(m_distance.texture);
        m_blur_pass->getTextureUnitState(0)->setTexture(m_occlusion.texture);
        m_blur_pass->getTextureUnitState(1)->setTexture(m_distance.texture);
        m_apply_pass->getTextureUnitState(0)->setTexture(m_light.texture);
    }
    else
    {
        Ogre::LogManager::getSingleton().logWarning("[RoR|SSAO] Materials not available, ambient occlusion is off");
    }
}

void AmbientOcclusion::DestroyTargets()
{
    for (Ogre::Pass* pass : { m_distance_pass, m_occlusion_pass, m_blur_pass, m_apply_pass })
    {
        if (pass != nullptr)
        {
            for (Ogre::TextureUnitState* unit : pass->getTextureUnitStates())
            {
                unit->setBlank();
            }
        }
    }
    for (Target* target : { &m_distance, &m_occlusion, &m_light })
    {
        if (target->texture != nullptr)
        {
            Ogre::TextureManager::getSingleton().remove(target->texture);
        }
        *target = Target();
    }
}

void AmbientOcclusion::Draw(Ogre::Pass* pass, Ogre::Viewport* viewport)
{
    Ogre::Root::getSingleton().getRenderSystem()->_setViewport(viewport);
    m_scene_manager->_injectRenderWithPass(pass, Ogre::CompositorManager::getSingleton()._getTexturedRectangle2D(), /*shadowDerivation=*/false);
}

void AmbientOcclusion::SetConstants(Ogre::Camera* camera)
{
    const Ogre::RenderSystem* render_system = Ogre::Root::getSingleton().getRenderSystem();
    const Ogre::Matrix4& projection = camera->getProjectionMatrixWithRSDepth();
    const float width = static_cast<float>(m_distance.texture->getWidth());
    const float height = static_cast<float>(m_distance.texture->getHeight());

    // OpenGL stores the depth from 0 to 1, but in clip space it goes from -1 to 1. With a reversed depth it's the same.
    const bool is_clip_symmetric = !render_system->isReverseDepthBufferEnabled()
        && render_system->getName().find("OpenGL") != Ogre::String::npos;

    // See 'fog' in ssao_common.glsl, by default there's none
    Ogre::Vector4 fog(0.f, 0.f, 1e9f, 1.f);
    switch (m_scene_manager->getFogMode())
    {
    case Ogre::FOG_EXP:
        fog.x = m_scene_manager->getFogDensity();
        break;
    case Ogre::FOG_EXP2:
        fog.y = m_scene_manager->getFogDensity();
        break;
    case Ogre::FOG_LINEAR:
        if (m_scene_manager->getFogEnd() > m_scene_manager->getFogStart()) // Otherwise it's off, see SceneFog.h
        {
            fog.z = m_scene_manager->getFogEnd();
            fog.w = 1.f / (m_scene_manager->getFogEnd() - m_scene_manager->getFogStart());
        }
        break;
    default:
        break;
    }

    for (Ogre::Pass* pass : { m_distance_pass, m_occlusion_pass, m_blur_pass })
    {
        const Ogre::GpuProgramParametersSharedPtr& params = pass->getFragmentProgramParameters();
        params->setIgnoreMissingParams(true);
        params->setNamedConstant("fullSize", Ogre::Vector4(width, height, 1.f / width, 1.f / height));
        params->setNamedConstant("aoSize", Ogre::Vector4(static_cast<float>(m_occlusion.texture->getWidth()),
            static_cast<float>(m_occlusion.texture->getHeight()), (m_quality == MAX_QUALITY) ? 1.f : 2.f, 0.f));
        params->setNamedConstant("projection", Ogre::Vector4(1.f / projection[0][0], 1.f / projection[1][1], projection[2][2], 1.f / projection[2][3]));
        params->setNamedConstant("depthRange", Ogre::Vector4(is_clip_symmetric ? 2.f : 1.f, is_clip_symmetric ? -1.f : 0.f,
            0.5f * height * projection[1][1], 0.f));
        params->setNamedConstant("fade", Ogre::Vector4(FADE_START, FADE_END, m_strength, m_sky_share));
        params->setNamedConstant("fog", fog);
    }
}

void AmbientOcclusion::renderQueueStarted(Ogre::uint8 queue, const Ogre::String& invocation, bool& skip)
{
    if (queue != m_first_queue_after || m_scene == nullptr || m_apply_pass == nullptr || m_blur_pass == nullptr
        || m_occlusion_pass == nullptr || m_distance_pass == nullptr)
    {
        return;
    }

    Ogre::Viewport* const viewport = m_scene_manager->getCurrentViewport();
    Ogre::RenderTarget* const target = m_scene->getRenderTarget("rt_scene");
    if (viewport == nullptr || viewport->getTarget() != target)
    {
        return; // Mirrors, reflections, shadows
    }

    m_distance_pass->getTextureUnitState(0)->setTexture(m_scene->getTextureInstance("rt_scene", 1));
    m_blur_pass->getTextureUnitState(2)->setTexture(m_scene->getTextureInstance("rt_scene", 0));
    this->SetConstants(viewport->getCamera());

    // With anti-aliasing, OpenGL has the picture in the textures only after this
    target->swapBuffers();

    this->Draw(m_distance_pass, m_distance.viewport);
    this->Draw(m_occlusion_pass, m_occlusion.viewport);
    this->Draw(m_blur_pass, m_light.viewport);
    this->Draw(m_apply_pass, viewport);
}
