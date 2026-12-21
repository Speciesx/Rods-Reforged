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

#include "GUI_TerrainEditorThumbnails.h"

#include "Application.h"
#include "GameContext.h"
#include "GfxScene.h"
#include "ODefFileFormat.h"
#include "Terrain.h"
#include "TerrainObjectManager.h"

#include <RTShaderSystem/OgreRTShaderSystem.h>

using namespace RoR;
using namespace RoR::GUI;

static const Ogre::Vector3 STUDIO_POSITION(0.f, -20000.f, 0.f); //!< Away from everything in the scene

Ogre::TexturePtr TerrainEditorThumbnails::Cached(std::string const& key, Maker const& make)
{
    auto found = m_textures.find(key);
    if (found != m_textures.end())
        return found->second;

    if (!m_can_render)
        return Ogre::TexturePtr();
    m_can_render = false;

    Ogre::TexturePtr texture = make();
    m_textures[key] = texture;
    return texture;
}

Ogre::TexturePtr TerrainEditorThumbnails::Get(std::string const& odef_name)
{
    return this->Cached("odef:" + odef_name, [this, &odef_name]
    {
        ODefDocument* odef = App::GetGameContext()->GetTerrain()->getObjectManager()->FetchODef(odef_name);
        if (!odef || odef->header.mesh_name == "none")
            return Ogre::TexturePtr();

        return this->Render(odef->header.mesh_name, App::GetGameContext()->GetTerrain()->getTerrainFileResourceGroup(),
            odef->header.scale, -90.f); // Pitched as terrain objects are placed
    });
}

Ogre::TexturePtr TerrainEditorThumbnails::GetMesh(std::string const& mesh_name)
{
    return this->Cached("mesh:" + mesh_name, [this, &mesh_name]
    {
        return this->Render(mesh_name, Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME, Ogre::Vector3::UNIT_SCALE, 0.f);
    });
}

Ogre::TexturePtr TerrainEditorThumbnails::GetSwatch(std::string const& texture_name)
{
    return this->Cached("swatch:" + texture_name, [this, &texture_name] { return this->LoadSwatch(texture_name); });
}

static std::string NextTextureName()
{
    static int counter = 0;
    return fmt::format("TerrainEditorThumbnail{}", counter++);
}

Ogre::TexturePtr TerrainEditorThumbnails::LoadSwatch(std::string const& texture_name)
{
    Ogre::TexturePtr texture;
    try
    {
        Ogre::Image image;
        image.load(texture_name, Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME);
        image.resize(SIZE / 2, SIZE / 2);
        // Without an alpha channel: terrain textures keep specularity there
        texture = Ogre::TextureManager::getSingleton().createManual(NextTextureName(),
            Ogre::ResourceGroupManager::INTERNAL_RESOURCE_GROUP_NAME, Ogre::TEX_TYPE_2D, SIZE / 2, SIZE / 2, 0, Ogre::PF_R8G8B8);
        texture->getBuffer()->blitFromMemory(image.getPixelBox());
    }
    catch (...)
    {
        RoR::HandleGenericException(fmt::format("Preview of texture '{}'", texture_name));
        texture.reset();
    }
    return texture;
}

Ogre::TexturePtr TerrainEditorThumbnails::Render(std::string const& mesh_name, std::string const& resource_group,
    Ogre::Vector3 const& scale, float pitch)
{
    Ogre::SceneManager* scene = App::GetGfxScene()->GetSceneManager();
    Ogre::Entity* entity = nullptr;
    Ogre::SceneNode* node = nullptr;
    Ogre::SceneNode* camera_node = nullptr;
    Ogre::TexturePtr texture;
    try
    {
        // The camera is kept in the scene manager, the node isn't: loading another terrain clears all nodes
        static const char* CAMERA_NAME = "TerrainEditorThumbnailCamera";
        Ogre::Camera* camera = scene->hasCamera(CAMERA_NAME) ? scene->getCamera(CAMERA_NAME) : scene->createCamera(CAMERA_NAME);
        camera->detachFromParent();
        camera->setAspectRatio(1.f);
        camera->setFOVy(Ogre::Degree(35.f));
        camera_node = scene->getRootSceneNode()->createChildSceneNode();
        camera_node->attachObject(camera);

        entity = scene->createEntity(mesh_name, resource_group);
        node = scene->getRootSceneNode()->createChildSceneNode();
        node->setPosition(STUDIO_POSITION);
        node->setScale(scale);
        node->pitch(Ogre::Degree(pitch));
        node->attachObject(entity);
        node->_update(true, true);

        const Ogre::AxisAlignedBox box = entity->getWorldBoundingBox(true);
        const float radius = std::max(box.getHalfSize().length(), 0.1f);
        const float distance = radius / std::sin(Ogre::Degree(35.f * 0.5f).valueRadians());
        camera_node->setPosition(box.getCenter() + Ogre::Vector3(1.f, 0.8f, 1.f).normalisedCopy() * distance);
        camera_node->lookAt(box.getCenter(), Ogre::Node::TS_WORLD);
        camera->setNearClipDistance(std::max(0.05f, distance - radius * 1.5f));
        camera->setFarClipDistance(distance + radius * 1.5f);

        texture = Ogre::TextureManager::getSingleton().createManual(
            NextTextureName(), Ogre::ResourceGroupManager::INTERNAL_RESOURCE_GROUP_NAME,
            Ogre::TEX_TYPE_2D, SIZE, SIZE, 0, Ogre::PF_R8G8B8, Ogre::TU_RENDERTARGET);
        Ogre::RenderTarget* target = texture->getBuffer()->getRenderTarget();
        target->setAutoUpdated(false);
        Ogre::Viewport* viewport = target->addViewport(camera);
        viewport->setBackgroundColour(Ogre::ColourValue(0.25f, 0.27f, 0.3f));
        viewport->setOverlaysEnabled(false);
        viewport->setSkiesEnabled(false);
        viewport->setShadowsEnabled(false);
        viewport->setMaterialScheme(Ogre::MSN_SHADERGEN);
        target->update();
    }
    catch (...)
    {
        RoR::HandleGenericException(fmt::format("Preview of mesh '{}'", mesh_name));
    }

    if (camera_node)
    {
        camera_node->detachAllObjects();
        scene->destroySceneNode(camera_node);
    }
    if (node)
    {
        scene->destroySceneNode(node);
    }
    if (entity)
    {
        scene->destroyEntity(entity);
    }
    return texture;
}

void TerrainEditorThumbnails::Clear()
{
    for (auto& pair : m_textures)
    {
        if (pair.second)
        {
            Ogre::TextureManager::getSingleton().remove(pair.second);
        }
    }
    m_textures.clear();
}
