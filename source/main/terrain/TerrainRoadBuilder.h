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
/// @brief Laying procedural roads point by point (terrain editor).

#pragma once

#include "TerrainEditorTool.h"
#include "ProceduralJunction.h"
#include "ProceduralManager.h"
#include "RailFinder.h"
#include "RailTrack.h"
#include "TerrainSculptor.h"

#include <functional>
#include <map>
#include <vector>

namespace RoR {

/// @addtogroup Terrain
/// @{

class TerrainTreePainter;

class TerrainRoadBuilder: public TerrainTool
{
public:
    static constexpr float TREE_CLEARANCE = 1.f; //!< Between the edge of a road and a trunk
    static constexpr float RAIL_TREE_CLEARANCE = 5.f; //!< Trains are wide and high, the branches must not reach over the rails

    /// Between two blocks of the road mesh
    struct Segment
    {
        Ogre::Vector3 start, end;   //!< Road surface
        float         half_width;   //!< With the borders
        bool          is_on_ground; //!< No bridge or monorail
        int           point_index;  //!< The point it leads to
        Ogre::Vector3 start_side, end_side; //!< From the centre line to the edge; not parallel in a bend
        bool          is_automatic_bridge = false;
        bool          is_railway = false;
        float         ramp_start = 0.f, ramp_end = 0.f; //!< Behind an open end: how much of the ramp it is until there, 0 to 1

        bool IsRamp() const { return ramp_start + ramp_end > 0.f; }
        float GetDistance(float x, float z) const; //!< From the edge of the road, negative on it
        float GetTreeClearance() const { return is_railway ? RAIL_TREE_CLEARANCE : TREE_CLEARANCE; }
    };
    static std::vector<Segment> GetSegments(ProceduralObjectPtr road);
    static std::vector<Segment> GetKitSegments(TerrainEditorObjectPtr const& object); //!< Of a piece of the rail kit; empty for other objects

    /// A point which can be picked with the mouse: the ends of all roads and every point of the current one
    struct Handle
    {
        ProceduralObjectPtr road;
        int                 point = -1;
        bool                is_end = false;

        bool operator==(Handle const& other) const { return road == other.road && point == other.point; }
    };

    TerrainRoadBuilder(TerrainEditHistory& history, TerrainBrush& brush, TerrainSculptor& sculptor, TerrainTreePainter& tree_painter):
        TerrainTool(history, brush), m_sculptor(sculptor), m_tree_painter(tree_painter) { this->SetRailMode(true); this->SetRailClass(m_rail_class); this->SetRailMode(false); }

    /// Of new points. A selected road shows its own, new roads get those from before
    struct Settings
    {
        static constexpr float RAIL_HALF_WIDTH = 2.f; //!< Of the ballast on the ground

        RoadType type = RoadType::ROAD_FLAT;
        bool     pillars = true;          //!< Bridges and monorails
        int      lanes = 2;               //!< Or 4
        float    lane_transition = ProceduralObject::DEFAULT_LANE_TRANSITION; //!< Where roads with two and four lanes meet
        float    width = 10.f;
        float    border_width = 1.4f;
        float    border_height = 0.2f;
        float    curve_radius = 15.f;     //!< Of all bends, also over hills. Railways: of the next pieces
        bool     has_transitions = true;  //!< Railways, of the next pieces

        /// Else the inner edge of the road would fold
        float GetMinRadius() const { return width * 0.5f + border_width; }
        bool     collision = true;
        bool     auto_bridges = true;     //!< Of roads on the ground
        float    bridge_height = 3.f;     //!< Above the ground, from there on it's a bridge
        bool     has_ramps = true;        //!< At open ends of roads on the ground
        float    ramp_slope = 0.1f;
        unsigned int fork_markings = FORK_ALL_MARKINGS; //!< See `ForkMarking`

        float GetRampSlope() const { return (has_ramps && !IsRailway(type)) ? ramp_slope : 0.f; }
    };
    Settings settings;
    bool     limit_slope = false;     //!< New and moved points get a height at which the road isn't steeper than this, cutting into hills or on a bank
    float    max_slope = 0.12f;
    /// How the next road end joins another road if the angle is narrow
    enum class NarrowJunction { FORK, TURN_OFF, NONE }; //!< The road is bent before the junction; or no junctions at all, whatever the angle
    NarrowJunction narrow_junction = NarrowJunction::FORK;
    static const int FORK_ANGLE = 45; //!< Degrees, a normal junction from there on
    bool HasFork() const;     //!< Does the current road have one?
    bool CanBendForks() const;
    void BendForks();         //!< The current road turns off instead
    bool     fit_ground = true;       //!< Raise or cut the ground so that roads neither float nor run through it

    /// Railways are laid like roads, but each piece goes on smoothly from the end of the last one
    enum class RailClass { MAIN, BRANCH, INDUSTRIAL };
    struct RailLimits { float min_radius, max_slope; };
    static RailLimits GetRailLimits(RailClass rail_class);
    RailClass GetRailClass() const { return m_rail_class; }
    void SetRailClass(RailClass rail_class); //!< The settings start at its limits
    void SetRailMode(bool is_rail_mode); //!< Has its own settings; the tool only sees roads or only railways
    bool IsRailMode() const { return m_is_rail_mode; }

    /// In the selected piece of a railway, if there's a straight part which is long enough. Then building starts at its third end
    bool IsTurnoutSelected() const;
    bool CanPlaceTurnout() const { return m_is_rail_mode && m_road && m_selected_piece > 0; }
    bool PlaceTurnout(bool to_left, bool is_reversed);
    std::function<void(std::string const& odef_name, Ogre::Vector3 const& position, Ogre::Vector3 const& rotation)> place_object; //!< Undoable
    std::function<void(TerrainEditorObjectPtr const& object)> delete_object; //!< Undoable
    std::function<void(std::vector<RailTrack> const& old_tracks, std::function<Ogre::Vector3(Ogre::Vector3 const&)> const& follow)> move_trains; //!< Undoable

    /// Left click on an end: build on from there; on the terrain: next point; on the road: select the piece between two points,
    /// then on the terrain: a new road or track which begins in the side of that piece, with a junction or turnout.
    /// Dragging moves a point, Shift+click removes it, a double click on the road inserts one.
    void Update(TerrainEditorInput const& input, float dt) override;
    void EndStroke() override;
    void Deactivate() override;
    bool UsesBrush() const override { return false; }

    ProceduralObjectPtr const& GetCurrentRoad() const { return m_road; }
    void FinishRoad(); //!< The next click starts a new one. Also with the middle mouse button while building
    bool IsBuilding() const { return m_is_building; } //!< A click on the terrain adds a point to the current road
    void DeleteRoad();
    void DeleteEndPoint(); //!< Where the road is being built
    void DeleteSelectedPiece(); //!< In the middle this leaves two roads. Where a turnout was, the track is closed again
    void SetLanes(int lanes); //!< Of the settings, with the usual width
    bool HasLaneTransition() const; //!< Has the current road two lanes and four?
    void ApplySettings(); //!< What was changed since the last time is applied to all points of the current road
    void SelectPieceAt(ProceduralObjectPtr road, Ogre::Vector3 const& position); //!< It must fit the mode
    /// @name For the tool which selects everything
    /// @{
    static std::vector<Segment> GetPieceSegments(Handle const& piece) { return GetPiece(piece.road, piece.point); }
    static int GetPieceAt(ProceduralObjectPtr const& road, Ogre::Vector3 const& position); //!< The nearest one; the point it leads to
    void DeletePieces(std::vector<Handle> pieces); //!< Of any roads and railways. Undoable
    /// @}
    bool HasSharpBends() const; //!< The current road was made with the old smoothing or without any
    void RoundCurrentRoad(); //!< All bends get the radius
    float GetSteepestSlope() const { return m_road ? GetSteepestSlope(m_road) : 0.f; } //!< Of the current road
    void FlattenCurrentRoad(); //!< To the maximum slope
    void FitCurrentRoad(); //!< After turning `fit_ground` on
    /// After the ground was shaped with a brush: road points move along, then the ground between them is fitted again
    void FollowGround(TerrainSculptor::GroundChange const& get_change);
    void UpdateAllBridges(); //!< After the ground was changed with another tool; joins its undo step
    void OnHistoryChanged(); //!< After undo or redo, when the ground is in place, too: rebuilds the meshes
    void OnWheel(float) override {}

    /// All roads changed with the builder; some may not be in a .tobj file yet
    std::vector<ProceduralObjectPtr> const& GetEditedRoads() const { return m_edited_roads; }

    std::vector<Handle> const& GetHandles() const { return m_handles; }
    bool IsHovered(Handle const& handle) const { return handle == m_hovered_point; }
    bool IsActiveEnd(Handle const& handle) const; //!< Building goes on here
    bool IsMouseOnRoad() const { return m_hovered_point.road || m_hovered_piece.road || m_junction_target.main || m_join_road || m_hovered_object || m_drag_point >= 0; }
    std::vector<Segment> GetSelectedPiece() const { return m_selected_object ? GetKitSegments(m_selected_object) : GetPiece(m_road, m_selected_piece); }
    std::vector<Segment> GetHoveredPiece() const { return m_hovered_object ? GetKitSegments(m_hovered_object) : GetPiece(m_hovered_piece.road, m_hovered_piece.point); }

    /// For drawing the current road from the side
    struct ProfilePoint
    {
        float along;   //!< Meters from the start
        float road;    //!< Height
        float ground;  //!< Before it was fitted to the road
        bool  is_bridge;
    };
    std::vector<ProfilePoint> GetProfile() const;
    static float GetBridgeLength(std::vector<Segment> const& segments);

    enum class Refusal { NONE, SLOPE, CROSSING, NO_ROOM, NO_STRAIGHT_TRACK, NARROW_ANGLE };

    /// The road as the next click would build it
    struct Preview
    {
        std::vector<Segment> segments;
        bool                 is_possible = true; //!< Else there is no room for a bend, or
        bool                 is_too_steep = false;
        float                slope = 0.f; //!< Of the new piece
        bool                 snaps = false; //!< Connects to the end or side of another road
        bool                 is_branch = false; //!< Begins in the side of the selected piece
        std::vector<Ogre::Vector3> refused; //!< Railways: the way to the mouse, if it needs a tighter curve than allowed
        float                refused_radius = 0.f;
        float                junction_angle = 0.f; //!< Degrees between the roads which would be connected, else 0
        Refusal              refusal = Refusal::NONE; //!< Why a railway isn't possible
    };
    Preview const& GetPreview() const { return m_preview; }

    /// Of a rail piece or of rails in a building, which a railway can connect to
    struct TrackEnd
    {
        Ogre::Vector3 position = Ogre::Vector3::ZERO;
        Ogre::Vector3 direction = Ogre::Vector3::ZERO; //!< Outwards, zero if there's none
    };
    std::vector<TrackEnd> const& GetTrackEnds() const { return m_track_ends; } //!< Which are free
    TrackEnd const& GetHoveredTrackEnd() const { return m_track_end; }

private:
    struct RoadState
    {
        std::vector<ProceduralPoint> points;
        int                          smoothing = 0;
        bool                         collision = true;
        float                        ramp_slope = 0.f;
        float                        lane_transition = ProceduralObject::DEFAULT_LANE_TRANSITION;
        unsigned int                 fork_markings = FORK_ALL_MARKINGS;
        std::array<ProceduralRamp, 2> ramps;
    };
    struct RoadCommand;
    struct FittedGroundCommand;

    struct PointRange { int first, last; }; //!< Inclusive, empty if last < first

    static RoadState CopyState(ProceduralObjectPtr const& road);
    static void SetState(ProceduralObjectPtr road, RoadState const& state); //!< Without the mesh
    static ProceduralObjectPtr MakeRoad(RoadState const& state);
    static RoadState Reverse(RoadState state); //!< Same road, built from the other end
    static void Refresh(ProceduralObjectPtr road);
    void UpdateBridges(ProceduralObjectPtr road, PointRange range) const; //!< In the pieces leading to these points; and the ramps, which depend on them
    void PlaceBridges(ProceduralObjectPtr road, PointRange range) const;
    void PlaceRamps(ProceduralObjectPtr road) const;
    static bool HasOtherRamps(ProceduralObjectPtr const& road, RoadState const& before);
    static PointRange GetChangedBridges(ProceduralObjectPtr const& road, RoadState const& before); //!< Same number of points
    static void ClearBridges(ProceduralObjectPtr road, PointRange range);
    static std::vector<float> FindJunctionPlaces(ProceduralObjectPtr const& road, std::vector<ProceduralBlock> const& blocks); //!< `ProceduralBlock::distance`
    static void AlignPoints(ProceduralObjectPtr road, int changed_point);
    static bool IsClosed(ProceduralObjectPtr const& road); //!< A ring: starts and ends at the same place
    static bool IsEnd(ProceduralObjectPtr const& road, int point);
    static std::vector<float> GetSlopes(ProceduralObjectPtr const& road); //!< The steepest part of each piece; the first one is unused
    static float GetSteepestSlope(ProceduralObjectPtr const& road);
    bool IsTooSteep(ProceduralObjectPtr const& road, float slope_before) const;
    void LimitSlope(ProceduralObjectPtr road, std::vector<int> const& movable_points) const; //!< Changes their height
    /// `AddPoint()` with the maximum slope. Moves the point before the new one, too, if that isn't enough
    void ExtendRoad(ProceduralObjectPtr road, bool at_front, Ogre::Vector3 const& position, float joined_half_width = 0.f) const;
    static bool HasMoreTightCurves(ProceduralObjectPtr const& road, RoadState const& before);
    static int  CountTightCurves(ProceduralObjectPtr const& road);
    static bool CanMerge(ProceduralObjectPtr const& a, ProceduralObjectPtr const& b);
    static std::vector<Segment> GetMouthSegments(ProceduralMouth const& mouth);
    static std::vector<Segment> GetPiece(ProceduralObjectPtr const& road, int point);

    static std::vector<Segment> Pick(std::vector<Segment> const& segments, PointRange range);

    /// Roads joined end to end
    struct Joined
    {
        RoadState state;
        int       joint = 0; //!< Last point of the first road
    };
    /// `is_same_point`: both ends are at the same place, one is left; else a new piece connects them
    Joined Join(RoadState const& road, bool at_front, RoadState const& other, bool other_at_front, bool is_same_point) const;
    /// The current road takes over the other one
    void Merge(RoadState const& before, bool at_front, Handle const& other_end, bool is_same_point);

    std::vector<ProceduralObjectPtr> GetVisibleRoads() const; //!< Roads or railways
    float GetHeightAboveGround() const;
    std::vector<ProceduralObjectPtr> GetRoads() const; //!< Also the current one if it has only one point yet; left like that it's no road
    void UpdateHandles();
    void UpdateHover(TerrainEditorInput const& input);
    void UpdatePreview(TerrainEditorInput const& input);
    Handle FindSnapTarget(TerrainEditorInput const& input) const;
    /// The piece of a road under the mouse, `position` is on its surface
    static Handle FindPiece(std::vector<ProceduralObjectPtr> const& roads, TerrainEditorInput const& input, Ogre::Vector3& position, Handle const& ignored);

    /// Where the moved or next point would open into the side of a road
    struct JunctionTarget
    {
        ProceduralObjectPtr main;
        Ogre::Vector3       position = Ogre::Vector3::ZERO; //!< On the centre line
        float               half_width = 0.f;
    };
    void UpdateTrackEnds();
    std::vector<WorldRailEnd> FindEndsInObject(TerrainEditorObjectPtr const& object);
    TrackEnd FindTrackEnd(TerrainEditorInput const& input) const;
    Ogre::Vector2 GetTrackHeading(ProceduralObjectPtr const& road, bool at_front) const; //!< Zero if any is possible
    struct Extension
    {
        bool             is_possible = false;
        bool             is_wanted_target = false;
        std::vector<int> points; //!< The new ones
        Refusal          refusal = Refusal::NONE;
    };
    Extension ExtendRailway(ProceduralObjectPtr road, bool at_front, Ogre::Vector3 const& target, Ogre::Vector3 const& target_heading = Ogre::Vector3::ZERO) const;
    struct RoadCrossing
    {
        Ogre::Vector2 place = Ogre::Vector2::ZERO;
        int           piece = 0; //!< Of the railway
        float         rail_height = 0.f, road_height = 0.f;
        ProceduralObjectPtr road;

        float GetWantedRailHeight() const; //!< For a level crossing, unless one of them is well above the other
        bool IsLevel() const;
    };
    static bool CanBuildLevelCrossings(ProceduralObjectPtr const& railway, std::vector<RoadCrossing> const& crossings);
    static std::vector<RoadCrossing> FindRoadCrossings(ProceduralObjectPtr const& railway, PointRange pieces);
    struct Turnout
    {
        float           start = 0.f; //!< Meters along the track
        ProceduralBlock from, to;    //!< Of the track, which it replaces
        bool            to_left = false, is_reversed = false;
        std::string     odef_name;
        Ogre::Vector3   position = Ogre::Vector3::ZERO, rotation = Ogre::Vector3::ZERO;
        TrackEnd        branch;
    };
    std::vector<Turnout> FindTurnouts(ProceduralObjectPtr const& road, Ogre::Vector3 const& place) const; //!< At the nearest straight part: both sides and directions
    void InsertTurnout(ProceduralObjectPtr road, Turnout const& turnout);
    static TerrainEditorObjectPtr FindKitPiece(TerrainEditorInput const& input); //!< Under the mouse
    void DeleteKitPiece(TerrainEditorObjectPtr object);
    Handle FindRailwayEnd(Ogre::Vector3 const& position) const;
    void JoinWithTurnout(); //!< The current track ends in the side of `m_join_road`
    void UpdateRailPreview(TerrainEditorInput const& input);
    Settings GetNewRoadSettings() const;
    ProceduralObjectPtr MakeNewRoad() const; //!< Without points, with the settings
    bool CanBranchOff(TerrainEditorInput const& input) const { return !m_is_building && m_road && m_selected_piece > 0 && !input.shift && input.cursor_valid && !this->IsMouseOnRoad(); }
    ProceduralObjectPtr MakeBranch(Ogre::Vector3 const& cursor) const; //!< Road from `m_branch_start`
    void UpdateBranchPreview(TerrainEditorInput const& input);
    void ShowMouth(ProceduralObjectPtr const& main, ProceduralObjectPtr const& road, bool is_road_start); //!< In the preview, instead of the road's end
    bool FindBranchTurnout(Ogre::Vector3 const& target); //!< The side and direction from which it's nearest, in `m_branch_turnout`
    void BranchOff(Ogre::Vector3 const& cursor);
    bool PressRail(TerrainEditorInput const& input, bool is_deselected);
    void StartRailway(TrackEnd const& start);
    JunctionTarget FindJunctionTarget(TerrainEditorInput const& input) const;
    /// Opposite another road which joins there it becomes a crossing. `road`: the one which would join with that end, if it exists
    static JunctionTarget SnapToJunction(JunctionTarget const& target, ProceduralObjectPtr const& road, bool is_road_start);
    /// `main` is empty if there can't be a junction. `ignored_piece`: the one which would join, if it's the same road
    static JunctionTarget GetPlaceOnRoad(ProceduralObjectPtr const& main, Ogre::Vector3 const& position, int ignored_piece = -1);
    /// Is there enough room? `current`: the road as it is on the terrain, while `road` may be a preview
    static bool CanJoin(ProceduralObjectPtr const& main, ProceduralObjectPtr const& road, bool is_road_start, ProceduralObjectPtr const& current);
    static float GetJunctionAngle(ProceduralObjectPtr const& main, ProceduralObjectPtr const& road, bool is_road_start); //!< Degrees, 0 to 90
    /// If the road joins `main` at a narrow angle: one more point before that end, from which it meets the main road almost at a right angle.
    /// @return False if nothing was changed
    static bool BendEnd(ProceduralObjectPtr const& main, ProceduralObjectPtr road, bool is_road_start);
    bool BendForks(ProceduralObjectPtr road) const;
    static int GetEndPiece(ProceduralObjectPtr const& road, bool is_start) { return is_start ? 1 : road->getNumPoints() - 1; }
    void Press(TerrainEditorInput const& input);
    void Drag(TerrainEditorInput const& input);
    void SelectRoad(ProceduralObjectPtr road, int point);
    int  GetActivePoint() const { return m_builds_at_front ? 0 : m_road->getNumPoints() - 1; }
    void AddPoint(ProceduralObjectPtr road, bool at_front, Ogre::Vector3 const& position, float joined_half_width = 0.f) const;
    void CloseRing(ProceduralObjectPtr road, bool at_front) const;
    void InsertPoint(Handle const& piece, Ogre::Vector3 const& cursor);
    void DeletePoint(ProceduralObjectPtr road, int point);
    void ApplyType(ProceduralPoint& point) const;
    void RoundCorner(ProceduralPoint& point) const; //!< It was the end of a road

    /// Undo step for the road, its ground and the trees in the way; builds the mesh. `extra`: points to fit even if they didn't change
    void Commit(ProceduralObjectPtr road, RoadState const& before, PointRange extra = {0, -1}, bool keeps_steep_ground = true);
    void PushChange(ProceduralObjectPtr road, RoadState const& before); //!< Undo step for the road alone
    void PushBridges(ProceduralObjectPtr road, PointRange range); //!< `UpdateBridges()` once all roads which join it are in place
    struct RoadPart
    {
        ProceduralObjectPtr road;
        PointRange          range;
    };
    struct ChangedRoad
    {
        ProceduralObjectPtr road;
        RoadState           before;
    };
    static void AttachEnds(ProceduralObjectPtr road, RoadState const& before); //!< Exactly to the road which they join; if there's none any more they become plain ends
    /// Roads which join the changed ones move along. Adds them to `parts` and where they were to `old_segments`
    /// The same place between the same two points, else (points were added or removed) `position` itself
    static Ogre::Vector3 FollowRoad(ProceduralObjectPtr const& before, ProceduralObjectPtr const& after, Ogre::Vector3 const& position, int ignored_piece = -1);
    void MoveJoinedRoads(std::vector<ChangedRoad> const& changed, std::vector<RoadPart>& parts, std::vector<Segment>& old_segments, int depth = 0);
    static void RefreshAll(std::vector<RoadPart> const& parts);
    /// Trees and ground for the changed parts and where road was before
    void PrepareGround(std::vector<RoadPart> const& changed, std::vector<Segment> const& old_segments, bool keeps_steep_ground = true);

    TerrainSculptor&    m_sculptor;
    TerrainTreePainter& m_tree_painter;
    TerrainSculptor::FittedGround    m_fitted_ground;
    std::vector<ProceduralObjectPtr> m_fitted_roads;  //!< The ground beside them was shaped, too
    std::vector<ProceduralObjectPtr> m_changed_meshes;
    std::vector<ProceduralObjectPtr> m_edited_roads;

    ProceduralObjectPtr m_road;
    RailClass           m_rail_class = RailClass::MAIN;
    bool                m_is_rail_mode = false;
    struct ModeSettings
    {
        Settings settings;
        bool     limit_slope = false;
        float    max_slope = 0.12f;
    };
    ModeSettings        m_other_settings;             //!< Of the other mode
    TrackEnd            m_start;                      //!< Where `m_road` began, if it goes on from another track
    std::vector<TrackEnd> m_track_ends;
    std::map<std::string, std::vector<FoundRailEnd>> m_ends_in_meshes; //!< By name and size
    Ogre::Vector3       m_mouse_position = Ogre::Vector3::ZERO;
    TrackEnd            m_track_end;                  //!< Under the mouse
    TerrainEditorObjectPtr m_hovered_object, m_selected_object; //!< Pieces of the rail kit, i.e. turnouts
    ProceduralObjectPtr m_join_road;                  //!< Its side is under the mouse
    Ogre::Vector3       m_join_place = Ogre::Vector3::ZERO;
    Turnout             m_join_turnout;               //!< See `UpdateRailPreview()`
    Ogre::Vector3       m_hovered_place = Ogre::Vector3::ZERO;  //!< Of `m_hovered_piece`, on its surface
    Ogre::Vector3       m_selected_place = Ogre::Vector3::ZERO; //!< Where the selected piece was clicked
    JunctionTarget      m_branch_start;               //!< Roads, see `Preview::is_branch`
    Turnout             m_branch_turnout;             //!< Railways

    Settings            m_applied_settings;           //!< Of `m_road`
    Settings            m_new_road_settings;          //!< While `settings` are those of a selected road
    bool                m_has_loaded_settings = false;
    bool                m_builds_at_front = false;
    bool                m_is_building = false;        //!< A click on the terrain adds a point to `m_road`
    int                 m_selected_piece = -1;        //!< Of `m_road`; the point it leads to

    std::vector<Handle> m_handles;
    Handle              m_hovered_point;
    Handle              m_hovered_piece;              //!< `point`: the one it leads to
    Handle              m_snap_target;
    JunctionTarget      m_junction_target;
    Preview             m_preview;

    RoadState           m_drag_before;
    Ogre::Vector3       m_drag_start = Ogre::Vector3::ZERO;
    Ogre::Vector3       m_drag_target = Ogre::Vector3::ZERO; //!< Where the mouse was when the point was last moved
    int                 m_drag_point = -1;
    bool                m_is_end_dragged = false;     //!< Not a point in the middle
    bool                m_is_drag_bent = false;       //!< `BendEnd()` added a point beside `m_drag_point`
    bool                m_is_dragging = false;        //!< The mouse moved far enough, it isn't just a click
};

/// @} // addtogroup Terrain

} // namespace RoR
