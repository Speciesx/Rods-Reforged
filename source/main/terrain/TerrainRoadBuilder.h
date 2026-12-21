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

#include <vector>

namespace RoR {

/// @addtogroup Terrain
/// @{

class TerrainRoadBuilder: public TerrainTool
{
public:
    using TerrainTool::TerrainTool;

    // Settings of new points
    RoadType type = RoadType::ROAD_FLAT;
    bool     pillars = true;          //!< Bridges and monorails
    float    width = 10.f;
    float    border_width = 1.4f;
    float    border_height = 0.2f;
    int      smoothing = 0;           //!< Splits of the whole road
    bool     collision = true;

    /// Left click appends to the current road, dragging moves a point, Shift+click removes one
    void Update(TerrainEditorInput const& input, float dt) override;
    void EndStroke() override;
    bool UsesBrush() const override { return false; }

    ProceduralObjectPtr const& GetCurrentRoad() const { return m_road; }
    void FinishRoad(); //!< The next click starts a new one
    void DeleteRoad();
    void DeleteLastPoint();
    void ApplySettings(); //!< To all points of the current road
    void OnWheel(float) override {}

    /// Roads made with the builder which aren't in a .tobj file yet
    std::vector<ProceduralObjectPtr> const& GetNewRoads() const { return m_new_roads; }

private:
    typedef std::vector<ProceduralPoint> PointList;
    struct RoadCommand;

    static PointList CopyPoints(ProceduralObjectPtr const& road);
    static void SetPoints(ProceduralObjectPtr road, PointList const& points);
    static void Refresh(ProceduralObjectPtr road);
    static void AlignPoints(ProceduralObjectPtr road);
    void Commit(PointList const& before);

    ProceduralObjectPtr m_road;
    std::vector<ProceduralObjectPtr> m_new_roads;
    PointList           m_drag_before;
    int                 m_drag_point = -1;
};

/// @} // addtogroup Terrain

} // namespace RoR
