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

#include "RTSSManager.h"

#include "Actor.h"
#include "CameraManager.h"
#include "GfxScene.h"
#include "LightReach.h"
#include "SkyShare.h"
#include "LightSelection.h"
#include "AppContext.h"
#include "SnowCover.h"
#include "WetSurface.h"

#include <Ogre.h>
#include <Terrain/OgreTerrain.h>
#include <Overlay/OgreOverlayContainer.h>
#include <OgreMaterialManager.h>
#include <RTShaderSystem/OgreRTShaderSystem.h>

using namespace Ogre;
using namespace RoR;

const char* const RTSSManager::ALPHA_CASTER_SUFFIX = "/RoRShadowCaster";

namespace {

const char* NO_SHADOW_CASTER_MAT = "RoR/NoShadowCaster";
const char* SHADOW_CASTER_MAT = "RoR/ShadowCaster";
const char* ALPHA_CASTER_SUFFIX = RTSSManager::ALPHA_CASTER_SUFFIX;

/// Shadow caster that draws nothing (writes neither colour nor depth)
MaterialPtr GetNoShadowCaster()
{
    MaterialPtr mat = MaterialManager::getSingleton().getByName(NO_SHADOW_CASTER_MAT, RGN_DEFAULT);
    if (!mat)
    {
        mat = MaterialManager::getSingleton().create(NO_SHADOW_CASTER_MAT, RGN_DEFAULT);
        mat->setReceiveShadows(false);
        Pass* pass = mat->getTechnique(0)->getPass(0);
        pass->setLightingEnabled(false);
        pass->setColourWriteEnabled(false);
        pass->setDepthWriteEnabled(false);
    }
    return mat;
}

bool IsShadowCasterMaterial(const Material& mat)
{
    const String& name = mat.getName();
    return name == SHADOW_CASTER_MAT || name == NO_SHADOW_CASTER_MAT
        || StringUtil::endsWith(name, ALPHA_CASTER_SUFFIX, false)
        || StringUtil::endsWith(name, "/ShadowCaster", false);
}

/// Shared caster for everything without an own caster: depth only, with depth bias. Shaded by the RTSS
/// (technique resolver) like OGRE's default caster.
MaterialPtr GetSharedShadowCaster()
{
    MaterialPtr mat = MaterialManager::getSingleton().getByName(SHADOW_CASTER_MAT, RGN_DEFAULT);
    if (!mat)
    {
        mat = MaterialManager::getSingleton().create(SHADOW_CASTER_MAT, RGN_DEFAULT);
        mat->setReceiveShadows(false);
        Pass* pass = mat->getTechnique(0)->getPass(0);
        // The caster only writes depth - no lighting (RTSS would add per-pixel lighting, reading NORMAL;
        // D3D11 fails on meshes without normals, e.g. terrain)
        pass->setLightingEnabled(false);
        pass->setDepthBias(RTSSManager::CASTER_DEPTH_BIAS, RTSSManager::CASTER_SLOPE_SCALE_BIAS);
    }
    return mat;
}

/// Caster of an alpha tested material: its first texture + alpha test, no shaders (the RTSS adds them). OGRE would
/// otherwise copy texture and alpha test into a fixed function pass per object, which GL3+, D3D11 and Vulkan can't
/// draw: the leaves cast solid quads.
MaterialPtr GetAlphaTestedCaster(const Material& mat, const Pass& src)
{
    const String name = mat.getName() + ALPHA_CASTER_SUFFIX;
    MaterialPtr caster = MaterialManager::getSingleton().getByName(name, mat.getGroup());
    if (caster)
        return caster;

    caster = MaterialManager::getSingleton().create(name, mat.getGroup());
    caster->setReceiveShadows(false);
    Pass* pass = caster->getTechnique(0)->getPass(0);
    pass->setLightingEnabled(false);
    pass->setAlphaRejectSettings(src.getAlphaRejectFunction(), src.getAlphaRejectValue());
    pass->setCullingMode(src.getCullingMode());
    pass->setManualCullingMode(src.getManualCullingMode());
    pass->setDepthBias(RTSSManager::CASTER_DEPTH_BIAS, RTSSManager::CASTER_SLOPE_SCALE_BIAS);
    if (src.getNumTextureUnitStates() > 0) // copy constructor with the new parent (operator= keeps the source pass)
        pass->addTextureUnitState(OGRE_NEW TextureUnitState(pass, *src.getTextureUnitState(0)));
    return caster;
}

void ApplyShadowCasterRules(const String& groupName)
{
    int changed = 0;
    auto it = MaterialManager::getSingleton().getResourceIterator();
    while (it.hasMoreElements())
    {
        MaterialPtr mat = static_pointer_cast<Material>(it.getNext());
        if (!groupName.empty() && mat->getGroup() != groupName)
            continue;
        if (RTSSManager::SetupShadowCaster(*mat))
            changed++;
    }
    if (changed > 0)
        LOG(fmt::format("[RoR|Gfx] Shadow casters: {} materials in {} set up", changed,
            groupName.empty() ? String("all groups") : "group '" + groupName + "'"));
}

/// When the RTSS builds its shaders anew (fog, lights or shadow settings changed), it unloads their materials. They are
/// loaded again when an object with them is drawn, but nobody does it for the caster of a material with own shaders
/// (trees). OGRE silently takes the shared caster then: the leaves cast solid quads.
class ShadowCasterReloader: public Resource::Listener, public SceneManager::Listener
{
public:
    void unloadingComplete(Resource* caster) override
    {
        m_unloaded.push_back(caster->getHandle()); // Not the pointer, the material may be about to be deleted
    }

    /// Follows the RTSS, which has built its shaders in the same event
    void preFindVisibleObjects(SceneManager* source, SceneManager::IlluminationRenderStage stage, Viewport* viewport) override
    {
        if (stage != SceneManager::IRS_RENDER_TO_TEXTURE || m_unloaded.empty())
            return;

        std::vector<ResourceHandle> unloaded;
        unloaded.swap(m_unloaded);
        for (ResourceHandle handle : unloaded)
        {
            const ResourcePtr caster = MaterialManager::getSingleton().getByHandle(handle);
            if (caster != nullptr)
            {
                caster->load();
            }
        }
    }

private:
    std::vector<ResourceHandle> m_unloaded;
};

ShadowCasterReloader* GetShadowCasterReloader()
{
    static ShadowCasterReloader* reloader = new ShadowCasterReloader(); // Never deleted, the materials refer to it until OGRE shuts down
    return reloader;
}

class ShadowCasterRulesListener: public ResourceGroupListener
{
public:
    void resourceGroupScriptingEnded(const String& groupName) override
    {
        if (App::gfx_shadow_type->getEnum<GfxShadowType>() == GfxShadowType::PSSM)
            ApplyShadowCasterRules(groupName);
    }
};

} // namespace

RTSSManager::RTSSManager()
{
}

RTSSManager::~RTSSManager()
{
    // Remove the shadow stage from the RTSS scheme again, otherwise every terrain load adds another one
    auto* shaderGen = RTShader::ShaderGenerator::getSingletonPtr();
    if (m_shadow_srs && shaderGen)
    {
        shaderGen->getRenderState(MSN_SHADERGEN)->removeSubRenderState(m_shadow_srs);
        shaderGen->invalidateScheme(MSN_SHADERGEN);
        m_shadow_srs = nullptr;
    }
    Ogre::SceneManager* sm = App::GetGfxScene() ? App::GetGfxScene()->GetSceneManager() : nullptr;
    if (sm)
    {
        sm->removeListener(GetShadowCasterReloader());
    }
    if (pssmSetup && sm)
    {
        sm->setShadowTechnique(SHADOWTYPE_NONE);
        sm->setShadowCameraSetup(ShadowCameraSetupPtr()); // deletes `pssmSetup`
        pssmSetup = nullptr;
    }
}

MaterialPtr RTSSManager::CloneMaterial(const Material& mat, const String& name, const String& new_group)
{
    MaterialPtr copy = mat.clone(name, new_group);
    // The copy is also as far loaded as the original. If that's only prepared, OGRE wouldn't look again which techniques
    // are supported after they have changed: the copy would have none, and what uses it is drawn with the default material.
    copy->unload();

    const Ogre::RTShader::ShaderGenerator* generator = Ogre::RTShader::ShaderGenerator::getSingletonPtr();
    if (generator != nullptr && generator->hasShaderBasedTechnique(mat, MSN_DEFAULT, MSN_SHADERGEN))
    {
        for (int i = copy->getNumTechniques() - 1; i >= 0; i--)
        {
            if (copy->getTechnique(i)->getSchemeName() == MSN_SHADERGEN)
            {
                copy->removeTechnique(i);
            }
        }
    }
    return copy;
}

bool RTSSManager::SetupShadowCaster(Material& mat)
{
    if (IsShadowCasterMaterial(mat))
        return false;

    bool changed = false;
    for (Technique* tech : mat.getTechniques())
    {
        if (tech->getSchemeName() != MaterialManager::DEFAULT_SCHEME_NAME || tech->getNumPasses() == 0)
            continue;

        // Keep the author's shadow_caster_material
        const MaterialPtr cur = tech->getShadowCasterMaterial();
        if (cur && !StringUtil::endsWith(cur->getName(), ALPHA_CASTER_SUFFIX, false))
        {
            cur->addListener(GetShadowCasterReloader());
            continue;
        }

        bool invisible = true;
        for (const Pass* pass : tech->getPasses())
            invisible = invisible && !pass->getColourWriteEnabled();

        const Pass* first = tech->getPass(0);
        const bool seeThrough = first->isTransparent() && !first->getDepthWriteEnabled()
            && first->getAlphaRejectFunction() == CMPF_ALWAYS_PASS;

        if (invisible || seeThrough)
        {
            if (cur != GetNoShadowCaster())
            {
                tech->setShadowCasterMaterial(GetNoShadowCaster());
                changed = true;
            }
        }
        else if (first->getAlphaRejectFunction() != CMPF_ALWAYS_PASS && !cur)
        {
            tech->setShadowCasterMaterial(GetAlphaTestedCaster(mat, *first));
            changed = true;
        }

        if (tech->getShadowCasterMaterial() != nullptr)
        {
            tech->getShadowCasterMaterial()->addListener(GetShadowCasterReloader());
        }
    }
    return changed;
}

void RTSSManager::InstallShadowCasterRules()
{
    static ShadowCasterRulesListener listener;
    static bool installed = false;
    if (!installed)
    {
        installed = true;
        ResourceGroupManager::getSingleton().addResourceGroupListener(&listener);
    }
    ApplyShadowCasterRules(""); // materials parsed before (RoR's resource packs, this terrain)
}

void RTSSManager::SetupRTSS()
{
    // Per-pixel lighting: the RTSS default is per-vertex, which lights whole (large) tree/leaf quads
    // as blocks when a spotlight (headlights) only touches some of their vertices.
    static bool perPixelAdded = false; // ShaderGenerator outlives terrains - add the template only once
    if (!perPixelAdded)
    {
        perPixelAdded = true;
        auto* shaderGen = Ogre::RTShader::ShaderGenerator::getSingletonPtr();
        auto* renderState = shaderGen->getRenderState(Ogre::MSN_SHADERGEN);
        renderState->addTemplateSubRenderState(shaderGen->createSubRenderState(RTShader::SRS_PER_PIXEL_LIGHTING));

        // RTSS sizes its light arrays from the number of lights in the frustum, which has no upper bound: the flares of
        // one vehicle alone push it past 70. On D3D9 the oversized arrays overrun the ps_3_0 constant registers and the
        // shader fails to assemble, elsewhere every change of the visible light count rebuilds the shaders.
        renderState->setLightCountAutoUpdate(false);
        renderState->setLightCount(LightSelection::GetMaxLights());
        LightReach::AddShaderStage(renderState, /*is_light_limited:*/true);
        SkyShare::AddShaderStage(renderState);

        WetSurface::Install();
        SnowCover::Install();
    }

    // RTSS PSSM3
    if(App::gfx_shadow_type->getEnum<GfxShadowType>() == GfxShadowType::PSSM)
    {
        // The shadow caster only writes depth - it needs no lighting. The default material has lighting on,
        // which makes RTSS add per-pixel lighting (reads NORMAL); D3D11 fails on meshes without normals (terrain).
        Ogre::MaterialPtr casterMat = Ogre::MaterialManager::getSingleton().getByName("Ogre/TextureShadowCaster");
        if (casterMat)
        {
            casterMat->setLightingEnabled(false);
        }

        // Quality presets (gfx_shadow_quality): shadow map size, number of PSSM splits, shadow distance, PCF filter
        struct ShadowPreset { unsigned short tex_size; size_t splits; float far_dist; const char* filter; };
        static const ShadowPreset PRESETS[] =
        {
            { 1024, 2, 150.f, "pcf4"  }, // Low
            { 1024, 3, 250.f, "pcf4"  }, // Medium
            { 2048, 4, 400.f, "pcf16" }, // High: 4 splits - with 3 the last one spread one map over 55..400 m
            { 4096, 4, 600.f, "pcf16" }, // Ultra
        };
        const int quality = Ogre::Math::Clamp(App::gfx_shadow_quality->getInt(), 0, 3);
        const ShadowPreset& preset = PRESETS[quality];

        Ogre::SceneManager* sm = App::GetGfxScene()->GetSceneManager();
        sm->setShadowTechnique(SHADOWTYPE_TEXTURE_MODULATIVE_INTEGRATED);
        sm->setShadowFarDistance(preset.far_dist); // same as the last split - no casters beyond it
        sm->setShadowTextureCountPerLightType(Ogre::Light::LT_DIRECTIONAL, preset.splits);
        sm->setShadowTextureSettings(preset.tex_size, preset.splits, PF_DEPTH16); // 16 bit depth: half the memory/bandwidth of 32 bit
        sm->setShadowTextureSelfShadow(true);
        // Casters draw their front faces. OGRE's default draws the back faces (less self-shadowing acne), but then
        // single-sided meshes - ground plates, roads, terrain object floors, very common in maps - cast nothing:
        // the light passes through them and their objects' shadows land a second time on the terrain below.
        // The caster depth bias below keeps the lit side free of acne.
        sm->setShadowCasterRenderBackFaces(false);

        // Shared caster with depth bias; alpha tested materials (leaves) and invisible ones get their own
        sm->setShadowTextureCasterMaterial(GetSharedShadowCaster());
        InstallShadowCasterRules();
        sm->addListener(GetShadowCasterReloader());

        // Stable cascades (see StableCSMShadowCameraSetup), from 1 m - the camera's near clip would make the first
        // cascade tiny. Split distances 80 % logarithmic, 20 % uniform: with 0.9 the first cascade ended at 14 m and the
        // middle distances (40..150 m, where most of the scene is seen) got the coarse last cascade.
        pssmSetup = new StableCSMShadowCameraSetup();
        pssmSetup->calculateSplitPoints(preset.splits, 1.f, preset.far_dist, 0.8f);
        pssmSetup->setSplitPadding(1.f);

        auto* mShaderGenerator = Ogre::RTShader::ShaderGenerator::getSingletonPtr();
        auto* schemRenderState = mShaderGenerator->getRenderState(Ogre::MSN_SHADERGEN);

        sm->setShadowCameraSetup(ShadowCameraSetupPtr(pssmSetup));
        auto subRenderState = mShaderGenerator->createSubRenderState(RTShader::SRS_INTEGRATED_PSSM3);
        // The shader must know the splits - without them it samples only the first shadow map,
        // while the other splits are still rendered every frame (wasted) and distant shadows are missing.
        subRenderState->setParameter("split_points", pssmSetup->getSplitPoints());
        shadow_filter = preset.filter;
        subRenderState->setParameter("filter", shadow_filter);
        schemRenderState->addTemplateSubRenderState(subRenderState);
        m_shadow_srs = subRenderState; // removed again by the destructor (terrain reload)
        mShaderGenerator->invalidateScheme(Ogre::MSN_SHADERGEN);

        LOG(fmt::format("[RoR|Gfx] Shadows: quality {}, {}x{} x{} splits, distance {:.0f} m, {}",
            quality, preset.tex_size, preset.tex_size, preset.splits, preset.far_dist, preset.filter));
    }

    // PBR
    //auto subRenderStateNP = mShaderGenerator->createSubRenderState(Ogre::RTShader::SRS_NORMALMAP);
    //schemRenderState->addTemplateSubRenderState(subRenderStateNP);
    //subRenderStateNP->setParameter("texture", "Grass004_1K_NormalGL.jpg");

    //auto subRenderStateMR = mShaderGenerator->createSubRenderState(Ogre::RTShader::SRS_COOK_TORRANCE_LIGHTING);
    //schemRenderState->addTemplateSubRenderState(subRenderStateMR);
    //subRenderStateMR->setParameter("texture", "Grass004_1K_Roughness.jpg");
}

void RTSSManager::EnableRTSS(const MaterialPtr& mat)
{
    Ogre::RTShader::ShaderGenerator* mShaderGenerator = Ogre::RTShader::ShaderGenerator::getSingletonPtr();
    mShaderGenerator->createShaderBasedTechnique(*mat, Ogre::MaterialManager::DEFAULT_SCHEME_NAME, Ogre::RTShader::ShaderGenerator::DEFAULT_SCHEME_NAME);
}

Ogre::Vector3 StableCSMShadowCameraSetup::SnapShadowDirection(const Ogre::Vector3& light_dir)
{
    const Ogre::Real STEP = Ogre::Degree(0.05f).valueRadians();
    const Ogre::Vector3 d = light_dir.normalisedCopy();
    const Ogre::Real azimuth = Ogre::Math::Floor(std::atan2(d.z, d.x) / STEP + 0.5f) * STEP;
    const Ogre::Real elevation = Ogre::Math::Floor(std::asin(Ogre::Math::Clamp(d.y, -1.f, 1.f)) / STEP + 0.5f) * STEP;
    return Ogre::Vector3(std::cos(elevation) * std::cos(azimuth), std::sin(elevation), std::cos(elevation) * std::sin(azimuth));
}

float StableCSMShadowCameraSetup::GetCascadeStart(const Ogre::Camera* shadow_camera) const
{
    for (size_t i = 0; i < m_cascades.size(); i++)
    {
        if (m_cascades[i].shadow_camera == shadow_camera)
        {
            return this->getSplitPoints()[i];
        }
    }
    return 0.f;
}

void StableCSMShadowCameraSetup::getShadowCamera(const SceneManager* sm, const Camera* cam, const Viewport* vp,
                                                 const Light* light, Camera* texCam, size_t iteration) const
{
    // Ogre::PSSMShadowCameraSetup::getShadowCamera(), changed to fixed-size cascades snapped to whole texels
    if (light->getType() != Light::LT_DIRECTIONAL)
    {
        texCam->getViewport()->setAutoUpdated(true);
        DefaultShadowCameraSetup::getShadowCamera(sm, cam, vp, light, texCam, iteration);
        return;
    }

    // This cascade's slice of the view frustum (padded, neighbouring cascades overlap a little)
    const SplitPointList& splits = this->getSplitPoints();
    Real nearDist = splits[iteration];
    Real farDist = splits[iteration + 1];
    if (iteration > 0)
        nearDist -= this->getSplitPadding();
    if (iteration < this->getSplitCount() - 1)
        farDist += this->getSplitPadding();

    // Bounding sphere of the slice. Its radius only depends on FOV, aspect and split distances: the shadow map
    // covers the same world area whichever way the camera turns.
    const Real tanY = Math::Tan(cam->getFOVy() * 0.5f);
    const Real tanX = tanY * cam->getAspectRatio();
    const Real kNear = (tanX * tanX + tanY * tanY) * nearDist * nearDist;
    const Real kFar = (tanX * tanX + tanY * tanY) * farDist * farDist;
    // Centre on the view axis, at the distance that gives the smallest sphere
    Real z = (farDist * farDist - nearDist * nearDist + kFar - kNear) / (2.f * (farDist - nearDist));
    z = Math::Clamp(z, nearDist, farDist);
    Real radius = Math::Sqrt(std::max((farDist - z) * (farDist - z) + kFar, (z - nearDist) * (z - nearDist) + kNear));
    const bool isDistant = splits[iteration] >= DISTANT_CASCADE;
    const Real margin = isDistant ? radius * MARGIN : 0.f;
    radius = Math::Ceil((radius + margin) * 16.f) / 16.f; // quantized against float noise

    Vector3 center = cam->getDerivedPosition() + cam->getDerivedDirection() * z;

    if (m_cascades.size() <= iteration)
    {
        m_cascades.resize(iteration + 1);
    }
    Cascade& cascade = m_cascades[iteration];
    cascade.shadow_camera = texCam;
    const unsigned long frame = Root::getSingleton().getNextFrameNumber();
    const bool isKept = isDistant && cascade.view == cam && cascade.radius == radius
        && frame - cascade.frame < TURNS && (frame + iteration) % TURNS != 0
        && center.distance(cascade.center) < 0.9f * margin; // The centre is snapped to texels below
    texCam->getViewport()->setAutoUpdated(!isKept);

    // Light space; the shadow camera looks along the light direction - snapped to a fine angular grid. Every
    // change of the direction turns the shadow map's texel grid, which makes all shadow edges shimmer; the sun moves
    // a little every frame (a lot with time acceleration). Snapped, the grid stays still and the shadows step by an
    // invisible amount now and then (0.05 deg: 3 cm at the end of a 40 m long shadow).
    const Vector3 dir = SnapShadowDirection(light->getDerivedDirection());
    const Vector3 up = (Math::Abs(dir.dotProduct(Vector3::UNIT_Y)) > 0.99f) ? Vector3::UNIT_Z : Vector3::UNIT_Y;
    Matrix3 rot = Math::lookRotation(-dir, up);

    // Snap the centre to whole shadow texels in light space: texels don't crawl over the ground as the camera moves
    const auto& configs = sm->getShadowTextureConfigList();
    const Real texSize = (iteration < configs.size()) ? (Real)configs[iteration].width : 1024.f;
    const Real texel = (2.f * radius) / texSize;
    Vector3 ls = rot.transpose() * center;
    ls.x = Math::Floor(ls.x / texel) * texel;
    ls.y = Math::Floor(ls.y / texel) * texel;
    center = rot * ls;

    if (isKept)
    {
        center = cascade.center;
        rot = cascade.rotation;
    }
    else
    {
        cascade.view = cam;
        cascade.frame = frame;
        cascade.radius = radius;
        cascade.center = center;
        cascade.rotation = rot;
    }

    // Move the camera back towards the light, so casters outside the slice (hills, buildings) still cast into it
    const Real backoff = radius + 500.f;

    texCam->setCustomViewMatrix(false);
    texCam->setCustomProjectionMatrix(false);
    texCam->setProjectionType(PT_ORTHOGRAPHIC);
    texCam->setOrthoWindow(2.f * radius, 2.f * radius);
    texCam->setNearClipDistance(1.f);
    texCam->setFarClipDistance(backoff + radius);
    texCam->getParentNode()->setPosition(center + rot.GetColumn(2) * backoff); // It looks along -Z
    texCam->getParentNode()->setOrientation(rot);

    // OGRE finds the casters with a separate culling camera sharing texCam's node. DefaultShadowCameraSetup gives it
    // a box of twice the shadow far distance, the same for every cascade - each cascade drew every caster in range.
    if (Camera* cullCam = dynamic_cast<Camera*>(texCam->getCullingFrustum()))
    {
        cullCam->setCustomViewMatrix(false);
        cullCam->setCustomProjectionMatrix(false);
        cullCam->setProjectionType(PT_ORTHOGRAPHIC);
        cullCam->setOrthoWindow(2.f * radius, 2.f * radius);
        cullCam->setNearClipDistance(1.f);
        cullCam->setFarClipDistance(backoff + radius);
    }
}
