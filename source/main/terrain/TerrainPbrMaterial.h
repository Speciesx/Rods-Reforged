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

#include <algorithm>
#include <array>
#include <iterator>
#include <map>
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

/// OGRE's terrain material needs 2 textures per layer and there are only 16 for one material. Here each kind of texture is an
/// array with one slice per layer, so 3 are enough for all of them, and there is room for a third one with occlusion,
/// roughness and metal. The distant terrain uses the same material, so there is no composite map (nor a light map).
///
/// Textures without the third one (and maybe without normals) work, too: they get an even, rough surface.
///
/// Maps without physically based layers get OGRE's material. It's the same class because a terrain keeps its generator,
/// while the terrain editor can change the kind of its material.
class TerrainPbrMaterial: public Ogre::TerrainMaterialGeneratorA
{
public:
    /// What the layers of each terrain page looked like before. They are shown left of the line, see `SetCompareLine()`
    typedef std::map<const Ogre::Terrain*, std::vector<OTCLayer>> Comparison;

    /// If it isn't possible (see the log), OGRE's material is used with the colour textures alone.
    TerrainPbrMaterial(OTCDocument const& spec, std::string const& resource_group);
    /// The materials must be generated again afterwards. Throws if it isn't possible, nothing is changed then.
    void Configure(OTCDocument const& spec, std::string const& resource_group, Comparison const& before);
    bool IsEnabled() const { return m_is_enabled; }

    bool  IsComparing() const { return !m_before.empty(); }
    std::vector<OTCLayer> const& GetLayersBefore(const Ogre::Terrain* terrain) const { return m_before.at(terrain); }
    void  SetCompareLine(float line) { m_compare_line = line; } //!< X / distance in view space
    float GetCompareLine() const { return m_compare_line; }
    ~TerrainPbrMaterial();

    void               requestOptions               (Ogre::Terrain* terrain) override;
    Ogre::MaterialPtr  generate                     (const Ogre::Terrain* terrain) override;
    Ogre::MaterialPtr  generateForCompositeMap      (const Ogre::Terrain* terrain) override;
    void               updateParams                 (const Ogre::MaterialPtr& mat, const Ogre::Terrain* terrain) override;
    void               updateParamsForCompositeMap  (const Ogre::MaterialPtr& mat, const Ogre::Terrain* terrain) override;
    Ogre::uint8        getMaxLayers                 (const Ogre::Terrain* terrain) const override;

    enum TextureKind { COLOUR, NORMAL, OCCLUSION_ROUGHNESS_METAL, TEXTURE_KIND_COUNT };

    Ogre::TexturePtr const& GetTextureArray(TextureKind kind) const { return m_arrays[kind]; }
    int GetSlice(std::string const& colour_texture) const; //!< Position in the arrays
    bool HasVariation(int slice) const { return !m_layers[slice].files[OCCLUSION_ROUGHNESS_METAL].empty(); } //!< Made to be shifted in patches. Others may be a picture of the whole map

    /// How many the editor puts into a map. The material can show some more, but without the deep tracks: they need a texture, too
    static int GetMaxEditedLayers();

    bool HasFailed() const { return m_has_failed; } //!< Uses OGRE's material
    /// For another layer of the terrain, the materials must be generated again afterwards. Throws if its textures don't fit to the others.
    void AddTextures(OTCLayer const& layer, std::string const& resource_group);

private:
    struct LayerTextures
    {
        std::string files[TEXTURE_KIND_COUNT]; //!< Only the first one is always there

        bool operator==(LayerTextures const& other) const { return std::equal(std::begin(files), std::end(files), std::begin(other.files)); }
    };
    typedef std::array<Ogre::TexturePtr, TEXTURE_KIND_COUNT> TextureArrays;

    Ogre::MaterialPtr GenerateUsualMaterial(const Ogre::Terrain* terrain);
    static bool AddLayerTextures(std::vector<LayerTextures>& layers, OTCLayer const& layer); //!< Throws if the colour is missing. False if they are there already
    static TextureArrays LoadArrays(std::vector<LayerTextures> const& layers, std::string const& resource_group); //!< Throws
    static Ogre::TexturePtr LoadArray(std::vector<LayerTextures> const& layers, TextureKind kind, std::string const& resource_group); //!< Throws
    static void RemoveArrays(TextureArrays& arrays);
    void SetLayers(std::vector<LayerTextures> const& layers, std::string const& resource_group); //!< Throws, nothing is changed then

    std::vector<LayerTextures> m_layers; //!< Of all terrain pages, each one once
    TextureArrays              m_arrays;
    Comparison                 m_before;
    float                      m_compare_line = 0.f;
    bool                       m_is_enabled = false; //!< Otherwise a map without physically based layers
    bool                       m_has_failed = false; //!< Uses OGRE's material
};

/// @} // addtogroup Terrain

} // namespace RoR
