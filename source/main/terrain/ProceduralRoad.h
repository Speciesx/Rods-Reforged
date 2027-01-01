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

#pragma once

#include <Ogre.h>

#include "Application.h"
#include "RefCountingObject.h"

#include <array>

namespace RoR {

/// @addtogroup Terrain
/// @{

struct ProceduralBlock;
struct ProceduralMouth;
struct RailGroove;

/// What is painted on a fork, bits of `ProceduralObject::fork_markings`
enum ForkMarking
{
    FORK_HATCHED_AREA = 1, //!< In the narrow angle
    FORK_MAIN_EDGE    = 2, //!< The edge line of the main road goes on with dashes
    FORK_ALL_MARKINGS = FORK_HATCHED_AREA | FORK_MAIN_EDGE,
    FORK_CENTER_LINE  = 4, //!< Always there
};

enum class RoadType
{
    ROAD_AUTOMATIC,
    ROAD_FLAT,
    ROAD_LEFT,
    ROAD_RIGHT,
    ROAD_BOTH,
    ROAD_BRIDGE,
    ROAD_MONORAIL,
    ROAD_RAIL,       //!< Railway track; the height of its points is the top of the rails
    ROAD_RAIL_BRIDGE //!< Only between the points of a track, see `ProceduralPoint::bridges`
};

inline bool IsRailway(RoadType type) { return type == RoadType::ROAD_RAIL || type == RoadType::ROAD_RAIL_BRIDGE; }

/// Else it's a bridge or monorail. The automatic type isn't known yet
inline bool IsOnGround(RoadType type)
{
    return type != RoadType::ROAD_BRIDGE && type != RoadType::ROAD_MONORAIL && type != RoadType::ROAD_RAIL_BRIDGE;
}

enum class TextureFit
{
    TEXFIT_NONE,
    TEXFIT_BRICKWALL,
    TEXFIT_ROADS1,
    TEXFIT_ROADS2,
    TEXFIT_ROAD,
    TEXFIT_ROADS3,
    TEXFIT_ROADS4,
    TEXFIT_CONCRETEWALL,
    TEXFIT_CONCRETEWALLI,
    TEXFIT_CONCRETETOP,
    TEXFIT_CONCRETEUNDER,
    TEXFIT_RAIL,
    TEXFIT_BALLAST
};

static constexpr const char* PROROAD_DEFAULT_MATERIAL = "road2";
static constexpr const char* PROROAD_CROSSING_SIGN_MESH = "railcrossing-sign.mesh"; //!< Upright, seen when looking along -Z
static constexpr const char* PROROAD_RAIL_MATERIAL = "a474UID_rails"; //!< Same as the rail pieces
static constexpr const char* PROROAD_MOUTH_MATERIAL = "road2_junction"; //!< Tarmac without lines, see `ProceduralRoad::addMouth()`

// dynamic roads
class ProceduralRoad : public RefCountingObject<ProceduralRoad>
{
public:

    ProceduralRoad(const std::string& _groundmodelName = "");
    virtual ~ProceduralRoad() override;

    void addBlock(Ogre::Vector3 pos, Ogre::Quaternion rot, RoadType type, float width, float bwidth, float bheight, int pillartype = 1);
    /// Before each `addBlock()`: lets the texture run on along the road. Otherwise it starts anew at each block, which shows if those are short.
    void setDistance(float meters_from_start) { m_distance = meters_from_start; }
    /// Before `addBlock()`: the piece leading to it has no border, edge line and outer strip of tarmac on that side (local -Z, +Z)
    void setOpenSides(bool negative, bool positive) { m_open_sides[0] = negative; m_open_sides[1] = positive; }
    /// Before each `addBlock()`, see `ProceduralBlock::lane_blend` and `lane_line`. Automatic roads with four lanes keep their width
    void setLanes(float blend, float line) { m_lane_blend = blend; m_lane_line = line; }
    /// Before `addBlock()`: painted on the tarmac leading to it, convex shapes seen from above. Must stay valid until changed; null = none
    void setMarkings(std::vector<std::vector<Ogre::Vector2>> const* shapes) { m_markings = shapes; }
    /// Before `addBlock()`: these are cut out of the piece leading to it. Must stay valid until changed; null = none
    void setRailGrooves(std::vector<RailGroove> const* grooves) { m_grooves = grooves; }
    /// Warns of a level crossing. `direction`: in which those drive who should see it
    void addCrossingSign(Ogre::Vector3 const& position, Ogre::Vector3 const& direction) { m_crossing_signs.push_back({ position, direction }); }
    /// The surface between this road and the main one. `main`: the main road where the mouth begins and ends
    void addMouth(ProceduralMouth const& mouth, ProceduralBlock cut, std::array<ProceduralBlock, 2> main, unsigned int markings);
    /// Automatic roads get their type and size from the ground
    static void ResolveType(Ogre::Vector3 const& pos, Ogre::Quaternion const& rot, RoadType& type, float& width, float& bwidth, float& bheight, float automatic_width = 10.f);
    static void ResolveType(ProceduralBlock& block);
    /**
     * @param p1 Top left point.
     * @param p2 Top right point.
     */
    void addQuad(Ogre::Vector3 p1, Ogre::Vector3 p2, Ogre::Vector3 p3, Ogre::Vector3 p4, TextureFit texfit, Ogre::Vector3 pos, Ogre::Vector3 lastpos, float width, bool flip = false);
    void addCollisionQuad(Ogre::Vector3 p1, Ogre::Vector3 p2, Ogre::Vector3 p3, Ogre::Vector3 p4, ground_model_t* gm, bool flip = false);
    void addCollisionQuad(Ogre::Vector3 p1, Ogre::Vector3 p2, Ogre::Vector3 p3, Ogre::Vector3 p4, std::string const& gm_name, bool flip = false);
    void finish(Ogre::SceneNode* snode, const std::string& materialName = ""); //!< If materialName is empty, the default material will be used.
    Ogre::MeshPtr const& getMesh() const { return msh; } //!< In world coordinates; null before `finish()`
    Ogre::Entity* getEntity() const { return m_entity; } //!< Null before `finish()`
    void setInScene(bool is_in_scene); //!< False while something else is drawn in its place. Its signs stay
    void setCollisionEnabled(bool v) { collision = v; } //!< Must be set before any quads are added. Default: true.

    static const unsigned int MAX_VERTEX = 50000;
    static const unsigned int MAX_TRIS = 50000;

private:

    inline Ogre::Vector3 baseOf(Ogre::Vector3 p);
    void computePoints(Ogre::Vector3* pts, Ogre::Vector3 pos, Ogre::Quaternion rot, RoadType type, float width, float bwidth, float bheight);
    void textureFit(Ogre::Vector3 p1, Ogre::Vector3 p2, Ogre::Vector3 p3, Ogre::Vector3 p4, TextureFit texfit, Ogre::Vector2* texc, Ogre::Vector3 pos, Ogre::Vector3 lastpos, float width);
    void textureFitContinuous(std::array<Ogre::Vector3, 4> corners, TextureFit texfit, Ogre::Vector2* texc, Ogre::Vector3 pos, float width); //!< See `setDistance()`
    void addTarmac(Ogre::Vector3 const* pts, Ogre::Vector3 const* lpts, Ogre::Vector3 pos, float width); //!< Leaves out the strips at open sides
    void addLanes(Ogre::Vector3 const* pts, Ogre::Vector3 const* lpts, Ogre::Vector2 const* texf, float width); //!< Tarmac without a centre line
    void addTexturedQuad(std::array<Ogre::Vector3, 4> const& p, Ogre::Vector2 const* texf, TextureFit texfit, bool flip);
    struct SurfaceVertex
    {
        Ogre::Vector3 position;
        Ogre::Vector2 texcoord;
    };
    void addGroovedTriangle(std::array<SurfaceVertex, 3> const& triangle, TextureFit texfit); //!< Without the grooves, but with their sides
    void addPolygon(std::vector<SurfaceVertex> const& polygon, TextureFit texfit); //!< Convex
    void paintTriangle(std::array<Ogre::Vector3, 3> const& triangle); //!< See `setMarkings()`
    void addPaint(); //!< What `paintTriangle()` collected
    void addMarkingVertex(Ogre::Vector3 const& position, Ogre::Vector3 const& origin); //!< `origin`: of the texture
    void addGrooveSides(std::vector<SurfaceVertex> const& polygon, RailGroove const& groove);
    ground_model_t* getGroundModel(TextureFit texfit) const;
    /// Turned so that its front faces `direction`
    void addPillar(Ogre::Vector3 const& top, float height, float half_width);
    void addFacingQuad(std::array<Ogre::Vector3, 4> const& p, std::array<Ogre::Vector2, 4> const& texf, TextureFit texfit, Ogre::Vector3 const& direction);
    void addRailBlock(Ogre::Vector3 const& pos, Ogre::Quaternion const& rot, bool is_bridge, int pillartype);
    void addRailQuad(std::array<Ogre::Vector3, 4> const& p, std::array<Ogre::Vector2, 4> const& texf, TextureFit texfit);
    void addRailBridge(Ogre::Vector3 const& pos, Ogre::Quaternion const& rot); //!< From the previous block to here
    void addRailBridgeEnd(Ogre::Vector3 const& pos, Ogre::Quaternion const& rot); //!< Wall down to the ground
    void addRailPillar(Ogre::Vector3 const& pos, Ogre::Quaternion const& rot);
    void addMouthSurface(ProceduralMouth const& mouth, ProceduralBlock const& cut);
    void addMouthMarkings(ProceduralMouth const& mouth, unsigned int parts);
    void createMesh(const std::string& materialName = ""); //!< If materialName is empty, the default material will be used.
    void createMaterials(); //!< See `ProceduralManager::getRoadMaterial()`

    struct CoVertice_t
    {
        Ogre::Vector3 vertex;
        Ogre::Vector3 normal;
        Ogre::Vector2 texcoord;
    };

    Ogre::MeshPtr msh;
    Ogre::SubMesh* mainsub = nullptr;
    std::vector<Ogre::MaterialPtr> m_materials; //!< One per submesh, see `createMaterials()`
    std::vector<uint16_t> m_rail_bridge_tris; //!< Submesh of a track with bridges
    std::vector<uint16_t> m_mouth_tris; //!< Second submesh, only if there is a junction
    std::vector<uint16_t> m_marking_tris; //!< Third one, painted on it. See `ProceduralMouth::markings`

    Ogre::Vector2 tex[MAX_VERTEX] = {};
    Ogre::Vector3 vertex[MAX_VERTEX] = {};
    int tricount = 0;
    int vertexcount = 0;
    uint16_t tris[MAX_TRIS * 3] = {};

    Ogre::Quaternion m_rot; //!< Of the block being added
    float m_distance = -1.f; //!< See `setDistance()`; negative = not used
    float m_last_distance = -1.f;
    bool m_open_sides[2] = {};
    float m_lane_blend = 0.f, m_lane_line = 0.f; //!< See `setLanes()`
    float m_last_lane_blend = 0.f, m_last_lane_line = 0.f;
    std::vector<std::vector<Ogre::Vector2>> const* m_markings = nullptr; //!< See `setMarkings()`
    std::vector<std::vector<Ogre::Vector3>> m_paint; //!< Convex polygons. They come last: a very long road rather lacks those than tarmac
    std::vector<RailGroove> const* m_grooves = nullptr; //!< See `setRailGrooves()`
    std::vector<std::pair<Ogre::Vector3, Ogre::Vector3>> m_crossing_signs; //!< Position, direction
    Ogre::Quaternion lastrot;
    Ogre::SceneNode* snode = nullptr;
    Ogre::Entity* m_entity = nullptr;
    Ogre::Vector3 lastpos;
    bool first = true;
    float lastbheight = 0.f;
    float lastbwidth = 0.f;
    float lastwidth = 0.f;
    RoadType lasttype;
    int mid = 0;
    bool collision = true; //!< Register collision triangles?
    ground_model_t* m_customGroundmodel = nullptr;
    std::vector<int> registeredCollTris;
};

/// @} // addtogroup Terrain

} // namespace RoR

