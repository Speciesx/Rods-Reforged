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

#pragma once

#include <OgreMaterialManager.h>
#include <OgreRTShaderSystem.h>

namespace RoR {

/// @addtogroup Gfx
/// @{

/// When a material has no technique for a scheme of the RTShader system (e.g. because it has no shaders), generates one.
class ShaderSchemeListener: public Ogre::MaterialManager::Listener
{
public:
    explicit ShaderSchemeListener(Ogre::RTShader::ShaderGenerator* generator): m_generator(generator) {}

    // Ogre::MaterialManager::Listener
    Ogre::Technique* handleSchemeNotFound(unsigned short scheme_index, Ogre::String const& scheme_name, Ogre::Material* material,
        unsigned short lod_index, Ogre::Renderable const* renderable) override;
    bool afterIlluminationPassesCreated(Ogre::Technique* technique) override;
    bool beforeIlluminationPassesCleared(Ogre::Technique* technique) override;

private:
    Ogre::RTShader::ShaderGenerator* m_generator;
};

/// @} // addtogroup Gfx

} // namespace RoR
