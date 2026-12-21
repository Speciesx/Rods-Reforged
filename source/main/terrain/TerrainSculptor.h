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
/// @brief Height editing of the loaded terrain with a brush, with undo (terrain editor).

#pragma once

#include "Application.h"

#include <Ogre.h>
#include <Terrain/OgreTerrain.h>

#include <map>
#include <vector>

namespace RoR {

/// @addtogroup Terrain
/// @{

enum class TerrainBrushTool  { RAISE, LOWER, SMOOTH, FLATTEN };
enum class TerrainBrushShape { CIRCLE, SQUARE, NOISE };

struct TerrainBrush
{
    TerrainBrushTool  tool = TerrainBrushTool::RAISE;
    TerrainBrushShape shape = TerrainBrushShape::CIRCLE;
    float             radius = 15.f;    //!< meters
    float             strength = 0.4f;  //!< 0 - 1
    float             softness = 0.6f;  //!< 0 - 1, part of the radius which fades out
};

/// Edits the heights of the OGRE terrain pages in place; the collision code reads the same data.
/// Nothing is written to disk here, see `TerrainHeightWriter`.
class TerrainSculptor
{
public:
    static const float RADIUS_MIN;
    static const float RADIUS_MAX;

    TerrainBrush brush;

    /// Applies the brush while the left mouse button is held over the terrain
    void Update(float dt);
    void EndStroke();

    void Undo();
    void Redo();
    void RevertToSaved();
    bool CanUndo() const { return !m_undo.empty(); }
    bool CanRedo() const { return !m_redo.empty(); }

    bool HasUnsavedChanges() const { return this->GetStateId() != m_saved_id || m_stroke_active; }
    void MarkSaved();

    /// Moves editor objects (from .tobj files) by the height change under them since the last save
    void MoveObjectsWithGround();

    /// Terrain point under the mouse cursor, updated by `Update()`
    bool GetCursor(Ogre::Vector3& out_position) const;

private:
    struct PageEdit
    {
        Ogre::Terrain*     page = nullptr;
        Ogre::Rect         rect;            //!< In vertices, right/bottom exclusive
        std::vector<float> before;
        std::vector<float> after;
    };

    struct Stroke
    {
        int                   id = 0;
        std::vector<PageEdit> pages;
    };

    typedef std::map<Ogre::Terrain*, std::vector<float>> PageHeightsMap;

    void ApplyBrush(Ogre::Vector3 const& center, bool invert, float dt);
    void WritePage(PageEdit const& edit, std::vector<float> const& heights);
    void LiftActorsAboveGround(Stroke const& stroke, bool undone);
    int  GetStateId() const { return m_undo.empty() ? m_base_id : m_undo.back().id; }

    std::vector<Stroke> m_undo;
    std::vector<Stroke> m_redo;
    int                 m_next_id = 1;
    int                 m_base_id = 0;   //!< State below the oldest undo step
    int                 m_saved_id = 0;

    PageHeightsMap                    m_saved_heights;  //!< Pages as they are on disk, copied before their first edit
    PageHeightsMap                    m_stroke_heights; //!< Pages as they were when the current stroke began
    std::map<Ogre::Terrain*, Ogre::Rect> m_stroke_rects;
    bool                              m_stroke_active = false;
    float                             m_flatten_height = 0.f;

    bool          m_mouse_was_down = false;
    bool          m_cursor_valid = false;
    Ogre::Vector3 m_cursor = Ogre::Vector3::ZERO;
};

/// @} // addtogroup Terrain

} // namespace RoR
