/*
    This source file is part of Rigs of Rods
    Copyright 2026 Rigs of Rods contributors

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
/// @brief The vertex loop of deformed bodies, 8 vertices at once if the processor can (AVX2 and FMA).

#pragma once

#include "Locator_t.h"
#include "SimBuffers.h"

#include <Ogre.h>

#include <vector>

namespace RoR {

/// Places the vertices of a flexbody relative to `center`, each by the 3 nodes of its locator.
void DeformFlexbody(NodeSB const* nodes, Locator_t const* locators, Ogre::Vector3 const* src_normals, Ogre::Vector3 const& center,
    size_t num_vertices, Ogre::Vector3* dst_positions, Ogre::Vector3* dst_normals);

Ogre::AxisAlignedBox GetVertexBounds(Ogre::Vector3 const* positions, size_t num_vertices);

/// All vertices of a flexbody with the same 3 nodes. There are far fewer of them than vertices, so the bounds of a body can be
/// calculated without its vertices, for the graphics card to do those. They are never too small.
struct LocatorGroup
{
    NodeNum_t ref, nx, ny;
    Ogre::Vector3 coords_center;    //!< Of the box around the coordinates
    Ogre::Vector3 coords_half_size;
};

std::vector<LocatorGroup> GetLocatorGroups(Locator_t const* locators, size_t num_vertices);

Ogre::AxisAlignedBox GetGroupBounds(NodeSB const* nodes, std::vector<LocatorGroup> const& groups, Ogre::Vector3 const& center);

/// For the log
const char* GetFlexbodyInstructionSet();

} // namespace RoR
