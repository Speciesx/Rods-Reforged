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
/// @brief Digs river beds and lakes along points set with the mouse and fills them with water (terrain editor).

#pragma once

#include "LakeShape.h"
#include "RiverCourse.h"
#include "RiverShape.h"
#include "TerrainEditorTool.h"
#include "TerrainPainter.h"

#include <iosfwd>
#include <map>
#include <memory>
#include <unordered_map>
#include <vector>

namespace RoR {

/// @addtogroup Terrain
/// @{

class TerrainSculptor;
class TerrainTreePainter;

/// With the terrain a file is saved which has the ground as it was before the rivers, so they can also be changed after loading it again.
/// Rivers which meet are stacked: the first one is there as if it was alone, the later ones take on its height and are dug into its ground.
/// What the user shapes or paints by hand in a river stays when the river is dug again.
/// Lakes are in the same stack, below all rivers: a river which begins or ends in a lake always fits to it.
class TerrainRiverBuilder: public TerrainTool
{
public:
    TerrainRiverBuilder(TerrainEditHistory& history, TerrainBrush& brush, TerrainSculptor& sculptor, TerrainPainter& painter, TerrainTreePainter& tree_painter):
        TerrainTool(history, brush), m_sculptor(sculptor), m_painter(painter), m_tree_painter(tree_painter) {}

    RiverSettings settings; //!< Of the next river. Selecting one loads its own
    LakeSettings lake_settings; //!< Same for lakes
    bool fills_hollow = false;  //!< The next lake: false: its shore is drawn, true: a click fills the hollow there
    std::function<void()> on_ground_changed; //!< Its undo steps are joined

    /// Left click on an end: build on from there; on another point: select it; on the terrain: next point.
    /// Dragging moves a point, Shift+click removes it.
    void Update(TerrainEditorInput const& input, float dt) override;
    void EndStroke() override;
    void Deactivate() override;
    bool UsesBrush() const override { return false; }
    void OnWheel(float direction) override; //!< Height of the water in a lake

    void SetLakeMode(bool is_on) { m_is_lake_mode = is_on; } //!< Else it's about rivers
    bool IsLakeMode() const { return m_is_lake_mode; }

    void ChooseLayers();  //!< Gravel and earth, if the terrain has them. Only once
    void ApplySettings(); //!< To the current river
    void DeletePoint();   //!< The selected one
    bool IsRiverAt(Ogre::Vector3 const& position) const { return this->FindRiver(position, /*is_lake:*/false).river != nullptr; } //!< On the bed or its banks
    bool IsLakeAt(Ogre::Vector3 const& position) const { return this->FindRiver(position, /*is_lake:*/true).river != nullptr; }
    void SelectAt(Ogre::Vector3 const& position); //!< A river, or a lake in its mode. With its nearest point. The next click doesn't build on
    void FinishRiver();   //!< The next click starts a new one. Also with the middle mouse button. A drawn shore is closed
    void OnHistoryChanged(); //!< After undo or redo
    bool Save(std::string const& resource_group, std::string const& terrn2_filename) const; //!< False if a file couldn't be written
    void Load(std::string const& resource_group); //!< Once, before anything is changed
    bool HasRiver() const { return m_river != nullptr; }
    bool IsBuilding() const { return m_is_building; } //!< A click on the terrain adds a point to the current river

    /// Null if the current river has less than two points
    RiverShape const* GetShape() const { return m_river ? m_river->state.shape.get() : nullptr; }
    RiverSection const* GetSelectedSection() const;
    float GetSelectedWaterHeight() const; //!< Of the river at the selected section, below any height if it has none
    bool EndsInWater() const; //!< The current river flows into another one or into the sea, so it can't have a delta
    bool IsTooLow() const; //!< The heights of a terrain end at 0

    /// Null if the current lake isn't finished, or if there can't be one
    LakeShape const* GetLake() const { return m_river ? m_river->state.lake.get() : nullptr; }
    bool IsLakeFinished() const { return m_river && m_river->state.is_finished; }
    std::vector<Ogre::Vector2> const& GetShorePreview() const { return m_shore_preview; } //!< Of the lake as it's drawn or while a point is dragged
    /// The heights from one side of the current lake to the other one, where it's longest
    struct Cut
    {
        std::vector<float> before, after;
        float              length = 0.f;
    };
    Cut const& GetLakeCut() const { return m_cut; }

    RiverShape const& GetPreview() const { return m_preview; } //!< While dragging or with the next point. Has no heights

    struct Handle
    {
        Ogre::Vector2 position; //!< X, Z
        bool          is_hovered, is_selected;
        bool          is_current; //!< Of the current river
    };
    std::vector<Handle> GetHandles() const;
    bool IsMouseOnPoint() const { return m_hovered.river != nullptr || m_drag_point >= 0; }

private:
    typedef std::vector<Ogre::Vector2> PointList;

    /// A height or a pixel of a texture layer, also where the river leaves it as it is: only so a change by hand is noticed. `edit`: the change by hand, included in `carved`; for textures only whether there is one
    struct Carved { int index; float original, carved, edit; };
    struct CarvedGround
    {
        std::map<Ogre::Terrain*, std::vector<Carved>>          heights; //!< Sorted by index
        std::map<TerrainPainter::MapKey, std::vector<Carved>> maps;
    };
    struct State
    {
        PointList     points;        //!< Of a lake: its shore, or one in the hollow
        RiverSettings settings;
        LakeSettings  lake_settings;
        bool          is_finished = false; //!< The shore is closed
        bool          is_filled = false;   //!< A hollow
        uint32_t      seed = 0;
        std::vector<float> marks;  //!< Of the points, see `RiverShape`
        std::shared_ptr<RiverShape const>   shape; //!< Null for a lake
        std::shared_ptr<LakeShape const>    lake;
        std::shared_ptr<CarvedGround const> ground;
    };

public:
    struct River
    {
        State state;
        bool  is_lake = false;
    };
    typedef std::shared_ptr<River> RiverPtr;

    /// @name For the tool which selects everything
    /// @{
    std::vector<RiverPtr> GetWaters() const; //!< Rivers and lakes which are on the map
    static bool IsOnMap(RiverPtr const& river) { return !river->state.points.empty(); } //!< Not deleted
    static std::vector<Ogre::Vector2> GetOutline(RiverPtr const& river); //!< Middle of a river, shore of a lake (closed); X, Z
    RiverPtr GetWaterAt(Ogre::Vector3 const& position) const; //!< A river rather than a lake; null if there's none
    void DeleteWaters(std::vector<RiverPtr> const& waters); //!< Undoable
    /// @}

private:
    struct RiverCommand;
    static void WriteGround(std::ostream& stream, CarvedGround const& ground);
    static bool ReadGround(std::istream& stream, CarvedGround& ground);

    struct PointRef
    {
        RiverPtr river;
        int      point = -1;
    };

    bool IsEnd(PointRef const& ref) const;
    void ShowWater() const;
    InlandWater GetWater() const;
    bool SaveWater(std::string const& resource_group, std::string const& terrn2_filename) const; //!< For the game, the editor doesn't need it
    PointRef FindRiver(Ogre::Vector3 const& position, bool is_lake) const; //!< And its nearest point
    PointRef FindPoint(TerrainEditorInput const& input) const;
    bool HasHandles(RiverPtr const& river) const;
    void Deselect();
    bool CloseShore(); //!< False if there is none which is being drawn
    void Press(TerrainEditorInput const& input);
    void PressInLakeMode(TerrainEditorInput const& input);
    int  FindShorePiece(TerrainEditorInput const& input) const; //!< Between which points of the current lake the mouse is on its shore, or -1
    void Select(PointRef const& ref);
    void UpdateCut();
    void UpdatePreview(TerrainEditorInput const& input);
    /// Texture layers while rivers are taken out and put in again; the terrain gets only the result
    class PaintBuffer;
    /// What was changed by hand in a river
    struct Edits
    {
        struct Height
        {
            float change;       //!< Meters up or down
            bool  is_on_ground; //!< The river doesn't reach down to here
        };
        std::map<Ogre::Terrain*, std::unordered_map<int, Height>>             heights;
        std::map<Ogre::Terrain*, std::unordered_map<int, std::vector<float>>> pixels; //!< Of each layer above the base
    };

    Ogre::Vector2 SnapToRiver(Ogre::Vector2 const& place, bool& is_snapped) const; //!< To the middle of another river, or into a lake
    struct Area { Ogre::Vector2 min, max; }; //!< X, Z
    static void AddArea(State const& state, std::vector<Area>& areas);
    std::vector<RiverPtr> GetAffectedRivers(State const& changed) const; //!< Dug later than the current one, and touching it before or after the change
    static void MarkEnd(PointList const& points, std::vector<float>& marks, bool is_front);
    void Commit(State changed); //!< Of the current one
    static bool IsSameShape(State const& a, State const& b); //!< Only the water looks or flows differently
    Edits TakeOut(State const& state, PaintBuffer& paint); //!< Leaves the ground as it was before the river
    void Dig(RiverPtr const& river, State& state, Edits& edits, PaintBuffer& paint);
    static std::shared_ptr<LakeShape const> MakeLake(State& state, LakeShape::GetHeight const& get_ground); //!< Null if there can't be one
    /// @param taken_out In the order in which they were dug
    static float GetGroundWithout(float x, float z, std::vector<RiverPtr> const& taken_out);
    LakeShape::GetHeight GetGroundBefore(RiverPtr const& river) const; //!< As it was when this one was dug
    RiverShape::Surroundings GetSurroundings(RiverPtr const& river) const; //!< Of a river which is about to be dug
    static void FollowRiver(PointList& points, State const& before, State const& after); //!< Moves the ends which are in it
    void ClearTrees(State const& state);
    void CarvePage(Ogre::Terrain* page, State const& state, std::vector<RiverShape const*> const& main_rivers, Edits& edits, CarvedGround& ground) const; //!< Removes the edits which it uses
    void PaintPage(Ogre::Terrain* page, State const& state, std::vector<RiverShape const*> const& main_rivers, Edits const& edits, CarvedGround& ground, PaintBuffer& paint) const;

    TerrainSculptor&      m_sculptor;
    TerrainPainter&       m_painter;
    TerrainTreePainter&   m_tree_painter;
    std::vector<RiverPtr> m_rivers;                  //!< In the order in which they are dug
    InlandWater           m_fixed_water;             //!< Water of the map which can't be changed here: only the file for the game is there
    uint32_t              m_next_seed = 1;
    bool                  m_are_layers_chosen = false;
    bool                  m_is_loaded = false;

    RiverPtr              m_river;                   //!< The current one
    int                   m_selected_point = -1;
    bool                  m_is_building = false;
    bool                  m_builds_at_front = false;

    PointRef              m_hovered;
    int                   m_drag_point = -1;
    bool                  m_is_dragging = false;     //!< The mouse moved far enough, it isn't just a click
    Ogre::Vector2         m_drag_position = Ogre::Vector2::ZERO;
    RiverShape            m_preview;
    std::vector<Ogre::Vector2> m_shore_preview;
    bool                  m_is_lake_mode = false;
    float                 m_apply_delay = 0.f;       //!< Seconds until the height is applied which was set with the wheel
    Cut                   m_cut;
};

/// @} // addtogroup Terrain

} // namespace RoR
