/*
    This source file is part of Rigs of Rods
    Copyright 2005-2012 Pierre-Michel Ricordel
    Copyright 2007-2012 Thomas Fischer
    Copyright 2013-2016 Petr Ohlidal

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

#include "Terrain.h"

#include "Actor.h"
#include "ActorManager.h"
#include "CacheSystem.h"
#include "Collisions.h"
#include "ContentManager.h"
#include "GfxScene.h"
#include "GroundDeformation.h"
#include "GroundPatches.h"
#include "GUIManager.h"
#include "GUI_LoadingWindow.h"
#include "GUI_SurveyMap.h"
#include "HydraxWater.h"
#include "Language.h"
#include "RiverWater.h"
#include "SceneFog.h"
#include "ScriptEngine.h"
#include "RTSSManager.h"
#include "CaelumSkyXConverter.h"
#include "SkyLight.h"
#include "SkyXManager.h"
#include "TerrainGeometryManager.h"
#include "TerrainObjectManager.h"
#include "Terrn2FileFormat.h"
#include "Utils.h"
#include "GfxWater.h"
#include "WetSurface.h"

#include <Terrain/OgreTerrainPaging.h>
#include <Terrain/OgreTerrainGroup.h>

#include <algorithm>

using namespace RoR;
using namespace Ogre;

RoR::Terrain::Terrain(CacheEntryPtr entry, Terrn2DocumentPtr def)
    : m_collisions(0)
    , m_geometry_manager(0)
    , m_object_manager(0)
    , m_rtss_manager(0)
    , SkyX_manager(0)
    , m_sight_range(1000)
    , m_main_light(0)
    , m_paged_detail_factor(0.0f)
    , m_cur_gravity(DEFAULT_GRAVITY)
    , m_hydrax_water(nullptr)
    , m_cache_entry(entry)
    , m_def(def)
{
}

RoR::Terrain::~Terrain()
{
    if (!m_disposed)
    {
        this->dispose();
    }
}

void RoR::Terrain::dispose()
{
    if (App::app_state->getEnum<AppState>() == AppState::SHUTDOWN)
    {
        // Rush to exit
        m_ground_patches.release(); // OGRE may be gone when the terrain is deleted
        m_river_water.release();
        return;
    }

    //I think that the order is important

    if (SkyX_manager != nullptr)
    {
        delete(SkyX_manager);
        SkyX_manager = nullptr;
    }

    if (m_main_light != nullptr)
    {
        App::GetGfxScene()->GetSceneManager()->destroyAllLights();
        m_main_light = nullptr;
    }

    if (m_hydrax_water != nullptr)
    {
        m_gfx_water.reset(); // TODO: Currently needed - research and get rid of this ~ only_a_ptr, 08/2018
        m_hydrax_water = nullptr; // owned (and deleted) by m_gfx_water
    }

    m_river_water.reset();

    if (m_object_manager != nullptr)
    {
        delete(m_object_manager);
        m_object_manager = nullptr;
    }

    m_ground_patches.reset();
    if (m_geometry_manager != nullptr)
    {
        delete(m_geometry_manager);
        m_geometry_manager = nullptr;
    }

    if (m_rtss_manager != nullptr)
    {
        delete(m_rtss_manager);
        m_rtss_manager = nullptr;
    }

    if (m_collisions != nullptr)
    {
        delete(m_collisions);
        m_collisions = nullptr;
    }
    m_ground_deformation.reset();

    if (m_wavefield)
    {
        m_wavefield.reset();
    }

    if (App::GetScriptEngine()->getTerrainScriptUnit() != SCRIPTUNITID_INVALID)
    {
        App::GetScriptEngine()->unloadScript(App::GetScriptEngine()->getTerrainScriptUnit());
    }

    m_disposed = true;
}

bool RoR::Terrain::initialize()
{
    auto* loading_window = &App::GetGuiManager()->LoadingWindow;

    this->setGravity(this->m_def->gravity);

    loading_window->SetProgress(10, _L("Initializing Object Subsystem"));
    this->initObjects(); // *.odef files

    loading_window->SetProgress(14, _L("Initializing RTSS Subsystem"));
    this->initRTSS();

    loading_window->SetProgress(17, _L("Initializing Geometry Subsystem"));
    this->m_geometry_manager = new TerrainGeometryManager(this);

    loading_window->SetProgress(23, _L("Initializing Camera Subsystem"));
    this->initCamera();

    // sky, must come after camera due to m_sight_range
    loading_window->SetProgress(25, _L("Initializing Sky Subsystem"));
    this->initSkySubSystem();

    loading_window->SetProgress(27, _L("Initializing Light Subsystem"));
    this->initLight();

    loading_window->SetProgress(29, _L("Initializing Fog Subsystem"));
    this->initFog();

    loading_window->SetProgress(31, _L("Initializing Vegetation Subsystem"));
    this->initVegetation();

    this->fixCompositorClearColor();

    loading_window->SetProgress(40, _L("Loading Terrain Geometry"));
    if (m_def->custom_material_name.empty() && GroundPatches::IsSupported())
    {
        m_ground_patches.reset(new GroundPatches());
        m_ground_patches->SetEnabled(this->isGroundDeformationWanted()); // The materials are generated next
    }
    if (!this->m_geometry_manager->InitTerrain(this->m_def->ogre_ter_conf_filename))
    {
        return false; // Error already reported
    }
    if (SkyX_manager != nullptr)
    {
        SkyX_manager->UpdateSceneLight(); // Depends on the kind of ground, which is known now
    }

    loading_window->SetProgress(60, _L("Initializing Collision Subsystem"));
    this->m_collisions = new Collisions(this->getMaxTerrainSize());
    if (m_ground_patches != nullptr)
    {
        Ogre::Terrain* page = m_geometry_manager->getTerrainGroup()->getTerrain(0, 0); // The physics knows only this one
        if (page != nullptr)
        {
            const float half_size = page->getWorldSize() * 0.5f;
            const Ogre::Vector2 centre(page->getPosition().x, page->getPosition().z);
            m_ground_deformation.reset(new GroundDeformation(centre - Ogre::Vector2(half_size, half_size), centre + Ogre::Vector2(half_size, half_size)));
            m_ground_patches->SetTerrain(page, m_ground_deformation.get());
        }
    }

    loading_window->SetProgress(75, _L("Initializing Script Subsystem"));
    this->initScripting();
    this->initAiPresets();

    loading_window->SetProgress(77, _L("Initializing Water Subsystem"));
    this->initWater();

    loading_window->SetProgress(80, _L("Loading Terrain Objects"));
    this->loadTerrainObjects(); // *.tobj files
    this->initRivers();

    // init things after loading the terrain
    this->initTerrainCollisions();

    loading_window->SetProgress(90, _L("Initializing terrain light properties"));
    this->m_geometry_manager->UpdateMainLightPosition(); // Initial update takes a while
    // The light map (terrain shadows) for the sky's light as it is now, finished before the survey map renders
    // and the first frame shows - in the background the terrain stayed dark for seconds after loading and the
    // survey map was rendered without it
    this->m_geometry_manager->updateLightMap(/*synchronous=*/true);
    this->m_collisions->finishLoadingTerrain();

    this->LoadTelepoints(); // *.terrn2 file feature

    App::GetGfxScene()->CreateDustPools(); // Particle effects
    App::GetGfxScene()->SetupSceneCompositor();
    App::GetGfxScene()->SetupHeatHaze(); // Exhaust heat haze compositor (gfx_heathaze)

    loading_window->SetProgress(92, _L("Initializing Overview Map Subsystem"));
    App::GetGuiManager()->SurveyMap.CreateTerrainTextures(); // Should be done before actors are loaded, otherwise they'd show up in the static texture

    LOG(" ===== LOADING TERRAIN ACTORS " + m_cache_entry->fname);
    loading_window->SetProgress(95, _L("Loading Terrain Actors"));
    this->LoadPredefinedActors();

    LOG(" ===== TERRAIN LOADING DONE " + m_cache_entry->fname);

    App::sim_terrain_name->setStr(m_cache_entry->fname);
    App::sim_terrain_gui_name->setStr(this->m_def->name);

    return this;
}

void RoR::Terrain::initCamera()
{
    App::GetCameraManager()->GetCamera()->getViewport()->setBackgroundColour(m_def->ambient_color);
    App::GetCameraManager()->GetCameraNode()->setPosition(m_def->start_position);

    if (App::gfx_sky_mode->getEnum<GfxSkyMode>() == GfxSkyMode::SKYX)
    {
        m_sight_range = 5000;  //Force unlimited for SkyX, lower settings are glitchy
    } 
    else
    {
        m_sight_range = App::gfx_sight_range->getInt();
    } 

    if (m_sight_range < UNLIMITED_SIGHTRANGE && App::gfx_sky_mode->getEnum<GfxSkyMode>() != GfxSkyMode::SKYX)
    {
        App::GetCameraManager()->GetCamera()->setFarClipDistance(m_sight_range);
    }
    else
    {
        // disabled in global config
        if (App::gfx_water_mode->getEnum<GfxWaterMode>() != GfxWaterMode::HYDRAX)
            App::GetCameraManager()->GetCamera()->setFarClipDistance(0); //Unlimited
        else
            App::GetCameraManager()->GetCamera()->setFarClipDistance(9999 * 6); //Unlimited for hydrax and stuff
    }
}

void RoR::Terrain::initSkySubSystem()
{
    // SkyX skies
    if (App::gfx_sky_mode->getEnum<GfxSkyMode>() == GfxSkyMode::SKYX)
    {
        if (!m_def->skyx_config.empty() && ResourceGroupManager::getSingleton().resourceExistsInAnyGroup(m_def->skyx_config))
        {
            // SkyX config provided by the terrain, use it.
            SkyX_manager = new SkyXManager(m_def->skyx_config);
        }
        else
        {
            SkyX_manager = new SkyXManager("SkyXDefault.skx");

            // Caelum is no longer supported - convert the terrain's Caelum sky (if any) to SkyX.
            CaelumSkyDef caelum_def;
            if (!m_def->caelum_config.empty() && ParseCaelumSkyScript(m_def->caelum_config, caelum_def))
            {
                ApplyCaelumSkyDefToSkyX(caelum_def, SkyX_manager);
            }
        }
    }
    else
    {
        if (!m_def->cubemap_config.empty())
        {
            // use custom
            App::GetGfxScene()->GetSceneManager()->setSkyBox(true, m_def->cubemap_config, 100, true);
        }
        else
        {
            // use default
            App::GetGfxScene()->GetSceneManager()->setSkyBox(true, "tracks/skyboxcol", 100, true);
        }
    }
}

void RoR::Terrain::initLight()
{
    if (App::gfx_sky_mode->getEnum<GfxSkyMode>() == GfxSkyMode::SKYX)
    {
        m_main_light = SkyX_manager->getMainLight();
    }
    else
    {
        // No sky system - roll our own light

        // Create a light
        m_main_light = App::GetGfxScene()->GetSceneManager()->createLight("MainLight");
        //directional light for shadow
        m_main_light->setType(Light::LT_DIRECTIONAL);

        m_main_light->setDiffuseColour(m_def->ambient_color);
        m_main_light->setSpecularColour(m_def->ambient_color);
        m_main_light->setCastShadows(true);
        m_main_light->setShadowFarDistance(1000.0f);
        m_main_light->setShadowNearClipDistance(-1);

        // attach to scene node (can be retrieved by Ogre::Light::getParentSceneNode())
        Ogre::SceneNode* snode = App::GetGfxScene()->GetSceneManager()->getRootSceneNode()->createChildSceneNode();
        snode->attachObject(m_main_light);
        snode->setDirection(Ogre::Vector3(0.785, -0.423, 0.453).normalisedCopy());
    }
}

void RoR::Terrain::initFog()
{
    this->initFogImpl();
    Ogre::SceneManager* sm = App::GetGfxScene()->GetSceneManager();
    if (std::getenv("ROR_NO_FOG")) { SceneFog::SwitchOff(sm); }
    if (SkyX_manager)
        SkyX_manager->CommitFogDefaults();
    const Ogre::ColourValue fc = sm->getFogColour();
    LOG(fmt::format("[RoR|Fog] mode={} colour=({:.2f},{:.2f},{:.2f}) density={} start={} end={} caelum_file='{}' sight_range={} caelum_start={} caelum_end={}",
        (int)sm->getFogMode(), fc.r, fc.g, fc.b, sm->getFogDensity(), sm->getFogStart(), sm->getFogEnd(), m_def->caelum_config, m_sight_range, m_def->caelum_fog_start, m_def->caelum_fog_end));
}

void RoR::Terrain::initFogImpl()
{
    // Fog defined for a (formerly) Caelum terrain - rendered with SkyX, colour follows the sky.
    if (App::gfx_sky_mode->getEnum<GfxSkyMode>() == GfxSkyMode::SKYX && SkyX_manager)
    {
        const int fog_start = m_def->caelum_fog_start;
        const int fog_end = m_def->caelum_fog_end;
        if (fog_start > 0 && fog_end > fog_start)
        {
            App::GetGfxScene()->GetSceneManager()->setFog(FOG_LINEAR, m_def->ambient_color, 0.f, (float)fog_start, (float)fog_end);
            SkyX_manager->SetFogFollowsSky(true);
            return;
        }
        // Otherwise the sight range fog below - with Caelum, RoR never used Caelum's own fog mode and density either
    }

    if (m_sight_range >= UNLIMITED_SIGHTRANGE)
    {
        SceneFog::SwitchOff(App::GetGfxScene()->GetSceneManager());
    }
    else
    {
        App::GetGfxScene()->GetSceneManager()->setFog(FOG_LINEAR, m_def->ambient_color, 0.000f, m_sight_range * 0.65f, m_sight_range*0.9);
        // With SkyX the haze colour follows the sky (a fixed ambient colour of e.g. 1,1,1 would stay white at night)
        if (App::gfx_sky_mode->getEnum<GfxSkyMode>() == GfxSkyMode::SKYX && SkyX_manager)
            SkyX_manager->SetFogFollowsSky(true);
    }
}

void RoR::Terrain::initVegetation()
{
    switch (App::gfx_vegetation_mode->getEnum<GfxVegetation>())
    {
    case GfxVegetation::x20PERC:
        m_paged_detail_factor = 0.2f;
        break;
    case GfxVegetation::x50PERC:
        m_paged_detail_factor = 0.5f;
        break;
    case GfxVegetation::FULL:
        m_paged_detail_factor = 1.0f;
        break;
    default:
        m_paged_detail_factor = 0.0f;
        break;
    }
}

void RoR::Terrain::fixCompositorClearColor()
{
    // hack
    // now with extensive error checking
    if (CompositorManager::getSingleton().hasCompositorChain(App::GetCameraManager()->GetCamera()->getViewport()))
    {
        CompositorInstance* co = CompositorManager::getSingleton().getCompositorChain(App::GetCameraManager()->GetCamera()->getViewport())->_getOriginalSceneCompositor();
        if (co)
        {
            CompositionTechnique* ct = co->getTechnique();
            if (ct)
            {
                CompositionTargetPass* ctp = ct->getOutputTargetPass();
                if (ctp)
                {
                    ROR_ASSERT(ctp->getPasses().size() > 0);
                    CompositionPass* p = ctp->getPasses()[0];
                    if (p)
                    {
                        p->setClearColour(Ogre::ColourValue::Black);
                    }
                }
            }
        }
    }
}

void RoR::Terrain::initWater()
{
    // disabled in global config
    if (App::gfx_water_mode->getEnum<GfxWaterMode>() == GfxWaterMode::NONE)
        return;

    // disabled in map config
    if (!m_def->has_water)
    {
        return;
    }

    m_wavefield = std::unique_ptr<Wavefield>(new Wavefield(this->getMaxTerrainSize()));
    m_wavefield->SetStaticWaterHeight(m_def->water_height);

    if (App::gfx_water_mode->getEnum<GfxWaterMode>() == GfxWaterMode::HYDRAX)
    {
        // try to load hydrax config
        if (!m_def->hydrax_conf_file.empty() && ResourceGroupManager::getSingleton().resourceExistsInAnyGroup(m_def->hydrax_conf_file))
        {
            m_hydrax_water = new HydraxWater(m_def->water_height, m_def->hydrax_conf_file);
        }
        else
        {
            // no config provided, fall back to the default one
            m_hydrax_water = new HydraxWater(m_def->water_height);
        }

        m_gfx_water = std::unique_ptr<IGfxWater>(m_hydrax_water);

        this->addHydraxDepthTechniques();
    }
    else
    {
        m_gfx_water = std::unique_ptr<IGfxWater>(new GfxWater(this->getMaxTerrainSize(), m_def->water_height));
        m_gfx_water->SetWaterBottomHeight(m_def->water_bottom_height);
    }
}

void RoR::Terrain::initRivers()
{
    if (m_def->rivers_file.empty())
        return;

    InlandWater water;
    try
    {
        const std::string text = ResourceGroupManager::getSingleton().openResource(m_def->rivers_file, this->getTerrainFileResourceGroup())->getAsString();
        if (!water.Read(text))
        {
            LOG(fmt::format("[RoR|Terrain] '{}' is damaged, some rivers or lakes are missing", m_def->rivers_file));
        }
    }
    catch (...)
    {
        RoR::HandleGenericException("Loading the rivers");
    }
    this->SetRivers(water);
    this->UpdateRivers();
}

void RoR::Terrain::SetRivers(InlandWater const& water)
{
    m_rivers = water;
    m_river_heights = RiverHeights(water);
    if (App::gfx_water_mode->getEnum<GfxWaterMode>() == GfxWaterMode::NONE || (m_river_water == nullptr && water.IsEmpty()))
        return;

    if (m_river_water == nullptr)
    {
        App::GetGameContext()->GetActorManager()->SyncWithSimThread(); // The physics reads the waves
        m_river_water.reset(new RiverWater(App::GetGfxScene()->GetSceneManager()));
    }
    m_river_water->SetWater(water);
}

void RoR::Terrain::UpdateRivers()
{
    if (m_river_water == nullptr)
        return;

    RiverWater::Scene scene;
    scene.get_ground = [this](float x, float z) { return this->getHeightAt(x, z); };
    if (m_wavefield)
    {
        scene.sea_height = m_wavefield->GetStaticWaterHeight();
    }
    scene.water_colour = Ogre::Vector3(0.089f, 0.204f, 0.239f); // That of HydraxDefault.hdx
    if (SkyX_manager != nullptr)
    {
        scene.water_brightness = SkyX_manager->GetWaterBrightness();
        scene.water_colour = SkyX_manager->GetWaterColor() * scene.water_brightness;
        if (WetSurface::IsSupported())
        {
            scene.sky = SkyX_manager->GetSkyLight().GetTexture();
            SkyX_manager->GetSkyLight().MarkUsed();
        }
    }
    Ogre::SceneManager* scene_manager = App::GetGfxScene()->GetSceneManager();
    scene.sky_colour = SceneFog::IsOn(scene_manager) ? scene_manager->getFogColour() : m_def->ambient_color * 0.7f;

    if (m_river_water->NeedsRebuild(scene.sea_height))
    {
        App::GetGameContext()->GetActorManager()->SyncWithSimThread(); // The physics reads the waves
    }
    m_river_water->Update(scene);
}

bool RoR::Terrain::HasWater() const
{
    return m_wavefield != nullptr || (m_river_water != nullptr && m_river_water->HasWater());
}

float RoR::Terrain::GetWaterHeightAt(Ogre::Vector3 const& position)
{
    const float sea = m_wavefield ? m_wavefield->CalcWavesHeight(position) : RiverCourse::NO_WATER;
    const RiverWater::Place river = m_river_water ? m_river_water->Find(position) : RiverWater::Place();
    return river.is_water ? std::max(sea, river.height) : sea;
}

float RoR::Terrain::GetStillWaterHeightAt(Ogre::Vector3 const& position)
{
    const float sea = m_wavefield ? m_wavefield->GetStaticWaterHeight() : RiverCourse::NO_WATER;
    const RiverWater::Place river = m_river_water ? m_river_water->Find(position) : RiverWater::Place();
    return river.is_water ? std::max(sea, river.height) : sea;
}

bool RoR::Terrain::IsUnderWater(Ogre::Vector3 const& position)
{
    if (m_wavefield && m_wavefield->IsUnderWater(position)) // Faster than looking for the height
        return true;
    if (m_river_water == nullptr)
        return false;
    const RiverWater::Place river = m_river_water->Find(position);
    return river.is_water && position.y < river.height;
}

float RoR::Terrain::GetWaterDepthAt(float x, float z)
{
    const float sea = m_def->has_water ? this->getWaterHeight() : RiverCourse::NO_WATER;
    return std::max(sea, m_river_heights.GetHeight(x, z)) - this->getHeightAt(x, z);
}

Ogre::Vector3 RoR::Terrain::GetCurrentAt(Ogre::Vector3 const& position) const
{
    return m_river_water ? m_river_water->Find(position).current : Ogre::Vector3::ZERO;
}

Ogre::Vector3 RoR::Terrain::GetWaterVelocityAt(Ogre::Vector3 const& position)
{
    const RiverWater::Place river = m_river_water ? m_river_water->Find(position) : RiverWater::Place();
    if (river.is_water || m_wavefield == nullptr)
        return river.current;
    return river.current + m_wavefield->CalcWavesVelocity(position);
}

void RoR::Terrain::removeWater()
{
    App::GetGameContext()->GetActorManager()->SyncWithSimThread(); // The physics reads the waves

    this->removeHydraxDepthTechniques();
    m_gfx_water.reset();
    m_hydrax_water = nullptr; // Owned (and deleted) by `m_gfx_water`
    m_wavefield.reset();
}

void RoR::Terrain::SetWater(bool has_water, float height)
{
    m_def->has_water = has_water;
    m_def->water_height = height;
    if (!has_water)
        this->removeWater();
    else if (!m_wavefield)
        this->initWater();
    else
        m_wavefield->SetStaticWaterHeight(height);
}

void RoR::Terrain::addHydraxDepthTechniques()
{
    if (m_hydrax_water == nullptr)
        return;
    TerrainGroup::TerrainIterator ti = m_geometry_manager->getTerrainGroup()->getTerrainIterator();
    while (ti.hasMoreElements())
    {
        Ogre::Terrain* t = ti.getNext()->instance;
        if (t)
        {
            m_hydrax_water->GetHydrax()->getMaterialManager()->addDepthTechnique(t->getMaterial()->createTechnique());
        }
    }
}

void RoR::Terrain::removeHydraxDepthTechniques()
{
    if (m_hydrax_water == nullptr)
        return;
    TerrainGroup::TerrainIterator ti = m_geometry_manager->getTerrainGroup()->getTerrainIterator();
    while (ti.hasMoreElements())
    {
        Ogre::Terrain* t = ti.getNext()->instance;
        if (!t)
            continue;
        Ogre::MaterialPtr material = t->getMaterial();
        for (int i = material->getNumTechniques() - 1; i >= 0; i--)
        {
            Ogre::Technique* tech = material->getTechnique(static_cast<unsigned short>(i));
            if (tech->getName() == "_Hydrax_Depth_Technique")
            {
                m_hydrax_water->GetHydrax()->getMaterialManager()->removeDepthTechnique(tech);
                material->removeTechnique(static_cast<unsigned short>(i));
                material->compile(); // OGRE forgets which techniques are supported
            }
        }
    }
}

void RoR::Terrain::UpdateFogMode()
{
    const Ogre::FogMode mode = App::GetGfxScene()->GetSceneManager()->getFogMode();
    if (m_fog_mode_known && mode == m_fog_mode)
        return;

    if (m_fog_mode_known)
    {
        this->regenerateMaterials();
    }
    m_fog_mode = mode;
    m_fog_mode_known = true;
}

void RoR::Terrain::regenerateMaterials()
{
    // The new materials drop the old ones' techniques: Hydrax must forget its depth technique first
    this->removeHydraxDepthTechniques();
    m_geometry_manager->RegenerateMaterials();
    this->addHydraxDepthTechniques();
}

bool RoR::Terrain::AddGround(OTCLayer const& layer)
{
    App::GetGameContext()->GetActorManager()->SyncWithSimThread(); // The physics looks at the layers, too

    this->removeHydraxDepthTechniques(); // Before the layers change, see `regenerateMaterials()`
    const bool is_added = m_geometry_manager->AddGround(layer);
    if (is_added) { m_geometry_manager->RegenerateMaterials(); }
    this->addHydraxDepthTechniques();
    return is_added;
}

void RoR::Terrain::RemoveLastGround()
{
    App::GetGameContext()->GetActorManager()->SyncWithSimThread();

    this->removeHydraxDepthTechniques();
    m_geometry_manager->RemoveLastGround();
    m_geometry_manager->RegenerateMaterials();
    this->addHydraxDepthTechniques();
}

bool RoR::Terrain::SetGrounds(TerrainGrounds const& grounds, TerrainGrounds const* before)
{
    App::GetGameContext()->GetActorManager()->SyncWithSimThread();

    const TerrainGrounds old_grounds = m_geometry_manager->GetGrounds();
    this->removeHydraxDepthTechniques();
    bool is_changed = m_geometry_manager->SetGrounds(grounds, before);
    if (is_changed)
    {
        m_geometry_manager->RegenerateMaterials();
        if (grounds.is_physically_based && !m_geometry_manager->HasPbrMaterial()) // The shader doesn't work
        {
            m_geometry_manager->SetGrounds(old_grounds, nullptr);
            m_geometry_manager->RegenerateMaterials();
            is_changed = false;
        }
    }
    this->addHydraxDepthTechniques();
    if (!m_geometry_manager->HasPbrMaterial()) { m_geometry_manager->updateLightMap(); } // Was left out meanwhile
    return is_changed;
}

bool RoR::Terrain::isGroundDeformationWanted() const
{
    // In multiplayer, each player would drive on another ground
    return App::sim_ground_deformation->getBool() && App::mp_state->getEnum<MpState>() != MpState::CONNECTED;
}

bool RoR::Terrain::IsGroundSoft() const
{
    return m_ground_deformation != nullptr && m_ground_patches->IsEnabled() && this->isGroundDeformationWanted();
}

void RoR::Terrain::UpdateGround(Ogre::Vector3 const& camera_position)
{
    if (m_ground_deformation == nullptr)
        return;

    // Without tracks, the materials do without them, too
    const bool is_needed = this->isGroundDeformationWanted() || !m_ground_deformation->IsEmpty();
    if (is_needed != m_ground_patches->IsEnabled())
    {
        m_ground_patches->SetEnabled(is_needed);
        this->regenerateMaterials();
    }
    m_ground_patches->Update(camera_position, SkyX_manager);
}

void RoR::Terrain::NotifyHeightsEdited()
{
    if (m_ground_patches != nullptr)
    {
        m_ground_patches->NotifyHeightsEdited();
    }
    if (m_gfx_water)
    {
        m_gfx_water->NotifyHeightsEdited();
    }
    if (m_river_water)
    {
        m_river_water->NotifyHeightsEdited();
    }
}

void RoR::Terrain::CleanUpGround(std::vector<Ogre::AxisAlignedBox> const& vehicles)
{
    if (m_ground_deformation != nullptr)
    {
        m_ground_deformation->CleanUp(vehicles, /*all=*/!this->isGroundDeformationWanted());
    }
}

SoilProperties RoR::Terrain::GetSoilAt(Ogre::Vector3 const& position, bool is_under_roof, ground_model_t const*& out_model)
{
    const float SOAKED_FROM = 0.6f; // Damp ground is still firm
    const float USUAL_DEPTH = 0.5f; // Of the softest grounds, the others get less

    ground_model_t const* model = m_collisions->getGroundModelAt(position.x, position.z);
    out_model = model;
    SoilProperties soil = model->soil;
    if (!m_collisions->hasLandUse())
    {
        m_geometry_manager->GetSoilOfLayers(position, soil); // The friction is the same everywhere, but this can be seen
    }
    if (soil.IsHard() && model->solid_ground_level != 0.f)
    {
        bool is_known = false;
        soil = SoilProperties::FromName("mud", is_known);
    }
    if (soil.IsHard())
        return soil;
    soil.ScaleDepth(std::max(App::sim_ground_max_depth->getFloat(), 0.f) / USUAL_DEPTH);

    float wetness = 0.f;
    if (position.y < this->GetStillWaterHeightAt(position) + 0.1f)
    {
        wetness = 1.f;
    }
    else if (SkyX_manager != nullptr && !is_under_roof)
    {
        const float soaked = Ogre::Math::Clamp((SkyX_manager->GetGroundWetness() - SOAKED_FROM) / (1.f - SOAKED_FROM), 0.f, 1.f);
        wetness = soaked * (0.85f + 0.15f * SkyX_manager->GetPuddles());
        soil = soil.BelowSnow(SkyX_manager->GetLyingSnow()); // Which has tracks of its own
    }
    return soil.WithWater(wetness);
}

float RoR::Terrain::GetHeightOfTracks(float x, float z)
{
    return this->getHeightAt(x, z) - ((m_ground_deformation != nullptr) ? m_ground_deformation->GetDepth(x, z) : 0.f);
}

Ogre::Vector3 RoR::Terrain::GetNormalOfTracks(float x, float z)
{
    const float DISTANCE = GroundDeformation::POINT;
    return Ogre::Vector3(this->GetHeightOfTracks(x - DISTANCE, z) - this->GetHeightOfTracks(x + DISTANCE, z), 2.f * DISTANCE,
        this->GetHeightOfTracks(x, z - DISTANCE) - this->GetHeightOfTracks(x, z + DISTANCE)).normalisedCopy();
}

void RoR::Terrain::initRTSS()
{
    m_rtss_manager = new RTSSManager();
    m_rtss_manager->SetupRTSS();
}

void RoR::Terrain::loadTerrainObjects()
{
    for (std::string tobj_filename : m_def->tobj_files)
    {
        m_object_manager->LoadTObjFile(tobj_filename);
    }
    m_object_manager->RefreshRailTracks();
    this->getProceduralManager()->updateJunctions(); // Roads may join others which are loaded later
    m_object_manager->ClearRoads();
    m_object_manager->BakeStaticObjects(); // gfx_static_objects
    this->getProceduralManager()->buildFarRoads();
}

void RoR::Terrain::initTerrainCollisions()
{
    if (!m_def->traction_map_file.empty())
    {
        m_collisions->setupLandUse(m_def->traction_map_file.c_str());
    }
}

void RoR::Terrain::initScripting()
{
#ifdef USE_ANGELSCRIPT
    // suspend AS logging, so we dont spam the users screen with initialization messages
    App::GetScriptEngine()->setForwardScriptLogToConsole(false);

    bool loaded = false;

    for (std::string as_filename : m_def->as_files)
    {
        loaded |= this->getObjectManager()->LoadTerrainScript(as_filename);
    }

    if (!loaded)
    {
        // load a default script that does the most basic things
        this->getObjectManager()->LoadTerrainScript(DEFAULT_TERRAIN_SCRIPT);
    }

    // finally resume AS logging
    App::GetScriptEngine()->setForwardScriptLogToConsole(true);
#endif //USE_ANGELSCRIPT
}

void RoR::Terrain::initAiPresets()
{
    // Load 'bundled' AI presets - see section `[AI Presets]` in terrn2 file format
    // ----------------------------------------------------------------------------

    App::GetGuiManager()->TopMenubar.LoadBundledAiPresets(this);
}

void RoR::Terrain::setGravity(float value)
{
    m_cur_gravity = value;
}

void RoR::Terrain::initObjects()
{
    m_object_manager = new TerrainObjectManager(this);
}

Ogre::AxisAlignedBox RoR::Terrain::getTerrainCollisionAAB()
{
    return m_collisions->getCollisionAAB();
}

Ogre::Vector3 RoR::Terrain::getMaxTerrainSize()
{
    if (!m_geometry_manager)
        return Vector3::ZERO;
    return m_geometry_manager->getMaxTerrainSize();
}

float RoR::Terrain::getHeightAt(float x, float z)
{
    return m_geometry_manager->getHeightAt(x, z);
}

Ogre::Vector3 RoR::Terrain::GetNormalAt(float x, float y, float z)
{
    return m_geometry_manager->getNormalAt(x, y, z);
}

bool RoR::Terrain::isFlat()
{
    if (m_disposed)
        return false;
    else
        return m_geometry_manager->isFlat();
}

void RoR::Terrain::LoadTelepoints()
{
    if (m_object_manager)
        m_object_manager->LoadTelepoints();
}

void RoR::Terrain::LoadPredefinedActors()
{
    if (m_object_manager)
        m_object_manager->LoadPredefinedActors();
}

bool RoR::Terrain::HasPredefinedActors()
{
    if (m_object_manager)
        return m_object_manager->HasPredefinedActors();
    return false;
}

ProceduralManagerPtr RoR::Terrain::getProceduralManager()
{
    return m_object_manager->getProceduralManager();
}

std::string RoR::Terrain::getTerrainFileName()
{
    return m_cache_entry->fname;
}

std::string RoR::Terrain::getTerrainFileResourceGroup()
{
    return m_cache_entry->resource_group;
}

void RoR::Terrain::addSurveyMapEntity(const std::string& type, const std::string& filename, const std::string& resource_group, const std::string& caption, const Ogre::Vector3& pos, float angle, int id)
{
    m_object_manager->m_map_entities.push_back(SurveyMapEntity(type, caption, filename, resource_group, pos, Ogre::Radian(angle), id));
}

void RoR::Terrain::delSurveyMapEntities(int id)
{
    EraseIf(m_object_manager->m_map_entities, [id](const SurveyMapEntity& e) { return e.id == id; });
}

SurveyMapEntityVec& RoR::Terrain::getSurveyMapEntities()
{
    return m_object_manager->m_map_entities;
}

Terrn2DocumentPtr RoR::Terrain::GetDef() { return m_def; }

std::string   RoR::Terrain::getTerrainName() const { return m_def->name; }

std::string   RoR::Terrain::getGUID() const { return m_def->guid; }

int           RoR::Terrain::getVersion() const { return m_def->version; }

CacheEntryPtr RoR::Terrain::getCacheEntry() { return m_cache_entry; }

Ogre::Vector3 RoR::Terrain::getSpawnPos() { return m_def->start_position; }

Ogre::Degree RoR::Terrain::getSpawnRot() { return m_def->start_rotation; }

float         RoR::Terrain::getWaterHeight() const { return m_def->water_height; }
