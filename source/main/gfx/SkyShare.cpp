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

/// @file

#include "SkyShare.h"

#include <RTShaderSystem/OgreRTShaderSystem.h>
#include <RTShaderSystem/OgreShaderFFPRenderState.h>
#include <RTShaderSystem/OgreShaderFunction.h>
#include <RTShaderSystem/OgreShaderProgram.h>
#include <RTShaderSystem/OgreShaderProgramSet.h>

using namespace Ogre;
using namespace Ogre::RTShader;
using namespace RoR;

static const char* STAGE_TYPE = "RoRSkyShare";

bool SkyShare::IsPossible(Pass const& pass)
{
    return !pass.isTransparent() && !pass.isAlphaToCoverageEnabled();
}

namespace {

class SkyShareStage: public SubRenderState
{
public:
    const String& getType() const override { static const String type = STAGE_TYPE; return type; }
    int getExecutionOrder() const override { return FFP_LIGHTING + 30; } // Uses the results of the lighting
    void copyFrom(const SubRenderState& rhs) override {}

    bool preAddToRenderState(const RenderState* render_state, Pass* src_pass, Pass* dst_pass) override
    {
        m_is_lit = src_pass->getLightingEnabled() && render_state->getLightCount() > 0
            && render_state->getSubRenderState(SRS_PER_PIXEL_LIGHTING) != nullptr;
        m_has_vertex_ambient = (src_pass->getVertexColourTracking() & TVC_AMBIENT) != 0;
        return SkyShare::IsPossible(*src_pass);
    }

    bool createCpuSubPrograms(ProgramSet* program_set) override
    {
        Program* ps_program = program_set->getCpuProgram(GPT_FRAGMENT_PROGRAM);
        Function* ps_main = ps_program->getMain();
        ParameterPtr colour = ps_main->resolveOutputParameter(Parameter::SPC_COLOR_DIFFUSE);
        ParameterPtr share = ps_main->getLocalParameter(SkyShare::LOCAL_PARAMETER);
        if (!share && m_is_lit)
        {
            ps_program->addDependency("RoRLib_SkyShare");
            share = ps_main->resolveLocalParameter(GCT_FLOAT1, SkyShare::LOCAL_PARAMETER);

            ParameterPtr sky_light;
            if (m_has_vertex_ambient)
            {
                // The lighting stage writes into the vertex colour, this is before
                ParameterPtr vertex_colour = ps_main->getInputParameter(Parameter::SPC_COLOR_DIFFUSE);
                if (!vertex_colour) { vertex_colour = ps_main->getLocalParameter(Parameter::SPC_COLOR_DIFFUSE); }
                sky_light = ps_main->resolveLocalParameter(GCT_FLOAT4, "skyLightColour");
                ps_main->getStage(FFP_PS_COLOUR_BEGIN).mul(
                    ps_program->resolveParameter(GpuProgramParameters::ACT_AMBIENT_LIGHT_COLOUR), vertex_colour, sky_light);
            }
            else
            {
                sky_light = ps_program->resolveParameter(GpuProgramParameters::ACT_DERIVED_AMBIENT_LIGHT_COLOUR);
            }
            ps_main->getStage(FFP_PS_COLOUR_BEGIN + 2).callFunction("RoR_GetSkyShare",
                { In(sky_light).xyz(), In(colour).xyz(), Out(share) }); // Textures make both darker, and the share stays the same
        }

        // At the very end: the fog changes the alpha, too
        auto stage = ps_main->getStage(FFP_PS_POST_PROCESS);
        if (share)
        {
            stage.assign(In(share), Out(colour).w());
        }
        else
        {
            stage.assign(In(1.f), Out(colour).w()); // SKY_SHARE_UNKNOWN
        }
        return true;
    }

private:
    bool m_is_lit = false;
    bool m_has_vertex_ambient = false;
};

class SkyShareStageFactory: public SubRenderStateFactory
{
public:
    const String& getType() const override { static const String type = STAGE_TYPE; return type; }
protected:
    SubRenderState* createInstanceImpl() override { return OGRE_NEW SkyShareStage(); }
};

} // namespace

void SkyShare::AddShaderStage(RenderState* render_state)
{
    if (Root::getSingleton().getRenderSystem()->getCapabilities()->hasCapability(RSC_FIXED_FUNCTION))
        return;

    ShaderGenerator& shader_generator = ShaderGenerator::getSingleton();
    if (!shader_generator.getSubRenderStateFactory(STAGE_TYPE))
    {
        shader_generator.addSubRenderStateFactory(new SkyShareStageFactory());
    }
    if (render_state->getSubRenderState(STAGE_TYPE) == nullptr)
    {
        render_state->addTemplateSubRenderState(shader_generator.createSubRenderState(STAGE_TYPE));
    }
}
