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

#include "TerrainPicker.h"

#include "Actor.h"
#include "ActorManager.h"
#include "CameraManager.h"
#include "GameContext.h"
#include "ProceduralRoad.h"
#include "RailTrack.h"
#include "Terrain.h"
#include "TerrainGeometryManager.h"

#include <OgreTerrainGroup.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <vector>

using namespace RoR;
using Ogre::Vector3;

static const float TOLERANCE_PIXELS = 6.f;   //!< For thin things like poles and wires
static const float GROUND_TOLERANCE = 0.3f;  //!< Meters; flat objects may lie slightly below the ground

typedef std::vector<Vector3> TriangleList; //!< 3 corners each

struct Candidate
{
    TerrainPick                pick;
    Ogre::AxisAlignedBox       box;
    Ogre::Affine3              to_local;
    std::vector<Ogre::MeshPtr> meshes; //!< Empty: the box itself is the target
};

static Ogre::Affine3 GetTreeTransform(TObjTreeInstance const& tree)
{
    const float height = App::GetGameContext()->GetTerrain()->getHeightAt(tree.x, tree.z);
    Ogre::Affine3 transform;
    transform.makeTransform(Vector3(tree.x, height, tree.z), Vector3(tree.scale, tree.scale, tree.scale),
        Ogre::Quaternion(Ogre::Degree(tree.yaw), Vector3::UNIT_Y));
    return transform;
}

TerrainEditorBox TerrainPicker::GetObjectBox(TerrainEditorObjectPtr const& object)
{
    TerrainEditorBox result;
    if (object->static_object_node)
    {
        for (Ogre::MovableObject* movable : object->static_object_node->getAttachedObjects())
        {
            if (movable->getMovableType() == Ogre::MOT_ENTITY)
            {
                result.box.merge(movable->getBoundingBox());
            }
        }
        result.transform = object->static_object_node->_getFullTransform();
    }
    else
    {
        const ActorPtr& actor = App::GetGameContext()->GetActorManager()->GetActorById(object->actor_instance_id);
        if (actor != ActorManager::ACTORPTR_NULL)
        {
            result.box = actor->ar_bounding_box;
        }
    }

    if (!result.box.isFinite())
    {
        const Vector3 half(1.f, 1.f, 1.f);
        result.box = Ogre::AxisAlignedBox(object->getPosition() - half, object->getPosition() + half);
        result.transform = Ogre::Affine3::IDENTITY;
    }
    return result;
}

TerrainEditorBox TerrainPicker::GetTreeBox(TerrainObjectManager::PaintedTree const& tree)
{
    TerrainEditorBox result;
    Ogre::Entity* entity = App::GetGameContext()->GetTerrain()->getObjectManager()->GetTreeEntity(tree.def.mesh);
    if (entity)
    {
        result.box = entity->getBoundingBox();
        result.transform = GetTreeTransform(tree.def);
    }
    return result;
}

static bool IsVehicle(TerrainEditorObjectPtr const& object) { return object->special_object_type != TObjSpecialObject::NONE; }

static std::vector<Candidate> CollectCandidates(bool only_objects)
{
    std::vector<Candidate> candidates;
    TerrainObjectManager* objects = App::GetGameContext()->GetTerrain()->getObjectManager();

    TerrainEditorObjectPtrVec const& list = objects->GetEditorObjects();
    for (int i = 0; i < static_cast<int>(list.size()); i++)
    {
        if (IsSwitch(list[i]->name) || (only_objects && IsVehicle(list[i])))
            continue; // The turnout itself is meant

        const TerrainEditorBox bounds = TerrainPicker::GetObjectBox(list[i]);
        Candidate candidate;
        candidate.pick.object_id = i;
        candidate.box = bounds.box;
        candidate.to_local = bounds.transform.inverse();
        if (list[i]->static_object_node)
        {
            for (Ogre::MovableObject* movable : list[i]->static_object_node->getAttachedObjects())
            {
                if (movable->getMovableType() != Ogre::MOT_ENTITY)
                    continue;

                Ogre::Entity* entity = static_cast<Ogre::Entity*>(movable);
                if (entity->hasSkeleton())
                {
                    candidate.meshes.clear(); // Animated, the mesh is somewhere else than its data
                    break;
                }
                candidate.meshes.push_back(entity->getMesh());
            }
        }
        candidates.push_back(candidate);
    }
    if (only_objects)
        return candidates;

    for (auto const& tree : objects->GetPaintedTrees())
    {
        const TerrainEditorBox bounds = TerrainPicker::GetTreeBox(tree.second);
        if (!bounds.box.isFinite())
            continue;

        Candidate candidate;
        candidate.pick.tree_id = tree.first;
        candidate.box = bounds.box;
        candidate.to_local = bounds.transform.inverse();
        candidate.meshes.push_back(objects->GetTreeEntity(tree.second.def.mesh)->getMesh());
        candidates.push_back(candidate);
    }
    ProceduralManagerPtr roads = App::GetGameContext()->GetTerrain()->getProceduralManager();
    for (int i = 0; i < roads->getNumObjects(); i++)
    {
        ProceduralObjectPtr road = roads->getObject(i);
        if (!road->road || !road->road->getMesh())
            continue;

        Candidate candidate;
        candidate.pick.road = road;
        candidate.box = road->road->getMesh()->getBounds();
        candidate.to_local = Ogre::Affine3::IDENTITY;
        candidate.meshes.push_back(road->road->getMesh());
        candidates.push_back(candidate);
    }
    return candidates;
}

static TriangleList ReadTriangles(Ogre::MeshPtr const& mesh)
{
    TriangleList triangles;
    for (Ogre::SubMesh* submesh : mesh->getSubMeshes())
    {
        Ogre::VertexData* vertex_data = submesh->useSharedVertices ? mesh->sharedVertexData : submesh->vertexData;
        Ogre::IndexData* index_data = submesh->indexData;
        if (submesh->operationType != Ogre::RenderOperation::OT_TRIANGLE_LIST || !vertex_data || !index_data->indexBuffer)
            continue;

        const Ogre::VertexElement* element = vertex_data->vertexDeclaration->findElementBySemantic(Ogre::VES_POSITION);
        if (!element || element->getType() != Ogre::VET_FLOAT3)
            continue;

        // `readData()`, because mesh buffers are write-only and some renderers can't lock them for reading
        Ogre::HardwareVertexBufferSharedPtr vertex_buffer = vertex_data->vertexBufferBinding->getBuffer(element->getSource());
        const size_t vertex_size = vertex_buffer->getVertexSize();
        std::vector<Ogre::uchar> vertices(vertex_buffer->getSizeInBytes());
        vertex_buffer->readData(0, vertices.size(), vertices.data());
        std::vector<Vector3> positions(vertex_data->vertexCount);
        for (size_t i = 0; i < positions.size(); i++)
        {
            float* data;
            element->baseVertexPointerToElement(&vertices[(vertex_data->vertexStart + i) * vertex_size], &data);
            positions[i] = Vector3(data[0], data[1], data[2]);
        }

        const bool is_32bit = index_data->indexBuffer->getType() == Ogre::HardwareIndexBuffer::IT_32BIT;
        std::vector<Ogre::uchar> indices(index_data->indexBuffer->getSizeInBytes());
        index_data->indexBuffer->readData(0, indices.size(), indices.data());
        auto get_index = [&](size_t i) -> size_t
        {
            i += index_data->indexStart;
            return is_32bit ? reinterpret_cast<const Ogre::uint32*>(indices.data())[i] : reinterpret_cast<const Ogre::uint16*>(indices.data())[i];
        };
        for (size_t i = 0; i + 2 < index_data->indexCount; i += 3)
        {
            const size_t a = get_index(i), b = get_index(i + 1), c = get_index(i + 2);
            if (a < positions.size() && b < positions.size() && c < positions.size())
            {
                triangles.push_back(positions[a]);
                triangles.push_back(positions[b]);
                triangles.push_back(positions[c]);
            }
        }
    }
    return triangles;
}

TerrainPicker::ScreenRectangle::ScreenRectangle(Ogre::Vector2 const& min, Ogre::Vector2 const& max, Ogre::Vector2 const& screen_size):
    m_min(min), m_max(max), m_screen_size(screen_size)
{
    Ogre::Camera* camera = App::GetCameraManager()->GetCamera();
    m_view_projection = camera->getProjectionMatrix() * camera->getViewMatrix();
    m_eye = camera->getDerivedPosition();
}

bool TerrainPicker::ScreenRectangle::Contains(Vector3 const& place, float height) const
{
    const Ogre::Vector4 clip = m_view_projection * Ogre::Vector4(place.x, place.y, place.z, 1.f);
    if (clip.w <= 0.1f)
        return false; // Behind the camera
    const float x = (clip.x / clip.w + 1.f) * 0.5f * m_screen_size.x, y = (1.f - clip.y / clip.w) * 0.5f * m_screen_size.y;
    if (x < m_min.x || x > m_max.x || y < m_min.y || y > m_max.y)
        return false;

    // The top counts: the middle of flat objects may be below the ground
    const Vector3 path = place + Vector3(0.f, height, 0.f) - m_eye;
    const Ogre::TerrainGroup::RayResult hill =
        App::GetGameContext()->GetTerrain()->getGeometryManager()->getTerrainGroup()->rayIntersects(Ogre::Ray(m_eye, path.normalisedCopy()));
    return !hill.hit || m_eye.distance(hill.position) >= path.length() - GROUND_TOLERANCE;
}

TerrainSelection TerrainPicker::PickInRectangle(ScreenRectangle const& rectangle, bool only_objects)
{
    TerrainSelection found;
    auto contains_box = [&rectangle](TerrainEditorBox const& bounds)
    {
        return bounds.box.isFinite() && rectangle.Contains(bounds.transform * bounds.box.getCenter(), bounds.box.getHalfSize().length() * 0.5f);
    };
    TerrainObjectManager* objects = App::GetGameContext()->GetTerrain()->getObjectManager();
    for (TerrainEditorObjectPtr const& object : objects->GetEditorObjects())
    {
        if (!IsSwitch(object->name) && !(only_objects && IsVehicle(object)) && contains_box(GetObjectBox(object))) { found.objects.push_back({ object }); }
    }
    if (only_objects)
        return found;

    for (auto const& tree : objects->GetPaintedTrees())
    {
        if (contains_box(GetTreeBox(tree.second))) { found.trees.push_back({ tree.first, tree.second.def, tree.second.def }); }
    }
    ProceduralManagerPtr roads = App::GetGameContext()->GetTerrain()->getProceduralManager();
    for (int i = 0; i < roads->getNumObjects(); i++)
    {
        static const float HEIGHT = 0.5f;

        const ProceduralObjectPtr road = roads->getObject(i);
        std::map<int, std::vector<TerrainRoadBuilder::Segment>> pieces;
        for (TerrainRoadBuilder::Segment const& segment : TerrainRoadBuilder::GetSegments(road)) { pieces[segment.point_index].push_back(segment); }
        for (auto const& piece : pieces)
        {
            TerrainRoadBuilder::Segment const& middle = piece.second[piece.second.size() / 2];
            const Vector3 place = (piece.second.size() % 2 == 0) ? middle.start : (middle.start + middle.end) * 0.5f;
            if (rectangle.Contains(place, HEIGHT)) { found.road_pieces.push_back({ { road, piece.first }, piece.second }); }
        }
    }
    return found;
}

TerrainPick TerrainPicker::Pick(Ogre::Vector2 const& mouse, Ogre::Vector2 const& screen_size, bool only_objects)
{
    const std::vector<Candidate> candidates = CollectCandidates(only_objects);
    std::map<Ogre::Mesh*, TriangleList> triangle_cache; // Trees share a few meshes

    // Exactly under the mouse first, then around it
    std::vector<Ogre::Vector2> points = { mouse };
    for (int i = 0; i < 8; i++)
    {
        const float angle = Ogre::Math::TWO_PI * i / 8.f;
        points.push_back(mouse + Ogre::Vector2(std::cos(angle), std::sin(angle)) * TOLERANCE_PIXELS);
    }

    TerrainPick ground_pick;
    for (Ogre::Vector2 const& point : points)
    {
        const Ogre::Ray ray = App::GetCameraManager()->GetCamera()->getCameraToViewportRay(point.x / screen_size.x, point.y / screen_size.y);
        float nearest = std::numeric_limits<float>::max();
        const Ogre::TerrainGroup::RayResult ground =
            App::GetGameContext()->GetTerrain()->getGeometryManager()->getTerrainGroup()->rayIntersects(ray);
        if (ground.hit)
        {
            nearest = ray.getOrigin().distance(ground.position) + GROUND_TOLERANCE;
            if (&point == &points.front())
            {
                ground_pick.is_ground = true;
                ground_pick.position = ground.position;
            }
        }

        // The local direction keeps the scale, so distances along the ray are the same as in the world
        struct BoxHit { float distance; Candidate const* candidate; Ogre::Ray local_ray; };
        std::vector<BoxHit> box_hits;
        for (Candidate const& candidate : candidates)
        {
            const Ogre::Ray local_ray(candidate.to_local * ray.getOrigin(), candidate.to_local.linear() * ray.getDirection());
            const Ogre::RayTestResult hit = local_ray.intersects(candidate.box);
            if (hit.first && hit.second < nearest)
            {
                box_hits.push_back({hit.second, &candidate, local_ray});
            }
        }
        std::sort(box_hits.begin(), box_hits.end(), [](BoxHit const& a, BoxHit const& b) { return a.distance < b.distance; });

        TerrainPick result;
        bool found = false;
        for (BoxHit const& box_hit : box_hits)
        {
            if (box_hit.distance >= nearest)
                break; // Everything else is farther away

            if (box_hit.candidate->meshes.empty())
            {
                if (box_hit.distance > 0.f) // Else the camera is inside
                {
                    nearest = box_hit.distance;
                    result = box_hit.candidate->pick;
                    found = true;
                }
                continue;
            }
            for (Ogre::MeshPtr const& mesh : box_hit.candidate->meshes)
            {
                auto cached = triangle_cache.find(mesh.get());
                if (cached == triangle_cache.end())
                {
                    cached = triangle_cache.insert({mesh.get(), ReadTriangles(mesh)}).first;
                }
                TriangleList const& triangles = cached->second;
                for (size_t i = 0; i < triangles.size(); i += 3)
                {
                    const Ogre::RayTestResult hit = Ogre::Math::intersects(box_hit.local_ray, triangles[i], triangles[i + 1], triangles[i + 2]);
                    if (hit.first && hit.second < nearest)
                    {
                        nearest = hit.second;
                        result = box_hit.candidate->pick;
                        found = true;
                    }
                }
            }
        }
        if (found)
        {
            result.position = ray.getPoint(nearest);
            return result;
        }
    }
    return ground_pick;
}
