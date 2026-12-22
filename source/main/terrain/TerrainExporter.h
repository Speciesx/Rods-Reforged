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
/// @brief Packs a terrain with everything it uses into a ZIP file (terrain editor).

#pragma once

#include "Application.h"

#include <string>
#include <vector>

namespace RoR {

/// @addtogroup Terrain
/// @{

enum TerrainPackagePart
{
    PACKAGE_MAP,     //!< The terrain's own files
    PACKAGE_GROUND,  //!< Ground textures
    PACKAGE_OBJECTS, //!< Placed objects which don't come with the game
    PACKAGE_PLANTS,  //!< Same for painted trees and bushes
    PACKAGE_MODS,    //!< Whole mods: vehicles and asset packs
    PACKAGE_PARTS_COUNT
};

/// Everything a terrain needs on another computer, except what comes with the game
struct TerrainPackage
{
    struct File
    {
        std::string name;             //!< In the ZIP file
        std::string bundle_path;      //!< Folder or ZIP file it is in now
        std::string bundle_type;      //!< 'FileSystem' or 'Zip'
        std::string path_in_bundle;
        size_t      size = 0;
    };
    struct Problem
    {
        std::string text;
        std::string instance_name;    //!< The object on the terrain, may be empty
    };

    std::vector<File>        files[PACKAGE_PARTS_COUNT];
    int                      num_items[PACKAGE_PARTS_COUNT] = {}; //!< Objects, species, mods
    int                      num_standard_files = 0; //!< Used, but come with the game
    std::vector<Problem>     problems;               //!< Files which can't be found
    std::vector<std::string> credits;                //!< Where the files are from, lines of text
    std::vector<std::string> qualified_vehicles;     //!< Vehicle names in the .tobj files which mention their mod, 'mod.zip:file.truck'

    size_t GetSize(int part) const;
};

struct TerrainExportRequest
{
    std::string filename;                //!< In the 'mods' folder
    bool        parts[PACKAGE_PARTS_COUNT] = {};
    bool        write_credits = true;
    bool        check_result = true;     //!< Read the ZIP file again and compare
};

/// `map_bundle`: the folder or ZIP file with the saved terrain
TerrainPackage CollectTerrainPackage(std::string const& map_bundle_path, std::string const& map_bundle_type);

/// Replaces an existing file only once the new one is complete. Adds to `problems` what went wrong.
bool WriteTerrainPackage(TerrainPackage const& package, TerrainExportRequest const& request, std::string const& zip_path,
    std::vector<std::string>& problems);

/// @} // addtogroup Terrain

} // namespace RoR
