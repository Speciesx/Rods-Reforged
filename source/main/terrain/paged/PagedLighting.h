/*
    This source file is part of Rigs of Rods
    Copyright 2005-2012 Pierre-Michel Ricordel
    Copyright 2007-2012 Thomas Fischer
    Copyright 2013-2024 Petr Ohlidal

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

// Lighting of PagedGeometry vegetation (batched trees, grass) in its own programs: the sun and the nearest
// lights (vehicle headlights, terrain object lights). The formula lives in resources/paged/PagedLighting.glsl,
// shared by the unified shaders and the generated HLSL/GLSL programs.

#include "LightReach.h"
#include "LightSelection.h"

#include <Ogre.h>

namespace PagedLighting {

/// Lights per page: the sun plus the nearest point and spot lights, as many as in all other materials.
inline int MaxLights() { return RoR::LightSelection::GetMaxLights(); }

/// Uniform declarations and the shared lighting function for a generated program.
/// `hlsl`: HLSL / Cg type names (float4), otherwise GLSL (vec4).
inline Ogre::String Source(bool hlsl)
{
    const Ogre::String n = Ogre::StringConverter::toString(MaxLights());
    const Ogre::String type = hlsl ? "uniform float4 " : "uniform vec4 ";
    return "#define PAGED_MAX_LIGHTS " + n + "\n"
        + type + "lightPosition[" + n + "];\n"
        + type + "lightDiffuseColour[" + n + "];\n"
        + type + "lightAttenuation[" + n + "];\n"
        + type + "lightDirection[" + n + "];\n"
        + type + "spotlightParams[" + n + "];\n"
        + type + "lightAmbient;\n"
        + "#include \"PagedLighting.glsl\"\n";
}

/// Preprocessor define for the unified shaders (Default_fp.glsl).
inline Ogre::String Defines()
{
    return "PAGED_MAX_LIGHTS=" + Ogre::StringConverter::toString(MaxLights()) + ",";
}

/// Auto constants of the lighting uniforms. `max_lights`: PAGED_MAX_LIGHTS of the program.
inline void SetParameters(Ogre::Pass* pass, int max_lights = MaxLights())
{
    using Ogre::GpuProgramParameters;
    // Lit per pixel by the unified shaders, per vertex by the generated ones
    Ogre::GpuProgramParametersSharedPtr params = pass->getVertexProgramParameters();
    if (pass->hasFragmentProgram() && pass->getFragmentProgramParameters()->_findNamedConstantDefinition("lightPosition") != nullptr)
    {
        params = pass->getFragmentProgramParameters();
    }
    params->setNamedAutoConstant("lightPosition", GpuProgramParameters::ACT_LIGHT_POSITION_OBJECT_SPACE_ARRAY, max_lights);
    params->setNamedAutoConstant("lightDiffuseColour", GpuProgramParameters::ACT_DERIVED_LIGHT_DIFFUSE_COLOUR_ARRAY, max_lights);
    params->setNamedAutoConstant("lightAttenuation", GpuProgramParameters::ACT_LIGHT_ATTENUATION_ARRAY, max_lights);
    params->setNamedAutoConstant("lightDirection", GpuProgramParameters::ACT_LIGHT_DIRECTION_OBJECT_SPACE_ARRAY, max_lights);
    params->setNamedAutoConstant("spotlightParams", GpuProgramParameters::ACT_SPOTLIGHT_PARAMS_ARRAY, max_lights);
    if (params->_findNamedConstantDefinition("lightsToSkip") != nullptr)
    {
        params->setNamedAutoConstant("lightsToSkip", GpuProgramParameters::ACT_CUSTOM, RoR::LightReach::PARAMETER);
    }
    params->setNamedAutoConstant("lightAmbient", GpuProgramParameters::ACT_DERIVED_AMBIENT_LIGHT_COLOUR);
    pass->setMaxSimultaneousLights(OGRE_MAX_SIMULTANEOUS_LIGHTS); // OGRE's default: the program gets the whole list
}

} // namespace PagedLighting
