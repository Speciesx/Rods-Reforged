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

#include "GroundDeformation.h"

#include "ApproxMath.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>

using namespace RoR;

static const float SINK_TIME = 0.1f;        //!< Seconds, a fast wheel is gone before the ground has given way
static const float GIVE = 0.03f;            //!< Meters, how far something digs below itself at once. It has to follow first
static const float MAX_SINK_SPEED = 0.6f;   //!< Meters per second
static const float CUT_STEEPNESS = 4.f;     //!< Of the ground in front of something which cuts into it
static const float CUT_AHEAD = 0.25f;       //!< Meters, it must be gone before the vehicle gets there
static const float EDGE = 0.08f;            //!< Meters, blades aren't thicker
static const float ROUND_EDGE = 0.4f;       //!< Meters, how far the edges of deep holes are rounded
static const float MIN_STEEPNESS = 0.75f;   //!< Of walls, as a part of the one of the soil

// ----------------------------------------------------------------------------
// Soils

/// Not just as a part of another one, like in "office". Also in file names: "pbr_ice.dds"
static bool HasWord(std::string const& text, std::string const& word)
{
    auto is_letter = [&text](size_t pos) { return pos < text.size() && std::isalpha(static_cast<unsigned char>(text[pos])) != 0; };
    for (size_t pos = text.find(word); pos != std::string::npos; pos = text.find(word, pos + 1))
    {
        if (!is_letter(pos + word.size()) && (pos == 0 || !is_letter(pos - 1)))
            return true;
    }
    return false;
}

SoilProperties SoilProperties::FromName(std::string const& name, bool& is_known)
{
    struct Kind
    {
        const char* word;
        float max_depth, stiffness, exponent, slope, digging, bulge, dirt, stickiness;
        float colour[3];
        bool is_wet_only;
    };
    // The first match counts. Depths are those for the usual setting, see `Terrain::GetSoilAt()`.
    // Those with a high exponent have a firm layer on top or below: heavy vehicles hardly sink in deeper.
    // The others have the size of those measured for real ground, see Wong, "Theory of Ground Vehicles".
    static const Kind KINDS[] = {
        { "asphalt" }, { "tarmac" }, { "concrete" }, { "cobble" }, { "pave" }, { "rock" }, { "stone" }, { "metal" },
        { "mud",    0.50f,  576.f, 1.25f, 78.f, 0.32f, 0.50f, 0.35f, 1.00f, { 0.27f, 0.21f, 0.14f }, false },
        { "swamp",  0.50f,  576.f, 1.25f, 78.f, 0.32f, 0.50f, 0.35f, 1.00f, { 0.24f, 0.20f, 0.14f }, false },
        { "snow",   0.50f,  250.f, 1.4f, 75.f, 0.26f, 0.12f, 0.00f, 0.10f, { 0.90f, 0.92f, 0.96f }, false },
        { "wetsand", 0.20f, 4000.f, 1.3f, 60.f, 0.14f, 0.35f, 0.15f, 0.20f, { 0.45f, 0.37f, 0.27f }, false },
        { "sand",   0.45f, 1300.f, 1.1f, 34.f, 0.24f, 0.35f, 0.00f, 0.04f, { 0.62f, 0.52f, 0.38f }, false },
        { "beach",  0.45f, 1300.f, 1.1f, 34.f, 0.24f, 0.35f, 0.00f, 0.04f, { 0.62f, 0.52f, 0.38f }, false },
        { "dirt",   0.30f, 9500.f, 2.0f, 78.f, 0.18f, 0.45f, 0.50f, 0.55f, { 0.33f, 0.24f, 0.17f }, true },
        { "earth",  0.30f, 9500.f, 2.0f, 78.f, 0.18f, 0.45f, 0.50f, 0.55f, { 0.33f, 0.24f, 0.17f }, true },
        { "soil",   0.30f, 9500.f, 2.0f, 78.f, 0.18f, 0.45f, 0.50f, 0.55f, { 0.33f, 0.24f, 0.17f }, true },
        { "clay",   0.35f, 8000.f, 1.9f, 78.f, 0.20f, 0.50f, 0.50f, 0.90f, { 0.54f, 0.36f, 0.24f }, true },
        { "field",  0.30f, 9500.f, 2.0f, 78.f, 0.18f, 0.45f, 0.80f, 0.60f, { 0.31f, 0.23f, 0.15f }, true },
        { "forest", 0.24f, 32000.f, 2.2f, 78.f, 0.14f, 0.40f, 0.80f, 0.25f, { 0.29f, 0.21f, 0.13f }, true },
        { "moss",   0.24f, 24000.f, 2.2f, 78.f, 0.12f, 0.40f, 0.80f, 0.25f, { 0.24f, 0.21f, 0.13f }, true },
        { "autumn", 0.24f, 32000.f, 2.2f, 78.f, 0.14f, 0.40f, 0.80f, 0.25f, { 0.30f, 0.21f, 0.12f }, true },
        { "grass",  0.22f, 32000.f, 2.2f, 78.f, 0.12f, 0.40f, 1.00f, 0.20f, { 0.29f, 0.23f, 0.14f }, true },
        { "gravel", 0.10f, 1500.f, 0.9f, 38.f, 0.08f, 0.30f, 0.50f, 0.06f, { 0.42f, 0.39f, 0.35f }, true },
        { "pebble", 0.10f, 1500.f, 0.9f, 38.f, 0.08f, 0.30f, 0.50f, 0.06f, { 0.38f, 0.35f, 0.30f }, true },
        { "ballast", 0.08f, 1800.f, 0.9f, 40.f, 0.06f, 0.30f, 0.30f, 0.04f, { 0.34f, 0.31f, 0.28f }, true },
        { "scree",  0.10f, 1500.f, 0.9f, 38.f, 0.08f, 0.30f, 0.50f, 0.06f, { 0.42f, 0.40f, 0.37f }, true },
    };

    std::string lower_name = name;
    Ogre::StringUtil::toLowerCase(lower_name);
    SoilProperties soil;
    is_known = lower_name == "hard" || HasWord(lower_name, "ice");
    if (is_known)
        return soil;
    for (Kind const& kind : KINDS)
    {
        if (lower_name.find(kind.word) != std::string::npos)
        {
            is_known = true;
            if (kind.max_depth > 0.f)
            {
                soil.SetDepth(kind.max_depth);
                soil.stiffness = kind.stiffness;
                soil.exponent = kind.exponent;
                soil.slope = kind.slope;
                soil.digging = kind.digging;
                soil.bulge = kind.bulge;
                soil.dirt = kind.dirt;
                soil.stickiness = kind.stickiness;
                soil.colour = Ogre::Vector3(kind.colour);
                soil.is_wet_only = kind.is_wet_only;
                soil.is_snow = std::strcmp(kind.word, "snow") == 0;
            }
            break;
        }
    }
    return soil;
}

void SoilProperties::ScaleDepth(float factor)
{
    max_depth = std::min(factor * max_depth, GroundDeformation::MAX_DEPTH);
    dig_depth = std::min(factor * dig_depth, GroundDeformation::MAX_DEPTH);
}

SoilProperties SoilProperties::WithWater(float wetness) const
{
    SoilProperties soil = *this;
    if (is_wet_only)
    {
        soil.max_depth *= wetness;
        soil.dig_depth *= wetness;
        soil.stiffness /= std::max(wetness, 0.05f);
        soil.digging *= wetness;
        soil.stickiness *= wetness;
    }
    else
    {
        soil.stiffness *= 1.f - 0.25f * wetness;
        soil.stickiness = std::min(1.f, soil.stickiness * (1.f + 2.f * wetness)); // Wet sand sticks a bit
    }
    if (soil.max_depth < 0.01f)
    {
        soil.max_depth = 0.f;
    }
    if (soil.dig_depth < 0.01f)
    {
        soil.dig_depth = 0.f;
    }
    return soil;
}

SoilProperties SoilProperties::BelowSnow(float lying_snow) const
{
    const float DIG_FROZEN = 0.6f;
    const float DIG_SLOWER = 0.5f;

    const float frozen = is_snow ? 0.f : Ogre::Math::Clamp(2.f * lying_snow, 0.f, 1.f);
    SoilProperties soil = *this;
    soil.max_depth *= 1.f - frozen;
    soil.dig_depth *= 1.f - (1.f - DIG_FROZEN) * frozen;
    soil.digging *= 1.f - (1.f - DIG_SLOWER) * frozen;
    soil.is_wet_only = is_wet_only && frozen < 0.5f; // The wheels melt the snow
    return soil;
}

/// How far a hole of this depth reaches when its walls collapse
static float GetWidthOfWalls(SoilProperties const& soil, float depth)
{
    return depth / (MIN_STEEPNESS * std::tan(Ogre::Math::DegreesToRadians(soil.slope))) + std::min(depth, ROUND_EDGE);
}

float GroundDeformation::ComputeSinkage(SoilProperties const& soil, float pressure)
{
    if (soil.max_depth <= 0.f || pressure <= 0.f)
        return 0.f;
    return std::min(soil.max_depth, std::pow(pressure * 0.001f / soil.stiffness, 1.f / soil.exponent));
}

// ----------------------------------------------------------------------------
// Map

/// Division for the coordinates of tiles, also below 0
static int GetTileOf(int point)
{
    return (point >= 0) ? point / GroundDeformation::TILE : -((-point - 1) / GroundDeformation::TILE) - 1;
}

GroundDeformation::GroundDeformation(Ogre::Vector2 const& min, Ogre::Vector2 const& max):
    m_min(min),
    m_max(max)
{
}

GroundDeformation::Tile const* GroundDeformation::FindTile(int x, int z) const
{
    auto found = m_tiles.find(MakeKey(x, z));
    return (found != m_tiles.end()) ? &found->second : nullptr;
}

float GroundDeformation::GetHeightOfPoint(int x, int z) const
{
    const int tile_x = GetTileOf(x);
    const int tile_z = GetTileOf(z);
    Tile const* tile = this->FindTile(tile_x, tile_z);
    return (tile != nullptr) ? tile->heights[(z - tile_z * TILE) * TILE + (x - tile_x * TILE)] / UNITS : 0.f;
}

bool GroundDeformation::IsTouched(float x, float z) const
{
    if (m_tiles.empty() || !(x > m_min.x && x < m_max.x && z > m_min.y && z < m_max.y)) // Also if NaN
        return false;

    // Slopes are measured one point around
    const int min_x = GetTileOf(static_cast<int>(std::floor(x / POINT - 0.5f)) - 1);
    const int min_z = GetTileOf(static_cast<int>(std::floor(z / POINT - 0.5f)) - 1);
    const int max_x = GetTileOf(static_cast<int>(std::floor(x / POINT - 0.5f)) + 2);
    const int max_z = GetTileOf(static_cast<int>(std::floor(z / POINT - 0.5f)) + 2);
    return this->FindTile(min_x, min_z) != nullptr
        || (max_x != min_x && this->FindTile(max_x, min_z) != nullptr)
        || (max_z != min_z && this->FindTile(min_x, max_z) != nullptr)
        || (max_x != min_x && max_z != min_z && this->FindTile(max_x, max_z) != nullptr);
}

float GroundDeformation::GetDepth(float x, float z) const
{
    if (m_tiles.empty() || !(x > m_min.x && x < m_max.x && z > m_min.y && z < m_max.y)) // Also if NaN
        return 0.f;

    const float point_x = x / POINT - 0.5f;
    const float point_z = z / POINT - 0.5f;
    const int left = static_cast<int>(std::floor(point_x));
    const int top = static_cast<int>(std::floor(point_z));
    const float part_x = point_x - left;
    const float part_z = point_z - top;

    float corners[4];
    const int tile_x = GetTileOf(left);
    const int tile_z = GetTileOf(top);
    const int in_x = left - tile_x * TILE;
    const int in_z = top - tile_z * TILE;
    if (in_x < TILE - 1 && in_z < TILE - 1)
    {
        Tile const* tile = this->FindTile(tile_x, tile_z);
        if (tile == nullptr)
            return 0.f;
        int16_t const* heights = &tile->heights[in_z * TILE + in_x];
        corners[0] = heights[0] / UNITS;
        corners[1] = heights[1] / UNITS;
        corners[2] = heights[TILE] / UNITS;
        corners[3] = heights[TILE + 1] / UNITS;
    }
    else
    {
        corners[0] = this->GetHeightOfPoint(left, top);
        corners[1] = this->GetHeightOfPoint(left + 1, top);
        corners[2] = this->GetHeightOfPoint(left, top + 1);
        corners[3] = this->GetHeightOfPoint(left + 1, top + 1);
    }
    for (float& corner : corners)
    {
        corner = std::min(corner, 0.f); // Loose ground carries nothing
    }
    const float upper = corners[0] + (corners[1] - corners[0]) * part_x;
    const float lower = corners[2] + (corners[3] - corners[2]) * part_x;
    return -(upper + (lower - upper) * part_z);
}

bool GroundDeformation::Load(Ogre::Vector2 const& min, Ogre::Vector2 const& max)
{
    const int MAX_SIZE = 450; // Points, enough for a wheel in a hole of `MAX_DEPTH` in sand
    const float RIM = 2.f * TILE_SIZE; // The map ends there

    const Ogre::Vector2 low(std::max(min.x, m_min.x + RIM), std::max(min.y, m_min.y + RIM));
    const Ogre::Vector2 high(std::min(max.x, m_max.x - RIM), std::min(max.y, m_max.y - RIM));
    if (!(low.x < high.x && low.y < high.y))
        return false;

    m_area.min_x = static_cast<int>(std::floor(low.x / POINT));
    m_area.min_z = static_cast<int>(std::floor(low.y / POINT));
    m_area.size_x = static_cast<int>(std::floor(high.x / POINT)) - m_area.min_x + 1;
    m_area.size_z = static_cast<int>(std::floor(high.y / POINT)) - m_area.min_z + 1;
    if (m_area.size_x > MAX_SIZE || m_area.size_z > MAX_SIZE)
        return false;

    const size_t count = static_cast<size_t>(m_area.size_x) * m_area.size_z;
    m_area.heights.assign(count, 0.f);
    m_area.dirt.assign(count, 0.f);
    m_area.solid.assign(count, 0.f);
    for (int tile_z = GetTileOf(m_area.min_z); tile_z <= GetTileOf(m_area.min_z + m_area.size_z - 1); tile_z++)
    {
        for (int tile_x = GetTileOf(m_area.min_x); tile_x <= GetTileOf(m_area.min_x + m_area.size_x - 1); tile_x++)
        {
            Tile const* tile = this->FindTile(tile_x, tile_z);
            if (tile == nullptr)
                continue;
            const int first_x = std::max(m_area.min_x, tile_x * TILE);
            const int last_x = std::min(m_area.min_x + m_area.size_x, (tile_x + 1) * TILE) - 1;
            for (int z = std::max(m_area.min_z, tile_z * TILE); z < std::min(m_area.min_z + m_area.size_z, (tile_z + 1) * TILE); z++)
            {
                for (int x = first_x; x <= last_x; x++)
                {
                    const int index = (z - tile_z * TILE) * TILE + (x - tile_x * TILE);
                    m_area.Height(x, z) = tile->heights[index] / UNITS;
                    m_area.Dirt(x, z) = tile->dirt[index] / 255.f;
                    m_area.solid[(z - m_area.min_z) * m_area.size_x + (x - m_area.min_x)] = (tile->heights[index] - tile->loose[index]) / UNITS;
                }
            }
        }
    }
    return true;
}

void GroundDeformation::Store()
{
    m_use_counter++;
    for (int tile_z = GetTileOf(m_area.min_z); tile_z <= GetTileOf(m_area.min_z + m_area.size_z - 1); tile_z++)
    {
        for (int tile_x = GetTileOf(m_area.min_x); tile_x <= GetTileOf(m_area.min_x + m_area.size_x - 1); tile_x++)
        {
            auto found = m_tiles.find(MakeKey(tile_x, tile_z));
            bool is_changed = false;
            const int first_x = std::max(m_area.min_x, tile_x * TILE);
            const int last_x = std::min(m_area.min_x + m_area.size_x, (tile_x + 1) * TILE) - 1;
            for (int z = std::max(m_area.min_z, tile_z * TILE); z < std::min(m_area.min_z + m_area.size_z, (tile_z + 1) * TILE); z++)
            {
                for (int x = first_x; x <= last_x; x++)
                {
                    const int16_t height = static_cast<int16_t>(std::lround(Ogre::Math::Clamp(m_area.Height(x, z), -MAX_DEPTH, MAX_DEPTH) * UNITS));
                    const uint8_t dirt = static_cast<uint8_t>(std::lround(Ogre::Math::Clamp(m_area.Dirt(x, z), 0.f, 1.f) * 255.f));
                    if (found == m_tiles.end())
                    {
                        if (height == 0 && dirt == 0)
                            continue;
                        found = m_tiles.emplace(MakeKey(tile_x, tile_z), Tile()).first;
                        found->second.heights.resize(TILE * TILE, 0);
                        found->second.dirt.resize(TILE * TILE, 0);
                        found->second.loose.resize(TILE * TILE, 0);
                    }
                    const int index = (z - tile_z * TILE) * TILE + (x - tile_x * TILE);
                    const float solid = m_area.solid[(z - m_area.min_z) * m_area.size_x + (x - m_area.min_x)];
                    found->second.loose[index] = static_cast<uint16_t>(std::lround(Ogre::Math::Clamp(height / UNITS - solid, 0.f, 2.f * MAX_DEPTH) * UNITS));
                    if (found->second.heights[index] != height || found->second.dirt[index] != dirt)
                    {
                        found->second.heights[index] = height;
                        found->second.dirt[index] = dirt;
                        is_changed = true;
                    }
                }
            }
            if (found != m_tiles.end())
            {
                found->second.last_use = m_use_counter;
                if (is_changed) { found->second.version++; }
            }
        }
    }
}

void GroundDeformation::CleanUp(std::vector<Ogre::AxisAlignedBox> const& vehicles, bool all)
{
    if (m_tiles.empty() || (!all && m_tiles.size() < MAX_TILES))
        return;

    unsigned oldest_to_keep = m_use_counter + 1;
    if (!all)
    {
        // Every fourth
        std::vector<unsigned> uses;
        uses.reserve(m_tiles.size());
        for (auto const& entry : m_tiles) { uses.push_back(entry.second.last_use); }
        std::nth_element(uses.begin(), uses.begin() + uses.size() / 4, uses.end());
        oldest_to_keep = uses[uses.size() / 4];
    }
    for (auto itor = m_tiles.begin(); itor != m_tiles.end();)
    {
        const float x = static_cast<float>(static_cast<int>(itor->first >> 32)) * TILE_SIZE;
        const float z = static_cast<float>(static_cast<int>(static_cast<uint32_t>(itor->first))) * TILE_SIZE;
        const bool has_vehicle = std::any_of(vehicles.begin(), vehicles.end(), [x, z](Ogre::AxisAlignedBox const& box)
            {
                const float MARGIN = 1.f;
                return box.isFinite() && box.getMaximum().x > x - MARGIN && box.getMinimum().x < x + TILE_SIZE + MARGIN
                    && box.getMaximum().z > z - MARGIN && box.getMinimum().z < z + TILE_SIZE + MARGIN;
            });
        if (itor->second.last_use < oldest_to_keep && !has_vehicle)
        {
            itor = m_tiles.erase(itor);
        }
        else
        {
            itor++;
        }
    }
}

// ----------------------------------------------------------------------------
// Changes

/// Standing vehicles need no work
static bool IsSettled(float depth, float sinkage, float digging)
{
    return depth > sinkage - 0.001f && digging < 1.0e-5f;
}

/// Always the same for a point, 0 - 1
static float GetRandomOfPoint(int x, int z)
{
    uint32_t hash = static_cast<uint32_t>(x) * 73856093u ^ static_cast<uint32_t>(z) * 19349663u;
    hash = (hash ^ (hash >> 13)) * 1274126177u;
    return static_cast<float>((hash ^ (hash >> 16)) & 0xFFFFu) / 65535.f;
}

/// The same for whole pieces of the ground, softly blended, 0 - 1
static float GetSmoothRandomOfPoint(int x, int z)
{
    const int SIZE = 8; // Points

    const int piece_x = static_cast<int>(std::floor(static_cast<float>(x) / SIZE));
    const int piece_z = static_cast<int>(std::floor(static_cast<float>(z) / SIZE));
    auto blend = [](float part) { return part * part * (3.f - 2.f * part); };
    const float part_x = blend(static_cast<float>(x - piece_x * SIZE) / SIZE);
    const float part_z = blend(static_cast<float>(z - piece_z * SIZE) / SIZE);
    return Ogre::Math::lerp(
        Ogre::Math::lerp(GetRandomOfPoint(piece_x, piece_z), GetRandomOfPoint(piece_x + 1, piece_z), part_x),
        Ogre::Math::lerp(GetRandomOfPoint(piece_x, piece_z + 1), GetRandomOfPoint(piece_x + 1, piece_z + 1), part_x), part_z);
}

void GroundDeformation::LimitSlopes(std::vector<float>& field, float degrees) const
{
    // Only downwards, ground which comes up below a wheel would throw it into the air
    const float step = std::tan(Ogre::Math::DegreesToRadians(degrees)) * POINT;
    const float DIAGONAL = 1.4142f;
    const int size_x = m_area.size_x;
    const int size_z = m_area.size_z;
    float* heights = field.data();
    std::vector<float> steps(field.size()); // Not everywhere the same, not like cut with a knife
    for (int z = 0; z < size_z; z++)
    {
        for (int x = 0; x < size_x; x++)
        {
            steps[z * size_x + x] = step * (MIN_STEEPNESS + 0.5f * GetSmoothRandomOfPoint(m_area.min_x + x, m_area.min_z + z));
        }
    }
    auto limit = [&](int x, int z, int other_x, int other_z, float distance)
    {
        if (other_x < 0 || other_z < 0 || other_x >= size_x || other_z >= size_z)
            return;
        const float highest = heights[other_z * size_x + other_x] + steps[z * size_x + x] * distance;
        float& height = heights[z * size_x + x];
        height = std::min(height, highest);
    };
    for (int z = 0; z < size_z; z++)
    {
        for (int x = 0; x < size_x; x++)
        {
            limit(x, z, x - 1, z, 1.f);
            limit(x, z, x, z - 1, 1.f);
            limit(x, z, x - 1, z - 1, DIAGONAL);
            limit(x, z, x + 1, z - 1, DIAGONAL);
        }
    }
    for (int z = size_z - 1; z >= 0; z--)
    {
        for (int x = size_x - 1; x >= 0; x--)
        {
            limit(x, z, x + 1, z, 1.f);
            limit(x, z, x, z + 1, 1.f);
            limit(x, z, x + 1, z + 1, DIAGONAL);
            limit(x, z, x - 1, z + 1, DIAGONAL);
        }
    }

    // Points and sharp edges break off. What stays is a bit higher than the ground around it, at most
    const float MAX_EDGE = 0.04f; // Meters
    auto break_off = [&](int x, int z)
    {
        float* height = heights + z * size_x + x;
        const float around = (height[-1] + height[1] + height[-size_x] + height[size_x]
            + height[-size_x - 1] + height[-size_x + 1] + height[size_x - 1] + height[size_x + 1]) / 8.f;
        *height = std::min(*height, around + MAX_EDGE);
    };
    for (int z = 1; z < size_z - 1; z++)
    {
        for (int x = 1; x < size_x - 1; x++) { break_off(x, z); }
    }
    for (int z = size_z - 2; z > 0; z--)
    {
        for (int x = size_x - 2; x > 0; x--) { break_off(x, z); }
    }
}

void GroundDeformation::Collapse(SoilProperties const& soil)
{
    // Loose earth isn't a wall: it lies on what is below, and slides down in `Push()`. Here, it would vanish
    const float HARD_SLOPE = 75.f;

    std::vector<float> loose(m_area.heights.size());
    for (size_t i = 0; i < loose.size(); i++)
    {
        m_area.solid[i] = std::min(m_area.solid[i], m_area.heights[i]);
        loose[i] = m_area.heights[i] - m_area.solid[i];
    }
    this->LimitSlopes(m_area.solid, soil.IsHard() ? HARD_SLOPE : soil.slope);
    for (size_t i = 0; i < loose.size(); i++) { m_area.heights[i] = m_area.solid[i] + loose[i]; }
}

void GroundDeformation::RollOver(Roller const& roller, SoilProperties const& soil, float contact_length, float sinkage, float part,
    float max_step, float digging)
{
    const float SIDE = 0.3f;        // Meters next to the track where the ground comes up
    const float MAX_BULGE = 0.12f;
    const float HOLLOW = 2.5f;      // Times the radius of the wheel

    Ogre::Vector2 across(roller.axis.x, roller.axis.z);
    if (!(across.squaredLength() > 1.0e-6f) || !IsFiniteVector(roller.from) || !IsFiniteVector(roller.to) || !IsFiniteVector(roller.axis)) // The vehicle has exploded
        return;
    across.normalise();
    const Ogre::Vector2 along(-across.y, across.x);
    const Ogre::Vector2 start(roller.from.x, roller.from.z);
    const Ogre::Vector2 way = Ogre::Vector2(roller.to.x, roller.to.z) - start;
    const float way_along = way.dotProduct(along);
    const float way_across = way.dotProduct(across);

    // The tyre fits in with some room, otherwise it would hang between the walls
    const bool is_round = roller.radius > 0.f;
    const float half_width = 0.5f * roller.width + (is_round ? 0.6f * POINT : 0.f);
    // The ground gives way in front of the wheel, too: the hollow is flatter than the wheel is round, so that it gets out again
    const float hollow_radius = HOLLOW * roller.radius;
    const float dug_depth = (digging > 0.f) ? std::min(this->GetDepth(roller.to.x, roller.to.z) + digging, soil.dig_depth) : 0.f;
    const float deepest_change = std::max(sinkage, dug_depth);
    const float half_length = is_round ? std::max(0.5f * contact_length, std::sqrt(2.f * hollow_radius * deepest_change)) + POINT : 0.5f * contact_length;
    const float slopes = GetWidthOfWalls(soil, deepest_change);
    const float reach = std::sqrt(half_width * half_width + half_length * half_length) + std::max(slopes, SIDE) + 2.f * POINT;
    const Ogre::Vector2 margin(reach, reach);
    const Ogre::Vector2 end = start + way;
    if (!this->Load(Ogre::Vector2(std::min(start.x, end.x), std::min(start.y, end.y)) - margin,
        Ogre::Vector2(std::max(start.x, end.x), std::max(start.y, end.y)) + margin))
    {
        return;
    }

    // Down
    const std::vector<float> heights_before = m_area.heights;
    const std::vector<float> solid_before = m_area.solid;
    float dug_volume = 0.f;
    float pressed_volume = 0.f; // Both
    float deepest = 0.f;
    for (int z = m_area.min_z; z < m_area.min_z + m_area.size_z; z++)
    {
        for (int x = m_area.min_x; x < m_area.min_x + m_area.size_x; x++)
        {
            const Ogre::Vector2 offset = Ogre::Vector2((x + 0.5f) * POINT, (z + 0.5f) * POINT) - start;
            const float position = offset.dotProduct(along);
            const float way_part = (std::abs(way_along) > 1.0e-4f) ? Ogre::Math::Clamp(position / way_along, 0.f, 1.f) : 1.f;
            const float distance_across = std::abs(offset.dotProduct(across) - way_part * way_across);
            const float distance_along = std::abs(position - way_part * way_along);
            const float coverage = Ogre::Math::Clamp((half_width - distance_across) / POINT + 0.5f, 0.f, 1.f);
            if (coverage <= 0.f || distance_along > half_length)
                continue;

            const float round = is_round ? distance_along * distance_along / (2.f * hollow_radius) : 0.f;
            float& height = m_area.Height(x, z);
            const float before = height;
            const float target = -(sinkage - round);
            if (target < height)
            {
                height -= std::min((height - target) * part, max_step) * coverage;
            }
            const float lowest = -(soil.dig_depth - round);
            if (lowest < height)
            {
                const float dug = std::min(height - lowest, digging * coverage);
                height -= dug;
                dug_volume += dug * POINT * POINT;
            }
            pressed_volume += (before - height) * POINT * POINT;
            deepest = std::max(deepest, -height);
            if (height < 0.f)
            {
                float& dirt = m_area.Dirt(x, z);
                dirt = std::max(dirt, soil.dirt * coverage * std::min(1.f, -height / 0.03f));
            }
        }
    }
    if (pressed_volume <= 0.f)
        return;

    // Up again, next to it
    const float highest = std::min(0.3f * deepest, MAX_BULGE);
    const float length = std::abs(way_along) + 2.f * half_length;
    const float rise = 0.5f * soil.bulge * pressed_volume / (length * 0.5f * SIDE);
    for (int z = m_area.min_z; z < m_area.min_z + m_area.size_z && rise > 0.f; z++)
    {
        for (int x = m_area.min_x; x < m_area.min_x + m_area.size_x; x++)
        {
            const Ogre::Vector2 offset = Ogre::Vector2((x + 0.5f) * POINT, (z + 0.5f) * POINT) - start;
            const float position = offset.dotProduct(along);
            const float way_part = (std::abs(way_along) > 1.0e-4f) ? Ogre::Math::Clamp(position / way_along, 0.f, 1.f) : 1.f;
            const float side = offset.dotProduct(across) - way_part * way_across;
            const float beside = (std::abs(side) - half_width) / SIDE;
            if (beside <= 0.f || beside >= 1.f || std::abs(position - way_part * way_along) > half_length
                || !((side < 0.f) ? roller.has_free_left : roller.has_free_right))
            {
                continue;
            }
            float& height = m_area.Height(x, z);
            const float shape = std::min(1.f, 2.f - 2.f * beside) * (0.6f + 0.8f * GetRandomOfPoint(x, z));
            if (height >= 0.f && height < highest * shape)
            {
                height = std::min(height + rise * shape, highest * shape);
                float& dirt = m_area.Dirt(x, z);
                dirt = std::max(dirt, soil.dirt * std::min(1.f, height / 0.03f));
            }
        }
    }

    const std::vector<float> heights_dug = m_area.heights;
    this->Collapse(soil);

    // What falls down from the walls gets in the way of what digs, that must be moved as well
    float fallen_volume = 0.f;
    for (size_t i = 0; i < heights_dug.size(); i++) { fallen_volume += (heights_dug[i] - m_area.heights[i]) * POINT * POINT; }
    fallen_volume *= dug_volume / pressed_volume;
    if (fallen_volume > 0.f)
    {
        const float part_done = pressed_volume / (pressed_volume + fallen_volume);
        for (size_t i = 0; i < heights_before.size(); i++)
        {
            m_area.heights[i] = heights_before[i] + (m_area.heights[i] - heights_before[i]) * part_done;
            m_area.solid[i] = solid_before[i] + (m_area.solid[i] - solid_before[i]) * part_done;
        }
    }
    this->Store();
}

void GroundDeformation::Roll(Roller const& roller, SoilProperties const& kind_of_soil, float dt)
{
    SoilProperties soil = kind_of_soil;
    soil.dig_depth = std::min(soil.dig_depth, std::max(roller.depth, 0.f) + GIVE);
    if (soil.IsHard() || roller.load <= 0.f || dt <= 0.f)
        return;

    // The deeper it is, the longer is the part of the wheel which presses
    const float depth = this->GetDepth(roller.to.x, roller.to.z);
    const float contact_length = std::min(0.35f * roller.radius + std::sqrt(2.f * roller.radius * depth), 1.6f * roller.radius);
    const float sinkage = ComputeSinkage(soil, roller.load / (roller.width * contact_length));

    // How long the wheel is above each point, if it moves on
    const float way = Ogre::Vector2(roller.to.x - roller.from.x, roller.to.z - roller.from.z).length();
    const float duration = dt * contact_length / (contact_length + way);
    const float digging = (depth >= soil.dig_depth) ? 0.f : std::min(MAX_SINK_SPEED * duration,
        soil.digging * 1.0e-6f * roller.friction_energy / (roller.width * (contact_length + way)));
    if (!IsSettled(depth, sinkage, digging))
    {
        this->RollOver(roller, soil, contact_length, sinkage, 1.f - std::exp(-duration / SINK_TIME), MAX_SINK_SPEED * duration, digging);
    }
}

void GroundDeformation::Displace(Roller const& roller, float depth, SoilProperties const& soil)
{
    if (soil.IsHard() || depth <= 0.f)
        return;

    const float contact_length = std::min(2.f * std::sqrt(2.f * roller.radius * depth), 1.6f * roller.radius);
    this->RollOver(roller, soil, contact_length, std::min(depth, soil.max_depth), 1.f, soil.max_depth, 0.f);
}

void GroundDeformation::Press(Ogre::Vector3 const& from, Ogre::Vector3 const& to, float size, float depth, float pressure, float friction_energy,
    SoilProperties const& kind_of_soil, float dt)
{
    SoilProperties soil = kind_of_soil;
    soil.dig_depth = std::min(soil.dig_depth, std::max(depth, 0.f) + GIVE);
    if (soil.IsHard() || pressure <= 0.f || dt <= 0.f)
        return;

    const float way = Ogre::Vector2(to.x - from.x, to.z - from.z).length();
    const float duration = dt * size / (size + way);
    const float sinkage = ComputeSinkage(soil, pressure);
    const float digging = std::min(soil.digging * 1.0e-6f * friction_energy / (size * (size + way)), MAX_SINK_SPEED * duration);
    if (IsSettled(this->GetDepth(to.x, to.z), sinkage, digging))
        return;

    Roller roller;
    roller.from = from;
    roller.to = to;
    roller.width = size;
    roller.radius = 0.f;
    if (way > 0.02f)
    {
        roller.axis = Ogre::Vector3(from.z - to.z, 0.f, to.x - from.x);
    }
    this->RollOver(roller, soil, size, sinkage, 1.f - std::exp(-duration / SINK_TIME), MAX_SINK_SPEED * duration, digging);
}

float GroundDeformation::GetDiggingDepth(float carried, float pressure, SoilProperties const& soil) const
{
    const float DIVE = 0.4f; // Meters deeper per meter of way
    return std::min(carried + DIVE * CUT_AHEAD, ComputeSinkage(soil, pressure));
}

void GroundDeformation::Cut(Cutter const& cutter, SoilProperties const& soil, float dt)
{
    const float MIN_SPEED = 0.1f;
    const float RAMP = 0.4f; // Slope

    const Ogre::Vector3 level(cutter.velocity.x, 0.f, cutter.velocity.z);
    const float speed = level.length();
    if (soil.IsHard() || cutter.depth <= 0.f || dt <= 0.f || !(speed > MIN_SPEED))
        return;

    Roller blade;
    blade.from = cutter.position;
    blade.to = cutter.position + level * (CUT_AHEAD / speed);
    blade.axis = Ogre::Vector3(-level.z, 0.f, level.x);
    blade.width = cutter.width;
    blade.radius = 0.f;
    // Not down to `position`, but to the ground which carries it. Otherwise it would get a bit deeper with every step
    const float carried = this->GetDepth(cutter.position.x, cutter.position.z);
    // It leaves a ramp, so that it can get out again
    const float sinkage = std::min({ cutter.depth, carried - RAMP * CUT_AHEAD, soil.max_depth });
    if (sinkage <= 0.f)
        return;
    if (!IsSettled(this->GetDepth(blade.to.x, blade.to.z), sinkage, 0.f))
    {
        this->RollOver(blade, soil, cutter.width, sinkage, 1.f, CUT_STEEPNESS * speed * dt, 0.f);
    }
}

float GroundDeformation::Push(Blade const& blade, SoilProperties const& soil, float dt)
{
    const float MIN_SPEED = 0.1f;
    const float HEAP_SIZE = 0.5f;       // Meters in front of the blade where the earth gets to. From there, it slides down
    const float HEAP_REACH = 2.5f;      // Meters around it
    const float MAX_HEAP = 3.f;         // Meters
    const float LOOSENED = 1.2f;        // Earth takes more room after it was moved
    const float REPOSE = soil.is_snow ? 0.9f : 0.65f;       // Slope of heaps
    const float WEIGHT = soil.is_snow ? 4000.f : 17000.f;   // N per cubic meter
    const float FRICTION = 0.8f;
    const float CUTTING = 0.2f;         // Of the pressure which presses it down by 10 cm
    const int   SLIDE_STEPS = 8;

    if (blade.points.size() < 2 || dt <= 0.f || !(blade.speed > MIN_SPEED))
        return 0.f;

    // How far down
    const Ogre::Vector2 along = blade.direction;
    const Ogre::Vector2 across(-along.y, along.x);
    struct Corner { float side, front, height; };
    std::vector<Corner> corners;
    Ogre::Vector2 min = blade.points[0].position;
    Ogre::Vector2 max = min;
    float deepest = 0.f;
    const float width_of_point = std::max(std::abs((blade.points.back().position - blade.points.front().position).dotProduct(across)) / blade.points.size(), 0.1f);
    for (Blade::Point const& point : blade.points)
    {
        float sinkage = point.depth;
        if (point.load > 0.f) // See `Cut()`
        {
            const float carried = std::min(this->GetDepth(point.position.x, point.position.y), point.depth + GIVE);
            sinkage = std::max(std::min(point.depth, carried), this->GetDiggingDepth(carried, point.load / (width_of_point * EDGE), soil));
        }
        sinkage = std::min(sinkage, std::max(soil.max_depth, this->GetDepth(point.position.x, point.position.y)));
        corners.push_back({ point.position.dotProduct(across), point.position.dotProduct(along), -sinkage });
        min.makeFloor(point.position);
        max.makeCeil(point.position);
        deepest = std::max(deepest, sinkage);
    }
    std::sort(corners.begin(), corners.end(), [](Corner const& a, Corner const& b) { return a.side < b.side; });

    const float reach = CUT_AHEAD + HEAP_REACH;
    if (!this->Load(min - Ogre::Vector2(reach, reach), max + Ogre::Vector2(reach, reach)))
        return 0.f;

    // Where each point of the ground is, seen from the blade
    struct Place { float ahead, outside, target; };
    std::vector<Place> places(m_area.heights.size());
    for (int z = 0; z < m_area.size_z; z++)
    {
        for (int x = 0; x < m_area.size_x; x++)
        {
            const Ogre::Vector2 point((m_area.min_x + x + 0.5f) * POINT, (m_area.min_z + z + 0.5f) * POINT);
            const float side = point.dotProduct(across);
            size_t next = 1;
            while (next + 1 < corners.size() && corners[next].side < side) { next++; }
            Corner const& a = corners[next - 1];
            Corner const& b = corners[next];
            const float part = Ogre::Math::Clamp((side - a.side) / std::max(b.side - a.side, 0.001f), 0.f, 1.f);
            Place& place = places[z * m_area.size_x + x];
            place.ahead = point.dotProduct(along) - (a.front + (b.front - a.front) * part);
            place.outside = std::max(corners.front().side - side, side - corners.back().side);
            place.target = a.height + (b.height - a.height) * part;
        }
    }

    // Away with it. Walls which fall down get in front of the blade as well
    const std::vector<float> before = m_area.heights;
    const std::vector<float> solid_before = m_area.solid;
    for (size_t i = 0; i < places.size(); i++)
    {
        const float coverage = Ogre::Math::Clamp(0.5f - places[i].outside / POINT, 0.f, 1.f);
        float& height = m_area.heights[i];
        if (coverage > 0.f && places[i].ahead > -POINT && places[i].ahead <= CUT_AHEAD && height > places[i].target)
        {
            height -= (height - places[i].target) * coverage;
            m_area.dirt[i] = std::max(m_area.dirt[i], soil.dirt * coverage * Ogre::Math::Clamp(-height / 0.03f, 0.f, 1.f));
        }
    }
    this->Collapse(soil);
    float volume = 0.f;
    float solid_volume = 0.f;
    int heap_points = 0;
    auto is_heap = [&](Place const& place) { return place.outside <= 0.f && place.ahead > CUT_AHEAD && place.ahead <= CUT_AHEAD + HEAP_SIZE; };
    for (size_t i = 0; i < places.size(); i++)
    {
        const float solid = std::max(0.f, solid_before[i] - m_area.solid[i]);
        solid_volume += solid;
        volume += before[i] - m_area.heights[i] + (LOOSENED - 1.f) * solid;
        heap_points += is_heap(places[i]) ? 1 : 0;
    }

    // To the heap, which slides down where it's too steep, but not back below the vehicle
    for (size_t i = 0; i < places.size() && volume > 0.f; i++)
    {
        if (is_heap(places[i])) { m_area.heights[i] += volume / heap_points; }
    }
    const int NEIGHBORS[4][2] = { { 1, 0 }, { 0, 1 }, { 1, 1 }, { -1, 1 } };
    for (int step = 0; step < SLIDE_STEPS; step++)
    {
        for (int z = 0; z < m_area.size_z - 1; z++)
        {
            for (int x = 1; x < m_area.size_x - 1; x++)
            {
                const int here = z * m_area.size_x + x;
                if (places[here].ahead <= CUT_AHEAD)
                    continue;
                for (auto const& neighbor : NEIGHBORS)
                {
                    const int there = here + neighbor[1] * m_area.size_x + neighbor[0];
                    if (places[there].ahead <= CUT_AHEAD)
                        continue;
                    const bool is_down = m_area.heights[here] > m_area.heights[there];
                    const int from = is_down ? here : there;
                    const int to = is_down ? there : here;
                    const float allowed = REPOSE * POINT * ((neighbor[0] != 0 && neighbor[1] != 0) ? 1.4142f : 1.f);
                    const float moved = std::min(0.25f * (m_area.heights[from] - m_area.heights[to] - allowed), m_area.heights[from] - m_area.solid[from]);
                    if (moved > 0.f)
                    {
                        m_area.heights[from] -= moved;
                        m_area.heights[to] += moved;
                    }
                }
            }
        }
    }

    // What the blade has to push
    float heap_volume = 0.f;
    for (size_t i = 0; i < places.size(); i++)
    {
        const float loose = m_area.heights[i] - m_area.solid[i];
        if (loose > 0.01f)
        {
            m_area.heights[i] = std::min(m_area.heights[i], MAX_HEAP);
            m_area.dirt[i] = std::max(m_area.dirt[i], soil.dirt);
            heap_volume += (places[i].outside <= 0.f && places[i].ahead > CUT_AHEAD) ? loose : 0.f;
        }
    }
    this->Store();
    const float cut_area = std::min(solid_volume * POINT * POINT / (blade.speed * dt), (corners.back().side - corners.front().side) * deepest);
    return heap_volume * POINT * POINT * WEIGHT * FRICTION + cut_area * CUTTING * 1000.f * soil.stiffness * std::pow(0.1f, soil.exponent);
}

float GroundDeformation::GetDistanceOutside(Ogre::Vector2 const& point, Ogre::Vector2 const& a, Ogre::Vector2 const& b, Ogre::Vector2 const& c)
{
    const float side = ((b - a).crossProduct(c - a) > 0.f) ? 1.f : -1.f;
    auto get_distance = [&point, side](Ogre::Vector2 const& from, Ogre::Vector2 const& to)
    {
        const Ogre::Vector2 way = to - from;
        return -side * way.crossProduct(point - from) / std::max(way.length(), 1.0e-6f);
    };
    return std::max({ get_distance(a, b), get_distance(b, c), get_distance(c, a) });
}

void GroundDeformation::Imprint(Ogre::Vector3 const corners[3], float const heights[3], float speed, SoilProperties const& soil, float dt)
{
    if (soil.IsHard() || dt <= 0.f || std::min({ heights[0], heights[1], heights[2] }) >= 0.f)
        return;

    const Ogre::Vector2 a(corners[0].x, corners[0].z);
    const Ogre::Vector2 b(corners[1].x, corners[1].z);
    const Ogre::Vector2 c(corners[2].x, corners[2].z);
    const float area = (b - a).crossProduct(c - a);
    if (!(std::abs(area) > 1.0e-4f)) // Upright, or NaN
        return;

    // The ground carries the corners. If it gave way to them here, they would get a bit deeper with every step
    float levels[3];
    for (int i = 0; i < 3; i++)
    {
        levels[i] = std::max(heights[i], -this->GetDepth(corners[i].x, corners[i].z));
    }

    // A few samples tell if there is anything to do, that's rare
    const Ogre::Vector2 middle = (a + b + c) / 3.f;
    if (this->GetDepth(middle.x, middle.y) > -(levels[0] + levels[1] + levels[2]) / 3.f - 0.004f
        && this->GetDepth((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f) > -(levels[0] + levels[1]) * 0.5f - 0.004f
        && this->GetDepth((b.x + c.x) * 0.5f, (b.y + c.y) * 0.5f) > -(levels[1] + levels[2]) * 0.5f - 0.004f
        && this->GetDepth((c.x + a.x) * 0.5f, (c.y + a.y) * 0.5f) > -(levels[2] + levels[0]) * 0.5f - 0.004f)
    {
        return;
    }

    const float deepest_change = std::min(-std::min({ levels[0], levels[1], levels[2] }), soil.max_depth);
    const float slopes = GetWidthOfWalls(soil, deepest_change) + 2.f * POINT;
    if (!this->Load(Ogre::Vector2(std::min({ a.x, b.x, c.x }) - slopes, std::min({ a.y, b.y, c.y }) - slopes),
        Ogre::Vector2(std::max({ a.x, b.x, c.x }) + slopes, std::max({ a.y, b.y, c.y }) + slopes)))
    {
        return;
    }

    const float SOFT_EDGE = 1.3f * POINT; // Otherwise it would have steps
    const float max_step = (MAX_SINK_SPEED + CUT_STEEPNESS * speed) * dt;
    bool is_changed = false;
    for (int z = m_area.min_z; z < m_area.min_z + m_area.size_z; z++)
    {
        for (int x = m_area.min_x; x < m_area.min_x + m_area.size_x; x++)
        {
            const Ogre::Vector2 point((x + 0.5f) * POINT, (z + 0.5f) * POINT);
            const float part_b = (point - a).crossProduct(c - a) / area;
            const float part_c = (b - a).crossProduct(point - a) / area;
            const float part_a = 1.f - part_b - part_c;
            const float coverage = Ogre::Math::Clamp(1.f - GetDistanceOutside(point, a, b, c) / SOFT_EDGE, 0.f, 1.f);
            if (coverage <= 0.f)
                continue;
            const float target = coverage * std::max(part_a * levels[0] + part_b * levels[1] + part_c * levels[2], -soil.max_depth);
            float& height = m_area.Height(x, z);
            if (height - target > 0.002f)
            {
                height -= std::min(height - target, max_step);
                float& dirt = m_area.Dirt(x, z);
                dirt = std::max(dirt, soil.dirt * Ogre::Math::Clamp(-height / 0.03f, 0.f, 1.f));
                is_changed = true;
            }
        }
    }
    if (is_changed)
    {
        this->Collapse(soil);
        this->Store();
    }
}
