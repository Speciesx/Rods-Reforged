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
/// @brief The lying snow for shaders RoR writes itself (vegetation).

#pragma once

#include <Ogre.h>

namespace RoR {

/// A shared parameter set 'SceneSnow' with `float lyingSnow` (0 - 1), like `SceneFog`.
class SceneSnow
{
public:
    static constexpr const char* SHARED_PARAMS_NAME = "SceneSnow";

    /// Call once after creating Ogre::Root, before any resource group is initialised.
    static void CreateSharedParameters()
    {
        Ogre::GpuProgramManager& manager = Ogre::GpuProgramManager::getSingleton();
        if (manager.getAvailableSharedParameters().count(SHARED_PARAMS_NAME) == 0)
        {
            Ogre::GpuSharedParametersPtr params = manager.createSharedParameters(SHARED_PARAMS_NAME);
            params->addConstantDefinition("lyingSnow", Ogre::GCT_FLOAT1);
            params->setNamedConstant("lyingSnow", 0.f);
        }
    }

    static void Set(float lying_snow)
    {
        Ogre::GpuProgramManager::getSingleton().getSharedParameters(SHARED_PARAMS_NAME)->setNamedConstant("lyingSnow", lying_snow);
    }

    static void Attach(Ogre::GpuProgramParametersSharedPtr const& params)
    {
        if (params != nullptr && params->_findNamedConstantDefinition("lyingSnow") != nullptr)
        {
            params->addSharedParameters(SHARED_PARAMS_NAME);
        }
    }
};

} // namespace RoR
