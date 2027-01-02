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

#include "LandscapeGenerator.h"

#include <OgreMath.h>
#include <OgreVector.h>

#include <algorithm>
#include <cmath>
#include <random>

using namespace RoR;
using Ogre::Math;

static const float TWO_PI = 6.2831853f;
static const float LARGEST_DISTANCE = 1e8f; // Squared, in cells

// ------------------------------------
// Noise

static float GetRandom(int x, int z, uint32_t seed)
{
    uint32_t h = static_cast<uint32_t>(x) * 73856093u ^ static_cast<uint32_t>(z) * 19349663u ^ seed * 83492791u;
    h = (h ^ (h >> 13)) * 1274126177u;
    h ^= h >> 16;
    return (h & 0xFFFFFFu) / 16777215.f;
}

/// From 0 at `from` to 1 at `to`
static float Fade(float from, float to, float x)
{
    x = Math::Clamp((x - from) / (to - from), 0.f, 1.f);
    return x * x * (3.f - 2.f * x);
}

/// Perlin noise, about -1 to 1
static float GetNoise(float x, float z, uint32_t seed)
{
    const int column = static_cast<int>(std::floor(x)), row = static_cast<int>(std::floor(z));
    const float in_x = x - column, in_z = z - row;
    auto get_corner = [&](int c, int r)
    {
        const float angle = GetRandom(column + c, row + r, seed) * TWO_PI;
        return std::cos(angle) * (in_x - c) + std::sin(angle) * (in_z - r);
    };
    auto smooth = [](float t) { return t * t * t * (t * (t * 6.f - 15.f) + 10.f); };
    const float u = smooth(in_x), v = smooth(in_z);
    return 1.5f * Math::lerp(Math::lerp(get_corner(0, 0), get_corner(1, 0), u), Math::lerp(get_corner(0, 1), get_corner(1, 1), u), v);
}

/// To the next layer: twice as fine, and turned so that no grid shows
static void RefineAndTurn(float& x, float& z)
{
    const float new_x = (x * 0.8f - z * 0.6f) * 2.04f;
    z = (x * 0.6f + z * 0.8f) * 2.04f;
    x = new_x;
}

static float GetLayeredNoise(float x, float z, int layers, uint32_t seed, float gain = 0.5f)
{
    float share = 1.f, sum = 0.f, total = 0.f;
    for (int i = 0; i < layers; i++)
    {
        sum += share * GetNoise(x, z, seed + i);
        total += share;
        share *= gain;
        RefineAndTurn(x, z);
    }
    return sum / total;
}

/// 0 - 1, sharp at the top. Small ridges only where there are large ones
static float GetRidges(float x, float z, int layers, uint32_t seed)
{
    float share = 0.5f, sum = 0.f, total = 0.f, weight = 1.f;
    for (int i = 0; i < layers; i++)
    {
        float ridge = 1.f - std::abs(GetNoise(x, z, seed + i));
        ridge = ridge * ridge * weight;
        weight = Math::Clamp(ridge * 1.8f, 0.f, 1.f);
        sum += ridge * share;
        total += share;
        share *= 0.5f;
        RefineAndTurn(x, z);
    }
    return sum / total;
}

// ------------------------------------
// Shapes, 0 to about 1

/// 0 = plain, 1 = mountains
static float GetMountainCover(float x, float z, LandscapeSettings const& s, uint32_t seed)
{
    const float middle = -0.5f + 1.375f * Math::Clamp(s.plains, 0.f, 0.9f);
    return Fade(middle - 0.33f, middle + 0.33f, GetLayeredNoise(x / (s.width * 1.4f), z / (s.width * 1.4f), 2, seed + 70));
}

static float GetMountains(float x, float z, LandscapeSettings const& s, uint32_t seed)
{
    const float bend = s.width * 0.17f, bend_length = s.width * 0.7f;
    const float bent_x = x + bend * GetLayeredNoise(x / bend_length, z / bend_length, 3, seed + 30);
    const float bent_z = z + bend * GetLayeredNoise(x / bend_length, z / bend_length, 3, seed + 40);
    const float at_x = bent_x / s.width, at_z = bent_z / s.width;
    const float sharpness = Math::Clamp(s.ridges * 1.4f, 0.f, 1.f);
    float shape = 0.f;
    if (sharpness > 0.f) { shape += sharpness * (0.09f + GetRidges(at_x, at_z, 7, seed)); }
    if (sharpness < 1.f) { shape += (1.f - sharpness) * Math::Clamp(0.48f + 0.85f * GetLayeredNoise(at_x, at_z, 5, seed + 15, 0.42f), 0.f, 1.2f); }
    const float foothills = 0.03f + 0.04f * GetLayeredNoise(x / (s.width * 0.33f), z / (s.width * 0.33f), 3, seed + 9);
    return foothills + shape * Math::lerp(0.06f, 1.f, GetMountainCover(x, z, s, seed));
}

/// Flat on the side where the wind comes from, steep on the other one
static float GetDunes(float x, float z, LandscapeSettings const& s, uint32_t seed)
{
    static const float CREST = 0.72f; // Where between two valleys

    const float bend_length = s.width * 1.6f;
    const float along = x * 0.94f + z * 0.34f + s.width * 0.3f * GetLayeredNoise(x / bend_length, z / bend_length, 2, seed + 30);
    const float beside = -x * 0.34f + z * 0.94f;
    auto get_wave = [&](float length, uint32_t pattern)
    {
        const float place = along / length + 1.1f * GetLayeredNoise(beside / (s.width * 2.f), along / (s.width * 4.3f), 2, pattern);
        const float part = place - std::floor(place);
        return (part < CREST) ? Fade(0.f, CREST, part) : 1.f - Fade(CREST, 1.f, part);
    };
    const float strength = Math::Clamp(1.f - s.plains + 0.9f * GetLayeredNoise(x / (s.width * 1.9f), z / (s.width * 1.9f), 2, seed + 5), 0.f, 1.2f);
    return 0.1f + strength * (0.75f * get_wave(s.width, seed) + 0.17f * get_wave(s.width * 0.35f, seed + 60))
        + 0.12f * GetLayeredNoise(x / (s.width * 2.9f), z / (s.width * 2.9f), 2, seed + 8);
}

/// Flat tops and floors, with steps of hard rock between
static float GetCanyon(float x, float z, LandscapeSettings const& s, uint32_t seed)
{
    static const float STEPS = 5.f;

    const float bend = s.width * 0.145f, bend_length = s.width * 0.4f;
    const float bent_x = x + bend * GetLayeredNoise(x / bend_length, z / bend_length, 4, seed + 30);
    const float bent_z = z + bend * GetLayeredNoise(x / bend_length, z / bend_length, 4, seed + 40);
    const float from_valley = std::abs(GetLayeredNoise(bent_x / s.width, bent_z / s.width, 3, seed));
    const float floor_width = s.plains * 0.13f;
    float height = 0.8f * Fade(floor_width, floor_width + 0.26f, from_valley) + 0.2f * Fade(0.2f, 0.6f, from_valley)
        + 0.05f * GetLayeredNoise(x / (s.width * 0.12f), z / (s.width * 0.12f), 4, seed + 3);
    const float step = std::floor(height * STEPS);
    const float stepped = (step + Fade(0.55f, 0.95f, height * STEPS - step)) / STEPS;
    return 0.06f + 0.85f * stepped + 0.15f * height + 0.018f * GetLayeredNoise(x / (s.width * 0.05f), z / (s.width * 0.05f), 3, seed + 4);
}

static float GetShape(float x, float z, LandscapeSettings const& s, uint32_t seed)
{
    switch (s.kind)
    {
    case LandscapeKind::DUNES:  return GetDunes(x, z, s, seed);
    case LandscapeKind::CANYON: return GetCanyon(x, z, s, seed);
    default:                    return GetMountains(x, z, s, seed);
    }
}

// ------------------------------------
// Erosion. Here the heights are in cells, so slopes are what they look like

/// Material slides down where it's steeper than `max_slope`
static void Slide(std::vector<float>& heights, int columns, int rows, int passes, float max_slope, std::atomic<bool> const& is_cancelled)
{
    std::vector<float> changes(heights.size());
    for (int pass = 0; pass < passes && !is_cancelled; pass++)
    {
        std::fill(changes.begin(), changes.end(), 0.f);
        for (int row = 1; row < rows - 1; row++)
        {
            for (int column = 1; column < columns - 1; column++)
            {
                const int here = row * columns + column;
                int lowest = here;
                for (int other : { here - 1, here + 1, here - columns, here + columns })
                {
                    if (heights[other] < heights[lowest]) { lowest = other; }
                }
                const float excess = heights[here] - heights[lowest] - max_slope;
                if (excess > 0.f)
                {
                    changes[here] -= excess * 0.25f;
                    changes[lowest] += excess * 0.25f;
                }
            }
        }
        for (size_t i = 0; i < heights.size(); i++) { heights[i] += changes[i]; }
    }
}

/// Each drop of rain runs downhill. It takes material along where it's fast and leaves it where it gets slow
static void Rain(std::vector<float>& heights, int columns, int rows, int drops, float strength, uint32_t seed, std::atomic<bool> const& is_cancelled)
{
    static const int   BORDER = 4, RADIUS = 3, MAX_STEPS = 90;
    static const float INERTIA = 0.08f, CAPACITY = 3.5f, SPEED_OF_CHANGE = 0.3f, EVAPORATION = 0.985f, GRAVITY = 0.9f, MAX_SPEED = 6.f;

    if (columns < BORDER * 4 || rows < BORDER * 4)
        return;

    struct Brush { int offset; float share; };
    std::vector<Brush> brush; // Digging at a single place would make holes
    float total = 0.f;
    for (int row = -RADIUS; row <= RADIUS; row++)
    {
        for (int column = -RADIUS; column <= RADIUS; column++)
        {
            const float share = RADIUS - std::sqrt(static_cast<float>(row * row + column * column));
            if (share <= 0.f)
                continue;
            brush.push_back({ row * columns + column, share });
            total += share;
        }
    }
    for (Brush& part : brush) { part.share /= total; }

    std::mt19937 random(seed);
    auto get_random = [&random](float limit) { return static_cast<float>(random()) / 4294967296.f * limit; }; // The same with every compiler
    for (int drop = 0; drop < drops; drop++)
    {
        if (drop % 1024 == 0 && is_cancelled)
            return;

        float x = BORDER + get_random(static_cast<float>(columns - 2 * BORDER - 2)), z = BORDER + get_random(static_cast<float>(rows - 2 * BORDER - 2));
        float way_x = 0.f, way_z = 0.f, speed = 1.f, water = 1.f, load = 0.f;
        for (int step = 0; step < MAX_STEPS; step++)
        {
            const int column = static_cast<int>(x), row = static_cast<int>(z), here = row * columns + column;
            const float u = x - column, v = z - row;
            const float a = heights[here], b = heights[here + 1], c = heights[here + columns], d = heights[here + columns + 1];
            way_x = way_x * INERTIA - ((b - a) * (1.f - v) + (d - c) * v) * (1.f - INERTIA);
            way_z = way_z * INERTIA - ((c - a) * (1.f - u) + (d - b) * u) * (1.f - INERTIA);
            const float length = std::sqrt(way_x * way_x + way_z * way_z);
            if (length < 1e-5f)
                break;
            way_x /= length;
            way_z /= length;
            x += way_x;
            z += way_z;
            if (!(x >= BORDER && z >= BORDER && x < columns - BORDER - 1 && z < rows - BORDER - 1))
                break;

            const int next_column = static_cast<int>(x), next_row = static_cast<int>(z), next = next_row * columns + next_column;
            const float next_u = x - next_column, next_v = z - next_row;
            const float height = Math::lerp(Math::lerp(a, b, u), Math::lerp(c, d, u), v);
            const float next_height = Math::lerp(Math::lerp(heights[next], heights[next + 1], next_u),
                Math::lerp(heights[next + columns], heights[next + columns + 1], next_u), next_v);
            const float rise = next_height - height;
            const float capacity = std::max(-rise, 0.01f) * speed * water * CAPACITY * strength;
            if (rise > 0.f || load > capacity)
            {
                const float left = (rise > 0.f) ? std::min(rise, load) : (load - capacity) * SPEED_OF_CHANGE;
                load -= left;
                heights[here] += left * (1.f - u) * (1.f - v);
                heights[here + 1] += left * u * (1.f - v);
                heights[here + columns] += left * (1.f - u) * v;
                heights[here + columns + 1] += left * u * v;
            }
            else
            {
                const float taken = std::min((capacity - load) * SPEED_OF_CHANGE, -rise);
                for (Brush const& part : brush) { heights[here + part.offset] -= taken * part.share; }
                load += taken;
            }
            speed = std::min(std::sqrt(std::max(0.01f, speed * speed - rise * 2.f * GRAVITY)), MAX_SPEED);
            water *= EVAPORATION;
        }
    }
}

// ------------------------------------
// Grounds

typedef std::array<float, NUM_LANDSCAPE_GROUNDS> Shares;

/// Covers what was there before
static void Cover(Shares& shares, LandscapeGround ground, float share)
{
    for (float& other : shares) { other *= 1.f - share; }
    shares[static_cast<int>(ground)] += share;
}

/// @param height 0 - 1
/// @param flatness Y of the normal
static Shares GetShares(LandscapeSettings const& s, float x, float z, float height, float flatness, uint32_t seed)
{
    Shares shares = {};
    const float noise = GetLayeredNoise(x / 60.f, z / 60.f, 4, seed + 900), steep = 1.f - flatness;
    auto set = [&shares](LandscapeGround ground) { shares[static_cast<int>(ground)] = 1.f; };
    switch (s.kind)
    {
    case LandscapeKind::DUNES:
        set(LandscapeGround::SAND);
        break;

    case LandscapeKind::CANYON:
        set(LandscapeGround::CLAY);
        Cover(shares, LandscapeGround::SAND, 0.15f + 0.5f * Fade(-0.3f, 0.3f, noise));
        Cover(shares, LandscapeGround::DRY_GRASS, 0.5f * Fade(0.1f, 0.4f, noise) * (1.f - Fade(0.02f, 0.08f, steep)));
        Cover(shares, LandscapeGround::ROCK, Fade(0.08f, 0.24f, steep));
        break;

    default:
    {
        const bool has_snow = s.kind == LandscapeKind::MOUNTAINS;
        const float level = height + noise * 0.065f;
        set(LandscapeGround::GRASS);
        Cover(shares, LandscapeGround::DRY_GRASS, 0.75f * Fade(-0.05f, 0.45f, noise));
        const float forest = Fade(0.05f, 0.33f, GetLayeredNoise(x / 190.f, z / 190.f, 3, seed + 70));
        Cover(shares, LandscapeGround::FOREST, has_snow ? 0.8f * forest * (1.f - Fade(0.32f, 0.42f, level)) : 0.45f * forest);
        if (has_snow)
        {
            Cover(shares, LandscapeGround::DRY_GRASS, 0.7f * Fade(0.29f, 0.43f, level));
            Cover(shares, LandscapeGround::SCREE, Fade(0.14f, 0.24f, steep + noise * 0.05f));
        }
        Cover(shares, LandscapeGround::ROCK, has_snow ? Fade(0.22f, 0.34f, steep + noise * 0.05f) : Fade(0.12f, 0.22f, steep + noise * 0.05f));
        if (has_snow)
        {
            Cover(shares, LandscapeGround::SNOW, Fade(0.58f, 0.68f, level) * (1.f - Fade(0.3f, 0.42f, steep + noise * 0.06f)));
        }
    }
    }
    return shares;
}

std::vector<LandscapeGround> RoR::GetLandscapeGrounds(LandscapeKind kind)
{
    switch (kind)
    {
    case LandscapeKind::DUNES:  return { LandscapeGround::SAND };
    case LandscapeKind::CANYON: return { LandscapeGround::CLAY, LandscapeGround::SAND, LandscapeGround::DRY_GRASS, LandscapeGround::ROCK };
    case LandscapeKind::HILLS:  return { LandscapeGround::GRASS, LandscapeGround::DRY_GRASS, LandscapeGround::FOREST, LandscapeGround::ROCK };
    default:                    return { LandscapeGround::GRASS, LandscapeGround::DRY_GRASS, LandscapeGround::FOREST, LandscapeGround::SCREE,
                                         LandscapeGround::ROCK, LandscapeGround::SNOW };
    }
}

// ------------------------------------

LandscapeSettings LandscapeSettings::GetUsual(LandscapeKind kind)
{
    LandscapeSettings s;
    s.kind = kind;
    switch (kind)
    {
    case LandscapeKind::HILLS:  s.height = 120.f; s.width = 520.f; s.plains = 0.2f; s.ridges = 0.1f; s.erosion = 0.35f; break;
    case LandscapeKind::DUNES:  s.height = 40.f;  s.width = 210.f; s.plains = 0.2f; break;
    case LandscapeKind::CANYON: s.height = 155.f; s.width = 760.f; s.plains = 0.3f; s.erosion = 0.3f; break;
    default: break; // As it is
    }
    return s;
}

Landscape RoR::GenerateLandscape(LandscapeSettings const& settings, LandscapeGrid const& grid, std::atomic<bool> const& is_cancelled)
{
    static const float SLOPE_OF_ROCK = 1.35f, SLOPE_OF_SAND = 0.62f; // Height per length
    static const float DROPS_PER_CELL = 0.3f;
    static const float USUAL_CELL = 2.f; // Meters. In larger ones the channels would be too wide

    Landscape landscape;
    landscape.kind = settings.kind;
    landscape.grid = grid;
    std::vector<float>& heights = landscape.heights;
    heights.resize(grid.GetCount());
    const uint32_t seed = static_cast<uint32_t>(settings.variant) * 1009u + static_cast<uint32_t>(settings.kind) * 131u;
    for (int row = 0; row < grid.rows; row++)
    {
        if (is_cancelled)
            return landscape;
        for (int column = 0; column < grid.columns; column++)
        {
            heights[static_cast<size_t>(row) * grid.columns + column] = GetShape(grid.left + column * grid.cell, grid.top + row * grid.cell, settings, seed);
        }
    }

    auto scale_to = [&heights](float wanted)
    {
        const auto range = std::minmax_element(heights.begin(), heights.end());
        const float lowest = *range.first, factor = wanted / std::max(*range.second - lowest, 0.001f);
        for (float& height : heights) { height = (height - lowest) * factor; }
    };
    if (heights.empty())
        return landscape;
    scale_to(settings.height / grid.cell);
    if (settings.HasErosion() && settings.erosion > 0.f)
    {
        const float strength = settings.erosion * 1.25f * std::min(1.f, std::sqrt(USUAL_CELL / grid.cell));
        const int drops = static_cast<int>(heights.size() * DROPS_PER_CELL);
        Rain(heights, grid.columns, grid.rows, drops * 4 / 5, strength, seed, is_cancelled);
        if (settings.kind == LandscapeKind::MOUNTAINS) { Slide(heights, grid.columns, grid.rows, 12, SLOPE_OF_ROCK, is_cancelled); }
        Rain(heights, grid.columns, grid.rows, drops / 5, strength * 0.5f, seed + 1, is_cancelled);
    }
    if (settings.kind == LandscapeKind::DUNES) { Slide(heights, grid.columns, grid.rows, 60, SLOPE_OF_SAND, is_cancelled); }
    scale_to(settings.height);

    std::vector<LandscapeGround> const grounds = GetLandscapeGrounds(settings.kind);
    for (LandscapeGround ground : grounds) { landscape.grounds[static_cast<int>(ground)].resize(heights.size()); }
    for (int row = 0; row < grid.rows; row++)
    {
        if (is_cancelled)
            return landscape;
        for (int column = 0; column < grid.columns; column++)
        {
            const size_t here = static_cast<size_t>(row) * grid.columns + column;
            const size_t left = here - (column > 0 ? 1 : 0), right = here + (column < grid.columns - 1 ? 1 : 0);
            const size_t above = here - (row > 0 ? grid.columns : 0), below = here + (row < grid.rows - 1 ? grid.columns : 0);
            const Ogre::Vector3 normal = Ogre::Vector3(heights[left] - heights[right], 2.f * grid.cell, heights[above] - heights[below]).normalisedCopy();
            const Shares shares = GetShares(settings, grid.left + column * grid.cell, grid.top + row * grid.cell, heights[here] / settings.height, normal.y, seed);
            for (LandscapeGround ground : grounds)
            {
                landscape.grounds[static_cast<int>(ground)][here] = static_cast<uint8_t>(shares[static_cast<int>(ground)] * 255.f + 0.5f);
            }
        }
    }
    return landscape;
}

std::vector<uint8_t> RoR::DrawLandscape(Landscape const& landscape)
{
    static const float COLOURS[NUM_LANDSCAPE_GROUNDS][3] = { // In the order of `LandscapeGround`
        { 96.f, 124.f, 58.f }, { 156.f, 146.f, 88.f }, { 62.f, 76.f, 42.f }, { 138.f, 131.f, 122.f },
        { 118.f, 113.f, 108.f }, { 238.f, 242.f, 247.f }, { 212.f, 184.f, 130.f }, { 184.f, 116.f, 76.f } };
    static const Ogre::Vector3 LIGHT = Ogre::Vector3(-0.55f, 0.62f, -0.55f).normalisedCopy();

    LandscapeGrid const& grid = landscape.grid;
    std::vector<uint8_t> pixels(grid.GetCount() * 3);
    for (size_t i = 0; i < grid.GetCount(); i++)
    {
        const int column = static_cast<int>(i % grid.columns), row = static_cast<int>(i / grid.columns);
        const size_t left = i - (column > 0 ? 1 : 0), right = i + (column < grid.columns - 1 ? 1 : 0);
        const size_t above = i - (row > 0 ? grid.columns : 0), below = i + (row < grid.rows - 1 ? grid.columns : 0);
        const Ogre::Vector3 normal = Ogre::Vector3(landscape.heights[left] - landscape.heights[right], 2.f * grid.cell,
            landscape.heights[above] - landscape.heights[below]).normalisedCopy();
        const float light = 0.3f + 1.15f * std::max(0.f, normal.dotProduct(LIGHT));
        for (int channel = 0; channel < 3; channel++)
        {
            float value = 0.f;
            for (int ground = 0; ground < NUM_LANDSCAPE_GROUNDS; ground++)
            {
                if (!landscape.grounds[ground].empty()) { value += COLOURS[ground][channel] * landscape.grounds[ground][i] / 255.f; }
            }
            pixels[i * 3 + channel] = static_cast<uint8_t>(Math::Clamp(value * light, 0.f, 255.f));
        }
    }
    return pixels;
}

// ------------------------------------

/// Calls `get_value(index)` for the four places around
template <class GetValue>
static float Interpolate(LandscapeGrid const& grid, float x, float z, GetValue get_value)
{
    const float at_x = Math::Clamp((x - grid.left) / grid.cell, 0.f, grid.columns - 1.001f), at_z = Math::Clamp((z - grid.top) / grid.cell, 0.f, grid.rows - 1.001f);
    const int column = static_cast<int>(at_x), row = static_cast<int>(at_z);
    const size_t here = static_cast<size_t>(row) * grid.columns + column;
    return Math::lerp(Math::lerp(get_value(here), get_value(here + 1), at_x - column),
        Math::lerp(get_value(here + grid.columns), get_value(here + grid.columns + 1), at_x - column), at_z - row);
}

float RoR::SampleGrid(LandscapeGrid const& grid, std::vector<float> const& values, float x, float z)
{
    return Interpolate(grid, x, z, [&values](size_t i) { return values[i]; });
}

float Landscape::GetGroundShare(LandscapeGround ground, float x, float z) const
{
    std::vector<uint8_t> const& shares = grounds[static_cast<int>(ground)];
    return shares.empty() ? 0.f : Interpolate(grid, x, z, [&shares](size_t i) { return shares[i] / 255.f; });
}

float Landscape::GetHeight(float x, float z) const
{
    // Catmull-Rom, straight lines between the places would show as facets
    const float at_x = Math::Clamp((x - grid.left) / grid.cell, 0.f, grid.columns - 1.001f), at_z = Math::Clamp((z - grid.top) / grid.cell, 0.f, grid.rows - 1.001f);
    const int column = static_cast<int>(at_x), row = static_cast<int>(at_z);
    auto get_weights = [](float t)
    {
        return std::array<float, 4>{ { ((-0.5f * t + 1.f) * t - 0.5f) * t, (1.5f * t - 2.5f) * t * t + 1.f, ((-1.5f * t + 2.f) * t + 0.5f) * t, (0.5f * t - 0.5f) * t * t } };
    };
    const std::array<float, 4> weights_x = get_weights(at_x - column), weights_z = get_weights(at_z - row);
    float height = 0.f;
    for (int r = 0; r < 4; r++)
    {
        const size_t start = static_cast<size_t>(Math::Clamp(row + r - 1, 0, grid.rows - 1)) * grid.columns;
        for (int c = 0; c < 4; c++) { height += heights[start + Math::Clamp(column + c - 1, 0, grid.columns - 1)] * weights_x[c] * weights_z[r]; }
    }
    return height;
}

/// Felzenszwalb and Huttenlocher: the lowest one of the parabolas which stand on each place
/// @param squares In cells. Of the distance along the other axis before, of the whole distance afterwards
static void CombineDistances(std::vector<float>& squares, std::vector<int>& lowest, std::vector<float>& borders)
{
    const int count = static_cast<int>(squares.size());
    const std::vector<float> before = squares;
    lowest.assign(count, 0);
    borders.assign(count + 1, 0.f);
    int last = 0;
    borders[0] = -LARGEST_DISTANCE;
    borders[1] = LARGEST_DISTANCE;
    for (int i = 1; i < count; i++)
    {
        auto get_border = [&](int other) { return ((before[i] + static_cast<float>(i) * i) - (before[other] + static_cast<float>(other) * other)) / (2.f * (i - other)); };
        float border = get_border(lowest[last]);
        while (last > 0 && border <= borders[last]) { border = get_border(lowest[--last]); }
        last++;
        lowest[last] = i;
        borders[last] = border;
        borders[last + 1] = LARGEST_DISTANCE;
    }
    for (int i = 0, part = 0; i < count; i++)
    {
        while (borders[part + 1] < i) { part++; }
        squares[i] = static_cast<float>(i - lowest[part]) * (i - lowest[part]) + before[lowest[part]];
    }
}

std::vector<float> RoR::ComputeDistances(LandscapeGrid const& grid, std::vector<uint8_t> const& marks)
{
    std::vector<float> distances(marks.size()), line, borders;
    std::vector<int> lowest;
    for (size_t i = 0; i < marks.size(); i++) { distances[i] = marks[i] ? 0.f : LARGEST_DISTANCE; }
    auto combine = [&](size_t start, int count, int step)
    {
        line.resize(count);
        for (int i = 0; i < count; i++) { line[i] = distances[start + static_cast<size_t>(i) * step]; }
        CombineDistances(line, lowest, borders);
        for (int i = 0; i < count; i++) { distances[start + static_cast<size_t>(i) * step] = line[i]; }
    };
    for (int column = 0; column < grid.columns; column++) { combine(column, grid.rows, grid.columns); }
    for (int row = 0; row < grid.rows; row++) { combine(static_cast<size_t>(row) * grid.columns, grid.columns, 1); }
    for (float& distance : distances) { distance = std::sqrt(distance) * grid.cell; }
    return distances;
}

void RoR::BlurGrid(LandscapeGrid const& grid, std::vector<float>& values, int radius)
{
    std::vector<float> line;
    auto blur = [&](size_t start, int count, int step)
    {
        line.resize(count);
        for (int i = 0; i < count; i++) { line[i] = values[start + static_cast<size_t>(i) * step]; }
        auto get = [&](int i) { return line[Math::Clamp(i, 0, count - 1)]; };
        float sum = 0.f;
        for (int i = -radius; i <= radius; i++) { sum += get(i); }
        for (int i = 0; i < count; i++)
        {
            values[start + static_cast<size_t>(i) * step] = sum / (2 * radius + 1);
            sum += get(i + radius + 1) - get(i - radius);
        }
    };
    for (int pass = 0; pass < 2; pass++)
    {
        for (int column = 0; column < grid.columns; column++) { blur(column, grid.rows, grid.columns); }
        for (int row = 0; row < grid.rows; row++) { blur(static_cast<size_t>(row) * grid.columns, grid.columns, 1); }
    }
}
