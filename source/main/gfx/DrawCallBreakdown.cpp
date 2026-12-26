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
    m_scene_mgr->addListener(this);
    m_scene_mgr->addRenderQueueListener(this);
    this->Reset();
}

void DrawCallBreakdown::Disable()
{
    if (m_scene_mgr == nullptr)
    {
        return;
    }
    m_scene_mgr->removeRenderObjectListener(this);
    m_scene_mgr->removeListener(this);
    m_scene_mgr->removeRenderQueueListener(this);
    m_measured = nullptr;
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
    m_measured = nullptr;
    m_find_microseconds.fill(0.0);
    for (std::vector<Counts>& counts : m_counts)
    {
        counts.assign(m_category_names.size(), Counts());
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
    if (name == MOT_ENTITY)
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
    auto found = m_category_by_renderable.find(rend);
    const size_t category = (found != m_category_by_renderable.end()) ? found->second : 0;
    Counts& counts = m_counts[this->GetStage()][category];
    RenderOperation operation;
    rend->getRenderOperation(operation);
    const size_t num_vertices = operation.useIndexes ? operation.indexData->indexCount : operation.vertexData->vertexCount;
    counts.triangles += (operation.operationType == RenderOperation::OT_TRIANGLE_LIST ? num_vertices / 3 : num_vertices) * operation.numberOfInstances;
    counts.draw_calls++;
    this->MeasureUntilNow(&counts.microseconds);
}

DrawCallBreakdown::RenderStage DrawCallBreakdown::GetStage() const
{
    if (m_scene_mgr->_getCurrentRenderStage() == SceneManager::IRS_RENDER_TO_TEXTURE)
    {
        return STAGE_SHADOW;
    }
    const Viewport* viewport = m_scene_mgr->getCurrentViewport();
    return (viewport != nullptr && !viewport->getTarget()->isPrimary()) ? STAGE_TEXTURE : STAGE_MAIN;
}

void DrawCallBreakdown::MeasureUntilNow(double* next)
{
    const auto now = std::chrono::steady_clock::now();
    if (m_measured != nullptr)
    {
        *m_measured += std::chrono::duration<double, std::micro>(now - m_measured_since).count();
    }
    m_measured = next;
    m_measured_since = now;
}

void DrawCallBreakdown::preFindVisibleObjects(SceneManager* source, SceneManager::IlluminationRenderStage irs, Viewport* viewport)
{
    this->MeasureUntilNow(&m_find_microseconds[this->GetStage()]);
}

void DrawCallBreakdown::postFindVisibleObjects(SceneManager* source, SceneManager::IlluminationRenderStage irs, Viewport* viewport)
{
    this->MeasureUntilNow(nullptr);
}

void DrawCallBreakdown::postRenderQueues()
{
    this->MeasureUntilNow(nullptr);
}

std::string DrawCallBreakdown::GetCounts() const
{
    const char* stage_names[STAGE_COUNT] = { "main", "texture", "shadow" };
    std::string draw_calls, triangles, times;
    for (size_t stage = 0; stage < STAGE_COUNT; stage++)
    {
        for (size_t i = 0; i < m_counts[stage].size(); i++)
        {
            Counts const& counts = m_counts[stage][i];
            if (counts.draw_calls > 0)
            {
                const std::string name = std::string(stage_names[stage]) + ":" + m_category_names[i];
                draw_calls += (draw_calls.empty() ? "" : ";") + name + "=" + std::to_string(counts.draw_calls);
                triangles += ";" + name + " triangles=" + std::to_string(counts.triangles);
                times += ";" + name + " us=" + std::to_string(static_cast<size_t>(counts.microseconds));
            }
        }
        times += std::string(";") + stage_names[stage] + ":(find visible) us=" + std::to_string(static_cast<size_t>(m_find_microseconds[stage]));
    }
    return draw_calls + triangles + times;
}
