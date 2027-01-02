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
#include "LightReach.h"

#include "LightSelection.h"

#include <RTShaderSystem/OgreRTShaderSystem.h>
#include <RTShaderSystem/OgreShaderFFPRenderState.h>
#include <RTShaderSystem/OgreShaderFunction.h>
#include <RTShaderSystem/OgreShaderProgram.h>
#include <RTShaderSystem/OgreShaderProgramSet.h>

#include <algorithm>

using namespace Ogre;
using namespace Ogre::RTShader;
using namespace RoR;

static const char* STAGE_TYPE = "RoRLightReach";

bool LightReach::IsSupported()
{
    return !Root::getSingleton().getRenderSystem()->getCapabilities()->hasCapability(RSC_FIXED_FUNCTION);
}

void LightReach::Install(SceneManager* scene_manager)
{
    if (!IsSupported())
        return;

    static LightReach s_instance;
    s_instance.m_scene_manager = scene_manager;
    scene_manager->addRenderObjectListener(&s_instance);
}

void LightReach::notifyRenderSingleObject(Renderable* renderable, const Pass* pass, const AutoParamDataSource* source,
    const LightList* lights, bool suppress_render_state_changes)
{
    if (lights == nullptr || m_scene_manager->_getCurrentRenderStage() == SceneManager::IRS_RENDER_TO_TEXTURE)
        return; // Shadow maps have no light

    const size_t num_lights = std::min<size_t>(lights->size(), LightSelection::GetMaxLights());
    uint32 reaching = 0;
    if (num_lights <= 1)
    {
        reaching = static_cast<uint32>(num_lights); // The sun
    }
    else
    {
        // OGRE keeps the lights of an object until something moves, but doesn't notice when a spotlight turns (beacons)
        const unsigned long frame = Root::getSingleton().getNextFrameNumber();
        if (frame != m_last_frame)
        {
            m_last_frame = frame;
            m_scene_manager->_notifyLightsDirty();
        }

        LightList const& near_lights = renderable->getLights();
        for (size_t i = 0; i < num_lights; i++)
        {
            if (near_lights.empty() // Not all objects can tell
                || std::find(near_lights.begin(), near_lights.end(), (*lights)[i]) != near_lights.end())
            {
                reaching |= 1u << i;
            }
        }
    }

    // 8 bits each: the shaders of Direct3D 11 read uniforms with half precision
    const uint32 skipped = ~reaching;
    renderable->setCustomParameter(PARAMETER, Vector4f(
        static_cast<float>(skipped & 255u), static_cast<float>((skipped >> 8) & 255u),
        static_cast<float>((skipped >> 16) & 255u), static_cast<float>(skipped >> 24)));
}

namespace {

/// Hands the list to the lighting stages the way OGRE's own stage for light culling does ("SGX_FroxelClustered"). That one
/// divides the view, but its depth ranges are wrong with a tilted near plane (water) or parallel projection (maps).
class LightReachStage: public SubRenderState
{
public:
    const String& getType() const override { static const String type = STAGE_TYPE; return type; }
    int getExecutionOrder() const override { return FFP_LIGHTING - 2; }
    void copyFrom(const SubRenderState& rhs) override { m_is_light_limited = static_cast<const LightReachStage&>(rhs).m_is_light_limited; }
    void SetLightLimited(bool value) { m_is_light_limited = value; }

    bool preAddToRenderState(const RenderState* render_state, Pass* src_pass, Pass* dst_pass) override
    {
        return src_pass->getLightingEnabled() && src_pass->getMaxSimultaneousLights() > 0 && !src_pass->getIteratePerLight()
            && render_state->getLightCount() > 0 && render_state->getSubRenderState("SGX_FroxelClustered") == nullptr
            && render_state->getSubRenderState(SRS_PER_VERTEX_LIGHTING) == nullptr;
    }

    bool createCpuSubPrograms(ProgramSet* program_set) override
    {
        Program* ps_program = program_set->getCpuProgram(GPT_FRAGMENT_PROGRAM);
        Function* ps_main = ps_program->getMain();
        ps_program->addDependency("RoRLib_LightReach");
        if (m_is_light_limited)
        {
            ps_program->addPreprocessorDefines("LIGHT_LIMITED");
        }
        ps_main->getStage(FFP_PS_COLOUR_BEGIN).callFunction("RoR_GetLights", {
            In(ps_program->resolveParameter(GpuProgramParameters::ACT_CUSTOM, static_cast<uint32>(LightReach::PARAMETER))),
            Out(ps_main->resolveLocalStructParameter("FroxelLights", "lights")) });
        return true;
    }

private:
    bool m_is_light_limited = false;
};

class LightReachStageFactory: public SubRenderStateFactory
{
public:
    const String& getType() const override { static const String type = STAGE_TYPE; return type; }
protected:
    SubRenderState* createInstanceImpl() override { return OGRE_NEW LightReachStage(); }
};

} // namespace

void LightReach::AddShaderStage(RenderState* render_state, bool is_light_limited)
{
    if (!IsSupported())
        return;

    ShaderGenerator& shader_generator = ShaderGenerator::getSingleton();
    if (!shader_generator.getSubRenderStateFactory(STAGE_TYPE))
    {
        shader_generator.addSubRenderStateFactory(new LightReachStageFactory());
    }
    if (render_state->getSubRenderState(STAGE_TYPE) == nullptr)
    {
        LightReachStage* stage = static_cast<LightReachStage*>(shader_generator.createSubRenderState(STAGE_TYPE));
        stage->SetLightLimited(is_light_limited);
        render_state->addTemplateSubRenderState(stage);
    }
}
