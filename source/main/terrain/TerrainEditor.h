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

#pragma once

#include "Application.h"
#include "RefCountingObject.h"
#include "SimData.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace RoR {

/// @addtogroup Terrain
/// @{

// The tools aren't included: their headers declare `Ogre::Terrain`, ambiguous with `RoR::Terrain` in many files
class TerrainEditHistory;
class TerrainGrassPainter;
class TerrainLandscaper;
class TerrainGroundConverter;
class TerrainObjectPlacer;
class TerrainPainter;
class TerrainRiverBuilder;
class TerrainRoadBuilder;
class TerrainSculptor;
class TerrainTool;
class TerrainTreePainter;
struct TerrainBrush;
struct TerrainEditorBox;
struct TerrainExportRequest;
struct TerrainPackage;
struct TerrainSelection;
struct TObjTreeInstance;

/// Rails: single pieces. Railway: laid like a road, with the same tool
enum class TerrainEditorMode { SELECT, SHAPE, LANDSCAPE, GROUNDS, RIVER, LAKE, PAINT, OBJECTS, VEHICLES, RAILS, TREES, GRASS, ROADS, RAILWAY };

/// For `TerrainEditor::CreateFlatMap()`
struct NewMapRequest
{
    static constexpr int MAX_HEIGHT = 150;

    std::string name;                //!< To display, also makes the file names. Empty = "FlatMap"
    int         size = 1024;         //!< Meters, a power of 2
    bool        has_water = false;
    int         ground_height = 20;  //!< Meters above zero, up to `MAX_HEIGHT`; that deep it can be dug down
    int         water_height = 15;   //!< Meters above zero, up to `MAX_HEIGHT`; above the ground it makes a sea with an island to start on
    std::string ground = "grass";    //!< Everywhere at first, one of `ground_<name>.dds`
    bool        is_pbr = true;       //!< See `TerrainPbrMaterial`
};

/// Represents an instance of static terrain object (.ODEF file format)
class TerrainEditorObject : public RefCountingObject<TerrainEditorObject>
{
public:
    // Variables are not accessible from AngelScript
    std::string name;
    std::string instance_name;
    std::string type; //!< Accepts "-" as placeholder, otherwise a surveymap icon is registered.
    Ogre::Vector3 position = Ogre::Vector3::ZERO;
    Ogre::Vector3 rotation = Ogre::Vector3::ZERO;
    Ogre::Vector3 initial_position = Ogre::Vector3::ZERO;
    Ogre::Vector3 initial_rotation = Ogre::Vector3::ZERO;
    int tobj_cache_id = -1;
    std::string tobj_comments;
    // ~ only for static objects:
    Ogre::SceneNode* static_object_node = nullptr;
    std::vector<int> static_collision_boxes;
    std::vector<int> static_collision_tris;
    bool enable_collisions = true;
    float rendering_distance = 0.f; //!< As given in the .tobj file
    Ogre::AxisAlignedBox mesh_box; //!< With the scale of the .odef; null without a mesh
    bool clears_vegetation = false; //!< See `TObjEntry`
    EvHandlerFuncID_t script_handler = EVHANDLERFUNCID_INVALID;
    bool mode_standard = false;    //!< The mesh is Y-up ('standard' in the .odef file)
    bool moved_in_editor = false;  //!< Collisions are updated when the editor is left
    bool static_geometry_candidate = false; //!< Plain mesh from a .tobj line (no instance name, animation, particles)
    bool static_geometry_baked = false;     //!< Rendered through a StaticGeometry batch (gfx_static_objects)
    // ~ only for preloaded actors:
    TObjSpecialObject special_object_type = TObjSpecialObject::NONE;
    ActorInstanceID_t actor_instance_id = ACTORINSTANCEID_INVALID;
    bool is_on_surface = false;    //!< See `TObjVehicle`
    ActorPlace actor_place;  //!< When it was spawned or moved the last time

    // Functions are exported to AngelScript
    Ogre::Vector3 const& getPosition();
    Ogre::Vector3 const& getRotation();
    void setPosition(Ogre::Vector3 const& pos);
    void setRotation(Ogre::Vector3 const& rot);
    std::string const& getName();
    std::string const& getInstanceName();
    std::string const& getType();
    // ~ only for preloaded actors:
    TObjSpecialObject getSpecialObjectType();
    void setSpecialObjectType(TObjSpecialObject type);
    ActorInstanceID_t getActorInstanceId();
    void setActorInstanceId(ActorInstanceID_t instance_id);
};

/// Minimalist editor mode; orig. code by Ulteq/2016
/// * Tools for terrain shape, textures, objects, vehicles, rails, trees, grass and roads, see `TerrainTool` and `GUI::TerrainEditorPanel`
/// * Enter/Exit from/to simulation by Ctrl+Y (see EV_COMMON_TOGGLE_TERRAIN_EDITOR)
/// * Select object, vehicle, tree, road or river by left mouse button, or an object by Enter key (closest to avatar)
/// * Select several objects and vehicles with a rectangle or Shift
/// * Rotate/move selected object with keys
/// * Select/edit also preloaded actors - this resets the actor (added 2024 by Petr Ohlidal)
/// Saving updates the project files in place; a zipped terrain is saved as a project (a copy of it).
class TerrainEditor
{
public:
    TerrainEditor();
    ~TerrainEditor();

    void UpdateInputEvents(float dt);
    void WriteSeparateOutputFile(); //!< Writes 'editor_out.log' to 'config' directory - original solution, still used for zipped terrains.
    bool WriteEditsToTobjFiles(std::string const& resource_group); //!< Updates the TOBJ files of a terrain project.
    bool SaveChanges(); //!< Writes heights and objects; a zipped terrain goes into a new project.
    void RequestSaveAs(std::string const& name) { m_new_project_name = name; m_is_save_as_requested = true; } //!< The next save makes a new project, which is then the one being edited
    bool Export(TerrainExportRequest const& request); //!< Saves, then packs the terrain with its content into a ZIP file
    TerrainPackage CollectPackage(); //!< What `Export()` would pack
    CacheEntryPtr GetSavedEntry() const; //!< Where changes are saved: the project, or the loaded terrain
    bool IsReadOnly() const; //!< A zipped terrain which wasn't saved as a project yet
    void ShowObject(std::string const& instance_name); //!< Selects it and moves the camera there
    static std::string CreateFlatMap(NewMapRequest const& request); //!< Makes a terrain project; returns its name for `CacheSystem::FindEntryByFilename()`, empty on failure.
    static bool CanDeleteProject(CacheEntryPtr const& entry); //!< A terrain project which isn't in use
    static void DeleteProject(CacheEntryPtr const& entry); //!< With its folder, see `MoveToTrash()`
    static std::vector<std::string> GetRecentTerrains(); //!< File names for `CacheSystem::FindEntryByFilename()`, the latest first
    static bool IsTogglePressed(); //!< EV_COMMON_TOGGLE_TERRAIN_EDITOR, told apart from Ctrl+Z on all keyboard layouts
    /// Turns the selection about a world axis: `world_delta` is applied to the orientation it had at `start_rotation`.
    void RotateSelection(Ogre::Quaternion const& world_delta, Ogre::Vector3 const& start_rotation);
    void MoveSelection(Ogre::Vector3 const& position);
    /// For `MoveSelection()` with the mouse: paved areas and road pieces dock to each other, and turn back when they come off
    void DockSelection(Ogre::Vector3 const& start_rotation, bool is_wanted);
    void ClearSelectedObject();
    void SetSelectedObjectByID(TerrainEditorObjectID_t id);
    TerrainEditorObjectID_t GetSelectedObjectID() const;
    const TerrainEditorObjectPtr& FetchSelectedObject();
    /// What is under the mouse, in pixels
    /// @param is_added To what is already selected, or taken away from it
    void RequestSelect(Ogre::Vector2 const& mouse, bool is_added) { this->RequestSelectRectangle(mouse, mouse, is_added); }
    void RequestSelectRectangle(Ogre::Vector2 const& min, Ogre::Vector2 const& max, bool is_added)
    {
        m_select_min = min;
        m_select_max = max;
        m_is_select_added = is_added;
        m_is_select_requested = true;
    }

    /// @name Selection: an object, a vehicle, a painted tree or a group of whatever is on the map
    /// @{
    bool IsSelecting() const; //!< A click selects: with the tool for that, or the one for objects if none is in hand
    bool HasSelection() const;
    std::vector<TerrainEditorObjectPtr> GetSelectedObjects(); //!< Without trees
    void SetSelectionClearsVegetation(bool clears_vegetation);
    bool IsGroupSelected() const; //!< They turn only about the Y axis, around their middle
    TerrainSelection const& GetGroup() const { return *m_group; }
    bool CanMoveSelection() const; //!< Roads and water can only be deleted
    bool IsTreeSelected() const; //!< Trees stand on the ground and turn only about the Y axis
    std::string GetSelectionName();
    Ogre::Vector3 GetSelectionPosition();
    Ogre::Vector3 GetSelectionRotation(); //!< Degrees
    std::vector<TerrainEditorBox> GetSelectionBoxes();
    void DeleteSelection(); //!< Undoable
    /// @}

    static const TerrainEditorObjectPtr TERRAINEDITOROBJECTPTR_NULL; // Dummy value to be returned as const reference.

    /// @name Tools
    /// @{
    TerrainEditorMode GetMode() const;
    void SetMode(TerrainEditorMode mode);
    void Enter(); //!< Switches to the free camera
    void Leave(); //!< Finishes everything pending, so the simulation can go on
    void OnObjectRemoved(TerrainEditorObjectID_t id); //!< The IDs behind it have moved up
    TerrainBrush& GetBrush() { return *m_brush; }
    TerrainEditHistory& GetHistory() { return *m_history; }
    TerrainSculptor& GetSculptor() { return *m_sculptor; }
    TerrainGroundConverter& GetGroundConverter() { return *m_ground_converter; }
    TerrainLandscaper& GetLandscaper() { return *m_landscaper; }
    TerrainPainter& GetPainter() { return *m_painter; }
    TerrainObjectPlacer& GetPlacer() { return *m_placer; }
    TerrainTreePainter& GetTreePainter() { return *m_tree_painter; }
    TerrainGrassPainter& GetGrassPainter() { return *m_grass_painter; }
    TerrainRoadBuilder& GetRoadBuilder() { return *m_road_builder; }
    TerrainRiverBuilder& GetRiverBuilder() { return *m_river_builder; }
    bool GetCursor(Ogre::Vector3& out_position) const; //!< Terrain point under the mouse
    /// Camera movement is left to the right mouse button while a tool is out. Returns true to consume the event.
    bool HandleMouseMoved(MouseState const& mouse);
    void RequestUndo() { m_is_undo_requested = true; }
    void RequestRedo() { m_is_redo_requested = true; }
    void RequestRevert() { m_is_revert_requested = true; }
    void RequestFinishRoad() { m_is_finish_road_requested = true; }
    /// Adds, removes or moves the water. One undo step is made at the end of a change, i.e. when a slider is released
    void RequestWater(bool has_water, float height, bool is_finished) { m_requested_water = { has_water, height }; m_is_water_requested = true; m_is_water_finished = is_finished; }
    std::string const& GetProjectName() const { return m_project_name; } //!< Empty before the first save
    void SetNewProjectName(std::string const& name) { m_new_project_name = name; } //!< For the first save of a zipped terrain
    /// @}

private:

    TerrainTool* GetActiveTool() const;
    struct TransformCommand;
    struct WaterCommand;
    struct Water
    {
        bool  exists = false;
        float height = 0.f;
    };
    static Water GetWater();
    void SetWater(Water const& water);
    void Deactivate();         //!< The current tool
    void UpdateToolMode(float dt);
    void UpdateHistoryKeys();
    void CommitTransform();    //!< Makes an undo step if the selection was moved or rotated since the last one
    void CommitObject(TerrainEditorObjectPtr const& object, Ogre::Vector3 const& old_position, Ogre::Vector3 const& old_rotation);
    void UpdateHighlight();    //!< Makes the selected static objects glow
    void HighlightObject(TerrainEditorObjectPtr const& object);
    void TrackTransform();     //!< Takes the current place of the selection as the starting point
    void HandleSelectRequest();
    void Select(TerrainSelection const& selection);
    TerrainSelection GetSelection(); //!< Also a single object or tree
    void PruneGroup();         //!< Takes out what isn't on the map anymore
    void PlaceTrees(bool is_final);
    void HandleRequests();
    void SelectTree(int id);
    bool SaveIntoResourceGroup(std::string const& resource_group, std::string const& terrn2_filename);
    bool SaveAsProject();

    std::string         m_project_name;          //!< Project created from this terrain, empty before the first save
    CacheEntryPtr       m_project_entry;
    bool                m_is_save_as_requested = false;

    std::string         m_new_project_name;

    std::unique_ptr<TerrainBrush>        m_brush;
    std::unique_ptr<TerrainEditHistory>  m_history;
    int                 m_survey_map_state = 0; //!< Of the history, when the survey map was made
    std::unique_ptr<TerrainSculptor>     m_sculptor;
    std::unique_ptr<TerrainPainter>      m_painter;
    std::unique_ptr<TerrainObjectPlacer> m_placer;
    std::unique_ptr<TerrainTreePainter>  m_tree_painter;
    std::unique_ptr<TerrainGrassPainter> m_grass_painter;
    std::unique_ptr<TerrainRoadBuilder>  m_road_builder;
    std::unique_ptr<TerrainRiverBuilder> m_river_builder;
    std::unique_ptr<TerrainLandscaper>   m_landscaper;
    std::unique_ptr<TerrainGroundConverter> m_ground_converter;

    TerrainEditorMode   m_mode = TerrainEditorMode::SHAPE;
    bool                m_is_select_requested = false;
    bool                m_is_select_added = false;
    Ogre::Vector2       m_select_min = Ogre::Vector2::ZERO; //!< Same as the other corner: a click
    Ogre::Vector2       m_select_max = Ogre::Vector2::ZERO;
    bool                m_is_undo_requested = false;
    bool                m_is_redo_requested = false;
    bool                m_is_revert_requested = false;
    bool                m_is_camera_switched = false; //!< Back when leaving
    bool                m_is_finish_road_requested = false;
    Water               m_requested_water;
    void PushTransform(TerrainEditorObjectPtr const& object, Ogre::Vector3 const& old_position, Ogre::Vector3 const& old_rotation); //!< Undo step, the object is already there
    /// Trains go along with the track they stand on. Joins the undo step of the track
    /// @param old_tracks Of what was changed
    /// @param follow Where a place on the old track is now
    void MoveTrains(std::vector<std::vector<Ogre::Vector3>> const& old_tracks, std::function<Ogre::Vector3(Ogre::Vector3 const&)> const& follow);

    bool                m_is_water_requested = false;
    bool                m_is_water_finished = false;
    bool                m_is_water_changing = false;
    bool                m_is_water_unsaved = false;
    Water               m_old_water;                  //!< Before the change
    bool                m_was_mouse_down = false;
    bool                m_is_stroke_held = false;
    bool                m_is_cursor_valid = false;
    Ogre::Vector3       m_cursor = Ogre::Vector3::ZERO;
    bool                m_object_tracking = false;  //!< The player character goes along with the selected object, and the other way round
    int                 m_rotation_axis = 1;        //!< 0=X, 1=Y, 2=Z
    std::string         m_last_object_name;

    // Use Get/Set/Clear`SelectedObject()` functions.
    TerrainEditorObjectID_t m_selected_object_id = TERRAINEDITOROBJECTID_INVALID;
    Ogre::Vector3       m_tracked_position = Ogre::Vector3::ZERO; //!< Of the selected object, as the undo history knows it
    Ogre::Vector3       m_tracked_rotation = Ogre::Vector3::ZERO;
    int                 m_actor_places_state = 0; //!< Of the undo history, see `TerrainObjectManager::UpdateActorPlaces()`
    bool                m_is_on_rails = false; //!< The selected object is a locomotive or wagon, it snaps to tracks when it's moved
    int                 m_selected_tree_id = -1;    //!< Painted tree; never together with an object
    std::unique_ptr<TObjTreeInstance> m_tracked_tree; //!< Same as `m_tracked_position`, for the tree
    std::unique_ptr<TerrainSelection> m_group;      //!< Empty, or more than a single object or a tree; never together with those
    Ogre::Vector3       m_group_middle = Ogre::Vector3::ZERO;         //!< Now
    Ogre::Vector3       m_tracked_group_middle = Ogre::Vector3::ZERO;
    int                 m_num_highlights = 0;
};

/// @} // addtogroup Terrain

} // namespace RoR
