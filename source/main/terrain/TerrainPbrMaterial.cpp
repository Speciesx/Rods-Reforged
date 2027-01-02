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

#include "TerrainPbrMaterial.h"

#include "Application.h"
#include "ContentManager.h"
#include "DxtTexture.h"
#include "GameContext.h"
#include "GroundPatches.h"
#include "LightReach.h"
#include "RainShelter.h"
#include "SkyLight.h"
#include "SkyXManager.h"
#include "SnowTracks.h"
#include "Terrain.h"

#include <Ogre.h>
#include <OgreBitwise.h>
#include <RTShaderSystem/OgreRTShaderSystem.h>
#include <RTShaderSystem/OgreShaderFFPRenderState.h>
#include <RTShaderSystem/OgreShaderFunction.h>
#include <RTShaderSystem/OgreShaderProgram.h>
#include <RTShaderSystem/OgreShaderProgramSet.h>
#include <Terrain/OgreTerrain.h>

#include <algorithm>
#include <stdexcept>

using namespace Ogre;
using namespace Ogre::RTShader;
using namespace RoR;

static const char* SURFACE_TYPE = "RoRTerrainPbrSurface";
static const char* MATERIAL_KEY = "RoRTerrainPbrMaterial";

/// Blends the layers and lights the result. OGRE's stages for transform, shadows and fog are used around it.
class TerrainPbrSurface: public SubRenderState
{
public:
    const String& getType() const override { static const String type = SURFACE_TYPE; return type; }
    int getExecutionOrder() const override { return FFP_LIGHTING; } // After the shadows
    void copyFrom(const SubRenderState& rhs) override {}

    bool preAddToRenderState(const RenderState* render_state, Pass* src_pass, Pass* dst_pass) override
    {
        m_terrain = any_cast<const Ogre::Terrain*>(src_pass->getUserObjectBindings().getUserAny("Terrain"));
        m_material = any_cast<TerrainPbrMaterial const*>(src_pass->getUserObjectBindings().getUserAny(MATERIAL_KEY));
        m_light_count = render_state->getLightCount();
        m_first_unit = static_cast<int>(dst_pass->getNumTextureUnitStates());

        SamplerPtr clamped = TextureManager::getSingleton().createSampler();
        clamped->setAddressingMode(TAM_CLAMP);
        clamped->setFiltering(FT_MIP, FO_NONE);
        auto add_unit = [dst_pass](TexturePtr const& texture)
        {
            TextureUnitState* unit = dst_pass->createTextureUnitState();
            unit->setTexture(texture);
            return unit;
        };
        add_unit(m_terrain->getTerrainNormalMap())->setSampler(clamped);
        for (TexturePtr const& blend_texture : m_terrain->getBlendTextures())
        {
            add_unit(blend_texture)->setSampler(clamped);
        }
        for (int kind = 0; kind < TerrainPbrMaterial::TEXTURE_KIND_COUNT; kind++)
        {
            add_unit(m_material->GetTextureArray(static_cast<TerrainPbrMaterial::TextureKind>(kind)));
        }
        if (SkyXManager* sky = App::GetGameContext()->GetTerrain()->getSkyXManager())
        {
            SamplerPtr smooth = TextureManager::getSingleton().createSampler();
            smooth->setAddressingMode(TAM_CLAMP);
            smooth->setFiltering(TFO_TRILINEAR);
            add_unit(sky->GetSkyLight().GetTexture())->setSampler(smooth);
            SamplerPtr exact = TextureManager::getSingleton().createSampler();
            exact->setAddressingMode(TAM_CLAMP);
            exact->setFiltering(TFO_NONE);
            add_unit(sky->GetRainShelter().GetTexture())->setSampler(exact);
            SamplerPtr repeating = TextureManager::getSingleton().createSampler();
            repeating->setAddressingMode(TAM_WRAP);
            repeating->setFiltering(TFO_BILINEAR);
            add_unit(sky->GetSnowTracks().GetTexture())->setSampler(repeating);
            m_has_sky = true;
        }
        SceneManager* scene_manager = m_terrain->getSceneManager();
        m_has_ground_patches = m_ground.AddTexture(dst_pass, scene_manager->isShadowTechniqueTextureBased()
            ? static_cast<int>(scene_manager->getShadowTextureConfigList().size()) : 0);
        return true;
    }

    bool createCpuSubPrograms(ProgramSet* program_set) override
    {
        static const Operand::OpMask CHANNELS[4] = { Operand::OPM_X, Operand::OPM_Y, Operand::OPM_Z, Operand::OPM_W };

        Program* vs_program = program_set->getCpuProgram(GPT_VERTEX_PROGRAM);
        Program* ps_program = program_set->getCpuProgram(GPT_FRAGMENT_PROGRAM);
        Function* vs_main = vs_program->getMain();
        Function* ps_main = ps_program->getMain();
        vs_program->addDependency("FFPLib_Transform");
        ps_program->addDependency("RoRLib_TerrainPbr");
        ps_program->addPreprocessorDefines("LIGHT_COUNT=" + std::to_string(m_light_count));
        if (m_has_sky)
        {
            ps_program->addPreprocessorDefines("TERRAIN_SKY");
        }
        if (m_has_ground_patches)
        {
            vs_program->addPreprocessorDefines("GROUND_PATCHES");
            ps_program->addPreprocessorDefines("GROUND_PATCHES");
            m_ground.AddToVertexShader(program_set);
            m_ground.AddToPixelShader(ps_program);
        }
        if (App::gfx_ground_variation->getBool())
        {
            ps_program->addPreprocessorDefines("TERRAIN_VARIATION");
        }

        // Vertex shader
        ParameterPtr vs_position = vs_main->getLocalParameter(Parameter::SPC_POSITION_OBJECT_SPACE); // If decompressed
        if (!vs_position) { vs_position = vs_main->resolveInputParameter(Parameter::SPC_POSITION_OBJECT_SPACE); }
        ParameterPtr vs_view_position = vs_main->resolveOutputParameter(Parameter::SPC_POSITION_VIEW_SPACE);
        vs_main->getStage(FFP_VS_LIGHTING).callFunction("FFP_Transform",
            vs_program->resolveParameter(GpuProgramParameters::ACT_WORLDVIEW_MATRIX), vs_position, vs_view_position);

        // Pixel shader: textures in the order of the units
        ParameterPtr view_position = ps_main->resolveInputParameter(vs_view_position);
        ParameterPtr uv = ps_main->resolveInputParameter(vs_main->resolveOutputParameter(Parameter::SPC_TEXTURE_COORDINATE0, GCT_FLOAT2));
        uv->setHighP(true);
        int unit = m_first_unit;
        UniformParameterPtr global_normal = ps_program->resolveParameter(GCT_SAMPLER2D, "globalNormal", unit++);
        std::vector<UniformParameterPtr> blend_textures;
        for (size_t i = 0; i < m_terrain->getBlendTextures().size(); i++)
        {
            blend_textures.push_back(ps_program->resolveParameter(GCT_SAMPLER2D, "blendTex", unit++));
        }
        UniformParameterPtr colour_array = ps_program->resolveParameter(GCT_SAMPLER2DARRAY, "colourArray", unit++);
        UniformParameterPtr normal_array = ps_program->resolveParameter(GCT_SAMPLER2DARRAY, "normalArray", unit++);
        UniformParameterPtr orm_array = ps_program->resolveParameter(GCT_SAMPLER2DARRAY, "ormArray", unit++);

        UniformParameterPtr inverse_view;
        if (m_has_sky || m_has_ground_patches)
        {
            inverse_view = ps_program->resolveParameter(GpuProgramParameters::ACT_INVERSE_VIEW_MATRIX);
        }
        ParameterPtr ps_snow_height;
        UniformParameterPtr snow_tracks;
        const int shelter_unit = unit + 1; // After the sky
        if (m_has_sky)
        {
            snow_tracks = ps_program->resolveParameter(GCT_SAMPLER2D, "snowTracks", shelter_unit + 1);
            m_tracks_area = ps_program->resolveParameter(GCT_FLOAT4, "tracksArea");
            ps_snow_height = ps_main->resolveInputParameter(this->AddSnowHeight(vs_program, vs_position, shelter_unit));
        }

        auto stage = ps_main->getStage(FFP_PS_COLOUR_BEGIN + 1); // After the shadows
        ParameterPtr ground_shape;
        if (m_has_ground_patches)
        {
            ground_shape = ps_main->resolveLocalParameter(GCT_FLOAT4, "groundShape");
            ground_shape->setHighP(true);
            std::vector<Operand> arguments = { In(m_ground.ps_is_patch), In(m_ground.ps_area), In(m_ground.ps_bounds), In(m_ground.ps_texture) };
            if (m_has_sky)
            {
                arguments.push_back(In(snow_tracks));
                arguments.push_back(In(m_tracks_area));
                arguments.push_back(In(ps_snow_height));
            }
            arguments.push_back(In(inverse_view));
            arguments.push_back(In(view_position));
            arguments.push_back(Out(ground_shape));
            stage.callFunction("RoR_TerrainSelect", arguments);
        }
        std::vector<ParameterPtr> weights;
        for (size_t i = 0; i < blend_textures.size(); i++)
        {
            weights.push_back(ps_main->resolveLocalParameter(GCT_FLOAT4, "blendWeight" + std::to_string(i)));
            stage.sampleTexture(blend_textures[i], uv, weights.back());
        }

        ParameterPtr rest = ps_main->resolveLocalParameter(GCT_FLOAT1, "rest");
        ParameterPtr colour = ps_main->resolveLocalParameter(GCT_FLOAT4, "layerColour");
        ParameterPtr layer_normal = ps_main->resolveLocalParameter(GCT_FLOAT3, "layerNormal");
        ParameterPtr orm = ps_main->resolveLocalParameter(GCT_FLOAT3, "layerOrm");
        stage.assign(1.f, rest);
        stage.assign(Vector4::ZERO, colour);
        stage.assign(Vector3::ZERO, layer_normal);
        stage.assign(Vector3::ZERO, orm);

        const int num_layers = m_terrain->getLayerCount();
        m_uv_multipliers.clear();
        for (int i = 0; i < num_layers; i += 4)
        {
            m_uv_multipliers.push_back(ps_program->resolveParameter(GCT_FLOAT4, "uvMul"));
        }
        const bool is_comparing = m_material->IsComparing();
        ParameterPtr side;
        m_uv_multipliers_before.clear();
        if (is_comparing)
        {
            for (size_t i = 0; i < m_uv_multipliers.size(); i++)
            {
                m_uv_multipliers_before.push_back(ps_program->resolveParameter(GCT_FLOAT4, "uvMulBefore"));
            }
            m_compare_line = ps_program->resolveParameter(GCT_FLOAT1, "compareLine");
            side = ps_main->resolveLocalParameter(GCT_FLOAT1, "compareSide");
            stage.callFunction("RoR_TerrainSide", { In(view_position), In(m_compare_line), Out(side) });
        }
        for (int layer = num_layers - 1; layer >= 0; layer--)
        {
            const int slice = m_material->GetSlice(m_terrain->getLayerTextureName(static_cast<uint8>(layer), 0));
            const float variation = m_material->HasVariation(slice) ? 1.f : 0.f;
            const Operand uv_multiplier = In(m_uv_multipliers[layer / 4]).mask(CHANNELS[layer % 4]);
            ParameterPtr ground;
            if (is_comparing)
            {
                const int slice_before = m_material->GetSlice(m_material->GetLayersBefore(m_terrain)[layer].diffusespecular_filename);
                ground = ps_main->resolveLocalParameter(GCT_FLOAT3, "ground" + std::to_string(layer));
                ground->setHighP(true);
                stage.callFunction("RoR_TerrainPick", { In(side), In(m_uv_multipliers_before[layer / 4]).mask(CHANNELS[layer % 4]),
                    In(static_cast<float>(slice_before)), In(m_material->HasVariation(slice_before) ? 1.f : 0.f),
                    uv_multiplier, In(static_cast<float>(slice)), In(variation), Out(ground) });
            }

            // Each layer covers those below it, the first one is everywhere
            const Operand coverage = (layer == 0) ? In(1.f) : In(weights[(layer - 1) / 4]).mask(CHANNELS[(layer - 1) % 4]);
            stage.callFunction("RoR_TerrainLayer", { In(colour_array), In(normal_array), In(orm_array), In(uv),
                ground ? In(ground).mask(Operand::OPM_X) : uv_multiplier,
                ground ? In(ground).mask(Operand::OPM_Y) : In(static_cast<float>(slice)),
                ground ? In(ground).mask(Operand::OPM_Z) : In(variation),
                coverage, InOut(rest), InOut(colour), InOut(layer_normal), InOut(orm) });
        }

        ParameterPtr view_normal = ps_main->resolveLocalParameter(Parameter::SPC_NORMAL_VIEW_SPACE);
        ParameterPtr ground_normal = ps_main->resolveLocalParameter(GCT_FLOAT3, "groundNormal");
        stage.callFunction("RoR_TerrainNormal", { In(global_normal), In(uv),
            In(ps_program->resolveParameter(GpuProgramParameters::ACT_NORMAL_MATRIX)), In(layer_normal), Out(view_normal), Out(ground_normal) });

        ParameterPtr map_up;
        if (m_has_ground_patches)
        {
            map_up = ps_main->resolveLocalParameter(GCT_FLOAT1, "mapUp");
            stage.callFunction("RoR_TerrainTracks", { In(ground_shape), In(inverse_view), In(view_position),
                InOut(colour), InOut(orm), InOut(view_normal), InOut(ground_normal), Out(map_up) });
        }

        UniformParameterPtr sky;
        if (m_has_sky)
        {
            sky = ps_program->resolveParameter(GCT_SAMPLERCUBE, "skyLight", unit);
            m_ground_water = ps_program->resolveParameter(GCT_FLOAT4, "groundWater");
            m_snow = ps_program->resolveParameter(GCT_FLOAT1, "lyingSnow");
            m_shelter_area = ps_program->resolveParameter(GCT_FLOAT4, "shelterArea");
            std::vector<Operand> arguments = { In(m_ground_water), In(m_snow),
                In(ps_program->resolveParameter(GCT_SAMPLER2D, "rainShelter", shelter_unit)), In(m_shelter_area),
                In(snow_tracks), In(m_tracks_area), In(ps_snow_height), In(ground_normal), In(view_position), In(inverse_view) };
            if (m_has_ground_patches)
            {
                arguments.push_back(In(m_ground.ps_is_patch));
                arguments.push_back(In(ground_shape));
                arguments.push_back(In(map_up));
            }
            for (ParameterPtr const& parameter : { colour, orm, view_normal })
            {
                arguments.push_back(InOut(parameter));
            }
            stage.callFunction("RoR_TerrainWater", arguments);
        }

        std::vector<Operand> lighting;
        if (ParameterPtr shadow_factor = ps_main->getLocalParameter("lShadowFactor"))
        {
            lighting.push_back(In(shadow_factor));
        }
        if (ParameterPtr lights = ps_main->getLocalParameter("lights")) // See `LightReach`
        {
            lighting.push_back(In(lights));
        }
        if (m_has_sky)
        {
            lighting.push_back(In(sky));
            lighting.push_back(In(inverse_view));
        }
        for (ParameterPtr const& parameter : { colour, orm, view_normal, ground_normal, view_position })
        {
            lighting.push_back(In(parameter));
        }
        lighting.push_back(In(ps_program->resolveParameter(GpuProgramParameters::ACT_DERIVED_SCENE_COLOUR)));
        for (GpuProgramParameters::AutoConstantType type : {
            GpuProgramParameters::ACT_LIGHT_POSITION_VIEW_SPACE_ARRAY, GpuProgramParameters::ACT_LIGHT_DIFFUSE_COLOUR_POWER_SCALED_ARRAY,
            GpuProgramParameters::ACT_LIGHT_ATTENUATION_ARRAY, GpuProgramParameters::ACT_LIGHT_DIRECTION_VIEW_SPACE_ARRAY,
            GpuProgramParameters::ACT_SPOTLIGHT_PARAMS_ARRAY })
        {
            ps_program->resolveParameter(type, m_light_count); // The function finds them by name
        }
        lighting.push_back(Out(ps_main->resolveOutputParameter(Parameter::SPC_COLOR_DIFFUSE)));
        stage.callFunction("RoR_TerrainLighting", lighting);
        return true;
    }

    void updateGpuProgramsParams(Renderable* renderable, const Pass* pass, const AutoParamDataSource* source, const LightList* lights) override
    {
        if (m_has_ground_patches)
        {
            m_ground.Update(renderable);
        }
        if (m_compare_line) { m_compare_line->setGpuParameter(m_material->GetCompareLine()); }
        TerrainPtr const& terrain = App::GetGameContext()->GetTerrain();
        if (!m_has_sky || terrain == nullptr || terrain->getSkyXManager() == nullptr)
            return;

        SkyXManager* sky = terrain->getSkyXManager();
        sky->MarkWeatherTexturesUsed();
        m_snow->setGpuParameter(sky->GetLyingSnow());
        m_shelter_area->setGpuParameter(sky->GetRainShelter().GetArea());
        m_tracks_area->setGpuParameter(sky->GetSnowTracks().GetArea());
        m_ground_water->setGpuParameter(sky->GetWaterForShaders());
        m_vs_snow_height->setGpuParameter(sky->GetSnowHeight());
        m_vs_shelter_area->setGpuParameter(sky->GetRainShelter().GetArea());
        m_vs_ground_water->setGpuParameter(sky->GetWaterForShaders());
        if (m_has_ground_patches)
        {
            m_vs_tracks_area->setGpuParameter(sky->GetSnowTracks().GetArea());
            const float num_cells = static_cast<float>(m_terrain->getSize() - 1);
            m_vs_grid->setGpuParameter(Vector4(num_cells, m_terrain->getWorldSize() / num_cells, 0.f, 0.f));
        }
    }

    void UpdateLayerSizes()
    {
        const int num_layers = m_terrain->getLayerCount();
        for (size_t i = 0; i < m_uv_multipliers.size(); i++)
        {
            Vector4 multipliers = Vector4::ZERO;
            for (int channel = 0; channel < 4 && static_cast<int>(i) * 4 + channel < num_layers; channel++)
            {
                multipliers[channel] = m_terrain->getLayerUVMultiplier(static_cast<uint8>(i * 4 + channel));
            }
            m_uv_multipliers[i]->setGpuParameter(multipliers);
        }
        for (size_t i = 0; i < m_uv_multipliers_before.size(); i++)
        {
            std::vector<OTCLayer> const& layers = m_material->GetLayersBefore(m_terrain);
            Vector4 multipliers = Vector4::ZERO;
            for (size_t channel = 0; channel < 4 && i * 4 + channel < layers.size(); channel++)
            {
                multipliers[channel] = m_terrain->getWorldSize() / layers[i * 4 + channel].world_size;
            }
            m_uv_multipliers_before[i]->setGpuParameter(multipliers);
        }
    }

private:
    /// @return How far the snow lifts the picture of the ground there
    ParameterPtr AddSnowHeight(Program* vs_program, ParameterPtr const& position, int shelter_unit)
    {
        Function* vs_main = vs_program->getMain();
        ParameterPtr height = vs_main->resolveOutputParameter(Parameter::SPC_CUSTOM_CONTENT_BEGIN, GCT_FLOAT1);
        m_vs_snow_height = vs_program->resolveParameter(GCT_FLOAT1, "snowHeight");
        m_vs_shelter_area = vs_program->resolveParameter(GCT_FLOAT4, "shelterArea");
        m_vs_ground_water = vs_program->resolveParameter(GCT_FLOAT4, "groundWater");
        const float spacing = Math::Clamp(2.f * m_terrain->getWorldSize() / (m_terrain->getSize() - 1), 2.f, 10.f); // Of the second level of detail
        vs_program->addDependency("RoRLib_SnowHeight");
        std::vector<Operand> arguments = {
            In(vs_program->resolveParameter(GpuProgramParameters::ACT_WORLD_MATRIX)),
            In(vs_program->resolveParameter(GpuProgramParameters::ACT_VIEWPROJ_MATRIX)),
            In(vs_program->resolveParameter(GpuProgramParameters::ACT_CAMERA_POSITION)), In(position), In(m_vs_ground_water), In(m_vs_snow_height),
            In(vs_program->resolveParameter(GCT_SAMPLER2D, "rainShelter", shelter_unit)), In(m_vs_shelter_area),
            In(vs_program->resolveParameter(GCT_SAMPLER2D, "globalNormal", m_first_unit)),
            In(vs_main->resolveOutputParameter(Parameter::SPC_TEXTURE_COORDINATE0, GCT_FLOAT2)), In(spacing) };
        if (m_has_ground_patches)
        {
            m_vs_grid = vs_program->resolveParameter(GCT_FLOAT4, "terrainGrid");
            m_vs_tracks_area = vs_program->resolveParameter(GCT_FLOAT4, "tracksArea");
            for (ParameterPtr const& parameter : std::initializer_list<ParameterPtr>{ m_ground.vs_is_patch, m_ground.vs_area, m_ground.vs_bounds,
                m_ground.vs_delta, m_vs_grid, vs_program->resolveParameter(GCT_SAMPLER2D, "snowTracks", shelter_unit + 1), m_vs_tracks_area })
            {
                arguments.push_back(In(parameter));
            }
        }
        arguments.push_back(InOut(vs_main->resolveOutputParameter(Parameter::SPC_POSITION_PROJECTIVE_SPACE)));
        arguments.push_back(Out(height));
        vs_main->getStage(FFP_VS_LIGHTING).callFunction("RoR_SnowHeight", arguments);
        return height;
    }

    const Ogre::Terrain*             m_terrain = nullptr;
    TerrainPbrMaterial const*        m_material = nullptr;
    int                              m_light_count = 0;
    int                              m_first_unit = 0;
    bool                             m_has_sky = false;
    bool                             m_has_ground_patches = false;
    GroundPatches::ShaderInputs      m_ground;
    UniformParameterPtr              m_snow;
    UniformParameterPtr              m_shelter_area; //!< See `RainShelter::GetArea()`
    UniformParameterPtr              m_tracks_area; //!< See `SnowTracks::GetArea()`
    UniformParameterPtr              m_ground_water; //!< See `SkyXManager::GetWaterForShaders()`
    UniformParameterPtr              m_vs_snow_height, m_vs_shelter_area, m_vs_ground_water; //!< For the vertex shader
    UniformParameterPtr              m_vs_grid, m_vs_tracks_area; //!< The same, see RoRLib_SnowHeight.glsl
    std::vector<UniformParameterPtr> m_uv_multipliers; //!< Repetitions per terrain page, 4 layers each
    std::vector<UniformParameterPtr> m_uv_multipliers_before; //!< Only for a comparison
    UniformParameterPtr              m_compare_line; //!< Same here
};

class TerrainPbrSurfaceFactory: public SubRenderStateFactory
{
public:
    const String& getType() const override { static const String type = SURFACE_TYPE; return type; }
protected:
    SubRenderState* createInstanceImpl() override { return OGRE_NEW TerrainPbrSurface(); }
};

// ----------------------------------------------------------------------------

static const int MAX_SHADOW_MAPS = 4; // See `RTSSManager::SetupRTSS()`

static int CountTextures(int num_layers)
{
    return 1 + (num_layers + 2) / 4 + TerrainPbrMaterial::TEXTURE_KIND_COUNT + 3 + MAX_SHADOW_MAPS; // Normal map of the terrain, blend maps for 4 layers each, sky, rain shelter, snow tracks
}

static int FindMaxLayers(int num_other_textures)
{
    int num_layers = 1;
    while (CountTextures(num_layers + 1) + num_other_textures <= OGRE_MAX_TEXTURE_LAYERS) { num_layers++; }
    return num_layers;
}

TerrainPbrMaterial::TerrainPbrMaterial(OTCDocument const& spec, std::string const& resource_group)
{
    try
    {
        this->Configure(spec, resource_group, {});
    }
    catch (std::exception const& e) // Also OGRE's
    {
        LOG(fmt::format("[RoR|Terrain] Physically based ground not possible, using the usual material: {}", e.what()));
        m_is_enabled = true;
        m_has_failed = true;
        this->setLightmapEnabled(false);
        this->setCompositeMapEnabled(false);
    }
}

void TerrainPbrMaterial::Configure(OTCDocument const& spec, std::string const& resource_group, Comparison const& before)
{
    std::vector<LayerTextures> layers;
    if (spec.pbr_enabled)
    {
        if (!Root::getSingleton().getRenderSystem()->getCapabilities()->hasCapability(RSC_TEXTURE_2D_ARRAY))
        {
            throw std::runtime_error("the render system has no texture arrays");
        }

        // Maps of the terrain editor use the ground textures of the game
        App::GetContentManager()->AddResourcePack(ContentManager::ResourcePack::TERRAIN_EDITOR);

        for (OTCPage const& page : spec.pages)
        {
            if (CountTextures(page.num_layers) > OGRE_MAX_TEXTURE_LAYERS)
            {
                throw std::runtime_error(fmt::format("{} layers are too many", page.num_layers));
            }
            for (OTCLayer const& layer : page.layers) { AddLayerTextures(layers, layer); }
        }
        if (layers.empty())
        {
            throw std::runtime_error("the terrain has no layers");
        }
        for (auto const& page : before)
        {
            for (OTCLayer const& layer : page.second) { AddLayerTextures(layers, layer); }
        }
    }
    if (!(layers == m_layers)) { this->SetLayers(layers, resource_group); }

    m_is_enabled = spec.pbr_enabled;
    m_has_failed = false;
    m_before = before;
    this->setCompositeMapEnabled(!m_is_enabled);
    this->setLightmapEnabled(spec.lightmap_enabled && !m_is_enabled);
    if (m_is_enabled) { LOG(fmt::format("[RoR|Terrain] Physically based ground with {} textures of each kind", m_layers.size())); }
}

bool TerrainPbrMaterial::AddLayerTextures(std::vector<LayerTextures>& layers, OTCLayer const& layer)
{
    const LayerTextures textures = { { layer.diffusespecular_filename, layer.normalheight_filename, layer.orm_filename } };
    if (textures.files[COLOUR].empty())
    {
        throw std::runtime_error("a layer has no colour texture");
    }
    const bool is_known = std::any_of(layers.begin(), layers.end(),
        [&textures](LayerTextures const& other) { return other.files[COLOUR] == textures.files[COLOUR]; });
    if (!is_known) { layers.push_back(textures); }
    return !is_known;
}

void TerrainPbrMaterial::AddTextures(OTCLayer const& layer, std::string const& resource_group)
{
    std::vector<LayerTextures> layers = m_layers;
    if (AddLayerTextures(layers, layer)) { this->SetLayers(layers, resource_group); }
}

TerrainPbrMaterial::TextureArrays TerrainPbrMaterial::LoadArrays(std::vector<LayerTextures> const& layers, std::string const& resource_group)
{
    TextureArrays arrays;
    if (layers.empty())
        return arrays;

    try
    {
        for (int kind = 0; kind < TEXTURE_KIND_COUNT; kind++) { arrays[kind] = LoadArray(layers, static_cast<TextureKind>(kind), resource_group); }
    }
    catch (...)
    {
        RemoveArrays(arrays);
        throw;
    }
    return arrays;
}

void TerrainPbrMaterial::RemoveArrays(TextureArrays& arrays)
{
    for (TexturePtr& texture : arrays)
    {
        if (texture && TextureManager::getSingletonPtr()) { TextureManager::getSingleton().remove(texture); }
        texture.reset();
    }
}

void TerrainPbrMaterial::SetLayers(std::vector<LayerTextures> const& layers, std::string const& resource_group)
{
    TextureArrays arrays = LoadArrays(layers, resource_group); // Else keep what works
    RemoveArrays(m_arrays);
    m_arrays = arrays;
    m_layers = layers;
}

TerrainPbrMaterial::~TerrainPbrMaterial()
{
    RemoveArrays(m_arrays);
}

/// The terrain's own textures come first, the others are part of the game
static std::string FindGroupOfTexture(std::string const& file, std::string const& terrain_group)
{
    ResourceGroupManager& groups = ResourceGroupManager::getSingleton();
    return groups.resourceExists(terrain_group, file) ? terrain_group : groups.findGroupContainingResource(file);
}

static void LoadGroundImage(Image& image, std::string const& file, std::string const& terrain_group)
{
    String base_name, extension;
    StringUtil::splitBaseFilename(file, base_name, extension);
    const DataStreamPtr stream = ResourceGroupManager::getSingleton().openResource(file, FindGroupOfTexture(file, terrain_group));
    image.load(CompleteDxtTexture(stream, MIP_UNLIMITED), extension);
}

/// For a layer which doesn't have this texture
static void MakePlainImage(Image& image, TerrainPbrMaterial::TextureKind kind)
{
    static const ColourValue LEVEL(0.5f, 0.5f, 1.f), ROUGH(1.f, 0.9f, 0.f);

    image.create(PF_BYTE_RGBA, 4, 4);
    image.setTo(kind == TerrainPbrMaterial::NORMAL ? LEVEL : ROUGH);
}

/// All textures of an array need the same size and format. Those of the game have them; the others are converted.
static void MatchGroundImages(std::vector<Image>& images, std::vector<std::string> const& files, TerrainPbrMaterial::TextureKind kind)
{
    static const uint32 MAX_SIZE = 4096;

    auto is_same = [](Image const& a, Image const& b)
    {
        return a.getFormat() == b.getFormat() && a.getWidth() == b.getWidth() && a.getHeight() == b.getHeight() && a.getNumMipmaps() == b.getNumMipmaps();
    };
    const bool is_any_compressed = std::any_of(images.begin(), images.end(), [](Image const& image) { return PixelUtil::isCompressed(image.getFormat()); });
    if (is_any_compressed && std::all_of(images.begin(), images.end(), [&](Image const& image) { return is_same(image, images[0]); }))
        return;

    uint32 width = 4, height = 4;
    for (Image const& image : images)
    {
        width = std::max(width, image.getWidth());
        height = std::max(height, image.getHeight());
    }
    if (!is_any_compressed)
    {
        for (Image& image : images)
        {
            if (image.getWidth() != width || image.getHeight() != height) { image.resize(static_cast<ushort>(width), static_cast<ushort>(height)); }
        }
        return;
    }

    width = std::min(Bitwise::firstPO2From(width), MAX_SIZE);
    height = std::min(Bitwise::firstPO2From(height), MAX_SIZE);
    const PixelFormat format = (kind == TerrainPbrMaterial::NORMAL) ? PF_BC5_UNORM : PF_DXT1;
    const uint32 num_mipmaps = Bitwise::mostSignificantBitSet(std::min(width, height)) - 2; // Like `CompressPicture()`
    for (size_t i = 0; i < images.size(); i++)
    {
        Image const& image = images[i];
        if (image.getFormat() == format && image.getWidth() == width && image.getHeight() == height && image.getNumMipmaps() >= num_mipmaps)
            continue;

        Image converted;
        if (!CompressPicture(image, width, height, format, converted))
        {
            throw std::runtime_error(fmt::format("the format of '{}' doesn't fit to the other textures", files[i]));
        }
        images[i] = converted;
    }
}

Ogre::TexturePtr TerrainPbrMaterial::LoadArray(std::vector<LayerTextures> const& layers, TextureKind kind, std::string const& resource_group)
{
    std::vector<Image> images(layers.size());
    std::vector<std::string> files;
    for (size_t i = 0; i < layers.size(); i++)
    {
        files.push_back(layers[i].files[kind]);
        if (files[i].empty())
        {
            MakePlainImage(images[i], kind);
            continue;
        }
        try
        {
            LoadGroundImage(images[i], files[i], resource_group);
        }
        catch (Ogre::Exception const& e)
        {
            const bool is_simple = layers[i].files[OCCLUSION_ROUGHNESS_METAL].empty();
            if (kind != NORMAL || !is_simple)
                throw;
            LOG(fmt::format("[RoR|Terrain] Ground without relief, '{}' not loaded: {}", files[i], e.getDescription()));
            MakePlainImage(images[i], kind);
        }
    }
    MatchGroundImages(images, files, kind);

    // Compressed textures bring their mipmaps along, see `LoadGroundImage()`
    Image const& first = images[0];
    const bool is_compressed = PixelUtil::isCompressed(first.getFormat());
    uint32 num_mipmaps = 0;
    if (is_compressed)
    {
        num_mipmaps = std::min_element(images.begin(), images.end(), [](Image const& a, Image const& b) { return a.getNumMipmaps() < b.getNumMipmaps(); })->getNumMipmaps();
    }
    static int counter = 0;
    TexturePtr array = TextureManager::getSingleton().createManual(
        fmt::format("RoR/TerrainPbr/{}", counter++), RGN_DEFAULT, TEX_TYPE_2D_ARRAY,
        first.getWidth(), first.getHeight(), static_cast<uint>(images.size()),
        is_compressed ? static_cast<int>(num_mipmaps) : static_cast<int>(MIP_UNLIMITED),
        is_compressed ? first.getFormat() : PF_BYTE_RGBA,
        is_compressed ? TU_STATIC_WRITE_ONLY : (TU_STATIC_WRITE_ONLY | TU_AUTOMIPMAP));

    num_mipmaps = std::min(array->getNumMipmaps(), num_mipmaps);
    for (uint32 mipmap = 0; mipmap <= num_mipmaps; mipmap++)
    {
        HardwarePixelBufferSharedPtr const& buffer = array->getBuffer(0, mipmap);
        for (uint32 i = 0; i < images.size(); i++)
        {
            buffer->blitFromMemory(images[i].getPixelBox(0, mipmap), Box(0, 0, i, buffer->getWidth(), buffer->getHeight(), i + 1));
        }
    }
    return array;
}

int TerrainPbrMaterial::GetSlice(std::string const& colour_texture) const
{
    for (size_t i = 0; i < m_layers.size(); i++)
    {
        if (m_layers[i].files[COLOUR] == colour_texture) { return static_cast<int>(i); }
    }
    return 0;
}

Ogre::uint8 TerrainPbrMaterial::getMaxLayers(const Ogre::Terrain* terrain) const
{
    return m_is_enabled ? static_cast<Ogre::uint8>(FindMaxLayers(0)) : TerrainMaterialGeneratorA::getMaxLayers(terrain);
}

int TerrainPbrMaterial::GetMaxEditedLayers()
{
    return FindMaxLayers(1); // See `GroundPatches::ShaderInputs::AddTexture()`
}

void TerrainPbrMaterial::requestOptions(Ogre::Terrain* terrain)
{
    TerrainMaterialGeneratorA::requestOptions(terrain);
    if (!m_is_enabled)
        return;

    terrain->_setCompositeMapRequired(false);
    terrain->_setLightMapRequired(false);
}

void RoR::KeepGroundBehindObjects(Ogre::Material& material)
{
    for (Technique* technique : material.getTechniques())
    {
        for (Pass* pass : technique->getPasses())
        {
            pass->setDepthBias(pass->getDepthBiasConstant() - 1.f, pass->getDepthBiasSlopeScale() - 2.f);
        }
    }
}

Ogre::MaterialPtr TerrainPbrMaterial::generateForCompositeMap(const Ogre::Terrain* terrain)
{
    return m_is_enabled ? MaterialPtr() : TerrainMaterialGeneratorA::generateForCompositeMap(terrain);
}

void TerrainPbrMaterial::updateParamsForCompositeMap(const Ogre::MaterialPtr& material, const Ogre::Terrain* terrain)
{
    if (!m_is_enabled) { TerrainMaterialGeneratorA::updateParamsForCompositeMap(material, terrain); }
}

Ogre::MaterialPtr TerrainPbrMaterial::GenerateUsualMaterial(const Ogre::Terrain* terrain)
{
    // OGRE only looks for the textures in the resource group of the terrain
    String const& group = terrain->_getDerivedResourceGroup();
    for (uint8 layer = 0; layer < terrain->getLayerCount(); layer++)
    {
        String const& file = terrain->getLayerTextureName(layer, 0);
        if (file.empty() || TextureManager::getSingleton().resourceExists(file, group)
            || ResourceGroupManager::getSingleton().resourceExists(group, file))
        {
            continue;
        }
        try
        {
            Image image;
            LoadGroundImage(image, file, group);
            TextureManager::getSingleton().loadImage(file, group, image);
        }
        catch (std::exception const& e) // Also OGRE's
        {
            LOG(fmt::format("[RoR|Terrain] Ground texture '{}' not loaded: {}", file, e.what()));
        }
    }

    MaterialPtr material = TerrainMaterialGeneratorA::generate(terrain);
    if (material)
    {
        material->setSpecular(ColourValue::Black); // The colour textures have no gloss in the alpha channel
        KeepGroundBehindObjects(*material);
    }
    return material;
}

Ogre::MaterialPtr TerrainPbrMaterial::generate(const Ogre::Terrain* terrain)
{
    if (!m_is_enabled)
    {
        MaterialPtr material = TerrainMaterialGeneratorA::generate(terrain);
        if (material) { KeepGroundBehindObjects(*material); }
        return material;
    }
    if (m_has_failed)
        return this->GenerateUsualMaterial(terrain);

    ShaderGenerator& shader_generator = ShaderGenerator::getSingleton();
    static SubRenderStateFactory* factory = new TerrainPbrSurfaceFactory();
    if (!shader_generator.getSubRenderStateFactory(SURFACE_TYPE)) // The shader generator might have been created again
    {
        shader_generator.addSubRenderStateFactory(factory);
    }

    MaterialPtr material = terrain->_getMaterial();
    if (!material) { material = MaterialManager::getSingleton().getByName(terrain->getMaterialName()); }
    if (!material) { material = MaterialManager::getSingleton().create(terrain->getMaterialName(), terrain->_getDerivedResourceGroup()); }
    material->removeAllTechniques();
    material->setLodLevels({}); // The usual material has one for the distance

    PSSMShadowCameraSetup* pssm = static_cast<SM2Profile*>(this->getActiveProfile())->getReceiveDynamicShadowsPSSM();
    const bool has_shadows = pssm && this->getReceiveDynamicShadowsEnabled() && terrain->getSceneManager()->isShadowTechniqueTextureBased();
    material->setReceiveShadows(has_shadows);

    Pass* pass = material->createTechnique()->createPass();
    pass->getUserObjectBindings().setUserAny("Terrain", terrain); // Read by OGRE's stages, too
    pass->getUserObjectBindings().setUserAny(MATERIAL_KEY, static_cast<TerrainPbrMaterial const*>(this));

    TargetRenderStatePtr render_state = std::make_shared<TargetRenderState>();
    try
    {
        // The settings are made to the template of the base class
        RenderState const& settings = *this->getMainRenderState();
        render_state->setLightCount(settings.getLightCount());
        RenderState stages;
        stages.addTemplateSubRenderStates({ "TerrainTransform", SURFACE_TYPE, SRS_FOG });
        LightReach::AddShaderStage(&stages);
        if (has_shadows)
        {
            SubRenderState* shadows = shader_generator.createSubRenderState(SRS_SHADOW_MAPPING);
            shadows->copyFrom(*settings.getSubRenderState(SRS_SHADOW_MAPPING));
            PSSMShadowCameraSetup::SplitPointList const& splits = pssm->getSplitPoints();
            shadows->setParameter("split_points", std::vector<float>(splits.begin(), splits.end()));
            stages.addTemplateSubRenderState(shadows);
        }
        render_state->link(stages, pass, pass);
        render_state->acquirePrograms(pass);
        material->load();
        for (GpuProgramType type : { GPT_VERTEX_PROGRAM, GPT_FRAGMENT_PROGRAM })
        {
            GpuProgramPtr const& program = pass->getGpuProgram(type);
            if (!program || program->hasCompileError() || !program->isSupported())
            {
                throw std::runtime_error("the shader doesn't compile");
            }
        }
    }
    catch (std::exception const& e) // Also OGRE's
    {
        LOG(fmt::format("[RoR|Terrain] Physically based ground failed, using the usual material: {}", e.what()));
        m_has_failed = true;
        return this->GenerateUsualMaterial(terrain);
    }
    pass->getUserObjectBindings().setUserAny(TargetRenderState::UserKey, render_state);
    this->updateParams(material, terrain);
    KeepGroundBehindObjects(*material);
    return material;
}

void TerrainPbrMaterial::updateParams(const Ogre::MaterialPtr& material, const Ogre::Terrain* terrain)
{
    if (!m_is_enabled || m_has_failed)
    {
        TerrainMaterialGeneratorA::updateParams(material, terrain);
        return;
    }

    TargetRenderStatePtr render_state = any_cast<TargetRenderStatePtr>(
        material->getTechnique(0)->getPass(0)->getUserObjectBindings().getUserAny(TargetRenderState::UserKey));
    static_cast<TerrainPbrSurface*>(render_state->getSubRenderState(SURFACE_TYPE))->UpdateLayerSizes();
}
