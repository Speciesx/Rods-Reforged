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
/// @brief Deforms flexbodies with a compute shader (Direct3D 11, OpenGL 4.3).
///
/// The result goes into the usual vertex buffers of the mesh. Whatever draws it - any material, also those of mods, shadow maps,
/// the depth of the water - doesn't notice a difference. Only the nodes of the vehicle go to the graphics card in each frame,
/// instead of all vertices.

#pragma once

#include "Locator_t.h"
#include "SimBuffers.h"

#include <Ogre.h>

#include <memory>
#include <vector>

namespace RoR {

class FlexbodyGpu
{
public:
    /// What the graphics card keeps of a flexbody. Gone together with the `FlexbodyGpu`.
    class Body
    {
    public:
        virtual ~Body() = default;
    };

    /// @return Nothing if the render system or the graphics card can't do it
    static std::unique_ptr<FlexbodyGpu> Create();

    virtual ~FlexbodyGpu() = default;

    /// @param targets Buffers with 3 floats per vertex: all of the positions, then all of the normals
    /// @return Nothing if there isn't enough memory
    virtual std::unique_ptr<Body> CreateBody(Locator_t const* locators, Ogre::Vector3 const* src_normals, size_t num_vertices,
        std::vector<Ogre::HardwareVertexBufferSharedPtr> const& targets) = 0;

    /// Of the vehicle whose bodies come next
    virtual void SetNodes(NodeSB const* nodes, size_t num_nodes) = 0;

    /// The same as `DeformFlexbody()`
    virtual void Deform(Body& body, Ogre::Vector3 const& center) = 0;

    /// To the target buffers. Do this after `Deform()` of all bodies of the vehicle, then the graphics card doesn't have to wait for each one.
    virtual void Copy(Body& body) = 0;

    /// The render system makes a new device if it lost the old one
    virtual bool IsDeviceCurrent() const { return true; }

    /// To tell a new one from the one before
    int GetSerial() const { return m_serial; }

protected:
    FlexbodyGpu();

private:
    int m_serial;
};

} // namespace RoR
