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
/// The cube map for reflections shows the world without the vehicle. Seen from the driver's seat, the doors and the dashboard would mirror
/// the ground outside. Everything which is near this camera belongs to the cabin, and the cabin is dark: see `cabinReflection()` in
/// nicemetal_mm.cg and nicemetal.cg.

#pragma once

#include <Ogre.h>

namespace RoR {

/// A shared parameter set 'CabinView' with `float cabinReach` (meters around the camera, 0 if it isn't in a cabin), like `SceneFog`.
class CabinView
{
public:
    static constexpr const char* SHARED_PARAMS_NAME = "CabinView";

    /// Call once after creating Ogre::Root, before any resource group is initialised.
    static void CreateSharedParameters()
    {
        Ogre::GpuProgramManager& manager = Ogre::GpuProgramManager::getSingleton();
        if (manager.getAvailableSharedParameters().count(SHARED_PARAMS_NAME) == 0)
        {
            Ogre::GpuSharedParametersPtr params = manager.createSharedParameters(SHARED_PARAMS_NAME);
            params->addConstantDefinition("cabinReach", Ogre::GCT_FLOAT1);
            params->setNamedConstant("cabinReach", 0.f);
        }
    }

    /// Once per frame
    static void Update(bool is_in_cabin)
    {
        const float REACH = 2.f; // To the door on the other side of a truck
        Ogre::GpuProgramManager::getSingleton().getSharedParameters(SHARED_PARAMS_NAME)->setNamedConstant("cabinReach", is_in_cabin ? REACH : 0.f);
    }

    static void AttachToMaterials(const Ogre::String& resource_group)
    {
        for (auto& resource : Ogre::MaterialManager::getSingleton().getResourceIterator())
        {
            Ogre::Material* material = static_cast<Ogre::Material*>(resource.second.get());
            if (material->getGroup() != resource_group)
            {
                continue;
            }
            for (Ogre::Technique* technique : material->getTechniques())
            {
                for (Ogre::Pass* pass : technique->getPasses())
                {
                    if (!pass->hasFragmentProgram())
                    {
                        continue;
                    }
                    const Ogre::GpuProgramParametersSharedPtr& params = pass->getFragmentProgramParameters();
                    if (params != nullptr && params->_findNamedConstantDefinition("cabinReach") != nullptr)
                    {
                        params->addSharedParameters(SHARED_PARAMS_NAME);
                    }
                }
            }
        }
    }
};

} // namespace RoR
