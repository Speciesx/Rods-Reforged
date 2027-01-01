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

#include "PagedShadows.h"

#include "Application.h"
#include "GameContext.h"
#include "PagedD3D11.h"
#include "RTSSManager.h"
#include "Terrain.h"

#include <fmt/format.h>

#include <algorithm>

/// Null if there are no shadows, or the render system doesn't use the unified shaders.
static RoR::RTSSManager* GetShadows()
{
    const RoR::TerrainPtr& terrain = RoR::App::GetGameContext()->GetTerrain();
    if (!terrain || PagedD3D11::UnifiedShaderLanguage().empty())
    {
        return nullptr;
    }
    RoR::RTSSManager* rtss_manager = terrain->getRTSSManager();
    return (rtss_manager != nullptr && rtss_manager->pssmSetup != nullptr) ? rtss_manager : nullptr;
}

static int GetNumSplits(RoR::RTSSManager* shadows)
{
    return static_cast<int>(shadows->pssmSetup->getSplitPoints().size()) - 1; // The first point is the start
}

Ogre::String PagedShadows::Defines()
{
    RoR::RTSSManager* shadows = GetShadows();
    if (shadows == nullptr)
    {
        return "";
    }
    return fmt::format("SHADOWS,PSSM_SAMPLE_CMP,PSSM_NUM_SPLITS={},PCF_XSAMPLES={},",
        GetNumSplits(shadows), shadows->shadow_filter == "pcf16" ? "4.0" : "2.0");
}

Ogre::String PagedShadows::GetSignature()
{
    RoR::RTSSManager* shadows = GetShadows();
    if (shadows == nullptr)
    {
        return "";
    }
    return fmt::format("shadows_{}_{}_{:.0f}_", GetNumSplits(shadows), shadows->shadow_filter, shadows->pssmSetup->getSplitPoints().back());
}

void PagedShadows::SetupReceiver(Ogre::Pass* pass)
{
    using Ogre::GpuProgramParameters;
    RoR::RTSSManager* shadows = GetShadows();
    if (shadows == nullptr)
    {
        return;
    }

    // The shader reads texture unit 0 and the shadow maps right after it
    while (pass->getNumTextureUnitStates() > 1)
    {
        pass->removeTextureUnitState(1);
    }
    const Ogre::GpuProgramParametersSharedPtr params = pass->getFragmentProgramParameters();
    const int num_splits = GetNumSplits(shadows);
    for (int i = 0; i < num_splits; i++)
    {
        Ogre::TextureUnitState* unit = pass->createTextureUnitState();
        unit->setContentType(Ogre::TextureUnitState::CONTENT_SHADOW);
        unit->setSampler(Ogre::TextureManager::getSingleton().getSampler("Ogre/DepthShadowSampler"));

        const Ogre::String sampler_name = fmt::format("shadowMap{}", i);
        if (params->_findNamedConstantDefinition(sampler_name) != nullptr) // OpenGL
        {
            params->setNamedConstant(sampler_name, i + 1);
        }
    }

    const Ogre::PSSMShadowCameraSetup::SplitPointList& split_points = shadows->pssmSetup->getSplitPoints();
    Ogre::Vector4 split_ends;
    for (int i = 0; i < 4; i++)
    {
        split_ends[i] = split_points[std::min(i + 1, num_splits)];
    }
    params->setNamedConstant("shadowSplits", split_ends);
    params->setNamedAutoConstant("shadowMatrix", GpuProgramParameters::ACT_TEXTURE_WORLDVIEWPROJ_MATRIX_ARRAY, num_splits);
    params->setNamedAutoConstant("invShadowMapSize", GpuProgramParameters::ACT_INVERSE_TEXTURE_SIZE, 1);
}

float PagedShadows::GetSmallCasterRange(float height)
{
    RoR::RTSSManager* shadows = GetShadows();
    if (shadows == nullptr)
    {
        return 0.f;
    }
    const float HEIGHTS = 60.f; // Farther away, the shadow is only a few pixels long
    const float NEAREST = 25.f;
    return std::min(std::max(HEIGHTS * height, NEAREST), static_cast<float>(shadows->pssmSetup->getSplitPoints().back()));
}

namespace {

class CasterLimit: public Ogre::MovableObject::Listener
{
public:
    bool objectRendering(const Ogre::MovableObject* object, const Ogre::Camera* camera) override
    {
        const Ogre::Camera* viewer = camera->getLodCamera();
        if (viewer == camera) // Not a shadow map
        {
            return true;
        }
        const float range = Ogre::any_cast<float>(object->getUserObjectBindings().getUserAny());
        RoR::RTSSManager* shadows = GetShadows();
        return shadows != nullptr && shadows->pssmSetup->GetCascadeStart(camera) < range
            && object->getWorldBoundingBox(true).distance(viewer->getDerivedPosition()) < range;
    }
};

} // namespace

void PagedShadows::LimitCaster(Ogre::MovableObject* object, float range)
{
    static CasterLimit limit;
    object->getUserObjectBindings().setUserAny(Ogre::Any(range));
    object->setListener(&limit);
}

void PagedShadows::SetupCaster(Ogre::Material& material)
{
    if (GetShadows() != nullptr)
    {
        RoR::RTSSManager::SetupShadowCaster(material);
    }
}
