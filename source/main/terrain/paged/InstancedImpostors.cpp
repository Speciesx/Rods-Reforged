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

#include "InstancedImpostors.h"

#include "Application.h"
#include "ImpostorPage.h"
#include "InstancedPage.h"
#include "PagedD3D11.h"
#include "PagedShadows.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

using namespace Ogre;
using namespace Forests;

static const unsigned short FIRST_INSTANCE_UV = 4; // See Impostor_vp.glsl
static const float          BLOCK_SIZE = 800.f;    // Meters

/// All trees with the same picture
struct InstancedImpostors::Kind: public Renderable
{
    LightList const*              lights = nullptr;
    ImpostorTexture*              texture = nullptr;
    Vector3                       centre; //!< Of the mesh
    float                         radius = 0.f;
    MaterialPtr                   material;
    std::unique_ptr<VertexData>   vertex_data;
    std::unique_ptr<IndexData>    index_data;
    std::vector<Picture>          pictures; //!< Those which the current view sees
    HardwareVertexBufferSharedPtr buffer;

    const MaterialPtr& getMaterial() const override { return material; }
    void getWorldTransforms(Matrix4* transform) const override { *transform = Matrix4::IDENTITY; }
    Real getSquaredViewDepth(const Camera*) const override { return 0.f; }
    const LightList& getLights() const override { return *lights; }

    void getRenderOperation(RenderOperation& op) override
    {
        vertex_data->vertexBufferBinding->setBinding(1, buffer);
        op.operationType = RenderOperation::OT_TRIANGLE_LIST;
        op.srcRenderable = this;
        op.useIndexes = true;
        op.vertexData = vertex_data.get();
        op.indexData = index_data.get();
        op.numberOfInstances = pictures.size();
    }

    void Upload()
    {
        if (buffer == nullptr || buffer->getNumVertices() < pictures.size())
        {
            buffer = HardwareBufferManager::getSingleton().createVertexBuffer(
                sizeof(Picture), pictures.size() + pictures.size() / 2, HBU_CPU_TO_GPU);
            buffer->setIsInstanceData(true);
            buffer->setInstanceDataStepRate(1);
        }
        buffer->writeData(0, pictures.size() * sizeof(Picture), pictures.data(), /*discardWholeBuffer=*/true);
    }
};

static void CreateQuad(std::unique_ptr<VertexData>& vertex_data, std::unique_ptr<IndexData>& index_data)
{
    const float  corners[] = { -1.f, 1.f, 0.f, 1.f, 1.f, 0.f, -1.f, -1.f, 0.f, 1.f, -1.f, 0.f };
    const uint16 indices[] = { 0, 2, 1, 1, 2, 3 };

    vertex_data.reset(new VertexData());
    vertex_data->vertexCount = 4;
    VertexDeclaration* declaration = vertex_data->vertexDeclaration;
    declaration->addElement(0, 0, VET_FLOAT3, VES_POSITION);
    declaration->addElement(1, offsetof(InstancedImpostors::Picture, centre), VET_FLOAT4, VES_TEXTURE_COORDINATES, FIRST_INSTANCE_UV);
    declaration->addElement(1, offsetof(InstancedImpostors::Picture, half_size), VET_FLOAT2, VES_TEXTURE_COORDINATES, FIRST_INSTANCE_UV + 1);
    declaration->addElement(1, offsetof(InstancedImpostors::Picture, colour), VET_UBYTE4_NORM, VES_TEXTURE_COORDINATES, FIRST_INSTANCE_UV + 2);
    HardwareVertexBufferSharedPtr vertex_buffer = HardwareBufferManager::getSingleton().createVertexBuffer(3 * sizeof(float), 4, HBU_GPU_ONLY);
    vertex_buffer->writeData(0, sizeof(corners), corners, true);
    vertex_data->vertexBufferBinding->setBinding(0, vertex_buffer);

    index_data.reset(new IndexData());
    index_data->indexCount = 6;
    index_data->indexBuffer = HardwareBufferManager::getSingleton().createIndexBuffer(HardwareIndexBuffer::IT_16BIT, 6, HBU_GPU_ONLY);
    index_data->indexBuffer->writeData(0, sizeof(indices), indices, true);
}

/// The picture is unlit: it gets the light of the scene
static MaterialPtr CreateMaterial(ImpostorTexture const& picture, Entity* entity)
{
    static int counter = 0; // Several maps of trees may use the same picture
    MaterialPtr material = MaterialManager::getSingleton().create(
        "InstancedImpostor" + StringConverter::toString(counter++) + "|" + picture.getTexture()->getName(), "Impostors");
    material->setReceiveShadows(false);
    Pass* pass = material->getTechnique(0)->getPass(0);
    pass->createTextureUnitState()->setTexture(picture.getTexture());
    pass->createTextureUnitState()->setTexture(picture.getNormalTexture());
    pass->setAlphaRejectSettings(CMPF_GREATER_EQUAL, 128);
    pass->setCullingMode(CULL_NONE);

    // Light and ambient light like the leaves, or like most of what has none
    const float diffuse_scale = ImpostorTexture::GetDiffuseScale(entity);
    std::pair<bool, size_t> best(false, 0);
    for (SubEntity* subentity : entity->getSubEntities())
    {
        if (!ImpostorTexture::CanBeUnlit(*subentity->getMaterial()))
            continue;
        Pass const* source = subentity->getMaterial()->getTechnique(0)->getPass(0);
        const std::pair<bool, size_t> rank(source->getAlphaRejectFunction() != CMPF_ALWAYS_PASS, subentity->getSubMesh()->indexData->indexCount);
        if (rank > best)
        {
            best = rank;
            ColourValue ambient = source->getAmbient();
            for (int i = 0; i < 3; i++)
            {
                ambient[i] *= diffuse_scale / std::max(source->getDiffuse()[i], 0.01f);
            }
            pass->setAmbient(ambient);
        }
    }
    pass->setDiffuse(ColourValue(diffuse_scale, diffuse_scale, diffuse_scale));

    const String vertex_defines = "IMPOSTOR_YAW_ANGLES=" + StringConverter::toString(IMPOSTOR_YAW_ANGLES)
        + ",IMPOSTOR_PITCH_ANGLES=" + StringConverter::toString(IMPOSTOR_PITCH_ANGLES);
    HighLevelGpuProgramPtr program = PagedD3D11::GetUnifiedProgram("InstancedImpostor_vp", "Impostor_vp.glsl", vertex_defines, GPT_VERTEX_PROGRAM);
    if (program == nullptr)
    {
        OGRE_EXCEPT(Exception::ERR_INTERNAL_ERROR, "Impostor_vp.glsl does not compile, see the log");
    }
    pass->setVertexProgram(program->getName());
    pass->getVertexProgramParameters()->setNamedAutoConstant("worldViewProj", GpuProgramParameters::ACT_WORLDVIEWPROJ_MATRIX);
    pass->getVertexProgramParameters()->setNamedAutoConstant("camPos", GpuProgramParameters::ACT_CAMERA_POSITION_OBJECT_SPACE);

    String fragment_defines = "ALPHA_TEST,IMPOSTOR,LIGHTING,LEAVES,PAGED_MAX_LIGHTS=1,";
    if (!PagedShadows::Defines().empty() && InstancedTrees::HasLeaves(entity))
    {
        fragment_defines += "CROWN,"; // The trees nearby throw shadows on themselves and each other
    }
    if (!PagedD3D11::ApplyUnifiedFragmentProgram(pass, fragment_defines))
    {
        OGRE_EXCEPT(Exception::ERR_INTERNAL_ERROR, "Default_fp.glsl (IMPOSTOR) does not compile, see the log");
    }
    for (auto const& constant : { std::make_pair("lightPosition", GpuProgramParameters::ACT_LIGHT_POSITION_OBJECT_SPACE_ARRAY),
        std::make_pair("lightDiffuseColour", GpuProgramParameters::ACT_DERIVED_LIGHT_DIFFUSE_COLOUR_ARRAY) })
    {
        pass->getFragmentProgramParameters()->setNamedAutoConstant(constant.first, constant.second, 1); // Only the sun
    }
    pass->getFragmentProgramParameters()->setNamedAutoConstant("lightAmbient", GpuProgramParameters::ACT_DERIVED_AMBIENT_LIGHT_COLOUR);
    pass->getFragmentProgramParameters()->setNamedAutoConstant("camPos", GpuProgramParameters::ACT_CAMERA_POSITION_OBJECT_SPACE);
    pass->getFragmentProgramParameters()->setNamedConstant("pictureSize", Vector4(128.f * IMPOSTOR_YAW_ANGLES, 128.f * IMPOSTOR_PITCH_ANGLES, 0.f, 0.f));
    pass->getFragmentProgramParameters()->setNamedConstant("pictureBackground", ImpostorPage::getImpostorBackgroundColor());
    material->load();
    return material;
}

InstancedImpostors::InstancedImpostors(PagedGeometry* paged_geometry):
    m_paged_geometry(paged_geometry),
    m_scene_manager(paged_geometry->getSceneManager())
{
    this->setVisibilityFlags(RoR::DEPTHMAP_VEGETATION);
    this->setCastShadows(false);
    m_node = paged_geometry->getSceneNode()->createChildSceneNode();
    m_node->attachObject(this);
}

InstancedImpostors::~InstancedImpostors()
{
    m_node->detachObject(this);
    m_scene_manager->destroySceneNode(m_node);
    for (auto& pair : m_kinds)
    {
        if (MaterialManager::getSingletonPtr() != nullptr)
        {
            MaterialManager::getSingleton().remove(pair.second->material);
        }
        ImpostorTexture::removeTexture(pair.second->texture);
    }
}

InstancedImpostors::Kind* InstancedImpostors::GetKind(ImpostorPage* impostor_page, Entity* entity)
{
    std::unique_ptr<Kind>& kind = m_kinds[entity];
    if (kind == nullptr)
    {
        std::unique_ptr<Kind> new_kind(new Kind());
        new_kind->lights = &m_lights;
        new_kind->texture = ImpostorTexture::getTexture(impostor_page, entity);
        new_kind->centre = new_kind->texture->getEntityCenter();
        new_kind->radius = new_kind->texture->getEntityRadius();
        new_kind->material = CreateMaterial(*new_kind->texture, entity);
        CreateQuad(new_kind->vertex_data, new_kind->index_data);
        kind = std::move(new_kind);
    }
    return kind.get();
}

void InstancedImpostors::AddTree(Page& page, ImpostorPage* impostor_page, Entity* entity, Vector3 const& position,
    Quaternion const& rotation, Vector3 const& scale, ColourValue const& colour)
{
    Kind* kind = this->GetKind(impostor_page, entity);
    const Vector3 centre = position + rotation * (kind->centre * scale);
    const Vector3 z_axis = rotation * Vector3::UNIT_Z;

    Picture picture;
    picture.centre[0] = static_cast<float>(centre.x);
    picture.centre[1] = static_cast<float>(centre.y);
    picture.centre[2] = static_cast<float>(centre.z);
    picture.turn = static_cast<float>(Math::ATan2(z_axis.x, z_axis.z).valueRadians() / Math::TWO_PI);
    picture.half_size[0] = kind->radius * 0.5f * static_cast<float>(scale.x + scale.z);
    picture.half_size[1] = kind->radius * static_cast<float>(scale.y);
    picture.colour[0] = static_cast<unsigned char>(Math::saturate(colour.r) * 255.f);
    picture.colour[1] = static_cast<unsigned char>(Math::saturate(colour.g) * 255.f);
    picture.colour[2] = static_cast<unsigned char>(Math::saturate(colour.b) * 255.f);
    picture.colour[3] = 255;
    page.pictures[kind].push_back(picture);

    const Vector3 half_size(picture.half_size[0], std::max(picture.half_size[0], picture.half_size[1]), picture.half_size[0]);
    page.bounds.merge(AxisAlignedBox(centre - half_size, centre + half_size));
}

void InstancedImpostors::UpdateBlock(Block& block)
{
    block.is_outdated = false;
    block.pictures.clear();
    block.bounds.setNull();
    for (Page const* page : block.pages)
    {
        block.bounds.merge(page->bounds);
        for (auto const& group : page->pictures)
        {
            std::vector<Picture>& pictures = block.pictures[group.first];
            pictures.insert(pictures.end(), group.second.begin(), group.second.end());
        }
    }
}

void InstancedImpostors::AddPage(Page* page)
{
    const Vector3 centre = page->bounds.getCenter();
    page->block = { Math::IFloor(static_cast<float>(centre.x) / BLOCK_SIZE), Math::IFloor(static_cast<float>(centre.z) / BLOCK_SIZE) };
    Block& block = m_blocks[page->block];
    block.pages.push_back(page);
    block.is_outdated = true;
    m_bounds.merge(page->bounds);
    m_node->needUpdate();
}

void InstancedImpostors::RemovePage(Page* page)
{
    auto found = m_blocks.find(page->block);
    if (found == m_blocks.end())
        return;

    Block& block = found->second;
    block.pages.erase(std::remove(block.pages.begin(), block.pages.end(), page), block.pages.end());
    block.is_outdated = true;
    if (block.pages.empty())
    {
        m_blocks.erase(found);
    }
    if (m_blocks.empty()) // Else too large bounds do no harm, and maps have thousands of pages
    {
        m_bounds.setNull();
        m_node->needUpdate();
    }
}

const String& InstancedImpostors::getMovableType() const
{
    static const String type = "InstancedImpostors";
    return type;
}

const AxisAlignedBox& InstancedImpostors::getBoundingBox() const
{
    return m_bounds;
}

Real InstancedImpostors::getBoundingRadius() const
{
    return m_bounds.isFinite() ? Math::boundingRadiusFromAABB(m_bounds) : 0.f;
}

void InstancedImpostors::_notifyCurrentCamera(Camera* camera)
{
    MovableObject::_notifyCurrentCamera(camera);
    m_camera = camera;
}

void InstancedImpostors::_updateRenderQueue(RenderQueue* queue)
{
    if (m_blocks.empty() || !m_paged_geometry->getVisible())
        return;

    const Vector3 viewer = m_paged_geometry->getCamera()->getDerivedPosition(); // Also for mirrors
    m_scene_manager->_populateLightList(viewer, 1.f, m_lights);
    m_lights.erase(std::remove_if(m_lights.begin(), m_lights.end(),
        [](Light const* light) { return light->getType() != Light::LT_DIRECTIONAL; }), m_lights.end());

    // The picture is complete before the tree dissolves, see `InstancedTrees`
    float near_start = -1.f, near_end = -1.f, far_start = 0.f, far_end = 0.f;
    for (GeometryPageManager const* level : m_paged_geometry->getDetailLevels())
    {
        near_start = far_start;
        near_end = far_start + 0.25f * (far_end - far_start);
        far_start = static_cast<float>(level->getFarRange());
        far_end = far_start + static_cast<float>(level->getTransition());
    }

    // The nearest pages first, they hide the others
    struct Group
    {
        float                                        distance;    //!< Of the middle
        bool                                         is_complete; //!< Nothing of it is near enough or far enough to be missing
        std::map<Kind*, std::vector<Picture>> const* pictures;
    };
    std::vector<Group> groups;
    auto make_group = [&viewer, near_end, far_start](AxisAlignedBox const& bounds, std::map<Kind*, std::vector<Picture>> const& pictures)
        {
            const Vector3 centre = bounds.getCenter();
            const Vector3 half_size = bounds.getHalfSize();
            const float distance = static_cast<float>(Vector2(centre.x - viewer.x, centre.z - viewer.z).length());
            const float reach = static_cast<float>(Vector2(half_size.x, half_size.z).length());
            return Group{ distance, distance - reach > near_end && distance + reach < far_start, &pictures };
        };
    for (auto& entry : m_blocks)
    {
        Block& block = entry.second;
        if (block.is_outdated)
        {
            UpdateBlock(block);
        }
        if (!m_camera->isVisible(block.bounds))
            continue;

        const Group whole = make_group(block.bounds, block.pictures);
        if (whole.is_complete)
        {
            groups.push_back(whole);
            continue;
        }
        for (Page const* page : block.pages)
        {
            if (m_camera->isVisible(page->bounds))
            {
                groups.push_back(make_group(page->bounds, page->pictures));
            }
        }
    }
    std::sort(groups.begin(), groups.end(), [](Group const& a, Group const& b) { return a.distance < b.distance; });

    for (auto& pair : m_kinds)
    {
        pair.second->pictures.clear();
    }
    for (Group const& from : groups)
    {
        for (auto const& group : *from.pictures)
        {
            std::vector<Picture>& pictures = group.first->pictures;
            if (from.is_complete)
            {
                pictures.insert(pictures.end(), group.second.begin(), group.second.end());
                continue;
            }
            for (Picture const& picture : group.second)
            {
                const float distance = std::hypot(picture.centre[0] - static_cast<float>(viewer.x), picture.centre[2] - static_cast<float>(viewer.z));
                if (distance <= near_start || distance >= far_end)
                    continue;
                pictures.push_back(picture);
                const float appears = (distance - near_start) / std::max(near_end - near_start, 0.001f);
                const float vanishes = (far_end - distance) / std::max(far_end - far_start, 0.001f);
                pictures.back().colour[3] = static_cast<unsigned char>(255.f * Math::saturate(std::min(appears, vanishes)));
            }
        }
    }

    for (auto& pair : m_kinds)
    {
        if (!pair.second->pictures.empty())
        {
            pair.second->Upload();
            queue->addRenderable(pair.second.get(), RENDER_QUEUE_MAIN);
        }
    }
}

void InstancedImpostors::visitRenderables(Renderable::Visitor* visitor, bool debug_renderables)
{
    for (auto& pair : m_kinds)
    {
        visitor->visit(pair.second.get(), 0, false);
    }
}
