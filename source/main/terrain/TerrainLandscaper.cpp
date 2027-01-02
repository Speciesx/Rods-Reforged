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

#include "TerrainLandscaper.h"

#include "Actor.h"
#include "Application.h"
#include "CameraManager.h"
#include "Character.h"
#include "GameContext.h"
#include "LakeShape.h"
#include "ProceduralManager.h"
#include "RiverShape.h"
#include "Terrain.h"
#include "TerrainGeometryManager.h"
#include "TerrainPageGrid.h"
#include "TerrainPainter.h"
#include "TerrainRiverBuilder.h"
#include "TerrainRoadBuilder.h"
#include "TerrainSculptor.h"
#include "TerrainTreePainter.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <string>

using namespace RoR;
using Ogre::Math;
using Ogre::Vector2;
using Ogre::Vector3;

static std::vector<Ogre::Terrain*> GetPages()
{
    std::vector<Ogre::Terrain*> pages;
    Ogre::TerrainGroup::TerrainIterator itor = App::GetGameContext()->GetTerrain()->getGeometryManager()->getTerrainGroup()->getTerrainIterator();
    while (itor.hasMoreElements())
    {
        Ogre::Terrain* page = itor.getNext()->instance;
        if (page && page->isLoaded()) { pages.push_back(page); }
    }
    return pages;
}

static float Smooth(float part)
{
    part = Math::Clamp(part, 0.f, 1.f);
    return part * part * (3.f - 2.f * part);
}

// ------------------------------------

TerrainLandscaper::Job::Job(LandscapeSettings const& _settings, Area const& _area, int max_cells, float min_cell):
    settings(_settings), area(_area)
{
    const LandscapeGrid grid = MakeGrid(area, max_cells, min_cell);
    result = std::async(std::launch::async, [this, grid] { return GenerateLandscape(settings, grid, is_cancelled); });
}

TerrainLandscaper::Job::~Job()
{
    is_cancelled = true;
    if (result.valid()) { result.wait(); } // It uses the other members
}

bool TerrainLandscaper::Job::IsReady() const
{
    return result.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
}

TerrainLandscaper::TerrainLandscaper(TerrainEditHistory& history, TerrainBrush& brush, TerrainSculptor& sculptor, TerrainPainter& painter, TerrainRiverBuilder& river_builder):
    TerrainTool(history, brush), m_sculptor(sculptor), m_painter(painter), m_river_builder(river_builder)
{
    for (size_t i = 0; i < m_settings.size(); i++) { m_settings[i] = LandscapeSettings::GetUsual(static_cast<LandscapeKind>(i)); }
}

TerrainLandscaper::~TerrainLandscaper() = default;

LandscapeGrid TerrainLandscaper::MakeGrid(Area const& area, int max_cells, float min_cell)
{
    const Vector2 size = area.GetSize();
    LandscapeGrid grid;
    grid.left = area.min.x;
    grid.top = area.min.y;
    grid.cell = std::max(min_cell, std::max(size.x, size.y) / max_cells);
    grid.columns = std::max(2, static_cast<int>(std::ceil(size.x / grid.cell)) + 1);
    grid.rows = std::max(2, static_cast<int>(std::ceil(size.y / grid.cell)) + 1);
    return grid;
}

TerrainLandscaper::Area TerrainLandscaper::GetMapArea()
{
    Area area;
    bool is_first = true;
    for (Ogre::Terrain* page : GetPages())
    {
        const PageGrid grid(page);
        const Vector2 min(grid.left, grid.WorldZ(grid.size - 1)), max(grid.WorldX(grid.size - 1), grid.bottom);
        area.min = is_first ? min : Vector2(std::min(area.min.x, min.x), std::min(area.min.y, min.y));
        area.max = is_first ? max : Vector2(std::max(area.max.x, max.x), std::max(area.max.y, max.y));
        is_first = false;
    }
    return area;
}

TerrainLandscaper::Area TerrainLandscaper::GetArea() const
{
    return is_whole_map ? GetMapArea() : m_drawn_area;
}

// ------------------------------------

void TerrainLandscaper::Update(TerrainEditorInput const& input, float)
{
    if (m_job)
    {
        m_is_dragging = false;
        if (m_job->IsReady())
        {
            const Landscape landscape = m_job->result.get();
            const Area area = m_job->area;
            m_job.reset();
            this->Finish(landscape, area);
        }
        return;
    }
    if (is_whole_map)
    {
        m_is_dragging = false;
        return;
    }

    if (input.pressed)
    {
        m_is_dragging = true;
        m_drag_start = Vector2(input.cursor.x, input.cursor.z);
    }
    if (m_is_dragging && input.held && input.cursor_valid)
    {
        const Vector2 mouse(input.cursor.x, input.cursor.z);
        m_drawn_area.min = Vector2(std::min(mouse.x, m_drag_start.x), std::min(mouse.y, m_drag_start.y));
        m_drawn_area.max = Vector2(std::max(mouse.x, m_drag_start.x), std::max(mouse.y, m_drag_start.y));
    }
    if (!input.held) { m_is_dragging = false; }
}

void TerrainLandscaper::Deactivate()
{
    m_job.reset();
    m_preview_job.reset();
    m_is_dragging = false;
}

void TerrainLandscaper::Apply()
{
    static const int MAX_CELLS = 2048;
    static const float USUAL_CELL = 2.f; // The channels are a few of them wide

    const Area area = this->GetArea();
    const std::vector<Ogre::Terrain*> pages = GetPages();
    if (pages.empty() || !area.IsLargeEnough())
        return;

    const Vector2 size = area.GetSize();
    const float cell = std::max(PageGrid(pages.front()).spacing, std::min(USUAL_CELL, std::max(size.x, size.y) / 256.f));
    m_job = std::make_unique<Job>(this->GetSettings(), area, MAX_CELLS, cell);
}

bool TerrainLandscaper::IsApplied() const
{
    return m_applied_state != -1 && m_applied_state == m_history.GetStateId();
}

void TerrainLandscaper::Finish(Landscape const& landscape, Area const& area)
{
    if (this->IsApplied()) { undo(); } // Else one would stand on the other

    LandscapeGrid weight_grid;
    std::vector<float> weights;
    this->ComputeWeights(area, *std::max_element(landscape.heights.begin(), landscape.heights.end()), weight_grid, weights);

    // The valleys go where most of the ground is
    Terrain* terrain = App::GetGameContext()->GetTerrain().GetRef();
    std::vector<float> ground, lows;
    for (size_t i = 0; i < landscape.heights.size(); i += 1 + landscape.heights.size() / 20000)
    {
        const float x = landscape.grid.left + (i % landscape.grid.columns) * landscape.grid.cell;
        const float z = landscape.grid.top + (i / landscape.grid.columns) * landscape.grid.cell;
        ground.push_back(terrain->getHeightAt(x, z));
        lows.push_back(landscape.heights[i]);
    }
    std::nth_element(ground.begin(), ground.begin() + ground.size() / 2, ground.end());
    std::nth_element(lows.begin(), lows.begin() + lows.size() / 4, lows.end());
    const float usual_height = ground[ground.size() / 2];
    const float base = usual_height - std::min(lows[lows.size() / 4], usual_height); // Heights can't be negative

    const int old_state = m_history.GetStateId();
    m_history.BeginGroup();
    if (paints) { this->Paint(landscape, weight_grid, weights); }

    for (Ogre::Terrain* page : GetPages())
    {
        const PageGrid grid(page);
        std::vector<TerrainSculptor::Change> changes;
        const int first_column = std::max(0, static_cast<int>(std::ceil(grid.VertexX(area.min.x)))), last_column = std::min(grid.size - 1, static_cast<int>(grid.VertexX(area.max.x)));
        const int first_row = std::max(0, static_cast<int>(std::ceil(grid.VertexY(area.max.y)))), last_row = std::min(grid.size - 1, static_cast<int>(grid.VertexY(area.min.y)));
        for (int row = first_row; row <= last_row; row++)
        {
            for (int column = first_column; column <= last_column; column++)
            {
                const float x = grid.WorldX(column), z = grid.WorldZ(row);
                const float weight = SampleGrid(weight_grid, weights, x, z);
                if (weight <= 0.f)
                    continue;
                const float height = page->getHeightAtPoint(column, row);
                changes.push_back({ page, column, row, std::max(0.f, Math::lerp(height, base + landscape.GetHeight(x, z), weight)) });
            }
        }
        m_sculptor.ApplyChanges(changes);
    }
    const bool moves_objects = m_sculptor.move_objects;
    m_sculptor.move_objects = true; // Else they would be far below the ground
    m_sculptor.FinishShaping();
    m_sculptor.move_objects = moves_objects;
    m_history.EndGroup();
    if (m_history.GetStateId() != old_state) { m_applied_state = m_history.GetStateId(); }
    LiftPlayer();
}

void TerrainLandscaper::LiftPlayer()
{
    static const float CAMERA_HEIGHT = 5.f;

    Terrain* terrain = App::GetGameContext()->GetTerrain().GetRef();
    Ogre::SceneNode* camera = App::GetCameraManager()->GetCameraNode();
    Vector3 position = camera->getPosition();
    position.y = std::max(position.y, terrain->getHeightAt(position.x, position.z) + CAMERA_HEIGHT);
    camera->setPosition(position);
    if (Character* player = App::GetGameContext()->GetPlayerCharacter())
    {
        position = player->getPosition();
        const float ground = terrain->getHeightAt(position.x, position.z);
        if (position.y < ground && !player->GetActorCoupling()) { player->setPosition(Vector3(position.x, ground, position.z)); }
    }
}

// ------------------------------------
// What stays as it is

void TerrainLandscaper::ComputeWeights(Area const& area, float height, LandscapeGrid& grid, std::vector<float>& weights) const
{
    static const float MARGIN = 12.f; // Meters around what is built where nothing changes
    static const float MAX_DISTANCE = 1000.f;

    grid = MakeGrid(area, 1024, 2.f);
    std::vector<uint8_t> marks(grid.GetCount(), 0);
    this->MarkBuilt(grid, marks);
    std::vector<float> distances = ComputeDistances(grid, marks);
    for (float& distance : distances) { distance = std::min(distance, MAX_DISTANCE); }
    BlurGrid(grid, distances, 2); // The marks are as coarse as the grid, steps would show in the slopes

    // High mountains need more room to begin
    const float built_length = Math::Clamp(height * 0.55f, 30.f, 250.f);
    const Vector2 size = area.GetSize();
    const float edge_length = (area == GetMapArea()) ? 0.f : std::min(std::max(20.f, height * 0.8f), std::min(size.x, size.y) * 0.35f);
    weights.resize(grid.GetCount());
    for (size_t i = 0; i < weights.size(); i++)
    {
        const float x = grid.left + (i % grid.columns) * grid.cell, z = grid.top + (i / grid.columns) * grid.cell;
        weights[i] = Smooth((distances[i] - MARGIN) / built_length);
        if (edge_length > 0.f)
        {
            // Not along a straight line, and round at the corners
            const float stretch = (1.f + 0.45f * GetGroundNoise(x, z, edge_length)) / edge_length;
            weights[i] *= Smooth(std::min(x - area.min.x, area.max.x - x) * stretch) * Smooth(std::min(z - area.min.y, area.max.y - z) * stretch);
        }
    }
}

void TerrainLandscaper::MarkBuilt(LandscapeGrid const& grid, std::vector<uint8_t>& marks) const
{
    static const float START_RADIUS = 15.f;

    /// Calls `is_marked(x, z)` for the places in this part of the world
    auto mark = [&](Vector2 const& min, Vector2 const& max, auto is_marked)
    {
        const int first_column = std::max(0, static_cast<int>(std::floor((min.x - grid.left) / grid.cell)));
        const int last_column = std::min(grid.columns - 1, static_cast<int>(std::ceil((max.x - grid.left) / grid.cell)));
        const int first_row = std::max(0, static_cast<int>(std::floor((min.y - grid.top) / grid.cell)));
        const int last_row = std::min(grid.rows - 1, static_cast<int>(std::ceil((max.y - grid.top) / grid.cell)));
        for (int row = first_row; row <= last_row; row++)
        {
            for (int column = first_column; column <= last_column; column++)
            {
                uint8_t& place = marks[static_cast<size_t>(row) * grid.columns + column];
                if (!place && is_marked(grid.left + column * grid.cell, grid.top + row * grid.cell)) { place = 1; }
            }
        }
    };
    auto mark_circle = [&](Vector2 const& middle, float radius)
    {
        mark(middle - Vector2(radius), middle + Vector2(radius), [&](float x, float z) { return Vector2(x, z).distance(middle) <= radius; });
    };

    // The height where players start is in the map file, always
    Terrain* terrain = App::GetGameContext()->GetTerrain().GetRef();
    const Vector3 start = terrain->getSpawnPos();
    mark_circle(Vector2(start.x, start.z), START_RADIUS);
    if (!keeps_built)
        return;

    ProceduralManagerPtr roads = terrain->getProceduralManager();
    for (int i = 0; i < roads->getNumObjects(); i++)
    {
        for (TerrainRoadBuilder::Segment const& segment : TerrainRoadBuilder::GetSegments(roads->getObject(i)))
        {
            const Vector2 reach(segment.half_width + grid.cell);
            mark(Vector2(std::min(segment.start.x, segment.end.x), std::min(segment.start.z, segment.end.z)) - reach,
                Vector2(std::max(segment.start.x, segment.end.x), std::max(segment.start.z, segment.end.z)) + reach,
                [&](float x, float z) { return segment.GetDistance(x, z) <= grid.cell; });
        }
    }

    std::function<void(RiverShape const&)> mark_river = [&](RiverShape const& river)
    {
        for (RiverSection const& section : river.GetSections())
        {
            mark_circle(Vector2(section.position.x, section.position.z), std::max({ section.edge[0], section.edge[1], grid.cell }));
        }
        for (RiverShape const& arm : river.GetArms()) { mark_river(arm); }
    };
    for (TerrainRiverBuilder::RiverPtr const& water : m_river_builder.GetWaters())
    {
        if (water->state.shape) { mark_river(*water->state.shape); }
        if (water->state.lake && !water->state.lake->IsEmpty())
        {
            LakeShape const& lake = *water->state.lake;
            Vector2 min, max;
            lake.GetArea(min, max);
            mark(min, max, [&lake](float x, float z) { return lake.Locate(Vector2(x, z)).IsNear(); });
        }
    }

    const Vector2 half(grid.columns * grid.cell * 0.5f, grid.rows * grid.cell * 0.5f), corner(grid.left, grid.top);
    const Vector2 middle = corner + half;
    const RoadFootprint objects = TerrainTreePainter::GetObjectFootprint(Vector3(middle.x, 0.f, middle.y), half.length());
    const float clearance = std::min(grid.cell, RoadFootprint::MAX_CLEARANCE);
    mark(corner, corner + half * 2.f, [&](float x, float z) { return objects.Covers(x, z, clearance); });
}

// ------------------------------------
// Grounds

std::array<int, NUM_LANDSCAPE_GROUNDS> TerrainLandscaper::ChooseLayers(LandscapeKind kind)
{
    // The first one is the ground of the game; the others will do if a map doesn't have it
    static const std::array<std::vector<std::string>, NUM_LANDSCAPE_GROUNDS> NAMES = { {
        { "grass", "moss", "field", "forest" },
        { "drygrass", "field", "grass" },
        { "forest", "autumn", "moss", "dirt", "grass" },
        { "scree", "gravel", "pebbles", "rock", "stone", "cliff" },
        { "rock", "cliff", "stone", "mountain", "scree", "gravel" },
        { "snow", "ice" },
        { "sand", "desert", "beach", "dirt" },
        { "clay", "sand", "dirt", "mud" } } };

    const std::vector<LandscapeGround> grounds = GetLandscapeGrounds(kind);
    for (LandscapeGround ground : grounds)
    {
        const std::vector<GameGround> missing = m_painter.GetMissingGrounds();
        const auto found = std::find_if(missing.begin(), missing.end(),
            [ground](GameGround const& other) { return other.name == NAMES[static_cast<int>(ground)].front(); });
        if (found != missing.end()) { m_painter.AddGround(*found); }
    }

    std::vector<std::string> layers = m_painter.GetLayerNames();
    for (std::string& name : layers) { Ogre::StringUtil::toLowerCase(name); }
    auto is_named = [](std::string const& layer, std::string const& wanted)
    {
        const size_t position = layer.find(wanted);
        if (position == std::string::npos)
            return false;
        const std::string before = layer.substr(position - std::min<size_t>(position, 3), std::min<size_t>(position, 3));
        return before != "dry" && before != "wet"; // Other grounds: 'drygrass', 'wetsand'
    };
    std::array<int, NUM_LANDSCAPE_GROUNDS> chosen;
    chosen.fill(-1);
    for (LandscapeGround ground : grounds)
    {
        int& layer = chosen[static_cast<int>(ground)];
        for (std::string const& wanted : NAMES[static_cast<int>(ground)])
        {
            const auto found = std::find_if(layers.begin(), layers.end(), [&](std::string const& name) { return is_named(name, wanted); });
            if (found != layers.end())
            {
                layer = static_cast<int>(found - layers.begin());
                break;
            }
        }
    }
    return chosen;
}

void TerrainLandscaper::Paint(Landscape const& landscape, LandscapeGrid const& weight_grid, std::vector<float> const& weights)
{
    static const float SMALLEST_CHANGE = 0.002f; // Less can't be stored

    const int selected_layer = m_painter.layer;
    const std::array<int, NUM_LANDSCAPE_GROUNDS> layers = this->ChooseLayers(landscape.kind);
    m_painter.layer = selected_layer;
    if (std::all_of(layers.begin(), layers.end(), [](int layer) { return layer == -1; }))
        return;

    const Vector2 min(weight_grid.left, weight_grid.top), max = min + Vector2(weight_grid.columns - 1.f, weight_grid.rows - 1.f) * weight_grid.cell;
    for (Ogre::Terrain* page : GetPages())
    {
        const int num_layers = page->getLayerCount(), size = page->getLayerBlendMapSize();
        const float pixel = page->getWorldSize() / size;
        const float left = page->getPosition().x - page->getWorldSize() * 0.5f, top = page->getPosition().z - page->getWorldSize() * 0.5f;
        std::vector<float const*> maps(num_layers, nullptr);
        for (int i = 1; i < num_layers; i++) { maps[i] = page->getLayerBlendMap(static_cast<Ogre::uint8>(i))->getBlendPointer(); }

        TerrainPainter::Changes changes;
        std::vector<std::vector<TerrainPainter::Pixel>*> layer_changes(num_layers, nullptr);
        for (int i = 1; i < num_layers; i++) { layer_changes[i] = &changes[TerrainPainter::MapKey(page, i)]; }
        std::vector<float> shares(num_layers);
        for (int row = 0; row < size; row++)
        {
            for (int column = 0; column < size; column++)
            {
                const float x = left + (column + 0.5f) * pixel, z = top + (row + 0.5f) * pixel;
                if (x < min.x || x > max.x || z < min.y || z > max.y)
                    continue;
                const float weight = SampleGrid(weight_grid, weights, x, z);
                if (weight <= 0.f)
                    continue;

                // Each layer covers those below it
                const int index = row * size + column;
                float visible = 1.f;
                for (int i = num_layers - 1; i > 0; i--)
                {
                    shares[i] = visible * maps[i][index];
                    visible -= shares[i];
                }
                shares[0] = visible;

                std::array<float, NUM_LANDSCAPE_GROUNDS> wanted = {};
                float sum = 0.f;
                for (int ground = 0; ground < NUM_LANDSCAPE_GROUNDS; ground++)
                {
                    if (layers[ground] == -1 || layers[ground] >= num_layers)
                        continue;
                    wanted[ground] = weight * landscape.GetGroundShare(static_cast<LandscapeGround>(ground), x, z);
                    sum += wanted[ground];
                }
                for (float& share : shares) { share *= std::max(0.f, 1.f - sum); }
                for (int ground = 0; ground < NUM_LANDSCAPE_GROUNDS; ground++)
                {
                    if (wanted[ground] > 0.f) { shares[layers[ground]] += wanted[ground]; }
                }

                float below = shares[0];
                for (int i = 1; i < num_layers; i++)
                {
                    below += shares[i];
                    const float value = (below > 0.001f) ? Math::Clamp(shares[i] / below, 0.f, 1.f) : 0.f;
                    if (std::abs(value - maps[i][index]) > SMALLEST_CHANGE) { layer_changes[i]->push_back({ index, value }); }
                }
            }
        }
        m_painter.ApplyChanges(changes);
    }
}

// ------------------------------------
// Pictures

static TerrainLandscaper::Picture DrawPicture(Landscape const& landscape)
{
    TerrainLandscaper::Picture picture;
    picture.pixels = DrawLandscape(landscape);
    picture.width = landscape.grid.columns;
    picture.height = landscape.grid.rows;
    return picture;
}

TerrainLandscaper::Picture TerrainLandscaper::DrawKind(LandscapeKind kind)
{
    static const int SIZE = 72;

    const LandscapeSettings settings = LandscapeSettings::GetUsual(kind);
    Area area;
    area.max = Vector2(settings.width * 2.5f);
    const std::atomic<bool> is_cancelled(false);
    return DrawPicture(GenerateLandscape(settings, MakeGrid(area, SIZE, 0.f), is_cancelled));
}

static bool IsSame(LandscapeSettings const& a, LandscapeSettings const& b)
{
    return a.kind == b.kind && a.height == b.height && a.width == b.width && a.plains == b.plains && a.ridges == b.ridges
        && a.erosion == b.erosion && a.variant == b.variant;
}

TerrainLandscaper::Picture const& TerrainLandscaper::GetPreview()
{
    static const int SIZE = 176;

    if (m_preview_job && m_preview_job->IsReady())
    {
        const int id = m_preview.id + 1;
        m_preview = DrawPicture(m_preview_job->result.get());
        m_preview.id = id;
        m_preview_settings = m_preview_job->settings;
        m_preview_area = m_preview_job->area;
        m_preview_job.reset();
    }
    const Area area = this->GetArea();
    const bool is_current = m_preview.id > 0 && IsSame(m_preview_settings, this->GetSettings()) && m_preview_area == area;
    if (!is_current && !m_preview_job && area.IsLargeEnough()) // One after the other while a slider moves
    {
        m_preview_job = std::make_unique<Job>(this->GetSettings(), area, SIZE, 0.f);
    }
    return m_preview;
}
