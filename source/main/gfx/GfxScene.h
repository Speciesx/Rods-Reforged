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

/// @file
/// @author Petr Ohlidal
/// @date   05/2018

#pragma once

#include "CameraManager.h"
#include "DrawCallBreakdown.h"
#include "ForwardDeclarations.h"
#include "EnvironmentMap.h" // RoR::GfxEnvmap
#include "GfxData.h"
#include "SimBuffers.h"
#include "Skidmark.h"

#include <map>
#include <string>
#include <memory>

namespace RoR {

class AmbientOcclusion;
class HeatHazeListener;

/// @addtogroup Gfx
/// @{

/// Provides a 3D graphical representation of the simulation
/// Idea: simulation runs at it's own constant rate, scene updates and rendering run asynchronously.
class GfxScene
{
public:

    void           Init();

    /// @name Particles
    /// @{
    void           CreateDustPools();
    void           SetupSceneCompositor(); //!< Renders the main viewport into a texture where it's needed. Once.
    void           SetupHeatHaze(); //!< Adds the heat haze compositor to the main viewport (gfx_heathaze), once.
    void           SetupParticleSystem(Ogre::ParticleSystem* psys); //!< For every new particle system: drawn after everything solid, no shadows
    Ogre::ParticleSystem* CreateHeatHazeParticle(std::string const& name, std::string const& templ); //!< nullptr if heat haze is off
    Ogre::AxisAlignedBox GetHeatHazeBounds() const;
    DustPool*      GetDustPool(const char* name);
    float          GetEffectTimeFactor(GfxActor* gfx_actor = nullptr) const; //!< How fast effects run: the simulation speed, 0 while paused
    void           AdjustParticleSystemTimeFactor(Ogre::ParticleSystem* psys, GfxActor* gfx_actor = nullptr);
    /// To be used each frame. OGRE's `setEnabled()` always emits a particle in the next frame, the emission rate wouldn't matter.
    static void    SetEmitterEnabled(Ogre::ParticleEmitter* emitter, bool enabled);
    void           SetParticlesVisible(bool visible);
    /// @}

    /// @name Freebeam Gfx
    /// @{
    void           AddFreeBeamGfx(FreeBeamGfxRequest* rq);
    void           ModifyFreeBeamGfx(FreeBeamGfxRequest* rq);
    void           RemoveFreeBeamGfx(FreeBeamGfxID_t id);
    FreeBeamGfxID_t GetFreeBeamGfxNextId() { return m_gfx_freebeam_next_id++; }
    void           UpdateFreeBeamGfx(float dt);
    void           OnFreeForceRemoved(FreeForceID_t id);
    void           OnFreeForceBroken(FreeForceID_t id);
    /// @}

    void           DrawNetLabel(Ogre::Vector3 pos, float cam_dist, std::string const& nick, int colornum);
    void           UpdateScene(float dt);
    float          GetLampVisibility(); //!< Daylight outshines the lamps of vehicles: 1 at night, little by day
    void           ClearScene();
    void           RegisterGfxActor(RoR::GfxActor* gfx_actor);
    void           RemoveGfxActor(RoR::GfxActor* gfx_actor);
    void           RegisterGfxCharacter(RoR::GfxCharacter* gfx_character);
    void           RemoveGfxCharacter(RoR::GfxCharacter* gfx_character);
    void           BufferSimulationData(); //!< Run this when simulation is halted
    GameContextSB&     GetSimDataBuffer() { return m_simbuf; }
    GfxEnvmap&     GetEnvMap() { return m_envmap; }
    DrawCallBreakdown& GetDrawCallBreakdown() { return m_draw_call_breakdown; }
    FlexbodyGpu*   GetFlexbodyGpu(); //!< Nothing if it's switched off or the graphics card can't do it
    RoR::SkidmarkConfig* GetSkidmarkConf () { return &m_skidmark_conf; }
    Ogre::SceneManager* GetSceneManager() { return m_scene_manager; }
    std::vector<GfxActor*>& GetGfxActors() { return m_all_gfx_actors; }
    std::vector<GfxCharacter*>& GetGfxCharacters() { return m_all_gfx_characters; }

    static Ogre::Quaternion SpecialGetRotationTo(const Ogre::Vector3& src, const Ogre::Vector3& dest);

private:

    std::map<std::string, DustPool *> m_dustpools;
    Ogre::SceneManager*               m_scene_manager = nullptr;
    std::vector<GfxActor*>            m_all_gfx_actors;
    std::vector<GfxActor*>            m_live_gfx_actors;
    std::vector<GfxCharacter*>        m_all_gfx_characters;
    RoR::GfxEnvmap                    m_envmap;
    GameContextSB                     m_simbuf;
    SkidmarkConfig                    m_skidmark_conf;
    DrawCallBreakdown                 m_draw_call_breakdown;
    FlexbodyGpu*                      m_flexbody_gpu = nullptr; //!< Not deleted when quitting, OGRE is gone then
    bool                              m_was_flexbody_gpu_tried = false;

    void                              UpdateSceneCompositor();
    Ogre::CompositorInstance*         m_scene_compositor = nullptr;
    bool                              m_is_float_depth_needed = false; //!< OpenGL 3+ with gfx_reversed_z
    AmbientOcclusion*                 m_ssao = nullptr; //!< Only while it's on (gfx_ssao). Not deleted when quitting, OGRE is gone then

    // Heat haze (exhaust shimmer behind jet/turboprop engines):
    void                              UpdateHeatHaze();
    std::vector<Ogre::ParticleSystem*> m_heathaze_psys;
    Ogre::CompositorInstance*         m_heathaze_compositor = nullptr;
    HeatHazeListener*                 m_heathaze_listener = nullptr;

    // Free beams GFX:
    std::vector<FreeBeamGfx>          m_gfx_freebeams;
    FreeBeamGfxID_t                   m_gfx_freebeam_next_id = 0;
    Ogre::SceneNode*                  m_gfx_freebeams_grouping_node = nullptr; //!< Only for nicer scenegraph when viewing through Inspector gadget.
};

/// @} // addtogroup Gfx

} // namespace RoR
