/*
    This source file is part of Rigs of Rods
    Copyright 2005-2012 Pierre-Michel Ricordel
    Copyright 2007-2012 Thomas Fischer
    Copyright 2013-2023 Petr Ohlidal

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


#pragma once

#include "Application.h"

#include "ODefFileFormat.h"
#include "MeshObject.h"
#include "ProceduralManager.h"
#include "RoadFootprint.h"
#include "SimData.h"
#include "SurveyMapEntity.h"
#include "TerrainGrass.h"


#include "PagedGeometry.h"
#include "TObjFileFormat.h"


#include <functional>
#include <map>
#include <memory>
#include <string>
#include <tuple>
#include <unordered_map>
#include <vector>

namespace Forests { class TreeLoader2D; }

namespace RoR {

class StaticObjectFields;

/// @addtogroup Terrain
/// @{

struct Localizer
{
    LocalizerType type;
    Ogre::Vector3 position;
    Ogre::Quaternion rotation;
};
typedef std::vector<Localizer> LocalizerVec;

class TerrainObjectManager: public RefCountingObject<TerrainObjectManager>
{
    friend class Terrain;
public:

    struct PaintedTree
    {
        TObjTreeInstance def;
        std::vector<int> collision_tris;
    };

    TerrainObjectManager(Terrain* terrainManager);
    ~TerrainObjectManager();

    TerrainEditorObjectPtrVec& GetEditorObjects() { return m_editor_objects; }
    std::vector<TObjDocumentPtr>& GetTobjCache() { return m_tobj_cache; }
    void           LoadTObjFile(Ogre::String filename);
    bool           LoadTerrainObject(const Ogre::String& name, const Ogre::Vector3& pos, const Ogre::Vector3& rot, const Ogre::String& instancename, const Ogre::String& type, float rendering_distance = 0, bool enable_collisions = true, EvHandlerFuncID_t scripthandler = EVHANDLERFUNCID_INVALID, bool uniquifyMaterial = false);
    bool           LoadTerrainScript(const Ogre::String& filename);
    void           moveObjectVisuals(const Ogre::String& instancename, const Ogre::Vector3& pos);
    void           destroyObject(const Ogre::String& instancename);
    void           LoadTelepoints();

    /// @name Terrain editor
    /// @{
    int            GetEditorTobjIndex(); //!< The .tobj file which receives new content, added to the cache on first use
    std::string    MakeEditorInstanceName(); //!< A free name; its prefix keeps it out of the .tobj file
    void           EnsureUniqueInstanceName(TerrainEditorObjectPtr const& object); //!< `destroyObject()` and the undo history go by name
    static Ogre::Quaternion CalcObjectOrientation(Ogre::Vector3 const& rot, bool mode_standard); //!< Of the scene node; `rot` in degrees
    void           RefreshMovedObjects();    //!< Collisions and sounds of objects moved in the editor
    /// Returns false if the object isn't available (reported)
    bool           RestoreEditorObject(int tobj_cache_id, const std::string& name, const Ogre::Vector3& pos, const Ogre::Vector3& rot,
                       const std::string& instancename, const std::string& type, const std::string& comments, float rendering_distance);
    void           SetClearsVegetation(TerrainEditorObjectPtr const& object, bool clears_vegetation); //!< Grass and trees of the .tobj files aren't shown where it stands
    /// The base of an object's bounding box, in order around it
    static std::array<Ogre::Vector3, 4> GetGroundCorners(Ogre::AxisAlignedBox const& mesh_box, bool mode_standard, Ogre::Vector3 const& position, Ogre::Vector3 const& rotation);
    /// Of a mesh as an object without rotation, Y is up. Three corners each
    std::vector<Ogre::Vector3> GetMeshTriangles(Ogre::MeshPtr const& mesh, Ogre::Vector3 const& scale, bool mode_standard) const;
    /// Trees keep a distance which suits its size. False if it has no mesh or is well above the ground
    bool           AddObjectFootprint(RoadFootprint& footprint, TerrainEditorObjectPtr const& object) const;
    RoR::ODefDocument* FetchODef(std::string const & odef_name);
    int            AddPaintedTree(TObjTreeInstance const& tree, int id = -1); //!< Returns the ID; pass it to restore a removed tree
    void           RemovePaintedTree(int id);
    std::map<int, PaintedTree> const& GetPaintedTrees() const { return m_painted_trees; }
    Ogre::Entity*  GetTreeEntity(std::string const& mesh) const; //!< What all painted trees with this mesh are made from; null if they aren't shown
    TerrainGrass&  GetGrass() { return m_painted_grass; }
    /// Trees and grass take their height from the ground when (re)built. `areas`: where it changed
    void           ReloadVegetation(std::vector<RoadFootprint::Area> const& areas);
    /// @}
    void           SetPagedGeometryAttached(bool attached); //!< Survey map: render the terrain without trees/grass
    void           SpawnSinglePredefinedActor(TerrainEditorObjectPtr const& object);
    bool           GetEditorObjectFlagRotYXZ(TerrainEditorObjectPtr const& object);
    static Ogre::Quaternion CalcVehicleOrientation(TerrainEditorObjectPtr const& object); //!< Of a preloaded actor
    ActorPlace GetActorPlace(TerrainEditorObjectPtr const& object) { return this->GetActorPlace(object, this->CollectRailTracks()); }
    void           UpdateActorPlaces(); //!< After tracks, roads, objects or the ground were changed: moves those which stood on that
    std::vector<RailTrack> CollectRailTracks() const; //!< All tracks on the terrain: rail pieces and railways
    void           LoadPredefinedActors();
    bool           HasPredefinedActors() { return m_has_predefined_actors; };
    bool           UpdateTerrainObjects(float dt);
    float          GetViewDistance() const { return m_view_distance; }
    void           RefreshRailTracks();  //!< Tells the roads where they run across rails; call `ProceduralManager::updateJunctions()` afterwards
    void           ClearRoads();         //!< Leaves out grass and trees of the .tobj files where procedural roads and buildings are
    void           BakeStaticObjects();                     //!< Draws the plain .tobj meshes together (gfx_static_objects)
    void           FindBatchedObjects(Ogre::Ray const& ray, std::vector<std::pair<Ogre::Real, Ogre::MovableObject*>>& results); //!< Scene queries don't see them. With their distance
    void           UnbakeObject(TerrainEditorObject* obj);  //!< Takes an object out of its batch (it is being moved/destroyed)

    void ProcessTree(
        float yawfrom, float yawto,
        float scalefrom, float scaleto,
        char* ColorMap, char* DensityMap, char* treemesh, char* treeCollmesh,
        float gridspacing, float highdens,
        int minDist, int maxDist, int mapsizex, int mapsizez,
        Ogre::SceneNode* pagedGroupingNode);

    /// Throws if it can't be made
    /// @param density Used instead of the density map: 0 - 1 at x, z
    Forests::PagedGeometry* CreateGrass(TObjGrass const& grass, Ogre::SceneNode* grouping_node, std::function<float(float x, float z)> density = nullptr);
    void           DestroyGrass(Forests::PagedGeometry* grass);

    ActorPlace GetActorPlace(TerrainEditorObjectPtr const& object, std::vector<RailTrack> const& tracks);
    void ProcessPredefinedActor(int tobj_cache_id, const std::string& name, const Ogre::Vector3 position, const Ogre::Vector3 rotation, const TObjSpecialObject type);

    LocalizerVec& GetLocalizers() { return m_localizers; }

    ProceduralManagerPtr& getProceduralManager() { return m_procedural_manager; }
    Ogre::SceneNode* getGroupingSceneNode();
    Ogre::SceneNode* GetMapSceneNode() { return m_terrn2_grouping_node; } //!< All objects and roads are below it

    /// Roads and objects, without vegetation. For cameras which should see nothing else.
    void QueueStaticObjects(Ogre::Camera* camera, Ogre::RenderQueue* queue);
    void ShowAllStaticObjects(); //!< In full detail on the whole map, until the next `UpdateTerrainObjects()`

    struct TreeCrown
    {
        Ogre::Vector3 top;
        float         radius;
        Ogre::Entity* entity; //!< All trees of a kind have the same
    };
    static Ogre::ColourValue GetTreeColour(Ogre::Entity* entity); //!< Of its leaves, or of most of it if it has none
    std::vector<TreeCrown> GetTreeCrowns(); //!< Of all trees, for the survey map

protected:

    struct AnimatedObject
    {
        Ogre::Entity* ent;
        Ogre::SceneNode* node;
        Ogre::AnimationState* anim;
        float speedfactor;
    };

    struct ParticleEffectObject
    {
        Ogre::ParticleSystem* psys = nullptr;
        Ogre::SceneNode* node = nullptr;
    };

    struct NightLight //!< Of an object with the keyword 'lights_at_night'
    {
        Ogre::SceneNode* node = nullptr; //!< With the light and its glow
        float            darkness = 0.f; //!< See `SkyXManager::GetDarkness()`; it's switched on when it gets darker than this
    };

    // ODef processing functions

    void           AddObjectCollisions(TerrainEditorObjectPtr const& object, ODefDocument* odef);
    void           RemoveObjectCollisions(TerrainEditorObjectPtr const& object);
    void           ProcessODefCollisionBoxes(TerrainEditorObjectPtr obj, ODefDocument* odef, const TerrainEditorObjectPtr& params, bool race_event);
    
    // Update functions

    void           UpdateAnimatedObjects(float dt);
    void           UpdateParticleEffectObjects();
    void           UpdateNightLights();
    void           UpdateRailTracks(float dt); //!< Roads get or lose level crossings after rails were placed, moved or removed
    void           UpdateRoads(float dt); //!< Clears them after they were changed

    // Helpers

    void           AddNightLight(Ogre::SceneNode* node);
    TerrainEditorObjectID_t FindEditorObjectByInstanceName(std::string const& instance_name); //!< Returns offset to `m_editor_objects` or -1 if not found.

    // Variables

    LocalizerVec                          m_localizers;
    std::unordered_map<std::string, std::shared_ptr<RoR::ODefDocument>> m_odef_cache;
    std::vector<TObjDocumentPtr>          m_tobj_cache;
    int                                   m_tobj_cache_active_id = -1;
    TerrainEditorObjectPtrVec             m_editor_objects;
    bool                                  m_has_predefined_actors = false;
    std::vector<AnimatedObject>           m_animated_objects;
    std::vector<ParticleEffectObject>     m_particle_effect_objects;
    std::vector<NightLight>               m_night_lights;
    std::vector<MeshObject*>              m_mesh_objects;
    SurveyMapEntityVec                    m_map_entities;
    Terrain*                  terrainManager = nullptr;
    ProceduralManagerPtr      m_procedural_manager;
    int                       m_entity_counter = 0;
    int                       m_next_editor_instance = 1;
#ifdef USE_OPENAL
    std::vector<std::pair<TerrainEditorObject*, SoundScriptInstancePtr>> m_object_sounds;
#endif // USE_OPENAL
    Ogre::SceneNode*          m_terrn2_grouping_node = nullptr; //!< For a readable scene graph (via inspector script)
    Ogre::SceneNode*          m_tobj_grouping_node = nullptr; //!< For even more readable scene graph (via inspector script)
    Ogre::SceneNode*          m_angelscript_grouping_node = nullptr; //!< For even more readable scene graph (via inspector script)


public:
    /// One region with everything inside of `bounds`, not in the scene yet. Null if OGRE refused it
    static Ogre::StaticGeometry* CreateFarGeometry(std::string const& name, Ogre::AxisAlignedBox const& bounds, bool cast_shadows,
        std::function<void(Ogre::StaticGeometry*)> const& add_entities);
    static void    SetInScene(Ogre::StaticGeometry* geom, bool is_in_scene); //!< Outside, it costs nothing. Hiding it isn't enough
    static bool    IsBlockFar(Ogre::AxisAlignedBox const& bounds, Ogre::Vector3 const& camera_position, bool was_far);
    static const float STATIC_BLOCK_SIZE;
private:
    std::unique_ptr<StaticObjectFields> m_static_objects; //!< Plain objects which are drawn together (gfx_static_objects)

    std::vector<Forests::PagedGeometry*> m_paged_geometry;
    std::vector<Forests::TreeLoader2D*>  m_tree_loaders; //!< Page loaders of those in `m_paged_geometry` with trees
    std::vector<Forests::PagedGeometry*> m_map_vegetation; //!< Also in `m_paged_geometry`: grass and trees spread by density maps

    struct TreeRanges
    {
        Forests::PagedGeometry* geom;
        std::vector<float>      ranges; //!< How far each detail level reaches in the game, meters
    };
    void           AddTreeRanges(Forests::PagedGeometry* geom); //!< Once it has all its detail levels
    static void    ScaleTreeRanges(TreeRanges const& tree, float factor);
    void           SetViewDistance(float factor);
    std::vector<TreeRanges>              m_tree_ranges;
    float                                m_view_distance = 1.f; //!< See `sim_editor_view_distance`

    struct MapTree //!< One with a collision mesh
    {
        std::string      source_name;
        std::string      collision_mesh;
        Ogre::Vector3    position;
        Ogre::Degree     yaw;
        float            scale = 1.f;     //!< Of the collision mesh
        std::vector<int> collision_tris;
        bool             is_left_out = false; //!< On a road
    };
    void           AddMapTreeCollision(MapTree& tree);
    std::vector<MapTree> m_map_trees;

    RoadFootprint  BuildRoadFootprint();
    RoadFootprint  m_road_footprint;             //!< No vegetation here
    int            m_road_revision = 0;          //!< `ProceduralManager::getRevision()` when it was last looked at
    int            m_road_footprint_revision = 0; //!< ... when the footprint was made
    float          m_road_unchanged_time = 0.f;

    typedef std::vector<std::pair<Ogre::Vector3, Ogre::Vector3>> ObjectPlaces; //!< Position, rotation
    static ObjectPlaces GetPlaces(std::vector<TerrainEditorObjectPtr> const& objects);
    std::vector<TerrainEditorObjectPtr> m_clearing_objects; //!< With `clears_vegetation`, also in `m_editor_objects`
    ObjectPlaces   m_clearing_places;            //!< When they were last looked at
    ObjectPlaces   m_footprint_places;           //!< ... when the footprint was made

    std::vector<TerrainEditorObjectPtr> m_rails; //!< Plain track, also in `m_editor_objects`
    ObjectPlaces   m_rail_places; //!< When they were last looked at
    bool           m_are_rails_changed = false;
    float          m_rails_unchanged_time = 0.f;

    // All kinds of painted trees are paged together, then those with the same material are drawn at once
    void           CreatePaintedVegetation();
    Ogre::Entity*  FetchTreeEntity(std::string const& mesh); //!< Creates it if needed
    Forests::PagedGeometry*              m_painted_vegetation = nullptr; //!< Also in `m_paged_geometry`
    Forests::TreeLoader2D*               m_painted_tree_loader = nullptr;
    std::map<std::string, Ogre::Entity*> m_tree_entities; //!< By mesh
    std::map<int, PaintedTree>           m_painted_trees;
    int                              m_next_tree_id = 1;
    TerrainGrass                         m_painted_grass;
    std::vector<std::pair<Ogre::SceneNode*, Ogre::SceneNode*>> m_paged_detached; //!< (node, parent) while detached

};

/// @} // addtogroup Terrain

} // namespace RoR
