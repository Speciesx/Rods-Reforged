/*
    This source file is part of Rigs of Rods
    Copyright 2005-2012 Pierre-Michel Ricordel
    Copyright 2007-2012 Thomas Fischer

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
/// @author Thomas Fischer (thomas{AT}thomasfischer{DOT}biz)
/// @date   5th of July 2010

#pragma once

#include <Terrain/OgreTerrain.h>
#include <OgreShadowCameraSetupPSSM.h>
#include <OgreScriptCompiler.h>
#include <Terrain/OgreTerrainMaterialGeneratorA.h>
#include <RTShaderSystem/OgreShaderSubRenderState.h>

#include "Application.h"
#include "Application.h"

namespace RoR {

/// @addtogroup Gfx
/// @{

/// PSSM with stable cascades: every cascade covers a fixed-size area (bounding sphere of its frustum slice) and is
/// snapped to whole shadow texels, so shadow edges don't crawl or shimmer when the camera moves or turns. Each cascade
/// also culls its casters with its own projection. Based on the Ogre 14 port by Zentro (ogre_14_RTSS_2026).
class StableCSMShadowCameraSetup: public Ogre::PSSMShadowCameraSetup
{
public:
    void getShadowCamera(const Ogre::SceneManager* sm, const Ogre::Camera* cam, const Ogre::Viewport* vp,
                         const Ogre::Light* light, Ogre::Camera* texCam, size_t iteration) const override;

    /// Distance from the viewer where the slice of this shadow camera starts
    float GetCascadeStart(const Ogre::Camera* shadow_camera) const;

    /// The light direction on a fine angular grid, so the shadow maps don't shimmer while the sun moves
    static Ogre::Vector3 SnapShadowDirection(const Ogre::Vector3& light_dir);

private:
    // Distant cascades contain nearly the whole scene, but hardly change from one frame to the next. They take turns:
    // the others keep their shadow map, together with the camera it was drawn with. The map covers some more than needed,
    // so that the view can move on in the meantime; if it moves too far, the cascade is drawn at once.
    static constexpr float DISTANT_CASCADE = 50.f; //!< Meters, where such a cascade starts at least
    static constexpr float MARGIN = 0.05f;         //!< Of the radius
    static const int       TURNS = 2;              //!< Drawn in every second frame

    struct Cascade //!< As it was drawn
    {
        const Ogre::Camera* view = nullptr;
        const Ogre::Camera* shadow_camera = nullptr;
        unsigned long       frame = 0;
        Ogre::Real          radius = 0.f;
        Ogre::Vector3       center = Ogre::Vector3::ZERO;
        Ogre::Matrix3       rotation = Ogre::Matrix3::IDENTITY;
    };
    mutable std::vector<Cascade> m_cascades; //!< OGRE only has a const function for this
};

class RTSSManager
{
public:

    RTSSManager();
    ~RTSSManager();

    void SetupRTSS();

    void EnableRTSS(const Ogre::MaterialPtr& mat);

    /// Copies a material without the techniques which the RTSS generated for the original. OGRE copies them too, but the
    /// RTSS only updates the uniforms of the original: the copy keeps old lights and, if the original wasn't drawn since
    /// its shaders were built, an alpha test which discards every pixel. The copy gets its own ones when it's drawn.
    static Ogre::MaterialPtr CloneMaterial(const Ogre::Material& mat, const Ogre::String& name, const Ogre::String& new_group = "");

    /// Shadow caster rules (see InstallShadowCasterRules()):
    /// * invisible materials (no colour write) and see-through ones (blended without depth write and alpha test,
    ///   e.g. headlight beam cones) cast no shadow;
    /// * alpha tested materials (leaves, fences) get an own caster - texture + alpha test, shaded by the RTSS on
    ///   every render system - so their shadows keep the cut-out shapes instead of solid quads.
    /// @return True if the material was changed.
    static bool SetupShadowCaster(Ogre::Material& mat);

    /// Applies SetupShadowCaster() to all materials now and to every resource group parsed later (terrains,
    /// vehicles, mods). Installed once.
    static void InstallShadowCasterRules();

    /// Depth bias of the shadow casters (constant, slope scaled): without it 16-bit shadow depth (PF_DEPTH16) on large
    /// gently curved surfaces shadows itself in stripes ("acne"). Negative: OGRE's positive bias pulls depth towards
    /// the (shadow) camera.
    static constexpr float CASTER_DEPTH_BIAS = -3.f;
    static constexpr float CASTER_SLOPE_SCALE_BIAS = -6.f;

    static const char* const ALPHA_CASTER_SUFFIX; //!< Names of casters with alpha test end with it

    StableCSMShadowCameraSetup* pssmSetup = nullptr;
    Ogre::String shadow_filter = "pcf4"; //!< PCF filter of the shadow quality preset, for all receivers incl. terrain

private:
    Ogre::RTShader::SubRenderState* m_shadow_srs = nullptr; //!< PSSM receiver stage in the RTSS scheme's render state
};

/// @} // addtogroup Gfx

} // namespace RoR
