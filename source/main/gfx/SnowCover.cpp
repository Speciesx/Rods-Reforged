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

#include "SnowCover.h"

#include "Application.h"
#include "ApproxMath.h"
#include "GfxScene.h"
#include "RTSSManager.h"
#include "WetSurface.h"

#include <RTShaderSystem/OgreRTShaderSystem.h>
#include <RTShaderSystem/OgreShaderFFPRenderState.h>
#include <RTShaderSystem/OgreShaderFunction.h>
#include <RTShaderSystem/OgreShaderProgram.h>
#include <RTShaderSystem/OgreShaderProgramSet.h>

#include <algorithm>
#include <cmath>
#include <map>

using namespace Ogre;
using namespace Ogre::RTShader;
using namespace RoR;

static const char* STAGE_TYPE = "RoRSnowCover";
static const char* PASS_KEY = "RoRSnowCover"; //!< Holds the state
typedef std::shared_ptr<SnowCover::State> StatePtr;

namespace {

/// Where the snow is. The stages of the shader generator light it before.
class SnowCoverStage: public SubRenderState
{
public:
    const String& getType() const override { static const String type = STAGE_TYPE; return type; }
    int getExecutionOrder() const override { return FFP_LIGHTING + 21; } // Uses the results of the lighting
    void copyFrom(const SubRenderState& rhs) override {}

    bool preAddToRenderState(const RenderState* render_state, Pass* src_pass, Pass* dst_pass) override
    {
        const Any& key = src_pass->getUserObjectBindings().getUserAny(PASS_KEY);
        if (!key.has_value())
            return false;

        m_state = any_cast<StatePtr>(key);
        m_alpha_limit = src_pass->getAlphaRejectValue() / 255.f;
        SamplerPtr exact = TextureManager::getSingleton().createSampler();
        exact->setAddressingMode(TAM_CLAMP);
        exact->setFiltering(TFO_NONE);
        TextureUnitState* unit = dst_pass->createTextureUnitState();
        unit->setTexture(m_state->map);
        unit->setSampler(exact);
        m_map_unit = dst_pass->getNumTextureUnitStates() - 1;
        return true;
    }

    bool createCpuSubPrograms(ProgramSet* program_set) override
    {
        Program* vs_program = program_set->getCpuProgram(GPT_VERTEX_PROGRAM);
        Program* ps_program = program_set->getCpuProgram(GPT_FRAGMENT_PROGRAM);
        Function* vs_main = vs_program->getMain();
        Function* ps_main = ps_program->getMain();
        ps_program->addDependency("RoRLib_SnowCover");

        ParameterPtr normal = ps_main->getLocalParameter(Parameter::SPC_NORMAL_VIEW_SPACE);
        if (!normal) { normal = ps_main->resolveInputParameter(vs_main->resolveOutputParameter(Parameter::SPC_NORMAL_VIEW_SPACE)); }
        ParameterPtr vs_view_position = vs_main->getOutputParameter(Parameter::SPC_POSITION_VIEW_SPACE);
        if (!vs_view_position)
        {
            vs_view_position = vs_main->resolveOutputParameter(Parameter::SPC_POSITION_VIEW_SPACE);
            vs_program->addDependency("FFPLib_Transform");
            vs_main->getStage(FFP_VS_LIGHTING).callFunction("FFP_Transform",
                vs_program->resolveParameter(GpuProgramParameters::ACT_WORLDVIEW_MATRIX),
                vs_main->resolveInputParameter(Parameter::SPC_POSITION_OBJECT_SPACE), vs_view_position);
        }

        m_cover = ps_program->resolveParameter(GCT_FLOAT4, "snowCover");
        m_up = ps_program->resolveParameter(GCT_FLOAT4, "snowUp");
        for (int i = 0; i < 3; i++)
        {
            m_to_map[i] = ps_program->resolveParameter(GCT_FLOAT4, "viewToVehicle");
        }
        ps_main->getStage(FFP_PS_FOG - 5).callFunction("RoR_SnowCover", {
            In(m_cover), In(m_up), In(m_to_map[0]), In(m_to_map[1]), In(m_to_map[2]),
            In(ps_program->resolveParameter(GCT_SAMPLER2D, "vehicleHeights", m_map_unit)), In(normal),
            In(ps_main->resolveInputParameter(vs_view_position)),
            InOut(ps_main->resolveOutputParameter(Parameter::SPC_COLOR_DIFFUSE)) });
        return true;
    }

    void updateGpuProgramsParams(Renderable* renderable, const Pass* pass, const AutoParamDataSource* source, const LightList* lights) override
    {
        // From the view to the vehicle, that's a short way: no big numbers for the shader
        const Affine3 to_map = m_state->world_to_vehicle * source->getInverseViewMatrix();
        for (int i = 0; i < 3; i++)
        {
            m_to_map[i]->setGpuParameter(Vector4(to_map[i][0], to_map[i][1], to_map[i][2], to_map[i][3]));
        }
        const Vector3 up = source->getViewMatrix().linear() * Vector3::UNIT_Y;
        m_up->setGpuParameter(Vector4(up.x, up.y, up.z, 0.f));
        m_cover->setGpuParameter(Vector4(m_state->amount, 1.f / m_state->map_size, m_alpha_limit, m_state->tolerance));
    }

private:
    StatePtr            m_state;
    float               m_alpha_limit = 0.f;
    int                 m_map_unit = 0;
    UniformParameterPtr m_cover;     //!< Amount, 1 / size of the map, alpha limit, tolerance
    UniformParameterPtr m_up;        //!< In view space
    UniformParameterPtr m_to_map[3]; //!< Rows of a matrix
};

class SnowCoverStageFactory: public SubRenderStateFactory
{
public:
    const String& getType() const override { static const String type = STAGE_TYPE; return type; }
protected:
    SubRenderState* createInstanceImpl() override { return OGRE_NEW SnowCoverStage(); }
};

} // namespace

void SnowCover::Install()
{
    ShaderGenerator& shader_generator = ShaderGenerator::getSingleton();
    if (WetSurface::IsSupported() && !shader_generator.getSubRenderStateFactory(STAGE_TYPE))
    {
        shader_generator.addSubRenderStateFactory(new SnowCoverStageFactory());
        shader_generator.getRenderState(MSN_SHADERGEN)->addTemplateSubRenderState(shader_generator.createSubRenderState(STAGE_TYPE));
    }
}

void SnowCover::AddEntity(Entity* entity)
{
    m_entities.push_back(entity);
    for (SubEntity* subentity : entity->getSubEntities())
    {
        const MaterialPtr& material = subentity->getMaterial();
        if (material && std::find(m_materials.begin(), m_materials.end(), material) == m_materials.end())
        {
            m_materials.push_back(material);
        }
    }
}

void SnowCover::AddWheel(Entity* entity)
{
    m_wheels.push_back(entity);
}

/// Spare wheels often have the same materials, and they may have snow
void SnowCover::SeparateWheelMaterials()
{
    std::map<MaterialPtr, MaterialPtr> copies;
    for (Entity* wheel : m_wheels)
    {
        for (SubEntity* subentity : wheel->getSubEntities())
        {
            const MaterialPtr material = subentity->getMaterial();
            if (std::find(m_materials.begin(), m_materials.end(), material) == m_materials.end())
                continue;
            MaterialPtr& copy = copies[material];
            if (copy == nullptr)
            {
                copy = RTSSManager::CloneMaterial(*material, material->getName() + "/Wheel", material->getGroup());
            }
            subentity->setMaterial(copy);
        }
    }
    m_wheels.clear(); // Only once
}

/// Glass has no snow: it's warm or has wipers, and the driver needs to see something
static bool CanHaveSnow(Technique const* technique)
{
    if (technique->getSchemeName() != MSN_DEFAULT || technique->getNumPasses() == 0)
        return false;
    Pass const* pass = technique->getPass(0);
    return pass->getDepthWriteEnabled() && pass->getColourWriteEnabled();
}

void SnowCover::AddPasses()
{
    const ColourValue SNOW_COLOUR(0.88f, 0.91f, 0.95f); // See RoRLib_Water.glsl

    this->SeparateWheelMaterials();
    m_has_passes = true;
    for (MaterialPtr const& material : m_materials)
    {
        bool is_changed = false;
        for (Technique* technique : material->getTechniques())
        {
            if (!CanHaveSnow(technique))
                continue;
            Pass const* surface = technique->getPass(0);
            Pass* pass = technique->createPass();
            pass->setAmbient(SNOW_COLOUR);
            pass->setDiffuse(SNOW_COLOUR);
            pass->setSpecular(ColourValue::Black);
            pass->setSceneBlending(SBT_TRANSPARENT_ALPHA);
            pass->setDepthWriteEnabled(false);
            pass->setDepthBias(surface->getDepthBiasConstant() + 1.f, surface->getDepthBiasSlopeScale() + 1.f); // Another shader may get slightly another depth
            pass->setCullingMode(surface->getCullingMode());
            pass->setManualCullingMode(surface->getManualCullingMode());
            if (surface->getAlphaRejectFunction() != CMPF_ALWAYS_PASS && surface->getNumTextureUnitStates() > 0)
            {
                // Only the holes of the texture
                TextureUnitState* unit = OGRE_NEW TextureUnitState(pass, *surface->getTextureUnitState(0));
                unit->setColourOperationEx(LBX_SOURCE2, LBS_TEXTURE, LBS_CURRENT);
                pass->addTextureUnitState(unit);
                pass->setAlphaRejectValue(surface->getAlphaRejectValue()); // The stage does the test
            }
            pass->getUserObjectBindings().setUserAny(PASS_KEY, m_state);
            is_changed = true;
        }
        if (is_changed)
        {
            ShaderGenerator::getSingleton().invalidateMaterial(MSN_SHADERGEN, *material);
        }
    }
}

void SnowCover::RemovePasses()
{
    m_has_passes = false;
    for (MaterialPtr const& material : m_materials)
    {
        bool is_changed = false;
        for (Technique* technique : material->getTechniques())
        {
            if (technique->getSchemeName() != MSN_DEFAULT)
                continue;
            for (int i = technique->getNumPasses() - 1; i >= 0; i--)
            {
                if (technique->getPass(i)->getUserObjectBindings().getUserAny(PASS_KEY).has_value())
                {
                    technique->removePass(i);
                    is_changed = true;
                }
            }
        }
        if (is_changed)
        {
            ShaderGenerator::getSingleton().invalidateMaterial(MSN_SHADERGEN, *material);
        }
    }
}

void SnowCover::Update(float dt, float amount, Vector3 const& position, Quaternion const& orientation, AxisAlignedBox const& bounds,
    Vector3 const& camera_position, bool needs_map)
{
    if (!WetSurface::IsSupported())
        return;
    m_state->amount = amount;
    if (amount <= 0.f)
    {
        if (m_has_passes) { this->RemovePasses(); }
        if (!needs_map)
            return;
    }
    if (!bounds.isFinite() || !IsFiniteVector(bounds.getCenter()) || !IsFiniteVector(position) || !IsFiniteFloat(orientation.Norm()))
        return;

    if (m_map == nullptr)
    {
        m_map.reset(new HeightMap(m_name + "/SnowCover", App::GetGfxScene()->GetSceneManager(), PIXELS, /*has_foliage=*/false));
        m_state->map = m_map->GetTexture();
        m_time = INTERVAL;
    }
    if (amount > 0.f && !m_has_passes)
    {
        this->AddPasses();
        m_time = INTERVAL;
    }

    m_state->world_to_vehicle = Affine3(position, orientation).inverse();
    const float radius = (bounds.getCenter() - position).length() + bounds.getHalfSize().length();
    const float reach = Math::Clamp(std::ceil(2.f * radius) * 0.5f, 1.f, 50.f); // In steps, or the edges would crawl
    const bool is_near = camera_position.squaredDistance(position) < Math::Sqr(reach + NEAR_DISTANCE);
    m_state->tolerance = is_near ? 0.02f : 0.12f;
    m_time += dt;
    if (is_near || m_time >= INTERVAL)
    {
        m_time = 0.f;
        m_state->map_size = 2.f * reach;
        m_map->Draw(position, orientation, 2.f * reach, reach, [this](Camera* camera, RenderQueue* queue)
            {
                for (Entity* entity : m_entities)
                {
                    if (entity->isInScene())
                    {
                        // Also what is hidden at the moment: from inside of the cab, the roof still keeps the snow off
                        entity->_notifyCurrentCamera(camera);
                        entity->_updateRenderQueue(queue);
                    }
                }
            });
    }
}
