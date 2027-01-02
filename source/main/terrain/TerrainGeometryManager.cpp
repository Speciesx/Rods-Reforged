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

#include "TerrainGeometryManager.h"

#include <algorithm>

#include "Actor.h"
#include "Application.h"
#include "DxtTexture.h"
#include "ContentManager.h"
#include "Language.h"
#include "GfxScene.h"
#include "GroundDepth.h"
#include "GroundPatches.h"
#include "LightReach.h"
#include "LightSelection.h"
#include "GUIManager.h"
#include "GUI_LoadingWindow.h"
#include "Terrain.h"
#include "TerrainPbrMaterial.h"
#include "Terrn2FileFormat.h"
#include "RTSSManager.h"
#include "SkyShare.h"
#include "OTCFileFormat.h"
#include "GameContext.h"

#include <OgreLight.h>
#include <OgreRoot.h>
#include <OgreWorkQueue.h>
#include <Terrain/OgreTerrainGroup.h>
#include <RTShaderSystem/OgreRTShaderSystem.h>

using namespace Ogre;
using namespace RoR;

/// @author: http://www.ogre3d.org/forums/viewtopic.php?f=5&t=72455
class Terrn2CustomMaterial : public Ogre::TerrainMaterialGenerator
{
public:

    Terrn2CustomMaterial(Ogre::String materialName, bool addNormalmap, bool cloneMaterial) 
      : m_material_name(materialName), m_add_normal_map(addNormalmap), m_clone_material(cloneMaterial)
    {
    }

    void setMaterialByName(const Ogre::String materialName)
    {
        m_material_name = materialName;
        this->_markChanged();
    };

    Ogre::MaterialPtr  generate(const Ogre::Terrain* terrain) override;

    Ogre::MaterialPtr generateForCompositeMap(const Ogre::Terrain* terrain) override
    {
        return terrain->_getCompositeMapMaterial();
    };

    void requestOptions(Ogre::Terrain* terrain) override
    {
        terrain->_setMorphRequired(false);
        terrain->_setNormalMapRequired(true); // enable global normal map
        terrain->_setLightMapRequired(false);
        terrain->_setCompositeMapRequired(false);
    };

    Ogre::uint8        getMaxLayers                 (const Ogre::Terrain* terrain) const override { return 0; };
    void               updateParams                 (const Ogre::MaterialPtr& mat, const Ogre::Terrain* terrain) override {};
    void               updateParamsForCompositeMap  (const Ogre::MaterialPtr& mat, const Ogre::Terrain* terrain) override {};

protected:
    Ogre::String m_material_name;
    bool m_clone_material;
    bool m_add_normal_map;
};

Ogre::MaterialPtr Terrn2CustomMaterial::generate(const Ogre::Terrain* terrain)
{
    const Ogre::String& matName = terrain->getMaterialName();

    Ogre::MaterialPtr mat = Ogre::MaterialManager::getSingleton().getByName(matName);
    if (mat) 
        Ogre::MaterialManager::getSingleton().remove(matName);

    // Set Ogre material 
    mat = Ogre::MaterialManager::getSingleton().getByName(m_material_name);

    // Clone material
    if(m_clone_material)
    {
        mat = mat->clone(matName); // Always from the original, there may be several pages
        KeepGroundBehindObjects(*mat);
    }

    // Add normalmap
    if(m_add_normal_map)
    {
        // Get default pass
        Ogre::Pass *p = mat->getTechnique(0)->getPass(0);

        // Add terrain's global normalmap to renderpass so the fragment program can find it.
        Ogre::TextureUnitState *tu = p->createTextureUnitState(matName+"/nm");

        Ogre::TexturePtr nmtx = terrain->getTerrainNormalMap();
        tu->_setTexturePtr(nmtx);
    }

    return mat;
};

// ----------------------------------------------------------------------------

#define XZSTR(X,Z)   String("[") + TOSTRING(X) + String(",") + TOSTRING(Z) + String("]")

TerrainGeometryManager::TerrainGeometryManager(Terrain* terrainManager)
    : mHeightData(nullptr)
    , mIsFlat(false)
    , mMinHeight(0.0f)
    , mMaxHeight(std::numeric_limits<float>::min())
    , m_was_new_geometry_generated(false)
    , terrainManager(terrainManager)
    , m_ogre_terrain_group(nullptr)
{
}

TerrainGeometryManager::~TerrainGeometryManager()
{
    if (m_ogre_terrain_group != nullptr)
    {
        m_ogre_terrain_group->removeAllTerrains();
    }
}

/// @author Ported from OGRE engine, www.ogre3d.org, file OgreTerrain.cpp
float TerrainGeometryManager::getHeightAtTerrainPosition(Real x, Real y)
{
    // get left / bottom points (rounded down)
    Real factor = (Real)mSize - 1.0f;
    Real invFactor = 1.0f / factor;

    long startX = static_cast<long>(x * factor);
    long startY = static_cast<long>(y * factor);
    long endX = startX + 1;
    long endY = startY + 1;

    // now get points in terrain space (effectively rounding them to boundaries)
    // note that we do not clamp! We need a valid plane
    Real startXTS = startX * invFactor;
    Real startYTS = startY * invFactor;
    Real endXTS = endX * invFactor;
    Real endYTS = endY * invFactor;

    // get parametric from start coord to next point
    Real xParam = (x * factor - startX);
    Real yParam = (y * factor - startY);

    /* For even / odd tri strip rows, triangles are this shape:
    even     odd
    3---2   3---2
    | / |   | \ |
    0---1   0---1
    */

    // Build all 4 positions in terrain space, using point-sampled height
    Vector3 v0(startXTS, startYTS, mHeightData[startY * mSize + startX]);
    Vector3 v1(endXTS  , startYTS, mHeightData[startY * mSize + endX]);
    Vector3 v2(endXTS  , endYTS  , mHeightData[endY   * mSize + endX]);
    Vector3 v3(startXTS, endYTS  , mHeightData[endY   * mSize + startX]);

    // define this plane in terrain space
    Vector3 normal;
    Real d;
    if (startY % 2)
    {
        // odd row
        bool secondTri = ((1.0 - yParam) > xParam);
        if (secondTri)
        {
            normal = (v1 - v0).crossProduct(v3 - v0);
            d = -normal.dotProduct(v0);
        }
        else
        {
            normal = (v2 - v1).crossProduct(v3 - v1);
            d = -normal.dotProduct(v1);
        }
    }
    else
    {
        // even row
        bool secondTri = (yParam > xParam);
        if (secondTri)
        {
            normal = (v2 - v0).crossProduct(v3 - v0);
            d = -normal.dotProduct(v0);
        }
        else
        {
            normal = (v1 - v0).crossProduct(v2 - v0);
            d = -normal.dotProduct(v0);
        }
    }

    // Solve plane equation for z
    return (-normal.x * x - normal.y * y - d) / normal.z;
}

TerrainHeightGrid TerrainGeometryManager::GetHeightGrid() const
{
    TerrainHeightGrid grid;
    if (!m_spec->is_flat && !mIsFlat)
    {
        grid.heights = mHeightData;
        grid.size = mSize;
        grid.spacing = mScale;
        grid.first_x = mPos.x + mBase;
        grid.first_z = mPos.z - mBase;
    }
    return grid;
}

float TerrainGeometryManager::getHeightAt(float x, float z)
{
    if (m_spec->is_flat)
        return 0.0f;

    float tx = (x - mBase - mPos.x) / ((mSize - 1) *  mScale);
    float ty = (z + mBase - mPos.z) / ((mSize - 1) * -mScale);

    if (tx <= 0.0f || ty <= 0.0f || tx >= 1.0f || ty >= 1.0f)
        return terrainManager->GetDef()->water_bottom_height;
    else if (mIsFlat)
        return mMinHeight;

    return getHeightAtTerrainPosition(tx, ty);
}

Ogre::Vector3 TerrainGeometryManager::getNormalAt(float x, float y, float z)
{
    const float precision = 0.1f;
    Vector3 normal(getHeightAt(x - precision, z) - y, precision, y - getHeightAt(x, z + precision));
    normal.normalise();
    return normal;
}

void TerrainGeometryManager::GetSoilOfLayers(Ogre::Vector3 const& position, SoilProperties& soil)
{
    Ogre::Terrain* terrain = m_ogre_terrain_group->getTerrain(0, 0);
    if (terrain == nullptr || terrain->getLayerCount() == 0)
        return;

    // Each layer covers those below it
    const float u = Math::Clamp((position.x - mBase - mPos.x) / ((mSize - 1) * mScale), 0.f, 1.f);
    const float v = 1.f - Math::Clamp((position.z + mBase - mPos.z) / ((mSize - 1) * -mScale), 0.f, 1.f);
    int layer_on_top = 0;
    float best = 0.f;
    float rest = 1.f;
    for (int layer = terrain->getLayerCount() - 1; layer >= 0; layer--)
    {
        float coverage = 1.f;
        if (layer > 0)
        {
            TerrainLayerBlendMap* blend_map = terrain->getLayerBlendMap(static_cast<uint8>(layer));
            size_t x = 0, y = 0;
            blend_map->convertUVToImageSpace(u, v, &x, &y);
            coverage = Math::Clamp(blend_map->getBlendValue(static_cast<uint32>(x), static_cast<uint32>(y)), 0.f, 1.f);
        }
        if (rest * coverage > best)
        {
            best = rest * coverage;
            layer_on_top = layer;
        }
        rest *= 1.f - coverage;
    }

    bool is_known = false;
    const SoilProperties soil_of_layer = SoilProperties::FromName(terrain->getLayerTextureName(static_cast<uint8>(layer_on_top), 0), is_known);
    if (is_known)
    {
        soil = soil_of_layer;
    }
}

bool TerrainGeometryManager::InitTerrain(std::string otc_filename)
{
    OTCParser otc_parser;

    // Load main *.otc file
    try
    {
        DataStreamPtr ds_config = ResourceGroupManager::getSingleton().openResource(otc_filename, terrainManager->getTerrainFileResourceGroup());
        if (!ds_config || !ds_config->isReadable())
        {
            RoR::LogFormat("[RoR|Terrain] Cannot read main *.otc file [%s].", otc_filename.c_str());
            return false;
        }
        if (!otc_parser.LoadMasterConfig(ds_config, otc_filename.c_str()))
        {
            return false; // Error already reported
        }
    }
    catch (...)
    {
        RoR::HandleGenericException(fmt::format("TerrainGeometryManager::InitTerrain({})", otc_filename));
        // If we stop parsing we might break some legacy maps
        //return false;
    }

    // Load *.otc files for pages
    for (OTCPage& page : otc_parser.GetDefinition()->pages)
    {
        if (page.pageconf_filename.empty())
        {
            continue; // For backwards compatibility.
        }

        try
        {
            DataStreamPtr ds_page = ResourceGroupManager::getSingleton().openResource(page.pageconf_filename, terrainManager->getTerrainFileResourceGroup());
            if (!ds_page || !ds_page->isReadable())
            {
                RoR::LogFormat("[RoR|Terrain] Cannot read file [%s].", page.pageconf_filename.c_str());
                return false;
            }

            // NOTE: Empty file is accepted (leaving all values to defaults) for backwards compatibility.
            if (!otc_parser.LoadPageConfig(ds_page, page, page.pageconf_filename.c_str()))
            {
                return false; // Error already logged
            }
        }
        catch (...)
        {
            RoR::HandleGenericException(fmt::format("TerrainGeometryManager::InitTerrain({})", page.pageconf_filename));
            // If we stop parsing we might break some legacy maps
            // return false;
        }
    }

    m_spec = otc_parser.GetDefinition();

    const std::string cache_filename_format = m_spec->cache_filename_base + "_OGRE_" + TOSTRING(OGRE_VERSION) + "_";

    m_ogre_terrain_group = OGRE_NEW TerrainGroup(App::GetGfxScene()->GetSceneManager(), Ogre::Terrain::ALIGN_X_Z, m_spec->page_size, m_spec->world_size);
    m_ogre_terrain_group->setFilenameConvention(cache_filename_format, "mapbin");
    m_ogre_terrain_group->setOrigin(m_spec->origin_pos);
    m_ogre_terrain_group->setResourceGroup(RGN_CACHE);

    configureTerrainDefaults();

    for (OTCPage& page : m_spec->pages)
    {
        this->SetupGeometry(page, m_spec->is_flat);
    }

    // sync load since we want everything in place when we start
    App::GetGuiManager()->LoadingWindow.SetProgress(44, _L("Loading terrain pages ..."));
    m_ogre_terrain_group->loadAllTerrains(true);

    Ogre::Terrain* terrain = m_ogre_terrain_group->getTerrain(0, 0);

    if (terrain == nullptr)
        return true;

    this->LowerVisibleGround();
    mHeightData = terrain->getHeightData();
    mSize = terrain->getSize();
    const float world_size = terrain->getWorldSize();
    mBase = -world_size * 0.5f;
    mScale = world_size / (Real)(mSize - 1);
    mPos = terrain->getPosition();

    // terrain->getMinHeight() / terrain->getMaxHeight() seem to be unreliable ~ ulteq 12/18
    for (int x = 0; x < mSize; x++)
    {
        for (int y = 0; y < mSize; y++)
        {
            float h = mHeightData[y * mSize + x];
            mMinHeight = std::min(h, mMinHeight);
            mMaxHeight = std::max(mMaxHeight, h);
        }
    }
    mIsFlat = std::abs(mMaxHeight - mMinHeight) < std::numeric_limits<float>::epsilon();

    if (m_was_new_geometry_generated)
    {
        // update the blend maps
        if (terrainManager->GetDef()->custom_material_name.empty())
        {
            for (OTCPage& page : m_spec->pages)
            {
                Ogre::Terrain* terrain = m_ogre_terrain_group->getTerrain(page.pos_x, page.pos_z);

                if (terrain != nullptr)
                {
                    this->SetupLayers(page, terrain);
                    this->SetupBlendMaps(page, terrain);
                }
            }
        }

        // always save the results when it was imported
        if (!m_spec->disable_cache)
        {
            App::GetGuiManager()->LoadingWindow.SetProgress(50, _L("Saving all terrain pages ..."));
            m_ogre_terrain_group->saveAllTerrains(false);
        }
    }
    else
    {
        LOG(" *** Terrain loaded from cache ***");
    }

    m_ogre_terrain_group->freeTemporaryResources();
    return true;
}

void TerrainGeometryManager::LowerVisibleGround()
{
    // Heights are stored in steps, 1.5 cm on a map with 1000 m of height. The ground may be half a step higher than it was made, and
    // what lies level with it, like a concrete slab, would be below it. The depth bias only hides that some meters from the camera,
    // see KeepGroundBehindObjects(). Physics knows nothing of this.
    const float HEIGHT_STEPS = 65535.f;
    const float MIN_DISTANCE = 0.005f;
    const float distance = std::max(MIN_DISTANCE, 0.5f * m_spec->world_size_y / HEIGHT_STEPS);

    for (OTCPage& page : m_spec->pages)
    {
        Ogre::Terrain* terrain = m_ogre_terrain_group->getTerrain(page.pos_x, page.pos_z);
        if (terrain != nullptr)
        {
            terrain->_getRootSceneNode()->setPosition(terrain->getPosition() - Ogre::Vector3(0.f, distance, 0.f));
        }
    }
}

void TerrainGeometryManager::NotifyHeightsEdited()
{
    mIsFlat = false;
    m_spec->is_flat = false;
    if (mHeightData)
    {
        float const* data_end = mHeightData + static_cast<size_t>(mSize) * mSize;
        mMaxHeight = *std::max_element(static_cast<float const*>(mHeightData), data_end);
        mMinHeight = *std::min_element(static_cast<float const*>(mHeightData), data_end);
    }
    terrainManager->NotifyHeightsEdited();
}

void TerrainGeometryManager::updateLightMap(bool synchronous)
{
    TerrainGroup::TerrainIterator ti = m_ogre_terrain_group->getTerrainIterator();

    while (ti.hasMoreElements())
    {
        Ogre::Terrain* terrain = ti.getNext()->instance;
        if (!terrain)
            continue;

        if (synchronous)
        {
            // A background update still running (started by TerrainGroup::update()) would ignore the new request
            while (terrain->isDerivedDataUpdateInProgress())
            {
                Ogre::Root::getSingleton().getWorkQueue()->processMainThreadTasks();
            }
        }

        if (!terrain->isDerivedDataUpdateInProgress())
        {
            terrain->dirtyLightmap();
            terrain->_dirtyCompositeMapRect(Ogre::Rect(0, 0, terrain->getSize(), terrain->getSize())); // It contains the light
            // Not the heights and normals while driving: they don't depend on the light, and a large map takes half a second for them.
            // After loading, everything has to be complete.
            terrain->updateDerivedData(synchronous, synchronous ? Ogre::Terrain::DERIVED_DATA_ALL : Ogre::Terrain::DERIVED_DATA_LIGHTMAP);
        }
    }
}

void TerrainGeometryManager::RegenerateMaterials()
{
    // The generator's change counter makes every terrain page generate its material again
    TerrainGlobalOptions::getSingleton().getDefaultMaterialGenerator()->_markChanged();
    TerrainGroup::TerrainIterator ti = m_ogre_terrain_group->getTerrainIterator();
    while (ti.hasMoreElements())
    {
        Ogre::Terrain* terrain = ti.getNext()->instance;
        if (terrain)
        {
            terrain->getMaterial();
        }
    }
}

TerrainPbrMaterial* TerrainGeometryManager::getPbrMaterial()
{
    // See `configureTerrainDefaults()`. The sky is there before the ground.
    if (m_spec == nullptr || !m_spec->pbr_enabled || !terrainManager->GetDef()->custom_material_name.empty())
        return nullptr;

    TerrainPbrMaterial* material = static_cast<TerrainPbrMaterial*>(TerrainGlobalOptions::getSingleton().getDefaultMaterialGenerator().get());
    return material->HasFailed() ? nullptr : material;
}

int TerrainGeometryManager::GetMaxGrounds(bool with_relief)
{
    if (this->getPbrMaterial() != nullptr)
        return TerrainPbrMaterial::GetMaxEditedLayers();

    Ogre::Terrain* page = m_spec->pages.empty() ? nullptr : m_ogre_terrain_group->getTerrain(m_spec->pages.front().pos_x, m_spec->pages.front().pos_z);
    if (page == nullptr)
        return 0;

    // `Terrain::getMaxLayers()` always counts normal maps. This is what `TerrainMaterialGeneratorA` really uses, see `getRequiredLayers()` there
    Ogre::SceneManager* scene_manager = App::GetGfxScene()->GetSceneManager();
    const int num_shadow_maps = scene_manager->isShadowTechniqueTextureBased() ? static_cast<int>(scene_manager->getShadowTextureConfigList().size()) : 0;
    const int num_others = 1 + (page->getGlobalColourMap() ? 1 : 0) + (page->getLightmap() ? 1 : 0) + num_shadow_maps; // The first one is the normal map of the terrain
    const int max_textures = Ogre::Root::getSingleton().getRenderSystem()->getCapabilities()->getNumTextureUnits();
    auto count_textures = [num_others, with_relief](int num_layers)
    {
        return num_others + num_layers * (with_relief ? 2 : 1) + (num_layers + 2) / 4; // Blend maps for 4 layers each, the base has none
    };
    int num_layers = 1;
    while (count_textures(num_layers + 1) <= max_textures) { num_layers++; }
    return num_layers;
}

bool TerrainGeometryManager::CanAddGround()
{
    if (this->getPbrMaterial() == nullptr || m_spec->pages.empty())
        return false;

    return std::all_of(m_spec->pages.begin(), m_spec->pages.end(), [this](OTCPage const& page)
    {
        Ogre::Terrain* terrain = m_ogre_terrain_group->getTerrain(page.pos_x, page.pos_z);
        return terrain != nullptr && terrain->isLoaded() && terrain->getLayerCount() > 0 && terrain->getLayerCount() < TerrainPbrMaterial::GetMaxEditedLayers();
    });
}

bool TerrainGeometryManager::AddGround(OTCLayer const& layer)
{
    if (!this->CanAddGround())
        return false;

    try
    {
        this->getPbrMaterial()->AddTextures(layer, terrainManager->getTerrainFileResourceGroup());
    }
    catch (std::exception const& e) // Also OGRE's
    {
        LOG(fmt::format("[RoR|Terrain] Ground '{}' not added: {}", layer.diffusespecular_filename, e.what()));
        return false;
    }

    const StringVector textures = { layer.diffusespecular_filename, layer.normalheight_filename };
    for (OTCPage& page : m_spec->pages)
    {
        Ogre::Terrain* terrain = m_ogre_terrain_group->getTerrain(page.pos_x, page.pos_z);
        terrain->addLayer(layer.world_size, &textures);
        page.layers.push_back(layer);
        page.num_layers++;
    }
    return true;
}

void TerrainGeometryManager::RemoveLastGround()
{
    for (OTCPage& page : m_spec->pages)
    {
        Ogre::Terrain* terrain = m_ogre_terrain_group->getTerrain(page.pos_x, page.pos_z);
        terrain->removeLayer(static_cast<uint8>(terrain->getLayerCount() - 1));
        page.layers.pop_back();
        page.num_layers--;
    }
}

TerrainGrounds TerrainGeometryManager::GetGrounds() const
{
    TerrainGrounds grounds;
    grounds.is_physically_based = m_spec->pbr_enabled;
    for (OTCPage const& page : m_spec->pages) { grounds.pages.push_back(page.layers); }
    return grounds;
}

bool TerrainGeometryManager::SetGrounds(TerrainGrounds const& grounds, TerrainGrounds const* before)
{
    if (!terrainManager->GetDef()->custom_material_name.empty() || grounds.pages.size() != m_spec->pages.size())
        return false;

    std::vector<Ogre::Terrain*> terrains;
    TerrainPbrMaterial::Comparison comparison;
    size_t page_idx = 0;
    for (OTCPage const& page : m_spec->pages)
    {
        Ogre::Terrain* terrain = m_ogre_terrain_group->getTerrain(page.pos_x, page.pos_z);
        if (terrain == nullptr || !terrain->isLoaded() || terrain->getLayerCount() != grounds.pages[page_idx].size())
            return false;
        // It writes to the light map, which may go away below
        while (terrain->isDerivedDataUpdateInProgress()) { Ogre::Root::getSingleton().getWorkQueue()->processMainThreadTasks(); }
        terrains.push_back(terrain);
        if (before != nullptr) { comparison[terrain].assign(before->pages[page_idx].begin(), before->pages[page_idx].end()); }
        page_idx++;
    }

    const TerrainGrounds old_grounds = this->GetGrounds();
    auto set_spec = [this](TerrainGrounds const& new_grounds)
    {
        m_spec->pbr_enabled = new_grounds.is_physically_based;
        auto layers = new_grounds.pages.begin();
        for (OTCPage& page : m_spec->pages) { page.layers = *layers++; }
    };
    set_spec(grounds);
    TerrainPbrMaterial* material = static_cast<TerrainPbrMaterial*>(TerrainGlobalOptions::getSingleton().getDefaultMaterialGenerator().get());
    try
    {
        material->Configure(*m_spec, terrainManager->getTerrainFileResourceGroup(), comparison);
    }
    catch (std::exception const& e) // Also OGRE's
    {
        LOG(fmt::format("[RoR|Terrain] The grounds can't be changed: {}", e.what()));
        set_spec(old_grounds);
        return false;
    }

    this->ConfigureMaterial();
    page_idx = 0;
    for (OTCPage& page : m_spec->pages) { this->SetupLayers(page, terrains[page_idx++]); }
    material->_markChanged(); // The composite map is made with it at once
    for (Ogre::Terrain* terrain : terrains) { material->requestOptions(terrain); }
    return true;
}

void TerrainGeometryManager::SetCompareLine(float line)
{
    if (TerrainPbrMaterial* material = this->getPbrMaterial()) { material->SetCompareLine(line); }
}

void TerrainGeometryManager::UpdateMainLightPosition()
{
    Light* light = terrainManager->getMainLight();
    TerrainGlobalOptions* terrainOptions = TerrainGlobalOptions::getSingletonPtr();
    if (light)
    {
        terrainOptions->setLightMapDirection(light->getDerivedDirection());
        terrainOptions->setCompositeMapDiffuse(light->getDiffuseColour());
    }
    terrainOptions->setCompositeMapAmbient(App::GetGfxScene()->GetSceneManager()->getAmbientLight());

    m_ogre_terrain_group->update();
}

void TerrainGeometryManager::configureTerrainDefaults()
{
    if (!TerrainGlobalOptions::getSingletonPtr())
    {
        OGRE_NEW TerrainGlobalOptions();
    }

    TerrainGlobalOptions* terrainOptions = TerrainGlobalOptions::getSingletonPtr();
    std::string const & custom_mat = terrainManager->GetDef()->custom_material_name;
    if (!custom_mat.empty())
    {
        terrainOptions->setDefaultMaterialGenerator(
            Ogre::TerrainMaterialGeneratorPtr(new Terrn2CustomMaterial(custom_mat, false, true)));
    }
    else
    {
        terrainOptions->setDefaultMaterialGenerator(Ogre::TerrainMaterialGeneratorPtr(
            new TerrainPbrMaterial(*m_spec, terrainManager->getTerrainFileResourceGroup())));
    }
    // Configure global
    // LOD range factor (gfx_lod_range): lower pixel error = full terrain detail reaches farther
    const float lod_range = Ogre::Math::Clamp(App::gfx_lod_range->getFloat(), 0.1f, 10.f);
    terrainOptions->setMaxPixelError(std::max(1.f, m_spec->max_pixel_error / lod_range));

    // Important to set these so that the terrain knows what to use for derived (non-realtime) data
    Light* light = terrainManager->getMainLight();
    if (light)
    {
        terrainOptions->setLightMapDirection(light->getDerivedDirection());
        if (custom_mat.empty())
        {
            terrainOptions->setCompositeMapDiffuse(light->getDiffuseColour());
        }
    }
    terrainOptions->setCompositeMapAmbient(App::GetGfxScene()->GetSceneManager()->getAmbientLight());

    // Configure default import settings for if we use imported image
    Ogre::Terrain::ImportData& defaultimp = m_ogre_terrain_group->getDefaultImportSettings();
    defaultimp.terrainSize  = m_spec->page_size; // the heightmap size
    defaultimp.worldSize    = m_spec->world_size; // this is the scaled up size, like 12km
    defaultimp.inputScale   = m_spec->world_size_y;
    defaultimp.minBatchSize = m_spec->batch_size_min;
    // Always the largest tiles OGRE can do. Most maps have the old default, 65: a large map is split into almost 1000 tiles then,
    // and each one costs the processor much more than some triangles more cost the graphics card.
    defaultimp.maxBatchSize = std::max(m_spec->batch_size_max, std::min(static_cast<int>(Ogre::Terrain::TERRAIN_MAX_BATCH_SIZE), m_spec->page_size));

    // optimizations
    TerrainMaterialGeneratorA::SM2Profile* matProfile = nullptr;
    if (custom_mat.empty())
    {
        matProfile = static_cast<TerrainMaterialGeneratorA::SM2Profile*>(terrainOptions->getDefaultMaterialGenerator()->getActiveProfile());
        if (matProfile)
        {
            this->ConfigureMaterial();
         // REMOVED from OGRE14   matProfile->setGlobalColourMapEnabled(m_spec->global_colormap_enabled);
         // REMOVED from OGRE14   matProfile->setReceiveDynamicShadowsDepth(m_spec->recv_dyn_shadows_depth);
            matProfile->setReceiveDynamicShadowsPSSM(App::GetGameContext()->GetTerrain()->getRTSSManager()->pssmSetup);
        }
    }

    // Enable multiple lights in RTSS Terrain.
    // See https://ogrecave.github.io/ogre/api/13/class_ogre_1_1_r_t_shader_1_1_render_state.html#acb10ca9d88182aa3051086c5acee656f for light types 
    if (custom_mat.empty())
    {
        Ogre::RTShader::RenderState* render_state = static_cast<TerrainMaterialGeneratorA*>(terrainOptions->getDefaultMaterialGenerator().get())->getMainRenderState();
        render_state->setLightCount(std::max(16, LightSelection::GetMaxLights())); // 16 fit on Direct3D 9, too
        LightReach::AddShaderStage(render_state);
        SkyShare::AddShaderStage(render_state);
        GroundPatches::AddShaderStage(render_state);

        // The terrain has its own shadow receiver stage - same filter as for the other materials
        Ogre::RTShader::SubRenderState* shadow_srs = render_state->getSubRenderState(Ogre::RTShader::SRS_SHADOW_MAPPING);
        if (shadow_srs != nullptr)
        {
            shadow_srs->setParameter("filter", App::GetGameContext()->GetTerrain()->getRTSSManager()->shadow_filter);
        }
    }

    terrainOptions->setLayerBlendMapSize   (m_spec->layer_blendmap_size);
    terrainOptions->setCompositeMapSize    (m_spec->composite_map_size);
    terrainOptions->setCompositeMapDistance(m_spec->composite_map_distance * lod_range); // gfx_lod_range
    // Hydrax renders its refraction and depth maps with a clip plane slightly above the water: the terrain
    // surface above it is cut away and the skirts below the cut (vertical walls, OTC default 30 m) become
    // visible - long stretched streaks and dark patches in the water at the shore, depending on the camera
    // angle (terrain LOD). Short skirts still hide the LOD cracks.
    int skirt_size = m_spec->skirt_size;
    const int HYDRAX_MAX_SKIRT_SIZE = 2;
    if (App::gfx_water_mode->getEnum<GfxWaterMode>() == GfxWaterMode::HYDRAX && skirt_size > HYDRAX_MAX_SKIRT_SIZE)
    {
        skirt_size = HYDRAX_MAX_SKIRT_SIZE;
    }
    terrainOptions->setSkirtSize           (skirt_size);
    terrainOptions->setLightMapSize        (m_spec->lightmap_size);

    if (custom_mat.empty())
    {
        if (matProfile && matProfile->getReceiveDynamicShadowsPSSM())
        {
            terrainOptions->setCastsDynamicShadows(true);
        }
    }

    terrainOptions->setUseRayBoxDistanceCalculation(false);

    //TODO: Make this only when hydrax is enabled.
    terrainOptions->setUseVertexCompressionWhenAvailable(false);

    // HACK: Load the single page config now
    // This is how it "worked before" ~ only_a_ptr, 04/2017
    if (!m_spec->pages.empty())
    {
        this->SetupLayers(*m_spec->pages.begin(), nullptr);
    }
}

void TerrainGeometryManager::ConfigureMaterial()
{
    TerrainMaterialGeneratorA::SM2Profile* profile = static_cast<TerrainMaterialGeneratorA::SM2Profile*>(
        TerrainGlobalOptions::getSingleton().getDefaultMaterialGenerator()->getActiveProfile());
    profile->setLightmapEnabled(m_spec->lightmap_enabled && !m_spec->pbr_enabled);
    profile->setLayerNormalMappingEnabled(m_spec->norm_map_enabled);
    profile->setLayerSpecularMappingEnabled(m_spec->spec_map_enabled && !m_spec->pbr_enabled);
    profile->setLayerParallaxMappingEnabled(m_spec->parallax_enabled);
}

// if terrain is set, we operate on the already loaded terrain
void TerrainGeometryManager::SetupLayers(RoR::OTCPage& page, Ogre::Terrain *terrain)
{
    if (page.num_layers == 0)
        return;

    Ogre::Terrain::ImportData& defaultimp = m_ogre_terrain_group->getDefaultImportSettings();

    if (!terrain)
        defaultimp.layerList.resize(page.num_layers);

    // Only name normal maps that will be used: OGRE's material for the composite map (distant terrain) always samples
    // the ones it finds, and beyond 16 textures its shader doesn't compile, which ends the game.
    const int blend_textures = (page.num_layers + 2) / 4; // 4 layers each, none for the first layer
    const int num_textures = 2 * page.num_layers + blend_textures + 1 + (m_spec->lightmap_enabled ? 1 : 0); // 1 for the terrain's own normal map
    const bool use_normal_maps = m_spec->norm_map_enabled && num_textures <= OGRE_MAX_TEXTURE_LAYERS;
    if (m_spec->norm_map_enabled && !use_normal_maps)
    {
        LOG(fmt::format("[RoR|Terrain] Normal maps not used, {} layers would need {} textures (maximum {})",
            page.num_layers, num_textures, OGRE_MAX_TEXTURE_LAYERS));
    }

    int layer_idx = 0;

    for (OTCLayer& layer : page.layers)
    {
        const std::string normalheight_filename = use_normal_maps ? layer.normalheight_filename : "";
        if (!terrain)
        {
            defaultimp.layerList[layer_idx].worldSize = layer.world_size;
            defaultimp.layerList[layer_idx].textureNames.push_back(layer.diffusespecular_filename);
            defaultimp.layerList[layer_idx].textureNames.push_back(normalheight_filename);
        }
        else
        {
            terrain->setLayerWorldSize(layer_idx, layer.world_size);
            terrain->setLayerTextureName(layer_idx, 0, layer.diffusespecular_filename);
            terrain->setLayerTextureName(layer_idx, 1, normalheight_filename);
        }

        layer_idx++;
    }
    LOG("done loading page: loaded " + TOSTRING(layer_idx) + " layers");
}

void TerrainGeometryManager::SetupBlendMaps(OTCPage& page, Ogre::Terrain* terrain )
{
    const int layerCount = terrain->getLayerCount();
    auto layer_def_itor = page.layers.begin();

    if (page.layers.size() < 2)
    {
        LOG(fmt::format("[RoR|Terrain] Page {}-{} has no blend layers defined, blendmap will not be set up.", page.pos_x, page.pos_z));
        return;
    }

    ++layer_def_itor;
    for (int i = 1; i < layerCount; i++)
    {
        if (layer_def_itor->blendmap_filename.empty())
            continue;

        Ogre::Image img;
        try
        {
            img.load(layer_def_itor->blendmap_filename, terrainManager->getTerrainFileResourceGroup());
            Ogre::Image decompressed;
            if (DecompressDxt(img, decompressed)) { img = decompressed; }
        }
        catch (Exception& e)
        {
            LOG("Error loading blendmap: " + layer_def_itor->blendmap_filename + " : " + e.getFullDescription());
            continue;
        }

        TerrainLayerBlendMap* blendmap = terrain->getLayerBlendMap(i);

        // resize that blending map so it will fit
        const Ogre::uint32 blendmapSize = terrain->getLayerBlendMapSize();
        if (img.getWidth() != blendmapSize)
            img.resize(blendmapSize, blendmapSize);

        // now to the ugly part
        float* ptr = blendmap->getBlendPointer();
        for (Ogre::uint32 z = 0; z != blendmapSize; z++)
        {
            for (Ogre::uint32 x = 0; x != blendmapSize; x++)
            {
                Ogre::ColourValue c = img.getColourAt(x, z, 0);
                const float alpha = layer_def_itor->alpha;
                if (layer_def_itor->blend_mode == 'R')
                    *ptr++ = c.r * alpha;
                else if (layer_def_itor->blend_mode == 'G')
                    *ptr++ = c.g * alpha;
                else if (layer_def_itor->blend_mode == 'B')
                    *ptr++ = c.b * alpha;
                else if (layer_def_itor->blend_mode == 'A')
                    *ptr++ = c.a * alpha;
            }
        }
        blendmap->dirty();
        blendmap->update();
        ++layer_def_itor;
    }

    if (m_spec->blendmap_dbg_enabled)
    {
        for (int i = 1; i < layerCount; i++)
        {
            Ogre::TerrainLayerBlendMap* blendMap = terrain->getLayerBlendMap(i);
            Ogre::uint32 blendmapSize = terrain->getLayerBlendMapSize();
            Ogre::Image img;
            unsigned short* idata = OGRE_ALLOC_T(unsigned short, blendmapSize * blendmapSize, Ogre::MEMCATEGORY_RESOURCE);
            float scale = 65535.0f;
            for (unsigned int x = 0; x < blendmapSize; x++)
                for (unsigned int z = 0; z < blendmapSize; z++)
                    idata[x + z * blendmapSize] = (unsigned short)(blendMap->getBlendValue(x, blendmapSize - z) * scale);
            img.loadDynamicImage((Ogre::uchar*)(idata), blendmapSize, blendmapSize, Ogre::PF_L16);
            std::string fileName = "blendmap_layer_" + Ogre::StringConverter::toString(i) + ".png";
            img.save(fileName);
            OGRE_FREE(idata, Ogre::MEMCATEGORY_RESOURCE);
        }
    }
}

// Internal helper
bool LoadHeightmap(OTCPage& page, Image& img, std::string const& resource_group)
{
    if (page.heightmap_filename.empty())
    {
        LOG("[RoR|Terrain] Empty Heightmap provided in OTC, please use 'Flat=1' instead");
        return false;
    }

    if (page.heightmap_filename.find(".raw") != String::npos)
    {
        // load raw data
        DataStreamPtr stream = ResourceGroupManager::getSingleton().openResource(page.heightmap_filename, resource_group);
        LOG("[RoR|Terrain] loading RAW image: " + TOSTRING(stream->size()) + " / " + TOSTRING(page.raw_size*page.raw_size*page.raw_bpp));
        PixelFormat pix_format = (page.raw_bpp == 2) ? PF_L16 : PF_L8;
        img.loadRawData(stream, page.raw_size, page.raw_size, 1, pix_format);
    }
    else
    {
        img.load(page.heightmap_filename, resource_group);
    }

    if (page.raw_flip_x)
        img.flipAroundX();
    if (page.raw_flip_y)
        img.flipAroundY();

    return true;
}

void TerrainGeometryManager::SetupGeometry(RoR::OTCPage& page, bool flat)
{
    if (flat)
    {
        // very simple, no height data to load at all
        m_ogre_terrain_group->defineTerrain(page.pos_x, page.pos_z, 0.0f);
        return;
    }

    const std::string page_cache_filename = m_ogre_terrain_group->generateFilename(page.pos_x, page.pos_z);
    const std::string res_group = m_ogre_terrain_group->getResourceGroup();
    if (!m_spec->disable_cache && ResourceGroupManager::getSingleton().resourceExists(res_group, page_cache_filename))
    {
        // load from cache
        m_ogre_terrain_group->defineTerrain(page.pos_x, page.pos_z);
    }
    else
    {
        Image img;
        if (LoadHeightmap(page, img, terrainManager->getTerrainFileResourceGroup()))
        {
            m_ogre_terrain_group->defineTerrain(page.pos_x, page.pos_z, &img);
            m_was_new_geometry_generated = true;
        }
        else
        {
            // fall back to no heightmap
            m_ogre_terrain_group->defineTerrain(page.pos_x, page.pos_z, 0.0f);
        }
    }
}

Ogre::Vector3 TerrainGeometryManager::getMaxTerrainSize()
{
    return Vector3(m_spec->world_size_x, mMaxHeight, m_spec->world_size_z);
}

