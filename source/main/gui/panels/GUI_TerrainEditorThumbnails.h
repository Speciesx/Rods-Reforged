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
/// @brief Small rendered previews of terrain objects for the terrain editor window.

#pragma once

#include <Ogre.h>

#include <functional>
#include <map>
#include <string>
#include <vector>

namespace RoR {
namespace GUI {

class TerrainEditorThumbnails
{
public:
    static const int SIZE = 96;

    /// Renders at most one preview per frame; returns null until it's ready or if the object has no mesh
    Ogre::TexturePtr Get(std::string const& odef_name);
    Ogre::TexturePtr GetMesh(std::string const& mesh_name);        //!< An upright mesh, like the trees
    Ogre::TexturePtr GetPreview(std::string const& preview_filename); //!< The preview image from the mod cache
    Ogre::TexturePtr GetSwatch(std::string const& texture_name);   //!< Small copy without alpha, for the texture layers
    Ogre::TexturePtr GetPicture(std::string const& texture_name);  //!< Small copy of an image, with the background of a card where it's transparent
    /// Another picture takes the place of the last one with this name if it has another `id`
    Ogre::TexturePtr GetPixels(std::string const& name, int id, std::vector<uint8_t> const& rgb, int width, int height);
    void NewFrame() { m_can_render = true; }
    void Clear();

private:
    typedef std::function<Ogre::TexturePtr()> Maker;
    Ogre::TexturePtr Cached(std::string const& key, Maker const& make);
    Ogre::TexturePtr Render(std::string const& mesh_name, std::string const& resource_group, Ogre::Vector3 const& scale, float pitch);
    Ogre::TexturePtr LoadSwatch(std::string const& texture_name);
    Ogre::TexturePtr LoadPicture(std::string const& texture_name);

    std::map<std::string, Ogre::TexturePtr> m_textures;
    std::map<std::string, int> m_picture_ids; //!< Of `GetPixels()`
    bool m_can_render = true;
};

} // namespace GUI
} // namespace RoR
