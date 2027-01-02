/*
    This source file is part of Rigs of Rods
    Copyright 2005-2012 Pierre-Michel Ricordel
    Copyright 2007-2012 Thomas Fischer
    Copyright 2013-2020 Petr Ohlidal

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

#pragma once

#include "Application.h"
#include "ConfigFile.h"
#include "GroundDeformation.h"
#include "OTCFileFormat.h"

#include <Ogre.h>
#include "TerrainHeightBlocks.h"

#include <Terrain/OgreTerrain.h>
#include <Terrain/OgreTerrainGroup.h>

#include <list>
#include <vector>

namespace RoR {

/// @addtogroup Terrain
/// @{

class TerrainPbrMaterial;

/// The layers of all pages, in their order
struct TerrainGrounds
{
    bool is_physically_based = false;
    std::vector<std::list<OTCLayer>> pages;
};

/// this class handles all interactions with the Ogre Terrain system
class TerrainGeometryManager
{
public:
    TerrainGeometryManager(Terrain* terrainManager);
    ~TerrainGeometryManager();

    bool InitTerrain(std::string otc_filename);

    Ogre::TerrainGroup* getTerrainGroup() { return m_ogre_terrain_group; };

    float getHeightAt(float x, float z);

    Ogre::Vector3 getNormalAt(float x, float y, float z);

    /// By the name of the texture which is on top there, `soil` stays as it is if that says nothing
    void GetSoilOfLayers(Ogre::Vector3 const& position, SoilProperties& soil);

    Ogre::Vector3 getMaxTerrainSize();

    TerrainHeightGrid GetHeightGrid() const; //!< Empty if the terrain is flat

    bool isFlat() { return mIsFlat; };
    RoR::OTCDocumentPtr getSpec() { return m_spec; }
    /// The terrain editor changed heights in place: drops the 'flat terrain' shortcuts of `getHeightAt()`
    void NotifyHeightsEdited();

    void UpdateMainLightPosition();
    /// Generates the materials of all terrain pages again (now, not on the next render)
    void RegenerateMaterials();
    /// Room for another ground texture. Only with physically based layers, OGRE's material has hardly any left.
    bool CanAddGround();
    /// As many textures as the current material can show
    /// @param with_relief Also their normal maps. OGRE's material leaves those of all layers out if there are too many; the physically based one never does
    int GetMaxGrounds(bool with_relief);
    bool HasPbrMaterial() { return this->getPbrMaterial() != nullptr; }
    /// Above the others and invisible until it's painted. The materials must be generated again afterwards. False if its textures can't be used.
    bool AddGround(RoR::OTCLayer const& layer);
    void RemoveLastGround(); //!< Same here
    TerrainGrounds GetGrounds() const;
    /// Other textures and maybe another kind of material for the layers there are, what was painted stays. The materials must be generated
    /// again afterwards. False if it isn't possible, nothing is changed then.
    /// @param before To be seen left of the line, see `SetCompareLine()`. Only for physically based ones, may be null
    bool SetGrounds(TerrainGrounds const& grounds, TerrainGrounds const* before);
    void SetCompareLine(float line); //!< X / distance in view space
    /// Recomputes the light map (terrain shadows from the main light) and with it the composite map.
    /// `synchronous`: done when the call returns (map loading), otherwise in the background.
    void updateLightMap(bool synchronous = false);

private:

    float getHeightAtTerrainPosition(float x, float z);

    bool getTerrainImage(int x, int y, Ogre::Image& img);
    bool loadTerrainConfig(Ogre::String filename);
    void configureTerrainDefaults();
    void LowerVisibleGround();
    void ConfigureMaterial();
    TerrainPbrMaterial* getPbrMaterial(); //!< Null if the terrain has another one
    void SetupGeometry(RoR::OTCPage& page, bool flat=false);
    void SetupBlendMaps(RoR::OTCPage& page, Ogre::Terrain* t);
    void initTerrain();
    void SetupLayers(RoR::OTCPage& page, Ogre::Terrain *terrain);
    Ogre::DataStreamPtr getPageConfig(int x, int z);

    std::shared_ptr<RoR::OTCDocument> m_spec;
    RoR::Terrain*      terrainManager;
    Ogre::TerrainGroup*  m_ogre_terrain_group;
    bool                 m_was_new_geometry_generated;

    // Terrn position lookup - ported from OGRE engine.
    Ogre::Vector3 mPos = Ogre::Vector3::ZERO;
    Ogre::Real mBase = 0.f;
    Ogre::Real mScale = 0.f;
    Ogre::uint16 mSize = 0;
    float* mHeightData = nullptr;

    bool  mIsFlat;
    float mMinHeight;
    float mMaxHeight;
};

/// @} // addtogroup Terrain

} // namespace RoR
