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

#include "TerrainGroundConverter.h"

#include "Application.h"
#include "CameraManager.h"
#include "Console.h"
#include "GameContext.h"
#include "GroundDeformation.h"
#include "Language.h"
#include "Terrain.h"
#include "TerrainGeometryManager.h"
#include "TerrainPainter.h"
#include "Terrn2FileFormat.h"

#include <algorithm>
#include <map>

using namespace RoR;

struct TerrainGroundConverter::ConvertCommand: public TerrainEditCommand
{
    ConvertCommand(TerrainPainter& _painter, TerrainGrounds const& _before, TerrainGrounds const& _after):
        painter(_painter), before(_before), after(_after) {}

    void Undo() override { this->Show(before); }
    void Redo() override { this->Show(after); }

    void Show(TerrainGrounds const& grounds)
    {
        App::GetGameContext()->GetTerrain()->SetGrounds(grounds);
        painter.MarkGroundsUnsaved();
    }

    TerrainPainter& painter;
    TerrainGrounds  before, after;
};

TerrainGroundConverter::TerrainGroundConverter(TerrainEditHistory& history, TerrainBrush& brush, TerrainPainter& painter):
    TerrainTool(history, brush), m_painter(painter)
{
}

TerrainGroundConverter::~TerrainGroundConverter() = default;

// ------------------------------------
// Suggestions

/// The first word which is in the name of the texture counts. Also German ones, many maps have them
static std::string SuggestGround(std::string const& texture)
{
    static const std::vector<std::pair<const char*, const char*>> WORDS = {
        { "drygrass", "drygrass" }, { "dry_grass", "drygrass" }, { "deadgrass", "drygrass" }, { "trocken", "drygrass" },
        { "grass", "grass" }, { "gras", "grass" }, { "lawn", "grass" }, { "meadow", "grass" }, { "wiese", "grass" },
        { "snow", "snow" }, { "schnee", "snow" }, { "wetsand", "wetsand" }, { "ballast", "ballast" },
        { "cobble", "cobble" }, { "paving", "cobble" }, { "pflaster", "cobble" }, { "concrete", "concrete" }, { "beton", "concrete" },
        { "asphalt", "asphalt" }, { "tarmac", "asphalt" }, { "pebble", "pebbles" }, { "kiesel", "pebbles" },
        { "gravel", "gravel" }, { "kies", "gravel" }, { "schotter", "gravel" }, { "scree", "scree" }, { "rubble", "scree" },
        { "rock", "rock" }, { "cliff", "rock" }, { "stone", "rock" }, { "fels", "rock" }, { "stein", "rock" }, { "mountain", "rock" },
        { "sand", "sand" }, { "beach", "sand" }, { "strand", "sand" }, { "desert", "sand" },
        { "leaves", "autumn" }, { "laub", "autumn" }, { "autumn", "autumn" }, { "moss", "moss" }, { "moos", "moss" },
        { "forest", "forest" }, { "wald", "forest" }, { "needles", "forest" },
        { "mud", "mud" }, { "swamp", "mud" }, { "schlamm", "mud" }, { "matsch", "mud" }, { "clay", "clay" }, { "lehm", "clay" },
        { "field", "field" }, { "acker", "field" }, { "dirt", "dirt" }, { "earth", "dirt" }, { "soil", "dirt" }, { "erde", "dirt" } };

    std::string name = texture;
    Ogre::StringUtil::toLowerCase(name);
    for (auto const& word : WORDS)
    {
        if (name.find(word.first) != std::string::npos) { return word.second; }
    }
    return "";
}

static GameGround const* FindGround(std::string const& name)
{
    std::vector<GameGround> const& grounds = GetGameGrounds();
    const auto found = std::find_if(grounds.begin(), grounds.end(), [&name](GameGround const& ground) { return ground.name == name; });
    return (found != grounds.end()) ? &*found : nullptr;
}

/// Physics goes by the name of the texture, too, see `TerrainGeometryManager::GetSoilOfLayers()`
static TerrainGroundConverter::Sinking CompareSinking(std::string const& old_texture, std::string const& ground)
{
    static const float MIN_DIFFERENCE = 0.02f; // Meters

    if (ground.empty())
        return TerrainGroundConverter::Sinking::SAME;

    bool is_known = false;
    const SoilProperties before = SoilProperties::FromName(old_texture, is_known), after = SoilProperties::FromName(ground, is_known);
    auto get_depth = [](SoilProperties const& soil, bool is_wet) { return (soil.is_wet_only && !is_wet) ? 0.f : soil.max_depth; };
    if (get_depth(after, false) > get_depth(before, false) + MIN_DIFFERENCE)
        return TerrainGroundConverter::Sinking::ALWAYS;
    if (get_depth(after, true) > get_depth(before, true) + MIN_DIFFERENCE)
        return TerrainGroundConverter::Sinking::IF_WET;
    return TerrainGroundConverter::Sinking::SAME;
}

/// Of each layer on all pages, in square meters
static std::vector<std::vector<float>> ComputeAreas()
{
    static const int STEP = 4; // Pixels of the blend maps

    TerrainGeometryManager* geometry = App::GetGameContext()->GetTerrain()->getGeometryManager();
    std::vector<std::vector<float>> areas;
    for (OTCPage const& page : geometry->getSpec()->pages)
    {
        Ogre::Terrain* terrain = geometry->getTerrainGroup()->getTerrain(page.pos_x, page.pos_z);
        const int num_layers = static_cast<int>(page.layers.size());
        std::vector<float> page_areas(num_layers, 0.f);
        if (terrain != nullptr && terrain->getLayerCount() == num_layers && num_layers > 0)
        {
            std::vector<float const*> maps(num_layers, nullptr);
            for (int i = 1; i < num_layers; i++) { maps[i] = terrain->getLayerBlendMap(static_cast<Ogre::uint8>(i))->getBlendPointer(); }
            const int size = terrain->getLayerBlendMapSize();
            const float pixel_area = Ogre::Math::Sqr(terrain->getWorldSize() / size * STEP);
            for (int y = 0; y < size; y += STEP)
            {
                for (int x = 0; x < size; x += STEP)
                {
                    float visible = 1.f; // Each layer covers those below it
                    for (int i = num_layers - 1; i > 0; i--)
                    {
                        const float share = visible * maps[i][static_cast<size_t>(y) * size + x];
                        page_areas[i] += share * pixel_area;
                        visible -= share;
                    }
                    page_areas[0] += visible * pixel_area;
                }
            }
        }
        areas.push_back(page_areas);
    }
    return areas;
}

void TerrainGroundConverter::MakeRows()
{
    static const float PICTURE_SIZE = 0.3f; // Part of the map. Nobody repeats a ground every few hundred meters

    m_rows.clear();
    const float map_size = static_cast<float>(App::GetGameContext()->GetTerrain()->getGeometryManager()->getSpec()->world_size);
    const std::vector<std::vector<float>> areas = ComputeAreas();
    float total = 0.f;
    for (size_t page = 0; page < m_before->pages.size(); page++)
    {
        size_t layer_idx = 0;
        for (OTCLayer const& layer : m_before->pages[page])
        {
            auto row = std::find_if(m_rows.begin(), m_rows.end(), [&layer](Row const& other) { return other.texture == layer.diffusespecular_filename; });
            if (row == m_rows.end())
            {
                Row added;
                added.texture = layer.diffusespecular_filename;
                row = m_rows.insert(m_rows.end(), added);
            }
            const float area = areas[page][layer_idx++];
            row->share += area;
            total += area;
            row->is_picture |= layer.world_size >= map_size * PICTURE_SIZE;
        }
    }
    for (Row& row : m_rows)
    {
        row.share /= std::max(total, 1.f);
        row.suggestion = row.is_picture ? "" : SuggestGround(row.texture);
    }
}

// ------------------------------------

bool TerrainGroundConverter::CanConvert() const
{
    TerrainPtr terrain = App::GetGameContext()->GetTerrain();
    return terrain->GetDef()->custom_material_name.empty() && !terrain->getGeometryManager()->getSpec()->pbr_enabled && !m_painter.GetLayerNames().empty();
}

bool TerrainGroundConverter::Open()
{
    if (this->IsOpen() || !this->CanConvert())
        return this->IsOpen();

    m_before = std::make_unique<TerrainGrounds>(App::GetGameContext()->GetTerrain()->getGeometryManager()->GetGrounds());
    this->MakeRows();
    for (Row& row : m_rows)
    {
        row.ground = row.suggestion;
        row.sinking = CompareSinking(row.texture, row.ground);
    }
    if (!this->Show(/*is_final:*/false))
    {
        m_before.reset(); // Nothing was changed
        return false;
    }
    return true;
}

void TerrainGroundConverter::Cancel()
{
    if (this->IsOpen())
    {
        App::GetGameContext()->GetTerrain()->SetGrounds(*m_before);
        m_before.reset();
    }
}

bool TerrainGroundConverter::Apply()
{
    if (!this->IsOpen() || !this->Show(/*is_final:*/true))
        return false;

    m_history.Push(std::make_unique<ConvertCommand>(m_painter, *m_before, this->MakeGrounds()));
    m_painter.MarkGroundsUnsaved();
    m_before.reset();
    return true;
}

OTCLayer TerrainGroundConverter::KeepTexture(OTCLayer layer)
{
    if (!App::GetGameContext()->GetTerrain()->getGeometryManager()->getSpec()->norm_map_enabled) { layer.normalheight_filename = ""; }
    layer.orm_filename = "";
    return layer;
}

TerrainGrounds TerrainGroundConverter::MakeGrounds() const
{
    TerrainGrounds grounds = *m_before;
    grounds.is_physically_based = true;
    for (std::list<OTCLayer>& page : grounds.pages)
    {
        for (OTCLayer& layer : page)
        {
            const auto row = std::find_if(m_rows.begin(), m_rows.end(), [&layer](Row const& other) { return other.texture == layer.diffusespecular_filename; });
            GameGround const* ground = (row != m_rows.end()) ? FindGround(row->ground) : nullptr;
            layer = this->KeepTexture(layer);
            if (ground != nullptr)
            {
                const OTCLayer textures = ground->GetLayer();
                layer.diffusespecular_filename = textures.diffusespecular_filename;
                layer.normalheight_filename = textures.normalheight_filename;
                layer.orm_filename = textures.orm_filename;
                layer.world_size = textures.world_size;
            }
        }
    }
    return grounds;
}

bool TerrainGroundConverter::Show(bool is_final)
{
    TerrainGrounds before = *m_before;
    for (std::list<OTCLayer>& page : before.pages)
    {
        for (OTCLayer& layer : page) { layer = this->KeepTexture(layer); }
    }
    const bool is_shown = App::GetGameContext()->GetTerrain()->SetGrounds(this->MakeGrounds(), is_final ? nullptr : &before);
    if (!is_shown)
    {
        App::GetConsole()->putMessage(Console::CONSOLE_MSGTYPE_TERRN, Console::CONSOLE_SYSTEM_ERROR,
            _L("The PBR grounds can't be shown with the textures of this map, see RoR.log"));
    }
    return is_shown;
}

void TerrainGroundConverter::SetGround(int row, std::string const& ground)
{
    if (!this->IsOpen() || m_rows[row].ground == ground)
        return;

    const Row old_row = m_rows[row];
    m_rows[row].ground = ground;
    m_rows[row].sinking = CompareSinking(m_rows[row].texture, ground);
    if (!this->Show(/*is_final:*/false)) { m_rows[row] = old_row; }
}

void TerrainGroundConverter::UseSuggestions()
{
    if (!this->IsOpen())
        return;

    const std::vector<Row> old_rows = m_rows;
    for (Row& row : m_rows)
    {
        row.ground = row.suggestion;
        row.sinking = CompareSinking(row.texture, row.ground);
    }
    if (!this->Show(/*is_final:*/false)) { m_rows = old_rows; }
}

bool TerrainGroundConverter::IsShared(int row) const
{
    if (m_rows[row].ground.empty())
        return false;

    return std::count_if(m_rows.begin(), m_rows.end(), [&](Row const& other) { return other.ground == m_rows[row].ground; }) > 1;
}

void TerrainGroundConverter::Update(TerrainEditorInput const&, float)
{
    if (!this->IsOpen())
        return;

    const float width = App::GetCameraManager()->GetCamera()->getProjectionMatrix()[0][0];
    App::GetGameContext()->GetTerrain()->getGeometryManager()->SetCompareLine((line * 2.f - 1.f) / width);
}
