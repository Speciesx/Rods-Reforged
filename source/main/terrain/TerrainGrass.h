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
/// @brief Grass which was sown with the terrain editor.

#pragma once

#include "RoadFootprint.h"
#include "TObjFileFormat.h"

#include <Ogre.h>

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace Forests { class PagedGeometry; }

namespace RoR {

class TerrainObjectManager;

/// @addtogroup Terrain
/// @{

/// Each kind of grass is a 'grass2' line of the .tobj file, with a density map which stays editable.
/// All maps have the same size. Their first row is the northern edge (Z = 0).
class TerrainGrass
{
public:
    struct Field
    {
        TObjGrass                def;
        std::vector<uint8_t>     density;               //!< 255 = as dense as `def` says
        bool                     is_unsaved = false;
        Forests::PagedGeometry*  geometry = nullptr;    //!< None if vegetation is switched off
    };

    explicit TerrainGrass(TerrainObjectManager& objects): m_objects(objects) {}

    static bool IsPainted(TObjGrass const& grass);      //!< By the name of its density map
    static std::string GetDensityMapName(std::string const& material); //!< File in the terrain's folder
    static bool IsPicture(std::string const& material); //!< Just an image file, the material is made from it
    static bool IsShorePlant(std::string const& material); //!< Stands in shallow water, too
    static constexpr float MAX_SHORE_DEPTH = 1.f;

    bool Load(TObjGrass const& grass);                  //!< False if its density map can't be read
    bool Save(std::string const& resource_group);       //!< Writes the density maps which were changed. Reports errors to the console
    std::vector<TObjGrass> GetLines() const;            //!< For the .tobj file, without kinds which were mown completely

    std::map<std::string, Field> const& GetFields() const { return m_fields; } //!< By material
    Field const& Fetch(TObjGrass const& grass);         //!< Adds an empty field if there is none with this material
    void SetDefinition(TObjGrass const& grass);         //!< Changes the size or the sway of a field

    /// @name Density maps
    /// @{
    int   GetWidth() const { return m_width; }
    int   GetHeight() const { return m_height; }
    float GetTexelSize() const { return m_texel; }      //!< Meters
    void  Write(std::string const& material, Ogre::Rect const& rect, std::vector<uint8_t> const& values); //!< Call `Reload()` afterwards
    void  Reload(std::string const& material, RoadFootprint::Area const& area); //!< Shows what was changed
    /// @}

    void Update(float dt); //!< Hides what the water has flooded

private:
    void  InitGrid();
    void  Show(Field& field);
    void  Hide(Field& field);
    float GetDensityAt(Field const& field, float x, float z) const;

    TerrainObjectManager&        m_objects;
    std::map<std::string, Field> m_fields;
    int                          m_width = 0;
    int                          m_height = 0;
    float                        m_texel = 1.f;
    float                        m_water_height = 0.f;       //!< Of the sea, when it was last looked at
    float                        m_shown_water_height = 0.f; //!< ... when the grass was built
    float                        m_water_unchanged_time = 0.f;
};

/// @} // addtogroup Terrain

} // namespace RoR
