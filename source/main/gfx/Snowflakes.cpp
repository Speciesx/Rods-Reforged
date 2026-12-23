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

/// @file

#include "Snowflakes.h"

#include "Application.h"
#include "RainShelter.h"
#include "WetSurface.h"

#include <OgreSimpleRenderable.h>

#include <algorithm>
#include <cmath>
#include <random>
#include <vector>

using namespace Ogre;
using namespace RoR;

/// All flakes in one go
class Snowflakes::Renderable: public SimpleRenderable
{
public:
    Renderable(int num_flakes, float light_radius): m_radius(light_radius)
    {
        struct Vertex
        {
            float pos[3];
            float corner[4]; // See RoRSnowflakes_vp.glsl
        };

        std::vector<Vertex> vertices;
        std::vector<uint32> indices;
        vertices.reserve(num_flakes * 4);
        indices.reserve(num_flakes * 6);
        std::mt19937 generator;
        std::uniform_real_distribution<float> random(0.f, 1.f);
        const float BOXES[] = { SMALL_BOX, MIDDLE_BOX, LARGE_BOX, MIDDLE_BOX, LARGE_BOX, MIDDLE_BOX };
        for (int i = 0; i < num_flakes; i++)
        {
            const float box = BOXES[i % 6]; // Any number of flakes from the start has all of them
            const float x = random(generator);
            const float y = random(generator);
            const float z = random(generator);
            const float seed = random(generator);
            const uint32 first = static_cast<uint32>(vertices.size());
            vertices.push_back({ { x, y, z }, { 0.f, -1.f, box, seed } });
            vertices.push_back({ { x, y, z }, { 1.f, -1.f, box, seed } });
            vertices.push_back({ { x, y, z }, { 1.f,  1.f, box, seed } });
            vertices.push_back({ { x, y, z }, { 0.f,  1.f, box, seed } });
            for (uint32 corner : { 0, 1, 2, 0, 2, 3 })
            {
                indices.push_back(first + corner);
            }
        }

        m_vertex_data.reset(new VertexData());
        m_index_data.reset(new IndexData());
        size_t offset = m_vertex_data->vertexDeclaration->addElement(0, 0, VET_FLOAT3, VES_POSITION).getSize();
        m_vertex_data->vertexDeclaration->addElement(0, offset, VET_FLOAT4, VES_TEXTURE_COORDINATES, 0);
        m_vertex_data->vertexCount = vertices.size();
        HardwareVertexBufferPtr vertex_buffer = HardwareBufferManager::getSingleton().createVertexBuffer(
            sizeof(Vertex), vertices.size(), HardwareBuffer::HBU_STATIC_WRITE_ONLY);
        vertex_buffer->writeData(0, vertex_buffer->getSizeInBytes(), vertices.data(), true);
        m_vertex_data->vertexBufferBinding->setBinding(0, vertex_buffer);
        m_index_data->indexBuffer = HardwareBufferManager::getSingleton().createIndexBuffer(
            HardwareIndexBuffer::IT_32BIT, indices.size(), HardwareBuffer::HBU_STATIC_WRITE_ONLY);
        m_index_data->indexBuffer->writeData(0, m_index_data->indexBuffer->getSizeInBytes(), indices.data(), true);

        mRenderOp.operationType = RenderOperation::OT_TRIANGLE_LIST;
        mRenderOp.useIndexes = true;
        mRenderOp.vertexData = m_vertex_data.get();
        mRenderOp.indexData = m_index_data.get();
        this->setBoundingBox(AxisAlignedBox(Vector3(-m_radius), Vector3(m_radius)));
    }

    void SetNumFlakes(int num_flakes) { m_index_data->indexCount = num_flakes * 6; }

    Real getBoundingRadius() const override { return m_radius; }
    Real getSquaredViewDepth(const Camera*) const override { return 0.f; } // After all other transparent things, also glass

private:
    std::unique_ptr<VertexData> m_vertex_data;
    std::unique_ptr<IndexData>  m_index_data;
    float                       m_radius;
};

Snowflakes::Snowflakes(SceneManager* scene_manager): m_scene_manager(scene_manager)
{
}

Snowflakes::~Snowflakes()
{
    if (m_node != nullptr)
    {
        m_node->detachAllObjects();
        m_scene_manager->destroySceneNode(m_node);
    }
}

bool Snowflakes::IsSupported()
{
    return WetSurface::IsSupported(); // The same textures
}

bool Snowflakes::IsVisible() const
{
    return m_node != nullptr && m_renderable->isVisible();
}

void Snowflakes::Create()
{
    m_material = MaterialManager::getSingleton().getByName("RoR/Snowflakes");
    m_material->load();
    m_renderable.reset(new Renderable(static_cast<int>(FLAKES * MAX_DENSITY), LARGE_BOX));
    m_renderable->setMaterial(m_material);
    m_renderable->setCastShadows(false);
    m_renderable->setVisibilityFlags(DEPTHMAP_DISABLED);
    m_node = m_scene_manager->getRootSceneNode()->createChildSceneNode();
    m_node->attachObject(m_renderable.get());
}

void Snowflakes::Update(float dt, Vector3 const& camera_position, float snowfall, Kind const& kind, Vector3 const& wind,
    ColourValue const& light, float sea_height, RainShelter* shelter)
{
    const int num_flakes = static_cast<int>(FLAKES * std::min(m_density, MAX_DENSITY) * Math::Clamp(snowfall, 0.f, 1.f));
    const bool is_visible = m_enabled && num_flakes > 0 && shelter != nullptr && camera_position.y > sea_height;

    // How fast the flakes come towards the camera. Not when it jumps to another place
    const Vector3 way = camera_position - m_last_camera_position;
    m_last_camera_position = camera_position;
    Vector3 velocity = Vector3::ZERO;
    if (dt > 0.f && way.length() < 100.f * dt)
    {
        velocity = way / dt;
    }
    m_camera_velocity += (velocity - m_camera_velocity) * std::min(1.f, dt * 8.f);

    if (!is_visible)
    {
        if (m_node != nullptr) { m_renderable->setVisible(false); }
        return;
    }
    if (m_node == nullptr)
    {
        this->Create();
    }

    // Start again at zero where it makes no difference: the boxes repeat themselves, and speeds and frequencies in the shader
    // are multiples of 1/8 and 1/4. Big numbers would make the flakes jerk.
    const Vector3 speed(wind.x, -kind.fall_speed, wind.z);
    const float REPEAT = 2.f * LARGE_BOX;
    m_drift += speed * dt;
    m_drift.x = std::fmod(m_drift.x, REPEAT);
    m_drift.y = std::fmod(m_drift.y, REPEAT * 8.f);
    m_drift.z = std::fmod(m_drift.z, REPEAT);
    m_time = std::fmod(m_time + dt, 8.f * Math::PI);

    float fog_mode = 0.f; // See RoRSnowflakes_vp.glsl
    switch (m_scene_manager->getFogMode())
    {
    case FOG_EXP:    fog_mode = 1.f; break;
    case FOG_EXP2:   fog_mode = 2.f; break;
    case FOG_LINEAR: fog_mode = 3.f; break;
    default: break;
    }
    const Vector3 motion = (speed - m_camera_velocity) * SHUTTER;

    // Dark at night, there the lamps make them visible
    const ColourValue sky = light * 0.9f + ColourValue(0.05f, 0.055f, 0.065f);

    Pass* pass = m_material->getTechnique(0)->getPass(0);
    pass->getTextureUnitState(0)->setTexture(shelter->GetTexture());
    shelter->MarkUsed();
    GpuProgramParametersSharedPtr params = pass->getVertexProgramParameters();
    params->setNamedConstant("drift", Vector4(m_drift.x, m_drift.y, m_drift.z, m_time));
    params->setNamedConstant("motion", Vector4(motion.x, motion.y, motion.z, fog_mode));
    params->setNamedConstant("appearance", Vector4(kind.size, 0.9f, sea_height, 0.f));
    params->setNamedConstant("skyLight", Vector4(sky.r, sky.g, sky.b, 1.f));
    params->setNamedConstant("shelterArea", shelter->GetArea());

    m_node->setPosition(camera_position); // Finds the lamps around it
    m_renderable->SetNumFlakes(num_flakes);
    m_renderable->setVisible(true);
}

void Snowflakes::SetVehicle(SnowCover::State const* vehicle)
{
    if (!this->IsVisible())
        return;

    Pass* pass = m_material->getTechnique(0)->getPass(0);
    GpuProgramParametersSharedPtr params = pass->getVertexProgramParameters();
    if (vehicle == nullptr || vehicle->map == nullptr)
    {
        params->setNamedConstant("vehicleMap", Vector4::ZERO);
        pass->getTextureUnitState(1)->setTexture(pass->getTextureUnitState(0)->_getTexturePtr()); // Not used, but it has to be one
        return;
    }
    Vector4 rows[3];
    for (int i = 0; i < 3; i++)
    {
        const Real* row = vehicle->world_to_vehicle[i];
        rows[i] = Vector4(row[0], row[1], row[2], row[3]);
    }
    params->setNamedConstant("toVehicle", rows[0].ptr(), 3);
    params->setNamedConstant("vehicleMap", Vector4(1.f / vehicle->map_size, 0.f, 0.f, 0.f));
    pass->getTextureUnitState(1)->setTexture(vehicle->map);
}
