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

#include "ShaderSchemeListener.h"

#include <OgreTechnique.h>

using namespace Ogre;
using namespace RoR;

Technique* ShaderSchemeListener::handleSchemeNotFound(unsigned short, String const& scheme_name, Material* material,
    unsigned short, Renderable const*)
{
    if (!m_generator->hasRenderState(scheme_name)
        || !m_generator->createShaderBasedTechnique(*material, MaterialManager::DEFAULT_SCHEME_NAME, scheme_name))
    {
        return nullptr;
    }

    m_generator->validateMaterial(scheme_name, *material); // Generates the shaders
    for (Technique* technique : material->getTechniques())
    {
        if (technique->getSchemeName() == scheme_name)
        {
            return technique;
        }
    }
    return nullptr;
}

bool ShaderSchemeListener::afterIlluminationPassesCreated(Technique* technique)
{
    if (!m_generator->hasRenderState(technique->getSchemeName()))
        return false;

    Material const* material = technique->getParent();
    m_generator->validateMaterialIlluminationPasses(technique->getSchemeName(), material->getName(), material->getGroup());
    return true;
}

bool ShaderSchemeListener::beforeIlluminationPassesCleared(Technique* technique)
{
    if (!m_generator->hasRenderState(technique->getSchemeName()))
        return false;

    Material const* material = technique->getParent();
    m_generator->invalidateMaterialIlluminationPasses(technique->getSchemeName(), material->getName(), material->getGroup());
    return true;
}
