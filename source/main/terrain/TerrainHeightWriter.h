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
/// @brief Writes edited terrain heights back into the files of a terrain project (terrain editor).

#pragma once

#include "TerrainPainter.h"

#include <set>
#include <string>

namespace RoR {

/// @addtogroup Terrain
/// @{

/// Writes all terrain pages as 16-bit RAW heightmaps and points the .otc files to them.
/// The terrain cache is switched off for the project: it would hide the new heights, and it is
/// shared by all terrains with the same .otc name (the project and the map it was copied from).
/// `resource_group` must hold the project's files and be writable. Reports errors to the console.
bool WriteTerrainData(std::string const& resource_group, bool write_heights,
    std::set<TerrainPainter::MapKey> const& painted_maps);

/// Turns a fresh copy of a terrain (`source_filename`: its .terrn2 file) into a terrain of its own: writes `<name>.terrn2`
/// with `Name = <name>` and removes the other .terrn2 files. Reports errors to the console.
bool RenameTerrainProject(std::string const& resource_group, std::string const& source_filename, std::string const& name);

/// Adds the .tobj file to the [Objects] section of the .terrn2 file, if missing
bool RegisterTObjFile(std::string const& resource_group, std::string const& terrn2_filename, std::string const& tobj_filename);

/// Sets `Water` and `WaterLine` in the [General] section of the .terrn2 file
bool WriteWater(std::string const& resource_group, std::string const& terrn2_filename, bool has_water, float height);

/// Sets `RiversFile` in the [General] section of the .terrn2 file
bool RegisterRiversFile(std::string const& resource_group, std::string const& terrn2_filename, std::string const& rivers_filename);

/// @} // addtogroup Terrain

} // namespace RoR
