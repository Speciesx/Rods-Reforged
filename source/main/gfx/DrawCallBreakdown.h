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
#include <string>
#include <unordered_map>
#include <vector>

namespace RoR {

/// @addtogroup Gfx
/// @{

/// Counts draw calls by the kind of scene object they come from (OGRE movable type), separately for the
/// main render and shadow texture renders. For benchmarks; costs nothing unless enabled.
/// Draw calls of renderables not attached to the scene graph (overlays, GUI) count as 'other'.
class DrawCallBreakdown : public Ogre::RenderObjectListener
{
public:
    void Enable(Ogre::SceneManager* scene_mgr);
    void Disable();
    bool IsEnabled() const { return m_scene_mgr != nullptr; }
    void Reset();                       //!< Maps the current scene objects again (they come and go) and zeroes the counts
    std::string GetCounts() const;      //!< Counts since Reset() as "main:Entity=123;shadow:Entity=45;..."

    // Ogre::RenderObjectListener
    void notifyRenderSingleObject(Ogre::Renderable* rend, const Ogre::Pass* pass, const Ogre::AutoParamDataSource* source,
        const Ogre::LightList* light_list, bool suppress_render_state_changes) override;

private:
    enum RenderStage { STAGE_MAIN, STAGE_SHADOW, STAGE_COUNT };

    void MapSceneNode(Ogre::SceneNode* node);
    void MapMovable(Ogre::MovableObject* movable);
    size_t GetCategory(std::string const& name);

    Ogre::SceneManager* m_scene_mgr = nullptr;
    std::vector<std::string> m_category_names;                                //!< Index 0 = 'other'
    std::unordered_map<const Ogre::Renderable*, size_t> m_category_by_renderable;
    std::array<std::vector<size_t>, STAGE_COUNT> m_counts;                     //!< [stage][category]
};

/// @} // addtogroup Gfx

} // namespace RoR
