/*
    This source file is part of Rigs of Rods
    Copyright 2026 Rigs of Rods Community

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

#include <Ogre.h>

#include <array>
#include <chrono>
#include <string>
#include <unordered_map>
#include <vector>

namespace RoR {

/// @addtogroup Gfx
/// @{

/// Counts draw calls, triangles and the time of the processor by the kind of scene object they come from (OGRE movable type),
/// separately for the picture, other textures (water, mirrors) and shadow textures. For benchmarks; costs nothing unless enabled.
/// Draw calls of renderables not attached to the scene graph (overlays, GUI) count as 'other'.
class DrawCallBreakdown : public Ogre::RenderObjectListener, public Ogre::SceneManager::Listener, public Ogre::RenderQueueListener
{
public:
    void Enable(Ogre::SceneManager* scene_mgr);
    void Disable();
    bool IsEnabled() const { return m_scene_mgr != nullptr; }
    void Reset();                       //!< Maps the current scene objects again (they come and go) and zeroes the counts
    std::string GetCounts() const;      //!< Since Reset(), as "main:Entity=123;shadow:Entity=45;...;main:Entity triangles=...;main:Entity us=..."

    // Ogre::RenderObjectListener
    void notifyRenderSingleObject(Ogre::Renderable* rend, const Ogre::Pass* pass, const Ogre::AutoParamDataSource* source,
        const Ogre::LightList* light_list, bool suppress_render_state_changes) override;

    // Ogre::SceneManager::Listener
    void preFindVisibleObjects(Ogre::SceneManager* source, Ogre::SceneManager::IlluminationRenderStage irs, Ogre::Viewport* viewport) override;
    void postFindVisibleObjects(Ogre::SceneManager* source, Ogre::SceneManager::IlluminationRenderStage irs, Ogre::Viewport* viewport) override;

    // Ogre::RenderQueueListener
    void postRenderQueues() override;

private:
    enum RenderStage { STAGE_MAIN, STAGE_TEXTURE, STAGE_SHADOW, STAGE_COUNT };

    struct Counts
    {
        size_t draw_calls = 0;
        size_t triangles = 0;
        double microseconds = 0.0; //!< Until the next draw call
    };

    RenderStage GetStage() const;
    void MeasureUntilNow(double* next); //!< The time since the last call goes to what was given there

    void MapSceneNode(Ogre::SceneNode* node);
    void MapMovable(Ogre::MovableObject* movable);
    size_t GetCategory(std::string const& name);

    Ogre::SceneManager* m_scene_mgr = nullptr;
    std::vector<std::string> m_category_names;                                //!< Index 0 = 'other'
    std::unordered_map<const Ogre::Renderable*, size_t> m_category_by_renderable;
    std::array<std::vector<Counts>, STAGE_COUNT> m_counts;                     //!< [stage][category]
    std::array<double, STAGE_COUNT> m_find_microseconds = {};                  //!< Finding out what is visible
    double* m_measured = nullptr;
    std::chrono::steady_clock::time_point m_measured_since;
};

/// @} // addtogroup Gfx

} // namespace RoR
