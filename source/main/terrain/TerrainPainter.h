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
/// @brief Painting the ground textures (blend maps of the terrain layers) with a brush (terrain editor).

#pragma once

#include "OTCFileFormat.h"
#include "TerrainEditorTool.h"

#include <Terrain/OgreTerrain.h>

#include <map>
#include <set>
#include <string>
#include <vector>

namespace RoR {

/// @addtogroup Terrain
/// @{

/// A physically based ground of the game, "pbr_<name>*.dds"
struct GameGround
{
    std::string name;
    float       size; //!< Meters per repetition
    bool        is_usual = true; //!< Every new map can be painted with it. The others are added when they are wanted, each one takes memory

    OTCLayer GetLayer() const;
};
std::vector<GameGround> const& GetGameGrounds(); //!< Those of a new map first, in their order

class TerrainPainter: public TerrainTool
{
public:
    using TerrainTool::TerrainTool;

    int  layer = 1;              //!< Which texture to apply
    bool erase = false;          //!< Also Shift
    bool picking = false;        //!< Eyedropper: the next click selects the texture under the cursor

    void Update(TerrainEditorInput const& input, float dt) override;
    void EndStroke() override;

    /// Texture names of the terrain, empty if the terrain has a custom material
    std::vector<std::string> GetLayerNames() const;

    int GetLayerAt(float x, float z) const; //!< The one which is seen there, -1 outside of the terrain

    /// Grounds of the game which the map doesn't have yet, empty if there is no room for more
    std::vector<GameGround> GetMissingGrounds() const;
    bool IsPhysicallyBased() const;
    int  GetMaxLayers(bool with_relief = false) const; //!< Depends on that, see `TerrainGeometryManager::GetMaxGrounds()`
    static int GetMaxPhysicallyBasedLayers(); //!< Also if this map isn't
    bool IsFull() const; //!< Physically based, but without room for more
    void AddGround(GameGround const& ground); //!< Selects it, too. One undo step

    typedef std::pair<Ogre::Terrain*, int> MapKey; //!< Page and layer (1 and up)
    std::set<MapKey> const& GetUnsavedMaps() const { return m_unsaved; }
    void MarkSaved() { m_unsaved.clear(); }
    void MarkGroundsUnsaved(); //!< The layers of the map were changed

    struct Pixel { int index; float value; }; //!< Of a blend map, row by row
    typedef std::map<MapKey, std::vector<Pixel>> Changes;
    void ApplyChanges(Changes const& changes); //!< Computed by another tool. One undo step

private:
    struct MapEdit
    {
        MapKey             key;
        Ogre::Rect         rect;   //!< In pixels, right/bottom exclusive
        std::vector<float> before;
        std::vector<float> after;
    };
    struct PaintCommand;
    struct GroundCommand;

    bool InsertGround(OTCLayer const& ground); //!< Above the others
    void RemoveLastGround();
    void ApplyBrush(Ogre::Vector3 const& center, bool invert, float dt);
    void PickLayer(Ogre::Vector3 const& position);
    void WriteMaps(std::vector<MapEdit> const& edits, std::vector<float> MapEdit::* values);

    std::map<MapKey, std::vector<float>> m_stroke_maps; //!< Blend maps as they were when the stroke began
    std::map<MapKey, Ogre::Rect>         m_stroke_rects; //!< What the stroke changed
    std::set<MapKey>                     m_unsaved;
    bool                                 m_stroke_active = false;
};

/// @} // addtogroup Terrain

} // namespace RoR
