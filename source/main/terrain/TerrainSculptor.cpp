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
#include "GameContext.h"
#include "Terrain.h"
#include "TerrainGeometryManager.h"
#include "TerrainObjectManager.h"

#include <algorithm>
#include <cmath>

using namespace RoR;
using namespace Ogre;

static const float  RAISE_SPEED = 15.f;       //!< m/s at full strength
static const float  BLEND_SPEED = 10.f;       //!< Smooth/flatten: share of the difference applied per second at full strength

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

    int   size;
    float spacing, left, bottom;
};

struct TerrainSculptor::HeightCommand: public TerrainEditCommand
{
    HeightCommand(TerrainSculptor& sculptor, std::vector<PageEdit> page_edits, bool with_objects):
        owner(sculptor), pages(std::move(page_edits)), moved_objects(with_objects) {}

    void Undo() override { this->Apply(true); }
    void Redo() override { this->Apply(false); }

    void Apply(bool undo)
    {
        for (PageEdit const& edit : pages)
        {
            owner.WritePage(edit, undo ? edit.before : edit.after);
        }
        TerrainSculptor::LiftActorsAboveGround(pages, undo);
        if (moved_objects)
        {
            TerrainSculptor::MoveObjectsWithGround(pages, undo);
        }
    }

    TerrainSculptor&      owner;
    std::vector<PageEdit> pages;
    bool                  moved_objects;
};

void TerrainSculptor::Update(TerrainEditorInput const& input, float dt)
{
    if (input.pressed)
    {
        m_stroke_active = true;
        m_flatten_height = input.cursor.y;
    }

    if (!input.held)
    {
        this->EndStroke();
    }
    else if (m_stroke_active && input.cursor_valid)
    {
        this->ApplyBrush(input.cursor, input.shift, std::min(dt, 0.1f));
    }
}

float TerrainSculptor::GetRaiseSpeed() { return RAISE_SPEED; }

void TerrainSculptor::ApplyBrush(Vector3 const& center, bool invert, float dt)
{
    TerrainGeometryManager* geometry = App::GetGameContext()->GetTerrain()->getGeometryManager();
    Ogre::TerrainGroup* group = geometry->getTerrainGroup();

    TerrainSculptMode tool = mode;
    if (invert && tool == TerrainSculptMode::RAISE)
        tool = TerrainSculptMode::LOWER;
    else if (invert && tool == TerrainSculptMode::LOWER)
        tool = TerrainSculptMode::RAISE;

    std::vector<Change> changes;

    // First compute all new heights from the unchanged terrain, then write them (matters for smoothing)
    Ogre::TerrainGroup::TerrainIterator itor = group->getTerrainIterator();
    while (itor.hasMoreElements())
    {
        Ogre::Terrain* page = itor.getNext()->instance;
        if (!page || !page->isLoaded())
            continue;

        const PageGrid grid(page);
        const int x0 = std::max(0, static_cast<int>(std::ceil(grid.VertexX(center.x - m_brush.radius))));
        const int x1 = std::min(grid.size - 1, static_cast<int>(std::floor(grid.VertexX(center.x + m_brush.radius))));
        const int y0 = std::max(0, static_cast<int>(std::ceil(grid.VertexY(center.z + m_brush.radius))));
        const int y1 = std::min(grid.size - 1, static_cast<int>(std::floor(grid.VertexY(center.z - m_brush.radius))));

        for (int y = y0; y <= y1; y++)
        {
            for (int x = x0; x <= x1; x++)
            {
                const float wx = grid.WorldX(x);
                const float wz = grid.WorldZ(y);
                const float weight = m_brush.GetWeight(center, wx, wz);
                if (weight <= 0.f)
                    continue;

                const float height = page->getHeightAtPoint(x, y);
                float result = height;
                switch (tool)
                {
                case TerrainSculptMode::RAISE:
                    result = height + weight * m_brush.strength * RAISE_SPEED * dt;
                    break;
                case TerrainSculptMode::LOWER:
                    result = height - weight * m_brush.strength * RAISE_SPEED * dt;
                    break;
                case TerrainSculptMode::FLATTEN:
                    result = height + (m_flatten_height - height) * std::min(1.f, weight * m_brush.strength * BLEND_SPEED * dt);
                    break;
                case TerrainSculptMode::SMOOTH:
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
                    result = height + (sum / 9.f - height) * std::min(1.f, weight * m_brush.strength * BLEND_SPEED * dt);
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

    this->ApplyChanges(changes);
}

void TerrainSculptor::ApplyChanges(std::vector<Change> const& changes)
{
    if (changes.empty())
        return;

    m_ground_changed = m_unsaved_heights = true;
    for (Change const& change : changes)
    {
        const Ogre::Rect vertex(change.x, change.y, change.x + 1, change.y + 1);
        if (m_stroke_heights.find(change.page) == m_stroke_heights.end())
        {
            float const* data = change.page->getHeightData();
            const size_t count = static_cast<size_t>(change.page->getSize()) * change.page->getSize();
            m_stroke_heights[change.page].assign(data, data + count);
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
    App::GetGameContext()->GetTerrain()->getGeometryManager()->NotifyHeightsEdited();
}

void TerrainSculptor::EndStroke()
{
    if (!m_stroke_active)
        return;
    m_stroke_active = false;

    std::vector<PageEdit> edits;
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
        edits.push_back(std::move(edit));
    }
    m_stroke_rects.clear();
    m_stroke_heights.clear();

    if (edits.empty())
        return;

    LiftActorsAboveGround(edits, /*undone:*/false);
    if (move_objects)
    {
        MoveObjectsWithGround(edits, /*undone:*/false);
    }
    m_history.Push(std::make_unique<HeightCommand>(*this, std::move(edits), move_objects));
}

void TerrainSculptor::FlattenAlong(std::vector<Vector3> const& path, float half_width, float shoulder)
{
    this->EndStroke();
    if (path.size() < 2)
        return;

    Ogre::TerrainGroup* group = App::GetGameContext()->GetTerrain()->getGeometryManager()->getTerrainGroup();
    const float reach = half_width + shoulder;
    Ogre::Vector3 lowest = path[0], highest = path[0];
    for (Ogre::Vector3 const& point : path)
    {
        lowest.makeFloor(point);
        highest.makeCeil(point);
    }
    std::vector<Change> changes;
    Ogre::TerrainGroup::TerrainIterator itor = group->getTerrainIterator();
    while (itor.hasMoreElements())
    {
        Ogre::Terrain* page = itor.getNext()->instance;
        if (!page || !page->isLoaded())
            continue;

        const PageGrid grid(page);
        const int x0 = std::max(0, static_cast<int>(std::ceil(grid.VertexX(lowest.x - reach))));
        const int x1 = std::min(grid.size - 1, static_cast<int>(std::floor(grid.VertexX(highest.x + reach))));
        const int y0 = std::max(0, static_cast<int>(std::ceil(grid.VertexY(highest.z + reach))));
        const int y1 = std::min(grid.size - 1, static_cast<int>(std::floor(grid.VertexY(lowest.z - reach))));
        for (int y = y0; y <= y1; y++)
        {
            const float wz = grid.WorldZ(y);
            for (int x = x0; x <= x1; x++)
            {
                const float wx = grid.WorldX(x);
                float nearest = reach;
                float target = 0.f;
                for (size_t i = 1; i < path.size(); i++)
                {
                    const Ogre::Vector2 a(path[i - 1].x, path[i - 1].z);
                    const Ogre::Vector2 ab(path[i].x - a.x, path[i].z - a.y);
                    const float t = Ogre::Math::Clamp((Ogre::Vector2(wx, wz) - a).dotProduct(ab) / std::max(ab.squaredLength(), 0.01f), 0.f, 1.f);
                    const float distance = (a + ab * t - Ogre::Vector2(wx, wz)).length();
                    if (distance < nearest)
                    {
                        nearest = distance;
                        target = path[i - 1].y + (path[i].y - path[i - 1].y) * t;
                    }
                }
                if (nearest >= reach)
                    continue;

                const float weight = (nearest <= half_width) ? 1.f : (reach - nearest) / shoulder;
                const float height = page->getHeightAtPoint(x, y);
                const float result = std::max(0.f, height + (target - height) * weight);
                if (result != height)
                {
                    changes.push_back({page, x, y, result});
                }
            }
        }
    }

    m_stroke_active = true;
    this->ApplyChanges(changes);
    this->EndStroke();
}

void TerrainSculptor::WritePage(PageEdit const& edit, std::vector<float> const& heights)
{
    size_t i = 0;
    for (int y = edit.rect.top; y < edit.rect.bottom; y++)
    {
        for (int x = edit.rect.left; x < edit.rect.right; x++)
        {
            edit.page->setHeightAtPoint(x, y, heights[i++]);
        }
    }
    m_ground_changed = m_unsaved_heights = true;
    edit.page->update();
    App::GetGameContext()->GetTerrain()->getGeometryManager()->NotifyHeightsEdited();
}

void TerrainSculptor::LiftActorsAboveGround(std::vector<PageEdit> const& edits, bool undone)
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
            for (PageEdit const& edit : edits)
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

void TerrainSculptor::MoveObjectsWithGround(std::vector<PageEdit> const& edits, bool undone)
{
    TerrainObjectManager* objects = App::GetGameContext()->GetTerrain()->getObjectManager();
    for (TerrainEditorObjectPtr& object : objects->GetEditorObjects())
    {
        if (object->tobj_cache_id < 0 || !object->static_object_node)
            continue;

        const Ogre::Vector3 pos = object->getPosition();
        for (PageEdit const& edit : edits)
        {
            const PageGrid grid(edit.page);
            const float vx = grid.VertexX(pos.x);
            const float vy = grid.VertexY(pos.z);
            if (!grid.Contains(vx, vy))
                continue;

            // Bilinear sample of the height change, which is zero outside the edited rectangle
            auto change_at = [&edit, undone](int x, int y)
            {
                if (x < edit.rect.left || x >= edit.rect.right || y < edit.rect.top || y >= edit.rect.bottom)
                    return 0.f;
                const size_t i = static_cast<size_t>((y - edit.rect.top) * (edit.rect.right - edit.rect.left) + (x - edit.rect.left));
                return undone ? edit.before[i] - edit.after[i] : edit.after[i] - edit.before[i];
            };
            const int x0 = static_cast<int>(vx);
            const int y0 = static_cast<int>(vy);
            const float fx = vx - x0;
            const float fy = vy - y0;
            const float change = (change_at(x0, y0) * (1.f - fx) + change_at(x0 + 1, y0) * fx) * (1.f - fy)
                + (change_at(x0, y0 + 1) * (1.f - fx) + change_at(x0 + 1, y0 + 1) * fx) * fy;
            if (std::abs(change) > 0.01f)
            {
                object->setPosition(pos + Ogre::Vector3(0.f, change, 0.f));
                break;
            }
        }
    }
}
