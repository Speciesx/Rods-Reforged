/*
    This source file is part of Rigs of Rods
    Copyright 2005-2012 Pierre-Michel Ricordel
    Copyright 2007-2012 Thomas Fischer
    Copyright 2013-2023 Petr Ohlidal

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

#pragma once

#include "Application.h"
#include "RefCountingObject.h"
#include "SimConstants.h"
#include "SurveyMapEntity.h"
#include "GroundDeformation.h"
#include "RiverWater.h"
#include "TerrainEditor.h"
#include "Wavefield.h"

#include <Ogre.h>
#include <string>

namespace RoR {

/// @addtogroup Terrain
/// @{

class Terrain : public RefCountingObject<Terrain>
{
public:
    static const int UNLIMITED_SIGHTRANGE = 4999;

    Terrain(CacheEntryPtr entry, Terrn2DocumentPtr def);
    virtual ~Terrain() override;
    bool initialize();
    void dispose();

    // PLEASE maintain same order as in 'scripting/bindings/TerrainAngelscript.cpp' and 'doc/angelscript/TerrainClass.h'

    /// @name General
    /// @{
    std::string             getTerrainName() const;
    std::string             getTerrainFileName();
    std::string             getTerrainFileResourceGroup();
    std::string             getGUID() const;
    int                     getVersion() const;
    CacheEntryPtr           getCacheEntry();
    /// @}

    /// @name Gameplay
    /// @{
    bool                    isFlat();
    float                   getHeightAt(float x, float z);
    Ogre::Vector3           getSpawnPos();
    Ogre::Degree            getSpawnRot();
    /// @}

    /// @name Subsystems
    /// @{
    void                    addSurveyMapEntity(const std::string& type, const std::string& filename, const std::string& resource_group, const std::string& caption, const Ogre::Vector3& pos, float angle, int id);
    void                    delSurveyMapEntities(int id);
    SurveyMapEntityVec&     getSurveyMapEntities();
    ProceduralManagerPtr    getProceduralManager();
    // Not exported to script:
    float                   getWaterHeight() const; //!< Of the sea, as the map has it
    TerrainGeometryManager* getGeometryManager()          { return m_geometry_manager; }
    TerrainObjectManager*   getObjectManager()            { return m_object_manager; }
    HydraxWater*            getHydraxManager()            { return m_hydrax_water; }
    SkyXManager*            getSkyXManager()              { return SkyX_manager; }
    RTSSManager*            getRTSSManager()              { return m_rtss_manager; }
    TerrainEditor*          GetTerrainEditor()            { return &m_terrain_editor; }
    Collisions*             GetCollisions()               { return m_collisions; }
    Wavefield*              getWater()                    { return m_wavefield.get(); } //!< The sea. For the water at some place, see "Water"
    IGfxWater*              getGfxWater()                 { return m_gfx_water.get(); }
    RiverWater*             GetRiverWater()               { return m_river_water.get(); } //!< `nullptr` if there are no rivers with water
    GroundDeformation*      GetGroundDeformation()        { return m_ground_deformation.get(); } //!< `nullptr` if the map or render system can't show it
    /// @}

    /// @name Water
    /// Of the sea and the rivers. Thread-safe while the physics runs. `position` also has a height: a tunnel below a river is dry.
    /// @{
    bool                    HasWater() const; //!< Anywhere
    float                   GetWaterHeightAt(Ogre::Vector3 const& position); //!< With the waves. `RiverCourse::NO_WATER`, far below everything, if there is none
    float                   GetStillWaterHeightAt(Ogre::Vector3 const& position); //!< Same without the waves
    bool                    IsUnderWater(Ogre::Vector3 const& position);
    float                   GetWaterDepthAt(float x, float z); //!< Above the ground, negative if it's dry. As the map has it, also if the water is switched off in the settings
    Ogre::Vector3           GetCurrentAt(Ogre::Vector3 const& position) const; //!< Of a river, meters per second
    Ogre::Vector3           GetWaterVelocityAt(Ogre::Vector3 const& position); //!< The current, or how the waves move the water
    /// @}

    /// @name Visuals
    /// @{
    Ogre::Light*            getMainLight()                { return m_main_light; }
    int                     getFarClip() const            { return m_sight_range; }
    float                   getPagedDetailFactor() const  { return m_paged_detail_factor; }
    /// @}

    /// @name Simulation
    /// @{
    void                    setGravity(float value);
    /// Terrain materials are generated for the scene's fog mode: when the mode changed (weather settings, diving
    /// on a map without fog), they are generated again. RTSS does this for the other materials by itself.
    void                    UpdateFogMode();
    void                    UpdateGround(Ogre::Vector3 const& camera_position); //!< The picture of the tracks
    void                    SetRivers(InlandWater const& water); //!< And lakes
    InlandWater const&      GetRivers() const             { return m_rivers; } //!< And lakes
    void                    UpdateRivers();
    void                    SetWater(bool has_water, float height); //!< Adds, removes or moves the water; it may still be switched off in the settings
    bool                    AddGround(OTCLayer const& layer); //!< See `TerrainGeometryManager::AddGround()`
    void                    RemoveLastGround();
    bool                    SetGrounds(TerrainGrounds const& grounds, TerrainGrounds const* before = nullptr); //!< See `TerrainGeometryManager::SetGrounds()`
    float                   getGravity() const            { return m_cur_gravity; }
    Ogre::Vector3           GetNormalAt(float x, float y, float z);
    /// Vehicles leave tracks (`sim_ground_deformation`). If switched off, those below vehicles stay until they have left.
    bool                    IsGroundSoft() const;
    SoilProperties          GetSoilAt(Ogre::Vector3 const& position, bool is_under_roof, ground_model_t const*& out_model); //!< As wet as it is now
    float                   GetHeightOfTracks(float x, float z);  //!< Like `getHeightAt()`, but also below the ground of the map
    Ogre::Vector3           GetNormalOfTracks(float x, float z);
    void                    NotifyHeightsEdited();                //!< By the terrain editor
    void                    CleanUpGround(std::vector<Ogre::AxisAlignedBox> const& vehicles); //!< While the physics doesn't run
    Ogre::Vector3           getMaxTerrainSize();
    Ogre::AxisAlignedBox    getTerrainCollisionAAB();
    /// @}

    /// @name Utility
    /// @{
    Terrn2DocumentPtr       GetDef();
    void                    LoadTelepoints();
    void                    LoadPredefinedActors();
    bool                    HasPredefinedActors();
    /// @}

private:

    // internal methods
    void initCamera();
    void initTerrainCollisions();
    void initFog();
    void initFogImpl();
    void initLight();
    void initObjects();
    void initScripting();
    void initAiPresets();
    void initRTSS();
    void initSkySubSystem();
    void initVegetation();
    void initWater();
    void initRivers();
    void removeWater();

    void fixCompositorClearColor();
    /// Hydrax renders the terrain into its depth map through a technique in the terrain materials
    void addHydraxDepthTechniques();
    void removeHydraxDepthTechniques();
    void regenerateMaterials();
    bool isGroundDeformationWanted() const;
    void loadTerrainObjects();

    // Managers

    TerrainObjectManager*   m_object_manager = nullptr;
    TerrainGeometryManager* m_geometry_manager = nullptr;
    std::unique_ptr<IGfxWater> m_gfx_water;
    std::unique_ptr<Wavefield> m_wavefield;
    std::unique_ptr<RiverWater> m_river_water;
    InlandWater             m_rivers;
    RiverHeights            m_river_heights; //!< Of `m_rivers`
    TerrainEditor           m_terrain_editor;
    Collisions*             m_collisions = nullptr;
    std::unique_ptr<GroundPatches>     m_ground_patches;
    std::unique_ptr<GroundDeformation> m_ground_deformation;
    RTSSManager*            m_rtss_manager = nullptr;
    SkyXManager*            SkyX_manager = nullptr;
    HydraxWater*            m_hydrax_water = nullptr;

    // Properties

    CacheEntryPtr           m_cache_entry;
    Terrn2DocumentPtr       m_def;
    float                   m_paged_detail_factor = 0.f;
    int                     m_sight_range = 1000;

    // Gameplay

    Ogre::Light*            m_main_light = nullptr;
    float                   m_cur_gravity = DEFAULT_GRAVITY;
    bool                    m_disposed = false;
    bool                    m_fog_mode_known = false;
    Ogre::FogMode           m_fog_mode = Ogre::FOG_NONE; //!< Fog mode the terrain materials were generated for
};

/// @} // addtogroup Terrain

} // namespace RoR
