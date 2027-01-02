/*
    This source file is part of Rigs of Rods
    Copyright 2026 Rigs of Rods contributors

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
/// @brief Mipmaps and a valid size for DXT compressed textures which lack them

#pragma once

#include <OgreDataStream.h>
#include <OgreImage.h>

namespace RoR {

/// Direct3D 11 and Vulkan can't generate mipmaps for compressed textures, OGRE then uses the texture without any: it
/// flickers in the distance. Direct3D 11 also rejects sizes which are no multiple of the 4x4 block. This calculates the
/// missing mipmaps and scales such a texture to the next multiple of 4, both stay compressed. OpenGL needs neither.
/// @param stream A DDS file
/// @param num_mipmaps How many mipmaps the texture wants, 0 for none
/// @return The completed DDS file, or `stream` if there is nothing to do
Ogre::DataStreamPtr CompleteDxtTexture(Ogre::DataStreamPtr const& stream, Ogre::uint32 num_mipmaps);

/// OGRE can't convert or scale a compressed picture, which reading its pixels needs
/// @param dst Its largest mipmap as PF_BYTE_RGBA
/// @return false if it is no DXT
bool DecompressDxt(Ogre::Image const& src, Ogre::Image& dst);

/// Scales a picture and compresses it, with mipmaps down to 4x4 texels. An alpha channel is left out.
/// @param width, height Powers of two, at least 4
/// @param format PF_DXT1, or PF_BC5_UNORM for a normal map: just red and green
/// @return false if it can't read the format of `src`
bool CompressPicture(Ogre::Image const& src, Ogre::uint32 width, Ogre::uint32 height, Ogre::PixelFormat format, Ogre::Image& dst);

} // namespace RoR
