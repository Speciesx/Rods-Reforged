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

#include "GfxScene.h"

#include "AppContext.h"
#include "Actor.h"
#include "ActorManager.h"
#include "AmbientOcclusion.h"
#include "ApproxMath.h"
#include "CameraCulling.h"
#include "Console.h"
#include "DustPool.h"
#include "FlexbodyGpu.h"
#include "HydraxWater.h"
#include "GameContext.h"
#include "GUIManager.h"
#include "GUIUtils.h"
#include "GUI_DirectionArrow.h"
#include "OverlayWrapper.h"
#include "LightReach.h"
#include "LightSelection.h"
#include "CabinView.h"
#include "SceneFog.h"
#include "SceneWind.h"
#include "SkyXManager.h"
#include "Snowflakes.h"
#include "TerrainGeometryManager.h"
#include "Terrain.h"
#include "TerrainObjectManager.h"
#include "Utils.h"
#include "VertexInputFix.h"

#include "imgui_internal.h"

#include <Ogre.h>

using namespace Ogre;
using namespace RoR;

// ---------------------------------------------------------------------------------------------
// Heat haze: the scene is rendered into 'rt_scene', copied into 'rt_final' (which shares the depth
// buffer), then the haze particles (own render queue) are drawn into 'rt_final' sampling 'rt_scene'
// with a noise offset, and 'rt_final' is copied to the screen. See resources/particles/heathaze.*

static const Ogre::uint8 HEATHAZE_RENDER_QUEUE = 85; // between RENDER_QUEUE_8 (80) and RENDER_QUEUE_9 (90)

/// After everything solid, before the god rays of Hydrax (81). Particles leave no depth behind: what is drawn later covers
/// them, even if it's behind. And an effect for solid things only (ambient occlusion) fits in between.
static const Ogre::uint8 PARTICLE_RENDER_QUEUE = Ogre::RENDER_QUEUE_8;

/// Only the haze is needed in the second pass, looking for everything else again took longer than drawing it
class HazeCulling: public CameraCulling
{
public:
    Ogre::AxisAlignedBox haze;

protected:
    bool IsWanted(Ogre::AxisAlignedBox const& bound) const override { return bound.intersects(haze); }
};

class RoR::HeatHazeListener: public Ogre::RenderQueueListener, public Ogre::CompositorInstance::Listener, public Ogre::SceneManager::Listener
{
public:
    Ogre::CompositorInstance* instance = nullptr;
    Ogre::RenderTarget*       target = nullptr; //!< 'rt_final' - the only place where the haze queue is rendered

    // Haze particles are only drawn by the compositor pass, never in the scene itself or other RTTs
    void renderQueueStarted(Ogre::uint8 queueGroupId, const Ogre::String& invocation, bool& skipThisInvocation) override
    {
        if (queueGroupId != HEATHAZE_RENDER_QUEUE)
            return;
        Ogre::Viewport* vp = App::GetGfxScene()->GetSceneManager()->getCurrentViewport();
        if (!target || !vp || vp->getTarget() != target)
            skipThisInvocation = true;
    }

    void notifyResourcesCreated(bool forResizeOnly) override
    {
        target = instance->getRenderTarget("rt_final");
        Ogre::TexturePtr scene_tex = instance->getTextureInstance("rt_scene", 0);
        Ogre::MaterialPtr mat = Ogre::MaterialManager::getSingleton().getByName("RoR/HeatHaze/Particle");
        if (!mat || !scene_tex)
            return;
        for (Ogre::Technique* tech : mat->getTechniques())
        {
            for (Ogre::Pass* pass : tech->getPasses())
            {
                Ogre::TextureUnitState* tus = pass->getTextureUnitState("sceneMap");
                if (tus)
                    tus->setTexture(scene_tex);
            }
        }
    }

    void notifyResourcesReleased(bool forResizeOnly) override
    {
        target = nullptr;
    }

    void preFindVisibleObjects(Ogre::SceneManager* source, Ogre::SceneManager::IlluminationRenderStage irs, Ogre::Viewport* v) override
    {
        if (target != nullptr && v->getTarget() == target)
        {
            m_culling.haze = App::GetGfxScene()->GetHeatHazeBounds();
            m_culling.Begin(v->getCamera());
        }
    }

    void postFindVisibleObjects(Ogre::SceneManager* source, Ogre::SceneManager::IlluminationRenderStage irs, Ogre::Viewport* v) override
    {
        m_culling.End();
    }

private:
    HazeCulling m_culling;
};

static bool IsHeatHazeEnabled()
{
    // Heat haze is a particle effect - off together with 'Enable particle gfx'
    return App::gfx_heathaze->getBool() && App::gfx_particles_mode->getInt() != 0;
}

/// Compositors which render the scene get the same anti-aliasing as the window. OGRE could find it out on its own, but
/// then it depends on which others are enabled at the moment when the textures are created.
static void CopyWindowFsaa(Ogre::Viewport* vp, Ogre::String const& compositor_name)
{
    const uint fsaa = vp->getTarget()->getFSAA();
    Ogre::CompositorPtr compositor = Ogre::CompositorManager::getSingleton().getByName(compositor_name);
    if (compositor == nullptr)
    {
        return;
    }

    compositor->load();
    for (size_t i = 0; i < compositor->getNumTechniques(); i++)
    {
        for (Ogre::CompositionTechnique::TextureDefinition* texture : compositor->getTechnique(i)->getTextureDefinitions())
        {
            texture->fsaa = static_cast<Ogre::uint8>(fsaa > 1 ? fsaa : 0);
        }
    }

    // See 'scene_texture.glsl'
    if (fsaa > 1 && Ogre::Root::getSingleton().getRenderSystem()->getName().find("Direct3D11") != Ogre::String::npos)
    {
        for (const char* name : { "RoR/HeatHaze/Copy", "RoR/HeatHaze/CopyWithDepth", "RoR/HeatHaze/Particle", "RoR/Ssao/Depth", "RoR/Ssao/Blur" })
        {
            Ogre::MaterialPtr mat = Ogre::MaterialManager::getSingleton().getByName(name);
            if (mat != nullptr)
            {
                mat->getTechnique(0)->getPass(0)->setFragmentProgram(mat->getName() + "_PS_MS");
            }
        }
    }
}

static bool IsReadingPrevious(Ogre::CompositorInstance* compositor)
{
    const auto& targets = compositor->getTechnique()->getTargetPasses();
    return std::any_of(targets.begin(), targets.end(),
        [](Ogre::CompositionTargetPass* t) { return t->getInputMode() == Ogre::CompositionTargetPass::IM_PREVIOUS; });
}

void GfxScene::SetupSceneCompositor()
{
    Ogre::RenderSystem* const render_system = App::GetAppContext()->GetOgreRoot()->getRenderSystem();
    Ogre::Viewport* const vp = App::GetAppContext()->GetViewport();
    if (m_scene_compositor != nullptr || vp == nullptr)
    {
        return;
    }

    // From far to near, the depth is only more exact as a floating point number. Other render systems give one to the window, too.
    m_is_float_depth_needed = render_system->isReverseDepthBufferEnabled()
        && render_system->getName().find("OpenGL 3+") != Ogre::String::npos;
    CopyWindowFsaa(vp, "RoR/Scene");
    m_scene_compositor = Ogre::CompositorManager::getSingleton().addCompositor(vp, "RoR/Scene", /*addPosition=*/0);
    if (m_scene_compositor == nullptr)
    {
        LOG("[RoR|Scene] Compositor 'RoR/Scene' not available");
    }
}

/// Ambient occlusion must only darken the light of the sky. This is for shaders which don't tell how much of it that is, see `SkyShare`:
/// from 1 without sun down to 0.5.
static float GetSkyLightShare(Ogre::SceneManager* scene_manager)
{
    const TerrainPtr& terrain = App::GetGameContext()->GetTerrain();
    SkyXManager* skyx = (terrain != nullptr) ? terrain->getSkyXManager() : nullptr;
    Ogre::Light* sun = (skyx != nullptr) ? skyx->getMainLight() : (terrain != nullptr) ? terrain->getMainLight() : nullptr;
    if (sun == nullptr || !sun->getVisible())
    {
        return 1.f;
    }

    const Ogre::ColourValue& sky_light = scene_manager->getAmbientLight();
    const Ogre::ColourValue& sunlight = sun->getDiffuseColour();
    const float sky = sky_light.r + sky_light.g + sky_light.b;
    const float total = sky + sunlight.r + sunlight.g + sunlight.b;
    return (total > 0.f) ? std::max(0.5f, sky / total) : 1.f;
}

void GfxScene::UpdateSceneCompositor()
{
    if (m_scene_compositor == nullptr)
    {
        return;
    }

    // Ambient occlusion needs the depth of the scene as a texture, that's the second technique of both compositors
    const bool is_ssao_on = App::gfx_ssao->getInt() > 0 && App::gfx_ssao_strength->getInt() > 0 && AmbientOcclusion::IsSupported();
    const Ogre::String scheme = is_ssao_on ? AmbientOcclusion::SCENE_SCHEME : Ogre::BLANKSTRING;
    m_scene_compositor->setScheme(scheme);
    if (m_heathaze_compositor != nullptr)
    {
        m_heathaze_compositor->setScheme(scheme);
    }

    // What the other compositors need: those reading the previous picture have no anti-aliasing of their own.
    // Without any, only the depth matters. Those which render the scene themselves (under water) don't need this one.
    const bool is_heathaze_on = m_heathaze_compositor != nullptr && m_heathaze_compositor->getEnabled();
    bool is_needed = m_is_float_depth_needed || is_ssao_on;
    bool is_scene_replaced = false;
    for (Ogre::CompositorInstance* compositor : m_scene_compositor->getChain()->getCompositorInstances())
    {
        if (compositor != m_scene_compositor && compositor->getEnabled())
        {
            is_scene_replaced = is_scene_replaced || !IsReadingPrevious(compositor);
            is_needed = is_ssao_on || App::GetAppContext()->GetViewport()->getTarget()->getFSAA() > 1;
        }
    }
    is_needed = is_needed && !is_heathaze_on && !is_scene_replaced;
    if (is_needed != m_scene_compositor->getEnabled())
    {
        m_scene_compositor->setEnabled(is_needed);
    }

    if (!is_ssao_on)
    {
        delete m_ssao;
        m_ssao = nullptr;
        return;
    }
    if (m_ssao == nullptr)
    {
        m_ssao = new AmbientOcclusion(m_scene_manager, PARTICLE_RENDER_QUEUE);
    }
    Ogre::CompositorInstance* scene = is_needed ? m_scene_compositor : nullptr;
    if (is_heathaze_on && !is_scene_replaced)
    {
        scene = m_heathaze_compositor;
    }
    m_ssao->Update(scene, App::gfx_ssao->getInt(), 0.01f * App::gfx_ssao_strength->getInt(), GetSkyLightShare(m_scene_manager));
}

void GfxScene::SetupHeatHaze()
{
    if (m_heathaze_compositor || !IsHeatHazeEnabled())
        return;

    Ogre::Viewport* vp = App::GetAppContext()->GetViewport();
    if (!vp)
        return;

    try
    {
        if (!Ogre::CompositorManager::getSingleton().resourceExists("RoR/HeatHaze"))
        {
            LOG("[RoR|HeatHaze] Compositor 'RoR/HeatHaze' not found, heat haze disabled");
            return;
        }
        CopyWindowFsaa(vp, "RoR/HeatHaze");
        // First, because it renders the scene: others work with the finished picture
        m_heathaze_compositor = Ogre::CompositorManager::getSingleton().addCompositor(vp, "RoR/HeatHaze", /*addPosition=*/0);
        if (!m_heathaze_compositor)
        {
            LOG("[RoR|HeatHaze] Compositor 'RoR/HeatHaze' not supported, heat haze disabled");
            return;
        }
        m_heathaze_listener = new HeatHazeListener();
        m_heathaze_listener->instance = m_heathaze_compositor;
        m_heathaze_compositor->addListener(m_heathaze_listener);
        m_scene_manager->addRenderQueueListener(m_heathaze_listener);
        m_scene_manager->addListener(m_heathaze_listener);
        m_heathaze_compositor->setAlive(true); // create the textures now, keep them while disabled
        m_heathaze_compositor->setEnabled(false); // enabled by UpdateHeatHaze() while haze particles exist
        LOG("[RoR|HeatHaze] Compositor set up");
    }
    catch (Ogre::Exception& e)
    {
        LOG("[RoR|HeatHaze] Setup failed: " + e.getDescription());
        m_heathaze_compositor = nullptr;
    }
}

void GfxScene::SetupParticleSystem(Ogre::ParticleSystem* psys)
{
    psys->setRenderQueueGroup(PARTICLE_RENDER_QUEUE);
    psys->setVisibilityFlags(DEPTHMAP_DISABLED); // not in the Hydrax depth map
    psys->setCastShadows(false);
}

Ogre::ParticleSystem* GfxScene::CreateHeatHazeParticle(std::string const& name, std::string const& templ)
{
    if (!m_heathaze_compositor || !IsHeatHazeEnabled())
        return nullptr;

    Ogre::ParticleSystem* psys = nullptr;
    try
    {
        psys = m_scene_manager->createParticleSystem(name, templ);
    }
    catch (Ogre::Exception& e)
    {
        LOG("[RoR|HeatHaze] Cannot create particle system '" + name + "': " + e.getDescription());
        return nullptr;
    }
    this->SetupParticleSystem(psys);
    psys->setRenderQueueGroup(HEATHAZE_RENDER_QUEUE);
    m_heathaze_psys.push_back(psys);
    return psys;
}

Ogre::AxisAlignedBox GfxScene::GetHeatHazeBounds() const
{
    Ogre::AxisAlignedBox bounds;
    for (Ogre::ParticleSystem* psys : m_heathaze_psys)
    {
        if (psys->getVisible() && psys->getNumParticles() > 0)
        {
            bounds.merge(psys->getWorldBoundingBox(true));
        }
    }
    return bounds;
}

void GfxScene::UpdateHeatHaze()
{
    if (!m_heathaze_compositor)
        return;

    // The compositor costs two fullscreen copies - only run it while there is something to distort
    bool active = false;
    for (Ogre::ParticleSystem* psys : m_heathaze_psys)
    {
        if (psys->isVisible() && psys->getNumParticles() > 0)
        {
            active = true;
            break;
        }
    }
    if (active != m_heathaze_compositor->getEnabled())
        m_heathaze_compositor->setEnabled(active);
}

void GfxScene::CreateDustPools()
{
    ROR_ASSERT(m_dustpools.size() == 0);
    m_dustpools["dust"]   = new DustPool(m_scene_manager, "tracks/Dust",   20);
    m_dustpools["clump"]  = new DustPool(m_scene_manager, "tracks/Clump",  20);
    m_dustpools["sparks"] = new DustPool(m_scene_manager, "tracks/Sparks", 10);
    m_dustpools["drip"]   = new DustPool(m_scene_manager, "tracks/Drip",   50);
    m_dustpools["splash"] = new DustPool(m_scene_manager, "tracks/Splash", 20);
    m_dustpools["ripple"] = new DustPool(m_scene_manager, "tracks/Ripple", 20);
}

FlexbodyGpu* GfxScene::GetFlexbodyGpu()
{
    if (!App::gfx_flexbody_gpu->getBool())
        return nullptr;

    if (m_flexbody_gpu != nullptr && !m_flexbody_gpu->IsDeviceCurrent())
    {
        delete m_flexbody_gpu;
        m_flexbody_gpu = nullptr;
        m_was_flexbody_gpu_tried = false;
    }
    if (!m_was_flexbody_gpu_tried)
    {
        m_was_flexbody_gpu_tried = true;
        m_flexbody_gpu = FlexbodyGpu::Create().release();
    }
    return m_flexbody_gpu;
}

void GfxScene::ClearScene()
{
    // All vehicles are gone by now
    delete m_flexbody_gpu;
    m_flexbody_gpu = nullptr;
    m_was_flexbody_gpu_tried = false;

    // Delete dustpools
    for (auto itor : m_dustpools)
    {
        itor.second->Discard(m_scene_manager);
        delete itor.second;
    }
    m_dustpools.clear();

    Ogre::ControllerManager::getSingleton().setTimeFactor(1.f); // in case we leave a paused simulation

    // Heat haze particles are destroyed by the scene wipe below
    m_heathaze_psys.clear();
    if (m_heathaze_compositor)
        m_heathaze_compositor->setEnabled(false);
    if (m_scene_compositor)
    {
        m_scene_compositor->setEnabled(false);
    }
    delete m_ssao;
    m_ssao = nullptr;

    // Delete game elements
    m_all_gfx_actors.clear();
    m_all_gfx_characters.clear();

    // Wipe scene manager
    m_scene_manager->clearScene();
    m_gfx_freebeams_grouping_node = nullptr;

    // Recover from the wipe
    App::GetCameraManager()->ReCreateCameraNode();
    App::GetGuiManager()->DirectionArrow.CreateArrow();
    m_gfx_freebeams_grouping_node = m_scene_manager->getRootSceneNode()->createChildSceneNode("FreeBeam Visuals");
    App::GetGfxScene()->GetEnvMap().CreateSceneNodes();
}

void GfxScene::Init()
{
    ROR_ASSERT(!m_scene_manager);
    m_scene_manager = App::GetAppContext()->GetOgreRoot()->createSceneManager();
    RoR::VertexInputFix::Install(m_scene_manager); // D3D11: constant streams for vertex inputs the geometry lacks
    RoR::SceneFog::Install(m_scene_manager); // fog mode for RoR's own shaders (sky, water, vegetation)
    RoR::LightSelection::Install(m_scene_manager);
    RoR::LightReach::Install(m_scene_manager);
    m_gfx_freebeams_grouping_node = m_scene_manager->getRootSceneNode()->createChildSceneNode("FreeBeam Visuals");

    m_skidmark_conf.LoadDefaultSkidmarkDefs();
}

float GfxScene::GetLampVisibility()
{
    const float BY_DAY = 0.15f;
    const TerrainPtr& terrain = App::GetGameContext()->GetTerrain();
    SkyXManager* skyx = (terrain != nullptr) ? terrain->getSkyXManager() : nullptr;
    return (skyx != nullptr) ? Ogre::Math::lerp(1.f, BY_DAY, skyx->GetDaylight()) : BY_DAY;
}

void GfxScene::UpdateScene(float dt)
{
    // NOTE: The `dt` parameter here is simulation time (0 when paused), not real time!
    // ================================================================================

    // Pause: freeze OGRE's frame time - texture animations (propeller spinner discs, ...), shader 'time'
    // auto params (heat haze) and the grass wind (GrassLoader) all run on it.
    const bool paused = App::sim_state->getEnum<SimState>() == SimState::PAUSED
        || App::GetGameContext()->GetActorManager()->IsSimulationPaused();
    Ogre::ControllerManager::getSingleton().setTimeFactor(paused ? 0.f : 1.f);

    // LOD range factor: mesh and material LOD distances (gfx_lod_range). OGRE compares squared distances
    const float view_distance = App::GetGameContext()->GetTerrain()->getObjectManager()->GetViewDistance();
    App::GetCameraManager()->GetCamera()->setLodBias(Ogre::Math::Clamp(App::gfx_lod_range->getFloat(), 0.1f, 10.f) * view_distance * view_distance);

    this->UpdateHeatHaze();
    this->UpdateSceneCompositor(); // After all other compositors

    // Actors - start threaded tasks
    const Ogre::Vector3 last_camera_position = App::GetCameraManager()->GetCamera()->getDerivedPosition();
    for (GfxActor* gfx_actor: m_live_gfx_actors)
    {
        gfx_actor->UpdateWheelMud(gfx_actor->GetSimDataBuffer().simbuf_physics_paused ? 0.f : dt, last_camera_position);
        gfx_actor->UpdateFlexbodies(); // Push flexbody tasks to threadpool
        gfx_actor->UpdateSmallMeshes(); // Push task for wheels, wings and submesh to threadpool
    }

    // Var
    GfxActor* player_gfx_actor = nullptr;
    if (m_simbuf.simbuf_player_actor != nullptr)
    {
        player_gfx_actor = m_simbuf.simbuf_player_actor->GetGfxActor();
    }

    // FOV
    if (m_simbuf.simbuf_camera_behavior != CameraManager::CAMERA_BEHAVIOR_STATIC)
    {
        float fov = (m_simbuf.simbuf_camera_behavior == CameraManager::CAMERA_BEHAVIOR_VEHICLE_CINECAM)
            ? App::gfx_fov_internal->getFloat() : App::gfx_fov_external->getFloat();
        RoR::App::GetCameraManager()->GetCamera()->setFOVy(Ogre::Degree(fov));
    }

    // Particles
    if (App::gfx_particles_mode->getInt() == 1)
    {
        // Generate particles as needed
        for (GfxActor* gfx_actor: m_all_gfx_actors)
        {
            float dt_actor = (!gfx_actor->GetSimDataBuffer().simbuf_physics_paused) ? dt : 0.f;
            gfx_actor->UpdateParticles(dt_actor);
        }

        // Update particle movement
        for (auto itor : m_dustpools)
        {
            itor.second->AdjustDustPoolSpeedFactor();
            itor.second->update();
        }
    }

    // Realtime reflections on player vehicle
    // IMPORTANT: Toggles visibility of all meshes -> must be done before any other visibility control is evaluated (i.e. aero propellers)
    if (player_gfx_actor != nullptr)
    {
        // Safe to be called here, only modifies OGRE objects, doesn't read any physics state.
        const auto perf_envmap = PerfNow();
        m_envmap.UpdateEnvMap(player_gfx_actor->GetSimDataBuffer().simbuf_pos, player_gfx_actor);
        PerfAdd(PERF_SCENE_ENVMAP, perf_envmap);
    }

    // Terrain - animated meshes and paged geometry
    const auto perf_terrain = PerfNow();
    App::GetGameContext()->GetTerrain()->getObjectManager()->UpdateTerrainObjects(dt);

    // Terrain - lightmap; TODO: ported as-is from Terrain::update(), is it needed? ~ only_a_ptr, 05/2018
    App::GetGameContext()->GetTerrain()->getGeometryManager()->UpdateMainLightPosition(); // TODO: Is this necessary? I'm leaving it here just in case ~ only_a_ptr, 04/2017
    App::GetGameContext()->GetTerrain()->UpdateFogMode();

    // Terrain - water
    auto water = App::GetGameContext()->GetTerrain()->getWater();
    auto gfx_water = App::GetGameContext()->GetTerrain()->getGfxWater();
    if (water)
    {
        if (player_gfx_actor != nullptr)
        {
            gfx_water->SetReflectionPlaneHeight(water->CalcWavesHeight(player_gfx_actor->GetSimDataBuffer().simbuf_pos));
        }
        else
        {
            gfx_water->SetReflectionPlaneHeight(water->GetStaticWaterHeight());
        }
        // Freeze the wave animation while the simulation is paused (pause menu, END key)
        const bool sim_paused = App::sim_state->getEnum<SimState>() != SimState::RUNNING
            || App::GetGameContext()->GetActorManager()->IsSimulationPaused();
        gfx_water->FrameStepWater(sim_paused ? 0.f : dt);
    }

    // Terrain - sky

    SkyXManager* skyx_man = App::GetGameContext()->GetTerrain()->getSkyXManager();
    if (skyx_man != nullptr)
    {
       const bool audio_paused = App::sim_state->getEnum<SimState>() != SimState::RUNNING
           || App::GetGameContext()->GetActorManager()->IsSimulationPaused();
       skyx_man->update(dt, audio_paused ? 0.f : dt); // Light update
    }
    SceneWind::Update(skyx_man != nullptr ? skyx_man->GetWind() : Ogre::Vector3::ZERO, paused ? 0.f : dt);
    CabinView::Update(App::GetCameraManager()->GetCurrentBehavior() == CameraManager::CAMERA_BEHAVIOR_VEHICLE_CINECAM);
    App::GetGameContext()->GetTerrain()->UpdateRivers();
    App::GetGameContext()->GetTerrain()->UpdateGround(App::GetCameraManager()->GetCameraNode()->_getDerivedPosition());

    PerfAdd(PERF_SCENE_TERRAIN, perf_terrain);

    // GUI - race
    if (m_simbuf.simbuf_race_in_progress != m_simbuf.simbuf_race_in_progress_prev)
    {
        if (m_simbuf.simbuf_race_in_progress) // Started
        {
            RoR::App::GetOverlayWrapper()->ShowRacingOverlay();
        }
        else // Ended
        {
            RoR::App::GetOverlayWrapper()->HideRacingOverlay();
        }
    }
    if (m_simbuf.simbuf_race_in_progress)
    {
        RoR::App::GetOverlayWrapper()->UpdateRacingGui(this);
    }

    // HUD - network labels (always update)
    for (GfxActor* gfx_actor: m_all_gfx_actors)
    {
        gfx_actor->UpdateNetLabels(dt);
    }

    // Player avatars
    for (GfxCharacter* a: m_all_gfx_characters)
    {
        a->UpdateCharacterInScene();
    }

    // Actors - update misc visuals
    const auto perf_actors = PerfNow();
    for (GfxActor* gfx_actor: m_live_gfx_actors)
    {
        float dt_actor = (!gfx_actor->GetSimDataBuffer().simbuf_physics_paused) ? dt : 0.f;
        gfx_actor->UpdateRods();
        gfx_actor->UpdateAirbrakes();
        gfx_actor->UpdateCParticles();
        gfx_actor->UpdateExhausts();
        gfx_actor->UpdateAeroEngines();
        gfx_actor->UpdatePropAnimations(dt_actor);
    }
    for (GfxActor* gfx_actor: m_all_gfx_actors)
    {
        float dt_actor = (!gfx_actor->GetSimDataBuffer().simbuf_physics_paused) ? dt : 0.f;
        // Beacon flares must always be updated
        gfx_actor->UpdateProps(dt_actor, (gfx_actor == player_gfx_actor));
        // Blinkers (turn signals) must always be updated
        gfx_actor->UpdateFlares(dt_actor, (gfx_actor == player_gfx_actor));
        gfx_actor->UpdateGlass();
    }
    PerfAdd(PERF_SCENE_ACTORS, perf_actors);
    if (player_gfx_actor != nullptr)
    {
        float dt_actor = (!player_gfx_actor->GetSimDataBuffer().simbuf_physics_paused) ? dt : 0.f;
        const auto perf_vidcam = PerfNow();
        player_gfx_actor->UpdateVideoCameras(dt_actor);
        PerfAdd(PERF_SCENE_VIDCAM, perf_vidcam);
        const auto perf_hud = PerfNow();

        // The old OGRE overlays
        if (m_simbuf.simbuf_player_actor->ar_driveable == AIRPLANE)
        {
            RoR::App::GetOverlayWrapper()->UpdateAerialHUD(player_gfx_actor);
        }
        PerfAdd(PERF_SCENE_HUD, perf_hud);
    }

    const auto perf_gui = PerfNow();
    App::GetGuiManager()->DrawSimGuiBuffered(player_gfx_actor);
    PerfAdd(PERF_SCENE_HUD, perf_gui);

    App::GetGameContext()->GetSceneMouse().UpdateVisuals();

    this->UpdateFreeBeamGfx(dt);

    // Actors - finalize threaded tasks
    const auto perf_task_wait = PerfNow();
    for (GfxActor* gfx_actor: m_live_gfx_actors)
    {
        gfx_actor->FinishSmallMeshes();
        gfx_actor->FinishFlexbodyTasks();
    }
    PerfAdd(PERF_SCENE_TASK_WAIT, perf_task_wait);

    // All meshes are ready: snow on the vehicles, and no flakes in the one with the camera inside
    const Ogre::Vector3 camera_position = App::GetCameraManager()->GetCamera()->getDerivedPosition();
    GfxActor* vehicle_around_camera = nullptr;
    if (skyx_man != nullptr && skyx_man->GetSnowflakes().IsVisible())
    {
        for (GfxActor* gfx_actor: m_all_gfx_actors)
        {
            ActorSB const& simbuf = gfx_actor->GetSimDataBuffer();
            if (simbuf.simbuf_actor_state != ActorState::DISPOSED && simbuf.simbuf_actor_state != ActorState::NETWORKED_HIDDEN
                && simbuf.simbuf_aabb.isFinite() && simbuf.simbuf_aabb.contains(camera_position)
                && (vehicle_around_camera == nullptr || gfx_actor == player_gfx_actor))
            {
                vehicle_around_camera = gfx_actor;
            }
        }
    }
    for (GfxActor* gfx_actor: m_all_gfx_actors)
    {
        gfx_actor->UpdateSnowCover(dt, camera_position, /*needs_map=*/gfx_actor == vehicle_around_camera);
    }
    if (skyx_man != nullptr)
    {
        skyx_man->GetSnowflakes().SetVehicle(vehicle_around_camera != nullptr ? &vehicle_around_camera->GetSnowCover().GetState() : nullptr);
    }
}

void GfxScene::SetParticlesVisible(bool visible)
{
    for (auto itor : m_dustpools)
    {
        itor.second->setVisible(visible);
    }
}

DustPool* GfxScene::GetDustPool(const char* name)
{
    auto found = m_dustpools.find(name);
    if (found != m_dustpools.end())
    {
        return found->second;
    }
    else
    {
        return nullptr;
    }
}

void GfxScene::RegisterGfxActor(RoR::GfxActor* gfx_actor)
{
    m_all_gfx_actors.push_back(gfx_actor);
}

void GfxScene::BufferSimulationData()
{
    m_simbuf.simbuf_player_actor = App::GetGameContext()->GetPlayerActor();
    m_simbuf.simbuf_character_pos = App::GetGameContext()->GetPlayerCharacter()->getPosition();
    m_simbuf.simbuf_sim_paused = App::GetGameContext()->GetActorManager()->IsSimulationPaused();
    m_simbuf.simbuf_sim_speed = App::GetGameContext()->GetActorManager()->GetSimulationSpeed();
    m_simbuf.simbuf_camera_behavior = App::GetCameraManager()->GetCurrentBehavior();

    // Race system
    m_simbuf.simbuf_race_time = App::GetGameContext()->GetRaceSystem().GetRaceTime();
    m_simbuf.simbuf_race_best_time = App::GetGameContext()->GetRaceSystem().GetRaceBestTime();
    m_simbuf.simbuf_race_time_diff = App::GetGameContext()->GetRaceSystem().GetRaceTimeDiff();
    m_simbuf.simbuf_race_in_progress_prev = m_simbuf.simbuf_race_in_progress;
    m_simbuf.simbuf_race_in_progress = App::GetGameContext()->GetRaceSystem().IsRaceInProgress();
    m_simbuf.simbuf_dir_arrow_target = App::GetGameContext()->GetRaceSystem().GetDirArrowTarget();
    m_simbuf.simbuf_dir_arrow_text = App::GetGameContext()->GetRaceSystem().GetDirArrowText();
    m_simbuf.simbuf_dir_arrow_visible = App::GetGameContext()->GetRaceSystem().IsDirArrowVisible();

    m_live_gfx_actors.clear();
    for (GfxActor* a: m_all_gfx_actors)
    {
        if (a->IsActorLive() || a->GetActor()->ar_gfx_dirty)
        {
            a->UpdateSimDataBuffer();
            m_live_gfx_actors.push_back(a);
            a->GetActor()->ar_gfx_dirty = false;
        }
    }

    for (GfxCharacter* a: m_all_gfx_characters)
    {
        a->BufferSimulationData();
    }
}

void GfxScene::RemoveGfxActor(RoR::GfxActor* remove_me)
{
    auto itor = std::remove(m_all_gfx_actors.begin(), m_all_gfx_actors.end(), remove_me);
    if (itor != m_all_gfx_actors.end())
    {
        m_all_gfx_actors.erase(itor, m_all_gfx_actors.end());
    }
}

void GfxScene::RegisterGfxCharacter(RoR::GfxCharacter* gfx_character)
{
    m_all_gfx_characters.push_back(gfx_character);
}

void GfxScene::RemoveGfxCharacter(RoR::GfxCharacter* remove_me)
{
    auto itor = std::remove(m_all_gfx_characters.begin(), m_all_gfx_characters.end(), remove_me);
    if (itor != m_all_gfx_characters.end())
    {
        m_all_gfx_characters.erase(itor, m_all_gfx_characters.end());
    }
}

void GfxScene::DrawNetLabel(Ogre::Vector3 scene_pos, float cam_dist, std::string const& nick, int colornum)
{
#if USE_SOCKETW

        // this ensures that the nickname is always in a readable size
        float font_size = std::max(0.6, cam_dist / 40.0);
        std::string caption;
        if (cam_dist > 1000) // 1000 ... vlen
        {
            caption =
                nick + " (" + TOSTRING((float)(ceil(cam_dist / 100) / 10.0) ) + " km)";
        }
        else if (cam_dist > 20) // 20 ... vlen ... 1000
        {
            caption =
                nick + " (" + TOSTRING((int)cam_dist) + " m)";
        }
        else // 0 ... vlen ... 20
        {
            caption = nick;
        }

        // draw with DearIMGUI

    ImVec2 screen_size = ImGui::GetIO().DisplaySize;
    World2ScreenConverter world2screen(
        App::GetCameraManager()->GetCamera()->getViewMatrix(true), App::GetCameraManager()->GetCamera()->getProjectionMatrix(), Ogre::Vector2(screen_size.x, screen_size.y));

    Ogre::Vector3 pos_xyz = world2screen.Convert(scene_pos);

    // only draw when in front of camera
    if (pos_xyz.z < 0.f)
    {
        // Align position to whole pixels, to minimize jitter.
        ImVec2 pos((int)pos_xyz.x+0.5, (int)pos_xyz.y+0.5);

        ImVec2 text_size = ImGui::CalcTextSize(caption.c_str());
        GUIManager::GuiTheme const& theme = App::GetGuiManager()->GetTheme();

        ImDrawList* drawlist = GetImDummyFullscreenWindow();
        ImGuiContext* g = ImGui::GetCurrentContext();

        ImVec2 text_pos(pos.x - ((text_size.x / 2)), pos.y - ((text_size.y / 2)));

        // Draw background rectangle
        const float PADDING = 4.f;
        drawlist->AddRectFilled(
            text_pos - ImVec2(PADDING, PADDING),
            text_pos + text_size + ImVec2(PADDING, PADDING),
            ImColor(theme.semitransparent_window_bg),
            ImGui::GetStyle().WindowRounding);

        // draw colored text
        Ogre::ColourValue color = App::GetNetwork()->GetPlayerColor(colornum);
        ImVec4 text_color(color.r, color.g, color.b, 1.f);
        drawlist->AddText(g->Font, g->FontSize, text_pos, ImColor(text_color), caption.c_str());
    }

#endif // USE_SOCKETW
}

float GfxScene::GetEffectTimeFactor(GfxActor* gfx_actor /* = nullptr */) const
{
    float speed_factor = 0.f;
    if (App::sim_state->getEnum<SimState>() == SimState::RUNNING && !App::GetGameContext()->GetActorManager()->IsSimulationPaused())
    {
        speed_factor = m_simbuf.simbuf_sim_speed;
    }

    if (gfx_actor && gfx_actor->GetSimDataBuffer().simbuf_physics_paused)
    {
        speed_factor = 0.f;
    }

    return speed_factor;
}

void GfxScene::AdjustParticleSystemTimeFactor(Ogre::ParticleSystem* psys, GfxActor* gfx_actor /* = nullptr */)
{
    psys->setSpeedFactor(this->GetEffectTimeFactor(gfx_actor));
}

void GfxScene::SetEmitterEnabled(Ogre::ParticleEmitter* emitter, bool enabled)
{
    if (emitter->getEnabled() != enabled)
    {
        emitter->setEnabled(enabled);
    }
}

void GfxScene::AddFreeBeamGfx(FreeBeamGfxRequest* rq)
{
    auto itor = std::find_if(m_gfx_freebeams.begin(), m_gfx_freebeams.end(),
        [rq](const FreeBeamGfx& obj) { return obj.fbx_id == rq->fbr_id; });
    if (itor != m_gfx_freebeams.end())
    {
        App::GetConsole()->putMessage(Console::CONSOLE_MSGTYPE_INFO, Console::CONSOLE_SYSTEM_WARNING,
            fmt::format("FreeBeamGfx with ID %d already exists, ignoring request.",rq->fbr_id));
        return;
    }

    FreeBeamGfx obj;
    obj.fbx_id = rq->fbr_id;
    obj.fbx_freeforce_primary = rq->fbr_freeforce_primary;
    obj.fbx_freeforce_secondary = rq->fbr_freeforce_secondary;
    obj.fbx_diameter = rq->fbr_diameter;

    Ogre::Entity* e = m_scene_manager->createEntity(fmt::format("FreeBeamGfx_{}", rq->fbr_id), rq->fbr_mesh_name);
    e->setMaterialName(rq->fbr_material_name);

    obj.fbx_scenenode = m_gfx_freebeams_grouping_node->createChildSceneNode(fmt::format("FreeBeamGfx_{}", rq->fbr_id));
    obj.fbx_scenenode->setScale(rq->fbr_diameter, -1, rq->fbr_diameter);
    obj.fbx_scenenode->attachObject(e);

    m_gfx_freebeams.push_back(obj);
}

void GfxScene::ModifyFreeBeamGfx(FreeBeamGfxRequest* rq)
{
    auto itor = std::find_if(m_gfx_freebeams.begin(), m_gfx_freebeams.end(),
        [rq](const FreeBeamGfx& obj) { return obj.fbx_id == rq->fbr_id; });
    if (itor == m_gfx_freebeams.end())
    {
        App::GetConsole()->putMessage(Console::CONSOLE_MSGTYPE_INFO, Console::CONSOLE_SYSTEM_WARNING,
            fmt::format("FreeBeamGfx with ID %d not found, ignoring request.", rq->fbr_id));
        return;
    }

    FreeBeamGfx& obj = *itor;
    this->RemoveFreeBeamGfx(rq->fbr_id);
    this->AddFreeBeamGfx(rq);
}

void GfxScene::RemoveFreeBeamGfx(FreeBeamGfxID_t id)
{
    auto itor = std::find_if(m_gfx_freebeams.begin(), m_gfx_freebeams.end(),
        [id](const FreeBeamGfx& obj) { return obj.fbx_id == id; });
    if (itor == m_gfx_freebeams.end())
    {
        App::GetConsole()->putMessage(Console::CONSOLE_MSGTYPE_INFO, Console::CONSOLE_SYSTEM_WARNING,
            fmt::format("FreeBeamGfx with ID %d not found, ignoring request.", id));
        return;
    }

    FreeBeamGfx& obj = *itor;
    m_scene_manager->destroyEntity((Ogre::Entity*)obj.fbx_scenenode->getAttachedObject(0));
    m_gfx_freebeams_grouping_node->removeChild(obj.fbx_scenenode);
    m_gfx_freebeams.erase(itor);
}

void GfxScene::UpdateFreeBeamGfx(float dt)
{
    for (FreeBeamGfx& freebeam : m_gfx_freebeams)
    {
        // Sanity checks - primary freeforce
        ROR_ASSERT(freebeam.fbx_id != FREEBEAMGFXID_INVALID);
        ROR_ASSERT(freebeam.fbx_freeforce_primary != FREEFORCEID_INVALID);
        ActorManager::FreeForceVec_t::iterator itor;
        const bool exists = App::GetGameContext()->GetActorManager()->FindFreeForce(freebeam.fbx_freeforce_primary, itor);
        ROR_ASSERT(exists);
        if (!exists)
        {
            continue;
        }
        FreeForce& freeforce = *itor;
        
        // Sanity checks - base actor
        ROR_ASSERT(freeforce.ffc_base_actor);
        ROR_ASSERT(freeforce.ffc_base_actor->ar_state != ActorState::DISPOSED);
        GfxActor* gfx_actor_base = freeforce.ffc_base_actor->GetGfxActor();
        ROR_ASSERT(gfx_actor_base);
        ROR_ASSERT(freeforce.ffc_base_node != NODENUM_INVALID);
        ROR_ASSERT(freeforce.ffc_base_node < freeforce.ffc_base_actor->ar_num_nodes);

        // Sanity checks - target actor
        ROR_ASSERT(freeforce.ffc_target_actor);
        ROR_ASSERT(freeforce.ffc_target_actor->ar_state != ActorState::DISPOSED);
        GfxActor* gfx_actor_target = freeforce.ffc_target_actor->GetGfxActor();
        ROR_ASSERT(gfx_actor_target);
        ROR_ASSERT(freeforce.ffc_target_node != NODENUM_INVALID);
        ROR_ASSERT(freeforce.ffc_target_node < freeforce.ffc_target_actor->ar_num_nodes);

        // Get node positions
        Ogre::Vector3 basenode_pos = gfx_actor_base->GetSimNodeBuffer()[freeforce.ffc_base_node].AbsPosition;
        Ogre::Vector3 targetnode_pos = gfx_actor_target->GetSimNodeBuffer()[freeforce.ffc_target_node].AbsPosition;

        // Do the transforms
        freebeam.fbx_scenenode->setPosition(basenode_pos.midPoint(targetnode_pos));
        freebeam.fbx_scenenode->setOrientation(GfxScene::SpecialGetRotationTo(Ogre::Vector3::UNIT_Y, (basenode_pos - targetnode_pos)));
        freebeam.fbx_scenenode->setScale(freebeam.fbx_diameter, basenode_pos.distance(targetnode_pos), freebeam.fbx_diameter);
    }
}

void GfxScene::OnFreeForceRemoved(FreeForceID_t id)
{
    auto itor_secondary = std::find_if(m_gfx_freebeams.begin(), m_gfx_freebeams.end(),
        [id](const FreeBeamGfx& obj) { return obj.fbx_freeforce_secondary == id; });
    if (itor_secondary != m_gfx_freebeams.end())
    {
        // Just clear the freeforce ID
        itor_secondary->fbx_freeforce_secondary = FREEFORCEID_INVALID;
    }
    else
    {
        auto itor_primary = std::find_if(m_gfx_freebeams.begin(), m_gfx_freebeams.end(),
            [id](const FreeBeamGfx& obj) { return obj.fbx_freeforce_primary == id; });
        if (itor_primary != m_gfx_freebeams.end())
        {
            // Remove the whole freebeam
            this->RemoveFreeBeamGfx(itor_primary->fbx_id);
        }
    }
}

void GfxScene::OnFreeForceBroken(FreeForceID_t id)
{
    auto itor = std::find_if(m_gfx_freebeams.begin(), m_gfx_freebeams.end(),
        [id](const FreeBeamGfx& obj) { return obj.fbx_freeforce_primary == id || obj.fbx_freeforce_secondary == id; });
    if (itor != m_gfx_freebeams.end())
    {
        // Remove the whole freebeam if either freeforce broke
        this->RemoveFreeBeamGfx(itor->fbx_id);
    }
}

Ogre::Quaternion RoR::GfxScene::SpecialGetRotationTo(const Ogre::Vector3& src, const Ogre::Vector3& dest)
{
    // Based on Stan Melax's article in Game Programming Gems
    Ogre::Quaternion q;
    // Copy, since cannot modify local
    Ogre::Vector3 v0 = src;
    Ogre::Vector3 v1 = dest;
    v0.normalise();
    v1.normalise();

    // NB if the crossProduct approaches zero, we get unstable because ANY axis will do
    // when v0 == -v1
    Ogre::Real d = v0.dotProduct(v1);
    // If dot == 1, vectors are the same
    if (d >= 1.0f)
    {
        return Ogre::Quaternion::IDENTITY;
    }
    if (d < (1e-6f - 1.0f))
    {
        // Generate an axis
        Ogre::Vector3 axis = Ogre::Vector3::UNIT_X.crossProduct(src);
        if (axis.isZeroLength()) // pick another if colinear
            axis = Ogre::Vector3::UNIT_Y.crossProduct(src);
        axis.normalise();
        q.FromAngleAxis(Ogre::Radian(Ogre::Math::PI), axis);
    }
    else
    {
        Ogre::Real s = fast_sqrt((1 + d) * 2);
        if (s == 0)
            return Ogre::Quaternion::IDENTITY;

        Ogre::Vector3 c = v0.crossProduct(v1);
        Ogre::Real invs = 1 / s;

        q.x = c.x * invs;
        q.y = c.y * invs;
        q.z = c.z * invs;
        q.w = s * 0.5;
    }
    return q;
}
