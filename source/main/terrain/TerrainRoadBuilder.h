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
#include "ProceduralManager.h"
#include "TerrainSculptor.h"

#include <map>
#include <vector>

namespace RoR {

/// @addtogroup Terrain
/// @{

class TerrainTreePainter;

class TerrainRoadBuilder: public TerrainTool
{
public:
    /// Between two blocks of the road mesh
    struct Segment
    {
        Ogre::Vector3 start, end;   //!< Road surface
        float         half_width;   //!< With the borders
        bool          is_on_ground; //!< No bridge or monorail
        int           point_index;  //!< The point it leads to

        float GetDistance(float x, float z) const; //!< From the edge of the road, negative on it
    };
    static std::vector<Segment> GetSegments(ProceduralObjectPtr road);

    TerrainRoadBuilder(TerrainEditHistory& history, TerrainBrush& brush, TerrainSculptor& sculptor, TerrainTreePainter& tree_painter):
        TerrainTool(history, brush), m_sculptor(sculptor), m_tree_painter(tree_painter) {}

    // Settings of new points
    RoadType type = RoadType::ROAD_FLAT;
    bool     pillars = true;          //!< Bridges and monorails
    float    width = 10.f;
    float    border_width = 1.4f;
    float    border_height = 0.2f;
    int      smoothing = 0;           //!< Splits of the whole road
    bool     collision = true;
    bool     fit_ground = true;       //!< Raise or cut the ground so that roads neither float nor run through it

    /// Left click appends to the current road, dragging moves a point, Shift+click removes one
    void Update(TerrainEditorInput const& input, float dt) override;
    void EndStroke() override;
    bool UsesBrush() const override { return false; }

    ProceduralObjectPtr const& GetCurrentRoad() const { return m_road; }
    void FinishRoad(); //!< The next click starts a new one
    void DeleteRoad();
    void DeleteLastPoint();
    void ApplySettings(); //!< To all points of the current road
    void FitCurrentRoad(); //!< After turning `fit_ground` on
    /// After the ground was shaped with a brush: road points move along, then the ground between them is fitted again
    void FollowGround(TerrainSculptor::GroundChange const& get_change);
    void RebuildChangedMeshes(); //!< After undo or redo, when the ground is in place, too
    void OnWheel(float) override {}

    /// All roads changed with the builder; some may not be in a .tobj file yet
    std::vector<ProceduralObjectPtr> const& GetEditedRoads() const { return m_edited_roads; }

private:
    struct RoadState
    {
        std::vector<ProceduralPoint> points;
        int                          smoothing = 0;
        bool                         collision = true;
    };
    struct RoadCommand;

    static RoadState CopyState(ProceduralObjectPtr const& road);
    static void SetState(ProceduralObjectPtr road, RoadState const& state); //!< Without the mesh
    static void Refresh(ProceduralObjectPtr road);
    static void AlignPoints(ProceduralObjectPtr road, int changed_point);
    struct PointRange { int first, last; }; //!< Inclusive, empty if last < first
    /// Undo step for the road, its ground and the trees in the way; builds the mesh. `extra`: points to fit even if they didn't change
    void Commit(ProceduralObjectPtr road, RoadState const& before, PointRange extra = {0, -1});

    TerrainSculptor&    m_sculptor;
    TerrainTreePainter& m_tree_painter;
    std::map<ProceduralObject*, TerrainSculptor::FittedGround> m_fitted_ground; //!< Roads in `m_edited_roads`
    std::vector<ProceduralObjectPtr> m_changed_meshes;

    ProceduralObjectPtr m_road;
    std::vector<ProceduralObjectPtr> m_edited_roads;
    RoadState           m_drag_before;
    int                 m_drag_point = -1;
};

/// @} // addtogroup Terrain

} // namespace RoR
