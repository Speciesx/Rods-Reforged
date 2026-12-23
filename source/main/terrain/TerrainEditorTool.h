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
/// @brief What the tools of the terrain editor share: the brush, the mouse input and the undo history.

#pragma once

#include <Ogre.h>

#include <memory>
#include <vector>

namespace RoR {

/// @addtogroup Terrain
/// @{

enum class TerrainBrushShape { CIRCLE, SQUARE, NOISE };

struct TerrainBrush
{
    static const float RADIUS_MIN;
    static const float RADIUS_MAX;

    TerrainBrushShape shape = TerrainBrushShape::CIRCLE;
    float             radius = 15.f;    //!< meters
    float             strength = 0.4f;  //!< 0 - 1
    float             softness = 0.6f;  //!< 0 - 1, part of the radius which fades out

    /// How strongly the brush acts at the world position, 0 - 1
    float GetWeight(Ogre::Vector3 const& center, float world_x, float world_z) const;
};

/// The mouse over the terrain, collected once per frame by `TerrainEditor`
struct TerrainEditorInput
{
    bool          cursor_valid = false;     //!< The mouse points at the terrain
    Ogre::Vector3 cursor = Ogre::Vector3::ZERO;
    Ogre::Ray     ray;                      //!< From the camera through the mouse
    float         pixel_size = 0.f;         //!< Of a pixel seen from 1 m away, 0 if the mouse is on a window
    bool          pressed = false;          //!< Left button went down over the terrain in this frame
    bool          double_click = false;     //!< `pressed` for the second time
    bool          held = false;             //!< Left button is held since `pressed`
    bool          finish = false;           //!< Middle button went down, not on a window
    bool          shift = false;            //!< Inverts the tool
    bool          alt = false;              //!< Picks instead of applying

    /// Pixels between the mouse and a world position; a large number if that is behind the camera
    float GetPixelDistance(Ogre::Vector3 const& position) const
    {
        const float depth = (position - ray.getOrigin()).dotProduct(ray.getDirection());
        if (depth <= 0.1f || pixel_size <= 0.f)
            return 1e6f;
        return ray.getPoint(depth).distance(position) / (depth * pixel_size);
    }
};

/// One undo step
struct TerrainEditCommand
{
    virtual ~TerrainEditCommand() {}
    virtual void Undo() = 0;
    virtual void Redo() = 0;

    int id = 0; //!< Assigned by the history
};

/// Undo history shared by all tools; also knows which state is on disk
class TerrainEditHistory
{
public:
    void Push(std::unique_ptr<TerrainEditCommand> command); //!< The command has already been applied
    void BeginGroup(); //!< Everything pushed until `EndGroup()` becomes one undo step. Can be nested
    void EndGroup();
    bool Undo();
    bool Redo();
    void RevertToSaved();
    bool CanUndo() const { return !m_undo.empty(); }
    bool CanRedo() const { return !m_redo.empty(); }
    bool HasUnsavedChanges() const { return this->GetStateId() != m_saved_id; }
    void MarkSaved() { m_saved_id = this->GetStateId(); }
    int GetStateId() const { return m_undo.empty() ? m_base_id : m_undo.back()->id; } //!< The same again after undoing all newer changes
    int GetUnsavedCount() const; //!< Undo steps between now and the saved state

private:
    struct GroupCommand;

    std::vector<std::unique_ptr<TerrainEditCommand>> m_undo;
    std::vector<std::unique_ptr<TerrainEditCommand>> m_redo;
    std::vector<std::unique_ptr<TerrainEditCommand>> m_group;
    int m_group_depth = 0;
    int m_next_id = 1;
    int m_base_id = 0;   //!< State below the oldest undo step
    int m_saved_id = 0;
};

class TerrainTool
{
public:
    TerrainTool(TerrainEditHistory& history, TerrainBrush& brush): m_history(history), m_brush(brush) {}
    virtual ~TerrainTool() {}

    virtual void Update(TerrainEditorInput const& input, float dt) = 0;
    virtual void EndStroke() {}         //!< Finishes the current change, so it becomes an undo step
    virtual void Deactivate() { this->EndStroke(); }
    virtual bool UsesBrush() const { return true; }
    virtual void OnWheel(float direction) //!< Ctrl+wheel
    {
        m_brush.radius = Ogre::Math::Clamp(m_brush.radius * (direction > 0 ? 1.15f : (1.f / 1.15f)),
            TerrainBrush::RADIUS_MIN, TerrainBrush::RADIUS_MAX);
    }

protected:
    TerrainEditHistory& m_history;
    TerrainBrush&       m_brush;
};

/// @} // addtogroup Terrain

} // namespace RoR
