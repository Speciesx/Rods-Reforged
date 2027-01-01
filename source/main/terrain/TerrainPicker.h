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
/// @brief Finds what the mouse points at (terrain editor).

#pragma once

#include "ProceduralManager.h"
#include "TerrainEditor.h"
#include "TerrainObjectManager.h"
#include "TerrainSelection.h"

#include <Ogre.h>

#include <vector>

namespace RoR {

/// @addtogroup Terrain
/// @{

/// A bounding box in the frame of `transform`
struct TerrainEditorBox
{
    Ogre::AxisAlignedBox box;
    Ogre::Affine3        transform = Ogre::Affine3::IDENTITY;
};

/// An object, a tree, a road or just the ground; nothing is set if there is none
struct TerrainPick
{
    TerrainEditorObjectID_t object_id = TERRAINEDITOROBJECTID_INVALID;
    int                     tree_id = -1;
    ProceduralObjectPtr     road;     //!< Or a railway
    bool                    is_ground = false; //!< Nothing stands there. Rivers are part of the ground
    Ogre::Vector3           position = Ogre::Vector3::ZERO; //!< Where it was hit
};

namespace TerrainPicker {

/// Objects without a mesh (lights, sounds) get a small box
TerrainEditorBox GetObjectBox(TerrainEditorObjectPtr const& object);

/// Null box if the tree isn't shown
TerrainEditorBox GetTreeBox(TerrainObjectManager::PaintedTree const& tree);

/// The nearest visible thing under the mouse; `mouse` in pixels. The meshes are tested, not just their boxes.
/// @param only_objects No vehicles, trees and roads
TerrainPick Pick(Ogre::Vector2 const& mouse, Ogre::Vector2 const& screen_size, bool only_objects);

/// On the screen, in pixels
class ScreenRectangle
{
public:
    ScreenRectangle(Ogre::Vector2 const& min, Ogre::Vector2 const& max, Ogre::Vector2 const& screen_size);
    /// Also not behind a hill. `height`: how far it rises above that place
    bool Contains(Ogre::Vector3 const& place, float height) const;

private:
    Ogre::Vector2 m_min, m_max, m_screen_size;
    Ogre::Matrix4 m_view_projection;
    Ogre::Vector3 m_eye;
};

/// Everything whose middle is in the rectangle: objects, vehicles, painted trees and the pieces of roads and railways. Without rivers and lakes
TerrainSelection PickInRectangle(ScreenRectangle const& rectangle, bool only_objects);

} // namespace TerrainPicker

/// @} // addtogroup Terrain

} // namespace RoR
