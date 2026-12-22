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
/// @brief Which lights are used if there are more than the shaders can take.
///
/// Materials get the first OGRE_MAX_SIMULTANEOUS_LIGHTS lights of one list for the whole view. OGRE sorts it by the
/// distance to the camera: the tail lights of a truck seen from behind displace its headlights, and with many
/// headlights at almost the same distance, the last places change hands with every vibration - the lit ground, trees
/// and grass flicker.
///
/// Here the distance counts in relation to the reach of the light, and a light already in use keeps its place unless
/// another one is clearly closer. OGRE only asks for the order if texture shadows are on.

#pragma once

#include <Ogre.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <vector>

namespace RoR {

class LightSelection : public Ogre::ShadowTextureListener
{
public:
    static void Install(Ogre::SceneManager* scene_manager)
    {
        static LightSelection s_instance;
        s_instance.m_scene_manager = scene_manager;
        scene_manager->addShadowTextureListener(&s_instance);
    }

    bool sortLightsAffectingFrustum(Ogre::LightList& lights) override
    {
        const Ogre::Viewport* viewport = m_scene_manager->getCurrentViewport();
        std::vector<const Ogre::Light*>& used = m_used_lights[(viewport != nullptr) ? viewport->getCamera() : nullptr];

        struct Candidate
        {
            Ogre::Light* light;
            float rank; // The lower the better
        };
        std::vector<Candidate> candidates;
        candidates.reserve(lights.size());
        for (Ogre::Light* light : lights)
        {
            float rank = 0.f; // Directional lights are everywhere
            if (light->getType() != Ogre::Light::LT_DIRECTIONAL)
            {
                rank = std::sqrt(light->tempSquareDist) / std::max(light->getAttenuationRange(), 0.001f);
                if (std::find(used.begin(), used.end(), light) != used.end())
                {
                    rank *= KEEP_FACTOR;
                }
                if (!std::isfinite(rank)) // The vehicle has exploded
                {
                    rank = std::numeric_limits<float>::max();
                }
            }
            candidates.push_back({ light, rank });
        }

        std::stable_sort(candidates.begin(), candidates.end(), [](Candidate const& a, Candidate const& b)
            {
                if (a.light->getCastShadows() != b.light->getCastShadows())
                {
                    return a.light->getCastShadows(); // OGRE demands shadow casters first
                }
                return a.rank < b.rank;
            });

        used.clear();
        for (size_t i = 0; i < candidates.size(); i++)
        {
            lights[i] = candidates[i].light;
            if (i < OGRE_MAX_SIMULTANEOUS_LIGHTS)
            {
                used.push_back(candidates[i].light);
            }
        }
        return true;
    }

private:
    static constexpr float KEEP_FACTOR = 0.8f;

    Ogre::SceneManager* m_scene_manager = nullptr;
    std::map<const Ogre::Camera*, std::vector<const Ogre::Light*>> m_used_lights; //!< Only compared, they may be gone
};

} // namespace RoR
