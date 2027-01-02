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
/// @brief Height editing of the loaded terrain with a brush (terrain editor).

#pragma once

#include "TerrainEditorTool.h"

#include "RoadFootprint.h"

#include <Terrain/OgreTerrain.h>

#include <functional>
#include <map>
#include <utility>
#include <vector>

namespace RoR {

/// @addtogroup Terrain
/// @{

enum class TerrainSculptMode { RAISE, LOWER, SMOOTH, FLATTEN };

/// Edits the heights of the OGRE terrain pages in place; the collision code reads the same data.
/// Nothing is written to disk here, see `TerrainSaveWriter`.
class TerrainSculptor: public TerrainTool
{
public:
    using TerrainTool::TerrainTool;

    TerrainSculptMode mode = TerrainSculptMode::RAISE;

    void Update(TerrainEditorInput const& input, float dt) override;
    void EndStroke() override;

    /// Part of a road's centre line with the ground height it needs
    struct RoadBed
    {
        Ogre::Vector3 start, end;
        float         half_width;
        bool          has_slopes = false; //!< Of another road: the ground beside it was fitted, too
        int           rank = 0;           //!< Where roads meet, the lowest one decides about the height
        bool          is_bridge = false;  //!< The ground may be below, but not stick out of it
        bool          keeps_ground = false; //!< Bridge over ground which the banks of its own road must not fill
        int           road_index = -1;
    };
    /// Ground at its height before this road was built, and as the road left it: moving the road again starts from the old ground
    struct FittedVertex
    {
        float original, fitted;
        float steeper = 0.f; //!< How far the ground beside the road was already beyond the usual slope, up or down
    };
    typedef std::map<std::pair<Ogre::Terrain*, int>, FittedVertex> FittedGround;

    /// Makes the ground meet the road, with slopes beside it. Only touches the surroundings of `changed` (where the road is or was);
    /// the ground under `others` stays, their slopes are considered. One undo step.
    /// Ground which was steeper than usual beside `old_road` stays that much steeper: cliffs and cuts which the author of the map made.
    void FitToRoad(std::vector<RoadBed> const& road, std::vector<RoadBed> const& old_road, std::vector<RoadBed> const& changed,
        std::vector<RoadBed> const& others, FittedGround& fitted);

    /// Without what `FitToRoad()` changed
    static float GetOriginalHeight(float x, float z, FittedGround const& fitted);

    struct Change { Ogre::Terrain* page; int x, y; float height; };
    /// Heights which another tool has computed. Everything until `FinishChanges()` becomes one undo step
    void ApplyChanges(std::vector<Change> const& changes);
    void FinishChanges() { this->FinishEdit(); }
    void FinishShaping(); //!< Same, but roads go along with the ground like after a brush stroke

    typedef std::function<float(float x, float z)> GroundChange; //!< Meters up or down at the world position
    std::function<void(GroundChange const&)> on_brush_finished;  //!< Its undo steps are joined with the brush stroke

    static float GetRaiseSpeed(); //!< Meters per second at full strength

    bool move_objects = true; //!< Objects from .tobj files follow the ground

    void MarkSaved() { m_unsaved_heights = false; }
    bool HasUnsavedHeights() const { return m_unsaved_heights; }
    /// Where the ground changed since the last call; trees and grass need to be rebuilt there
    std::vector<RoadFootprint::Area> TakeChangedAreas() { return std::exchange(m_changed_areas, {}); }

private:
    struct PageEdit
    {
        Ogre::Terrain*     page = nullptr;
        Ogre::Rect         rect;            //!< In vertices, right/bottom exclusive
        std::vector<float> before;
        std::vector<float> after;
    };

    struct HeightCommand;
    friend struct HeightCommand;

    void ApplyBrush(Ogre::Vector3 const& center, bool invert, float dt);
    void WritePage(PageEdit const& edit, std::vector<float> const& heights);
    static void LiftActorsAboveGround(std::vector<PageEdit> const& edits, bool undone);
    static float GetGroundChange(std::vector<PageEdit> const& edits, bool undone, float world_x, float world_z);
    std::vector<PageEdit> FinishEdit(); //!< Makes the undo step
    void AddChangedArea(PageEdit const& edit);
    static void MoveObjectsWithGround(std::vector<PageEdit> const& edits, bool undone);

    typedef std::map<Ogre::Terrain*, std::vector<float>> PageHeightsMap;

    PageHeightsMap                       m_stroke_heights; //!< Pages as they were when the current stroke began
    std::map<Ogre::Terrain*, Ogre::Rect> m_stroke_rects;
    bool                                 m_stroke_active = false;
    std::vector<RoadFootprint::Area>     m_changed_areas;
    bool                                 m_unsaved_heights = false;
    float                                m_flatten_height = 0.f;
};

/// @} // addtogroup Terrain

} // namespace RoR
