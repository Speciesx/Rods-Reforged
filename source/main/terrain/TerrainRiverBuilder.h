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
/// @brief Digs river beds along points set with the mouse (terrain editor).

#pragma once

#include "RiverShape.h"
#include "TerrainEditorTool.h"
#include "TerrainPainter.h"

#include <map>
#include <memory>
#include <vector>

namespace RoR {

/// @addtogroup Terrain
/// @{

class TerrainSculptor;
class TerrainTreePainter;

/// Saved are only the ground and its textures: a river can be changed until the terrain is loaded again.
class TerrainRiverBuilder: public TerrainTool
{
public:
    TerrainRiverBuilder(TerrainEditHistory& history, TerrainBrush& brush, TerrainSculptor& sculptor, TerrainPainter& painter, TerrainTreePainter& tree_painter):
        TerrainTool(history, brush), m_sculptor(sculptor), m_painter(painter), m_tree_painter(tree_painter) {}

    RiverSettings settings; //!< Of the next river. Selecting one loads its own

    /// Left click on an end: build on from there; on another point: select it; on the terrain: next point.
    /// Dragging moves a point, Shift+click removes it.
    void Update(TerrainEditorInput const& input, float dt) override;
    void EndStroke() override;
    void Deactivate() override { this->FinishRiver(); }
    bool UsesBrush() const override { return false; }
    void OnWheel(float) override {}

    void ChooseLayers();  //!< Gravel and earth, if the terrain has them. Only once
    void ApplySettings(); //!< To the current river
    void DeletePoint();   //!< The selected one
    void FinishRiver();   //!< The next click starts a new one. Also with the middle mouse button
    void OnHistoryChanged(); //!< After undo or redo
    bool HasRiver() const { return m_river != nullptr; }
    bool IsBuilding() const { return m_is_building; } //!< A click on the terrain adds a point to the current river

    /// Null if the current river has less than two points
    RiverShape const* GetShape() const { return m_river ? m_river->state.shape.get() : nullptr; }
    RiverSection const* GetSelectedSection() const;
    bool IsTooLow() const; //!< The heights of a terrain end at 0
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

    /// A height or a pixel of a texture layer
    struct Carved { int index; float original, carved; };
    struct CarvedGround
    {
        std::map<Ogre::Terrain*, std::vector<Carved>>          heights; //!< Sorted by index
        std::map<TerrainPainter::MapKey, std::vector<Carved>> maps;
    };
    struct State
    {
        PointList     points;
        RiverSettings settings;
        uint32_t      seed = 0;
        float         start = 0.f; //!< See `RiverShape`; the rest of the river stays when a point is added in front
        std::shared_ptr<RiverShape const>   shape;
        std::shared_ptr<CarvedGround const> ground;
    };
    struct River { State state; };
    typedef std::shared_ptr<River> RiverPtr;
    struct RiverCommand;

    struct PointRef
    {
        RiverPtr river;
        int      point = -1;
    };

    bool IsEnd(PointRef const& ref) const;
    PointRef FindPoint(TerrainEditorInput const& input) const;
    void Press(TerrainEditorInput const& input);
    void Select(PointRef const& ref);
    void UpdatePreview(TerrainEditorInput const& input);
    void Commit(PointList const& points, RiverSettings const& new_settings, float start);
    void RestoreGround(CarvedGround const& ground); //!< As far as nothing else has changed it since
    void Carve(State& state);
    void CarvePage(Ogre::Terrain* page, RiverShape const& shape, RiverSettings const& river_settings, CarvedGround& ground) const;
    void PaintPage(Ogre::Terrain* page, State const& state, CarvedGround const* old_ground, CarvedGround& ground, TerrainPainter::Changes& changes) const;

    TerrainSculptor&      m_sculptor;
    TerrainPainter&       m_painter;
    TerrainTreePainter&   m_tree_painter;
    std::vector<RiverPtr> m_rivers;
    uint32_t              m_next_seed = 1;
    bool                  m_are_layers_chosen = false;

    RiverPtr              m_river;                   //!< The current one
    int                   m_selected_point = -1;
    bool                  m_is_building = false;
    bool                  m_builds_at_front = false;

    PointRef              m_hovered;
    int                   m_drag_point = -1;
    bool                  m_is_dragging = false;     //!< The mouse moved far enough, it isn't just a click
    Ogre::Vector2         m_drag_position = Ogre::Vector2::ZERO;
    RiverShape            m_preview;
};

/// @} // addtogroup Terrain

} // namespace RoR
