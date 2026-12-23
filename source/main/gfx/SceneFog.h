/*
    This source file is part of Rigs of Rods
    Copyright 2005-2012 Pierre-Michel Ricordel
    Copyright 2007-2012 Thomas Fischer
    Copyright 2013-2026 Petr Ohlidal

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
/// The scene fog for shaders RoR writes itself (sky, water, vegetation). OGRE has auto constants for the fog
/// colour and parameters, but none for the fog mode - and the mode changes at runtime (weather settings,
/// underwater, impostor and map renders switch it off). The mode is a shared parameter set 'SceneFog'
/// (float fogMode = Ogre::FogMode), refreshed at the start of every scene render, so it is right for each
/// render target. It exists from startup on, so material scripts can use it:
///
///     param_named_auto fogColour fog_colour
///     param_named_auto fogParams fog_params
///     shared_params_ref SceneFog
///
/// Generated shaders get the same through SceneFog::Attach().

#pragma once

#include <Ogre.h>

namespace RoR {

class SceneFog : public Ogre::SceneManager::Listener
{
public:
    static constexpr const char* SHARED_PARAMS_NAME = "SceneFog";

    /// Call once after creating Ogre::Root, before any resource group is initialised.
    static void CreateSharedParameters()
    {
        Ogre::GpuProgramManager& mgr = Ogre::GpuProgramManager::getSingleton();
        if (mgr.getAvailableSharedParameters().count(SHARED_PARAMS_NAME) == 0)
        {
            Ogre::GpuSharedParametersPtr params = mgr.createSharedParameters(SHARED_PARAMS_NAME);
            params->addConstantDefinition("fogMode", Ogre::GCT_FLOAT1);
            params->setNamedConstant("fogMode", 0.f);
        }
    }

    /// Generated shaders contain the fog mode. When fog appears in a scene without any (diving, settings), all of them are built again
    /// and the game stops for a moment. So a scene without fog has a linear one which no distance is in: with these numbers, the
    /// formula (end - distance) / (end - start) gives 1 + distance, that's never less than 1 = clear.
    static void SwitchOff(Ogre::SceneManager* scene_manager)
    {
        scene_manager->setFog(Ogre::FOG_LINEAR, scene_manager->getFogColour(), 0.f, /*start:*/0.f, /*end:*/-1.f);
    }

    static bool IsOn(Ogre::SceneManager const* scene_manager)
    {
        const Ogre::FogMode mode = scene_manager->getFogMode();
        return mode != Ogre::FOG_NONE && !(mode == Ogre::FOG_LINEAR && scene_manager->getFogEnd() < scene_manager->getFogStart());
    }

    /// Keeps 'fogMode' in step with the scene manager's fog.
    static void Install(Ogre::SceneManager* scene_manager)
    {
        static SceneFog s_instance;
        scene_manager->addListener(&s_instance);
        s_instance.Update(scene_manager);
    }

    /// For generated programs: binds the fog uniforms if the program has them.
    static void Attach(const Ogre::GpuProgramParametersSharedPtr& params)
    {
        if (!params || params->_findNamedConstantDefinition("fogMode") == nullptr)
        {
            return;
        }
        params->setNamedAutoConstant("fogColour", Ogre::GpuProgramParameters::ACT_FOG_COLOUR);
        params->setNamedAutoConstant("fogParams", Ogre::GpuProgramParameters::ACT_FOG_PARAMS);
        params->addSharedParameters(SHARED_PARAMS_NAME);
    }

    /// For Cg fragment programs, see CgSceneFog.h. What the pass adds to the picture has to fade away in the fog, not to add the fog again.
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
                    Ogre::Vector4 blend;
                    // Without a depth check it's not a part of the scene, but something in front of the screen
                    if (pass->hasFragmentProgram() && pass->getDepthCheckEnabled() && GetBlend(pass, blend))
                    {
                        const Ogre::GpuProgramParametersSharedPtr& params = pass->getFragmentProgramParameters();
                        if (params && params->_findNamedConstantDefinition("fogBlend") != nullptr)
                        {
                            params->setNamedConstant("fogBlend", blend);
                            Attach(params);
                        }
                    }
                }
            }
        }
    }

    void preFindVisibleObjects(Ogre::SceneManager* source, Ogre::SceneManager::IlluminationRenderStage irs, Ogre::Viewport* v) override
    {
        this->Update(source);
    }

private:
    /// The colour in dense fog is: fog colour * x + y
    static bool GetBlend(const Ogre::Pass* pass, Ogre::Vector4& blend)
    {
        const Ogre::SceneBlendFactor source = pass->getSourceBlendFactor();
        const Ogre::SceneBlendFactor dest = pass->getDestBlendFactor();
        if ((dest == Ogre::SBF_ZERO && source == Ogre::SBF_ONE) || (dest == Ogre::SBF_ONE_MINUS_SOURCE_ALPHA && source == Ogre::SBF_SOURCE_ALPHA))
        {
            blend = Ogre::Vector4(1.f, 0.f, 0.f, 0.f);
            return true;
        }
        if (dest == Ogre::SBF_ONE) // Adds
        {
            blend = Ogre::Vector4(0.f, 0.f, 0.f, 0.f);
            return true;
        }
        if ((dest == Ogre::SBF_ZERO && source == Ogre::SBF_DEST_COLOUR) || (dest == Ogre::SBF_SOURCE_COLOUR && source == Ogre::SBF_ZERO)) // Multiplies
        {
            blend = Ogre::Vector4(0.f, 1.f, 0.f, 0.f);
            return true;
        }
        return false;
    }

    void Update(Ogre::SceneManager* scene_manager)
    {
        const float mode = float(scene_manager->getFogMode());
        if (mode != m_mode)
        {
            m_mode = mode;
            Ogre::GpuProgramManager::getSingleton().getSharedParameters(SHARED_PARAMS_NAME)->setNamedConstant("fogMode", mode);
        }
    }

    float m_mode = -1.f;
};

} // namespace RoR
