/*
    This source file is part of Rigs of Rods
    Copyright 2005-2012 Pierre-Michel Ricordel
    Copyright 2007-2012 Thomas Fischer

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
/// @author Thomas Fischer (thomas{AT}thomasfischer{DOT}biz)
/// @date   1st of May 2010

#include "MeshObject.h"

#include "Actor.h"
#include "Application.h"
#include "GfxScene.h"
#include "Terrain.h"

#include <OgreMeshLodGenerator.h>
#include <OgreLodConfig.h>

#include <algorithm>
#include <set>

using namespace Ogre;
using namespace RoR;

MeshObject::MeshObject(Ogre::String meshName, Ogre::String entityRG, Ogre::String entityName, Ogre::SceneNode *m_scene_node)
    : m_scene_node(m_scene_node), m_entity(nullptr), m_cast_shadows(true)
{
    this->createEntity(meshName, entityRG, entityName);
}

void MeshObject::setMaterialName(Ogre::String m)
{
    if (m_entity)
    {
        m_entity->setMaterialName(m);
    }
}

void MeshObject::setCastShadows(bool b)
{
    m_cast_shadows = b;
    if (m_scene_node && m_scene_node->numAttachedObjects())
    {
        m_scene_node->getAttachedObject(0)->setCastShadows(b);
    }
}

void MeshObject::setVisible(bool b)
{
    // Workaround: if the scenenode is not used (entity not attached) for some reason, try hiding the entity directly.
    if (m_scene_node && m_scene_node->getAttachedObjects().size() > 0)
        m_scene_node->setVisible(b);
    else if (m_entity)
        m_entity->setVisible(b);
}

bool MeshObject::AttachLodMeshes(Ogre::MeshPtr mesh)
{
    // Looks for the files only once. Handles are never used again
    static std::set<Ogre::ResourceHandle> known_meshes;
    if (!known_meshes.insert(mesh->getHandle()).second)
        return mesh->hasManualLodLevel();

    String basename, ext;
    StringUtil::splitBaseFilename(mesh->getName(), basename, ext);
    Ogre::LodConfig config(mesh);

    // the classic LODs
    FileInfoListPtr files = ResourceGroupManager::getSingleton().findResourceFileInfo(mesh->getGroup(), basename + "_lod*.mesh");
    for (FileInfoList::iterator iterFiles = files->begin(); iterFiles != files->end(); ++iterFiles)
    {
        String format = basename + "_lod%d.mesh";
        int i = -1;
        int r = sscanf(iterFiles->filename.c_str(), format.c_str(), &i);

        if (r <= 0 || i < 0)
            continue;

        float distance = 3;

        // we need to tune this according to our sightrange
        if (App::gfx_sight_range->getInt() > Terrain::UNLIMITED_SIGHTRANGE)
        {
            // unlimited
            if (i == 1)
                distance = 200;
            else if (i == 2)
                distance = 600;
            else if (i == 3)
                distance = 2000;
            else if (i == 4)
                distance = 5000;
        }
        else
        {
            // limited
            int sightrange = App::gfx_sight_range->getInt();
            if (i == 1)
                distance = std::max(20.0f, sightrange * 0.1f);
            else if (i == 2)
                distance = std::max(20.0f, sightrange * 0.2f);
            else if (i == 3)
                distance = std::max(20.0f, sightrange * 0.3f);
            else if (i == 4)
                distance = std::max(20.0f, sightrange * 0.4f);
        }
        config.createManualLodLevel(distance, iterFiles->filename);
    }

    // the custom LODs
    FileInfoListPtr files2 = ResourceGroupManager::getSingleton().findResourceFileInfo(mesh->getGroup(), basename + "_clod_*.mesh");
    for (FileInfoList::iterator iterFiles = files2->begin(); iterFiles != files2->end(); ++iterFiles)
    {
        // and custom LODs
        String format = basename + "_clod_%d.mesh";
        int i = -1;
        int r = sscanf(iterFiles->filename.c_str(), format.c_str(), &i);
        if (r <= 0 || i < 0)
            continue;

        config.createManualLodLevel(i, iterFiles->filename);
    }

    if (config.levels.empty())
        return false;

    // The files come sorted by name ('_clod_110' before '_clod_45'), but OGRE needs the nearest first
    std::sort(config.levels.begin(), config.levels.end(),
        [](LodLevel const& a, LodLevel const& b) { return a.distance < b.distance; });
    LOG(fmt::format("[RoR|LOD] mesh '{}' (group '{}') has {} LOD meshes", mesh->getName(), mesh->getGroup(), config.levels.size()));
    Ogre::MeshLodGenerator::getSingleton().generateLodLevels(config); // Only notes them, nothing is generated
    mesh->_dirtyState(); // Entities which exist already (previews in the terrain editor) have to look again
    return true;
}

void MeshObject::GenerateLodLevels(Ogre::MeshPtr mesh)
{
    // OGRE 14 MeshLodGenerator crashes (access violation, not catchable) on meshes it cannot handle.
    // Only let it work on plain triangle-list meshes, and log before the call so a crash names the mesh.
    bool lod_safe = true;
    for (unsigned short si = 0; si < mesh->getNumSubMeshes(); ++si)
    {
        Ogre::SubMesh* sub = mesh->getSubMesh(si);
        if (sub->operationType != Ogre::RenderOperation::OT_TRIANGLE_LIST
            || sub->indexData == nullptr || sub->indexData->indexCount < 3
            || sub->indexData->indexBuffer->getType() == Ogre::HardwareIndexBuffer::IT_32BIT // suspected crash cause in the OGRE 14 LOD generator (e.g. Desert Trails LJDT_VisitorMap)
            || (!sub->useSharedVertices && (sub->vertexData == nullptr || sub->vertexData->vertexCount == 0)))
        {
            lod_safe = false;
        }
    }
    if (mesh->getNumSubMeshes() == 0 || (mesh->sharedVertexData != nullptr && mesh->sharedVertexData->vertexCount == 0))
        lod_safe = false;

    // Automatic LODs only where they pay off: skip small meshes (dashboard needles, lights - the generator
    // crashed on the Tatra T813 't813_dash_light.mesh'). Fewer than 1000 vertices gain nothing from LODs.
    size_t total_verts = 0;
    auto inspect = [&](const Ogre::VertexData* vd)
    {
        if (!vd) return;
        total_verts += vd->vertexCount;
    };
    inspect(mesh->sharedVertexData);
    for (unsigned short si = 0; si < mesh->getNumSubMeshes(); ++si)
    {
        if (!mesh->getSubMesh(si)->useSharedVertices)
            inspect(mesh->getSubMesh(si)->vertexData);
    }
    const bool auto_lod_worth = (total_verts >= 1000);

    if (lod_safe && App::gfx_auto_lod->getBool() && auto_lod_worth)
    {
        LOG(fmt::format("[RoR|LOD] generating LOD levels for mesh '{}' (group '{}')", mesh->getName(), mesh->getGroup()));
        Ogre::MeshLodGenerator::getSingleton().generateAutoconfiguredLodLevels(mesh);
    }
    else if (!lod_safe)
    {
        LOG(fmt::format("[RoR|LOD] skipping LOD generation for mesh '{}': unsupported layout", mesh->getName()));
    }
}

void MeshObject::createEntity(Ogre::String meshName, Ogre::String entityRG, Ogre::String entityName)
{
    if (!m_scene_node)
        return;

    try
    {
        const bool is_loaded = Ogre::MeshManager::getSingleton().getByName(meshName, entityRG) != nullptr;
        m_mesh = Ogre::MeshManager::getSingleton().load(meshName, entityRG);

        // important: you need to add the LODs before creating the entity
        if (!AttachLodMeshes(m_mesh) && !is_loaded) // Else there are copies already, for example of flexbodies
        {
            GenerateLodLevels(m_mesh);
        }

        // now create an entity around the mesh and attach it to the scene graph
        m_entity = App::GetGfxScene()->GetSceneManager()->createEntity(entityName, meshName, entityRG);
        m_entity->setCastShadows(m_cast_shadows);

        m_scene_node->attachObject(m_entity);
        m_scene_node->setVisible(true);
    }
    catch (Ogre::Exception &e)
    {
        RoR::LogFormat("[RoR] Error creating entity of mesh '%s' (group: '%s'), message: %s",
                       meshName.c_str(), entityRG.c_str(), e.getFullDescription().c_str());
        return;
    }
}
