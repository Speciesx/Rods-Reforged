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
#include "ExactShapes.h"
#include "GameContext.h"
#include "GfxScene.h"
#include "ODefFileFormat.h"
#include "Terrain.h"
#include "TerrainObjectManager.h"

#include <RTShaderSystem/OgreRTShaderSystem.h>
#include <cstring>
#include <stdexcept>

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

        return this->Render(odef->header.mesh_name, Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME,
            odef->header.scale, odef->mode_standard ? 0.f : -90.f); // Pitched as terrain objects are placed
    });
}

Ogre::TexturePtr TerrainEditorThumbnails::GetMesh(std::string const& mesh_name)
{
    return this->Cached("mesh:" + mesh_name, [this, &mesh_name]
    {
        return this->Render(mesh_name, Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME, Ogre::Vector3::UNIT_SCALE, 0.f);
    });
}

Ogre::TexturePtr TerrainEditorThumbnails::GetPreview(std::string const& preview_filename)
{
    if (preview_filename.empty())
        return Ogre::TexturePtr();

    return this->Cached("preview:" + preview_filename, [&preview_filename]
    {
        try
        {
            return Ogre::TextureManager::getSingleton().load(preview_filename, Ogre::RGN_DEFAULT); // Like the vehicle selector
        }
        catch (Ogre::Exception const&)
        {
            return Ogre::TexturePtr(); // Damaged or missing image, already logged by OGRE
        }
    });
}

Ogre::TexturePtr TerrainEditorThumbnails::GetSwatch(std::string const& texture_name)
{
    return this->Cached("swatch:" + texture_name, [this, &texture_name] { return this->LoadSwatch(texture_name); });
}

Ogre::TexturePtr TerrainEditorThumbnails::GetPicture(std::string const& texture_name)
{
    return this->Cached("picture:" + texture_name, [this, &texture_name] { return this->LoadPicture(texture_name); });
}

static std::string NextTextureName()
{
    static int counter = 0;
    return fmt::format("TerrainEditorThumbnail{}", counter++);
}

/// OGRE can't resize or unpack DXT images; this samples the top mip into a small RGB image.
static Ogre::Image DecodeBlockCompressed(Ogre::Image const& src, size_t side)
{
    const Ogre::PixelFormat format = src.getFormat();
    const bool is_dxt1 = (format == Ogre::PF_DXT1);
    const bool is_dxt3 = (format == Ogre::PF_DXT3);
    const bool is_dxt5 = (format == Ogre::PF_DXT5);
    if (!is_dxt1 && !is_dxt3 && !is_dxt5)
    {
        throw std::runtime_error("unsupported compressed format");
    }
    const size_t block_bytes = is_dxt1 ? 8 : 16;
    const size_t blocks_x = (src.getWidth() + 3) / 4;
    const size_t blocks_y = (src.getHeight() + 3) / 4;
    const uint8_t* data = src.getData();

    std::vector<uint8_t> pixels(side * side * 3);
    for (size_t y = 0; y < side; y++)
    {
        for (size_t x = 0; x < side; x++)
        {
            const size_t sx = x * src.getWidth() / side;
            const size_t sy = y * src.getHeight() / side;
            const uint8_t* block = data + ((sy / 4) * blocks_x + (sx / 4)) * block_bytes;
            const uint8_t* color = block + (is_dxt1 ? 0 : 8);
            const uint16_t c0 = color[0] | (color[1] << 8);
            const uint16_t c1 = color[2] | (color[3] << 8);
            auto expand = [](uint16_t c, int out[3])
            {
                out[0] = ((c >> 11) & 31) * 255 / 31;
                out[1] = ((c >> 5) & 63) * 255 / 63;
                out[2] = (c & 31) * 255 / 31;
            };
            int pal[4][3];
            expand(c0, pal[0]);
            expand(c1, pal[1]);
            for (int i = 0; i < 3; i++)
            {
                if (c0 > c1 || !is_dxt1)
                {
                    pal[2][i] = (2 * pal[0][i] + pal[1][i]) / 3;
                    pal[3][i] = (pal[0][i] + 2 * pal[1][i]) / 3;
                }
                else
                {
                    pal[2][i] = (pal[0][i] + pal[1][i]) / 2;
                    pal[3][i] = 0;
                }
            }
            const size_t bit = ((sy % 4) * 4 + (sx % 4)) * 2;
            const uint32_t bits = color[4] | (color[5] << 8) | (color[6] << 16) | (static_cast<uint32_t>(color[7]) << 24);
            const int index = (bits >> bit) & 3;
            uint8_t* out = &pixels[(y * side + x) * 3];
            out[0] = static_cast<uint8_t>(pal[index][0]);
            out[1] = static_cast<uint8_t>(pal[index][1]);
            out[2] = static_cast<uint8_t>(pal[index][2]);
        }
    }
    Ogre::Image result;
    // Own the memory: the image is created from a copy
    uint8_t* copy = OGRE_ALLOC_T(uint8_t, pixels.size(), Ogre::MEMCATEGORY_GENERAL);
    memcpy(copy, pixels.data(), pixels.size());
    result.loadDynamicImage(copy, side, side, 1, Ogre::PF_BYTE_RGB, true); // In the order of the bytes, not PF_R8G8B8
    return result;
}

Ogre::TexturePtr TerrainEditorThumbnails::LoadSwatch(std::string const& texture_name)
{
    Ogre::TexturePtr texture;
    try
    {
        Ogre::Image image;
        image.load(texture_name, Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME);
        if (Ogre::PixelUtil::isCompressed(image.getFormat()))
        {
            image = DecodeBlockCompressed(image, SIZE / 2);
        }
        else
        {
            image.resize(SIZE / 2, SIZE / 2);
        }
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

Ogre::TexturePtr TerrainEditorThumbnails::LoadPicture(std::string const& texture_name)
{
    static const Ogre::ColourValue BACKGROUND(0.25f, 0.27f, 0.3f);
    static const float MAX_WIDTH = SIZE * 2.f;

    try
    {
        Ogre::Image image;
        image.load(texture_name, Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME);
        if (Ogre::PixelUtil::isCompressed(image.getFormat()))
            return this->LoadSwatch(texture_name);

        const float scale = std::min({ 1.f, MAX_WIDTH / image.getWidth(), MAX_WIDTH / image.getHeight() });
        const auto width = static_cast<Ogre::uint32>(std::max(1.f, image.getWidth() * scale));
        const auto height = static_cast<Ogre::uint32>(std::max(1.f, image.getHeight() * scale));
        std::vector<uint8_t> pixels(static_cast<size_t>(width) * height * 3);
        for (Ogre::uint32 y = 0; y < height; y++)
        {
            for (Ogre::uint32 x = 0; x < width; x++)
            {
                const Ogre::ColourValue pixel = image.getColourAt(x * image.getWidth() / width, y * image.getHeight() / height, 0);
                const Ogre::ColourValue blended = BACKGROUND * (1.f - pixel.a) + pixel * pixel.a;
                uint8_t* out = &pixels[(static_cast<size_t>(y) * width + x) * 3];
                out[0] = static_cast<uint8_t>(Ogre::Math::Clamp(blended.r, 0.f, 1.f) * 255.f + 0.5f);
                out[1] = static_cast<uint8_t>(Ogre::Math::Clamp(blended.g, 0.f, 1.f) * 255.f + 0.5f);
                out[2] = static_cast<uint8_t>(Ogre::Math::Clamp(blended.b, 0.f, 1.f) * 255.f + 0.5f);
            }
        }
        Ogre::TexturePtr texture = Ogre::TextureManager::getSingleton().createManual(NextTextureName(),
            Ogre::ResourceGroupManager::INTERNAL_RESOURCE_GROUP_NAME, Ogre::TEX_TYPE_2D, width, height, 0, Ogre::PF_R8G8B8);
        texture->getBuffer()->blitFromMemory(Ogre::PixelBox(width, height, 1, Ogre::PF_BYTE_RGB, pixels.data()));
        return texture;
    }
    catch (...)
    {
        RoR::HandleGenericException(fmt::format("Preview of picture '{}'", texture_name));
        return Ogre::TexturePtr();
    }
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
        ShowExactShapes(camera);
        camera_node = scene->getRootSceneNode()->createChildSceneNode();
        camera_node->attachObject(camera);

        entity = scene->createEntity(NextTextureName(), mesh_name, resource_group);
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

Ogre::TexturePtr TerrainEditorThumbnails::GetPixels(std::string const& name, int id, std::vector<uint8_t> const& rgb, int width, int height)
{
    Ogre::TexturePtr& texture = m_textures["pixels:" + name];
    if (rgb.empty() || (texture && m_picture_ids[name] == id))
        return texture;

    const bool fits = texture && static_cast<int>(texture->getWidth()) == width && static_cast<int>(texture->getHeight()) == height;
    try
    {
        if (!fits)
        {
            if (texture) { Ogre::TextureManager::getSingleton().remove(texture); }
            texture = Ogre::TextureManager::getSingleton().createManual(NextTextureName(),
                Ogre::ResourceGroupManager::INTERNAL_RESOURCE_GROUP_NAME, Ogre::TEX_TYPE_2D, width, height, 0, Ogre::PF_R8G8B8);
        }
        texture->getBuffer()->blitFromMemory(Ogre::PixelBox(width, height, 1, Ogre::PF_BYTE_RGB, const_cast<uint8_t*>(rgb.data())));
        m_picture_ids[name] = id;
    }
    catch (...)
    {
        RoR::HandleGenericException(fmt::format("Picture '{}'", name));
        texture.reset();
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
