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
#include "Console.h"
#include "GameContext.h"
#include "Language.h"
#include "Terrain.h"
#include "TerrainGeometryManager.h"
#include "TerrainPbrMaterial.h"
#include "Terrn2FileFormat.h"

#include <Terrain/OgreTerrainLayerBlendMap.h>

#include <algorithm>
#include <cmath>

using namespace RoR;

static const float PAINT_SPEED = 12.f; //!< Share of the remaining coverage applied per second at full strength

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
        owner.WriteMaps(maps, &MapEdit::before);
    }
    void Redo() override
    {
        owner.WriteMaps(maps, &MapEdit::after);
    }

    TerrainPainter&      owner;
    std::vector<MapEdit> maps;
};

struct TerrainPainter::GroundCommand: public TerrainEditCommand
{
    GroundCommand(TerrainPainter& painter, OTCLayer const& layer): owner(painter), ground(layer) {}

    void Undo() override { owner.RemoveLastGround(); } // Added after it, so all others are gone by then
    void Redo() override { owner.InsertGround(ground); }

    TerrainPainter& owner;
    OTCLayer        ground;
};

OTCLayer GameGround::GetLayer() const
{
    OTCLayer layer;
    layer.world_size = size;
    layer.diffusespecular_filename = fmt::format("pbr_{}.dds", name);
    layer.normalheight_filename = fmt::format("pbr_{}_n.dds", name);
    layer.orm_filename = fmt::format("pbr_{}_orm.dds", name);
    return layer;
}

std::vector<GameGround> const& RoR::GetGameGrounds()
{
    static const std::vector<GameGround> GROUNDS = { { "grass", 4.f }, { "sand", 4.f }, { "rock", 4.f }, { "dirt", 4.f }, { "drygrass", 4.f },
        { "forest", 6.f }, { "gravel", 6.f }, { "snow", 4.f }, { "mud", 4.f }, { "ice", 6.f },
        { "asphalt", 4.f, false }, { "concrete", 6.f, false }, { "field", 4.f, false }, { "scree", 6.f, false }, { "pebbles", 4.f, false },
        { "wetsand", 4.f, false }, { "moss", 4.f, false }, { "clay", 4.f, false },
        { "cobble", 4.f, false }, { "ballast", 4.f, false }, { "autumn", 6.f, false } };
    return GROUNDS;
}

std::vector<GameGround> TerrainPainter::GetMissingGrounds() const
{
    std::vector<GameGround> missing;
    if (!App::GetGameContext()->GetTerrain()->getGeometryManager()->CanAddGround())
        return missing;

    const std::vector<std::string> names = this->GetLayerNames();
    for (GameGround const& ground : GetGameGrounds())
    {
        if (std::find(names.begin(), names.end(), ground.GetLayer().diffusespecular_filename) == names.end())
        {
            missing.push_back(ground);
        }
    }
    return missing;
}

bool TerrainPainter::IsPhysicallyBased() const
{
    return App::GetGameContext()->GetTerrain()->getGeometryManager()->HasPbrMaterial();
}

int TerrainPainter::GetMaxLayers(bool with_relief) const
{
    return App::GetGameContext()->GetTerrain()->getGeometryManager()->GetMaxGrounds(with_relief);
}

int TerrainPainter::GetMaxPhysicallyBasedLayers()
{
    return TerrainPbrMaterial::GetMaxEditedLayers();
}

bool TerrainPainter::IsFull() const
{
    TerrainGeometryManager* geometry = App::GetGameContext()->GetTerrain()->getGeometryManager();
    return geometry->HasPbrMaterial() && !geometry->CanAddGround();
}

void TerrainPainter::AddGround(GameGround const& ground)
{
    this->EndStroke();
    if (!this->InsertGround(ground.GetLayer()))
    {
        App::GetConsole()->putMessage(Console::CONSOLE_MSGTYPE_TERRN, Console::CONSOLE_SYSTEM_ERROR,
            fmt::format(fmt::runtime(_L("The ground '{}' doesn't fit to the textures of this map")), ground.name));
        return;
    }
    layer = static_cast<int>(this->GetLayerNames().size()) - 1;
    erase = false;
    m_history.Push(std::make_unique<GroundCommand>(*this, ground.GetLayer()));
}

bool TerrainPainter::InsertGround(OTCLayer const& ground)
{
    if (!App::GetGameContext()->GetTerrain()->AddGround(ground))
        return false;

    this->MarkGroundsUnsaved();
    return true;
}

void TerrainPainter::RemoveLastGround()
{
    App::GetGameContext()->GetTerrain()->RemoveLastGround();
    layer = std::min(layer, static_cast<int>(this->GetLayerNames().size()) - 1);
    this->MarkGroundsUnsaved();
}

void TerrainPainter::MarkGroundsUnsaved()
{
    Ogre::TerrainGroup::TerrainIterator itor = App::GetGameContext()->GetTerrain()->getGeometryManager()->getTerrainGroup()->getTerrainIterator();
    while (itor.hasMoreElements())
    {
        Ogre::Terrain* page = itor.getNext()->instance;
        if (page) { m_unsaved.insert(MapKey(page, page->getLayerCount() - 1)); }
    }
}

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

void TerrainPainter::Update(TerrainEditorInput const& input, float dt)
{
    if (input.pressed && (picking || input.alt))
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

        // Image space is top-down: column 0 is the western edge, row 0 the northern one (-Z)
        const float texel = page->getWorldSize() / size;
        const float left = origin.x - half;
        const float top = origin.z - half;
        const int x0 = std::max(0, static_cast<int>((center.x - m_brush.radius - left) / texel));
        const int x1 = std::min(size - 1, static_cast<int>((center.x + m_brush.radius - left) / texel));
        const int y0 = std::max(0, static_cast<int>((center.z - m_brush.radius - top) / texel));
        const int y1 = std::min(size - 1, static_cast<int>((center.z + m_brush.radius - top) / texel));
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
            const float goal = (is_target && !invert) ? 1.f : 0.f;
            const float rate = is_target ? 1.f : 2.f; // Layers above must give way quickly, or they keep covering the painted one
            bool changed = false;
            for (int y = y0; y <= y1; y++)
            {
                for (int x = x0; x <= x1; x++)
                {
                    const float weight = m_brush.GetWeight(center, left + (x + 0.5f) * texel, top + (y + 0.5f) * texel);
                    float& value = values[static_cast<size_t>(y) * size + x];
                    if (weight <= 0.f || value == goal)
                        continue;

                    if (!changed && m_stroke_maps.find(key) == m_stroke_maps.end())
                    {
                        m_stroke_maps[key].assign(values, values + GetMapPixels(page));
                        m_stroke_rects[key] = Ogre::Rect(x, y, x + 1, y + 1);
                    }
                    changed = true;
                    m_stroke_rects[key].merge(Ogre::Rect(x, y, x + 1, y + 1));
                    value += (goal - value) * std::min(1.f, weight * m_brush.strength * PAINT_SPEED * rate * dt);
                    if (std::abs(goal - value) < 1.f / 512.f)
                    {
                        value = goal; // Less than the texture can tell apart
                    }
                }
            }
            if (!changed)
                continue; // Uploading a map isn't free

            // The whole map, never just the stroke's rectangle: OGRE's Direct3D11 buffer hands out the pointer
            // to the texture's top-left corner for a partial lock, but the terrain code writes as if it pointed
            // to the rectangle - the changes would land outside of it and nothing would show.
            map->dirty();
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
        MapEdit edit;
        edit.key = pair.first;
        edit.rect = m_stroke_rects[pair.first];
        Ogre::Terrain* page = edit.key.first;
        float const* before = pair.second.data();
        float const* after = page->getLayerBlendMap(static_cast<Ogre::uint8>(edit.key.second))->getBlendPointer();
        const int size = page->getLayerBlendMapSize();
        for (int y = edit.rect.top; y < edit.rect.bottom; y++) // Only the changed part, whole maps would fill the memory
        {
            const size_t row = static_cast<size_t>(y) * size;
            edit.before.insert(edit.before.end(), before + row + edit.rect.left, before + row + edit.rect.right);
            edit.after.insert(edit.after.end(), after + row + edit.rect.left, after + row + edit.rect.right);
        }
        m_unsaved.insert(edit.key);
        edits.push_back(std::move(edit));
    }
    m_stroke_maps.clear();
    m_stroke_rects.clear();

    if (!edits.empty())
    {
        m_history.Push(std::make_unique<PaintCommand>(*this, std::move(edits)));
    }
}

void TerrainPainter::ApplyChanges(Changes const& changes)
{
    static const int TILE_SIZE = 64; // Long and thin changes would need huge rectangles

    this->EndStroke();
    std::vector<MapEdit> edits;
    for (auto const& pair : changes)
    {
        Ogre::Terrain* page = pair.first.first;
        const int size = page->getLayerBlendMapSize();
        float const* current = page->getLayerBlendMap(static_cast<Ogre::uint8>(pair.first.second))->getBlendPointer();
        std::map<std::pair<int, int>, MapEdit> tiles;
        for (Pixel const& pixel : pair.second)
        {
            if (current[pixel.index] == pixel.value)
                continue;

            const int x = pixel.index % size, y = pixel.index / size;
            const int tile_x = x / TILE_SIZE, tile_y = y / TILE_SIZE;
            MapEdit& edit = tiles[{ tile_y, tile_x }];
            if (edit.before.empty())
            {
                edit.key = pair.first;
                edit.rect = Ogre::Rect(tile_x * TILE_SIZE, tile_y * TILE_SIZE,
                    std::min((tile_x + 1) * TILE_SIZE, size), std::min((tile_y + 1) * TILE_SIZE, size));
                for (int row = edit.rect.top; row < edit.rect.bottom; row++)
                {
                    float const* values = current + static_cast<size_t>(row) * size;
                    edit.before.insert(edit.before.end(), values + edit.rect.left, values + edit.rect.right);
                }
                edit.after = edit.before;
            }
            edit.after[static_cast<size_t>(y - edit.rect.top) * edit.rect.width() + (x - edit.rect.left)] = pixel.value;
        }
        for (auto& tile : tiles) { edits.push_back(std::move(tile.second)); }
    }
    if (edits.empty())
        return;

    this->WriteMaps(edits, &MapEdit::after);
    m_history.Push(std::make_unique<PaintCommand>(*this, std::move(edits)));
}

void TerrainPainter::WriteMaps(std::vector<MapEdit> const& edits, std::vector<float> MapEdit::* values)
{
    std::set<Ogre::TerrainLayerBlendMap*> maps;
    for (MapEdit const& edit : edits)
    {
        Ogre::Terrain* page = edit.key.first;
        Ogre::TerrainLayerBlendMap* map = page->getLayerBlendMap(static_cast<Ogre::uint8>(edit.key.second));
        const int size = page->getLayerBlendMapSize();
        auto source = (edit.*values).begin();
        for (int y = edit.rect.top; y < edit.rect.bottom; y++)
        {
            const auto row_end = source + (edit.rect.right - edit.rect.left);
            std::copy(source, row_end, map->getBlendPointer() + static_cast<size_t>(y) * size + edit.rect.left);
            source = row_end;
        }
        m_unsaved.insert(edit.key);
        maps.insert(map);
    }
    for (Ogre::TerrainLayerBlendMap* map : maps) // Uploads all of it
    {
        map->dirty();
        map->update();
    }
}

void TerrainPainter::PickLayer(Ogre::Vector3 const& position)
{
    const int found = this->GetLayerAt(position.x, position.z);
    if (found != -1) { layer = found; }
}

int TerrainPainter::GetLayerAt(float x, float z) const
{
    Ogre::TerrainGroup* group = App::GetGameContext()->GetTerrain()->getGeometryManager()->getTerrainGroup();
    Ogre::TerrainGroup::TerrainIterator itor = group->getTerrainIterator();
    while (itor.hasMoreElements())
    {
        Ogre::Terrain* page = itor.getNext()->instance;
        if (!page || !page->isLoaded())
            continue;

        const float half = page->getWorldSize() * 0.5f;
        const float u = (x - page->getPosition().x + half) / page->getWorldSize();
        const float v = (z - page->getPosition().z + half) / page->getWorldSize();
        if (u < 0.f || v < 0.f || u >= 1.f || v >= 1.f)
            continue;

        const int size = page->getLayerBlendMapSize();
        for (int i = page->getLayerCount() - 1; i > 0; i--)
        {
            if (page->getLayerBlendMap(static_cast<Ogre::uint8>(i))->getBlendValue(
                    static_cast<Ogre::uint32>(u * size), static_cast<Ogre::uint32>(v * size)) > 0.5f)
            {
                return i;
            }
        }
        return 0;
    }
    return -1;
}
