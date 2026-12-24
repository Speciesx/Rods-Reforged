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

#include "SnowTracks.h"

#include "ApproxMath.h"
#include "GroundDeformation.h"

#include <algorithm>
#include <cmath>

using namespace RoR;

SnowTracks::SnowTracks():
    m_slots(SLOTS * SLOTS),
    m_no_points(TILE * TILE, 0)
{
    m_texture = Ogre::TextureManager::getSingleton().createManual("RoR/SnowTracks", Ogre::RGN_DEFAULT, Ogre::TEX_TYPE_2D,
        SLOTS * TILE, SLOTS * TILE, 0, Ogre::PF_R8, Ogre::TU_STATIC_WRITE_ONLY);
    for (int z = 0; z < SLOTS; z++)
    {
        for (int x = 0; x < SLOTS; x++)
        {
            this->Upload(x, z, m_no_points.data());
        }
    }
}

SnowTracks::~SnowTracks()
{
    Ogre::TextureManager::getSingleton().remove(m_texture);
}

void SnowTracks::Upload(int slot_x, int slot_z, uint8_t const* points)
{
    const Ogre::PixelBox source(TILE, TILE, 1, Ogre::PF_R8, const_cast<uint8_t*>(points));
    m_texture->getBuffer()->blitFromMemory(source,
        Ogre::Box(slot_x * TILE, slot_z * TILE, (slot_x + 1) * TILE, (slot_z + 1) * TILE));
}

SnowTracks::Tile& SnowTracks::GetOrAddTile(int64_t key)
{
    auto found = m_tiles.find(key);
    if (found == m_tiles.end())
    {
        if (m_tiles.size() >= MAX_TILES)
        {
            m_tiles.clear(); // Those around the camera stay in the texture for now
        }
        found = m_tiles.emplace(key, Tile()).first;
        found->second.points.resize(TILE * TILE, 0);
        found->second.filled = m_filled;
    }
    this->ApplyFill(found->second);
    return found->second;
}

void SnowTracks::Press(Ogre::Vector3 const& from, Ogre::Vector3 const& to, Ogre::Vector3 const& side, float width, float length)
{
    Ogre::Vector2 across(side.x, side.z);
    if (!(across.squaredLength() > 1.0e-6f) || !IsFiniteVector(from) || !IsFiniteVector(to) || !IsFiniteVector(side)) // The vehicle has exploded
        return;
    across.normalise();
    const Ogre::Vector2 along(-across.y, across.x);
    const Ogre::Vector2 start(from.x, from.z);
    const Ogre::Vector2 way = Ogre::Vector2(to.x, to.z) - start;
    const float way_along = way.dotProduct(along);
    const float way_across = way.dotProduct(across);

    // In points: the middle of the wheel goes along 'way', which may be a bit sideways
    const float half_width = 0.5f * width / POINT;
    const float half_length = 0.5f * length / POINT;
    const float reach = half_width + half_length + 2.f;
    const int min_x = static_cast<int>(std::floor(std::min(from.x, to.x) / POINT - reach));
    const int max_x = static_cast<int>(std::ceil(std::max(from.x, to.x) / POINT + reach));
    const int min_z = static_cast<int>(std::floor(std::min(from.z, to.z) / POINT - reach));
    const int max_z = static_cast<int>(std::ceil(std::max(from.z, to.z) / POINT + reach));
    if (max_x - min_x > 500 || max_z - min_z > 500)
        return;

    Tile* tile = nullptr;
    int64_t tile_key = 0;
    for (int z = min_z; z <= max_z; z++)
    {
        for (int x = min_x; x <= max_x; x++)
        {
            const Ogre::Vector2 offset = Ogre::Vector2((x + 0.5f) * POINT, (z + 0.5f) * POINT) - start;
            const float position = offset.dotProduct(along);
            const float part = (std::abs(way_along) > 1.0e-4f) ? Ogre::Math::Clamp(position / way_along, 0.f, 1.f) : 1.f;
            const float distance_across = std::abs(offset.dotProduct(across) - part * way_across) / POINT;
            const float distance_along = std::abs(position - part * way_along) / POINT;
            const float pressure = Ogre::Math::Clamp(half_width - distance_across + 0.5f, 0.f, 1.f)
                * Ogre::Math::Clamp(half_length - distance_along + 0.5f, 0.f, 1.f);
            if (pressure <= 0.f)
                continue;

            const int tile_x = static_cast<int>(std::floor(static_cast<float>(x) / TILE));
            const int tile_z = static_cast<int>(std::floor(static_cast<float>(z) / TILE));
            const int64_t key = MakeKey(tile_x, tile_z);
            if (tile == nullptr || key != tile_key)
            {
                tile = &this->GetOrAddTile(key);
                tile_key = key;
            }
            uint8_t& point = tile->points[(z - tile_z * TILE) * TILE + (x - tile_x * TILE)];
            const uint8_t value = static_cast<uint8_t>(255.f * pressure);
            if (value > point)
            {
                point = value;
                tile->version++;
            }
        }
    }
}

void SnowTracks::Imprint(Ogre::Vector3 const corners[3], float const heights[3], float snow_height)
{
    if (snow_height <= 0.f || !IsFiniteVector(corners[0]) || !IsFiniteVector(corners[1]) || !IsFiniteVector(corners[2]))
        return;

    const Ogre::Vector2 a(corners[0].x / POINT, corners[0].z / POINT);
    const Ogre::Vector2 b(corners[1].x / POINT, corners[1].z / POINT);
    const Ogre::Vector2 c(corners[2].x / POINT, corners[2].z / POINT);
    const float area = (b - a).crossProduct(c - a);
    const int min_x = static_cast<int>(std::floor(std::min({ a.x, b.x, c.x }))) - 1;
    const int max_x = static_cast<int>(std::ceil(std::max({ a.x, b.x, c.x }))) + 1;
    const int min_z = static_cast<int>(std::floor(std::min({ a.y, b.y, c.y }))) - 1;
    const int max_z = static_cast<int>(std::ceil(std::max({ a.y, b.y, c.y }))) + 1;
    const float EDGE = 1.3f; // Otherwise it would have steps
    if (std::abs(area) < 0.01f || max_x - min_x > 200 || max_z - min_z > 200)
        return;

    for (int z = min_z; z <= max_z; z++)
    {
        for (int x = min_x; x <= max_x; x++)
        {
            const Ogre::Vector2 point(x + 0.5f, z + 0.5f);
            const float part_b = (point - a).crossProduct(c - a) / area;
            const float part_c = (b - a).crossProduct(point - a) / area;
            const float part_a = 1.f - part_b - part_c;
            const float coverage = Ogre::Math::Clamp(1.f - GroundDeformation::GetDistanceOutside(point, a, b, c) / EDGE, 0.f, 1.f);
            const float height = part_a * heights[0] + part_b * heights[1] + part_c * heights[2];
            const uint8_t value = static_cast<uint8_t>(255.f * coverage * Ogre::Math::Clamp(1.f - height / snow_height, 0.f, 1.f));
            if (value == 0)
                continue;
            const int tile_x = static_cast<int>(std::floor(static_cast<float>(x) / TILE));
            const int tile_z = static_cast<int>(std::floor(static_cast<float>(z) / TILE));
            Tile& tile = this->GetOrAddTile(MakeKey(tile_x, tile_z));
            uint8_t& pressed = tile.points[(z - tile_z * TILE) * TILE + (x - tile_x * TILE)];
            if (value > pressed)
            {
                pressed = value;
                tile.version++;
            }
        }
    }
}

SnowTracks::Tile const* SnowTracks::FindTile(int x, int z) const
{
    auto found = m_tiles.find(MakeKey(x, z));
    return (found != m_tiles.end()) ? &found->second : nullptr;
}

float SnowTracks::GetPressed(Ogre::Vector3 const& position) const
{
    if (!IsFiniteVector(position))
        return 0.f;

    const int x = static_cast<int>(std::floor(position.x / POINT));
    const int z = static_cast<int>(std::floor(position.z / POINT));
    const int tile_x = static_cast<int>(std::floor(static_cast<float>(x) / TILE));
    const int tile_z = static_cast<int>(std::floor(static_cast<float>(z) / TILE));
    auto found = m_tiles.find(MakeKey(tile_x, tile_z));
    if (found == m_tiles.end())
        return 0.f;

    Tile const& tile = found->second;
    const int point = tile.points[(z - tile_z * TILE) * TILE + (x - tile_x * TILE)] - (m_filled - tile.filled);
    return std::max(0, point) / 255.f;
}

void SnowTracks::ApplyFill(Tile& tile)
{
    const int amount = m_filled - tile.filled;
    if (amount <= 0)
        return;
    tile.filled = m_filled;
    for (uint8_t& point : tile.points)
    {
        if (point > 0)
        {
            point = static_cast<uint8_t>(std::max(0, point - amount));
            tile.version++;
        }
    }
}

void SnowTracks::Fill(float amount)
{
    m_fill_rest += amount * 255.f;
    if (m_fill_rest >= 4.f) // In steps, all visible tiles have to be copied each time
    {
        m_filled += static_cast<int>(m_fill_rest);
        m_fill_rest -= std::floor(m_fill_rest);
    }
}

void SnowTracks::Clear()
{
    m_tiles.clear();
}

void SnowTracks::Update(Ogre::Vector3 const& camera_position)
{
    m_area.x = camera_position.x;
    m_area.y = camera_position.z;
    if (!IsFiniteVector(camera_position))
        return;

    const int centre_x = static_cast<int>(std::floor(camera_position.x / (TILE * POINT) + 0.5f));
    const int centre_z = static_cast<int>(std::floor(camera_position.z / (TILE * POINT) + 0.5f));
    for (int z = centre_z - SLOTS / 2; z < centre_z + SLOTS / 2; z++)
    {
        for (int x = centre_x - SLOTS / 2; x < centre_x + SLOTS / 2; x++)
        {
            const int slot_x = x & (SLOTS - 1);
            const int slot_z = z & (SLOTS - 1);
            Slot& slot = m_slots[slot_z * SLOTS + slot_x];
            const int64_t key = MakeKey(x, z);
            auto found = m_tiles.find(key);
            if (found == m_tiles.end())
            {
                if (slot.is_used)
                {
                    this->Upload(slot_x, slot_z, m_no_points.data());
                    slot.is_used = false;
                }
                continue;
            }
            this->ApplyFill(found->second);
            if (found->second.version != found->second.drawn_version || !slot.is_used || slot.key != key)
            {
                this->Upload(slot_x, slot_z, found->second.points.data());
                found->second.drawn_version = found->second.version;
                slot.key = key;
                slot.is_used = true;
            }
        }
    }
}
