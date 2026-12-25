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

#include "InstancedPage.h"

#include "Application.h"
#include "BatchPage.h"
#include "PagedD3D11.h"
#include "PagedLighting.h"
#include "PagedShadows.h"
#include "RTSSManager.h"
#include "SceneWind.h"

#include <fmt/format.h>

#include <algorithm>
#include <cmath>
#include <numeric>
#include <tuple>

using namespace Ogre;
using namespace Forests;

static const unsigned short FIRST_INSTANCE_UV = 4; // See BatchPage_vp.glsl
static const int            INSTANCE_FLOATS = 16;

/// The trees which the current view sees
struct InstancedTrees::InstanceBuffer
{
    std::vector<float>             data;
    HardwareVertexBufferSharedPtr  buffer;

    size_t GetNumTrees() const { return data.size() / INSTANCE_FLOATS; }

    /// @param presence How much of the tree is there, 0 - 1
    void Add(Tree const& tree, Vector3 const& origin, float presence)
    {
        for (int i = 0; i < 3; i++)
        {
            data.insert(data.end(), { tree.rows[i][0], tree.rows[i][1], tree.rows[i][2], tree.rows[i][3] - static_cast<float>(origin[i]) });
        }
        data.insert(data.end(), { tree.colour.r, tree.colour.g, tree.colour.b, presence });
    }

    void Upload()
    {
        const size_t num_trees = this->GetNumTrees();
        if (num_trees == 0)
            return;
        if (buffer == nullptr || buffer->getNumVertices() < num_trees)
        {
            buffer = HardwareBufferManager::getSingleton().createVertexBuffer(
                INSTANCE_FLOATS * sizeof(float), num_trees + num_trees / 2, HBU_CPU_TO_GPU);
            buffer->setIsInstanceData(true);
            buffer->setInstanceDataStepRate(1);
        }
        buffer->writeData(0, data.size() * sizeof(float), data.data(), /*discardWholeBuffer=*/true);
    }
};

/// A piece of the mesh with one material, for all trees in a buffer
class InstancedTrees::Item: public Renderable
{
public:
    Item(InstancedTrees* trees, InstanceBuffer* instances, MaterialPtr const& material, VertexData* vertex_data, IndexData* index_data):
        m_trees(trees), m_instances(instances), m_material(material), m_vertex_data(vertex_data), m_index_data(index_data)
    {
        VertexDeclaration* declaration = vertex_data->vertexDeclaration;
        m_instance_source = 0;
        for (auto const& binding : vertex_data->vertexBufferBinding->getBindings())
        {
            m_instance_source = std::max<unsigned short>(m_instance_source, binding.first + 1);
        }
        for (unsigned short i = 0; i < INSTANCE_FLOATS / 4; i++)
        {
            declaration->addElement(m_instance_source, i * 4 * sizeof(float), VET_FLOAT4, VES_TEXTURE_COORDINATES, FIRST_INSTANCE_UV + i);
        }
    }

    const MaterialPtr& getMaterial() const override { return m_material; }
    void getWorldTransforms(Matrix4* transform) const override { *transform = Affine3(m_trees->m_origin, Quaternion::IDENTITY); }
    Real getSquaredViewDepth(const Camera*) const override { return 0.f; }
    const LightList& getLights() const override { return m_trees->m_lights; }
    bool getCastsShadows() const override { return true; }

    void getRenderOperation(RenderOperation& op) override
    {
        m_vertex_data->vertexBufferBinding->setBinding(m_instance_source, m_instances->buffer);
        op.operationType = RenderOperation::OT_TRIANGLE_LIST;
        op.srcRenderable = this;
        op.useIndexes = true;
        op.vertexData = m_vertex_data.get();
        op.indexData = m_index_data.get();
        op.numberOfInstances = m_instances->GetNumTrees();
    }

private:
    InstancedTrees*             m_trees;
    InstanceBuffer*             m_instances;
    MaterialPtr                 m_material;
    std::unique_ptr<VertexData> m_vertex_data;
    std::unique_ptr<IndexData>  m_index_data;
    unsigned short              m_instance_source;
};

/// A submesh
struct InstancedTrees::Part
{
    std::unique_ptr<Item> full;
    std::unique_ptr<Item> simple; //!< Only for shadows
};

struct InstancedTrees::Kind
{
    std::vector<Part> parts;
    InstanceBuffer    full_trees;
    InstanceBuffer    simple_trees; //!< Only for shadows
    Vector3           centre;       //!< Of the mesh
    float             radius = 0.f;
};

// ------------------------------------------------ Geometry -------------------------------------------------------------

static VertexData* GetVertexData(SubMesh* submesh)
{
    return submesh->useSharedVertices ? submesh->parent->sharedVertexData : submesh->vertexData;
}

/// Shares the buffers with the mesh, but only has what the shader reads
static VertexData* ShareVertexData(SubMesh* submesh)
{
    VertexData* vertex_data = GetVertexData(submesh)->clone(false);
    const VertexDeclaration::VertexElementList elements = vertex_data->vertexDeclaration->getElements();
    for (VertexElement const& element : elements)
    {
        const VertexElementSemantic semantic = element.getSemantic();
        const bool is_used = element.getIndex() == 0
            && (semantic == VES_POSITION || semantic == VES_NORMAL || semantic == VES_TEXTURE_COORDINATES || semantic == VES_DIFFUSE);
        if (!is_used)
        {
            vertex_data->vertexDeclaration->removeElement(semantic, element.getIndex());
        }
    }
    return vertex_data;
}

static std::vector<Vector3> ReadVertices(VertexData const* vertex_data, VertexElementSemantic semantic)
{
    std::vector<Vector3> values(vertex_data->vertexCount, Vector3::ZERO);
    VertexElement const* element = vertex_data->vertexDeclaration->findElementBySemantic(semantic);
    HardwareVertexBufferSharedPtr buffer = vertex_data->vertexBufferBinding->getBuffer(element->getSource());
    std::vector<uchar> data(buffer->getSizeInBytes());
    buffer->readData(0, data.size(), data.data());
    const int num_floats = std::min<int>(3, VertexElement::getTypeCount(element->getType()));
    for (size_t i = 0; i < values.size(); i++)
    {
        float numbers[3] = { 0.f, 0.f, 0.f };
        memcpy(numbers, data.data() + (vertex_data->vertexStart + i) * buffer->getVertexSize() + element->getOffset(), num_floats * sizeof(float));
        values[i] = Vector3(numbers[0], numbers[1], numbers[2]);
    }
    return values;
}

static std::vector<uint32> ReadIndices(IndexData const* index_data)
{
    std::vector<uint32> indices(index_data->indexCount);
    HardwareIndexBufferSharedPtr const& buffer = index_data->indexBuffer;
    if (buffer->getType() == HardwareIndexBuffer::IT_32BIT)
    {
        buffer->readData(index_data->indexStart * sizeof(uint32), indices.size() * sizeof(uint32), indices.data());
    }
    else
    {
        std::vector<uint16> small_indices(indices.size());
        buffer->readData(index_data->indexStart * sizeof(uint16), small_indices.size() * sizeof(uint16), small_indices.data());
        std::copy(small_indices.begin(), small_indices.end(), indices.begin());
    }
    return indices;
}

/// Leaves of trees are many single pieces: twigs or cards. For a distant shadow, a third of them does, if they are larger.
/// @return False if the submesh isn't like that
static bool MakeSimpleLeaves(SubMesh* submesh, std::unique_ptr<VertexData>& vertex_data, std::unique_ptr<IndexData>& index_data)
{
    const size_t MIN_PIECES = 24;
    const int    KEEP_ONE_OF = 3;

    std::vector<Vector3> positions = ReadVertices(GetVertexData(submesh), VES_POSITION);
    const std::vector<Vector3> uvs = ReadVertices(GetVertexData(submesh), VES_TEXTURE_COORDINATES);
    const std::vector<uint32> indices = ReadIndices(submesh->indexData);

    // Pieces: what is connected by triangles or by vertices at the same place
    std::vector<uint32> parents(positions.size());
    std::iota(parents.begin(), parents.end(), 0);
    auto find_piece = [&parents](uint32 vertex)
    {
        while (parents[vertex] != vertex)
        {
            parents[vertex] = parents[parents[vertex]];
            vertex = parents[vertex];
        }
        return vertex;
    };
    std::map<std::tuple<Real, Real, Real>, uint32> vertex_by_place;
    for (uint32 i = 0; i < positions.size(); i++)
    {
        auto place = vertex_by_place.insert(std::make_pair(std::make_tuple(positions[i].x, positions[i].y, positions[i].z), i)).first;
        parents[find_piece(i)] = find_piece(place->second);
    }
    for (size_t i = 0; i + 2 < indices.size(); i += 3)
    {
        parents[find_piece(indices[i])] = find_piece(indices[i + 1]);
        parents[find_piece(indices[i + 1])] = find_piece(indices[i + 2]);
    }

    struct Piece
    {
        std::vector<uint32> indices;
        Vector3             sum = Vector3::ZERO;
    };
    std::map<uint32, Piece> pieces;
    for (uint32 index : indices)
    {
        Piece& piece = pieces[find_piece(index)];
        piece.indices.push_back(index);
        piece.sum += positions[index];
    }
    if (pieces.size() < MIN_PIECES)
        return false;

    struct Vertex { float position[3]; float uv[2]; };
    const Real scale = std::sqrt(static_cast<Real>(KEEP_ONE_OF)); // The area stays the same
    std::vector<Vertex> new_vertices;
    std::vector<uint32> new_indices;
    int counter = 0;
    for (auto const& pair : pieces)
    {
        if (counter++ % KEEP_ONE_OF != 0) // Neighbours in the mesh are mostly neighbours on the tree
            continue;
        const Vector3 centre = pair.second.sum / static_cast<Real>(pair.second.indices.size());
        for (uint32 index : pair.second.indices)
        {
            const Vector3 position = centre + (positions[index] - centre) * scale;
            new_indices.push_back(static_cast<uint32>(new_vertices.size()));
            new_vertices.push_back({ { static_cast<float>(position.x), static_cast<float>(position.y), static_cast<float>(position.z) },
                { static_cast<float>(uvs[index].x), static_cast<float>(uvs[index].y) } });
        }
    }

    vertex_data.reset(new VertexData());
    vertex_data->vertexDeclaration->addElement(0, 0, VET_FLOAT3, VES_POSITION);
    vertex_data->vertexDeclaration->addElement(0, 3 * sizeof(float), VET_FLOAT2, VES_TEXTURE_COORDINATES, 0);
    vertex_data->vertexCount = new_vertices.size();
    HardwareVertexBufferSharedPtr vertex_buffer = HardwareBufferManager::getSingleton().createVertexBuffer(
        sizeof(Vertex), new_vertices.size(), HBU_GPU_ONLY);
    vertex_buffer->writeData(0, vertex_buffer->getSizeInBytes(), new_vertices.data(), true);
    vertex_data->vertexBufferBinding->setBinding(0, vertex_buffer);

    index_data.reset(new IndexData());
    index_data->indexCount = new_indices.size();
    index_data->indexBuffer = HardwareBufferManager::getSingleton().createIndexBuffer(
        HardwareIndexBuffer::IT_32BIT, new_indices.size(), HBU_GPU_ONLY);
    index_data->indexBuffer->writeData(0, index_data->indexBuffer->getSizeInBytes(), new_indices.data(), true);
    return true;
}

// ------------------------------------------------ Materials ------------------------------------------------------------

static bool IsLit(Material const& material)
{
    for (Technique const* technique : material.getTechniques())
    {
        for (Pass const* pass : technique->getPasses())
        {
            if (pass->getLightingEnabled())
                return true;
        }
    }
    return false;
}

static void SetVertexProgram(Pass* pass, String const& defines)
{
    HighLevelGpuProgramPtr program = PagedD3D11::GetUnifiedProgram(
        "InstancedTree_vp_" + defines, "BatchPage_vp.glsl", "INSTANCED," + defines, GPT_VERTEX_PROGRAM);
    if (program == nullptr)
    {
        OGRE_EXCEPT(Exception::ERR_INTERNAL_ERROR, "BatchPage_vp.glsl (INSTANCED," + defines + ") does not compile, see the log");
    }
    pass->setVertexProgram(program->getName());
    GpuProgramParametersSharedPtr params = pass->getVertexProgramParameters();
    params->setNamedAutoConstant("worldViewProj", GpuProgramParameters::ACT_WORLDVIEWPROJ_MATRIX);
    if (params->_findNamedConstantDefinition("world") != nullptr)
    {
        params->setNamedAutoConstant("world", GpuProgramParameters::ACT_WORLD_MATRIX);
        RoR::SceneWind::Attach(params);
    }
}

static void SetFragmentProgram(Pass* pass, String const& defines)
{
    const bool is_alpha_tested = pass->getAlphaRejectFunction() != CMPF_ALWAYS_PASS;
    if (!PagedD3D11::ApplyUnifiedFragmentProgram(pass, (is_alpha_tested ? "ALPHA_TEST," : "") + defines))
    {
        OGRE_EXCEPT(Exception::ERR_INTERNAL_ERROR, "Default_fp.glsl (" + defines + ") does not compile, see the log");
    }
    GpuProgramParametersSharedPtr params = pass->getFragmentProgramParameters();
    if (params->_findNamedConstantDefinition("textureSizes") != nullptr)
    {
        params->setNamedAutoConstant("textureSizes", GpuProgramParameters::ACT_TEXTURE_SIZE, 0);
    }
}

static bool HasLeaves(Material const& material)
{
    return material.getTechnique(0)->getPass(0)->getAlphaRejectFunction() != CMPF_ALWAYS_PASS;
}

/// @param is_flexible What has no leaves is a rock or dead wood: the wind doesn't move it
static String GetWindDefines(Material const& material, bool is_flexible)
{
    return !is_flexible ? "" : HasLeaves(material) ? "WIND,LEAVES," : "WIND,";
}

/// Texture and alpha test, nothing else
static MaterialPtr GetCaster(Material const& material, bool is_flexible)
{
    const String name = "InstancedTree|" + material.getName() + (is_flexible ? "|wind" : "") + RoR::RTSSManager::ALPHA_CASTER_SUFFIX;
    MaterialPtr caster = MaterialManager::getSingleton().getByName(name, material.getGroup());
    if (caster != nullptr)
        return caster;

    Pass const* source = material.getTechnique(0)->getPass(0);
    caster = MaterialManager::getSingleton().create(name, material.getGroup());
    caster->setReceiveShadows(false);
    Pass* pass = caster->getTechnique(0)->getPass(0);
    pass->setLightingEnabled(false);
    pass->setAlphaRejectSettings(source->getAlphaRejectFunction(), source->getAlphaRejectValue());
    pass->setCullingMode(source->getCullingMode());
    pass->setManualCullingMode(source->getManualCullingMode());
    pass->setDepthBias(RoR::RTSSManager::CASTER_DEPTH_BIAS, RoR::RTSSManager::CASTER_SLOPE_SCALE_BIAS);
    if (source->getNumTextureUnitStates() > 0)
    {
        pass->addTextureUnitState(OGRE_NEW TextureUnitState(pass, *source->getTextureUnitState(0)));
    }
    SetVertexProgram(pass, GetWindDefines(material, is_flexible)); // The shadow moves with the tree
    SetFragmentProgram(pass, "");
    caster->load();
    return caster;
}

static MaterialPtr GetMaterial(Material const& material, bool has_vertex_colours, bool is_flexible)
{
    const bool is_lit = IsLit(material);
    const String name = fmt::format("InstancedTree|{}|{}{}{}", material.getName(), is_lit ? PagedShadows::GetSignature() : String(),
        has_vertex_colours ? "colours" : "", is_flexible ? "wind" : "");
    MaterialPtr result = MaterialManager::getSingleton().getByName(name, material.getGroup());
    if (result != nullptr)
        return result;

    String vertex_defines = GetWindDefines(material, is_flexible);
    String fragment_defines = "DISSOLVE,";
    if (is_lit)
    {
        vertex_defines += "LIGHTING,";
        fragment_defines += "LIGHTING," + PagedLighting::Defines() + PagedShadows::Defines() + (HasLeaves(material) ? "LEAVES," : "");
    }
    if (has_vertex_colours)
    {
        vertex_defines += "VERTEXCOLOUR,";
    }

    result = RoR::RTSSManager::CloneMaterial(material, name, material.getGroup());
    const MaterialPtr caster = GetCaster(material, is_flexible);
    for (Technique* technique : result->getTechniques())
    {
        technique->setShadowCasterMaterial(caster);
        for (Pass* pass : technique->getPasses())
        {
            SetVertexProgram(pass, vertex_defines);
            SetFragmentProgram(pass, fragment_defines);
            if (is_lit)
            {
                PagedShadows::SetupReceiver(pass);
                PagedLighting::SetParameters(pass);
                if (HasLeaves(material))
                {
                    pass->getFragmentProgramParameters()->setNamedAutoConstant("camPos", GpuProgramParameters::ACT_CAMERA_POSITION_OBJECT_SPACE);
                }
            }
        }
    }
    PagedShadows::SetupCaster(*result); // None for what is see-through
    result->load();
    return result;
}

// ------------------------------------------------ InstancedTrees -------------------------------------------------------

bool InstancedTrees::IsSupported()
{
    const String language = PagedD3D11::UnifiedShaderLanguage();
    return !language.empty() && language != "glslang" // Not tried with Vulkan yet
        && Root::getSingleton().getRenderSystem()->getCapabilities()->hasCapability(RSC_VERTEX_BUFFER_INSTANCE_DATA);
}

bool InstancedTrees::CanBeInstanced(Entity* entity)
{
    for (SubEntity* subentity : entity->getSubEntities())
    {
        VertexData const* vertex_data = GetVertexData(subentity->getSubMesh());
        for (VertexElementSemantic semantic : { VES_POSITION, VES_NORMAL, VES_TEXTURE_COORDINATES })
        {
            VertexElement const* element = (vertex_data != nullptr) ? vertex_data->vertexDeclaration->findElementBySemantic(semantic) : nullptr;
            if (element == nullptr || VertexElement::getBaseType(element->getType()) != VET_FLOAT1)
                return false;
        }
        if (subentity->getSubMesh()->operationType != RenderOperation::OT_TRIANGLE_LIST || !subentity->getSubMesh()->indexData->indexBuffer)
            return false;
        if (subentity->getMaterial() == nullptr || subentity->getMaterial()->getNumTechniques() == 0)
            return false;
        for (Technique const* technique : subentity->getMaterial()->getTechniques())
        {
            if (technique->getSchemeName() == MSN_SHADERGEN)
                continue;
            for (Pass const* pass : technique->getPasses())
            {
                if (pass->isProgrammable())
                    return false;
            }
        }
    }
    return true;
}

InstancedTrees::InstancedTrees(PagedGeometry* paged_geometry):
    m_paged_geometry(paged_geometry),
    m_scene_manager(paged_geometry->getSceneManager())
{
    this->setVisibilityFlags(RoR::DEPTHMAP_VEGETATION);
    m_node = paged_geometry->getSceneNode()->createChildSceneNode();
    m_node->attachObject(this);
}

InstancedTrees::~InstancedTrees()
{
    m_node->detachObject(this);
    m_scene_manager->destroySceneNode(m_node);
}

InstancedTrees::Kind* InstancedTrees::GetKind(Entity* entity)
{
    std::unique_ptr<Kind>& kind = m_kinds[entity];
    if (kind != nullptr)
        return kind.get();

    kind.reset(new Kind());
    kind->centre = entity->getMesh()->getBounds().getCenter();
    kind->radius = entity->getMesh()->getBounds().getHalfSize().length();
    const std::vector<SubEntity*>& subentities = entity->getSubEntities();
    const bool is_flexible = std::any_of(subentities.begin(), subentities.end(),
        [](SubEntity* subentity) { return HasLeaves(*subentity->getMaterial()); });
    for (SubEntity* subentity : subentities)
    {
        SubMesh* submesh = subentity->getSubMesh();
        Material const& material = *subentity->getMaterial();
        const bool has_colours = GetVertexData(submesh)->vertexDeclaration->findElementBySemantic(VES_DIFFUSE) != nullptr;
        const MaterialPtr instanced_material = GetMaterial(material, has_colours, is_flexible);

        Part part;
        part.full.reset(new Item(this, &kind->full_trees, instanced_material, ShareVertexData(submesh), submesh->indexData->clone(false)));

        std::unique_ptr<VertexData> vertex_data;
        std::unique_ptr<IndexData> index_data;
        if (!HasLeaves(material) || !MakeSimpleLeaves(submesh, vertex_data, index_data))
        {
            vertex_data.reset(ShareVertexData(submesh));
            index_data.reset(submesh->indexData->clone(false));
        }
        part.simple.reset(new Item(this, &kind->simple_trees, instanced_material, vertex_data.release(), index_data.release()));
        kind->parts.push_back(std::move(part));
    }
    return kind.get();
}

void InstancedTrees::AddTree(Page& page, Entity* entity, Vector3 const& position, Quaternion const& rotation,
    Vector3 const& scale, ColourValue const& colour)
{
    Kind* kind = this->GetKind(entity);
    Matrix4 transform;
    transform.makeTransform(position, scale, rotation);

    Tree tree;
    for (int row = 0; row < 3; row++)
    {
        for (int column = 0; column < 4; column++)
        {
            tree.rows[row][column] = static_cast<float>(transform[row][column]);
        }
    }
    tree.colour = colour;
    const Vector3 centre = position + rotation * (kind->centre * scale);
    const Real radius = kind->radius * std::max(scale.x, std::max(scale.y, scale.z));
    tree.bounds = Sphere(centre, radius);
    page.bounds.merge(AxisAlignedBox(centre - radius, centre + radius));
    page.trees[kind].push_back(tree);
}

void InstancedTrees::AddPage(Page* page)
{
    m_pages.push_back(page);
    m_bounds.merge(page->bounds);
    m_node->needUpdate();
}

void InstancedTrees::RemovePage(Page* page)
{
    m_pages.erase(std::remove(m_pages.begin(), m_pages.end(), page), m_pages.end());
    m_bounds.setNull();
    for (Page const* other : m_pages)
    {
        m_bounds.merge(other->bounds);
    }
    m_node->needUpdate();
}

const String& InstancedTrees::getMovableType() const
{
    static const String type = "InstancedTrees";
    return type;
}

const AxisAlignedBox& InstancedTrees::getBoundingBox() const
{
    return m_bounds;
}

Real InstancedTrees::getBoundingRadius() const
{
    return m_bounds.isFinite() ? Math::boundingRadiusFromAABB(m_bounds) : 0.f;
}

void InstancedTrees::_notifyCurrentCamera(Camera* camera)
{
    MovableObject::_notifyCurrentCamera(camera);
    m_camera = camera;
}

void InstancedTrees::_updateRenderQueue(RenderQueue* queue)
{
    if (m_pages.empty() || !m_paged_geometry->getVisible())
        return;

    const bool is_shadow_map = m_scene_manager->_getCurrentRenderStage() == SceneManager::IRS_RENDER_TO_TEXTURE;
    const Vector3 viewer = m_paged_geometry->getCamera()->getDerivedPosition(); // Also for shadow maps and mirrors
    m_origin = Vector3(std::floor(viewer.x), std::floor(viewer.y), std::floor(viewer.z));

    // First its picture appears (see `InstancedImpostors`), then the tree dissolves
    GeometryPageManager const* detail_level = m_paged_geometry->getDetailLevels().front();
    const float tree_distance = detail_level->getFarRange() + 0.5f * detail_level->getTransition();
    const float dissolve_length = 0.25f * detail_level->getTransition();
    const float full_distance = is_shadow_map ? static_cast<float>(RoR::App::gfx_tree_shadow_distance->getInt()) : tree_distance;
    if (!is_shadow_map)
    {
        m_scene_manager->_populateLightList(viewer, tree_distance, m_lights);
    }

    // Each tree counts here, wherever the centre of its page is. The nearest pages first, they hide the others
    std::vector<std::pair<Real, Page const*>> pages;
    for (Page const* page : m_pages)
    {
        const Real squared_distance = page->bounds.squaredDistance(viewer);
        if (squared_distance < tree_distance * tree_distance && m_camera->isVisible(page->bounds))
        {
            pages.push_back(std::make_pair(squared_distance, page));
        }
    }
    std::sort(pages.begin(), pages.end());

    for (auto& pair : m_kinds)
    {
        pair.second->full_trees.data.clear();
        pair.second->simple_trees.data.clear();
    }
    for (auto const& pair : pages)
    {
        for (auto const& group : pair.second->trees)
        {
            Kind* kind = group.first;
            for (Tree const& tree : group.second)
            {
                const float distance = Math::Sqrt(Math::Sqr(tree.rows[0][3] - viewer.x) + Math::Sqr(tree.rows[2][3] - viewer.z));
                if (distance < tree_distance && m_camera->isVisible(tree.bounds))
                {
                    const float presence = is_shadow_map ? 1.f : std::min((tree_distance - distance) / dissolve_length, 1.f);
                    (distance < full_distance ? kind->full_trees : kind->simple_trees).Add(tree, m_origin, presence);
                }
            }
        }
    }

    for (auto& pair : m_kinds)
    {
        Kind& kind = *pair.second;
        kind.full_trees.Upload();
        kind.simple_trees.Upload();
        for (Part& part : kind.parts)
        {
            if (kind.full_trees.GetNumTrees() > 0)
            {
                queue->addRenderable(part.full.get(), RENDER_QUEUE_MAIN);
            }
            if (kind.simple_trees.GetNumTrees() > 0)
            {
                queue->addRenderable(part.simple.get(), RENDER_QUEUE_MAIN);
            }
        }
    }
}

void InstancedTrees::visitRenderables(Renderable::Visitor* visitor, bool debug_renderables)
{
    for (auto& pair : m_kinds)
    {
        for (Part& part : pair.second->parts)
        {
            visitor->visit(part.full.get(), 0, false);
            visitor->visit(part.simple.get(), 0, false);
        }
    }
}

// ------------------------------------------------ InstancedPage --------------------------------------------------------

InstancedPage::InstancedPage()
{
}

InstancedPage::~InstancedPage()
{
    this->removeEntities();
}

void InstancedPage::init(PagedGeometry* geom, const Any& data)
{
    m_instanced_trees = any_cast<std::shared_ptr<InstancedTrees>>(data);
    m_batch_page.reset(new BatchPage());
    m_batch_page->init(geom, Any());
}

void InstancedPage::addEntity(Entity* entity, const Vector3& position, const Quaternion& rotation, const Vector3& scale, const ColourValue& colour)
{
    if (InstancedTrees::CanBeInstanced(entity))
    {
        m_instanced_trees->AddTree(m_page, entity, position, rotation, scale, colour);
    }
    else
    {
        m_batch_page->addEntity(entity, position, rotation, scale, colour);
    }
}

void InstancedPage::build()
{
    if (!m_page.trees.empty())
    {
        m_instanced_trees->AddPage(&m_page);
    }
    m_batch_page->build();
}

void InstancedPage::removeEntities()
{
    if (!m_page.trees.empty())
    {
        m_instanced_trees->RemovePage(&m_page);
        m_page.trees.clear();
        m_page.bounds.setNull();
    }
    m_batch_page->removeEntities();
}

void InstancedPage::setVisible(bool visible)
{
    m_batch_page->setVisible(visible); // The instanced ones are chosen one by one
}

void InstancedPage::setFade(bool enabled, Real visible_distance, Real invisible_distance)
{
    m_batch_page->setFade(enabled, visible_distance, invisible_distance); // The instanced ones don't fade
}
