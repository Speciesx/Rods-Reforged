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

#include "GroundPatches.h"

#include "ApproxMath.h"
#include "SkyXManager.h"
#include "SnowTracks.h"
#include "WetSurface.h"

#include <RTShaderSystem/OgreShaderFFPRenderState.h>
#include <RTShaderSystem/OgreShaderFunction.h>
#include <RTShaderSystem/OgreShaderProgram.h>
#include <RTShaderSystem/OgreShaderProgramSet.h>
#include <Terrain/OgreTerrain.h>
#include <Terrain/OgreTerrainQuadTreeNode.h>

#include <algorithm>
#include <cmath>
#include <limits>

using namespace Ogre;
using namespace Ogre::RTShader;
using namespace RoR;

static const char* STAGE_TYPE = "RoRGround";
static GroundPatches* g_ground_patches = nullptr; //!< Those of the current terrain, for the shader stages

static_assert(SnowTracks::TILE == GroundDeformation::TILE && SnowTracks::POINT == GroundDeformation::POINT, "Patches are for both");

static int64_t MakeKey(int x, int z)
{
    return (static_cast<int64_t>(x) << 32) ^ static_cast<uint32_t>(z);
}

// ----------------------------------------------------------------------------
// Shaders

bool GroundPatches::ShaderInputs::AddTexture(Pass* pass, int num_shadow_maps)
{
    if (g_ground_patches == nullptr || !g_ground_patches->IsEnabled())
        return false;
    if (pass->getNumTextureUnitStates() + 1 + num_shadow_maps > OGRE_MAX_TEXTURE_LAYERS)
    {
        LogManager::getSingleton().logMessage("[RoR|Terrain] No deep tracks in the ground, the material of the terrain has too many textures");
        g_ground_patches->m_has_failed = true;
        return false;
    }

    SamplerPtr repeating = TextureManager::getSingleton().createSampler();
    repeating->setAddressingMode(TAM_WRAP);
    repeating->setFiltering(TFO_BILINEAR);
    TextureUnitState* unit = pass->createTextureUnitState();
    unit->setTexture(g_ground_patches->m_texture);
    unit->setSampler(repeating);
    m_texture_unit = pass->getNumTextureUnitStates() - 1;
    return true;
}

void GroundPatches::ShaderInputs::AddToVertexShader(ProgramSet* program_set)
{
    Program* program = program_set->getCpuProgram(GPT_VERTEX_PROGRAM);
    Function* main = program->getMain();
    program->addDependency("RoRLib_Ground");
    vs_delta = main->resolveInputParameter(Parameter::SPC_TEXTURE_COORDINATE1, GCT_FLOAT2); // OGRE's terrain has it, too
    vs_delta->setHighP(true);
    vs_is_patch = program->resolveParameter(GpuProgramParameters::ACT_CUSTOM, static_cast<uint32>(PATCH_PARAMETER));
    vs_area = program->resolveParameter(GCT_FLOAT4, "groundArea");
    vs_bounds = program->resolveParameter(GCT_FLOAT4, "groundBounds");
    main->getStage(FFP_VS_LIGHTING).callFunction("RoR_GroundVertex", {
        In(program->resolveParameter(GpuProgramParameters::ACT_WORLD_MATRIX)),
        In(program->resolveParameter(GpuProgramParameters::ACT_VIEWPROJ_MATRIX)),
        In(vs_is_patch), In(vs_area), In(vs_bounds), In(main->resolveInputParameter(Parameter::SPC_POSITION_OBJECT_SPACE)), In(vs_delta),
        InOut(main->resolveOutputParameter(Parameter::SPC_POSITION_PROJECTIVE_SPACE)) });
}

void GroundPatches::ShaderInputs::AddToPixelShader(Program* program)
{
    program->addDependency("RoRLib_GroundSurface");
    ps_is_patch = program->resolveParameter(GpuProgramParameters::ACT_CUSTOM, static_cast<uint32>(PATCH_PARAMETER));
    ps_area = program->resolveParameter(GCT_FLOAT4, "groundArea");
    ps_bounds = program->resolveParameter(GCT_FLOAT4, "groundBounds");
    ps_texture = program->resolveParameter(GCT_SAMPLER2D, "groundDeformation", m_texture_unit);
}

void GroundPatches::ShaderInputs::Update(Renderable* renderable)
{
    if (renderable != nullptr && !renderable->hasCustomParameter(PATCH_PARAMETER)) // It would get that of the last patch
    {
        renderable->setCustomParameter(PATCH_PARAMETER, Vector4f(0.f, 0.f, 0.f, 0.f));
    }
    if (g_ground_patches != nullptr)
    {
        vs_area->setGpuParameter(g_ground_patches->m_area);
        ps_area->setGpuParameter(g_ground_patches->m_area);
        vs_bounds->setGpuParameter(g_ground_patches->m_bounds);
        ps_bounds->setGpuParameter(g_ground_patches->m_bounds);
    }
}

namespace {

/// Between the layers of OGRE's terrain and their lighting. `TerrainPbrMaterial` does it by itself.
class GroundStage: public SubRenderState
{
public:
    const String& getType() const override { static const String type = STAGE_TYPE; return type; }
    int getExecutionOrder() const override { return FFP_LIGHTING + 20; } // Uses what the other stages need, too
    void copyFrom(const SubRenderState& rhs) override {}

    bool preAddToRenderState(const RenderState* render_state, Pass* src_pass, Pass* dst_pass) override
    {
        const Ogre::Terrain* terrain = any_cast<const Ogre::Terrain*>(src_pass->getUserObjectBindings().getUserAny("Terrain"));
        SceneManager* scene_manager = terrain->getSceneManager();
        const int num_shadow_maps = scene_manager->isShadowTechniqueTextureBased()
            ? static_cast<int>(scene_manager->getShadowTextureConfigList().size()) : 0;
        return m_inputs.AddTexture(dst_pass, num_shadow_maps);
    }

    bool createCpuSubPrograms(ProgramSet* program_set) override
    {
        Program* vs_program = program_set->getCpuProgram(GPT_VERTEX_PROGRAM);
        Program* ps_program = program_set->getCpuProgram(GPT_FRAGMENT_PROGRAM);
        Function* vs_main = vs_program->getMain();
        Function* ps_main = ps_program->getMain();
        m_inputs.AddToVertexShader(program_set);
        m_inputs.AddToPixelShader(ps_program);

        ParameterPtr vs_view_position = vs_main->getOutputParameter(Parameter::SPC_POSITION_VIEW_SPACE);
        if (!vs_view_position)
        {
            vs_view_position = vs_main->resolveOutputParameter(Parameter::SPC_POSITION_VIEW_SPACE);
            vs_program->addDependency("FFPLib_Transform");
            vs_main->getStage(FFP_VS_LIGHTING).callFunction("FFP_Transform",
                vs_program->resolveParameter(GpuProgramParameters::ACT_WORLDVIEW_MATRIX),
                vs_main->resolveInputParameter(Parameter::SPC_POSITION_OBJECT_SPACE), vs_view_position);
        }
        ps_main->getStage(FFP_PS_COLOUR_BEGIN).callFunction("RoR_GroundSurface", {
            In(m_inputs.ps_is_patch), In(m_inputs.ps_area), In(m_inputs.ps_bounds), In(m_inputs.ps_texture),
            In(ps_program->resolveParameter(GpuProgramParameters::ACT_INVERSE_VIEW_MATRIX)),
            In(ps_main->resolveInputParameter(vs_view_position)),
            InOut(ps_main->resolveLocalParameter(Parameter::SPC_NORMAL_VIEW_SPACE)),
            InOut(ps_main->resolveLocalParameter(GCT_FLOAT4, "diffuseSpec")) }); // See OGRE's `TerrainSurface`
        return true;
    }

    void updateGpuProgramsParams(Renderable* renderable, const Pass* pass, const AutoParamDataSource* source, const LightList* lights) override
    {
        m_inputs.Update(renderable);
    }

private:
    GroundPatches::ShaderInputs m_inputs;
};

class GroundStageFactory: public SubRenderStateFactory
{
public:
    const String& getType() const override { static const String type = STAGE_TYPE; return type; }
protected:
    SubRenderState* createInstanceImpl() override { return OGRE_NEW GroundStage(); }
};

} // namespace

void GroundPatches::AddShaderStage(RenderState* render_state)
{
    if (!IsSupported())
        return;

    ShaderGenerator& shader_generator = ShaderGenerator::getSingleton();
    if (!shader_generator.getSubRenderStateFactory(STAGE_TYPE))
    {
        shader_generator.addSubRenderStateFactory(new GroundStageFactory());
    }
    render_state->addTemplateSubRenderState(shader_generator.createSubRenderState(STAGE_TYPE));
}

// ----------------------------------------------------------------------------
// Patches

/// One tile. Positions are those of the map, how much the ground is moved is in the second buffer.
class GroundPatches::Patch: public SimpleRenderable
{
public:
    static constexpr int NUM_POINTS = TILE + 1; //!< Per side

    Patch(int x_, int z_, Ogre::Terrain* terrain): x(x_), z(z_)
    {
        const float MAX_CHANGE = 1.5f; // Meters
        VertexData* vertices = new VertexData();
        vertices->vertexCount = NUM_POINTS * NUM_POINTS;
        size_t offset = 0;
        offset += vertices->vertexDeclaration->addElement(0, offset, VET_FLOAT3, VES_POSITION).getSize();
        offset += vertices->vertexDeclaration->addElement(0, offset, VET_FLOAT2, VES_TEXTURE_COORDINATES, 0).getSize();
        vertices->vertexDeclaration->addElement(1, 0, VET_FLOAT2, VES_TEXTURE_COORDINATES, 1);
        shape_buffer = HardwareBufferManager::getSingleton().createVertexBuffer(offset, vertices->vertexCount, HBU_GPU_ONLY);
        depth_buffer = HardwareBufferManager::getSingleton().createVertexBuffer(2 * sizeof(float), vertices->vertexCount, HBU_CPU_TO_GPU);
        vertices->vertexBufferBinding->setBinding(0, shape_buffer);
        vertices->vertexBufferBinding->setBinding(1, depth_buffer);
        mRenderOp.vertexData = vertices;
        mRenderOp.indexData = new IndexData();
        mRenderOp.indexData->indexBuffer = HardwareBufferManager::getSingleton().createIndexBuffer(HardwareIndexBuffer::IT_16BIT,
            TILE * TILE * 6, HBU_CPU_TO_GPU);
        mRenderOp.operationType = RenderOperation::OT_TRIANGLE_LIST;
        mRenderOp.useIndexes = true;

        this->setCustomParameter(PATCH_PARAMETER, Vector4f(1.f, 0.f, 0.f, 0.f));
        this->setCustomParameter(Ogre::Terrain::LOD_MORPH_CUSTOM_PARAM, Vector4f(0.f, -1.0e8f, 0.f, 0.f)); // Never
        this->setCastShadows(false);
        this->setQueryFlags(0);
        this->setRenderQueueGroup(terrain->getRenderQueueGroup());
        this->setVisibilityFlags(terrain->getVisibilityFlags());
        this->setMaterial(terrain->getMaterial());
        max_change = MAX_CHANGE;

        node = terrain->getSceneManager()->getRootSceneNode()->createChildSceneNode(
            Vector3(x * GroundDeformation::TILE_SIZE, terrain->getPosition().y, z * GroundDeformation::TILE_SIZE));
        node->attachObject(this);
    }

    ~Patch() override
    {
        node->getCreator()->destroySceneNode(node);
        delete mRenderOp.vertexData;
        delete mRenderOp.indexData;
    }

    void SetBounds(float min_height, float max_height)
    {
        this->setBoundingBox(AxisAlignedBox(0.f, min_height - max_change, 0.f,
            GroundDeformation::TILE_SIZE + GroundDeformation::POINT, max_height + max_change, GroundDeformation::TILE_SIZE + GroundDeformation::POINT));
        node->needUpdate();
    }

    void SetIndices(std::vector<uint16_t> const& indices)
    {
        mRenderOp.indexData->indexCount = indices.size();
        this->setVisible(!indices.empty());
        if (!indices.empty())
        {
            mRenderOp.indexData->indexBuffer->writeData(0, indices.size() * sizeof(uint16_t), indices.data(), true);
        }
    }

    Real getSquaredViewDepth(const Camera* camera) const override
    {
        return (this->getWorldBoundingBox().getCenter() - camera->getDerivedPosition()).squaredLength();
    }
    Real getBoundingRadius() const override { return mBox.getHalfSize().length(); }

    const int                x, z;
    HardwareVertexBufferPtr  shape_buffer;
    HardwareVertexBufferPtr  depth_buffer;
    std::vector<float>       slopes;            //!< Both directions packed in one number, see RoR_UnpackSlope()
    unsigned                 versions[8] = {};  //!< Of the tiles below: its own and the next ones, for the last points. Then snow
    int                      level = -1;        //!< Of detail
    SceneNode*               node = nullptr;
    float                    max_change = 0.f;
};

bool GroundPatches::IsSupported()
{
    return WetSurface::IsSupported();
}

GroundPatches::GroundPatches():
    m_slots(SLOTS * SLOTS),
    m_pixels(TILE * TILE * 2)
{
    g_ground_patches = this;
    m_area.z = 1.f / (SLOTS * GroundDeformation::TILE_SIZE);
    m_texture = TextureManager::getSingleton().createManual("RoR/GroundDeformation", RGN_DEFAULT, TEX_TYPE_2D,
        SLOTS * TILE, SLOTS * TILE, 0, PF_SHORT_GR, TU_STATIC_WRITE_ONLY);
    std::vector<uint16_t> empty(static_cast<size_t>(SLOTS * TILE) * (SLOTS * TILE) * 2);
    for (size_t i = 0; i < empty.size(); i += 2)
    {
        empty[i] = 32768;
    }
    m_texture->getBuffer()->blitFromMemory(PixelBox(SLOTS * TILE, SLOTS * TILE, 1, PF_SHORT_GR, empty.data()));
}

GroundPatches::~GroundPatches()
{
    m_patches.clear();
    TextureManager::getSingleton().remove(m_texture);
    g_ground_patches = nullptr;
}

void GroundPatches::SetTerrain(Ogre::Terrain* page, GroundDeformation const* deformation)
{
    m_terrain = page;
    m_deformation = deformation;

    // Whole tiles, and there must be ground of the map below all points
    const Vector2 min = deformation->GetMin() / GroundDeformation::TILE_SIZE;
    const Vector2 max = deformation->GetMax() / GroundDeformation::TILE_SIZE;
    m_bounds = Vector4(std::ceil(min.x), std::ceil(min.y), std::floor(max.x) - 1.f, std::floor(max.y) - 1.f) * GroundDeformation::TILE_SIZE;
    this->CreateSquares();
    m_leaves.clear();
    this->FindLeaves(page->getQuadTree());
}

void GroundPatches::CreateSquares()
{
    const int POINTS = Patch::NUM_POINTS;
    for (int level = 0; level < LEVELS; level++)
    {
        // The points along the edges are always used, or there would be gaps between patches of different levels
        const int step = 1 << level;
        m_squares[level].clear();
        for (int z = 0; z < TILE; z += step)
        {
            for (int x = 0; x < TILE; x += step)
            {
                m_squares[level].emplace_back();
                std::vector<uint16_t>& indices = m_squares[level].back();
                const bool is_at_edge = x == 0 || z == 0 || x + step == TILE || z + step == TILE;
                if (step == 1 || !is_at_edge)
                {
                    const uint16_t a = static_cast<uint16_t>(z * POINTS + x);
                    const uint16_t b = static_cast<uint16_t>(a + step);
                    const uint16_t c = static_cast<uint16_t>(a + step * POINTS);
                    const uint16_t d = static_cast<uint16_t>(c + step);
                    indices.insert(indices.end(), { a, c, b, b, c, d });
                    continue;
                }
                std::vector<uint16_t> border; // Around the square
                for (int i = 0; i < step; i += (z == 0) ? 1 : step) { border.push_back(static_cast<uint16_t>(z * POINTS + x + i)); }
                for (int i = 0; i < step; i += (x + step == TILE) ? 1 : step) { border.push_back(static_cast<uint16_t>((z + i) * POINTS + x + step)); }
                for (int i = step; i > 0; i -= (z + step == TILE) ? 1 : step) { border.push_back(static_cast<uint16_t>((z + step) * POINTS + x + i)); }
                for (int i = step; i > 0; i -= (x == 0) ? 1 : step) { border.push_back(static_cast<uint16_t>((z + i) * POINTS + x)); }
                const uint16_t centre = static_cast<uint16_t>((z + step / 2) * POINTS + x + step / 2);
                for (size_t i = 0; i < border.size(); i++)
                {
                    indices.insert(indices.end(), { centre, border[(i + 1) % border.size()], border[i] });
                }
            }
        }
    }
}

void GroundPatches::FindLeaves(TerrainQuadTreeNode* node)
{
    if (node->isLeaf())
    {
        m_leaves.push_back(node);
        return;
    }
    for (unsigned short i = 0; i < 4; i++)
    {
        this->FindLeaves(node->getChild(i));
    }
}

void GroundPatches::KeepDetailOfTerrain()
{
    // A coarse terrain is higher or lower than the patches, one could look through between them. OGRE derives the distance for
    // each level from how much of the shape gets lost.
    const float NEVER_COARSE = 1.0e6f;

    for (TerrainQuadTreeNode* leaf : m_leaves)
    {
        const Vector3 centre = leaf->getLocalCentre() + m_terrain->getPosition();
        const float half_size = 0.5f * (m_terrain->getMaxBatchSize() - 1) * m_terrain->getWorldSize() / (m_terrain->getSize() - 1);
        const bool has_patch = std::any_of(m_patches.begin(), m_patches.end(), [&centre, half_size](auto const& entry)
            {
                const float reach = half_size + 0.5f * GroundDeformation::TILE_SIZE + GroundDeformation::POINT;
                return std::abs((entry.second->x + 0.5f) * GroundDeformation::TILE_SIZE - centre.x) < reach
                    && std::abs((entry.second->z + 0.5f) * GroundDeformation::TILE_SIZE - centre.z) < reach;
            });
        TerrainQuadTreeNode::LodLevel* finest = const_cast<TerrainQuadTreeNode::LodLevel*>(leaf->getLodLevel(0));
        const float lost_shape = has_patch ? NEVER_COARSE : finest->calcMaxHeightDelta;
        if (finest->maxHeightDelta != lost_shape)
        {
            finest->maxHeightDelta = lost_shape;
            finest->lastCFactor = 0.f; // Calculate the distance again
        }
    }
}

void GroundPatches::FillShape(Patch& patch) const
{
    const float MAX_SLOPE = 8.f;
    const float SLOPE_STEPS = 256.f;

    const float cell = m_terrain->getWorldSize() / (m_terrain->getSize() - 1);
    const int num_cells = m_terrain->getSize() - 1;
    float* data = static_cast<float*>(patch.shape_buffer->lock(HardwareBuffer::HBL_DISCARD));
    patch.slopes.clear();
    float min_height = std::numeric_limits<float>::max();
    float max_height = std::numeric_limits<float>::lowest();
    for (int z = 0; z < Patch::NUM_POINTS; z++)
    {
        for (int x = 0; x < Patch::NUM_POINTS; x++)
        {
            const float local_x = (x + 0.5f) * GroundDeformation::POINT;
            const float local_z = (z + 0.5f) * GroundDeformation::POINT;

            // The triangles of the terrain, see TerrainGeometryManager::getHeightAtTerrainPosition()
            const float grid_x = (patch.x * GroundDeformation::TILE_SIZE + local_x - m_deformation->GetMin().x) / cell;
            const float grid_y = (m_deformation->GetMax().y - patch.z * GroundDeformation::TILE_SIZE - local_z) / cell;
            const int column = Math::Clamp(static_cast<int>(grid_x), 0, num_cells - 1);
            const int row = Math::Clamp(static_cast<int>(grid_y), 0, num_cells - 1);
            const float part_x = grid_x - column;
            const float part_y = grid_y - row;
            const float h0 = m_terrain->getHeightAtPoint(column, row);
            const float h1 = m_terrain->getHeightAtPoint(column + 1, row);
            const float h2 = m_terrain->getHeightAtPoint(column + 1, row + 1);
            const float h3 = m_terrain->getHeightAtPoint(column, row + 1);
            float height, along_x, along_y;
            if (row % 2 != 0)
            {
                const bool is_first = 1.f - part_y > part_x;
                along_x = is_first ? h1 - h0 : h2 - h3;
                along_y = is_first ? h3 - h0 : h2 - h1;
                height = is_first ? h0 + along_x * part_x + along_y * part_y : h2 - along_x * (1.f - part_x) - along_y * (1.f - part_y);
            }
            else
            {
                const bool is_first = part_y > part_x;
                along_x = is_first ? h2 - h3 : h1 - h0;
                along_y = is_first ? h3 - h0 : h2 - h1;
                height = h0 + along_x * part_x + along_y * part_y;
            }

            *data++ = local_x;
            *data++ = height;
            *data++ = local_z;
            *data++ = grid_x / num_cells;
            *data++ = 1.f - grid_y / num_cells;
            min_height = std::min(min_height, height);
            max_height = std::max(max_height, height);

            const float slope_x = Math::Clamp(along_x / cell, -MAX_SLOPE, MAX_SLOPE - 0.01f);
            const float slope_z = Math::Clamp(-along_y / cell, -MAX_SLOPE, MAX_SLOPE - 0.01f);
            patch.slopes.push_back(std::floor((slope_x + MAX_SLOPE) * SLOPE_STEPS + 0.5f) * 4096.f + std::floor((slope_z + MAX_SLOPE) * SLOPE_STEPS + 0.5f));
        }
    }
    patch.shape_buffer->unlock();
    patch.level = -1; // The slopes are in the other buffer, see FillDepths()
    patch.SetBounds(min_height, max_height);
}

void GroundPatches::FillDepths(Patch& patch, SkyXManager* sky, int level) const
{
    const uint8_t MIN_PRESSED = 2; // See RoR_TerrainSelect()

    GroundDeformation::Tile const* tiles[4];
    SnowTracks::Tile const* snow_tiles[4];
    bool is_changed = patch.level != level;
    for (int i = 0; i < 4; i++)
    {
        const int x = patch.x + (i & 1);
        const int z = patch.z + (i >> 1);
        tiles[i] = m_deformation->FindTile(x, z);
        snow_tiles[i] = (sky != nullptr) ? sky->GetSnowTracks().FindTile(x, z) : nullptr;
        const unsigned version = (tiles[i] != nullptr) ? tiles[i]->version : 0;
        const unsigned snow_version = (snow_tiles[i] != nullptr) ? snow_tiles[i]->version : 0;
        is_changed = is_changed || version != patch.versions[i] || snow_version != patch.versions[i + 4];
        patch.versions[i] = version;
        patch.versions[i + 4] = snow_version;
    }
    if (!is_changed)
        return;
    patch.level = level;

    // Which points there are tracks at, or next to them
    const int POINTS = Patch::NUM_POINTS;
    std::vector<uint8_t> is_moved(POINTS * POINTS, 0);
    float* data = static_cast<float*>(patch.depth_buffer->lock(HardwareBuffer::HBL_DISCARD));
    for (int z = 0; z < POINTS; z++)
    {
        for (int x = 0; x < POINTS; x++)
        {
            const int tile = (x == TILE ? 1 : 0) + (z == TILE ? 2 : 0);
            const int point = (z % TILE) * TILE + x % TILE;
            const int height = (tiles[tile] != nullptr) ? tiles[tile]->heights[point] : 0;
            *data++ = height / GroundDeformation::UNITS;
            *data++ = patch.slopes[z * POINTS + x];
            if (height != 0 || (snow_tiles[tile] != nullptr && snow_tiles[tile]->points[point] > MIN_PRESSED))
            {
                for (int near_z = std::max(z - 1, 0); near_z <= std::min(z + 1, TILE); near_z++)
                {
                    for (int near_x = std::max(x - 1, 0); near_x <= std::min(x + 1, TILE); near_x++)
                    {
                        is_moved[near_z * POINTS + near_x] = 1;
                    }
                }
            }
        }
    }
    patch.depth_buffer->unlock();

    const int step = 1 << level;
    std::vector<uint16_t> indices;
    for (size_t i = 0; i < m_squares[level].size(); i++)
    {
        const int first_x = static_cast<int>(i) % (TILE / step) * step;
        const int first_z = static_cast<int>(i) / (TILE / step) * step;
        bool is_needed = false;
        for (int z = first_z; z <= first_z + step && !is_needed; z++)
        {
            uint8_t const* row = &is_moved[z * POINTS + first_x];
            is_needed = std::any_of(row, row + step + 1, [](uint8_t moved) { return moved != 0; });
        }
        if (is_needed)
        {
            indices.insert(indices.end(), m_squares[level][i].begin(), m_squares[level][i].end());
        }
    }
    patch.SetIndices(indices);
}

bool GroundPatches::IsPatchNeeded(int x, int z, SkyXManager* sky) const
{
    for (int i = 0; i < 4; i++)
    {
        const int tile_x = x + (i & 1);
        const int tile_z = z + (i >> 1);
        if (m_deformation->FindTile(tile_x, tile_z) != nullptr || (sky != nullptr && sky->GetSnowTracks().FindTile(tile_x, tile_z) != nullptr))
            return true;
    }
    return false;
}

void GroundPatches::UpdateTexture(int centre_x, int centre_z)
{
    for (int z = centre_z - SLOTS / 2; z < centre_z + SLOTS / 2; z++)
    {
        for (int x = centre_x - SLOTS / 2; x < centre_x + SLOTS / 2; x++)
        {
            const int slot_x = x & (SLOTS - 1);
            const int slot_z = z & (SLOTS - 1);
            Slot& slot = m_slots[slot_z * SLOTS + slot_x];
            GroundDeformation::Tile const* tile = m_deformation->FindTile(x, z);
            const unsigned version = (tile != nullptr) ? tile->version : 0;
            const int64_t key = MakeKey(x, z);
            if (slot.version == version && (version == 0 || slot.key == key))
                continue;

            slot.version = version;
            slot.key = key;
            for (int i = 0; i < TILE * TILE; i++)
            {
                m_pixels[i * 2] = static_cast<uint16_t>(32768 + ((tile != nullptr) ? tile->heights[i] : 0));
                m_pixels[i * 2 + 1] = (tile != nullptr) ? static_cast<uint16_t>(tile->dirt[i] * 257) : 0;
            }
            m_texture->getBuffer()->blitFromMemory(PixelBox(TILE, TILE, 1, PF_SHORT_GR, m_pixels.data()),
                Box(slot_x * TILE, slot_z * TILE, (slot_x + 1) * TILE, (slot_z + 1) * TILE));
        }
    }
}

void GroundPatches::UpdatePatches(int centre_x, int centre_z, Vector3 const& camera_position, SkyXManager* sky)
{
    const float LEVEL_DISTANCE = 22.f; // Meters, twice as far for the next one

    if (m_are_heights_edited)
    {
        m_are_heights_edited = false;
        for (auto& entry : m_patches) { this->FillShape(*entry.second); }
    }

    // The terrain leaves out its pixels at once, so all patches have to be there at once
    const int first_x = std::max(centre_x - REACH, static_cast<int>(std::lround(m_bounds.x / GroundDeformation::TILE_SIZE)));
    const int first_z = std::max(centre_z - REACH, static_cast<int>(std::lround(m_bounds.y / GroundDeformation::TILE_SIZE)));
    const int last_x = std::min(centre_x + REACH, static_cast<int>(std::lround(m_bounds.z / GroundDeformation::TILE_SIZE)) - 1);
    const int last_z = std::min(centre_z + REACH, static_cast<int>(std::lround(m_bounds.w / GroundDeformation::TILE_SIZE)) - 1);
    for (auto itor = m_patches.begin(); itor != m_patches.end();)
    {
        Patch const& patch = *itor->second;
        const bool is_near = patch.x >= first_x && patch.x <= last_x && patch.z >= first_z && patch.z <= last_z;
        itor = (is_near && this->IsPatchNeeded(patch.x, patch.z, sky)) ? std::next(itor) : m_patches.erase(itor);
    }
    for (int z = first_z; z <= last_z; z++)
    {
        for (int x = first_x; x <= last_x; x++)
        {
            if (!this->IsPatchNeeded(x, z, sky))
                continue;
            std::unique_ptr<Patch>& patch = m_patches[MakeKey(x, z)];
            if (patch == nullptr)
            {
                patch.reset(new Patch(x, z, m_terrain));
                this->FillShape(*patch);
            }
            const float distance = patch->getWorldBoundingBox(true).distance(camera_position);
            this->FillDepths(*patch, sky, (distance < LEVEL_DISTANCE) ? 0 : (distance < 2.f * LEVEL_DISTANCE) ? 1 : 2);
            patch->setMaterial(m_terrain->getMaterial()); // May be a new one
        }
    }
    this->KeepDetailOfTerrain();
}

void GroundPatches::Update(Vector3 const& camera_position, SkyXManager* sky)
{
    if (!this->IsEnabled() || m_terrain == nullptr)
    {
        if (!m_patches.empty())
        {
            m_patches.clear();
            this->KeepDetailOfTerrain();
        }
        return;
    }
    if (!IsFiniteVector(camera_position))
        return;

    m_area.x = camera_position.x;
    m_area.y = camera_position.z;
    const int centre_x = static_cast<int>(std::floor(camera_position.x / GroundDeformation::TILE_SIZE + 0.5f));
    const int centre_z = static_cast<int>(std::floor(camera_position.z / GroundDeformation::TILE_SIZE + 0.5f));
    this->UpdateTexture(centre_x, centre_z);
    this->UpdatePatches(centre_x, centre_z, camera_position, (sky != nullptr && sky->GetLyingSnow() > 0.f) ? sky : nullptr);
}
