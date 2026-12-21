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

#include "TerrainPainter.h"

#include "Application.h"
#include "GameContext.h"
#include "Terrain.h"
#include "TerrainGeometryManager.h"
#include "Terrn2FileFormat.h"

#include <Terrain/OgreTerrainLayerBlendMap.h>

#include <algorithm>

using namespace RoR;

static const float PAINT_SPEED = 6.f; //!< Share of the remaining coverage applied per second at full strength

static size_t GetMapPixels(Ogre::Terrain* page)
{
    return static_cast<size_t>(page->getLayerBlendMapSize()) * page->getLayerBlendMapSize();
}

struct TerrainPainter::PaintCommand: public TerrainEditCommand
{
    PaintCommand(TerrainPainter& painter, std::vector<MapEdit> map_edits):
        owner(painter), maps(std::move(map_edits)) {}

    void Undo() override
    {
        for (MapEdit const& edit : maps) { owner.WriteMap(edit.key, edit.before); }
    }
    void Redo() override
    {
        for (MapEdit const& edit : maps) { owner.WriteMap(edit.key, edit.after); }
    }

    TerrainPainter&      owner;
    std::vector<MapEdit> maps;
};

std::vector<std::string> TerrainPainter::GetLayerNames() const
{
    std::vector<std::string> names;
    TerrainPtr terrain = App::GetGameContext()->GetTerrain();
    if (!terrain->GetDef()->custom_material_name.empty())
        return names;

    Ogre::TerrainGroup::TerrainIterator itor = terrain->getGeometryManager()->getTerrainGroup()->getTerrainIterator();
    if (itor.hasMoreElements())
    {
        Ogre::Terrain* page = itor.getNext()->instance;
        for (int i = 0; page && i < page->getLayerCount(); i++)
        {
            names.push_back(page->getLayerTextureName(static_cast<Ogre::uint8>(i), 0));
        }
    }
    return names;
}

namespace
{
struct BlendMapAxes
{
    bool x_flipped = false; //!< Columns run towards -X
    bool z_flipped = false; //!< Rows run towards -Z
};
} // anonymous namespace

/// OGRE converts a world position to blend map coordinates; compare two nearby points to learn the direction
static BlendMapAxes GetBlendMapAxes(Ogre::Terrain* page, Ogre::Vector3 const& position)
{
    BlendMapAxes axes;
    Ogre::TerrainLayerBlendMap* map = page->getLayerBlendMap(1);
    const float step = page->getWorldSize() / 8.f;
    Ogre::Real ax, ay, bx, by;
    map->convertWorldToUVSpace(Ogre::Vector3(position.x - step, 0.f, position.z - step), &ax, &ay);
    map->convertWorldToUVSpace(Ogre::Vector3(position.x + step, 0.f, position.z + step), &bx, &by);
    axes.x_flipped = bx < ax;
    axes.z_flipped = by < ay;
    return axes;
}

void TerrainPainter::Update(TerrainEditorInput const& input, float dt)
{
    if (input.pressed && picking)
    {
        this->PickLayer(input.cursor);
        picking = false;
        return;
    }
    if (input.pressed)
    {
        m_stroke_active = true;
    }

    if (!input.held)
    {
        this->EndStroke();
    }
    else if (m_stroke_active && input.cursor_valid)
    {
        this->ApplyBrush(input.cursor, erase != input.shift, std::min(dt, 0.1f));
    }
}

void TerrainPainter::ApplyBrush(Ogre::Vector3 const& center, bool invert, float dt)
{
    Ogre::TerrainGroup* group = App::GetGameContext()->GetTerrain()->getGeometryManager()->getTerrainGroup();
    Ogre::TerrainGroup::TerrainIterator itor = group->getTerrainIterator();
    while (itor.hasMoreElements())
    {
        Ogre::Terrain* page = itor.getNext()->instance;
        if (!page || !page->isLoaded())
            continue;

        const float half = page->getWorldSize() * 0.5f;
        const Ogre::Vector3 origin = page->getPosition();
        if (std::abs(center.x - origin.x) > half + m_brush.radius || std::abs(center.z - origin.z) > half + m_brush.radius)
            continue;

        const int layers = page->getLayerCount();
        const int size = page->getLayerBlendMapSize();
        if (layer >= layers || layers < 2)
            continue;

        // Which way the image runs is up to OGRE: ask it, instead of assuming (column 0 = west, row 0 = north)
        const float texel = page->getWorldSize() / size;
        const BlendMapAxes axes = GetBlendMapAxes(page, center);
        const float left = axes.x_flipped ? origin.x + half : origin.x - half;
        const float top = axes.z_flipped ? origin.z + half : origin.z - half;
        const float x_sign = axes.x_flipped ? -1.f : 1.f;
        const float z_sign = axes.z_flipped ? -1.f : 1.f;
        auto to_column = [&](float world_x) { return static_cast<int>((world_x - left) * x_sign / texel); };
        auto to_row = [&](float world_z) { return static_cast<int>((world_z - top) * z_sign / texel); };
        const int x0 = std::max(0, std::min(to_column(center.x - m_brush.radius), to_column(center.x + m_brush.radius)));
        const int x1 = std::min(size - 1, std::max(to_column(center.x - m_brush.radius), to_column(center.x + m_brush.radius)));
        const int y0 = std::max(0, std::min(to_row(center.z - m_brush.radius), to_row(center.z + m_brush.radius)));
        const int y1 = std::min(size - 1, std::max(to_row(center.z - m_brush.radius), to_row(center.z + m_brush.radius)));
        if (x0 > x1 || y0 > y1)
            continue;

        // Layer N covers everything below it: show it by adding to N and removing from those above
        const int first = std::max(1, layer);
        for (int i = first; i < layers; i++)
        {
            const bool is_target = (i == layer);
            if (invert && !is_target)
                continue;

            Ogre::TerrainLayerBlendMap* map = page->getLayerBlendMap(static_cast<Ogre::uint8>(i));
            float* values = map->getBlendPointer();
            const MapKey key(page, i);
            if (m_stroke_maps.find(key) == m_stroke_maps.end())
            {
                m_stroke_maps[key].assign(values, values + GetMapPixels(page));
            }

            const float goal = (is_target && !invert) ? 1.f : 0.f;
            const float rate = is_target ? 1.f : 2.f; // Layers above must give way quickly, or they keep covering the painted one
            for (int y = y0; y <= y1; y++)
            {
                for (int x = x0; x <= x1; x++)
                {
                    const float weight = m_brush.GetWeight(center, left + x_sign * (x + 0.5f) * texel, top + z_sign * (y + 0.5f) * texel);
                    float& value = values[static_cast<size_t>(y) * size + x];
                    value += (goal - value) * std::min(1.f, weight * m_brush.strength * PAINT_SPEED * rate * dt);
                }
            }
            map->dirtyRect(Ogre::Rect(x0, y0, x1 + 1, y1 + 1));
            map->update();
        }
    }
}

void TerrainPainter::EndStroke()
{
    if (!m_stroke_active)
        return;
    m_stroke_active = false;

    std::vector<MapEdit> edits;
    for (auto& pair : m_stroke_maps)
    {
        float const* values = pair.first.first->getLayerBlendMap(static_cast<Ogre::uint8>(pair.first.second))->getBlendPointer();
        MapEdit edit;
        edit.key = pair.first;
        edit.after.assign(values, values + GetMapPixels(pair.first.first));
        if (edit.after == pair.second)
            continue;
        edit.before = std::move(pair.second);
        m_unsaved.insert(edit.key);
        edits.push_back(std::move(edit));
    }
    m_stroke_maps.clear();

    if (!edits.empty())
    {
        m_history.Push(std::make_unique<PaintCommand>(*this, std::move(edits)));
    }
}

void TerrainPainter::WriteMap(MapKey const& key, std::vector<float> const& values)
{
    Ogre::TerrainLayerBlendMap* map = key.first->getLayerBlendMap(static_cast<Ogre::uint8>(key.second));
    std::copy(values.begin(), values.end(), map->getBlendPointer());
    map->dirty();
    map->update();
    m_unsaved.insert(key);
}

void TerrainPainter::PickLayer(Ogre::Vector3 const& position)
{
    Ogre::TerrainGroup* group = App::GetGameContext()->GetTerrain()->getGeometryManager()->getTerrainGroup();
    Ogre::TerrainGroup::TerrainIterator itor = group->getTerrainIterator();
    while (itor.hasMoreElements())
    {
        Ogre::Terrain* page = itor.getNext()->instance;
        if (!page || !page->isLoaded())
            continue;

        const float half = page->getWorldSize() * 0.5f;
        const BlendMapAxes axes = GetBlendMapAxes(page, position);
        float u = (position.x - page->getPosition().x + half) / page->getWorldSize();
        float v = (position.z - page->getPosition().z + half) / page->getWorldSize();
        if (axes.x_flipped) { u = 1.f - u; }
        if (axes.z_flipped) { v = 1.f - v; }
        if (u < 0.f || v < 0.f || u >= 1.f || v >= 1.f)
            continue;

        const int size = page->getLayerBlendMapSize();
        layer = 0;
        for (int i = page->getLayerCount() - 1; i > 0; i--)
        {
            if (page->getLayerBlendMap(static_cast<Ogre::uint8>(i))->getBlendValue(
                    static_cast<Ogre::uint32>(u * size), static_cast<Ogre::uint32>(v * size)) > 0.5f)
            {
                layer = i;
                break;
            }
        }
        return;
    }
}
