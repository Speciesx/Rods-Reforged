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

#include "DrawCallBreakdown.h"

using namespace Ogre;
using namespace RoR;

namespace {

struct CategoryVisitor : public Renderable::Visitor
{
    std::unordered_map<const Renderable*, size_t>& category_by_renderable;
    size_t category;

    CategoryVisitor(std::unordered_map<const Renderable*, size_t>& map, size_t cat):
        category_by_renderable(map), category(cat)
    {}

    void visit(Renderable* rend, ushort lod_index, bool is_debug, Any* p_any) override
    {
        category_by_renderable[rend] = category;
    }
};

} // namespace

void DrawCallBreakdown::Enable(SceneManager* scene_mgr)
{
    if (m_scene_mgr != nullptr)
    {
        return;
    }
    m_scene_mgr = scene_mgr;
    m_scene_mgr->addRenderObjectListener(this);
    this->Reset();
}

void DrawCallBreakdown::Disable()
{
    if (m_scene_mgr == nullptr)
    {
        return;
    }
    m_scene_mgr->removeRenderObjectListener(this);
    m_scene_mgr = nullptr;
    m_category_by_renderable.clear();
}

void DrawCallBreakdown::Reset()
{
    m_category_names.clear();
    m_category_by_renderable.clear();
    this->GetCategory("other");
    if (m_scene_mgr != nullptr)
    {
        this->MapSceneNode(m_scene_mgr->getRootSceneNode());
    }
    for (std::vector<size_t>& counts : m_counts)
    {
        counts.assign(m_category_names.size(), 0);
    }
}

size_t DrawCallBreakdown::GetCategory(std::string const& name)
{
    for (size_t i = 0; i < m_category_names.size(); i++)
    {
        if (m_category_names[i] == name)
        {
            return i;
        }
    }
    m_category_names.push_back(name);
    return m_category_names.size() - 1;
}

void DrawCallBreakdown::MapSceneNode(SceneNode* node)
{
    for (MovableObject* movable : node->getAttachedObjects())
    {
        this->MapMovable(movable);
    }
    for (Node* child : node->getChildren())
    {
        this->MapSceneNode(static_cast<SceneNode*>(child)); // children of scene nodes are scene nodes
    }
}

void DrawCallBreakdown::MapMovable(MovableObject* movable)
{
    std::string name = movable->getMovableType();
    if (name == EntityFactory::FACTORY_TYPE_NAME)
    {
        Entity* entity = static_cast<Entity*>(movable);
        if (entity->getMesh()->hasManualLodLevel())
        {
            // Lower manual LOD levels are separate entities that are not attached to the scene graph
            name += " (manual LOD)";
            const size_t category = this->GetCategory(name);
            for (size_t i = 0; i < entity->getNumManualLodLevels(); i++)
            {
                CategoryVisitor lod_visitor(m_category_by_renderable, category);
                entity->getManualLodLevel(i)->visitRenderables(&lod_visitor);
            }
        }
    }
    CategoryVisitor visitor(m_category_by_renderable, this->GetCategory(name));
    movable->visitRenderables(&visitor);
}

void DrawCallBreakdown::notifyRenderSingleObject(Renderable* rend, const Pass* pass, const AutoParamDataSource* source,
    const LightList* light_list, bool suppress_render_state_changes)
{
    const RenderStage stage = (m_scene_mgr->_getCurrentRenderStage() == SceneManager::IRS_RENDER_TO_TEXTURE)
        ? STAGE_SHADOW : STAGE_MAIN;
    auto found = m_category_by_renderable.find(rend);
    const size_t category = (found != m_category_by_renderable.end()) ? found->second : 0;
    m_counts[stage][category]++;
}

std::string DrawCallBreakdown::GetCounts() const
{
    const char* stage_names[STAGE_COUNT] = { "main", "shadow" };
    std::string result;
    for (size_t stage = 0; stage < STAGE_COUNT; stage++)
    {
        for (size_t i = 0; i < m_counts[stage].size(); i++)
        {
            if (m_counts[stage][i] > 0)
            {
                if (!result.empty())
                {
                    result += ";";
                }
                result += std::string(stage_names[stage]) + ":" + m_category_names[i] + "=" + std::to_string(m_counts[stage][i]);
            }
        }
    }
    return result;
}
