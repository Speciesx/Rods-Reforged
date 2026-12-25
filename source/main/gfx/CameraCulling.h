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
/// @brief Leaves out more than what is outside of the picture.

#pragma once

#include <OgreCamera.h>

namespace RoR {

/// @addtogroup Gfx
/// @{

/// Attached to a camera, the scene manager asks this for each scene node. What isn't wanted is neither sorted nor drawn, and
/// the nodes below it aren't looked at.
class CameraCulling: public Ogre::Frustum
{
public:
    void Begin(Ogre::Camera* camera)
    {
        m_camera = camera;
        m_camera->setCullingFrustum(this);
    }

    void End()
    {
        if (m_camera != nullptr)
        {
            m_camera->setCullingFrustum(nullptr);
            m_camera = nullptr;
        }
    }

    bool isVisible(Ogre::AxisAlignedBox const& bound, Ogre::FrustumPlane* culled_by) const override
    {
        return m_camera->Frustum::isVisible(bound, culled_by) && (!bound.isFinite() || this->IsWanted(bound));
    }
    bool isVisible(Ogre::Sphere const& bound, Ogre::FrustumPlane* culled_by) const override { return m_camera->Frustum::isVisible(bound, culled_by); }
    bool isVisible(Ogre::Vector3 const& vert, Ogre::FrustumPlane* culled_by) const override { return m_camera->Frustum::isVisible(vert, culled_by); }
    Ogre::Affine3 const& getViewMatrix() const override { return m_camera->Frustum::getViewMatrix(); }
    float getNearClipDistance() const override { return m_camera->Frustum::getNearClipDistance(); }
    float getFarClipDistance() const override { return m_camera->Frustum::getFarClipDistance(); }

protected:
    virtual bool IsWanted(Ogre::AxisAlignedBox const& bound) const = 0; //!< Something finite in the picture

private:
    Ogre::Camera* m_camera = nullptr;
};

/// @} // addtogroup Gfx

} // namespace RoR
