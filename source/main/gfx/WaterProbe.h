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
/// @brief Finds out if any of the water is in the picture, so that its reflection, refraction and depth are only drawn then.
///
/// Hydrax draws the scene up to three more times for them. But the water is one endless area: even without any lake around
/// it lies below the hills in front of the camera. So the graphics card is asked. After everything solid, the area is drawn
/// once more without leaving anything in the picture, and the pixels of it which aren't covered are counted.
/// The answer takes a few frames, nobody waits for it.

#pragma once

#include <Ogre.h>

namespace Hydrax { class Hydrax; }

namespace RoR {

class WaterProbe: public Ogre::SimpleRenderable
{
public:
    explicit WaterProbe(Hydrax::Hydrax* hydrax);
    ~WaterProbe() override;

    /// To be called once per frame
    void Update();

    bool IsWaterSeen() const { return m_unseen_frames < FRAMES_UNTIL_UNSEEN; }

    // Ogre::SimpleRenderable
    void _updateRenderQueue(Ogre::RenderQueue* queue) override;
    void getRenderOperation(Ogre::RenderOperation& op) override;
    void getWorldTransforms(Ogre::Matrix4* transform) const override;
    bool preRender(Ogre::SceneManager* scene_manager, Ogre::RenderSystem* render_system) override;
    void postRender(Ogre::SceneManager* scene_manager, Ogre::RenderSystem* render_system) override;
    Ogre::Real getBoundingRadius() const override { return 0.f; }
    Ogre::Real getSquaredViewDepth(const Ogre::Camera*) const override { return 0.f; }

private:
    static const int FRAMES_UNTIL_UNSEEN = 10; //!< A narrow strip behind trees comes and goes

    bool HasCameraJumped();
    void ApplyToRenderTargets();

    Hydrax::Hydrax*              m_hydrax;
    Ogre::SceneNode*             m_node = nullptr;
    Ogre::HardwareOcclusionQuery* m_query = nullptr; //!< None if not supported: the water always counts as seen
    bool                         m_is_counting = false;
    bool                         m_is_waiting = false; //!< For the answer
    int                          m_unseen_frames = 0;
    Ogre::Vector3                m_last_position = Ogre::Vector3::ZERO;
    Ogre::Vector3                m_last_direction = Ogre::Vector3::ZERO;
    unsigned long                m_last_refresh = 0;
    int                          m_refreshed_target = 0;
};

} // namespace RoR
