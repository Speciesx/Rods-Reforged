/*
    This source file is part of Rigs of Rods
    Copyright 2005-2012 Pierre-Michel Ricordel
    Copyright 2007-2012 Thomas Fischer
    Copyright 2013-2020 Petr Ohlidal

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

#include "TerrainObjectManager.h"

#include "Actor.h"
#include "Application.h"
#include "AutoPilot.h"
#include "CacheSystem.h"
#include "Collisions.h"
#include "Console.h"
#include "ContentManager.h"
#include "ErrorUtils.h"
#include "Language.h"
#include "GameContext.h"
#include "GfxScene.h"
#include "GUIManager.h"
#include "GUI_LoadingWindow.h"
#include "MeshObject.h"
#include "ODefFileFormat.h"
#include "PlatformUtils.h"
#include "ProceduralRoad.h"
#include "PropertyMaps.h"
#include "ScriptEngine.h"
#include "SoundScriptManager.h"
#include "TerrainGeometryManager.h"
#include "TerrainRoadBuilder.h"
#include "Terrain.h"
#include "Terrn2FileFormat.h"
#include "TObjFileFormat.h"
#include "Utils.h"
#include "WriteTextToTexture.h"
#include "RailTrack.h"
#include "RTSSManager.h"
#include "WetSurface.h"

// PagedGeometry
#include "TreeLoader2D.h"
#include "BatchPage.h"
#include "InstancedPage.h"
#include "GrassLoader.h"
#include "ImpostorPage.h"

#include <OgreLodStrategy.h>
#include <RTShaderSystem/OgreRTShaderSystem.h>
#include <Overlay/OgreFontManager.h>

#ifdef USE_ANGELSCRIPT
#    include "ExtinguishableFireAffector.h"
#endif // USE_ANGELSCRIPT

using namespace Ogre;
using namespace RoR;

using namespace Forests;


//workaround for pagedgeometry
inline float getTerrainHeight(Real x, Real z, void* unused = 0)
{
    return App::GetGameContext()->GetTerrain()->getHeightAt(x, z);
}

TerrainObjectManager::TerrainObjectManager(Terrain* terrainManager) :
    terrainManager(terrainManager),
    m_painted_grass(*this)
{
    m_terrn2_grouping_node = App::GetGfxScene()->GetSceneManager()->getRootSceneNode()->createChildSceneNode(fmt::format("Terrain: {}", terrainManager->GetDef()->name));

    m_procedural_manager = new ProceduralManager(m_terrn2_grouping_node->createChildSceneNode("Procedural Roads"));
}

TerrainObjectManager::~TerrainObjectManager()
{
    this->SetViewDistance(1.f); // The camera stays
    for (auto& entry : m_static_batches)
    {
        if (entry.second.geom)
            App::GetGfxScene()->GetSceneManager()->destroyStaticGeometry(entry.second.geom);
        if (entry.second.far_geom)
            App::GetGfxScene()->GetSceneManager()->destroyStaticGeometry(entry.second.far_geom);
    }
    m_static_batches.clear();
    m_procedural_manager->clearFarRoads(); // Scripts may hold the manager for longer than the scene exists

    for (MeshObject* mo : m_mesh_objects)
    {
        if (mo)
            delete mo;
    }

    for (auto geom : m_paged_geometry)
    {
        delete geom->getPageLoader();
        delete geom;
    }


    App::GetGfxScene()->GetSceneManager()->destroyAllEntities();

    App::GetGfxScene()->GetSceneManager()->destroySceneNode(m_terrn2_grouping_node);
}

void GenerateGridAndPutToScene(Ogre::Vector3 position)
{
    Ogre::ColourValue background_color(Ogre::ColourValue::White);
    Ogre::ColourValue grid_color(0.2f, 0.2f, 0.2f, 1.0f);

    Ogre::ManualObject* mo = new Ogre::ManualObject("ReferenceGrid");

    mo->begin("BaseWhiteNoLighting", Ogre::RenderOperation::OT_LINE_LIST);

    const float step = 1.0f;
    const size_t count = 50;
    unsigned int halfCount = count / 2;
    const float half = (step * count) / 2;
    const float y = 0;
    Ogre::ColourValue c;
    for (size_t i=0; i < count+1; i++)
    {
        if (i == halfCount)
            c = Ogre::ColourValue(1.f, 0.f, 0.f, 1.f);
        else
            c = grid_color;

        mo->position(-half, y, -half+(step*i));
        mo->colour(background_color);
        mo->position(0, y, -half+(step*i));
        mo->colour(c);
        mo->position(0, y, -half+(step*i));
        mo->colour(c);
        mo->position(half, y, -half+(step*i));
        mo->colour(background_color);

        if (i == halfCount)
            c = Ogre::ColourValue(0,0,1,1.0f);
        else
            c = grid_color;

        mo->position(-half+(step*i), y, -half);
        mo->colour(background_color);
        mo->position(-half+(step*i), y, 0);
        mo->colour(c);
        mo->position(-half+(step*i), y, 0);
        mo->colour(c);
        mo->position(-half+(step*i), y, half);
        mo->colour(background_color);
    }

    mo->end();
    mo->setCastShadows(false);
    Ogre::SceneNode *n = App::GetGameContext()->GetTerrain()->getObjectManager()->getGroupingSceneNode()->createChildSceneNode();
    n->setPosition(position);
    n->attachObject(mo);
    n->setVisible(true);
}

void TerrainObjectManager::LoadTObjFile(Ogre::String tobj_name)
{
    ROR_ASSERT(this->terrainManager);
    ROR_ASSERT(this->terrainManager->getCacheEntry());
    ROR_ASSERT(this->terrainManager->getCacheEntry()->resource_group != "");

    TObjDocumentPtr tobj;
    try
    {
        DataStreamPtr stream_ptr = ResourceGroupManager::getSingleton().openResource(
            tobj_name, this->terrainManager->getCacheEntry()->resource_group);
        TObjParser parser;
        parser.Prepare();
        parser.ProcessOgreStream(stream_ptr.get());
        tobj = parser.Finalize();
        m_tobj_cache.push_back(tobj);
    }
    catch (...)
    {
        HandleGenericException(fmt::format("Loading TObj file '{}'", tobj_name), HANDLEGENERICEXCEPTION_CONSOLE);
        return;
    }

    ROR_ASSERT(m_terrn2_grouping_node);
    m_tobj_grouping_node = m_terrn2_grouping_node->createChildSceneNode(tobj_name);

    int mapsizex = terrainManager->getGeometryManager()->getMaxTerrainSize().x;
    int mapsizez = terrainManager->getGeometryManager()->getMaxTerrainSize().z;

    // Section 'grid'
    if (tobj->grid_enabled)
    {
        GenerateGridAndPutToScene(tobj->grid_position);
    }

    // Section 'trees'
    if (App::gfx_vegetation_mode->getEnum<GfxVegetation>() != GfxVegetation::NONE)
    {
        for (TObjTree tree : tobj->trees)
        {
            try
            {
                // NOTE: OGRE scenenodes must be globally unique, that's why the repetitive TOBJ name.
                Ogre::SceneNode* trees_grouping_node = this->getGroupingSceneNode()->createChildSceneNode(
                    fmt::format("Paged Grass ({}, line {})", tobj->document_name, tree.origin_tobj_line_number));

                this->ProcessTree(
                    tree.yaw_from, tree.yaw_to,
                    tree.scale_from, tree.scale_to,
                    tree.color_map, tree.density_map, tree.tree_mesh, tree.collision_mesh,
                    tree.grid_spacing, tree.high_density,
                    tree.min_distance, tree.max_distance, mapsizex, mapsizez,
                    trees_grouping_node);
            }
            catch (...)
            {
                RoR::HandleGenericException(fmt::format("Error processing 'trees' line (mesh: {}) from TOBJ file {}", tree.tree_mesh, tobj_name));
            }
        }
    }

    // Section 'grass' / 'grass2': first those sown with the terrain editor
    for (TObjGrass const& grass : tobj->grass)
    {
        if (TerrainGrass::IsPainted(grass)) { m_painted_grass.Load(grass); }
    }
    if (App::gfx_vegetation_mode->getEnum<GfxVegetation>() != GfxVegetation::NONE)
    {
        for (TObjGrass const& grass : tobj->grass)
        {
            if (TerrainGrass::IsPainted(grass))
                continue;

            try
            {
                // NOTE: OGRE scenenodes must be globally unique, that's why the repetitive TOBJ name.
                Ogre::SceneNode* grass_grouping_node = this->getGroupingSceneNode()->createChildSceneNode(
                    fmt::format("Paged Grass ({}, line {})", tobj->document_name, grass.origin_tobj_line_number));

                this->CreateGrass(grass, grass_grouping_node);
            }
            catch (...)
            {
                RoR::HandleGenericException(fmt::format("Error processing 'grass' line (material: {}) from TOBJ file {}", grass.material_name, tobj_name));
            }
        }
    }

    // Trees planted with the terrain editor
    for (TObjTreeInstance const& tree : tobj->tree_instances)
    {
        this->AddPaintedTree(tree);
    }

    // Procedural roads
    for (ProceduralObjectPtr& po : tobj->proc_objects)
    {
        try
        {
            m_procedural_manager->addObject(po);
        }
        catch (...)
        {
            RoR::HandleGenericException(fmt::format("Error processing procedural road {} from TOBJ file {}", po->name, tobj_name));
        }
    }

    // Vehicles
    for (TObjVehicle const& veh : tobj->vehicles)
    {
        int tobj_cache_id = (int)m_tobj_cache.size() - 1;
        this->ProcessPredefinedActor(tobj_cache_id, veh.name, veh.position, veh.tobj_rotation, veh.type);
        m_editor_objects.back()->tobj_comments = veh.comments;
    }

    // Entries
    for (TObjEntry entry : tobj->objects)
    {
        try
        {
            if (!this->RestoreEditorObject((int)m_tobj_cache.size() - 1, entry.odef_name, entry.position, entry.rotation,
                entry.instance_name, entry.type, entry.comments, entry.rendering_distance))
            {
                tobj->unavailable_objects.push_back(entry); // Saving the terrain must not drop the line
            }
            else if (entry.clears_vegetation)
            {
                this->SetClearsVegetation(m_editor_objects.back());
            }
        }
        catch (...)
        {
            RoR::HandleGenericException(fmt::format("Error processing object line (ODEF: {}) from TOBJ file {}", entry.odef_name, tobj_name));
        }
    }

    if (App::diag_terrn_log_roads->getBool())
    {
        m_procedural_manager->logDiagnostics();
    }

    m_tobj_grouping_node = nullptr;
}

static Ogre::Entity* CreateTreeEntity(std::string const& name, std::string const& mesh_name)
{
    const Ogre::MeshPtr mesh = Ogre::MeshManager::getSingleton().load(mesh_name, Ogre::RGN_AUTODETECT);
    MeshObject::AttachLodMeshes(mesh);
    return App::GetGfxScene()->GetSceneManager()->createEntity(name, mesh);
}

/// The nearest one: with their real shape
static void AddTreeDetailLevel(PagedGeometry* geom, float range, float transition)
{
    if (InstancedTrees::IsSupported())
    {
        // Pages are loaded once their centre comes into reach, but trees end halfway through the transition:
        // it must be as long as a page is wide from corner to corner, else trees in the corners would be missing.
        const float page_diagonal = 1.42f * static_cast<float>(geom->getPageSize());
        if (transition < page_diagonal)
        {
            range = std::max(range - 0.5f * (page_diagonal - transition), 0.5f * range);
            transition = page_diagonal;
        }
        geom->addDetailLevel<InstancedPage>(range, transition, Ogre::Any(std::make_shared<InstancedTrees>(geom)));
    }
    else
    {
        geom->addDetailLevel<BatchPage>(range, transition);
    }
}

/// Pictures of distant trees
static void AddTreePictureLevel(PagedGeometry* geom, float range, float transition)
{
    if (InstancedTrees::IsSupported())
    {
        geom->addDetailLevel<ImpostorPage>(range, transition, Ogre::Any(std::make_shared<InstancedImpostors>(geom)));
    }
    else
    {
        geom->addDetailLevel<ImpostorPage>(range, transition);
    }
}

/// Real trees nearby, their pictures further away
static void AddTreeDetailLevels(PagedGeometry* geom, float tree_range, float tree_transition, float picture_range, float picture_transition,
    float map_size_x, float map_size_z)
{
    AddTreeDetailLevel(geom, tree_range, tree_transition);
    if (InstancedTrees::IsSupported())
    {
        // Drawn with instancing, the pictures cost next to nothing: a forest on a mountain is seen from the other end of the map
        const float WHOLE_MAP_TRANSITION = 50.f;
        picture_range = std::max({ picture_range, 2.f * tree_range, std::sqrt(map_size_x * map_size_x + map_size_z * map_size_z) });
        AddTreePictureLevel(geom, picture_range, WHOLE_MAP_TRANSITION);
    }
    else if (picture_range > tree_range)
    {
        AddTreePictureLevel(geom, picture_range, picture_transition);
    }
}

void TerrainObjectManager::ProcessTree(
    float yawfrom, float yawto,
    float scalefrom, float scaleto,
    char* ColorMap, char* DensityMap, char* treemesh, char* treeCollmesh,
    float gridspacing, float highdens,
    int minDist, int maxDist, int mapsizex, int mapsizez,
    Ogre::SceneNode* pagedGroupingNode)
{

    if (strnlen(ColorMap, 3) == 0)
    {
        LOG("tree ColorMap map zero!");
        return;
    }
    if (strnlen(DensityMap, 3) == 0)
    {
        LOG("tree DensityMap zero!");
        return;
    }
    Forests::DensityMap *densityMap = Forests::DensityMap::load(DensityMap, Forests::CHANNEL_COLOR);
    if (!densityMap)
    {
        LOG("could not load densityMap: "+String(DensityMap));
        return;
    }
    densityMap->setFilter(Forests::MAPFILTER_BILINEAR);
    //densityMap->setMapBounds(TRect(0, 0, mapsizex, mapsizez));

    PagedGeometry* geom = new PagedGeometry(nullptr, 50, pagedGroupingNode);
    geom->setTempDir(App::sys_cache_dir->getStr() + PATH_SLASH);
    geom->setCamera(App::GetCameraManager()->GetCamera());
    geom->setInfinite();
    Ogre::TRect<Ogre::Real> bounds = TBounds(0, 0, mapsizex, mapsizez);
    geom->setBounds(bounds);

    //Set up LODs
    //trees->addDetailLevel<EntityPage>(50);
    // Ranges scale with the LOD range factor (gfx_lod_range), the tree count only with the vegetation density
    const float lod_range = Ogre::Math::Clamp(App::gfx_lod_range->getFloat(), 0.1f, 10.f);
    float min = minDist * terrainManager->getPagedDetailFactor() * lod_range;
    if (min < 10)
        min = 10;
    float max = maxDist * terrainManager->getPagedDetailFactor() * lod_range;
    if (max < 10)
        max = 10;

    AddTreeDetailLevels(geom, min, min / 2, max, max / 10, static_cast<float>(mapsizex), static_cast<float>(mapsizez));
    this->AddTreeRanges(geom);

    TreeLoader2D *treeLoader = new TreeLoader2D(geom, TBounds(0, 0, mapsizex, mapsizez));
    treeLoader->setMinimumScale(scalefrom);
    treeLoader->setMaximumScale(scaleto);
    geom->setPageLoader(treeLoader);
    treeLoader->setHeightFunction(&getTerrainHeight);
    treeLoader->setExclusionFunction([this](float x, float z) { return m_road_footprint.CoversTree(x, z); });
    if (String(ColorMap) != "none")
    {
        treeLoader->setColorMap(ColorMap);
    }

    Entity* curTree = CreateTreeEntity(String("paged_") + treemesh + TOSTRING(m_paged_geometry.size()), treemesh);

    if (gridspacing > 0)
    {
        // grid style
        for (float x=0; x < mapsizex; x += gridspacing)
        {
            for (float z=0; z < mapsizez; z += gridspacing)
            {
                float density = densityMap->_getDensityAt_Unfiltered(x, z, bounds);
                if (density < 0.8f) continue;
                float nx = x + gridspacing * 0.5f;
                float nz = z + gridspacing * 0.5f;
                float yaw = Math::RangeRandom(yawfrom, yawto);
                float scale = Math::RangeRandom(scalefrom, scaleto);
                Vector3 pos = Vector3(nx, 0, nz);
                treeLoader->addTree(curTree, pos, Degree(yaw), (Ogre::Real)scale);
                if (strlen(treeCollmesh))
                {
                    MapTree tree = { curTree->getName(), treeCollmesh, pos, Degree(yaw), scale * 0.1f };
                    this->AddMapTreeCollision(tree);
                    m_map_trees.push_back(tree);
                }
            }
        }
    }
    else
    {
        float gridsize = 10;
        if (gridspacing < 0 && gridspacing != 0)
        {
            gridsize = -gridspacing;
        }
        float hd = highdens;
        // normal style, random
        for (float x=0; x < mapsizex; x += gridsize)
        {
            for (float z=0; z < mapsizez; z += gridsize)
            {
                if (highdens < 0) hd = Math::RangeRandom(0, -highdens);
                float density = densityMap->_getDensityAt_Unfiltered(x, z, bounds);
                int numTreesToPlace = (int)((float)(hd) * density * terrainManager->getPagedDetailFactor());
                float nx=0, nz=0;
                while(numTreesToPlace-->0)
                {
                    nx = Math::RangeRandom(x, x + gridsize);
                    nz = Math::RangeRandom(z, z + gridsize);
                    float yaw = Math::RangeRandom(yawfrom, yawto);
                    float scale = Math::RangeRandom(scalefrom, scaleto);
                    Vector3 pos = Vector3(nx, 0, nz);
                    treeLoader->addTree(curTree, pos, Degree(yaw), (Ogre::Real)scale);
                    if (strlen(treeCollmesh))
                    {
                        MapTree tree = { treemesh, treeCollmesh, pos, Degree(yaw), scale };
                        this->AddMapTreeCollision(tree);
                        m_map_trees.push_back(tree);
                    }
                }
            }
        }
    }
    m_paged_geometry.push_back(geom);
    m_tree_loaders.push_back(treeLoader);
    m_map_vegetation.push_back(geom);

}

void TerrainObjectManager::AddMapTreeCollision(MapTree& tree)
{
    tree.position.y = terrainManager->getHeightAt(tree.position.x, tree.position.z);
    terrainManager->GetCollisions()->addCollisionMesh(tree.source_name, tree.collision_mesh, tree.position,
        Quaternion(tree.yaw, Vector3::UNIT_Y), Vector3(tree.scale, tree.scale, tree.scale), nullptr, &tree.collision_tris);
}

/// A grass material which is just the name of an image; clipped at its transparent parts
static void EnsurePictureMaterial(std::string const& filename)
{
    Ogre::ResourceGroupManager& resources = Ogre::ResourceGroupManager::getSingleton();
    if (!TerrainGrass::IsPicture(filename) || !resources.resourceExistsInAnyGroup(filename)
        || MaterialManager::getSingleton().getByName(filename, ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME))
        return;

    MaterialPtr material = MaterialManager::getSingleton().create(filename, resources.findGroupContainingResource(filename)); // Unloaded together
    Pass* pass = material->getTechnique(0)->getPass(0);
    pass->setCullingMode(CULL_NONE);
    pass->setAlphaRejectSettings(CMPF_GREATER, 128);
    pass->createTextureUnitState(filename);
}

PagedGeometry* TerrainObjectManager::CreateGrass(TObjGrass const& grass, Ogre::SceneNode* grouping_node, std::function<float(float x, float z)> density)
{
    static const Real PAGE_SIZE = 30.f;

    EnsurePictureMaterial(grass.material_name);
    std::unique_ptr<PagedGeometry> geometry(new PagedGeometry(App::GetCameraManager()->GetCamera(), PAGE_SIZE, grouping_node));
    //Set up LODs
    geometry->addDetailLevel<GrassPage>(grass.range * terrainManager->getPagedDetailFactor()
        * Ogre::Math::Clamp(App::gfx_lod_range->getFloat(), 0.1f, 10.f)); // original value: 80; gfx_lod_range

    //Set up a GrassLoader for easy use
    std::unique_ptr<GrassLoader> loader(new GrassLoader(geometry.get()));
    loader->setHeightFunction(&getTerrainHeight);
    loader->setExclusionFunction([this](float x, float z, float radius) { return m_road_footprint.Covers(x, z, radius); });

    // render grass at first
    loader->setRenderQueueGroup(RENDER_QUEUE_MAIN-1);

    GrassLayer* layer = loader->addLayer(grass.material_name);
    layer->setHeightRange(grass.min_h, grass.max_h);
    layer->setLightingEnabled(true);
    layer->setLightLimited(terrainManager->getGeometryManager()->HasPbrMaterial()); // Or it would be brighter than the ground

    layer->setAnimationEnabled(grass.sway_speed > 0);
    layer->setSwaySpeed(grass.sway_speed);
    layer->setSwayLength(grass.sway_length);
    layer->setSwayDistribution(grass.sway_distrib);

    layer->setDensity(grass.density * terrainManager->getPagedDetailFactor());
    layer->setRenderTechnique(grass.technique);

    const Vector3 map_size = terrainManager->getMaxTerrainSize();
    layer->setMapBounds(TBounds(0, 0, static_cast<int>(map_size.x), static_cast<int>(map_size.z)));

    if (strcmp(grass.color_map_filename, "none") != 0)
    {
        layer->setColorMap(grass.color_map_filename);
        layer->setColorMapFilter(MAPFILTER_BILINEAR);
    }

    if (density)
    {
        layer->setDensityFunction(density);
        loader->setRandomSeed(static_cast<unsigned int>(std::hash<std::string>()(grass.material_name)) | 1u);
    }
    else if (strcmp(grass.density_map_filename, "none") != 0)
    {
        layer->setDensityMap(grass.density_map_filename);
        layer->setDensityMapFilter(MAPFILTER_BILINEAR);
    }

    layer->setMinimumSize(grass.min_x, grass.min_y);
    layer->setMaximumSize(grass.max_x, grass.max_y);

    layer->setFadeTechnique(grass.fadetech);

    geometry->setPageLoader(loader.release());
    m_paged_geometry.push_back(geometry.get());
    m_map_vegetation.push_back(geometry.get());
    return geometry.release();
}

void TerrainObjectManager::DestroyGrass(PagedGeometry* grass)
{
    for (std::vector<PagedGeometry*>* list : { &m_paged_geometry, &m_map_vegetation })
    {
        list->erase(std::remove(list->begin(), list->end(), grass), list->end());
    }
    Ogre::SceneNode* node = grass->getSceneNode();
    PageLoader* loader = grass->getPageLoader();
    grass->reloadGeometry(); // Unloads the pages with their meshes; also waits for the thread which may be preparing one
    delete grass;
    delete loader;
    App::GetGfxScene()->GetSceneManager()->destroySceneNode(node);
}

void TerrainObjectManager::ProcessPredefinedActor(int tobj_cache_id, const std::string& name, const Ogre::Vector3 position, const Ogre::Vector3 rotation, const TObjSpecialObject type)
{
    // Transform TOBJ actor records to EditorObject-s (to be spawned later, if conditions are met).
    // NOTE: The filename may be in "Bundle-qualified" format, i.e. "mybundle.zip:myactor.truck"
    // -----------------------------------------------------------------------------------------
    
    TerrainEditorObjectPtr dst = new TerrainEditorObject();
    dst->position = position;
    dst->rotation = rotation;
    dst->special_object_type = type;
    dst->name = name;
    dst->tobj_cache_id = tobj_cache_id;
    m_editor_objects.push_back(dst);
    m_has_predefined_actors = true;
}

void TerrainObjectManager::moveObjectVisuals(const String& instancename, const Ogre::Vector3& pos)
{
    // Obsolete function kept for backwards-compatibility; does the same as `TerrainEditorObject::setPosition()`
    // -------------------------------------------------------------------------------------------------------

    TerrainEditorObjectID_t id = FindEditorObjectByInstanceName(instancename);
    if (id == TERRAINEDITOROBJECTID_INVALID)
    {
        LOG(fmt::format("[RoR] `moveObjectVisuals()`: instance name '{}' not found!", instancename));
        return;
    }

    m_editor_objects[id]->setPosition(pos);
}

void TerrainObjectManager::destroyObject(const String& instancename)
{
    TerrainEditorObjectID_t id = FindEditorObjectByInstanceName(instancename);
    if (id == -1)
    {
        LOG(fmt::format("[RoR] `destroyObject()`: instance name '{}' not found!", instancename));
        return;
    }

    TerrainEditorObjectPtr object = m_editor_objects[id];
    if (object->static_geometry_baked)
    {
        this->UnbakeObject(object.GetRef());
    }

    if (object->getSpecialObjectType() != TObjSpecialObject::NONE)
    {
        // Preloaded actor: despawn it.
        ROR_ASSERT(!object->static_object_node);
        ROR_ASSERT(!object->static_collision_tris.size());
        ROR_ASSERT(!object->static_collision_boxes.size());
        ActorPtr actor = App::GetGameContext()->GetActorManager()->GetActorById(object->actor_instance_id);
        if (actor)
        {
            App::GetGameContext()->PushMessage(Message(MSG_SIM_DELETE_ACTOR_REQUESTED, new ActorPtr(actor)));
        }
    }
    else
    {
        // Static object: Destroy the scene node and everything attached to it.
        ROR_ASSERT(object->static_object_node);
        m_particle_effect_objects.erase(std::remove_if(m_particle_effect_objects.begin(), m_particle_effect_objects.end(),
            [&object](ParticleEffectObject const& p) { return p.node->getParent() == object->static_object_node; }), m_particle_effect_objects.end());
        m_animated_objects.erase(std::remove_if(m_animated_objects.begin(), m_animated_objects.end(),
            [&object](AnimatedObject const& a) { return a.node == object->static_object_node; }), m_animated_objects.end());
        object->static_object_node->destroyAllChildrenAndObjects(); // The mesh; lights and particles are on child nodes
        App::GetGfxScene()->GetSceneManager()->destroySceneNode(object->static_object_node);
        object->static_object_node = nullptr; // Scripts and the editor may still hold the object

        this->RemoveObjectCollisions(object);

        const auto rail = std::find(m_rails.begin(), m_rails.end(), object);
        if (rail != m_rails.end())
        {
            m_rails.erase(rail);
            m_are_rails_changed = true;
        }
        m_clearing_objects.erase(std::remove(m_clearing_objects.begin(), m_clearing_objects.end(), object), m_clearing_objects.end());

#ifdef USE_OPENAL
        for (auto& pair : m_object_sounds)
        {
            if (pair.first == object.GetRef())
            {
                pair.second->kill();
                App::GetSoundScriptManager()->removeInstance(pair.second);
            }
        }
        m_object_sounds.erase(std::remove_if(m_object_sounds.begin(), m_object_sounds.end(),
            [&object](std::pair<TerrainEditorObject*, SoundScriptInstancePtr> const& s) { return s.first == object.GetRef(); }), m_object_sounds.end());
#endif // USE_OPENAL

        // Registered where the object was loaded
        const Vector3 loaded_at = object->initial_position;
        m_localizers.erase(std::remove_if(m_localizers.begin(), m_localizers.end(),
            [&loaded_at](Localizer const& l) { return l.position == loaded_at; }), m_localizers.end());
        m_map_entities.erase(std::remove_if(m_map_entities.begin(), m_map_entities.end(),
            [&loaded_at](SurveyMapEntity const& e) { return e.type != "telepoint" && e.pos == loaded_at; }), m_map_entities.end());
    }

    // Forget the object ever existed.
    m_editor_objects.erase(m_editor_objects.begin() + id);
    App::GetGameContext()->GetTerrain()->GetTerrainEditor()->OnObjectRemoved(id);
}

static bool IsRaceObject(std::string const& instance_name)
{
    return !instance_name.compare(0, 10, "checkpoint") || !instance_name.compare(0, 4, "race");
}

void TerrainObjectManager::AddObjectCollisions(TerrainEditorObjectPtr const& object, ODefDocument* odef)
{
    this->ProcessODefCollisionBoxes(object, odef, object, IsRaceObject(object->instance_name));

    for (ODefCollisionMesh& cmesh : odef->collision_meshes)
    {
        const std::string odefname = object->name + ".odef";
        if (cmesh.mesh_name == "")
        {
            LOG("[ODEF] Skipping collision mesh with empty name. Object: " + odefname);
            continue;
        }

        auto gm = terrainManager->GetCollisions()->getGroundModelByString(cmesh.groundmodel_name);
        terrainManager->GetCollisions()->addCollisionMesh(
            odefname,
            cmesh.mesh_name, object->position, object->static_object_node->getOrientation(),
            cmesh.scale, gm, &(object->static_collision_tris));
    }
}

void TerrainObjectManager::RemoveObjectCollisions(TerrainEditorObjectPtr const& object)
{
    for (int tri : object->static_collision_tris)
    {
        terrainManager->GetCollisions()->removeCollisionTri(tri);
    }
    for (int box : object->static_collision_boxes)
    {
        terrainManager->GetCollisions()->removeCollisionBox(box);
    }
    object->static_collision_tris.clear();
    object->static_collision_boxes.clear();
}

void TerrainObjectManager::RefreshMovedObjects()
{
    this->RefreshRailTracks();
    m_procedural_manager->updateJunctions();

    for (TerrainEditorObjectPtr& object : m_editor_objects)
    {
        if (!object->moved_in_editor)
            continue;
        object->moved_in_editor = false;

#ifdef USE_OPENAL
        for (auto& pair : m_object_sounds)
        {
            if (pair.first == object.GetRef()) { pair.second->setPosition(object->position); }
        }
#endif // USE_OPENAL

        ODefDocument* odef = this->FetchODef(object->name);
        if (!odef)
            continue;
        this->RemoveObjectCollisions(object);
        try
        {
            this->AddObjectCollisions(object, odef);
        }
        catch (...)
        {
            RoR::HandleGenericException(fmt::format("Error updating collisions of object '{}'", object->name));
        }
    }
}

Ogre::Quaternion TerrainObjectManager::CalcObjectOrientation(Ogre::Vector3 const& rot, bool mode_standard)
{
    const Quaternion rotation = Quaternion(Degree(rot.x), Vector3::UNIT_X) * Quaternion(Degree(rot.y), Vector3::UNIT_Y) * Quaternion(Degree(rot.z), Vector3::UNIT_Z);
    return mode_standard ? rotation : rotation * Quaternion(Degree(-90), Vector3::UNIT_X); // Meshes are Z-up unless the .odef says 'standard'
}

std::string TerrainObjectManager::MakeEditorInstanceName()
{
    std::string name;
    do
    {
        name = fmt::format("auto^editor:{}", m_next_editor_instance++);
    }
    while (this->FindEditorObjectByInstanceName(name) != TERRAINEDITOROBJECTID_INVALID);
    return name;
}

void TerrainObjectManager::EnsureUniqueInstanceName(TerrainEditorObjectPtr const& object)
{
    if (object->instance_name.empty() || std::count_if(m_editor_objects.begin(), m_editor_objects.end(),
        [&object](TerrainEditorObjectPtr const& o) { return o->instance_name == object->instance_name; }) > 1)
    {
        object->instance_name = this->MakeEditorInstanceName();
    }
}

ODefDocument* TerrainObjectManager::FetchODef(std::string const & odef_name)
{
    // Consult cache first
    auto search_res = m_odef_cache.find(odef_name);
    if (search_res != m_odef_cache.end())
    {
        return search_res->second.get();
    }

    // Search for the file
    const std::string filename = odef_name + ".odef";
    std::string group_name;
    try
    {
        group_name = Ogre::ResourceGroupManager::getSingleton().findGroupContainingResource(filename);
    }
    catch (...) // This means "not found"
    {
        LOG(fmt::format("[ODEF] Could not find {} in any resource group", filename));
        return nullptr;
    }

    try
    {
        // Load and parse the file
        Ogre::DataStreamPtr ds = ResourceGroupManager::getSingleton().openResource(filename, group_name);
        ODefParser parser;
        parser.Prepare();
        parser.ProcessOgreStream(ds.get());
        std::shared_ptr<ODefDocument> odef = parser.Finalize();

        // Add to cache and return
        m_odef_cache.insert(std::make_pair(odef_name, odef));
        return odef.get();
    }
    catch (...)
    {
        LOG(fmt::format("[ODEF] An exception occurred when loading or parsing {}", filename));
        return nullptr;
    }
}

static bool IsAlphaTested(const Ogre::Pass* pass)
{
    return pass->getAlphaRejectFunction() != Ogre::CMPF_ALWAYS_PASS;
}

/// Semi-transparent passes (alpha blending) must not write depth: with depth writes they can hide the terrain
/// and objects behind them depending on the draw order - Auriga's ice plate (AurigaTestTrackIce) showed the
/// Hydrax water / the background through the asphalt with shadows on. Applied to all techniques, including
/// RTSS-generated ones (logged once per material - later objects find nothing left to change).
/// Alpha-tested passes (alpha_rejection) keep their depth writes: the test discards the see-through texels, what
/// remains is opaque and must hide what is behind it (Taiga trees, logs and bridges were see-through otherwise).
static void DisableTransparentDepthWrite(Ogre::Entity* ent)
{
    for (unsigned int i = 0; i < ent->getNumSubEntities(); i++)
    {
        const Ogre::MaterialPtr& mat = ent->getSubEntity(i)->getMaterial();
        if (!mat)
            continue;
        int changed = 0;
        for (Ogre::Technique* tech : mat->getTechniques())
        {
            for (Ogre::Pass* pass : tech->getPasses())
            {
                if (pass->isTransparent() && pass->getDepthWriteEnabled() && !IsAlphaTested(pass))
                {
                    pass->setDepthWriteEnabled(false);
                    changed++;
                }
            }
        }
        if (changed)
            LOG(fmt::format("[RoR|Terrain] Material '{}': depth write disabled for {} semi-transparent pass(es)", mat->getName(), changed));
    }
}

bool TerrainObjectManager::LoadTerrainObject(const Ogre::String& name, const Ogre::Vector3& pos, const Ogre::Vector3& rot, const Ogre::String& instancename, const Ogre::String& type, float rendering_distance /* = 0 */, bool enable_collisions /* = true */, EvHandlerFuncID_t scripthandler /* = EVHANDLERFUNCID_INVALID */, bool uniquifyMaterial /* = false */)
{
    if (type == "grid")
    {
        // some fast grid object hacks :)
        for (int x = 0; x < 500; x += 50)
        {
            for (int z = 0; z < 500; z += 50)
            {
                const String notype = "";
                LoadTerrainObject(name, pos + Vector3(x, 0.0f, z), rot, name, notype, /*rendering_distance:*/0, enable_collisions, scripthandler, uniquifyMaterial);
            }
        }
        return true;
    }

    const std::string odefname = name + ".odef"; // for logging
    ODefDocument* odef = this->FetchODef(name);
    if (odef == nullptr)
    {
        // Only log to console if requested from Console UI or script (debug message to RoR.log is written anyway).
        if (App::app_state->getEnum<AppState>() == AppState::SIMULATION)
        {
            App::GetConsole()->putMessage(Console::CONSOLE_MSGTYPE_TERRN, Console::CONSOLE_SYSTEM_ERROR,
                fmt::format(fmt::runtime(_L("Could not load file '{}'")), odefname));
        }
        return false;
    }

    SceneNode* tenode = this->getGroupingSceneNode()->createChildSceneNode();

    MeshObject* mo = nullptr;
    if (odef->header.mesh_name != "none")
    {
        Str<100> ebuf; ebuf << m_entity_counter++ << "-" << odef->header.mesh_name;
        mo = new MeshObject(odef->header.mesh_name, terrainManager->getTerrainFileResourceGroup(), ebuf.ToCStr(), tenode);
        if (mo->getEntity())
        {
            mo->getEntity()->setCastShadows(odef->header.cast_shadows);
            // 0 = unlimited; otherwise scaled by the LOD range factor (gfx_lod_range)
            mo->getEntity()->setRenderingDistance(rendering_distance * Ogre::Math::Clamp(App::gfx_lod_range->getFloat(), 0.1f, 10.f));
            DisableTransparentDepthWrite(mo->getEntity());
            m_mesh_objects.push_back(mo);
        }
        else
        {
            delete mo;
            mo = nullptr; // a failed mesh leaves no object behind
            // Only log to console if requested from Console UI or script (debug message to RoR.log is written anyway).
            if (App::app_state->getEnum<AppState>() == AppState::SIMULATION)
            {
                App::GetConsole()->putMessage(Console::CONSOLE_MSGTYPE_TERRN, Console::CONSOLE_SYSTEM_WARNING,
                    fmt::format(fmt::runtime(_L("Could not load mesh '{}' (used by object '{}')")), odef->header.mesh_name, odefname));
            }
        }
    }

    Ogre::Entity* entity = (mo != nullptr) ? mo->getEntity() : nullptr;

    tenode->setScale(odef->header.scale);
    tenode->setPosition(pos);
    Quaternion rotation = Quaternion(Degree(rot.x), Vector3::UNIT_X) * Quaternion(Degree(rot.y), Vector3::UNIT_Y) * Quaternion(Degree(rot.z), Vector3::UNIT_Z);
    tenode->setOrientation(CalcObjectOrientation(rot, odef->mode_standard));
    tenode->setVisible(true);

    TerrainEditorObjectPtr object = new TerrainEditorObject();
    object->name = name;
    object->instance_name = instancename;
    object->type = type;
    object->position = pos;
    object->rotation = rot;
    object->initial_position = pos;
    object->initial_rotation = rot;
    object->static_object_node = tenode;
    object->mode_standard = odef->mode_standard;
    object->enable_collisions = enable_collisions;
    object->rendering_distance = rendering_distance;
    if (entity != nullptr)
    {
        object->mesh_box = entity->getMesh()->getBounds();
        object->mesh_box.scale(odef->header.scale);
    }
    object->script_handler = scripthandler;
    object->tobj_cache_id = m_tobj_cache_active_id;
    // Batchable: plain mesh placed by a .tobj line; scripts address objects by instance name, so those stay separate
    // (the TObj parser names unnamed lines "auto^<file>(line:N)" - those count as unnamed)
    object->static_geometry_candidate = entity != nullptr && !entity->hasSkeleton()
        && m_tobj_cache_active_id != -1 && (instancename.empty() || instancename.compare(0, 5, "auto^") == 0) && !uniquifyMaterial
        && odef->animations.empty() && odef->particle_systems.empty();
    m_editor_objects.push_back(object);
    if (IsPlainTrack(name))
    {
        m_rails.push_back(object);
        m_are_rails_changed = true;
    }

    if (entity != nullptr && uniquifyMaterial && !instancename.empty())
    {
        for (unsigned int i = 0; i < entity->getNumSubEntities(); i++)
        {
            SubEntity* se = entity->getSubEntity(i);
            String matname = se->getMaterialName();
            String newmatname = matname + "/" + instancename;
            RTSSManager::CloneMaterial(*se->getMaterial(), newmatname);
            se->setMaterialName(newmatname);
        }
    }

    if (entity != nullptr)
    {
        for (Ogre::SubEntity* subent : entity->getSubEntities())
        {
            App::GetGameContext()->GetTerrain()->getRTSSManager()->EnableRTSS(subent->getMaterial());
            WetSurface::Enable(subent->getMaterial());
        }
    }

    for (LocalizerType type : odef->localizers)
    {
        Localizer loc;
        loc.position = Vector3(pos.x, pos.y, pos.z);
        loc.rotation = rotation;
        loc.type = type;
        m_localizers.push_back(loc);
    }

#ifdef USE_OPENAL
    if (!App::GetSoundScriptManager()->isDisabled())
    {
        for (std::string& snd_name : odef->sounds)
        {
            SoundScriptInstancePtr sound = App::GetSoundScriptManager()->createInstance(snd_name, SoundScriptInstance::ACTOR_ID_TERRAIN_OBJECT);
            if (sound == nullptr)
            {
                LOG("[ODEF] sound '" + snd_name + "' in odef file '" + odefname + "' could not be created, the object stays silent");
                continue; // Unknown soundscript or too many sounds
            }
            sound->setPosition(tenode->getPosition());
            sound->start();
            m_object_sounds.push_back(std::make_pair(object.GetRef(), sound));
        }
    }
#endif //USE_OPENAL

    for (std::string& gmodel_file: odef->groundmodel_files)
    {
        terrainManager->GetCollisions()->loadGroundModelsConfigFile(gmodel_file);
    }

    if (IsRaceObject(object->instance_name))
    {
        String type = "checkpoint";
        auto res = StringUtil::split(object->instance_name, "|");
        if ((res.size() == 4 && res[2] == "0") || !object->instance_name.compare(0, 4, "race"))
        {
            type = "racestart";
        }
        int race_id = res.size() > 1 ? StringConverter::parseInt(res[1], -1) : -1;
        m_map_entities.push_back(SurveyMapEntity(type, /*caption:*/type, fmt::format("icon_{}.dds", type), /*resource_group:*/"", object->position, Ogre::Radian(0), race_id));
    }
    else if (object->type != "" && object->type != "-")
    {
        String caption = "";
        if (object->type == "station" || object->type == "hotel" || object->type == "village" ||
                object->type == "observatory" || object->type == "farm" || object->type == "ship" || object->type == "sign")
        {
            caption = object->instance_name + " " + object->type;
        }
        m_map_entities.push_back(SurveyMapEntity(object->type, caption, fmt::format("icon_{}.dds", object->type), /*resource_group:*/"", object->position, Ogre::Radian(0), -1));
    }

    this->AddObjectCollisions(object, odef);

    for (ODefParticleSys& psys : odef->particle_systems)
    {

        // hacky: prevent duplicates
        String paname = String(psys.instance_name);
        while (App::GetGfxScene()->GetSceneManager()->hasParticleSystem(paname))
            paname += "_";

        // create particle system
        ParticleSystem* pParticleSys = App::GetGfxScene()->GetSceneManager()->createParticleSystem(paname, String(psys.template_name));
        pParticleSys->setCastShadows(false);
        pParticleSys->setVisibilityFlags(DEPTHMAP_DISABLED); // disable particles in depthmap

        // Some affectors may need its instance name (e.g. for script feedback purposes)
#ifdef USE_ANGELSCRIPT
        unsigned short affCount = pParticleSys->getNumAffectors();
        ParticleAffector* pAff;
        for (unsigned short i = 0; i < affCount; ++i)
        {
            pAff = pParticleSys->getAffector(i);
            if (pAff->getType() == "ExtinguishableFire")
            {
                ((ExtinguishableFireAffector*)pAff)->setInstanceName(object->instance_name);
            }
        }
#endif // USE_ANGELSCRIPT

        SceneNode* sn = tenode->createChildSceneNode();
        sn->attachObject(pParticleSys);
        sn->pitch(Degree(90));

        ParticleEffectObject peo;
        peo.node = sn;
        peo.psys = pParticleSys;
        m_particle_effect_objects.push_back(peo);
    }

    if (!odef->mat_name.empty())
    {
        if (entity != nullptr)
        {
            entity->setMaterialName(odef->mat_name);
            for (Ogre::SubEntity* subent : entity->getSubEntities())
            {
                WetSurface::Enable(subent->getMaterial());
            }
        }
    }

    if (odef->mat_name_generate != "")
    {
        Ogre::MaterialPtr mat = Ogre::MaterialManager::getSingleton().create(odef->mat_name_generate,"generatedMaterialShaders");
        Ogre::RTShader::ShaderGenerator::getSingleton().createShaderBasedTechnique(*mat, Ogre::MaterialManager::DEFAULT_SCHEME_NAME, Ogre::RTShader::ShaderGenerator::DEFAULT_SCHEME_NAME);
        Ogre::RTShader::ShaderGenerator::getSingleton().invalidateMaterial(RTShader::ShaderGenerator::DEFAULT_SCHEME_NAME, String(odef->mat_name_generate));
    }

    for (ODefAnimation& anim : odef->animations)
    {
        if (tenode != nullptr && entity != nullptr)
        {
            AnimationStateSet *s = entity->getAllAnimationStates();
            String anim_name_str(anim.name);
            if (!s->hasAnimationState(anim_name_str))
            {
                LOG("[ODEF] animation '" + anim_name_str + "' for mesh: '" + odef->header.mesh_name + "' in odef file '" + name + ".odef' not found!");
                //continue;
            }
            AnimatedObject ao;
            ao.node = tenode;
            ao.ent = entity;
            ao.speedfactor = anim.speed_min;
            if (anim.speed_min != anim.speed_max)
                ao.speedfactor = Math::RangeRandom(anim.speed_min, anim.speed_max);
            ao.anim = 0;
            try
            {
                ao.anim = entity->getAnimationState(anim_name_str);
            } catch (...)
            {
                ao.anim = 0;
            }
            if (!ao.anim)
            {
                LOG("[ODEF] animation '" + anim_name_str + "' for mesh: '" + odef->header.mesh_name + "' in odef file '" + name + ".odef' not found!");
                continue;
            }
            ao.anim->setEnabled(true);
            m_animated_objects.push_back(ao);
        }
    }

    for (ODefTexPrint& tex_print : odef->texture_prints)
    {
        if (entity == nullptr)
            continue;
        String matName = entity->getSubEntity(0)->getMaterialName();
        MaterialPtr m = MaterialManager::getSingleton().getByName(matName);
        if (m.get() == 0)
        {
            LOG("[ODEF] problem with drawTextOnMeshTexture command: mesh material not found: "+odefname+" : "+matName);
            continue;
        }
        String texName = m->getTechnique(0)->getPass(0)->getTextureUnitState(0)->getTextureName();
        Texture* background = (Texture *)TextureManager::getSingleton().getByName(texName).get();
        if (!background)
        {
            LOG("[ODEF] problem with drawTextOnMeshTexture command: mesh texture not found: "+odefname+" : "+texName);
            continue;
        }

        static int textureNumber = 0;
        textureNumber++;
        char tmpTextName[256] = "", tmpMatName[256] = "";
        sprintf(tmpTextName, "TextOnTexture_%d_Texture", textureNumber);
        sprintf(tmpMatName, "TextOnTexture_%d_Material", textureNumber); // Make sure the texture is not WRITE_ONLY, we need to read the buffer to do the blending with the font (get the alpha for example)
        TexturePtr texture = TextureManager::getSingleton().createManual(tmpTextName, ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME, TEX_TYPE_2D, (Ogre::uint)background->getWidth(), (Ogre::uint)background->getHeight(), MIP_UNLIMITED, PF_X8R8G8B8, Ogre::TU_STATIC | Ogre::TU_AUTOMIPMAP);
        if (texture.get() == 0)
        {
            LOG("[ODEF] problem with drawTextOnMeshTexture command: could not create texture: "+odefname+" : "+tmpTextName);
            continue;
        }

        Str<200> text_buf; text_buf << tex_print.text;

        // check if we got a template argument
        if (!strncmp(text_buf.GetBuffer(), "{{argument1}}", 13))
        {
            text_buf.Clear();
            text_buf << instancename;
        }

        // replace '_' with ' '
        char *text_pointer = text_buf.GetBuffer();
        while (*text_pointer!=0) {if (*text_pointer=='_') *text_pointer=' ';text_pointer++;};

        String font_name_str(tex_print.font_name);
        Ogre::Font* font = (Ogre::Font *)FontManager::getSingleton().getByName(font_name_str).get();
        if (!font)
        {
            LOG("[ODEF] problem with drawTextOnMeshTexture command: font not found: "+odefname+" : "+font_name_str);
            continue;
        }

        //Draw the background to the new texture
        texture->getBuffer()->blit(background->getBuffer());

        float x = background->getWidth()  * tex_print.x;
        float y = background->getHeight() * tex_print.y;
        float w = background->getWidth()  * tex_print.w;
        float h = background->getHeight() * tex_print.h;

        ColourValue color(tex_print.r, tex_print.g, tex_print.b, tex_print.a);
        Ogre::Box box = Ogre::Box((size_t)x, (size_t)y, (size_t)(x+w), (size_t)(y+h));
        WriteToTexture(text_buf.ToCStr(), texture, box, font, color, tex_print.font_size, tex_print.font_dpi, tex_print.option);

        // we can save it to disc for debug purposes:
        //SaveImage(texture, "test.png");

        RTSSManager::CloneMaterial(*m, tmpMatName);
        MaterialPtr mNew = MaterialManager::getSingleton().getByName(tmpMatName);
        mNew->getTechnique(0)->getPass(0)->getTextureUnitState(0)->setTextureName(tmpTextName);

        entity->setMaterialName(String(tmpMatName));
    }

    for (ODefSpotlight& spotl: odef->spotlights)
    {
        SceneNode *sn = tenode->createChildSceneNode();
        Light *spotLight = App::GetGfxScene()->GetSceneManager()->createLight();
        sn->attachObject(spotLight);

        spotLight->setType(Light::LT_SPOTLIGHT);
        spotLight->setCastShadows(false); // only the sun casts shadows
        spotLight->getParentSceneNode()->setPosition(spotl.pos);
        spotLight->getParentSceneNode()->setDirection(spotl.dir);
        spotLight->setAttenuation(spotl.range, 1.0, 0.3, 0.0);
        spotLight->setDiffuseColour(spotl.color);
        spotLight->setSpecularColour(spotl.color);
        spotLight->setSpotlightRange(Degree(spotl.angle_inner), Degree(spotl.angle_outer));

        BillboardSet* lflare = App::GetGfxScene()->GetSceneManager()->createBillboardSet(1);
        lflare->createBillboard(Vector3::ZERO, spotl.color); // The scene node is already at the light
        lflare->setMaterialName("tracks/flare");
        lflare->setVisibilityFlags(DEPTHMAP_DISABLED);

        float fsize = Math::Clamp(spotl.range / 10, 0.2f, 2.0f);
        lflare->setDefaultDimensions(fsize, fsize);

        sn->attachObject(lflare);
    }

    for (ODefPointLight& plight : odef->point_lights)
    {
        SceneNode *sn = tenode->createChildSceneNode();
        Light *pointlight = App::GetGfxScene()->GetSceneManager()->createLight();
        sn->attachObject(pointlight);

        pointlight->setType(Light::LT_POINT);
        pointlight->setCastShadows(false); // only the sun casts shadows
        pointlight->getParentSceneNode()->setPosition(plight.pos);
        pointlight->getParentSceneNode()->setDirection(plight.dir);
        pointlight->setAttenuation(plight.range, 1.0, 0.3, 0.0);
        pointlight->setDiffuseColour(plight.color);
        pointlight->setSpecularColour(plight.color);

        BillboardSet* lflare = App::GetGfxScene()->GetSceneManager()->createBillboardSet(1);
        lflare->createBillboard(Vector3::ZERO, plight.color); // The scene node is already at the light
        lflare->setMaterialName("tracks/flare");
        lflare->setVisibilityFlags(DEPTHMAP_DISABLED);

        float fsize = Math::Clamp(plight.range / 10, 0.2f, 2.0f);
        lflare->setDefaultDimensions(fsize, fsize);

        sn->attachObject(lflare);
    }

    return true;
}

bool TerrainObjectManager::LoadTerrainScript(const Ogre::String& filename)
{
    ROR_ASSERT(!m_angelscript_grouping_node);

    m_angelscript_grouping_node = m_terrn2_grouping_node->createChildSceneNode(filename);
    ScriptUnitID_t result = App::GetScriptEngine()->loadScript(filename);
    m_angelscript_grouping_node = nullptr;
    
    return result != SCRIPTUNITID_INVALID;
}

void TerrainObjectManager::UpdateAnimatedObjects(float dt)
{
    if (m_animated_objects.size() == 0)
        return;

    std::vector<AnimatedObject>::iterator it;

    for (it = m_animated_objects.begin(); it != m_animated_objects.end(); it++)
    {
        if (it->anim && it->speedfactor != 0)
        {
            Real time = dt * it->speedfactor;
            it->anim->addTime(time);
        }
    }
}

void TerrainObjectManager::UpdateParticleEffectObjects()
{
    for (ParticleEffectObject& peo : m_particle_effect_objects)
    {
        if (peo.psys)
        {
            App::GetGfxScene()->AdjustParticleSystemTimeFactor(peo.psys);
        }
    }
}

void TerrainObjectManager::LoadTelepoints()
{
    for (Terrn2Telepoint& telepoint: terrainManager->GetDef()->telepoints)
    {
        m_map_entities.push_back(SurveyMapEntity("telepoint", telepoint.name, "icon_telepoint.dds", /*resource_group:*/"", telepoint.position, Ogre::Radian(0), -1));
    }
}

bool TerrainObjectManager::GetEditorObjectFlagRotYXZ(TerrainEditorObjectPtr const& object)
{
    // We need the 'rot_yxz' flag - look up the TOBJ document in cache
    if (object->tobj_cache_id == -1 || object->tobj_cache_id >= (int)m_tobj_cache.size())
    {
        App::GetConsole()->putMessage(Console::CONSOLE_MSGTYPE_TERRN, Console::CONSOLE_SYSTEM_WARNING,
            fmt::format("Assuming no 'rot_yxz' when spawning preselected actor '{}' - TOBJ document not found", object->getName()));
        return false;
    }
    else
    {
        return m_tobj_cache[object->tobj_cache_id]->rot_yxz;
    }
}


void TerrainObjectManager::SpawnSinglePredefinedActor(TerrainEditorObjectPtr const& object)
{
    // For terrain editor to work, all preloaded actors must be spawned.
    // Most will spawn with terrain, however, some may be excluded for reasons.
    // -----------------------------------------------------------------------

    const bool rot_yxz = GetEditorObjectFlagRotYXZ(object);

    // Check if already spawned.
    if (object->actor_instance_id == ACTORINSTANCEID_INVALID)
    {
        // Not spawned yet - assign custom ID so that Terrain Editor can reset and move the actor.
        object->actor_instance_id = App::GetGameContext()->GetActorManager()->GetActorNextInstanceId();
    }
    else
    {
        // Spawned before; check if still existing and respawn if not.
        const ActorPtr& actor = App::GetGameContext()->GetActorManager()->GetActorById(
            object->actor_instance_id);
        if (actor != ActorManager::ACTORPTR_NULL)
        {
            return; // We're done.
        }
    }

    ActorSpawnRequest* rq = new ActorSpawnRequest;
    rq->asr_instance_id = object->actor_instance_id;
    rq->asr_position = object->position;
    rq->asr_filename = object->name;
    rq->asr_rotation = TObjParser::CalcRotation(object->rotation, rot_yxz);
    rq->asr_origin = ActorSpawnRequest::Origin::TERRN_DEF;
    rq->asr_free_position = (object->special_object_type == TObjSpecialObject::TRUCK2);
    rq->asr_terrn_machine = (object->special_object_type == TObjSpecialObject::MACHINE);
    App::GetGameContext()->PushMessage(Message(MSG_SIM_SPAWN_ACTOR_REQUESTED, (void*)rq));
}

void TerrainObjectManager::LoadPredefinedActors()
{
    // in netmode, don't load other actors!
    if (RoR::App::mp_state->getEnum<MpState>() == RoR::MpState::CONNECTED)
    {
        return;
    }

    for (TerrainEditorObjectPtr object : m_editor_objects)
    {
        if (object->special_object_type == TObjSpecialObject::NONE)
        {
            continue; // Skip static objects
        }

        if ((object->special_object_type == TObjSpecialObject::BOAT) && !terrainManager->HasWater())
        {
            continue; // Don't spawn boats if there's no water.
        }

        this->SpawnSinglePredefinedActor(object);
    }
}

static const float MAX_HEIGHT = 2.f; // From the ground; vegetation under a flyover or above a tunnel stays

RoadFootprint TerrainObjectManager::BuildRoadFootprint()
{
    auto is_on_ground = [this](Vector3 const& position)
    {
        return std::abs(position.y - terrainManager->getHeightAt(position.x, position.z)) < MAX_HEIGHT;
    };

    RoadFootprint footprint;
    for (int i = 0; i < m_procedural_manager->getNumObjects(); i++)
    {
        for (TerrainRoadBuilder::Segment const& segment : TerrainRoadBuilder::GetSegments(m_procedural_manager->getObject(i)))
        {
            if (segment.is_on_ground && (is_on_ground(segment.start) || is_on_ground(segment.end)))
            {
                footprint.AddStrip(segment.start, segment.end, segment.half_width, segment.GetTreeClearance());
            }
        }
    }
    for (ProceduralManager::Junction const& junction : m_procedural_manager->findJunctions())
    {
        ProceduralPointPtr const& joined_end = junction.road->points[junction.is_road_start ? 0 : junction.road->getNumPoints() - 1];
        std::vector<Vector3> const& outline = junction.mouth->outline;
        for (std::array<int, 3> const& triangle : junction.mouth->triangles)
        {
            footprint.AddTriangle(outline[triangle[0]], outline[triangle[1]], outline[triangle[2]], joined_end->bwidth, TerrainRoadBuilder::TREE_CLEARANCE);
        }
    }
    for (TerrainEditorObjectPtr const& object : m_clearing_objects) { this->AddObjectFootprint(footprint, object); }
    return footprint;
}

std::array<Vector3, 4> TerrainObjectManager::GetGroundCorners(AxisAlignedBox const& mesh_box, bool mode_standard, Vector3 const& position, Vector3 const& rotation)
{
    const Vector3 low = mesh_box.getMinimum(), high = mesh_box.getMaximum();
    std::array<Vector3, 4> corners = { low, Vector3(high.x, low.y, low.z),
        mode_standard ? Vector3(high.x, low.y, high.z) : Vector3(high.x, high.y, low.z),
        mode_standard ? Vector3(low.x, low.y, high.z) : Vector3(low.x, high.y, low.z) };
    const Quaternion orientation = CalcObjectOrientation(rotation, mode_standard);
    for (Vector3& corner : corners) { corner = position + orientation * corner; }
    return corners;
}

std::vector<Vector3> TerrainObjectManager::GetMeshTriangles(MeshPtr const& mesh, Vector3 const& scale, bool mode_standard) const
{
    size_t num_vertices = 0, num_indices = 0;
    Vector3* vertices = nullptr;
    unsigned* indices = nullptr;
    terrainManager->GetCollisions()->getMeshInformation(mesh.get(), num_vertices, vertices, num_indices, indices, Vector3::ZERO,
        CalcObjectOrientation(Vector3::ZERO, mode_standard), scale);
    std::vector<Vector3> triangles;
    triangles.reserve(num_indices);
    for (size_t i = 0; i < num_indices; i++) { triangles.push_back(vertices[indices[i]]); }
    delete[] vertices;
    delete[] indices;
    return triangles;
}

bool TerrainObjectManager::AddObjectFootprint(RoadFootprint& footprint, TerrainEditorObjectPtr const& object) const
{
    static const float MARGIN = 0.2f;            // Of the grass
    static const float MAX_TREE_CLEARANCE = 4.f; // The branches must not grow into a house

    if (!object->mesh_box.isFinite())
        return false;

    const std::array<Vector3, 4> corners = GetGroundCorners(object->mesh_box, object->mode_standard, object->position, object->rotation);
    const Vector3 center = (corners[0] + corners[2]) * 0.5f;
    if (center.y - terrainManager->getHeightAt(center.x, center.z) > MAX_HEIGHT)
        return false;

    const float clearance = std::min({ MAX_TREE_CLEARANCE, corners[0].distance(corners[1]) * 0.5f, corners[1].distance(corners[2]) * 0.5f });
    footprint.AddTriangle(corners[0], corners[1], corners[2], MARGIN, clearance);
    footprint.AddTriangle(corners[0], corners[2], corners[3], MARGIN, clearance);
    return true;
}

void TerrainObjectManager::SetClearsVegetation(TerrainEditorObjectPtr const& object)
{
    object->clears_vegetation = true;
    if (!object->mesh_box.isNull()) { m_clearing_objects.push_back(object); }
}

void TerrainObjectManager::ClearRoads()
{
    m_road_footprint_revision = m_procedural_manager->getRevision();
    m_footprint_places = GetPlaces(m_clearing_objects);
    if (m_map_vegetation.empty())
        return;

    const RoadFootprint before = m_road_footprint;
    m_road_footprint = this->BuildRoadFootprint();
    for (RoadFootprint::Area const& area : m_road_footprint.GetDifferences(before))
    {
        for (Forests::PagedGeometry* geom : m_map_vegetation)
        {
            geom->reloadGeometryPages(TBounds(area.min_x, area.min_z, area.max_x, area.max_z));
        }
    }

    if (!m_map_trees.empty())
    {
        App::GetGameContext()->GetActorManager()->SyncWithSimThread(); // The physics reads the collisions
    }
    for (MapTree& tree : m_map_trees)
    {
        const bool was_left_out = tree.is_left_out;
        tree.is_left_out = m_road_footprint.CoversTree(tree.position.x, tree.position.z);
        if (tree.is_left_out && !was_left_out)
        {
            for (int tri : tree.collision_tris)
            {
                terrainManager->GetCollisions()->removeCollisionTri(tri);
            }
            tree.collision_tris.clear();
        }
        else if (was_left_out && !tree.is_left_out)
        {
            this->AddMapTreeCollision(tree);
        }
    }
}

TerrainObjectManager::ObjectPlaces TerrainObjectManager::GetPlaces(std::vector<TerrainEditorObjectPtr> const& objects)
{
    ObjectPlaces places;
    for (TerrainEditorObjectPtr const& object : objects) { places.push_back({ object->position, object->rotation }); }
    return places;
}

void TerrainObjectManager::RefreshRailTracks()
{
    std::vector<RailTrack> tracks;
    for (TerrainEditorObjectPtr const& rail : m_rails)
    {
        tracks.push_back(MakeRailTrack(rail->name, rail->position, CalcObjectOrientation(rail->rotation, /*mode_standard:*/true)));
    }

    if (App::sim_state->getEnum<SimState>() == SimState::EDITOR_MODE)
    {
        std::vector<RailTrack> const& old_tracks = m_procedural_manager->getRailTracks();
        std::vector<RailTrack> new_tracks;
        std::copy_if(tracks.begin(), tracks.end(), std::back_inserter(new_tracks),
            [&old_tracks](RailTrack const& track) { return std::find(old_tracks.begin(), old_tracks.end(), track) == old_tracks.end(); });
        m_procedural_manager->enableLevelCrossings(new_tracks);
    }
    m_procedural_manager->setRailTracks(tracks);
    m_rail_places = GetPlaces(m_rails);
    m_are_rails_changed = false;
}

void TerrainObjectManager::UpdateRailTracks(float dt)
{
    const float DELAY = 0.1f; // Not while a piece is being moved

    const ObjectPlaces places = GetPlaces(m_rails);
    if (places != m_rail_places)
    {
        m_rail_places = places;
        m_are_rails_changed = true;
        m_rails_unchanged_time = 0.f;
        return;
    }
    m_rails_unchanged_time += dt;
    if (m_are_rails_changed && m_rails_unchanged_time >= DELAY)
    {
        App::GetGameContext()->GetActorManager()->SyncWithSimThread(); // The physics reads the collisions
        this->RefreshRailTracks();
        m_procedural_manager->updateJunctions();
    }
}

void TerrainObjectManager::UpdateRoads(float dt)
{
    const float DELAY = 0.3f; // Vegetation is slow to build, so not while a road or building is being dragged

    const int revision = m_procedural_manager->getRevision();
    const ObjectPlaces places = GetPlaces(m_clearing_objects);
    m_road_unchanged_time = (revision == m_road_revision && places == m_clearing_places) ? m_road_unchanged_time + dt : 0.f;
    m_road_revision = revision;
    if (m_road_unchanged_time >= DELAY && App::sim_state->getEnum<SimState>() != SimState::EDITOR_MODE) // There, roads change all the time
    {
        m_procedural_manager->buildFarRoads();
    }
    m_clearing_places = places;
    if ((revision != m_road_footprint_revision || places != m_footprint_places) && m_road_unchanged_time >= DELAY)
    {
        this->ClearRoads();
    }
}

void TerrainObjectManager::AddTreeRanges(Forests::PagedGeometry* geom)
{
    TreeRanges tree = { geom, {} };
    for (Forests::GeometryPageManager* level : geom->getDetailLevels()) { tree.ranges.push_back(level->getFarRange()); }
    m_tree_ranges.push_back(tree);
    ScaleTreeRanges(tree, m_view_distance);
}

void TerrainObjectManager::ScaleTreeRanges(TreeRanges const& tree, float factor)
{
    size_t i = 0;
    float near_range = 0.f;
    for (Forests::GeometryPageManager* level : tree.geom->getDetailLevels())
    {
        level->setNearRange(near_range);
        near_range = tree.ranges[i++] * factor;
        level->setFarRange(near_range);
    }
}

void TerrainObjectManager::SetViewDistance(float factor)
{
    if (factor == m_view_distance)
        return;

    m_view_distance = factor;
    for (TreeRanges const& tree : m_tree_ranges) { ScaleTreeRanges(tree, factor); }
    // Objects may be limited by the map or by their definition. Their LODs: see `GfxScene::UpdateScene()`
    App::GetCameraManager()->GetCamera()->setUseRenderingDistance(factor <= 1.f);
}

bool TerrainObjectManager::UpdateTerrainObjects(float dt)
{
    const bool is_editing = App::sim_state->getEnum<SimState>() == SimState::EDITOR_MODE;
    this->SetViewDistance(is_editing ? Math::Clamp(App::sim_editor_view_distance->getFloat(), 1.f, 10.f) : 1.f);

    this->UpdateRailTracks(dt);
    this->UpdateRoads(dt);
    m_painted_grass.Update(dt);

    for (auto geom : m_paged_geometry)
    {
        geom->update();
    }
    Forests::StaticBillboardSet::updateAll(App::GetCameraManager()->GetCamera()->getDerivedDirection()); // Those of all together

    this->UpdateStaticBatches();
    m_procedural_manager->updateFarRoads(App::GetCameraManager()->GetCamera()->getDerivedPosition());
    this->UpdateAnimatedObjects(dt);
    this->UpdateParticleEffectObjects();

    return true;
}

void TerrainObjectManager::ProcessODefCollisionBoxes(TerrainEditorObjectPtr obj, ODefDocument* odef, const TerrainEditorObjectPtr& params, bool race_event)
{
    for (ODefCollisionBox& cbox : odef->collision_boxes)
    {
        if (params->enable_collisions && (App::sim_races_enabled->getBool() || !race_event))
        {
            // Validate AABB (minimum corners must be less or equal to maximum corners)
            if (cbox.aabb_min.x > cbox.aabb_max.x || cbox.aabb_min.y > cbox.aabb_max.y || cbox.aabb_min.z > cbox.aabb_max.z)
            {
                // Only log to console if invoked from Console UI or script.
                std::string msg = "Skipping invalid collision box, min: " + TOSTRING(cbox.aabb_min) + ", max: " + TOSTRING(cbox.aabb_max);
                if (App::app_state->getEnum<AppState>() == AppState::SIMULATION)
                {
                    App::GetConsole()->putMessage(Console::CONSOLE_MSGTYPE_TERRN, Console::CONSOLE_SYSTEM_WARNING, msg);
                }
                else
                {
                    LOG(fmt::format("[ODEF] {}", msg));
                }
                continue;
            }

            int boxnum = terrainManager->GetCollisions()->addCollisionBox(
                cbox.is_rotating, cbox.is_virtual, params->position, params->rotation,
                cbox.aabb_min, cbox.aabb_max, cbox.box_rot, cbox.event_name,
                params->instance_name, cbox.reverb_preset_name, cbox.force_cam_pos,
                cbox.cam_pos, cbox.scale, cbox.direction, cbox.event_filter,
                params->script_handler);

            obj->static_collision_boxes.push_back(boxnum);
        }
    }
}

// ---------------------------------------------------------------------------------------------
// Static terrain objects (gfx_static_objects): the plain meshes of the .tobj files (fences, rocks, road pieces...)
// are merged into OGRE StaticGeometry regions - one draw call per region and material instead of one per object.
// Objects stay in the editor list with their entity, but outside of the scene: OGRE goes through all parts of an object for
// each view before it looks whether it's hidden. Moving or destroying one takes it out of its batch.

// StaticGeometry region size: each region draws its objects with one call per material
static const Ogre::Vector3 STATIC_GEOMETRY_REGION_SIZE(200.f, 1000.f, 200.f);

// Small regions are good nearby, as most of them are outside of the picture and the shadow maps. But hundreds of them are seen in the
// distance. So all objects of a large block are in a second StaticGeometry with one region, for when the camera is far from the whole block.
const float TerrainObjectManager::STATIC_BLOCK_SIZE = 1600.f;
static const float STATIC_BLOCK_FAR_DISTANCE = 1000.f; // From the edge of the block

// StaticGeometry addresses regions -512..511 per axis around its origin (REGION_MIN_INDEX/REGION_MAX_INDEX in
// OgreStaticGeometry.cpp); an object reaching further makes the whole StaticGeometry fail to build
static bool IsInStaticGeometryRange(const Ogre::AxisAlignedBox& bounds, const Ogre::Vector3& region_size)
{
    if (!bounds.isFinite())
    {
        return false;
    }
    const Ogre::Vector3 lowest = region_size * -512.f;
    const Ogre::Vector3 beyond = region_size * 512.f;
    const Ogre::Vector3& min = bounds.getMinimum();
    const Ogre::Vector3& max = bounds.getMaximum();
    return min.x >= lowest.x && min.y >= lowest.y && min.z >= lowest.z
        && max.x < beyond.x && max.y < beyond.y && max.z < beyond.z;
}

void TerrainObjectManager::BakeStaticObjects()
{
    if (!App::gfx_static_objects->getBool())
    {
        return;
    }

    Ogre::SceneManager* sm = App::GetGfxScene()->GetSceneManager();
    const float lod_range = Ogre::Math::Clamp(App::gfx_lod_range->getFloat(), 0.1f, 10.f);
    const Ogre::Vector3 region_size = STATIC_GEOMETRY_REGION_SIZE;
    int num_incompatible = 0;
    std::map<std::string, std::string> incompatibility_by_mesh; // mesh name -> reason, empty = can be batched

    for (TerrainEditorObjectPtr& obj : m_editor_objects)
    {
        if (!obj->static_geometry_candidate || obj->static_geometry_baked || obj->static_object_node == nullptr)
        {
            continue;
        }

        for (Ogre::MovableObject* mova : obj->static_object_node->getAttachedObjects())
        {
            if (mova->getMovableType() != Ogre::MOT_ENTITY)
            {
                continue;
            }
            Ogre::Entity* ent = static_cast<Ogre::Entity*>(mova);
            if (!ent->getVisible()) // not isVisible(): that also checks the viewport mask (none while loading)
            {
                continue;
            }
            auto found = incompatibility_by_mesh.find(ent->getMesh()->getName());
            if (found == incompatibility_by_mesh.end())
            {
                const std::string reason = GetStaticGeometryIncompatibility(ent->getMesh());
                if (!reason.empty())
                {
                    LOG(fmt::format("[RoR|Terrain] Static terrain objects: '{}' stays an entity ({})", ent->getMesh()->getName(), reason));
                }
                found = incompatibility_by_mesh.emplace(ent->getMesh()->getName(), reason).first;
            }
            if (!found->second.empty())
            {
                num_incompatible++;
                continue;
            }
            if (!IsInStaticGeometryRange(ent->getWorldBoundingBox(true), region_size))
            {
                LOG(fmt::format("[RoR|Terrain] Static terrain objects: '{}' ({}) stays an entity (outside the StaticGeometry range)",
                    ent->getName(), ent->getMesh()->getName()));
                num_incompatible++;
                continue;
            }

            // One batch per rendering distance (StaticGeometry has a single one), shadow casting
            // and mesh LOD strategy (a StaticGeometry region refuses to mix strategies)
            const int dist = (int)ent->getRenderingDistance();
            const bool shadows = ent->getCastShadows();
            const Ogre::LodStrategy* lod_strategy = ent->getMesh()->getLodStrategy();
            const std::string lod_name = lod_strategy ? lod_strategy->getName() : "none";
            const Ogre::Vector3 centre = ent->getWorldBoundingBox(true).getCenter();
            const int block_x = static_cast<int>(std::floor(centre.x / STATIC_BLOCK_SIZE));
            const int block_z = static_cast<int>(std::floor(centre.z / STATIC_BLOCK_SIZE));
            StaticBatch& batch = m_static_batches[StaticBatchKey(dist, shadows, lod_name, block_x, block_z)];
            batch.bounds.merge(ent->getWorldBoundingBox());
            if (batch.geom == nullptr)
            {
                batch.geom = sm->createStaticGeometry(fmt::format("TerrainObjects/{}/{}/{}/{}/{}/{}", (void*)this, dist, shadows ? "s" : "ns", lod_name, block_x, block_z));
                batch.geom->setRegionDimensions(region_size);
                batch.geom->setRenderingDistance((float)dist); // already scaled by gfx_lod_range
                batch.geom->setCastShadows(shadows);
            }
            batch.members.push_back({ obj.GetRef(), ent, obj->static_object_node->getParentSceneNode() });
            ent->setVisible(false);
            obj->static_geometry_baked = true;
        }

        Ogre::SceneNode* node = obj->static_object_node;
        if (obj->static_geometry_baked && node->numAttachedObjects() == 1 && node->numChildren() == 0) // Else something else is drawn there
        {
            node->getParentSceneNode()->removeChild(node);
        }
    }

    // Count after building: a group OGRE refused has fallen back to regular entities
    size_t num_baked = 0;
    size_t num_groups = 0;
    for (auto& entry : m_static_batches)
    {
        this->RebuildStaticBatch(entry.second);
        if (!entry.second.members.empty())
        {
            this->BuildFarStaticBatch(entry.first, entry.second);
            num_baked += entry.second.members.size();
            num_groups++;
        }
    }
    LOG(fmt::format("[RoR|Terrain] Static terrain objects: {} meshes batched in {} StaticGeometry groups, {} meshes kept as entities (LOD range {:.1f})",
        num_baked, num_groups, num_incompatible, lod_range));
}

std::string TerrainObjectManager::GetStaticGeometryIncompatibility(const Ogre::MeshPtr& mesh)
{
    // StaticGeometry keeps only the full detail mesh of manual LOD levels (separate .mesh files)
    if (mesh->hasManualLodLevel())
    {
        return "manual LOD levels";
    }

    return "";
}

void TerrainObjectManager::SetInScene(Ogre::StaticGeometry* geom, bool is_in_scene)
{
    Ogre::SceneNode* root = App::GetGfxScene()->GetSceneManager()->getRootSceneNode();
    for (auto const& region : geom->getRegions())
    {
        Ogre::SceneNode* node = region.second->getParentSceneNode();
        if (is_in_scene == (node->getParent() != nullptr))
            continue;

        if (is_in_scene)
        {
            root->addChild(node);
        }
        else
        {
            root->removeChild(node);
        }
    }
}

void TerrainObjectManager::ReturnToScene(StaticMember const& member)
{
    member.entity->setVisible(true);
    if (member.object->static_object_node->getParent() == nullptr)
    {
        member.parent_node->addChild(member.object->static_object_node);
    }
}

void TerrainObjectManager::AddToStaticGeometry(Ogre::StaticGeometry* geom, StaticMember const& member)
{
    Ogre::SceneNode* node = member.object->static_object_node;
    node->_update(/*updateChildren=*/false, /*parentHasChanged=*/true);
    geom->addEntity(member.entity, node->_getDerivedPosition(), node->_getDerivedOrientation(), node->_getDerivedScale());
}

void TerrainObjectManager::BuildFarStaticBatch(StaticBatchKey const& key, StaticBatch& batch)
{
    if (std::get<0>(key) > 0 || batch.geom->getRegions().size() < 2)
        return; // Not drawn in the distance anyway, or already one region

    batch.far_geom = CreateFarGeometry(batch.geom->getName() + "/far", batch.bounds, std::get<1>(key), [&batch](Ogre::StaticGeometry* geom)
        {
            for (auto const& member : batch.members)
            {
                AddToStaticGeometry(geom, member);
            }
        });
}

Ogre::StaticGeometry* TerrainObjectManager::CreateFarGeometry(std::string const& name, Ogre::AxisAlignedBox const& bounds, bool cast_shadows,
    std::function<void(Ogre::StaticGeometry*)> const& add_entities)
{
    Ogre::SceneManager* sm = App::GetGfxScene()->GetSceneManager();
    Ogre::StaticGeometry* geom = sm->createStaticGeometry(name);
    try
    {
        const Ogre::Vector3 region_size = bounds.getSize() * 1.1f + Ogre::Vector3(1.f);
        geom->setOrigin(bounds.getCenter() - region_size * 0.5f); // All members are inside of the first region
        geom->setRegionDimensions(region_size);
        geom->setCastShadows(cast_shadows);
        add_entities(geom);
        geom->build();
        SetInScene(geom, false);
        return geom;
    }
    catch (Ogre::Exception& e)
    {
        LOG(fmt::format("[RoR|Terrain] '{}': no version for the distance. {}", name, e.getDescription()));
        sm->destroyStaticGeometry(geom);
        return nullptr;
    }
}

bool TerrainObjectManager::IsBlockFar(Ogre::AxisAlignedBox const& bounds, Ogre::Vector3 const& camera_position, bool was_far)
{
    const float HYSTERESIS = 50.f; // Meters
    return bounds.distance(camera_position) > STATIC_BLOCK_FAR_DISTANCE + (was_far ? -HYSTERESIS : HYSTERESIS);
}

void TerrainObjectManager::UpdateStaticBatches()
{
    const Ogre::Vector3 position = App::GetCameraManager()->GetCamera()->getDerivedPosition();
    for (auto& entry : m_static_batches)
    {
        StaticBatch& batch = entry.second;
        if (batch.far_geom == nullptr)
            continue;

        const bool is_far = IsBlockFar(batch.bounds, position, batch.is_far);
        if (is_far != batch.is_far)
        {
            batch.is_far = is_far;
            SetInScene(batch.geom, !is_far);
            SetInScene(batch.far_geom, is_far);
        }
    }
}

void TerrainObjectManager::RebuildStaticBatch(StaticBatch& batch)
{
    if (batch.far_geom != nullptr)
    {
        // An object was taken out in the terrain editor. The small regions are enough from now on, building both would take too long there
        App::GetGfxScene()->GetSceneManager()->destroyStaticGeometry(batch.far_geom);
        batch.far_geom = nullptr;
        batch.is_far = false;
    }
    batch.geom->reset();
    try
    {
        for (auto& member : batch.members)
        {
            AddToStaticGeometry(batch.geom, member);
        }
        if (!batch.members.empty())
        {
            batch.geom->build();
        }
    }
    catch (Ogre::Exception& e)
    {
        // Never let batching break the terrain load - fall back to the regular entities
        LOG(fmt::format("[RoR|Terrain] Static terrain objects: batch '{}' failed ({} meshes), using regular entities. {}",
            batch.geom->getName(), batch.members.size(), e.getDescription()));
        batch.geom->reset();
        for (auto& member : batch.members)
        {
            ReturnToScene(member);
            member.object->static_geometry_baked = false;
        }
        batch.members.clear();
    }
}

void TerrainObjectManager::UnbakeObject(TerrainEditorObject* obj)
{
    if (!obj->static_geometry_baked)
        return;
    obj->static_geometry_baked = false;

    for (auto& entry : m_static_batches)
    {
        StaticBatch& batch = entry.second;
        const size_t before = batch.members.size();
        auto end = std::remove_if(batch.members.begin(), batch.members.end(),
            [obj](StaticMember const& member)
            {
                if (member.object != obj)
                    return false;
                ReturnToScene(member);
                return true;
            });
        batch.members.erase(end, batch.members.end());
        if (batch.members.size() != before)
        {
            this->RebuildStaticBatch(batch);
        }
    }
}

void TerrainObjectManager::FindBatchedObjects(Ogre::Ray const& ray, std::vector<std::pair<Ogre::Real, Ogre::MovableObject*>>& results)
{
    for (auto const& entry : m_static_batches)
    {
        for (StaticMember const& member : entry.second.members)
        {
            const std::pair<bool, Ogre::Real> hit = ray.intersects(member.entity->getWorldBoundingBox(/*derive:*/true));
            if (hit.first && !member.entity->isInScene())
            {
                results.push_back(std::make_pair(hit.second, member.entity));
            }
        }
    }
}

void TerrainObjectManager::QueueStaticObjects(Ogre::Camera* camera, Ogre::RenderQueue* queue)
{
    Ogre::VisibleObjectsBoundsInfo bounds;
    m_procedural_manager->getGroupingSceneNode()->_findVisibleObjects(camera, queue, &bounds, true, false, false);
    m_procedural_manager->queueFarRoads(camera, queue);
    for (TerrainEditorObjectPtr const& object : m_editor_objects)
    {
        if (object->static_object_node != nullptr)
        {
            object->static_object_node->_findVisibleObjects(camera, queue, &bounds, true, false, false);
        }
    }
    for (auto& entry : m_static_batches) // Their entities are hidden. The small regions, this isn't about the distance
    {
        if (entry.second.geom == nullptr)
            continue;
        for (auto const& region : entry.second.geom->getRegions())
        {
            if (camera->isVisible(region.second->getWorldBoundingBox(true)))
            {
                queue->processVisibleObject(region.second, camera, false, &bounds);
            }
        }
    }
}

Ogre::SceneNode* TerrainObjectManager::getGroupingSceneNode()
{
    // This has no effect on rendering, it just helps users to diagnose the scene graph.
    // --------------------------------------------------------------------------------

    if (m_angelscript_grouping_node)
        return m_angelscript_grouping_node;
    else if (m_tobj_grouping_node)
        return m_tobj_grouping_node;
    else if (m_terrn2_grouping_node)
        return m_terrn2_grouping_node;
    else
        return App::GetGfxScene()->GetSceneManager()->getRootSceneNode();
}

TerrainEditorObjectID_t TerrainObjectManager::FindEditorObjectByInstanceName(std::string const& needle_instance_name)
{
    // Is this the right 'ModernC++' approach? :/
    auto itor = std::find_if(m_editor_objects.begin(), m_editor_objects.end(),
        [needle_instance_name](TerrainEditorObjectPtr& obj) { return obj->instance_name == needle_instance_name; });
    if (itor != m_editor_objects.end())
    {
        return static_cast<int>(std::distance(m_editor_objects.begin(), itor));
    }
    else
    {
        return TERRAINEDITOROBJECTID_INVALID;
    }
}

void TerrainObjectManager::SetPagedGeometryAttached(bool attached)
{
    // Detaching the grouping nodes takes trees/grass out of the scene graph without touching the visibility
    // the paging system has set on the individual pages.
    if (!attached)
    {
        if (!m_paged_detached.empty())
            return;
        for (Forests::PagedGeometry* geom : m_paged_geometry)
        {
            Ogre::SceneNode* node = geom->getSceneNode();
            Ogre::SceneNode* parent = node ? node->getParentSceneNode() : nullptr;
            if (parent)
            {
                parent->removeChild(node);
                m_paged_detached.push_back(std::make_pair(node, parent));
            }
        }
    }
    else
    {
        for (auto& np : m_paged_detached)
            np.second->addChild(np.first);
        m_paged_detached.clear();
    }
}

int TerrainObjectManager::GetEditorTobjIndex()
{
    std::string base, extension;
    Ogre::StringUtil::splitBaseFilename(terrainManager->getCacheEntry()->fname, base, extension);
    const std::string filename = base + "-editor.tobj";
    for (size_t i = 0; i < m_tobj_cache.size(); i++)
    {
        if (m_tobj_cache[i]->document_name == filename)
            return static_cast<int>(i);
    }

    TObjDocumentPtr document(new TObjDocument());
    document->document_name = filename;
    document->rot_yxz = false;
    m_tobj_cache.push_back(document);
    return static_cast<int>(m_tobj_cache.size()) - 1;
}

bool TerrainObjectManager::RestoreEditorObject(int tobj_cache_id, const std::string& name, const Ogre::Vector3& pos, const Ogre::Vector3& rot,
    const std::string& instancename, const std::string& type, const std::string& comments, float rendering_distance)
{
    const size_t count = m_editor_objects.size();
    m_tobj_cache_active_id = tobj_cache_id;
    try
    {
        this->LoadTerrainObject(name, pos, rot, instancename, type, rendering_distance);
    }
    catch (...) // Incomplete content, for example a missing collision mesh; what was loaded so far stays
    {
        RoR::HandleGenericException(fmt::format("Error loading object '{}'", name), HANDLEGENERICEXCEPTION_CONSOLE);
    }
    m_tobj_cache_active_id = -1;
    if (m_editor_objects.size() == count)
        return false;

    m_editor_objects.back()->tobj_comments = comments;
    return true;
}

static const float MIN_TREE_SCALE = 0.01f;
static const float MAX_TREE_SCALE = 20.f;

void TerrainObjectManager::CreatePaintedVegetation()
{
    App::GetContentManager()->AddResourcePack(ContentManager::ResourcePack::PAGED);
    const Vector3 size = terrainManager->getMaxTerrainSize();
    const TBounds bounds(0, 0, size.x, size.z);
    const float range = terrainManager->getPagedDetailFactor() * Ogre::Math::Clamp(App::gfx_lod_range->getFloat(), 0.1f, 10.f);
    const float batch_range = std::max(10.f, 150.f * range);
    const float impostor_range = std::max(20.f, 700.f * range);

    // Big pages: fewer batches. But pages which reach much further than the detail level waste triangles
    const float page_size = (batch_range >= 100.f) ? 100.f : 50.f;
    m_painted_vegetation = new PagedGeometry(nullptr, page_size, this->getGroupingSceneNode()->createChildSceneNode());
    m_painted_vegetation->setTempDir(App::sys_cache_dir->getStr() + PATH_SLASH);
    m_painted_vegetation->setCamera(App::GetCameraManager()->GetCamera());
    m_painted_vegetation->setInfinite();
    m_painted_vegetation->setBounds(bounds);
    AddTreeDetailLevels(m_painted_vegetation, batch_range, 50.f, impostor_range, 50.f, size.x, size.z);
    this->AddTreeRanges(m_painted_vegetation);

    m_painted_tree_loader = new TreeLoader2D(m_painted_vegetation, bounds);
    m_painted_tree_loader->setMinimumScale(MIN_TREE_SCALE); // Range of the stored scale
    m_painted_tree_loader->setMaximumScale(MAX_TREE_SCALE);
    m_painted_tree_loader->setHeightFunction(&getTerrainHeight);
    m_painted_vegetation->setPageLoader(m_painted_tree_loader);
    m_paged_geometry.push_back(m_painted_vegetation);
    m_tree_loaders.push_back(m_painted_tree_loader);
}

std::vector<TerrainObjectManager::TreeCrown> TerrainObjectManager::GetTreeCrowns()
{
    std::vector<TreeCrown> crowns;
    for (TreeLoader2D* loader : m_tree_loaders)
    {
        for (TreeLoader2D::PreparedTree const& tree : loader->calculateAllTrees())
        {
            Ogre::AxisAlignedBox const& box = tree.entity->getMesh()->getBounds();
            const Vector3 half_size = box.getHalfSize() * tree.scale;
            crowns.push_back({ tree.position + Vector3::UNIT_Y * box.getMaximum().y * tree.scale, 0.5f * (half_size.x + half_size.z) });
        }
    }
    return crowns;
}

Ogre::Entity* TerrainObjectManager::FetchTreeEntity(std::string const& mesh)
{
    if (App::gfx_vegetation_mode->getEnum<GfxVegetation>() == GfxVegetation::NONE)
        return nullptr; // The trees are still kept and saved

    Ogre::Entity* entity = this->GetTreeEntity(mesh);
    if (entity == nullptr)
    {
        if (m_painted_vegetation == nullptr)
        {
            this->CreatePaintedVegetation();
        }
        entity = CreateTreeEntity(fmt::format("editor_tree_{}", m_tree_entities.size()), mesh);
        m_tree_entities[mesh] = entity;
    }
    return entity;
}

Ogre::Entity* TerrainObjectManager::GetTreeEntity(std::string const& mesh) const
{
    auto found = m_tree_entities.find(mesh);
    return found != m_tree_entities.end() ? found->second : nullptr;
}

int TerrainObjectManager::AddPaintedTree(TObjTreeInstance const& tree, int id)
{
    if (id < 0)
    {
        id = m_next_tree_id++;
    }
    // Listed first: a tree which can't be shown here (missing mesh) must still be saved with the terrain
    PaintedTree& painted = m_painted_trees[id];
    painted.def = tree;

    try
    {
        Ogre::Entity* entity = this->FetchTreeEntity(tree.mesh);
        if (entity != nullptr)
        {
            const Vector3 pos(tree.x, 0.f, tree.z);
            m_painted_tree_loader->addTree(entity, pos, Ogre::Degree(tree.yaw), Ogre::Math::Clamp(tree.scale, MIN_TREE_SCALE, MAX_TREE_SCALE));
        }
        if (!tree.collision_mesh.empty())
        {
            const Vector3 pos(tree.x, terrainManager->getHeightAt(tree.x, tree.z), tree.z);
            terrainManager->GetCollisions()->addCollisionMesh(tree.mesh, tree.collision_mesh, pos,
                Quaternion(Ogre::Degree(tree.yaw), Vector3::UNIT_Y), Vector3(tree.scale, tree.scale, tree.scale), nullptr, &painted.collision_tris);
        }
    }
    catch (...)
    {
        RoR::HandleGenericException(fmt::format("Error adding tree '{}'", tree.mesh));
    }
    return id;
}

void TerrainObjectManager::RemovePaintedTree(int id)
{
    auto found = m_painted_trees.find(id);
    if (found == m_painted_trees.end())
        return;

    Ogre::Entity* entity = this->GetTreeEntity(found->second.def.mesh); // None if the tree isn't shown
    if (entity != nullptr)
    {
        m_painted_tree_loader->deleteTrees(Vector3(found->second.def.x, 0.f, found->second.def.z), 0.01f, entity); // Not the neighbours: a tree may be moved past them
    }
    for (int tri : found->second.collision_tris)
    {
        terrainManager->GetCollisions()->removeCollisionTri(tri);
    }
    m_painted_trees.erase(found);
}

void TerrainObjectManager::ReloadVegetation(std::vector<RoadFootprint::Area> const& areas)
{
    static const float MARGIN = 5.f; // Grass and trees reach beyond their place

    if (areas.empty())
        return;

    this->ClearRoads(); // A road may have been above or below the ground before
    for (RoadFootprint::Area const& area : areas)
    {
        for (Forests::PagedGeometry* geom : m_paged_geometry)
        {
            geom->reloadGeometryPages(TBounds(area.min_x - MARGIN, area.min_z - MARGIN, area.max_x + MARGIN, area.max_z + MARGIN));
        }
    }

    // Collision of the painted trees follows the ground
    std::map<int, PaintedTree> trees = m_painted_trees;
    for (auto const& pair : trees)
    {
        TObjTreeInstance const& tree = pair.second.def;
        const bool is_on_changed_ground = std::any_of(areas.begin(), areas.end(), [&tree](RoadFootprint::Area const& area)
        {
            return tree.x >= area.min_x && tree.x <= area.max_x && tree.z >= area.min_z && tree.z <= area.max_z;
        });
        if (is_on_changed_ground && !pair.second.collision_tris.empty())
        {
            this->RemovePaintedTree(pair.first);
            this->AddPaintedTree(tree, pair.first);
        }
    }
}
