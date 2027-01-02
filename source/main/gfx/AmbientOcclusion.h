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
/// Ambient occlusion (gfx_ssao): places which see little of the sky get darker, for example under vehicles and in corners.
/// Computed from the depth of the scene only, so it works with any content.

#pragma once

#include <Ogre.h>
#include <OgreCompositorInstance.h>

namespace RoR {

/// Draws into the scene while it's rendered: after everything solid and before the particles, which must not get darker.
/// The scene must be rendered by a compositor into 'rt_scene', a texture with depth (scheme `SCENE_SCHEME`).
/// Exists only while ambient occlusion is on.
class AmbientOcclusion: public Ogre::RenderQueueListener
{
public:
    static constexpr const char* SCENE_SCHEME = "SceneDepth"; //!< Technique of the compositors 'RoR/Scene' and 'RoR/HeatHaze'
    static constexpr int MAX_QUALITY = 3;

    static bool IsSupported(); //!< Direct3D 11 and OpenGL 3+

    AmbientOcclusion(Ogre::SceneManager* scene_manager, Ogre::uint8 first_queue_after);
    ~AmbientOcclusion();

    /// @param scene   The compositor which renders the scene now, or nullptr
    /// @param quality 1 to MAX_QUALITY
    /// @param strength 1 = as computed
    /// @param sky_share Part of the light which comes from the sky, for shaders which don't tell it. See `SkyShare`
    void Update(Ogre::CompositorInstance* scene, int quality, float strength, float sky_share);

    // Ogre::RenderQueueListener
    void renderQueueStarted(Ogre::uint8 queue, const Ogre::String& invocation, bool& skip) override;

private:
    struct Target
    {
        Ogre::TexturePtr texture;
        Ogre::Viewport*  viewport = nullptr;
    };

    void CreateTargets(Ogre::uint32 width, Ogre::uint32 height, int quality);
    void DestroyTargets();
    Target CreateTarget(const char* name, Ogre::uint32 width, Ogre::uint32 height, Ogre::PixelFormat format);
    void Draw(Ogre::Pass* pass, Ogre::Viewport* viewport);
    void SetConstants(Ogre::Camera* camera);

    Ogre::SceneManager*       m_scene_manager;
    Ogre::uint8               m_first_queue_after;
    Ogre::CompositorInstance* m_scene = nullptr;
    int                       m_quality = 0;
    float                     m_strength = 1.f;
    float                     m_sky_share = 1.f;

    Target m_distance;  //!< Distance from the camera in meters
    Target m_occlusion; //!< Before blurring, half the size except with the best quality
    Target m_light;     //!< The result, the scene is multiplied with it

    Ogre::Pass* m_distance_pass = nullptr;
    Ogre::Pass* m_occlusion_pass = nullptr;
    Ogre::Pass* m_blur_pass = nullptr;
    Ogre::Pass* m_apply_pass = nullptr;
};

} // namespace RoR
