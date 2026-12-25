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
/// @brief The wind for shaders RoR writes itself (trees).

#pragma once

#include <Ogre.h>

#include <algorithm>
#include <cmath>

namespace RoR {

/// A shared parameter set 'SceneWind' with `vec4 wind` (x and z of its direction * strength 0 - 1, seconds), like `SceneFog`.
class SceneWind
{
public:
    static constexpr const char* SHARED_PARAMS_NAME = "SceneWind";

    /// Call once after creating Ogre::Root, before any resource group is initialised.
    static void CreateSharedParameters()
    {
        Ogre::GpuProgramManager& manager = Ogre::GpuProgramManager::getSingleton();
        if (manager.getAvailableSharedParameters().count(SHARED_PARAMS_NAME) == 0)
        {
            Ogre::GpuSharedParametersPtr params = manager.createSharedParameters(SHARED_PARAMS_NAME);
            params->addConstantDefinition("wind", Ogre::GCT_FLOAT4);
            params->setNamedConstant("wind", Ogre::Vector4(BREEZE, 0.f, 0.f, 0.f));
        }
    }

    /// Once per frame. `velocity`: up to 1 for a storm, `dt`: 0 while the simulation is paused
    static void Update(Ogre::Vector3 const& velocity, float dt)
    {
        static float time = 0.f;
        time = std::fmod(time + dt, 3600.f); // Later, the sines in the shader would get jerky

        const float strength = static_cast<float>(std::hypot(velocity.x, velocity.z));
        Ogre::Vector4 wind(BREEZE, 0.f, time, 0.f);
        if (strength > 0.001f)
        {
            const float factor = (BREEZE + (1.f - BREEZE) * std::min(strength, 1.f)) / strength; // The air is never quite still
            wind.x = velocity.x * factor;
            wind.y = velocity.z * factor;
        }
        Ogre::GpuProgramManager::getSingleton().getSharedParameters(SHARED_PARAMS_NAME)->setNamedConstant("wind", wind);
    }

    static void Attach(Ogre::GpuProgramParametersSharedPtr const& params)
    {
        if (params != nullptr && params->_findNamedConstantDefinition("wind") != nullptr)
        {
            params->addSharedParameters(SHARED_PARAMS_NAME);
        }
    }

private:
    static constexpr float BREEZE = 0.2f;
};

} // namespace RoR
