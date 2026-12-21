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

#include <Terrain/OgreTerrain.h>

#include <map>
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

    /// Sets the ground along the segments to the heights of their ends, as one undo step (used for roads)
    void FlattenAlong(std::vector<Ogre::Vector3> const& path, float half_width, float shoulder);

    static float GetRaiseSpeed(); //!< Meters per second at full strength

    bool move_objects = true; //!< Objects from .tobj files follow the ground

    void MarkSaved() { m_unsaved_heights = false; }
    bool HasUnsavedHeights() const { return m_unsaved_heights; }
    /// True once after the ground changed; trees and grass then need to be rebuilt
    bool TakeGroundChange() { const bool changed = m_ground_changed; m_ground_changed = false; return changed; }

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
    struct Change { Ogre::Terrain* page; int x, y; float height; };

    void ApplyBrush(Ogre::Vector3 const& center, bool invert, float dt);
    void ApplyChanges(std::vector<Change> const& changes);
    void WritePage(PageEdit const& edit, std::vector<float> const& heights);
    static void LiftActorsAboveGround(std::vector<PageEdit> const& edits, bool undone);
    static void MoveObjectsWithGround(std::vector<PageEdit> const& edits, bool undone);

    typedef std::map<Ogre::Terrain*, std::vector<float>> PageHeightsMap;

    PageHeightsMap                       m_stroke_heights; //!< Pages as they were when the current stroke began
    std::map<Ogre::Terrain*, Ogre::Rect> m_stroke_rects;
    bool                                 m_stroke_active = false;
    bool                                 m_ground_changed = false;
    bool                                 m_unsaved_heights = false;
    float                                m_flatten_height = 0.f;
};

/// @} // addtogroup Terrain

} // namespace RoR
