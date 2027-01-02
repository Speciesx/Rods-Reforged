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
/// @brief Terrain editor tool: gives an old map the physically based grounds of the game.

#pragma once

#include "TerrainEditorTool.h"

#include <memory>
#include <string>
#include <vector>

namespace RoR {

/// @addtogroup Terrain
/// @{

class TerrainPainter;
struct OTCLayer;
struct TerrainGrounds;

/// Only the textures are replaced: what was painted, and so how they blend into each other, stays. A texture can also be kept, with a plain surface.
/// While the tool is open, the map already looks like it will. Left of a line it's shown as before.
class TerrainGroundConverter: public TerrainTool
{
public:
    TerrainGroundConverter(TerrainEditHistory& history, TerrainBrush& brush, TerrainPainter& painter);
    ~TerrainGroundConverter() override;

    enum class Sinking { SAME, IF_WET, ALWAYS }; //!< Wheels get deeper into the new ground

    struct Row //!< A texture of the map
    {
        std::string texture;
        float       share = 0.f;        //!< 0 - 1, how much of the map shows it
        bool        is_picture = false; //!< Not repeated, or hardly. What is painted on it can't be replaced
        std::string suggestion;         //!< Same as `ground`
        std::string ground;             //!< Name of a `GameGround`, empty = the texture is kept
        Sinking     sinking = Sinking::SAME;
    };

    bool CanConvert() const;            //!< Not if the map has such grounds already, or its own material
    bool IsOpen() const { return m_before != nullptr; }
    bool Open();                        //!< Shows the suggestions. Reports errors to the console
    void Cancel();                      //!< The map looks as before
    bool Apply();                       //!< One undo step

    std::vector<Row> const& GetRows() const { return m_rows; }
    void SetGround(int row, std::string const& ground);
    void UseSuggestions();
    bool IsShared(int row) const;       //!< Another texture becomes the same ground, so the edge between them vanishes

    float line = 0.5f;                  //!< 0 - 1 from left to right; before and after

    void Update(TerrainEditorInput const& input, float dt) override;
    void EndStroke() override { this->Cancel(); } //!< Before saving or undoing
    void Deactivate() override { this->Cancel(); }
    bool UsesBrush() const override { return false; }
    void OnWheel(float) override {}

private:
    struct ConvertCommand;

    void MakeRows();
    bool Show(bool is_final);
    TerrainGrounds MakeGrounds() const;
    static OTCLayer KeepTexture(OTCLayer layer); //!< As a physically based one

    TerrainPainter&                 m_painter;
    std::unique_ptr<TerrainGrounds> m_before; //!< While it's open
    std::vector<Row>                m_rows;
};

/// @} // addtogroup Terrain

} // namespace RoR
