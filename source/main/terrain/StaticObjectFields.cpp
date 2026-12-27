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

#include "StaticObjectFields.h"

#include "Application.h"
#include "CameraManager.h"
#include "GfxScene.h"
#include "TerrainEditor.h"
#include "TerrainObjectManager.h"

#include <OgreDistanceLodStrategy.h>
#include <OgrePixelCountLodStrategy.h>
#include <fmt/format.h>

#include <algorithm>
#include <cstring>

using namespace Ogre;
using namespace RoR;

struct FieldSize
{
    float edge;     // Meters
    float distance; // From where on it's drawn instead of its parts, from the edge of what is inside
};
// Each one is a multiple of the one before
static const FieldSize FIELD_SIZES[] = { { 200.f, 0.f }, { 1000.f, 400.f }, { 4000.f, 1200.f } };
static const size_t NUM_FIELD_SIZES = sizeof(FIELD_SIZES) / sizeof(FIELD_SIZES[0]);
static const float DISTANCE_HYSTERESIS = 40.f;

struct StaticObjectFields::Source
{
    MeshPtr mesh;
    Entity* entity = nullptr;
    size_t  num_bytes = 0;

    ~Source()
    {
        if (entity != nullptr)
        {
            App::GetGfxScene()->GetSceneManager()->destroyEntity(entity);
        }
        if (mesh)
        {
            MeshManager::getSingleton().remove(mesh);
        }
    }
};

/// Only the vertices which are needed for the faces
/// @return False if there are no faces
static bool CopySubMesh(SubMesh* from, IndexData* faces, SubMesh* to, HardwareBufferManagerBase& memory)
{
    VertexData* vertices = from->useSharedVertices ? from->parent->sharedVertexData : from->vertexData;

    std::vector<uint32> indices;
    if (faces != nullptr && faces->indexBuffer)
    {
        const size_t index_size = faces->indexBuffer->getIndexSize();
        HardwareBufferLockGuard lock(faces->indexBuffer, faces->indexStart * index_size, faces->indexCount * index_size, HardwareBuffer::HBL_READ_ONLY);
        indices.resize(faces->indexCount);
        for (size_t i = 0; i < indices.size(); i++)
        {
            indices[i] = (index_size == sizeof(uint32)) ? static_cast<uint32*>(lock.pData)[i] : static_cast<uint16*>(lock.pData)[i];
        }
    }
    else
    {
        indices.resize(vertices->vertexCount);
        for (size_t i = 0; i < indices.size(); i++) { indices[i] = static_cast<uint32>(i); }
    }
    indices.resize(indices.size() / 3 * 3);

    const uint32 UNUSED = ~0u;
    std::vector<uint32> new_index(vertices->vertexCount, UNUSED);
    std::vector<uint32> used;
    for (uint32& index : indices)
    {
        index = std::min(index, static_cast<uint32>(vertices->vertexCount - 1));
        if (new_index[index] == UNUSED)
        {
            new_index[index] = static_cast<uint32>(used.size());
            used.push_back(index);
        }
        index = new_index[index];
    }
    if (indices.empty())
        return false;

    to->useSharedVertices = false;
    to->vertexData = new VertexData();
    to->vertexData->vertexCount = used.size();
    for (VertexElement const& element : vertices->vertexDeclaration->getElements())
    {
        to->vertexData->vertexDeclaration->addElement(element.getSource(), element.getOffset(), element.getType(), element.getSemantic(), element.getIndex());
    }
    for (auto const& binding : vertices->vertexBufferBinding->getBindings())
    {
        const size_t vertex_size = binding.second->getVertexSize();
        HardwareVertexBufferPtr buffer = memory.createVertexBuffer(vertex_size, used.size(), HBU_CPU_ONLY);
        {
            HardwareBufferLockGuard source(binding.second, vertices->vertexStart * vertex_size, vertices->vertexCount * vertex_size, HardwareBuffer::HBL_READ_ONLY);
            HardwareBufferLockGuard target(buffer, HardwareBuffer::HBL_DISCARD);
            for (size_t i = 0; i < used.size(); i++)
            {
                memcpy(static_cast<uchar*>(target.pData) + i * vertex_size, static_cast<uchar*>(source.pData) + used[i] * vertex_size, vertex_size);
            }
        }
        to->vertexData->vertexBufferBinding->setBinding(binding.first, buffer);
    }

    // 32 bit: with 16, a field would be many draw calls of 65536 vertices each
    to->indexData->indexStart = 0;
    to->indexData->indexCount = indices.size();
    to->indexData->indexBuffer = memory.createIndexBuffer(HardwareIndexBuffer::IT_32BIT, indices.size(), HBU_CPU_ONLY);
    to->indexData->indexBuffer->writeData(0, indices.size() * sizeof(uint32), indices.data(), true);
    return true;
}

StaticObjectFields::StaticObjectFields()
{
}

StaticObjectFields::~StaticObjectFields()
{
    for (auto& layer : m_layers)
    {
        for (FieldMap& fields : layer.second)
        {
            for (auto& entry : fields) { this->DestroyGeometry(entry.second); }
        }
    }
}

std::string StaticObjectFields::FindObstacle(MeshPtr const& mesh)
{
    for (SubMesh* submesh : mesh->getSubMeshes())
    {
        const VertexData* vertices = submesh->useSharedVertices ? mesh->sharedVertexData : submesh->vertexData;
        if (submesh->operationType != RenderOperation::OT_TRIANGLE_LIST)
            return "not made of a list of triangles";
        if (vertices == nullptr || vertices->vertexCount == 0)
            return "no vertices";

        // StaticGeometry goes through the buffers by number
        const auto& bindings = vertices->vertexBufferBinding->getBindings();
        if (bindings.empty() || bindings.rbegin()->first != bindings.size() - 1)
            return "unused vertex buffer numbers";

        for (VertexElement const& element : vertices->vertexDeclaration->getElements())
        {
            const VertexElementSemantic semantic = element.getSemantic();
            const bool has_to_be_rotated = semantic == VES_POSITION || semantic == VES_NORMAL || semantic == VES_TANGENT || semantic == VES_BINORMAL;
            if (has_to_be_rotated && element.getType() != VET_FLOAT3 && element.getType() != VET_FLOAT4)
                return "packed vertices";
        }
    }
    return "";
}

bool StaticObjectFields::Add(TerrainEditorObject* object, Entity* entity)
{
    std::vector<MeshPtr> meshes = { entity->getMesh() };
    if (entity->getMesh()->hasManualLodLevel())
    {
        for (ushort i = 1; i < entity->getMesh()->getNumLodLevels(); i++) { meshes.push_back(entity->getManualLodLevel(i - 1)->getMesh()); }
    }
    for (MeshPtr const& mesh : meshes)
    {
        auto found = m_obstacles.find(mesh->getName());
        if (found == m_obstacles.end())
        {
            found = m_obstacles.emplace(mesh->getName(), FindObstacle(mesh)).first;
            if (!found->second.empty())
            {
                LOG(fmt::format("[RoR|Terrain] Static terrain objects: '{}' is drawn on its own ({})", mesh->getName(), found->second));
            }
        }
        if (!found->second.empty())
            return false;
    }

    const AxisAlignedBox bounds = entity->getWorldBoundingBox(/*derive:*/true);
    if (!bounds.isFinite())
        return false;

    const LayerKey key(static_cast<int>(entity->getRenderingDistance()), entity->getCastShadows());
    Layer& layer = m_layers[key];
    layer.resize(NUM_FIELD_SIZES);
    const Vector3 centre = bounds.getCenter();
    Field* part = nullptr;
    for (size_t size = 0; size < NUM_FIELD_SIZES; size++)
    {
        const float edge = FIELD_SIZES[size].edge;
        Field& field = layer[size][FieldIndex(Math::IFloor(centre.x / edge), Math::IFloor(centre.z / edge))];
        field.bounds.merge(bounds);
        field.is_new = true;
        if (part == nullptr)
        {
            field.members.push_back({ object, entity, object->static_object_node->getParentSceneNode() });
        }
        else if (std::find(field.parts.begin(), field.parts.end(), part) == field.parts.end())
        {
            field.parts.push_back(part);
        }
        part = &field;
    }
    entity->setVisible(false);
    return true;
}

void StaticObjectFields::Build()
{
    Timer timer;
    m_num_bytes = 0;
    for (auto& layer : m_layers)
    {
        for (size_t size = 0; size < NUM_FIELD_SIZES; size++)
        {
            for (auto& entry : layer.second[size])
            {
                if (entry.second.is_new)
                {
                    this->BuildField(layer.first, size, entry.second);
                }
            }
        }
    }
    const size_t num_sources = m_sources.size();
    m_sources.clear();
    m_obstacles.clear();

    // Counted afterwards: what OGRE refused is in the scene again
    size_t num_objects = 0;
    std::vector<size_t> num_fields(NUM_FIELD_SIZES, 0);
    for (auto const& layer : m_layers)
    {
        for (size_t size = 0; size < NUM_FIELD_SIZES; size++)
        {
            for (auto const& entry : layer.second[size])
            {
                num_objects += entry.second.members.size();
                num_fields[size] += (entry.second.geometry != nullptr) ? 1 : 0;
            }
        }
    }
    LOG(fmt::format("[RoR|Terrain] Static terrain objects: {} objects of {} meshes are drawn in {} small, {} medium and {} large fields, {} MB built in {} ms",
        num_objects, num_sources, num_fields[0], num_fields[1], num_fields[2], m_num_bytes / (1024 * 1024), timer.getMilliseconds()));
}

void StaticObjectFields::BuildField(LayerKey const& key, size_t size, Field& field)
{
    field.is_new = false;
    this->DestroyGeometry(field);

    if (size == 0)
    {
        std::vector<Member const*> members;
        this->CollectMembers(field, members);
        if (!members.empty() && !this->BuildGeometry(key, size, field, members))
        {
            for (Member const& member : field.members) { ReturnToScene(member); }
            field.members.clear();
        }
        return;
    }

    // Not worth the memory if the objects disappear soon after it would replace its parts
    const bool is_seen_far = key.first == 0 || key.first > 2.f * FIELD_SIZES[size].distance;
    if (is_seen_far && field.parts.size() > 1)
    {
        std::vector<Member const*> members;
        this->CollectMembers(field, members);
        if (!members.empty())
        {
            this->BuildGeometry(key, size, field, members);
        }
    }
}

bool StaticObjectFields::BuildGeometry(LayerKey const& key, size_t size, Field& field, std::vector<Member const*> const& members)
{
    const std::string name = fmt::format("StaticObjects/{}/{}", static_cast<void*>(this), m_next_id++);
    field.geometry = TerrainObjectManager::CreateFarGeometry(name, field.bounds, key.second, [&](StaticGeometry* geometry)
        {
            geometry->setRenderingDistance(static_cast<float>(key.first)); // Already scaled by gfx_lod_range
            for (Member const* member : members)
            {
                SceneNode* node = member->object->static_object_node;
                node->_update(/*updateChildren=*/false, /*parentHasChanged=*/true);
                const Vector3 scale = node->_getDerivedScale();
                Source const& source = this->GetSource(member->entity, std::max({ std::abs(scale.x), std::abs(scale.y), std::abs(scale.z) }), FIELD_SIZES[size].distance);
                m_num_bytes += source.num_bytes;
                geometry->addEntity(source.entity, node->_getDerivedPosition(), node->_getDerivedOrientation(), scale);
            }
        });
    return field.geometry != nullptr;
}

ushort StaticObjectFields::GetLodIndex(MeshPtr const& mesh, float scale, float distance)
{
    if (distance <= 0.f || mesh->getNumLodLevels() < 2)
        return 0;

    // What OGRE would choose for an entity. See `GfxScene::UpdateScene()` for the range
    const float range = Math::Clamp(App::gfx_lod_range->getFloat(), 0.1f, 10.f);
    const float square_distance = Math::Sqr(distance / range);
    if (dynamic_cast<const DistanceLodStrategyBase*>(mesh->getLodStrategy()) != nullptr)
        return mesh->getLodIndex(square_distance);

    if (dynamic_cast<const PixelCountLodStrategyBase*>(mesh->getLodStrategy()) != nullptr)
    {
        const Camera* camera = App::GetCameraManager()->GetCamera();
        if (camera->getViewport() == nullptr)
            return 0;
        const Matrix4& projection = camera->getProjectionMatrix();
        float value = 0.25f * Math::PI * Math::Sqr(mesh->getBoundingSphereRadius() * scale) * projection[0][0] * projection[1][1] / square_distance;
        if (dynamic_cast<const AbsolutePixelCountLodStrategy*>(mesh->getLodStrategy()) != nullptr)
        {
            value *= static_cast<float>(camera->getViewport()->getActualWidth()) * camera->getViewport()->getActualHeight();
        }
        return mesh->getLodIndex(value);
    }
    return 0;
}

StaticObjectFields::Source const& StaticObjectFields::GetSource(Entity* entity, float scale, float distance)
{
    ushort lod = GetLodIndex(entity->getMesh(), scale, distance);
    if (lod > 0 && entity->getMesh()->hasManualLodLevel())
    {
        entity = entity->getManualLodLevel(lod - 1);
        lod = 0;
    }

    std::string key = fmt::format("{}|{}", entity->getMesh()->getName(), lod);
    for (SubEntity* part : entity->getSubEntities()) { key += "|" + part->getMaterialName(); }
    std::unique_ptr<Source>& source = m_sources[key];
    if (source == nullptr)
    {
        SceneManager* scene_manager = App::GetGfxScene()->GetSceneManager();
        std::unique_ptr<Source> new_source(new Source());
        new_source->mesh = MeshManager::getSingleton().createManual(
            fmt::format("StaticObjects/{}/{}", static_cast<void*>(this), m_next_id++), ResourceGroupManager::INTERNAL_RESOURCE_GROUP_NAME);
        std::vector<MaterialPtr> materials;
        for (SubEntity* part : entity->getSubEntities())
        {
            SubMesh* from = part->getSubMesh();
            SubMesh* to = new_source->mesh->createSubMesh();
            const size_t index = new_source->mesh->getNumSubMeshes() - 1;
            if (CopySubMesh(from, (lod == 0) ? from->indexData : from->mLodFaceList[lod - 1], to, m_memory))
            {
                to->setMaterialName(part->getMaterial()->getName(), part->getMaterial()->getGroup());
                materials.push_back(part->getMaterial());
                new_source->num_bytes += to->indexData->indexBuffer->getSizeInBytes();
                for (auto const& binding : to->vertexData->vertexBufferBinding->getBindings()) { new_source->num_bytes += binding.second->getSizeInBytes(); }
            }
            else
            {
                new_source->mesh->destroySubMesh(static_cast<ushort>(index));
            }
        }
        new_source->mesh->_setBounds(entity->getMesh()->getBounds());
        new_source->mesh->load();
        new_source->entity = scene_manager->createEntity(new_source->mesh);
        for (size_t i = 0; i < materials.size(); i++) { new_source->entity->getSubEntity(i)->setMaterial(materials[i]); }
        source = std::move(new_source);
    }
    return *source;
}

void StaticObjectFields::CollectMembers(Field const& field, std::vector<Member const*>& members) const
{
    for (Member const& member : field.members) { members.push_back(&member); }
    for (Field const* part : field.parts) { this->CollectMembers(*part, members); }
}

void StaticObjectFields::DestroyGeometry(Field& field)
{
    if (field.geometry != nullptr)
    {
        App::GetGfxScene()->GetSceneManager()->destroyStaticGeometry(field.geometry);
        field.geometry = nullptr;
    }
    field.is_in_scene = false;
    field.is_far = false;
}

void StaticObjectFields::SetInScene(Field& field, bool is_in_scene)
{
    if (field.geometry != nullptr && field.is_in_scene != is_in_scene)
    {
        TerrainObjectManager::SetInScene(field.geometry, is_in_scene);
        field.is_in_scene = is_in_scene;
    }
}

void StaticObjectFields::HideParts(Field& field)
{
    for (Field* part : field.parts)
    {
        this->SetInScene(*part, false);
        part->is_far = false;
        this->HideParts(*part);
    }
}

void StaticObjectFields::UpdateField(LayerKey const& key, size_t size, Field& field, Vector3 const& camera_position, float view_distance)
{
    if (size > 0)
    {
        const float distance = FIELD_SIZES[size].distance * view_distance + (field.is_far ? -DISTANCE_HYSTERESIS : DISTANCE_HYSTERESIS);
        const float camera_distance = field.bounds.distance(camera_position);
        const bool is_far = field.geometry != nullptr && camera_distance > distance;
        this->SetInScene(field, is_far && (key.first == 0 || camera_distance < key.first)); // OGRE would measure to its centre
        if (is_far && !field.is_far)
        {
            this->HideParts(field);
        }
        field.is_far = is_far;
        if (!is_far)
        {
            for (Field* part : field.parts) { this->UpdateField(key, size - 1, *part, camera_position, view_distance); }
        }
        return;
    }
    this->SetInScene(field, true);
}

void StaticObjectFields::Update(Vector3 const& camera_position, float view_distance)
{
    for (auto& layer : m_layers)
    {
        for (auto& entry : layer.second.back()) { this->UpdateField(layer.first, NUM_FIELD_SIZES - 1, entry.second, camera_position, view_distance); }
    }
}

void StaticObjectFields::ShowAll()
{
    for (auto& layer : m_layers)
    {
        for (size_t size = 0; size < NUM_FIELD_SIZES; size++)
        {
            for (auto& entry : layer.second[size])
            {
                this->SetInScene(entry.second, size == 0);
                entry.second.is_far = false;
            }
        }
    }
}

void StaticObjectFields::ReturnToScene(Member const& member)
{
    member.entity->setVisible(true);
    member.object->static_geometry_baked = false;
    if (member.object->static_object_node->getParent() == nullptr)
    {
        member.parent_node->addChild(member.object->static_object_node);
    }
}

void StaticObjectFields::Remove(TerrainEditorObject* object)
{
    for (auto& layer : m_layers)
    {
        for (auto& entry : layer.second.front())
        {
            Field& field = entry.second;
            const size_t before = field.members.size();
            field.members.erase(std::remove_if(field.members.begin(), field.members.end(), [object](Member const& member)
                {
                    if (member.object != object)
                        return false;
                    ReturnToScene(member);
                    return true;
                }), field.members.end());
            if (field.members.size() == before)
                continue;

            this->BuildField(layer.first, 0, field);

            // Not worth the time while somebody is editing: from now on, their parts are drawn in the distance, too
            Field const* part = &field;
            for (size_t size = 1; size < NUM_FIELD_SIZES; size++)
            {
                for (auto& larger : layer.second[size])
                {
                    if (std::find(larger.second.parts.begin(), larger.second.parts.end(), part) != larger.second.parts.end())
                    {
                        this->DestroyGeometry(larger.second);
                        part = &larger.second;
                        break;
                    }
                }
            }
        }
    }
    m_sources.clear();
}

void StaticObjectFields::Find(Ray const& ray, std::vector<std::pair<Real, MovableObject*>>& results) const
{
    for (auto const& layer : m_layers)
    {
        for (auto const& entry : layer.second.front())
        {
            if (!ray.intersects(entry.second.bounds).first)
                continue;
            for (Member const& member : entry.second.members)
            {
                const std::pair<bool, Real> hit = ray.intersects(member.entity->getWorldBoundingBox(/*derive:*/true));
                if (hit.first && !member.entity->isInScene())
                {
                    results.push_back(std::make_pair(hit.second, member.entity));
                }
            }
        }
    }
}

void StaticObjectFields::Queue(Camera* camera, RenderQueue* queue, VisibleObjectsBoundsInfo* bounds)
{
    for (auto const& layer : m_layers)
    {
        for (auto const& entry : layer.second.front())
        {
            if (entry.second.geometry == nullptr)
                continue;
            for (auto const& region : entry.second.geometry->getRegions())
            {
                if (camera->isVisible(region.second->getWorldBoundingBox(true)))
                {
                    queue->processVisibleObject(region.second, camera, false, bounds);
                }
            }
        }
    }
}
