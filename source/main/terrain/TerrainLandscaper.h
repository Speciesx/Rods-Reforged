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
/// @brief Terrain editor tool: puts a computed landscape on the map.

#pragma once

#include "LandscapeGenerator.h"
#include "TerrainEditorTool.h"

#include <array>
#include <atomic>
#include <functional>
#include <future>
#include <memory>
#include <vector>

namespace RoR {

/// @addtogroup Terrain
/// @{

class TerrainPainter;
class TerrainRiverBuilder;
class TerrainSculptor;

/// The landscape is computed in another thread, then it's added to the ground there is: its valleys are at the usual height of the map.
class TerrainLandscaper: public TerrainTool
{
public:
    static constexpr float SMALLEST_AREA = 60.f; //!< Meters, each side

    TerrainLandscaper(TerrainEditHistory& history, TerrainBrush& brush, TerrainSculptor& sculptor, TerrainPainter& painter, TerrainRiverBuilder& river_builder);
    ~TerrainLandscaper() override;

    LandscapeKind kind = LandscapeKind::MOUNTAINS;
    LandscapeSettings& GetSettings() { return m_settings[static_cast<int>(kind)]; } //!< Each kind keeps its own
    bool is_whole_map = true;    //!< Else the area which was drawn
    bool paints = true;          //!< Grass, rock, snow...
    bool keeps_built = true;     //!< The ground at roads, railways, water and buildings
    std::function<void()> undo;  //!< The last step, at once

    /// Dragging draws the area
    void Update(TerrainEditorInput const& input, float dt) override;
    void Deactivate() override;
    bool UsesBrush() const override { return false; }
    void OnWheel(float) override {}

    struct Area
    {
        Ogre::Vector2 min = Ogre::Vector2::ZERO, max = Ogre::Vector2::ZERO; //!< X, Z

        bool operator==(Area const& other) const { return min == other.min && max == other.max; }
        Ogre::Vector2 GetSize() const { return max - min; }
        bool IsLargeEnough() const { return GetSize().x >= SMALLEST_AREA && GetSize().y >= SMALLEST_AREA; }
    };
    Area GetArea() const;

    void Apply(); //!< As soon as it's computed. Takes the place of the last landscape, if nothing else was changed since. One undo step
    bool IsComputing() const { return m_job != nullptr; }
    bool IsApplied() const;      //!< The last undo step is a landscape

    struct Picture
    {
        std::vector<uint8_t> pixels; //!< RGB
        int width = 0, height = 0;
        int id = 0;                  //!< Another one if it has changed
    };
    Picture const& GetPreview(); //!< Of the current settings; computed in the background, until then it's the last one
    static Picture DrawKind(LandscapeKind kind);

private:
    struct Job //!< Ends early when it's deleted
    {
        Job(LandscapeSettings const& settings, Area const& area, int max_cells, float min_cell);
        ~Job();
        bool IsReady() const;

        LandscapeSettings      settings;
        Area                   area;
        std::atomic<bool>      is_cancelled{false};
        std::future<Landscape> result;
    };

    static LandscapeGrid MakeGrid(Area const& area, int max_cells, float min_cell);
    static Area GetMapArea();
    void Finish(Landscape const& landscape, Area const& area);
    /// How much of the landscape there is, 0 - 1
    void ComputeWeights(Area const& area, float height, LandscapeGrid& grid, std::vector<float>& weights) const;
    void MarkBuilt(LandscapeGrid const& grid, std::vector<uint8_t>& marks) const;
    void Paint(Landscape const& landscape, LandscapeGrid const& weight_grid, std::vector<float> const& weights);
    std::array<int, NUM_LANDSCAPE_GROUNDS> ChooseLayers(LandscapeKind kind); //!< Adds grounds to the map if there's room; -1: nothing fits
    static void LiftPlayer();

    TerrainSculptor&     m_sculptor;
    TerrainPainter&      m_painter;
    TerrainRiverBuilder& m_river_builder;

    std::array<LandscapeSettings, static_cast<int>(LandscapeKind::COUNT)> m_settings;
    std::unique_ptr<Job> m_job;
    std::unique_ptr<Job> m_preview_job;
    LandscapeSettings    m_preview_settings;
    Area                 m_preview_area;
    Picture              m_preview;
    int                  m_applied_state = -1; //!< Of the history
    Area                 m_drawn_area;
    Ogre::Vector2        m_drag_start = Ogre::Vector2::ZERO;
    bool                 m_is_dragging = false;
};

/// @} // addtogroup Terrain

} // namespace RoR
