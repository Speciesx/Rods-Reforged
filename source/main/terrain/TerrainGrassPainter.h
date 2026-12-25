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
/// @brief Sowing and mowing grass with a brush (terrain editor).

#pragma once

#include "TerrainEditorTool.h"
#include "TerrainGrass.h"

#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace RoR {

class TerrainPainter;

/// @addtogroup Terrain
/// @{

class TerrainGrassPainter: public TerrainTool
{
public:
    struct GrassType
    {
        std::string              label;
        std::string              preview;          //!< Image file
        TObjGrass                def;              //!< As it naturally is
        std::vector<std::string> grounds;          //!< Where it likes to grow, names as in `GameGround`; empty = everywhere
        float                    height = 1.f;     //!< Factor
        float                    wind = 1.f;       //!< Factor
        bool                     selected = false;
    };

    static constexpr float FACTOR_MIN = 0.5f, FACTOR_MAX = 2.f; //!< Of the height
    static constexpr float WIND_MAX = 3.f;

    TerrainGrassPainter(TerrainEditHistory& history, TerrainBrush& brush, TerrainPainter& painter): TerrainTool(history, brush), m_ground_painter(painter) {}

    float density = 0.6f;           //!< 0 - 1, shared by the selected kinds
    bool  erase = false;            //!< Also Shift
    bool  only_selected = false;    //!< When mowing
    bool  avoid_objects = true;
    bool  only_suitable = true;     //!< On grounds it likes

    void Update(TerrainEditorInput const& input, float dt) override;
    void EndStroke() override;

    /// Those of the game, the pictures in 'editor_content' (folder 'Grass') and what else the map has
    std::vector<GrassType>& GetTypes();
    void RefreshTypes(); //!< Lists them again when needed, after content was added

    /// For the selected kinds, everywhere on the map. Undoable
    void SetLook(float height, float wind);
    bool HasNothingGrown() const { return m_has_nothing_grown; } //!< In the last stroke, because the place doesn't suit

private:
    static const int TILE_SIZE = 32;

    /// Part of the map which the stroke has touched
    struct Tile
    {
        std::vector<float>                coverage; //!< Strongest weight of the brush so far
        std::vector<uint32_t>             growable; //!< Bit per kind
        std::vector<std::vector<uint8_t>> before;   //!< By kind
        RoadFootprint                     objects;
    };
    struct Kind
    {
        std::string material;
        float       goal = 0.f;       //!< Density value where the brush is at its strongest
        bool        is_shore_plant = false;
        std::vector<std::string> grounds;
    };
    struct Edit
    {
        std::string          material;
        Ogre::Rect           rect;    //!< In texels, right/bottom exclusive
        std::vector<uint8_t> before, after;
    };
    struct PaintCommand;
    struct LookCommand;

    static TerrainGrass& GetGrass();
    void BeginStroke(bool is_mowing);
    void ApplyBrush(Ogre::Vector3 const& center);
    Tile& FetchTile(int tile_x, int tile_y);
    Ogre::Rect GetTileRect(int tile_x, int tile_y) const;
    uint32_t GetGrowable(Tile const& tile, float x, float z) const;
    void ShowChanges();
    void Write(std::vector<Edit> const& edits, std::vector<uint8_t> Edit::* values);
    void SetDefinitions(std::vector<TObjGrass> const& definitions);

    TerrainPainter&                    m_ground_painter;
    std::vector<GrassType>             m_types;
    std::vector<std::string>           m_old_selection;     //!< Materials, until the types are listed again
    std::vector<Kind>                  m_kinds;             //!< Of the stroke
    std::vector<uint32_t>              m_kinds_by_layer;    //!< Bits: which of them grow on a ground texture of the map
    std::map<std::pair<int, int>, Tile> m_tiles;
    RoadFootprint::Area                m_changed_area = {}; //!< Not shown yet
    bool                               m_has_changed_area = false;
    float                              m_unshown_time = 0.f;
    bool                               m_is_mowing = false;
    bool                               m_stroke_active = false;
    bool                               m_has_nothing_grown = false;
};

/// @} // addtogroup Terrain

} // namespace RoR
