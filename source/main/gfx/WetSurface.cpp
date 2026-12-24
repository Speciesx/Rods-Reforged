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

#include "WetSurface.h"

#include "Application.h"
#include "GameContext.h"
#include "RainShelter.h"
#include "SkyLight.h"
#include "SkyXManager.h"
#include "SnowTracks.h"
#include "Terrain.h"

#include <RTShaderSystem/OgreRTShaderSystem.h>
#include <RTShaderSystem/OgreShaderFFPRenderState.h>
#include <RTShaderSystem/OgreShaderFunction.h>
#include <RTShaderSystem/OgreShaderProgram.h>
#include <RTShaderSystem/OgreShaderProgramSet.h>

#include <vector>

using namespace Ogre;
using namespace Ogre::RTShader;
using namespace RoR;

static const char* STAGE_TYPE = "RoRWetSurface";
static const char* PASS_KEY = "RoRWetSurface"; //!< Holds the handle of the sky's texture

static SkyXManager* GetSky()
{
    TerrainPtr const& terrain = App::GetGameContext()->GetTerrain();
    return (terrain != nullptr) ? terrain->getSkyXManager() : nullptr;
}

bool WetSurface::IsSupported()
{
    // OGRE's Vulkan can't copy between textures on the GPU, what SkyLight needs
    return !Root::getSingleton().getRenderSystem()->getCapabilities()->hasCapability(RSC_FIXED_FUNCTION)
        && ShaderGenerator::getSingleton().getTargetLanguage() != "glslang";
}

namespace {

class WetSurfaceStage: public SubRenderState
{
public:
    const String& getType() const override { static const String type = STAGE_TYPE; return type; }
    int getExecutionOrder() const override { return FFP_LIGHTING + 20; } // Uses the results of the lighting
    void copyFrom(const SubRenderState& rhs) override {}

    bool preAddToRenderState(const RenderState* render_state, Pass* src_pass, Pass* dst_pass) override
    {
        const Any& key = src_pass->getUserObjectBindings().getUserAny(PASS_KEY);
        if (!key.has_value() || !src_pass->getLightingEnabled() || src_pass->getMaxSimultaneousLights() == 0
            || src_pass->getIteratePerLight() || src_pass->isTransparent()
            || render_state->getLightCount() == 0 || dst_pass->getNumTextureUnitStates() + 3 > OGRE_MAX_TEXTURE_LAYERS
            || !(render_state->getSubRenderState(SRS_PER_PIXEL_LIGHTING) || render_state->getSubRenderState(SRS_COOK_TORRANCE_LIGHTING)))
        {
            return false;
        }
        TexturePtr sky = static_pointer_cast<Texture>(TextureManager::getSingleton().getByHandle(any_cast<ResourceHandle>(key)));
        if (!sky || GetSky() == nullptr)
            return false; // Of a terrain unloaded meanwhile

        m_is_foliage = src_pass->getAlphaRejectFunction() != CMPF_ALWAYS_PASS;
        m_light_count = render_state->getLightCount();
        SamplerPtr smooth = TextureManager::getSingleton().createSampler();
        smooth->setAddressingMode(TAM_CLAMP);
        smooth->setFiltering(TFO_TRILINEAR);
        TextureUnitState* unit = dst_pass->createTextureUnitState();
        unit->setTexture(sky);
        unit->setSampler(smooth);
        m_sky_unit = dst_pass->getNumTextureUnitStates() - 1;

        SamplerPtr exact = TextureManager::getSingleton().createSampler();
        exact->setAddressingMode(TAM_CLAMP);
        exact->setFiltering(TFO_NONE);
        unit = dst_pass->createTextureUnitState();
        unit->setTexture(GetSky()->GetRainShelter().GetTexture());
        unit->setSampler(exact);

        SamplerPtr repeating = TextureManager::getSingleton().createSampler();
        repeating->setAddressingMode(TAM_WRAP);
        repeating->setFiltering(TFO_BILINEAR);
        unit = dst_pass->createTextureUnitState();
        unit->setTexture(GetSky()->GetSnowTracks().GetTexture());
        unit->setSampler(repeating);
        return true;
    }

    bool createCpuSubPrograms(ProgramSet* program_set) override
    {
        Program* vs_program = program_set->getCpuProgram(GPT_VERTEX_PROGRAM);
        Program* ps_program = program_set->getCpuProgram(GPT_FRAGMENT_PROGRAM);
        Function* vs_main = vs_program->getMain();
        Function* ps_main = ps_program->getMain();
        ps_program->addDependency("RoRLib_WetSurface");
        if (m_is_foliage)
        {
            ps_program->addPreprocessorDefines("WET_FOLIAGE");
        }

        // The lighting stage always leaves a normal, but the position only if it needs it, too
        ParameterPtr normal = ps_main->getLocalParameter(Parameter::SPC_NORMAL_VIEW_SPACE);
        if (!normal) { normal = ps_main->resolveInputParameter(vs_main->resolveOutputParameter(Parameter::SPC_NORMAL_VIEW_SPACE)); }
        ParameterPtr vs_view_position = vs_main->getOutputParameter(Parameter::SPC_POSITION_VIEW_SPACE);
        if (!vs_view_position)
        {
            ParameterPtr vs_position = vs_main->getLocalParameter(Parameter::SPC_POSITION_OBJECT_SPACE); // If animated
            if (!vs_position) { vs_position = vs_main->resolveInputParameter(Parameter::SPC_POSITION_OBJECT_SPACE); }
            vs_view_position = vs_main->resolveOutputParameter(Parameter::SPC_POSITION_VIEW_SPACE);
            vs_program->addDependency("FFPLib_Transform");
            vs_main->getStage(FFP_VS_LIGHTING).callFunction("FFP_Transform",
                vs_program->resolveParameter(GpuProgramParameters::ACT_WORLDVIEW_MATRIX), vs_position, vs_view_position);
        }

        std::vector<Operand> arguments;
        if (ParameterPtr shadow_factor = ps_main->getLocalParameter("lShadowFactor"))
        {
            arguments.push_back(In(shadow_factor));
        }
        if (ParameterPtr lights = ps_main->getLocalParameter("lights")) // See `LightReach`
        {
            arguments.push_back(In(lights));
        }
        m_water = ps_program->resolveParameter(GCT_FLOAT4, "groundWater");
        m_snow = ps_program->resolveParameter(GCT_FLOAT1, "lyingSnow");
        m_shelter_area = ps_program->resolveParameter(GCT_FLOAT4, "shelterArea");
        m_tracks_area = ps_program->resolveParameter(GCT_FLOAT4, "tracksArea");
        arguments.push_back(In(m_water));
        arguments.push_back(In(m_snow));
        arguments.push_back(In(ps_program->resolveParameter(GCT_SAMPLER2D, "rainShelter", m_sky_unit + 1)));
        arguments.push_back(In(m_shelter_area));
        arguments.push_back(In(ps_program->resolveParameter(GCT_SAMPLER2D, "snowTracks", m_sky_unit + 2)));
        arguments.push_back(In(m_tracks_area));
        arguments.push_back(In(ps_program->resolveParameter(GpuProgramParameters::ACT_AMBIENT_LIGHT_COLOUR)));
        arguments.push_back(In(ps_program->resolveParameter(GCT_SAMPLERCUBE, "skyLight", m_sky_unit)));
        arguments.push_back(In(ps_program->resolveParameter(GpuProgramParameters::ACT_INVERSE_VIEW_MATRIX)));
        arguments.push_back(In(normal));
        arguments.push_back(In(ps_main->resolveInputParameter(vs_view_position)));
        for (GpuProgramParameters::AutoConstantType type : {
            GpuProgramParameters::ACT_LIGHT_POSITION_VIEW_SPACE_ARRAY, GpuProgramParameters::ACT_DERIVED_LIGHT_DIFFUSE_COLOUR_ARRAY,
            GpuProgramParameters::ACT_LIGHT_ATTENUATION_ARRAY, GpuProgramParameters::ACT_LIGHT_DIRECTION_VIEW_SPACE_ARRAY,
            GpuProgramParameters::ACT_SPOTLIGHT_PARAMS_ARRAY })
        {
            ps_program->resolveParameter(type, m_light_count); // The same as those of the lighting stage. The function finds them by name
        }
        arguments.push_back(InOut(ps_main->resolveOutputParameter(Parameter::SPC_COLOR_DIFFUSE)));
        ps_main->getStage(FFP_PS_FOG - 5).callFunction("RoR_WetSurface", arguments);
        return true;
    }

    void updateGpuProgramsParams(Renderable* renderable, const Pass* pass, const AutoParamDataSource* source, const LightList* lights) override
    {
        SkyXManager* sky = GetSky();
        if (sky != nullptr)
        {
            Vector4 water = sky->GetWaterForShaders();
            if (m_is_foliage)
            {
                water = Vector4(0.f, 0.f, water.z, 0.f);
            }
            m_water->setGpuParameter(water);
            m_snow->setGpuParameter(sky->GetLyingSnow());
            m_shelter_area->setGpuParameter(sky->GetRainShelter().GetArea());
            m_tracks_area->setGpuParameter(sky->GetSnowTracks().GetArea());
            sky->MarkWeatherTexturesUsed();
        }
    }

private:
    int                 m_light_count = 0;
    int                 m_sky_unit = 0;
    bool                m_is_foliage = false;
    UniformParameterPtr m_snow;
    UniformParameterPtr m_shelter_area; //!< See `RainShelter::GetArea()`
    UniformParameterPtr m_tracks_area; //!< See `SnowTracks::GetArea()`
    UniformParameterPtr m_water; //!< See `SkyXManager::GetWaterForShaders()`
};

class WetSurfaceStageFactory: public SubRenderStateFactory
{
public:
    const String& getType() const override { static const String type = STAGE_TYPE; return type; }
protected:
    SubRenderState* createInstanceImpl() override { return OGRE_NEW WetSurfaceStage(); }
};

} // namespace

void WetSurface::Install()
{
    if (!IsSupported())
        return;

    ShaderGenerator& shader_generator = ShaderGenerator::getSingleton();
    if (!shader_generator.getSubRenderStateFactory(STAGE_TYPE))
    {
        shader_generator.addSubRenderStateFactory(new WetSurfaceStageFactory());
        shader_generator.getRenderState(MSN_SHADERGEN)->addTemplateSubRenderState(shader_generator.createSubRenderState(STAGE_TYPE));
    }
}

void WetSurface::Enable(MaterialPtr const& material)
{
    SkyXManager* sky = GetSky();
    if (!material || sky == nullptr || !IsSupported())
        return;

    // The materials of the game outlive the terrain and its sky
    const ResourceHandle sky_texture = sky->GetSkyLight().GetTexture()->getHandle();
    bool is_changed = false;
    for (Technique* technique : material->getTechniques())
    {
        for (Pass* pass : technique->getPasses())
        {
            UserObjectBindings& bindings = pass->getUserObjectBindings();
            const Any& key = bindings.getUserAny(PASS_KEY);
            if (!key.has_value() || any_cast<ResourceHandle>(key) != sky_texture)
            {
                bindings.setUserAny(PASS_KEY, sky_texture);
                is_changed = true;
            }
        }
    }
    if (is_changed)
    {
        ShaderGenerator::getSingleton().invalidateMaterial(MSN_SHADERGEN, *material);
    }
}
