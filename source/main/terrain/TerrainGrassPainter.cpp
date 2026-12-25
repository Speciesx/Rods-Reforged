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

#include "TerrainGrassPainter.h"

#include "Application.h"
#include "Console.h"
#include "ContentManager.h"
#include "GameContext.h"
#include "Language.h"
#include "Terrain.h"
#include "TerrainObjectManager.h"
#include "TerrainObjectPlacer.h"
#include "TerrainPainter.h"
#include "TerrainTreePainter.h"

#include <algorithm>
#include <cmath>
#include <cstring>

using namespace RoR;
using Ogre::Vector3;

static const size_t MAX_KINDS = 32; //!< In a stroke, bits of a `uint32_t`

TerrainGrass& TerrainGrassPainter::GetGrass()
{
    return App::GetGameContext()->GetTerrain()->getObjectManager()->GetGrass();
}

static RoadFootprint::Area Merge(RoadFootprint::Area const& a, RoadFootprint::Area const& b)
{
    return { std::min(a.min_x, b.min_x), std::min(a.min_z, b.min_z), std::max(a.max_x, b.max_x), std::max(a.max_z, b.max_z) };
}

struct TerrainGrassPainter::PaintCommand: public TerrainEditCommand
{
    PaintCommand(TerrainGrassPainter& painter, std::vector<Edit> list): owner(painter), edits(std::move(list)) {}

    void Undo() override { owner.Write(edits, &Edit::before); }
    void Redo() override { owner.Write(edits, &Edit::after); }

    TerrainGrassPainter& owner;
    std::vector<Edit>    edits;
};

struct TerrainGrassPainter::LookCommand: public TerrainEditCommand
{
    LookCommand(TerrainGrassPainter& painter, std::vector<TObjGrass> const& from, std::vector<TObjGrass> const& to): owner(painter), before(from), after(to) {}

    void Undo() override { owner.SetDefinitions(before); }
    void Redo() override { owner.SetDefinitions(after); }

    TerrainGrassPainter&   owner;
    std::vector<TObjGrass> before, after;
};

/// @param technique Pictures of the game are made for GRASSTECH_TUFTS
/// @param width, height Of the largest tufts, meters
/// @param density Tufts per m2
static TObjGrass MakeGrass(std::string const& material, Forests::GrassTechnique technique, float width, float height, float density, int range, float sway)
{
    static const float SMALLEST = 0.7f;

    TObjGrass grass;
    strncpy(grass.material_name, material.c_str(), TObj::STR_LEN - 1);
    strncpy(grass.color_map_filename, "none", TObj::STR_LEN - 1);
    strncpy(grass.density_map_filename, TerrainGrass::GetDensityMapName(material).c_str(), TObj::STR_LEN - 1);
    grass.range = range;
    grass.technique = technique;
    grass.fadetech = Forests::FADETECH_GROW;
    grass.density = density;
    grass.min_x = width * SMALLEST;
    grass.min_y = height * SMALLEST;
    grass.max_x = width;
    grass.max_y = height;
    grass.min_h = 0.f; // No limits
    grass.max_h = 0.f;
    grass.sway_speed = 0.5f;
    grass.sway_length = sway;
    grass.sway_distrib = 2.f * Ogre::Math::TWO_PI / 30.f; // Radians per meter; whole waves per page, so there are no steps between the pages
    return grass;
}

static float GetWind(TObjGrass const& natural, TObjGrass const& scaled)
{
    return (natural.sway_length > 0.f) ? scaled.sway_length / natural.sway_length : 1.f;
}

static TObjGrass GetScaled(TerrainGrassPainter::GrassType const& type)
{
    TObjGrass grass = type.def;
    const float width = std::sqrt(type.height); // Tall grass doesn't get as much wider
    grass.min_x *= width;
    grass.max_x *= width;
    grass.min_y *= type.height;
    grass.max_y *= type.height;
    grass.sway_length *= type.wind;
    return grass;
}

std::vector<TerrainGrassPainter::GrassType>& TerrainGrassPainter::GetTypes()
{
    if (!m_types.empty())
        return m_types;

    auto add_game_grass = [this](std::string const& name, std::string const& label, float width, float height, float tufts, int range, float sway, std::vector<std::string> const& grounds)
    {
        const std::string material = "reforged_grass_" + name;
        m_types.push_back({ label, material + "_preview.png", MakeGrass(material, Forests::GRASSTECH_TUFTS, width, height, tufts, range, sway), grounds });
    };
    add_game_grass("lawn",    _LC("TerrainEditor", "Lawn"),         0.48f, 0.10f, 8.00f,  45, 0.005f, { "grass", "moss", "dirt", "forest" });
    add_game_grass("meadow",  _LC("TerrainEditor", "Meadow"),       0.75f, 0.70f, 4.50f, 100, 0.05f,  { "grass", "moss", "dirt", "forest", "drygrass" });
    add_game_grass("flowers", _LC("TerrainEditor", "Flowers"),      0.75f, 0.57f, 4.50f, 100, 0.04f,  { "grass", "moss", "dirt" });
    add_game_grass("steppe",  _LC("TerrainEditor", "Steppe grass"), 0.84f, 0.73f, 3.00f, 100, 0.06f,  { "drygrass", "clay", "dirt", "sand", "gravel", "scree" });
    add_game_grass("reed",    _LC("TerrainEditor", "Reed"),         2.08f, 2.61f, 0.60f, 200, 0.12f, { "grass", "moss", "drygrass", "dirt", "sand", "wetsand", "mud", "clay", "pebbles", "gravel" });
    add_game_grass("wheat",   _LC("TerrainEditor", "Wheat"),        1.17f, 1.10f, 2.00f, 150, 0.06f,  { "field", "dirt" });
    add_game_grass("marram",  _LC("TerrainEditor", "Marram grass"), 0.88f, 0.95f, 1.80f, 120, 0.07f,  { "sand", "wetsand", "pebbles", "drygrass" });
    add_game_grass("sedge",   _LC("TerrainEditor", "Sedge"),        0.83f, 0.70f, 3.00f, 100, 0.04f,  { "mud", "moss", "wetsand", "grass", "clay" });
    add_game_grass("pampas",  _LC("TerrainEditor", "Pampas grass"), 1.79f, 1.90f, 0.25f, 220, 0.10f, { "dirt", "gravel", "clay", "sand", "drygrass", "grass" });
    add_game_grass("frost",   _LC("TerrainEditor", "Frosty grass"), 0.65f, 0.48f, 4.00f, 100, 0.02f,  { "snow", "ice", "dirt", "gravel", "rock" });

    for (std::string const& filename : TerrainObjectPlacer::GetOwnFiles(TerrainObjectPlacer::GRASS_FOLDER, "*"))
    {
        if (!TerrainGrass::IsPicture(filename))
            continue;

        if (filename.find_first_of(" \t") != std::string::npos || TerrainGrass::GetDensityMapName(filename).size() >= TObj::STR_LEN) // Not possible in a .tobj file
        {
            App::GetConsole()->putMessage(Console::CONSOLE_MSGTYPE_TERRN, Console::CONSOLE_SYSTEM_WARNING,
                fmt::format(fmt::runtime(_L("Grass picture '{}' can't be used: rename it, without spaces")), filename));
            continue;
        }
        float aspect = 1.f;
        try
        {
            Ogre::Image image;
            image.load(filename, Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME);
            aspect = static_cast<float>(image.getWidth()) / std::max<float>(1.f, static_cast<float>(image.getHeight()));
        }
        catch (...)
        {
            RoR::HandleGenericException(fmt::format("Grass picture '{}'", filename), HANDLEGENERICEXCEPTION_CONSOLE);
            continue;
        }
        const float height = 0.6f, width = height * Ogre::Math::Clamp(aspect, 0.25f, 8.f);
        m_types.push_back({ filename.substr(0, filename.rfind('.')), filename, MakeGrass(filename, Forests::GRASSTECH_CROSSQUADS, width, height, Ogre::Math::Clamp(1.8f / width, 0.3f, 3.f), 120, 0.05f), {} });
    }

    std::vector<TObjGrass> outdated;
    for (auto const& field : GetGrass().GetFields())
    {
        TObjGrass const& def = field.second.def;
        auto found = std::find_if(m_types.begin(), m_types.end(), [&field](GrassType const& type) { return type.def.material_name == field.first; });
        if (found == m_types.end())
        {
            m_types.push_back({ field.first, TerrainGrass::IsPicture(field.first) ? field.first : "", def, {} });
        }
        else
        {
            found->height = def.max_y / found->def.max_y;
            found->wind = GetWind(found->def, def);
            // The map only decides about height and wind, the rest is up to the game
            if (def.technique != found->def.technique || def.range != found->def.range || std::abs(def.density - found->def.density) > 0.01f) { outdated.push_back(GetScaled(*found)); }
        }
    }
    this->SetDefinitions(outdated);

    bool has_selected = false;
    for (GrassType& type : m_types)
    {
        type.selected = std::find(m_old_selection.begin(), m_old_selection.end(), type.def.material_name) != m_old_selection.end();
        has_selected |= type.selected;
    }
    if (!has_selected) { m_types[1].selected = true; } // Meadow
    return m_types;
}

void TerrainGrassPainter::RefreshTypes()
{
    if (m_types.empty())
        return;

    m_old_selection.clear();
    for (GrassType const& type : m_types)
    {
        if (type.selected) { m_old_selection.push_back(type.def.material_name); }
    }
    m_types.clear();
}

void TerrainGrassPainter::SetLook(float height, float wind)
{
    this->EndStroke();
    std::vector<TObjGrass> before, after;
    for (GrassType& type : this->GetTypes())
    {
        if (!type.selected)
            continue;

        type.height = height;
        type.wind = wind;
        auto field = GetGrass().GetFields().find(type.def.material_name);
        if (field != GetGrass().GetFields().end()) // Otherwise it's used when it is sown
        {
            before.push_back(field->second.def);
            after.push_back(GetScaled(type));
        }
    }
    if (!after.empty())
    {
        this->SetDefinitions(after);
        m_history.Push(std::make_unique<LookCommand>(*this, before, after));
    }
}

void TerrainGrassPainter::SetDefinitions(std::vector<TObjGrass> const& definitions)
{
    for (TObjGrass const& definition : definitions)
    {
        GetGrass().SetDefinition(definition);
        for (GrassType& type : m_types)
        {
            if (strcmp(type.def.material_name, definition.material_name) == 0)
            {
                type.height = definition.max_y / type.def.max_y;
                type.wind = GetWind(type.def, definition);
            }
        }
    }
}

void TerrainGrassPainter::Update(TerrainEditorInput const& input, float dt)
{
    if (input.pressed)
    {
        this->BeginStroke(erase != input.shift);
    }

    if (!input.held)
    {
        this->EndStroke();
    }
    else if (m_stroke_active)
    {
        if (input.cursor_valid) { this->ApplyBrush(input.cursor); }

        // Building a lot of grass takes a moment
        m_unshown_time += dt;
        const float interval = Ogre::Math::Clamp(m_brush.radius * 0.005f, 0.05f, 0.5f);
        if (m_unshown_time >= interval) { this->ShowChanges(); }
    }
}

void TerrainGrassPainter::BeginStroke(bool is_mowing)
{
    m_stroke_active = true;
    m_is_mowing = is_mowing;
    m_has_nothing_grown = false;
    m_has_changed_area = false;
    m_tiles.clear();
    m_kinds.clear();

    if (is_mowing)
    {
        std::vector<GrassType> const& types = this->GetTypes();
        for (auto const& field : GetGrass().GetFields())
        {
            const bool is_selected = std::any_of(types.begin(), types.end(),
                [&field](GrassType const& type) { return type.selected && type.def.material_name == field.first; });
            if (!only_selected || is_selected) { m_kinds.push_back({ field.first }); }
        }
        return;
    }

    for (GrassType const& type : this->GetTypes())
    {
        if (!type.selected || m_kinds.size() == MAX_KINDS)
            continue;

        GetGrass().Fetch(GetScaled(type));
        m_kinds.push_back({ type.def.material_name, 0.f, TerrainGrass::IsShorePlant(type.def.material_name), type.grounds });
    }
    for (Kind& kind : m_kinds) { kind.goal = 255.f * density / m_kinds.size(); }

    m_kinds_by_layer.clear();
    for (std::string const& texture : m_ground_painter.GetLayerNames())
    {
        std::string ground = texture.substr(0, texture.rfind('.'));
        for (const char* prefix : { "pbr_", "ground_" })
        {
            if (ground.rfind(prefix, 0) == 0) { ground.erase(0, strlen(prefix)); }
        }
        const bool is_known = std::any_of(GetGameGrounds().begin(), GetGameGrounds().end(), [&ground](GameGround const& g) { return g.name == ground; });
        uint32_t kinds = 0;
        for (size_t i = 0; i < m_kinds.size(); i++)
        {
            std::vector<std::string> const& liked = m_kinds[i].grounds;
            if (!only_suitable || !is_known || liked.empty() || std::find(liked.begin(), liked.end(), ground) != liked.end()) { kinds |= 1u << i; }
        }
        m_kinds_by_layer.push_back(kinds);
    }
}

Ogre::Rect TerrainGrassPainter::GetTileRect(int tile_x, int tile_y) const
{
    return Ogre::Rect(tile_x * TILE_SIZE, tile_y * TILE_SIZE,
        std::min((tile_x + 1) * TILE_SIZE, GetGrass().GetWidth()), std::min((tile_y + 1) * TILE_SIZE, GetGrass().GetHeight()));
}

TerrainGrassPainter::Tile& TerrainGrassPainter::FetchTile(int tile_x, int tile_y)
{
    const auto added = m_tiles.insert({ { tile_x, tile_y }, Tile() });
    Tile& tile = added.first->second;
    if (!added.second)
        return tile;

    TerrainGrass const& grass = GetGrass();
    const Ogre::Rect rect = this->GetTileRect(tile_x, tile_y);
    tile.coverage.resize(static_cast<size_t>(rect.width()) * rect.height(), 0.f);
    tile.growable.resize(tile.coverage.size(), 0u);
    for (Kind const& kind : m_kinds)
    {
        std::vector<uint8_t> const& density_map = grass.GetFields().at(kind.material).density;
        std::vector<uint8_t> values;
        values.reserve(tile.coverage.size());
        for (int y = rect.top; y < rect.bottom; y++)
        {
            const auto row = density_map.begin() + static_cast<size_t>(y) * grass.GetWidth();
            values.insert(values.end(), row + rect.left, row + rect.right);
        }
        tile.before.push_back(std::move(values));
    }
    if (!m_is_mowing && avoid_objects)
    {
        const float half_size = TILE_SIZE * 0.5f * grass.GetTexelSize();
        tile.objects = TerrainTreePainter::GetObjectFootprint(
            Vector3((rect.left * grass.GetTexelSize()) + half_size, 0.f, (rect.top * grass.GetTexelSize()) + half_size), half_size * 1.5f);
    }
    return tile;
}

/// Which kinds can stand there
uint32_t TerrainGrassPainter::GetGrowable(Tile const& tile, float x, float z) const
{
    static const float MARGIN = 0.3f;            // Around objects, meters
    static const float SHORE_DISTANCE = 3.f;     // How far a shore plant may be from the water
    static const float MAX_SHORE_HEIGHT = 0.8f;  // ... and how much above it

    uint32_t growable = (m_kinds.size() == MAX_KINDS) ? ~0u : (1u << m_kinds.size()) - 1u;
    const int layer = m_ground_painter.GetLayerAt(x, z);
    if (layer >= 0 && layer < static_cast<int>(m_kinds_by_layer.size())) { growable &= m_kinds_by_layer[layer]; }

    TerrainPtr terrain = App::GetGameContext()->GetTerrain();
    const float dx = terrain->getHeightAt(x + 1.f, z) - terrain->getHeightAt(x - 1.f, z);
    const float dz = terrain->getHeightAt(x, z + 1.f) - terrain->getHeightAt(x, z - 1.f);
    if (growable == 0u || dx * dx + dz * dz > 4.f) // Steeper than 45 degrees
        return 0u;

    uint32_t shore_plants = 0u;
    for (size_t i = 0; i < m_kinds.size(); i++)
    {
        if (m_kinds[i].is_shore_plant) { shore_plants |= 1u << i; }
    }
    const float depth = terrain->GetWaterDepthAt(x, z);
    if (depth > TerrainGrass::MAX_SHORE_DEPTH)
        return 0u;
    if (depth > 0.f)
        growable &= shore_plants;
    else if (only_suitable && (growable & shore_plants) != 0u)
    {
        const float height = terrain->getHeightAt(x, z);
        bool is_shore = false;
        for (int i = 0; i < 8 && !is_shore; i++)
        {
            const float angle = Ogre::Math::TWO_PI * i / 8.f;
            const float near_x = x + std::cos(angle) * SHORE_DISTANCE, near_z = z + std::sin(angle) * SHORE_DISTANCE;
            const float near_depth = terrain->GetWaterDepthAt(near_x, near_z);
            is_shore = near_depth > 0.f && height < terrain->getHeightAt(near_x, near_z) + near_depth + MAX_SHORE_HEIGHT;
        }
        if (!is_shore) { growable &= ~shore_plants; }
    }
    return tile.objects.Covers(x, z, MARGIN) ? 0u : growable;
}

void TerrainGrassPainter::ApplyBrush(Vector3 const& center)
{
    if (m_kinds.empty())
        return;

    TerrainGrass& grass = GetGrass();
    const float texel = grass.GetTexelSize();
    const int x0 = std::max(0, static_cast<int>((center.x - m_brush.radius) / texel));
    const int x1 = std::min(grass.GetWidth() - 1, static_cast<int>((center.x + m_brush.radius) / texel));
    const int y0 = std::max(0, static_cast<int>((center.z - m_brush.radius) / texel));
    const int y1 = std::min(grass.GetHeight() - 1, static_cast<int>((center.z + m_brush.radius) / texel));
    if (x0 > x1 || y0 > y1)
        return;

    for (int tile_y = y0 / TILE_SIZE; tile_y <= y1 / TILE_SIZE; tile_y++)
    {
        for (int tile_x = x0 / TILE_SIZE; tile_x <= x1 / TILE_SIZE; tile_x++)
        {
            Tile& tile = this->FetchTile(tile_x, tile_y);
            const Ogre::Rect rect = this->GetTileRect(tile_x, tile_y);
            bool is_changed = false;
            for (int y = std::max(y0, static_cast<int>(rect.top)); y <= std::min(y1, static_cast<int>(rect.bottom) - 1); y++)
            {
                for (int x = std::max(x0, static_cast<int>(rect.left)); x <= std::min(x1, static_cast<int>(rect.right) - 1); x++)
                {
                    const size_t index = static_cast<size_t>(y - rect.top) * rect.width() + (x - rect.left);
                    const float world_x = (x + 0.5f) * texel, world_z = (y + 0.5f) * texel;
                    const float weight = m_brush.GetWeight(center, world_x, world_z);
                    if (weight <= tile.coverage[index])
                        continue;

                    if (tile.coverage[index] == 0.f && !m_is_mowing) { tile.growable[index] = this->GetGrowable(tile, world_x, world_z); }
                    tile.coverage[index] = weight;
                    is_changed |= m_is_mowing || tile.growable[index] != 0u;
                }
            }
            if (!is_changed)
                continue;

            for (size_t i = 0; i < m_kinds.size(); i++)
            {
                std::vector<uint8_t> values = tile.before[i];
                for (size_t index = 0; index < values.size(); index++)
                {
                    if (m_is_mowing || (tile.growable[index] & (1u << i)) != 0u)
                    {
                        values[index] = static_cast<uint8_t>(Ogre::Math::lerp(static_cast<float>(values[index]), m_kinds[i].goal, tile.coverage[index]) + 0.5f);
                    }
                }
                grass.Write(m_kinds[i].material, rect, values);
            }
            const RoadFootprint::Area area = { (rect.left - 1) * texel, (rect.top - 1) * texel, (rect.right + 1) * texel, (rect.bottom + 1) * texel };
            m_changed_area = m_has_changed_area ? Merge(m_changed_area, area) : area;
            m_has_changed_area = true;
        }
    }
}

void TerrainGrassPainter::ShowChanges()
{
    m_unshown_time = 0.f;
    if (!m_has_changed_area)
        return;

    m_has_changed_area = false;
    for (Kind const& kind : m_kinds) { GetGrass().Reload(kind.material, m_changed_area); }
}

void TerrainGrassPainter::EndStroke()
{
    if (!m_stroke_active)
        return;
    m_stroke_active = false;
    this->ShowChanges();

    TerrainGrass const& grass = GetGrass();
    std::vector<Edit> edits;
    bool is_anything_growable = false;
    for (auto const& pair : m_tiles)
    {
        Tile const& tile = pair.second;
        is_anything_growable |= std::any_of(tile.growable.begin(), tile.growable.end(), [](uint32_t kinds) { return kinds != 0u; });
        const Ogre::Rect rect = this->GetTileRect(pair.first.first, pair.first.second);
        for (size_t i = 0; i < m_kinds.size(); i++)
        {
            Edit edit = { m_kinds[i].material, rect, tile.before[i], {} };
            std::vector<uint8_t> const& density_map = grass.GetFields().at(edit.material).density;
            for (int y = rect.top; y < rect.bottom; y++)
            {
                const auto row = density_map.begin() + static_cast<size_t>(y) * grass.GetWidth();
                edit.after.insert(edit.after.end(), row + rect.left, row + rect.right);
            }
            if (edit.after != edit.before) { edits.push_back(std::move(edit)); }
        }
    }
    m_has_nothing_grown = !m_is_mowing && !m_tiles.empty() && !is_anything_growable;
    m_tiles.clear();
    if (!edits.empty())
    {
        m_history.Push(std::make_unique<PaintCommand>(*this, std::move(edits)));
    }
}

void TerrainGrassPainter::Write(std::vector<Edit> const& edits, std::vector<uint8_t> Edit::* values)
{
    TerrainGrass& grass = GetGrass();
    const float texel = grass.GetTexelSize();
    std::map<std::string, RoadFootprint::Area> areas;
    for (Edit const& edit : edits)
    {
        grass.Write(edit.material, edit.rect, edit.*values);
        const RoadFootprint::Area area = { (edit.rect.left - 1) * texel, (edit.rect.top - 1) * texel, (edit.rect.right + 1) * texel, (edit.rect.bottom + 1) * texel };
        const auto added = areas.insert({ edit.material, area });
        if (!added.second) { added.first->second = Merge(added.first->second, area); }
    }
    for (auto const& pair : areas) { grass.Reload(pair.first, pair.second); }
}
