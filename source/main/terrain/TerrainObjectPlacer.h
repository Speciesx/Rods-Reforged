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
/// @brief Placing terrain objects and snapping rail pieces together (terrain editor).

#pragma once

#include "Application.h"
#include "SurfaceDock.h"
#include "TerrainEditorTool.h"

#include <array>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace RoR {

/// @addtogroup Terrain
/// @{

class TerrainTreePainter;

class TerrainObjectPlacer: public TerrainTool
{
public:
    TerrainObjectPlacer(TerrainEditHistory& history, TerrainBrush& brush, TerrainTreePainter& tree_painter): TerrainTool(history, brush), m_tree_painter(tree_painter) {}

    bool        rails = false;      //!< Rail pieces which snap to open rail ends
    bool        vehicles = false;   //!< Vehicles which spawn with the terrain
    std::string object_name;        //!< ODEF to place, without extension
    float       yaw = 0.f;          //!< Degrees
    std::string vehicle_name;       //!< File name, as in the .tobj file
    TObjSpecialObject vehicle_type = TObjSpecialObject::TRUCK;
    bool        snap_to_tracks = false; //!< For locomotives and wagons
    std::string rail_name = "rail1t10mstrt";
    int         rail_end = 0;       //!< Which end of the new piece attaches
    bool        keep_on_ground = true; //!< Else new objects stay at the height of the previous one
    bool        tilt_to_slope = false;
    float       height_offset = 0.f;   //!< Meters above the ground
    bool        snap_to_roads = true;  //!< Objects beside a road stand along its edge
    bool        snap_to_objects = true; //!< Objects beside another one stand edge to edge with it, at its height
    bool        clear_vegetation = true; //!< No trees and grass where the object stands

    void Update(TerrainEditorInput const& input, float dt) override;
    void Deactivate() override;
    bool UsesBrush() const override { return false; }
    void OnWheel(float direction) override
    {
        if (rails && m_is_rail_snapped) { rail_end += (direction > 0) ? 1 : 2; rail_end %= 3; } // The track decides about the direction
        else { this->Rotate(direction > 0 ? 15.f : -15.f); }
    }
    void Rotate(float degrees); //!< Beside a road or an object: by a quarter turn, on a track: turns around
    void RotateFinely(float degrees); //!< Also away from the edge it stands along, until it's moved off there
    bool IsObjectSnapped() const { return m_snapped_to != SnapTarget::NONE; }
    bool IsVehicleOnTrack() const { return vehicles && m_is_vehicle_on_track; } //!< The wheel turns it around
    Ogre::Vector3 const& GetVehiclePosition() const { return m_vehicle_position; } //!< Where a click sets it
    Ogre::Vector3 const& GetVehicleRotation() const { return m_vehicle_rotation; }
    bool SnapVehicle(TerrainEditorObjectPtr const& vehicle) const; //!< Onto the next track, if that is close. For those which are being moved
    bool IsSurfaceDocked() const { return m_snapped_to == SnapTarget::SURFACE; } //!< The wheel attaches it with another side
    /// Edge to edge with the next paved area or road piece, if that is close. For objects which are being moved
    bool DockSurface(TerrainEditorObjectPtr const& object);
    void MirrorRail();   //!< Left turnout <-> right turnout, curves attach with the other end
    void FinishTrack();  //!< Puts the piece away; the next click takes it up again for a new track. Also with the middle mouse button
    void TakeRail() { m_is_rail_in_hand = true; }
    bool IsRailInHand() const { return m_is_rail_in_hand; } //!< A click on the terrain sets it
    bool IsRailSnapped() const { return m_is_rail_snapped; } //!< To the end of a track
    void RemoveLast();   //!< The piece placed last
    void DeleteNearest(Ogre::Vector3 const& position); //!< A vehicle if placing those, else a static object
    bool IsMapObject(std::string const& name); //!< The .odef comes with the terrain
    void SetClearsVegetation(std::vector<TerrainEditorObjectPtr> const& changed, bool clears_vegetation); //!< Undoable
    static bool CanClearVegetation(TerrainEditorObjectPtr const& object); //!< Not vehicles
    static bool IsRail(std::string const& name); //!< Has ends which other pieces snap to
    /// Folder 'editor_content' next to 'editor_projects': own .odef files with meshes, materials and textures, also in subfolders and .zip files. Created and loaded once, at startup; returns the resource group.
    static std::string EnsureContentGroup();
    void LoadNewContent(); //!< What was put into the folder since then
    bool IsOwnObject(std::string const& name); //!< The .odef is in 'editor_content'
    static const char* const BUILDINGS_FOLDER; //!< In 'editor_content'; the names of buildings often don't tell what they are
    static const char* const TREES_FOLDER;  //!< In 'editor_content'; species of the tree brush
    static const char* const BUSHES_FOLDER; //!< Same, listed separately
    static const char* const GRASS_FOLDER;  //!< In 'editor_content'; pictures for the grass brush
    /// Files in a subfolder of 'editor_content' (also in its subfolders and .zip files), sorted
    static std::vector<std::string> GetOwnFiles(std::string const& folder, std::string const& pattern);
    /// The .odef files there, without extension
    static std::vector<std::string> GetOwnObjectNames(std::string const& folder);

    void Delete(TerrainEditorObjectID_t id); //!< Undoable
    void ClearTreesUnder(TerrainEditorObjectPtr const& object); //!< Painted ones, if it clears the vegetation. Undoable
    void PlaceObject(std::string const& odef_name, Ogre::Vector3 const& position, Ogre::Vector3 const& rotation); //!< Undoable

    /// All .odef files available to this terrain, without extension, sorted
    std::vector<std::string> const& GetObjectNames();
    int GetObjectListId() const { return m_object_list_id; } //!< Different for each list, also of other terrains
    static std::vector<std::string> const& GetRailNames();

private:
    struct PlaceCommand;
    struct VegetationCommand;

    struct Placement
    {
        std::string   odef;
        std::string   instance_name;
        std::string   type;
        std::string   comments;
        Ogre::Vector3 position;
        Ogre::Vector3 rotation;
        float         rendering_distance = 0.f;
        int           tobj_cache_id = -1;
        bool          clears_vegetation = false;
        bool          is_snapped = false; //!< Rails: to the end of a track
        bool          is_on_surface = false; //!< Vehicles, see `TObjVehicle`
        TObjSpecialObject special_type = TObjSpecialObject::NONE; //!< Else a preloaded vehicle
    };

    void Place(Placement const& placement);
    void PlaceUndoable(Placement placement); //!< A turnout gets its switch
    void DeleteAlone(TerrainEditorObjectID_t id);
    Placement SnapRail(Ogre::Vector3 const& cursor) const;
    bool SnapToTrack(TerrainEditorInput const& input, Placement& placement) const; //!< Trains and their spawners
    enum class SnapTarget { NONE, ROAD, OBJECT, SURFACE };
    struct Neighbour;
    /// Of the road or object it stands at
    struct Edge
    {
        Ogre::Vector3 along = Ogre::Vector3::UNIT_X;
        float         distance = 0.f; //!< From the mouse
    };
    SnapTarget SnapObject(Ogre::Vector3 const& cursor, Placement& placement) const;
    bool SnapToRoad(Ogre::Vector3 const& cursor, Placement& placement, Edge& edge) const;
    bool SnapToNeighbour(Ogre::Vector3 const& cursor, std::vector<Neighbour> const& neighbours, Placement& placement, Edge& edge) const;
    std::vector<Neighbour> FindNeighbours(Ogre::Vector3 const& cursor, float range, float min_size) const;
    bool GetGhostBox(Placement const& placement, Ogre::AxisAlignedBox& box, bool& mode_standard) const; //!< Of the mesh; false if it isn't known yet
    std::array<Ogre::Vector2, 4> GetGhostOutline(Placement const& placement) const; //!< Seen from above
    std::vector<SurfaceEdge> const& GetSurfaceEdges(Ogre::MeshPtr const& mesh, Ogre::Vector3 const& scale, bool mode_standard) const;
    std::vector<SurfaceEdge> const* GetSurfaceEdges(TerrainEditorObjectPtr const& object) const; //!< Not turned; null if it has none
    std::vector<SurfaceEdge> FindSurfaceEdgesAround(Ogre::Vector3 const& position, float range, TerrainEditorObject const* skipped) const; //!< On the terrain
    bool SnapToSurface(Ogre::Vector3 const& cursor, std::vector<SurfaceEdge> const& own, Placement& placement) const;
    void UpdateGhost(Placement const& placement);
    void DestroyGhost();

    TerrainTreePainter&      m_tree_painter;
    std::map<std::string, int> m_road_sides; //!< Which side of an object faces the road: 0 = local +Z, then +X, -Z, -X
    std::map<std::string, int> m_quarter_turns; //!< From the direction of the object it stands at
    std::map<std::string, int> m_dock_sides; //!< Which edge of a paved piece attaches: 0 = the one which needs the smallest turn
    mutable std::map<std::string, std::vector<SurfaceEdge>> m_edges_in_meshes; //!< By name and size
    SnapTarget               m_snapped_to = SnapTarget::NONE;
    float                    m_snapped_turn = 0.f; //!< Degrees, see `RotateFinely()`
    std::string              m_turned_object;      //!< What was turned by that
    std::vector<std::string> m_object_names;
    int                      m_object_list_id = 0;
    std::set<std::string>    m_own_objects;
    Ogre::SceneNode*         m_ghost_node = nullptr;
    Ogre::Entity*            m_ghost_entity = nullptr;
    std::string              m_ghost_name;
    std::set<std::string>    m_map_objects;
    std::vector<std::string> m_placed; //!< Instance names, newest last
    float                    m_level = 0.f; //!< Height of the previous object
    bool                     m_has_level = false;
    bool                     m_is_rail_in_hand = true;
    bool                     m_is_rail_snapped = false;
    bool                     m_is_vehicle_on_track = false;
    Ogre::Vector3            m_vehicle_position = Ogre::Vector3::ZERO;
    Ogre::Vector3            m_vehicle_rotation = Ogre::Vector3::ZERO;
    bool                     m_is_track_begun = false; //!< The next piece goes on from it
};

/// @} // addtogroup Terrain

} // namespace RoR
