/*
    This source file is part of Rigs of Rods
    Copyright 2005-2012 Pierre-Michel Ricordel
    Copyright 2007-2012 Thomas Fischer
    Copyright 2013-2022 Petr Ohlidal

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

// @author thomas, 17th of June 2008

#pragma once

#include "Application.h"
#include "ProceduralRoad.h"
#include "RailTrack.h"

#include <array>
#include <map>

namespace RoR {

/// @addtogroup Terrain
/// @{

struct ProceduralPoint: public RefCountingObject<ProceduralPoint>
{
    ProceduralPoint() {};

    // Copy-ctor must be declared explicitly because there's a WORKAROUND mutex in RefCountingObject ~ only_a_ptr, 05/2023
    ProceduralPoint(const ProceduralPoint& orig) :
        position(orig.position),
        rotation(orig.rotation),
        type(orig.type),
        width(orig.width),
        bwidth(orig.bwidth),
        bheight(orig.bheight),
        pillartype(orig.pillartype),
        curve_radius(orig.curve_radius),
        joined_half_width(orig.joined_half_width),
        has_transitions(orig.has_transitions),
        bridge_height(orig.bridge_height),
        bridges(orig.bridges),
        lanes(orig.lanes),
        comments(orig.comments){}

    ProceduralPoint& operator=(const ProceduralPoint& orig) // Not the reference count
    {
        position = orig.position;
        rotation = orig.rotation;
        type = orig.type;
        width = orig.width;
        bwidth = orig.bwidth;
        bheight = orig.bheight;
        pillartype = orig.pillartype;
        curve_radius = orig.curve_radius;
        joined_half_width = orig.joined_half_width;
        has_transitions = orig.has_transitions;
        bridge_height = orig.bridge_height;
        bridges = orig.bridges;
        lanes = orig.lanes;
        comments = orig.comments;
        return *this;
    }

    virtual ~ProceduralPoint() override {};

    Ogre::Vector3 position = Ogre::Vector3::ZERO;
    Ogre::Quaternion rotation = Ogre::Quaternion::IDENTITY;
    RoadType type = RoadType::ROAD_AUTOMATIC;
    float width = 0.f;
    float bwidth = 0.f;
    float bheight = 0.f;
    int pillartype = 0;
    float curve_radius = 0.f; //!< Rounds the corner, also hills and dips; 0 = sharp. Opt-in, not used together with `smoothing_num_splits`.
    /// Opt-in for the first or last point: if > 0 it lies on the centre line of another road which is this wide (half, with border)
    /// and opens into its side, see `ProceduralJunction`. The road is level there.
    float joined_half_width = 0.f;
    bool has_transitions = false; //!< Railways: the curve gets tighter and wider again gradually
    /// Opt-in: > 0 if the terrain editor puts bridges into the piece leading to this point, where it's this high above the ground.
    /// They are saved, because later the ground beside them is shaped and looks different.
    float bridge_height = 0.f;
    std::vector<std::pair<float, float>> bridges; //!< Start and end of each one, 0 - 1 along the piece; needs `curve_radius`
    int lanes = 2; //!< 2 or 4. Where both kinds meet the road gets wider, beginning at the point with two; see `RoadLanes`
    std::string comments; //!< Comment line(s) preceding the point-line in the .TOBJ file.
};

/// Behind an open end, where a road goes down (or up) to the ground
struct ProceduralRamp
{
    float length = 0.f; //!< Seen from above; 0 = none
    float height = 0.f; //!< Of its far end, slightly in the ground
};

struct ProceduralObject: public RefCountingObject<ProceduralObject>
{
    virtual ~ProceduralObject() override {};

    // Nice funcs for Angelscript
    void addPoint(ProceduralPointPtr p) { points.push_back(p); }
    ProceduralPointPtr getPoint(int pos);
    void insertPoint(int pos, ProceduralPointPtr p);
    void deletePoint(int pos);
    int getNumPoints() const { return (int)points.size(); }
    ProceduralRoadPtr getRoad() { return road; }
    std::string getName() { return name; }
    void setName(std::string const& new_name) { name = new_name; }

    static constexpr float DEFAULT_LANE_TRANSITION = 40.f;

    std::string name;
    std::vector<ProceduralPointPtr> points;
    ProceduralRoadPtr road;
    std::vector<float> built_junctions; //!< Shape of the junctions and level crossings in the current mesh, and the ground below it
    int smoothing_num_splits = 0; // 0=off
    bool collision_enabled = true; //!< Generate collision triangles?
    std::string custom_material; //!< If empty, the default material is used.
    /// Opt-in for roads which don't use `curve_radius`: where they run across rails, those lie in the road. See `LevelCrossing`
    bool level_crossings = false;
    unsigned int fork_markings = FORK_ALL_MARKINGS; //!< Where it joins another road at a narrow angle, see `ForkMarking`
    float ramp_slope = 0.f; //!< Opt-in, if above 0 the terrain editor makes ramps at open ends, about this steep
    float lane_transition = DEFAULT_LANE_TRANSITION; //!< Length of the road between two and four lanes, as far as there is room
    std::array<ProceduralRamp, 2> ramps; //!< Start and end. Decided by the editor, because the ground is fitted to them
    std::string custom_groundmodel; //!< If empty, the default ground model ("asphalt" for roads, "concrete" for others) is used for collision triangles.
};

/// How a point with `curve_radius` is rounded, seen from above
struct ProceduralCorner
{
    float turn = 0.f;    //!< Radians, positive to local +Z
    float radius = 0.f;  //!< Smaller than wanted if the next points are too close
    float tangent = 0.f; //!< From the point to where the arc begins and ends
    float transition = 0.f; //!< Length of the spirals at both ends of the arc

    float GetLength() const { return radius * std::abs(turn) + transition; }
    /// @param distance From the start, not beyond the middle
    /// @param angle How far it has turned until there, radians
    /// @return Along the straight before the curve and to its side
    Ogre::Vector2 GetPlace(float distance, float& angle) const;
    /// Full radius: sets the length of the transitions, too
    static ProceduralCorner Make(float turn, float radius, bool has_transitions);
};

/// A cross-section of the road mesh
struct ProceduralBlock
{
    Ogre::Vector3    position = Ogre::Vector3::ZERO;
    Ogre::Quaternion rotation = Ogre::Quaternion::IDENTITY;
    RoadType         type = RoadType::ROAD_AUTOMATIC;
    float            width = 0.f;
    float            bwidth = 0.f;
    float            bheight = 0.f;
    int              pillartype = 0;
    int              point_index = 0; //!< The point which this block leads to
    float            distance = -1.f; //!< From the start, for the texture; only with `curve_radius`
    float            lane_blend = 0.f; //!< 0 = two lanes, 1 = four; between where the road gets wider
    float            lane_line = 0.f;  //!< With four lanes: from the centre line to the line between two lanes. Else 0, also where the road begins to get wider
};

struct ProceduralMouth;
struct LevelCrossing;

class ProceduralManager: public RefCountingObject<ProceduralManager>
{
public:
    ProceduralManager(Ogre::SceneNode* groupingSceneNode);
    virtual ~ProceduralManager() override;

    /// Generates road mesh and adds to internal list
    void addObject(ProceduralObjectPtr po);

    /// Clears road mesh and removes from internal list
    void removeObject(ProceduralObjectPtr po);

    int getNumObjects() { return (int)pObjects.size(); }

    ProceduralObjectPtr getObject(int pos);

    void logDiagnostics();

    void removeAllObjects();

    /// Rebuilds the road mesh
    void rebuildObjectMesh(ProceduralObjectPtr po);

    /// Made from its points with `curve_radius`
    static bool IsRailway(ProceduralObjectPtr const& po) { return !po->points.empty() && RoR::IsRailway(po->points[0]->type); }
    static RailTrack GetRailTrack(ProceduralObjectPtr po); //!< Of a railway
    static bool IsCurved(ProceduralObjectPtr const& po);

    /// What the mesh is made from: the points, with smoothing also blocks between them
    static std::vector<ProceduralBlock> ComputeBlocks(ProceduralObjectPtr po);
    /// Goes on behind the first or last of the `blocks`, outwards
    static std::vector<ProceduralBlock> ComputeRamp(ProceduralRamp const& ramp, std::vector<ProceduralBlock> const& blocks, bool is_start);

    /// One for each point
    static std::vector<ProceduralCorner> ComputeCorners(ProceduralObjectPtr po);

    /// Same, but with the actual type and size where it's automatic
    static std::vector<ProceduralBlock> ComputeResolvedBlocks(ProceduralObjectPtr po);

    /// The road which this end would join, if any. May be the same one, further back
    ProceduralObjectPtr findMainRoad(ProceduralObjectPtr po, bool is_start);

    static bool ComputeMouth(ProceduralObjectPtr main, ProceduralObjectPtr road, bool is_road_start, ProceduralMouth& mouth);

    /// Where the end of a road opens into the side of another one
    struct Junction
    {
        ProceduralObjectPtr main;
        ProceduralObjectPtr road;
        bool                is_road_start = false;
        std::shared_ptr<ProceduralMouth> mouth;
    };
    std::vector<Junction> findJunctions();

    /// Rebuilds the meshes of roads whose junctions, level crossings or ground changed; to be called after all changes
    void updateJunctions();

    /// The rails on the terrain; call `updateJunctions()` afterwards
    void setRailTracks(std::vector<RailTrack> const& tracks) { m_rail_tracks = tracks; }
    std::vector<RailTrack> const& getRailTracks() const { return m_rail_tracks; } //!< Without the railways made of points

    /// Roads which cross these tracks opt in for level crossings
    void enableLevelCrossings(std::vector<RailTrack> const& tracks);

    /// Deletes the road mesh
    void deleteObjectMesh(ProceduralObjectPtr po);

    /// Goes up whenever a road was added, changed or removed
    int getRevision() const { return m_revision; }

    /// Scene node under which all road meshes are attached
    Ogre::SceneNode* getGroupingSceneNode() { return pGroupingSceneNode; }

    /// A copy for roads. All roads share it: OGRE draws faster when the material stays the same, and `updateFarRoads()` relies on it
    Ogre::MaterialPtr getRoadMaterial(Ogre::MaterialPtr const& original, bool is_marking);

    /// Far away, all roads and railways of a large block of the map are drawn together, as maps have hundreds of them. Nearby they stay
    /// on their own: each one gets the light of the lamps around it, and most of them aren't in the picture.
    void buildFarRoads(); //!< For roads which are new or changed. Opt-in with `gfx_static_objects`
    void updateFarRoads(Ogre::Vector3 const& camera_position); //!< Shows either the roads or the block
    void clearFarRoads();
    void queueFarRoads(Ogre::Camera* camera, Ogre::RenderQueue* queue);

private:

    struct FarBlock
    {
        std::vector<ProceduralRoadPtr> roads;
        Ogre::AxisAlignedBox           bounds;
        Ogre::StaticGeometry*          geometry = nullptr;
        bool                           is_far = false; //!< What is shown now
    };
    typedef std::pair<int, int> FarBlockKey;
    static void clearFarBlock(FarBlock& block);
    void removeFromFarBlock(ProceduralRoadPtr const& road); //!< Before it's changed or deleted: the whole block goes back to single roads

    std::map<FarBlockKey, FarBlock> m_far_blocks;
    int m_far_revision = -1; //!< Of the roads which `buildFarRoads()` knows
    std::map<std::string, Ogre::MaterialPtr> m_road_materials;

    void collectRailTracks();
    void buildMesh(ProceduralObjectPtr po, std::vector<Junction> const& junctions);
    std::vector<LevelCrossing> findLevelCrossings(ProceduralObjectPtr po, std::vector<Junction> const& junctions) const;
    static std::vector<std::vector<std::vector<Ogre::Vector2>>> ComputeLaneMarkings(ProceduralObjectPtr po, std::vector<Junction> const& junctions,
        std::vector<ProceduralBlock> const& blocks, std::vector<float> const& along, float road_start, float road_end);
    static std::vector<float> DescribeJunctions(ProceduralObjectPtr po, std::vector<Junction> const& junctions, std::vector<LevelCrossing> const& crossings);

    std::vector<ProceduralObjectPtr> pObjects;
    std::vector<RailTrack> m_rail_tracks;
    std::vector<RailTrack> m_all_rail_tracks; //!< Also of the railways, without their bridges
    int m_revision = 0;
    Ogre::SceneNode* pGroupingSceneNode = nullptr;
};

/// @} // addtogroup Terrain

} // namespace RoR
