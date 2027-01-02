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

/// @file
/// @brief Physically based terrain layers: colour, normal and roughness textures in arrays.

#pragma once

#include "ForwardDeclarations.h"
#include "OTCFileFormat.h"

#include <Terrain/OgreTerrainMaterialGeneratorA.h>

#include <memory>
#include <string>
#include <vector>

namespace RoR {

/// @addtogroup Terrain
/// @{

/// Keeps the ground behind everything which lies flat on it, like roads, pavements or zebra crossings: they are just a few cm above it,
/// or even below it where the distant ground is drawn with less detail. Those things don't need a depth bias of their own then. With one,
/// they would be in front of each other, too, and not only in front of the ground.
void KeepGroundBehindObjects(Ogre::Material& material);

/// OGRE's terrain material for maps without PBR.
class TerrainUsualMaterial: public Ogre::TerrainMaterialGeneratorA
{
public:
    Ogre::MaterialPtr generate(const Ogre::Terrain* terrain) override;
};

/// OGRE's terrain material needs 2 textures per layer and there are only 16 for one material. Here each kind of texture is an
/// array with one slice per layer, so 3 are enough for all of them, and there is room for a third one with occlusion,
/// roughness and metal. The distant terrain uses the same material, so there is no composite map (nor a light map).
class TerrainPbrMaterial: public Ogre::TerrainMaterialGeneratorA
{
public:
    /// If it isn't possible (see the log), OGRE's material is used with the colour textures alone.
    TerrainPbrMaterial(OTCDocument const& spec, std::string const& resource_group);
    ~TerrainPbrMaterial();

    void               requestOptions               (Ogre::Terrain* terrain) override;
    Ogre::MaterialPtr  generate                     (const Ogre::Terrain* terrain) override;
    Ogre::MaterialPtr  generateForCompositeMap      (const Ogre::Terrain* terrain) override { return Ogre::MaterialPtr(); }
    void               updateParams                 (const Ogre::MaterialPtr& mat, const Ogre::Terrain* terrain) override;
    void               updateParamsForCompositeMap  (const Ogre::MaterialPtr& mat, const Ogre::Terrain* terrain) override {}
    Ogre::uint8        getMaxLayers                 (const Ogre::Terrain* terrain) const override;

    enum TextureKind { COLOUR, NORMAL, OCCLUSION_ROUGHNESS_METAL, TEXTURE_KIND_COUNT };

    Ogre::TexturePtr const& GetTextureArray(TextureKind kind) const { return m_arrays[kind]; }
    int GetSlice(const Ogre::Terrain* terrain, int layer) const; //!< Position in the arrays

    /// How many the editor puts into a map. The material can show some more, but without the deep tracks: they need a texture, too
    static int GetMaxEditedLayers();

    bool HasFailed() const { return m_has_failed; } //!< Uses OGRE's material
    /// For another layer of the terrain, the materials must be generated again afterwards. Throws if its textures don't fit to the others.
    void AddTextures(OTCLayer const& layer, std::string const& resource_group);

private:
    void LoadLayers(OTCDocument const& spec, std::string const& resource_group); //!< Throws
    Ogre::MaterialPtr GenerateUsualMaterial(const Ogre::Terrain* terrain);
    bool AddLayerTextures(OTCLayer const& layer); //!< Throws if one is missing. False if they are there already
    Ogre::TexturePtr LoadArray(TextureKind kind, std::string const& resource_group) const; //!< Throws if the textures don't fit together
    void SetArray(TextureKind kind, Ogre::TexturePtr const& texture); //!< Removes the previous one

    struct LayerTextures { std::string files[TEXTURE_KIND_COUNT]; };
    std::vector<LayerTextures> m_layers; //!< Of all terrain pages, each one once
    Ogre::TexturePtr           m_arrays[TEXTURE_KIND_COUNT];
    bool                       m_has_failed = false; //!< Uses OGRE's material
};

/// @} // addtogroup Terrain

} // namespace RoR
