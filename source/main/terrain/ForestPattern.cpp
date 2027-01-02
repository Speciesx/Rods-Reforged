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

#include "ForestPattern.h"

#include "RiverShape.h"

#include <OgreMath.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

using namespace RoR;

static const float VARIANT_DISTANCE = 7919.f; // Between places with patterns which have nothing in common

static float GetRawNoise(float x, float z, float length)
{
    // Bent, or the clearings would be round and in rows
    const float bend = length * 0.45f;
    const float bent_x = x + GetGroundNoise(x + 311.f, z - 173.f, length * 0.6f) * bend;
    const float bent_z = z + GetGroundNoise(x - 571.f, z + 419.f, length * 0.6f) * bend;
    return GetGroundNoise(bent_x, bent_z, length) + GetGroundNoise(bent_z, bent_x, length * 0.17f) * 0.18f;
}

/// Which part of all places is lower, 0 - 1. The noise itself is mostly near 0
static float GetNoiseRank(float x, float z, float length)
{
    static const std::vector<float> sorted = []
    {
        static const int SIDE = 128;
        std::vector<float> samples;
        for (int i = 0; i < SIDE * SIDE; i++) { samples.push_back(GetRawNoise((i % SIDE) * 0.73f, (i / SIDE) * 0.73f, 1.f)); }
        std::sort(samples.begin(), samples.end());
        return samples;
    }();
    return static_cast<float>(std::lower_bound(sorted.begin(), sorted.end(), GetRawNoise(x / length, z / length, 1.f)) - sorted.begin()) / sorted.size();
}

float ForestPattern::GetCover(float x, float z) const
{
    static const float EDGE = 0.2f; // Part of the area

    if (clearings <= 0.f)
        return 1.f;
    const float rank = GetNoiseRank(x + variant * VARIANT_DISTANCE, z, size);
    return Ogre::Math::Clamp((rank - clearings) / std::min(EDGE, clearings), 0.f, 1.f);
}

float ForestPattern::GetDensity(float cover, bool is_bush)
{
    static const float LONE_TREES = 0.04f, LONE_BUSHES = 0.12f;
    static const float TREES_AT_EDGE = 0.4f, BUSHES_INSIDE = 0.2f;

    if (cover <= 0.f)
        return is_bush ? LONE_BUSHES : LONE_TREES;
    return is_bush ? Ogre::Math::lerp(1.f, BUSHES_INSIDE, cover) : Ogre::Math::lerp(TREES_AT_EDGE, 1.f, cover);
}

float ForestPattern::GetSpeciesShare(std::string const& species, float x, float z) const
{
    static const float STRONGEST = 12.f;

    uint32_t hash = 2166136261u; // FNV-1a; `std::hash` may differ between compilers
    for (char c : species) { hash = (hash ^ static_cast<uint8_t>(c)) * 16777619u; }
    const float rank = GetNoiseRank(x + variant * VARIANT_DISTANCE + static_cast<float>(hash % 9973u), z + static_cast<float>(hash / 9973u % 9973u), size);
    return std::pow(std::max(rank, 0.01f), grouping * STRONGEST);
}
