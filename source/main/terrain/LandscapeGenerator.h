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
/// @brief Computes hills, mountains, dunes and canyons (terrain editor).

#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace RoR {

/// @addtogroup Terrain
/// @{

enum class LandscapeKind { HILLS, MOUNTAINS, DUNES, CANYON, COUNT };

struct LandscapeSettings
{
    static constexpr float SMALLEST_HEIGHT = 10.f, LARGEST_HEIGHT = 800.f;
    static constexpr float SMALLEST_WIDTH = 60.f, LARGEST_WIDTH = 3000.f;

    LandscapeKind kind = LandscapeKind::MOUNTAINS;
    float height = 430.f; //!< Meters, of the highest place above the lowest one
    float width = 720.f;  //!< Meters, from one mountain to the next
    float plains = 0.4f;  //!< 0 - 1, how much of it is flat
    float ridges = 0.7f;  //!< 0 - 1, sharp instead of round. Only hills and mountains
    float erosion = 0.8f; //!< 0 - 1, channels dug by water, and what it leaves further down. Not for dunes
    int   variant = 1;    //!< Another landscape

    static LandscapeSettings GetUsual(LandscapeKind kind);
    bool HasRidges() const { return kind == LandscapeKind::HILLS || kind == LandscapeKind::MOUNTAINS; }
    bool HasErosion() const { return kind != LandscapeKind::DUNES; }
};

enum class LandscapeGround { GRASS, DRY_GRASS, FOREST, SCREE, ROCK, SNOW, SAND, CLAY, COUNT };
static constexpr int NUM_LANDSCAPE_GROUNDS = static_cast<int>(LandscapeGround::COUNT);

/// Which ones occur
std::vector<LandscapeGround> GetLandscapeGrounds(LandscapeKind kind);

/// Places in the world in rows and columns
struct LandscapeGrid
{
    float left = 0.f, top = 0.f; //!< World X, Z of the first column and row
    float cell = 1.f;            //!< Meters
    int   columns = 0, rows = 0;

    size_t GetCount() const { return static_cast<size_t>(columns) * rows; }
};

struct Landscape
{
    LandscapeKind      kind = LandscapeKind::MOUNTAINS;
    LandscapeGrid      grid;
    std::vector<float> heights; //!< Above its lowest place, row by row
    std::array<std::vector<uint8_t>, NUM_LANDSCAPE_GROUNDS> grounds; //!< Share of each one, together 255; empty if it doesn't occur

    /// Without steps between the places of the grid
    float GetHeight(float x, float z) const;
    float GetGroundShare(LandscapeGround ground, float x, float z) const; //!< 0 - 1
};

/// May take seconds, for another thread. Mostly the same at the same place whatever the grid; only the channels depend on it
/// @param is_cancelled Checked from time to time, the result is useless then
Landscape GenerateLandscape(LandscapeSettings const& settings, LandscapeGrid const& grid, std::atomic<bool> const& is_cancelled);

/// From above, with light from the upper left. RGB, row by row
std::vector<uint8_t> DrawLandscape(Landscape const& landscape);

/// Meters to the nearest marked place, row by row
std::vector<float> ComputeDistances(LandscapeGrid const& grid, std::vector<uint8_t> const& marks);

void BlurGrid(LandscapeGrid const& grid, std::vector<float>& values, int radius);

/// A bilinear sample; outside of the grid the nearest place counts
float SampleGrid(LandscapeGrid const& grid, std::vector<float> const& values, float x, float z);

/// @} // addtogroup Terrain

} // namespace RoR
