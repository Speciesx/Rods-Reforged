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

#include "TerrainSculptor.h"

#include "Actor.h"
#include "ActorManager.h"
#include "CameraManager.h"
#include "GameContext.h"
#include "InputEngine.h"
#include "OgreImGui.h"
#include "Terrain.h"
#include "TerrainEditor.h"
#include "TerrainGeometryManager.h"
#include "TerrainObjectManager.h"

#include <algorithm>
#include <cmath>

using namespace RoR;
using namespace Ogre;

const float TerrainSculptor::RADIUS_MIN = 2.f;
const float TerrainSculptor::RADIUS_MAX = 200.f;

static const float  RAISE_SPEED = 15.f;       //!< m/s at full strength
static const float  BLEND_SPEED = 10.f;       //!< Smooth/flatten: share of the difference applied per second at full strength
static const size_t UNDO_STEPS_MAX = 64;

/// Position of a page's vertex grid in the world (`Ogre::Terrain::ALIGN_X_Z`: rows run towards -Z)
struct PageGrid
{
    explicit PageGrid(Ogre::Terrain* page):
        size(page->getSize()),
        spacing(page->getWorldSize() / (page->getSize() - 1)),
        left(page->getPosition().x - page->getWorldSize() * 0.5f),
        bottom(page->getPosition().z + page->getWorldSize() * 0.5f)
    {}

    float WorldX(int i) const { return left + i * spacing; }
    float WorldZ(int j) const { return bottom - j * spacing; }
    float VertexX(float world_x) const { return (world_x - left) / spacing; }
    float VertexY(float world_z) const { return (bottom - world_z) / spacing; }
    bool  Contains(float vx, float vy) const { return vx >= 0.f && vy >= 0.f && vx <= size - 1 && vy <= size - 1; }

    /// Bilinear sample of a copy of the page's heights
    float Sample(float const* heights, float vx, float vy) const
    {
        const int x0 = std::min(static_cast<int>(vx), size - 2);
        const int y0 = std::min(static_cast<int>(vy), size - 2);
        const float fx = vx - x0;
        const float fy = vy - y0;
        const float bottom_row = heights[y0 * size + x0] * (1.f - fx) + heights[y0 * size + x0 + 1] * fx;
        const float top_row = heights[(y0 + 1) * size + x0] * (1.f - fx) + heights[(y0 + 1) * size + x0 + 1] * fx;
        return bottom_row * (1.f - fy) + top_row * fy;
    }

    int   size;
    float spacing, left, bottom;
};

static float LatticeValue(int x, int z)
{
    uint32_t h = static_cast<uint32_t>(x) * 73856093u ^ static_cast<uint32_t>(z) * 19349663u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return (h & 0xFFFF) / 65535.f;
}

static float ValueNoise(float x, float z)
{
    const int x0 = static_cast<int>(std::floor(x));
    const int z0 = static_cast<int>(std::floor(z));
    const float fx = x - x0;
    const float fz = z - z0;
    const float a = LatticeValue(x0, z0) * (1.f - fx) + LatticeValue(x0 + 1, z0) * fx;
    const float b = LatticeValue(x0, z0 + 1) * (1.f - fx) + LatticeValue(x0 + 1, z0 + 1) * fx;
    return a * (1.f - fz) + b * fz;
}

/// How strongly the brush acts at the given offset from its center, 0 - 1
static float BrushWeight(TerrainBrush const& brush, float dx, float dz, float world_x, float world_z)
{
    const float distance = (brush.shape == TerrainBrushShape::SQUARE)
        ? std::max(std::abs(dx), std::abs(dz)) / brush.radius
        : std::sqrt(dx * dx + dz * dz) / brush.radius;
    if (distance >= 1.f)
        return 0.f;

    float weight = 1.f;
    const float inner = 1.f - brush.softness;
    if (distance > inner)
    {
        const float t = (1.f - distance) / (1.f - inner);
        weight = t * t * (3.f - 2.f * t);
    }

    if (brush.shape == TerrainBrushShape::NOISE)
    {
        const float cell = std::max(brush.radius * 0.25f, 1.f);
        weight *= ValueNoise(world_x / cell, world_z / cell);
    }
    return weight;
}

void TerrainSculptor::Update(float dt)
{
    TerrainGeometryManager* geometry = App::GetGameContext()->GetTerrain()->getGeometryManager();
    ImGuiIO& io = ImGui::GetIO();

    m_cursor_valid = false;
    if (!io.WantCaptureMouse && !App::GetInputEngine()->getMouseState().buttonDown(OIS::MB_Right))
    {
        const ImVec2 mouse = io.MousePos / io.DisplaySize;
        const Ogre::Ray ray = App::GetCameraManager()->GetCamera()->getCameraToViewportRay(mouse.x, mouse.y);
        const Ogre::TerrainGroup::RayResult result = geometry->getTerrainGroup()->rayIntersects(ray);
        if (result.hit)
        {
            m_cursor = result.position;
            m_cursor_valid = true;
        }
    }

    // A stroke must begin over the terrain, not on a window
    const bool mouse_down = ImGui::IsMouseDown(0);
    if (mouse_down && !m_mouse_was_down && m_cursor_valid)
    {
        m_stroke_active = true;
        m_flatten_height = m_cursor.y;
    }
    m_mouse_was_down = mouse_down;

    if (!mouse_down)
    {
        this->EndStroke();
    }
    else if (m_stroke_active && m_cursor_valid)
    {
        const bool invert = App::GetInputEngine()->isKeyDown(OIS::KC_LSHIFT) || App::GetInputEngine()->isKeyDown(OIS::KC_RSHIFT);
        this->ApplyBrush(m_cursor, invert, std::min(dt, 0.1f));
    }
}

void TerrainSculptor::ApplyBrush(Vector3 const& center, bool invert, float dt)
{
    TerrainGeometryManager* geometry = App::GetGameContext()->GetTerrain()->getGeometryManager();
    Ogre::TerrainGroup* group = geometry->getTerrainGroup();

    TerrainBrushTool tool = brush.tool;
    if (invert && tool == TerrainBrushTool::RAISE)
        tool = TerrainBrushTool::LOWER;
    else if (invert && tool == TerrainBrushTool::LOWER)
        tool = TerrainBrushTool::RAISE;

    struct Change { Ogre::Terrain* page; int x, y; float height; };
    std::vector<Change> changes;

    // First compute all new heights from the unchanged terrain, then write them (matters for smoothing)
    Ogre::TerrainGroup::TerrainIterator itor = group->getTerrainIterator();
    while (itor.hasMoreElements())
    {
        Ogre::Terrain* page = itor.getNext()->instance;
        if (!page || !page->isLoaded())
            continue;

        const PageGrid grid(page);
        const int x0 = std::max(0, static_cast<int>(std::ceil(grid.VertexX(center.x - brush.radius))));
        const int x1 = std::min(grid.size - 1, static_cast<int>(std::floor(grid.VertexX(center.x + brush.radius))));
        const int y0 = std::max(0, static_cast<int>(std::ceil(grid.VertexY(center.z + brush.radius))));
        const int y1 = std::min(grid.size - 1, static_cast<int>(std::floor(grid.VertexY(center.z - brush.radius))));

        for (int y = y0; y <= y1; y++)
        {
            for (int x = x0; x <= x1; x++)
            {
                const float wx = grid.WorldX(x);
                const float wz = grid.WorldZ(y);
                const float weight = BrushWeight(brush, wx - center.x, wz - center.z, wx, wz);
                if (weight <= 0.f)
                    continue;

                const float height = page->getHeightAtPoint(x, y);
                float result = height;
                switch (tool)
                {
                case TerrainBrushTool::RAISE:
                    result = height + weight * brush.strength * RAISE_SPEED * dt;
                    break;
                case TerrainBrushTool::LOWER:
                    result = height - weight * brush.strength * RAISE_SPEED * dt;
                    break;
                case TerrainBrushTool::FLATTEN:
                    result = height + (m_flatten_height - height) * std::min(1.f, weight * brush.strength * BLEND_SPEED * dt);
                    break;
                case TerrainBrushTool::SMOOTH:
                {
                    float sum = 0.f;
                    for (int dy = -1; dy <= 1; dy++)
                    {
                        for (int dx = -1; dx <= 1; dx++)
                        {
                            const int nx = x + dx;
                            const int ny = y + dy;
                            sum += grid.Contains(nx, ny) ? page->getHeightAtPoint(nx, ny)
                                : group->getHeightAtWorldPosition(grid.WorldX(nx), 0.f, grid.WorldZ(ny));
                        }
                    }
                    result = height + (sum / 9.f - height) * std::min(1.f, weight * brush.strength * BLEND_SPEED * dt);
                    break;
                }
                }

                result = std::max(0.f, result); // Heightmaps can't store negative values
                if (result != height)
                {
                    changes.push_back({page, x, y, result});
                }
            }
        }
    }

    if (changes.empty())
        return;

    for (Change const& change : changes)
    {
        const Ogre::Rect vertex(change.x, change.y, change.x + 1, change.y + 1);
        if (m_stroke_heights.find(change.page) == m_stroke_heights.end())
        {
            float const* data = change.page->getHeightData();
            const size_t count = static_cast<size_t>(change.page->getSize()) * change.page->getSize();
            m_stroke_heights[change.page].assign(data, data + count);
            m_saved_heights.insert(std::make_pair(change.page, m_stroke_heights[change.page])); // Keeps an existing copy
            m_stroke_rects[change.page] = vertex;
        }
        else
        {
            m_stroke_rects[change.page].merge(vertex);
        }
        change.page->setHeightAtPoint(change.x, change.y, change.height);
    }

    for (auto& pair : m_stroke_rects)
    {
        pair.first->updateGeometry();
    }
    geometry->NotifyHeightsEdited();
}

void TerrainSculptor::EndStroke()
{
    if (!m_stroke_active)
        return;
    m_stroke_active = false;

    Stroke stroke;
    for (auto& pair : m_stroke_rects)
    {
        PageEdit edit;
        edit.page = pair.first;
        edit.rect = pair.second;
        const int size = edit.page->getSize();
        std::vector<float> const& original = m_stroke_heights[edit.page];
        float const* current = edit.page->getHeightData();
        for (int y = edit.rect.top; y < edit.rect.bottom; y++)
        {
            edit.before.insert(edit.before.end(), &original[y * size + edit.rect.left], &original[y * size] + edit.rect.right);
            edit.after.insert(edit.after.end(), current + y * size + edit.rect.left, current + y * size + edit.rect.right);
        }
        edit.page->update(); // Normals, light map and composite map
        stroke.pages.push_back(std::move(edit));
    }
    m_stroke_rects.clear();
    m_stroke_heights.clear();

    if (stroke.pages.empty())
        return;

    this->LiftActorsAboveGround(stroke, /*undone:*/false);

    stroke.id = m_next_id++;
    m_redo.clear();
    m_undo.push_back(std::move(stroke));
    if (m_undo.size() > UNDO_STEPS_MAX)
    {
        m_base_id = m_undo.front().id;
        m_undo.erase(m_undo.begin());
    }
}

void TerrainSculptor::WritePage(PageEdit const& edit, std::vector<float> const& heights)
{
    // Keep what's on disk, also when the change comes from undo/redo after saving
    float const* data = edit.page->getHeightData();
    const size_t count = static_cast<size_t>(edit.page->getSize()) * edit.page->getSize();
    m_saved_heights.insert(std::make_pair(edit.page, std::vector<float>(data, data + count))); // Keeps an existing copy

    size_t i = 0;
    for (int y = edit.rect.top; y < edit.rect.bottom; y++)
    {
        for (int x = edit.rect.left; x < edit.rect.right; x++)
        {
            edit.page->setHeightAtPoint(x, y, heights[i++]);
        }
    }
    edit.page->update();
    App::GetGameContext()->GetTerrain()->getGeometryManager()->NotifyHeightsEdited();
}

void TerrainSculptor::Undo()
{
    this->EndStroke();
    if (m_undo.empty())
        return;

    for (PageEdit const& edit : m_undo.back().pages)
    {
        this->WritePage(edit, edit.before);
    }
    this->LiftActorsAboveGround(m_undo.back(), /*undone:*/true);
    m_redo.push_back(std::move(m_undo.back()));
    m_undo.pop_back();
}

void TerrainSculptor::Redo()
{
    this->EndStroke();
    if (m_redo.empty())
        return;

    for (PageEdit const& edit : m_redo.back().pages)
    {
        this->WritePage(edit, edit.after);
    }
    this->LiftActorsAboveGround(m_redo.back(), /*undone:*/false);
    m_undo.push_back(std::move(m_redo.back()));
    m_redo.pop_back();
}

void TerrainSculptor::RevertToSaved()
{
    this->EndStroke();

    Stroke revert; // Not an undo step, only tells which ground moved
    for (auto& pair : m_saved_heights)
    {
        PageEdit edit;
        edit.page = pair.first;
        const int size = edit.page->getSize();
        edit.rect = Ogre::Rect(0, 0, size, size);
        float const* current = edit.page->getHeightData();
        edit.before.assign(current, current + static_cast<size_t>(size) * size);
        edit.after = pair.second;
        this->WritePage(edit, edit.after);
        revert.pages.push_back(std::move(edit));
    }
    this->LiftActorsAboveGround(revert, /*undone:*/false);

    m_undo.clear();
    m_redo.clear();
    m_base_id = m_saved_id;
    m_saved_heights.clear();
}

void TerrainSculptor::MarkSaved()
{
    m_saved_id = this->GetStateId();
    m_saved_heights.clear();
}

void TerrainSculptor::LiftActorsAboveGround(Stroke const& stroke, bool undone)
{
    ActorManager* actor_manager = App::GetGameContext()->GetActorManager();
    actor_manager->SyncWithSimThread();

    for (ActorPtr& actor : actor_manager->GetActors())
    {
        float lift = 0.f;
        for (int i = 0; i < actor->ar_num_nodes; i++)
        {
            if (actor->ar_nodes[i].nd_no_ground_contact)
                continue;

            const Ogre::Vector3 pos = actor->ar_nodes[i].AbsPosition;
            for (PageEdit const& edit : stroke.pages)
            {
                const PageGrid grid(edit.page);
                const int x = static_cast<int>(std::floor(grid.VertexX(pos.x) + 0.5f));
                const int y = static_cast<int>(std::floor(grid.VertexY(pos.z) + 0.5f));
                if (x < edit.rect.left || x >= edit.rect.right || y < edit.rect.top || y >= edit.rect.bottom)
                    continue;

                const size_t index = static_cast<size_t>((y - edit.rect.top) * (edit.rect.right - edit.rect.left) + (x - edit.rect.left));
                const float old_height = undone ? edit.after[index] : edit.before[index];
                const float new_height = undone ? edit.before[index] : edit.after[index];
                if (new_height > old_height)
                {
                    const float ground = App::GetGameContext()->GetTerrain()->getHeightAt(pos.x, pos.z);
                    lift = std::max(lift, ground - pos.y);
                }
            }
        }

        if (lift > 0.05f)
        {
            actor->resetPosition(actor->ar_nodes[0].AbsPosition + Ogre::Vector3(0.f, lift + 0.05f, 0.f), /*setInitPosition:*/false);
        }
    }
}

void TerrainSculptor::MoveObjectsWithGround()
{
    TerrainObjectManager* objects = App::GetGameContext()->GetTerrain()->getObjectManager();
    for (TerrainEditorObjectPtr& object : objects->GetEditorObjects())
    {
        if (object->tobj_cache_id < 0)
            continue;

        const Ogre::Vector3 pos = object->getPosition();
        for (auto& pair : m_saved_heights)
        {
            const PageGrid grid(pair.first);
            const float vx = grid.VertexX(pos.x);
            const float vy = grid.VertexY(pos.z);
            if (!grid.Contains(vx, vy))
                continue;

            const float change = grid.Sample(pair.first->getHeightData(), vx, vy) - grid.Sample(pair.second.data(), vx, vy);
            if (std::abs(change) > 0.01f)
            {
                object->setPosition(pos + Ogre::Vector3(0.f, change, 0.f));
            }
            break;
        }
    }
}

bool TerrainSculptor::GetCursor(Vector3& out_position) const
{
    out_position = m_cursor;
    return m_cursor_valid;
}
