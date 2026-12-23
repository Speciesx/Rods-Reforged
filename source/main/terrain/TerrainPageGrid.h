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
/// @brief Where the height values of a terrain page are in the world.

#pragma once

#include <Terrain/OgreTerrain.h>

namespace RoR {

/// @addtogroup Terrain
/// @{

/// Position of a page's vertex grid in the world (`Ogre::Terrain::ALIGN_X_Z`: rows run towards -Z)
struct PageGrid
{
    explicit PageGrid(Ogre::Terrain* page):
        size(page->getSize()),
        spacing(page->getWorldSize() / (page->getSize() - 1)),
        left(page->getPosition().x - page->getWorldSize() * 0.5f),
        bottom(page->getPosition().z + page->getWorldSize() * 0.5f)
    {}

    float WorldX(int i) const { return left + i * spacing; }
    float WorldZ(int j) const { return bottom - j * spacing; }
    float VertexX(float world_x) const { return (world_x - left) / spacing; }
    float VertexY(float world_z) const { return (bottom - world_z) / spacing; }
    bool  Contains(float vx, float vy) const { return vx >= 0.f && vy >= 0.f && vx <= size - 1 && vy <= size - 1; }

    int   size;
    float spacing, left, bottom;
};

/// @} // addtogroup Terrain

} // namespace RoR
