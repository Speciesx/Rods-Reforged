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

#include "RiverWater.h"

#include "Application.h"

#include <OgreSimpleRenderable.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <unordered_map>

using namespace Ogre;
using namespace RoR;

static const uint64_t REBUILD_DELAY = 200;    //!< Milliseconds, while the ground is being shaped
static const int   CHUNK_SECTIONS = 40;
static const float COLUMN_WIDTH = 1.5f;      //!< Meters, across the river
static const float SHORE_STEP = 0.5f;        //!< The shore is looked for in such steps
static const float FADE_LENGTH = 4.f;        //!< At the source and the end
static const float JOIN_LENGTH = 3.f;        //!< In which a river goes over into another one, across
static const float MIN_MIX_LENGTH = 15.f, MAX_MIX_LENGTH = 60.f; //!< Same along the river, the wider the longer
static const float SEAM_FOAM = 0.35f;        //!< Where both currents meet it's like on this slope
static const float SEAM_WIDTH = 3.f;         //!< To both sides
static const float SEA_FADE_DEPTH = 0.7f;    //!< Part of the depth. A river turns into the sea where that much of it is above it
static const float MIN_SEA_FADE = 0.35f;     //!< Meters
static const float SEA_CALM_HEIGHT = 1.2f;   //!< Lower rivers would have the waves of the sea above their surface

static float Smooth(float value, float from, float to)
{
    const float t = Math::Clamp((value - from) / (to - from), 0.f, 1.f);
    return t * t * (3.f - 2.f * t);
}

struct RiverWater::Surface
{
    struct Row
    {
        Vector2              middle, flow; //!< X, Z. The flow has the length 1
        float                height = 0.f; //!< Of the water
        float                depth = 0.f;  //!< In the middle
        std::array<float, 2> shore = {};   //!< Meters, left and right
        std::array<bool, 2>  is_open = {}; //!< The water would run out there, the bank is too low
        float                slope = 0.f;  //!< Down, height per length
        float                fade = 1.f;
        float                mix = 1.f;    //!< How much of it is still there in another river
    };
    struct Vertex
    {
        Vector3f position;
        float    flow[4]; //!< X, Z in meters per second. Depth, below zero in the bank. How much of the water there is, 0 - 1
        float    look[4]; //!< Slope, foam, clarity, how rough the water is: like on this slope
    };

    std::vector<Row>    rows;
    std::vector<Vertex> vertices; //!< Row by row
    int                 columns = 0;
    std::unordered_map<int64_t, std::vector<int>> cells; //!< Rows in squares of the world, to find the nearest one

    static constexpr float CELL = 64.f;
    static int64_t GetCell(int x, int z) { return (static_cast<int64_t>(x) << 32) ^ static_cast<uint32_t>(z); }

    Surface(RiverCourse const& course, std::function<float(float, float)> const& get_ground);
    void  FadeOut(float sea_height);
    void  MixInto(Surface const* main_rivers, size_t num_main_rivers); //!< Before `MakeVertices()`, for all of them
    void  MakeVertices(RiverCourse const& course, std::function<float(float, float)> const& get_ground, std::vector<Surface> const& surfaces, size_t own_index);
    struct Inside
    {
        float share = 0.f; //!< 0 at the shore, 1 some meters into the water
        float mix = 0.f;   //!< Of the row there
        float seam = 0.f;  //!< 1 at the edge of this river, 0 some meters beside it
    };
    Inside Find(Vector2 const& place) const;
    static float GetSeam(float beside) { return Smooth(SEAM_WIDTH - std::abs(beside - JOIN_LENGTH * 0.5f), 0.f, SEAM_WIDTH); }
    float GetWidth(Row const& row) const { return row.shore[0] + row.shore[1]; }
};

RiverWater::Surface::Surface(RiverCourse const& course, std::function<float(float, float)> const& get_ground)
{
    for (RiverCourse::Section const& section : course.sections)
    {
        const Vector2 middle(section.surface.x, section.surface.z);
        if (!rows.empty() && rows.back().middle.squaredDistance(middle) < 0.01f)
            continue; // Has no direction

        Row row;
        row.middle = middle;
        row.height = section.surface.y;
        row.depth = std::max(row.height - get_ground(middle.x, middle.y), 0.3f);
        row.shore = section.reach;
        rows.push_back(row);
    }
    if (rows.size() < 2)
    {
        rows.clear();
        return;
    }

    static const int SLOPE_ROWS = 3; // To both sides, so that the look doesn't change from row to row
    const int last = static_cast<int>(rows.size()) - 1;
    for (int i = 0; i <= last; i++)
    {
        rows[i].flow = (rows[std::min(i + 1, last)].middle - rows[std::max(i - 1, 0)].middle).normalisedCopy();
        Row const& above = rows[std::max(i - SLOPE_ROWS, 0)];
        Row const& below = rows[std::min(i + SLOPE_ROWS, last)];
        rows[i].slope = std::max(0.f, above.height - below.height) / std::max(above.middle.distance(below.middle), 0.1f);
    }
    for (int i = 0; i <= last; i++)
    {
        Row& row = rows[i];
        Row const& before = rows[std::max(i - 1, 0)];
        Row const& after = rows[std::min(i + 1, last)];
        // On the inside of a bend, rows which are longer than its radius would cross each other
        const float turn = std::atan2(before.flow.crossProduct(after.flow), before.flow.dotProduct(after.flow));
        const float radius = before.middle.distance(after.middle) / std::max(std::abs(turn), 0.0001f);
        for (int side = 0; side < 2; side++)
        {
            const Vector2 outwards = Vector2(row.flow.y, -row.flow.x) * (side == 0 ? 1.f : -1.f);
            const bool is_inside = (turn > 0.f) == (side == 1);
            const float reach = is_inside ? std::min(row.shore[side], radius * 0.95f) : row.shore[side];
            float wet = 0.f; // The last place which is
            for (float distance = 0.f; distance <= reach; distance += SHORE_STEP)
            {
                const Vector2 place = row.middle + outwards * distance;
                if (get_ground(place.x, place.y) < row.height) { wet = distance; }
            }
            row.is_open[side] = wet + SHORE_STEP > row.shore[side];
            row.shore[side] = std::min(wet + 2.f * SHORE_STEP, std::max(reach, SHORE_STEP)); // Ends in the bank
        }
        cells[GetCell(static_cast<int>(std::floor(row.middle.x / CELL)), static_cast<int>(std::floor(row.middle.y / CELL)))].push_back(i);
    }

    float along = 0.f;
    for (int i = 0; i <= last; i++) // From the source
    {
        if (i > 0) { along += rows[i].middle.distance(rows[i - 1].middle); }
        rows[i].fade = Smooth(along, 0.f, FADE_LENGTH);
    }
    along = 0.f;
    for (int i = last; i >= 0; i--)
    {
        if (i < last) { along += rows[i].middle.distance(rows[i + 1].middle); }
        rows[i].fade *= Smooth(along, 0.f, FADE_LENGTH);
    }
}

void RiverWater::Surface::FadeOut(float sea_height)
{
    static const float ABOVE_SEA = 0.02f;

    for (Row& row : rows)
    {
        row.fade *= Smooth(row.height, sea_height + ABOVE_SEA, sea_height + std::max(row.depth * SEA_FADE_DEPTH, MIN_SEA_FADE));
        row.height = std::max(row.height, sea_height + ABOVE_SEA);
    }
}

RiverWater::Surface::Inside RiverWater::Surface::Find(Vector2 const& place) const
{
    const int x = static_cast<int>(std::floor(place.x / CELL)), z = static_cast<int>(std::floor(place.y / CELL));
    float nearest = std::numeric_limits<float>::max();
    Row const* found = nullptr;
    for (int i = 0; i < 9; i++)
    {
        const auto cell = cells.find(GetCell(x - 1 + i % 3, z - 1 + i / 3));
        if (cell == cells.end())
            continue;
        for (int index : cell->second)
        {
            const float distance = rows[index].middle.squaredDistance(place);
            if (distance < nearest)
            {
                nearest = distance;
                found = &rows[index];
            }
        }
    }
    if (found == nullptr)
        return Inside();

    const Vector2 offset = place - found->middle;
    const float across = found->flow.crossProduct(offset); // To the right
    const float beside = (across > 0.f) ? found->shore[1] - across : found->shore[0] + across;
    const float beyond = std::abs(found->flow.dotProduct(offset)) - 2.f; // The end of the river
    const float strength = found->fade * Smooth(-beyond, 0.f, 1.f);
    return { strength * Smooth(beside, 0.f, JOIN_LENGTH), found->mix, strength * GetSeam(beside) };
}

void RiverWater::Surface::MixInto(Surface const* main_rivers, size_t num_main_rivers)
{
    const int count = static_cast<int>(rows.size());
    std::vector<float> ways(count, 0.f); // In the other river, to where this one comes in or goes out
    for (int i = 0; i < count; i++)
    {
        for (size_t k = 0; k < num_main_rivers; k++)
        {
            if (main_rivers[k].Find(rows[i].middle).share > 0.1f) { ways[i] = std::numeric_limits<float>::max(); }
        }
    }
    for (int i = 1; i < count; i++) { ways[i] = std::min(ways[i], ways[i - 1] + rows[i].middle.distance(rows[i - 1].middle)); }
    for (int i = count - 2; i >= 0; i--) { ways[i] = std::min(ways[i], ways[i + 1] + rows[i].middle.distance(rows[i + 1].middle)); }
    for (int i = 0; i < count; i++)
    {
        rows[i].mix = 1.f - Smooth(ways[i], 0.f, Math::Clamp(this->GetWidth(rows[i]) * 4.f, MIN_MIX_LENGTH, MAX_MIX_LENGTH));
    }
}

void RiverWater::Surface::MakeVertices(RiverCourse const& course, std::function<float(float, float)> const& get_ground, std::vector<Surface> const& surfaces, size_t own_index)
{
    static const float SPEED_PER_SLOPE = 4.f; // Like in Manning's formula, with the root of the slope
    static const float MIN_SPEED = 0.15f;     // Part of it, where it's shallow

    float width = 0.f;
    for (Row const& row : rows) { width = std::max(width, this->GetWidth(row)); }
    columns = Math::Clamp(static_cast<int>(std::ceil(width / COLUMN_WIDTH)), 6, 40);

    vertices.reserve(rows.size() * (columns + 1));
    for (Row const& row : rows)
    {
        const float speed = course.speed * (0.7f + SPEED_PER_SLOPE * std::sqrt(row.slope));
        for (int column = 0; column <= columns; column++)
        {
            const float across = Math::lerp(-row.shore[0], row.shore[1], static_cast<float>(column) / columns);
            const Vector2 place = row.middle + Vector2(-row.flow.y, row.flow.x) * across;
            const float depth = row.height - get_ground(place.x, place.y);
            float fade = row.fade;
            for (int side = 0; side < 2; side++)
            {
                if (row.is_open[side] && column == (side == 0 ? 0 : columns)) { fade = 0.f; }
            }
            // Where rivers are at the same place, each one covers those before it, so their shares add up to one. Along the edge between them there is foam
            const float beside = std::min(row.shore[0] + across, row.shore[1] - across);
            const float own_share = Smooth(beside, 0.f, JOIN_LENGTH);
            float main_share = 0.f; // Of the rivers up to here
            float seam = 0.f;
            for (size_t i = 0; i < surfaces.size() && fade > 0.f; i++)
            {
                const Inside here = (i == own_index) ? Inside{ own_share * row.fade, row.mix, row.fade * GetSeam(beside) } : surfaces[i].Find(place);
                seam = std::max(seam, here.seam * here.mix * main_share);
                if (i == own_index)
                    fade *= 1.f - main_share * (1.f - here.mix * own_share);
                else if (i > own_index)
                    fade *= 1.f - here.share * (1.f - main_share * (1.f - here.mix));
                main_share = std::max(main_share, here.share);
            }

            const Vector2 flow = row.flow * speed * std::max(std::sqrt(Math::Clamp(depth / row.depth, 0.f, 1.f)), MIN_SPEED);
            vertices.push_back({ Vector3f(place.x, row.height, place.y), { flow.x, flow.y, depth, fade }, { row.slope, course.foam, course.clarity, std::max(row.slope, seam * SEAM_FOAM) } });
        }
    }
}

/// A piece of a river, so that only what is in the picture is drawn, and with the lamps around it
class RiverWater::Chunk: public SimpleRenderable
{
public:
    Chunk(SceneManager* scene_manager, std::vector<Surface::Vertex> vertices, int columns)
    {
        AxisAlignedBox box;
        for (Surface::Vertex const& vertex : vertices) { box.merge(Vector3(vertex.position)); }
        const Vector3 centre = box.getCenter();
        for (Surface::Vertex& vertex : vertices) { vertex.position = Vector3f(Vector3(vertex.position) - centre); }
        const Vector3 half_size = box.getHalfSize() + Vector3(0.f, 0.1f, 0.f);

        std::vector<uint32> indices;
        const uint32 row = static_cast<uint32>(columns) + 1;
        for (uint32 i = 0; i + row < vertices.size(); i++)
        {
            if (i % row == row - 1)
                continue;
            indices.insert(indices.end(), { i, i + 1, i + row, i + 1, i + row + 1, i + row });
        }

        m_vertex_data.reset(new VertexData());
        m_vertex_data->vertexCount = vertices.size();
        size_t offset = 0;
        VertexDeclaration* declaration = m_vertex_data->vertexDeclaration;
        offset += declaration->addElement(0, offset, VET_FLOAT3, VES_POSITION).getSize();
        offset += declaration->addElement(0, offset, VET_FLOAT4, VES_TEXTURE_COORDINATES, 0).getSize();
        declaration->addElement(0, offset, VET_FLOAT4, VES_TEXTURE_COORDINATES, 1);
        HardwareVertexBufferPtr vertex_buffer = HardwareBufferManager::getSingleton().createVertexBuffer(
            sizeof(Surface::Vertex), vertices.size(), HBU_GPU_ONLY);
        vertex_buffer->writeData(0, vertex_buffer->getSizeInBytes(), vertices.data(), true);
        m_vertex_data->vertexBufferBinding->setBinding(0, vertex_buffer);

        m_index_data.reset(new IndexData());
        m_index_data->indexCount = indices.size();
        m_index_data->indexBuffer = HardwareBufferManager::getSingleton().createIndexBuffer(HardwareIndexBuffer::IT_32BIT, indices.size(), HBU_GPU_ONLY);
        m_index_data->indexBuffer->writeData(0, m_index_data->indexBuffer->getSizeInBytes(), indices.data(), true);

        mRenderOp.operationType = RenderOperation::OT_TRIANGLE_LIST;
        mRenderOp.useIndexes = true;
        mRenderOp.vertexData = m_vertex_data.get();
        mRenderOp.indexData = m_index_data.get();
        this->setBoundingBox(AxisAlignedBox(-half_size, half_size));
        this->setCastShadows(false);
        this->setQueryFlags(0);
        this->setVisibilityFlags(WATER_SURFACE);

        m_node = scene_manager->getRootSceneNode()->createChildSceneNode(centre);
        m_node->attachObject(this);
    }

    ~Chunk() override
    {
        m_node->detachAllObjects();
        m_node->getCreator()->destroySceneNode(m_node);
    }

    Real getBoundingRadius() const override { return mBox.getHalfSize().length(); }
    Real getSquaredViewDepth(const Camera* camera) const override
    {
        return this->getWorldBoundingBox().squaredDistance(camera->getDerivedPosition());
    }

private:
    std::unique_ptr<VertexData> m_vertex_data;
    std::unique_ptr<IndexData>  m_index_data;
    SceneNode*                  m_node = nullptr;
};

RiverWater::RiverWater(SceneManager* scene_manager): m_scene_manager(scene_manager)
{
}

RiverWater::~RiverWater() = default;

void RiverWater::NotifyHeightsEdited()
{
    m_is_outdated = true;
    m_rebuild_time = Root::getSingleton().getTimer()->getMilliseconds() + REBUILD_DELAY;
}

bool RiverWater::NeedsRebuild(float sea_height) const
{
    return (m_is_outdated || (sea_height != m_sea_height && !m_courses.empty()))
        && Root::getSingleton().getTimer()->getMilliseconds() >= m_rebuild_time;
}

void RiverWater::Update(Scene const& scene)
{
    if (this->NeedsRebuild(scene.sea_height))
    {
        this->Rebuild(scene);
    }
    if (m_chunks.empty())
        return;

    MaterialPtr material = MaterialManager::getSingleton().getByName(scene.sky ? "RoR/River" : "RoR/RiverWithoutSky");
    material->load();
    Pass* pass = material->getTechnique(0)->getPass(0);
    if (scene.sky && pass->getTextureUnitState(1)->_getTexturePtr() != scene.sky)
    {
        pass->getTextureUnitState(1)->setTexture(scene.sky);
    }
    GpuProgramParametersSharedPtr params = pass->getFragmentProgramParameters();
    params->setNamedConstant("waterColour", Vector4(scene.water_colour.x, scene.water_colour.y, scene.water_colour.z, 1.f));
    if (!scene.sky)
    {
        params->setNamedConstant("skyColour", scene.sky_colour);
    }
    for (std::unique_ptr<Chunk>& chunk : m_chunks)
    {
        if (chunk->getMaterial() != material) { chunk->setMaterial(material); }
    }
}

void RiverWater::Rebuild(Scene const& scene)
{
    m_chunks.clear();
    m_wave_scale = WaveScaleMap();
    m_is_outdated = false;
    m_sea_height = scene.sea_height;

    std::vector<Surface> surfaces;
    for (RiverCourse const& course : m_courses) { surfaces.emplace_back(course, scene.get_ground); }
    this->CalmSea(surfaces, scene.sea_height);

    for (size_t i = 0; i < surfaces.size(); i++)
    {
        surfaces[i].FadeOut(scene.sea_height);
        surfaces[i].MixInto(surfaces.data(), i); // Those which flow into another one come after it
    }
    for (size_t i = 0; i < surfaces.size(); i++)
    {
        surfaces[i].MakeVertices(m_courses[i], scene.get_ground, surfaces, i);
        this->AddChunks(surfaces[i]);
    }
}

void RiverWater::AddChunks(Surface const& surface)
{
    const int row = surface.columns + 1;
    const int last = static_cast<int>(surface.rows.size()) - 1;
    for (int start = 0; start < last; start += CHUNK_SECTIONS)
    {
        const auto begin = surface.vertices.begin() + start * row;
        const auto end = surface.vertices.begin() + (std::min(start + CHUNK_SECTIONS, last) + 1) * row;
        if (std::any_of(begin, end, [](Surface::Vertex const& vertex) { return vertex.flow[3] > 0.f && vertex.flow[2] > 0.f; }))
        {
            m_chunks.push_back(std::make_unique<Chunk>(m_scene_manager, std::vector<Surface::Vertex>(begin, end), surface.columns));
        }
    }
}

void RiverWater::CalmSea(std::vector<Surface> const& surfaces, float sea_height)
{
    static const float CALM_MARGIN = 3.f, WAVES_BEGIN = 2.5f; // Meters beside the river, and up to how many times that far it's calmer
    static const float MIN_CELL = 4.f;
    static const int   MAX_CELLS = 512;

    struct Circle { Vector2 centre; float radius; };
    std::vector<Circle> circles;
    Vector2 min(std::numeric_limits<float>::max()), max(-std::numeric_limits<float>::max());
    for (Surface const& surface : surfaces)
    {
        for (size_t i = 0; i < surface.rows.size(); i++)
        {
            Surface::Row const& row = surface.rows[i];
            if (row.height < sea_height || row.height > sea_height + std::max(row.depth, SEA_CALM_HEIGHT))
                continue;
            const Circle circle = { row.middle, std::max(row.shore[0], row.shore[1]) + CALM_MARGIN };
            if (!circles.empty() && circles.back().centre.distance(circle.centre) < circle.radius * 0.3f && i + 1 < surface.rows.size())
                continue;
            circles.push_back(circle);
            const Vector2 reach(circle.radius * WAVES_BEGIN);
            min.makeFloor(circle.centre - reach);
            max.makeCeil(circle.centre + reach);
        }
    }
    if (circles.empty())
        return;

    WaveScaleMap& map = m_wave_scale;
    map.min = min;
    map.cell = std::max(MIN_CELL, std::max(max.x - min.x, max.y - min.y) / MAX_CELLS);
    map.columns = static_cast<int>(std::ceil((max.x - min.x) / map.cell)) + 1;
    map.rows = static_cast<int>(std::ceil((max.y - min.y) / map.cell)) + 1;
    map.values.assign(static_cast<size_t>(map.columns) * map.rows, 1.f);
    for (Circle const& circle : circles)
    {
        const float reach = circle.radius * WAVES_BEGIN;
        const Vector2 first = (circle.centre - Vector2(reach) - min) / map.cell, last = (circle.centre + Vector2(reach) - min) / map.cell;
        for (int row = std::max(0, static_cast<int>(first.y)); row <= std::min(map.rows - 1, static_cast<int>(last.y) + 1); row++)
        {
            for (int column = std::max(0, static_cast<int>(first.x)); column <= std::min(map.columns - 1, static_cast<int>(last.x) + 1); column++)
            {
                float& value = map.values[static_cast<size_t>(row) * map.columns + column];
                const float distance = (min + Vector2(static_cast<float>(column), static_cast<float>(row)) * map.cell).distance(circle.centre);
                value = std::min(value, Smooth(distance, circle.radius, reach));
            }
        }
    }
}

float RiverWater::GetWaveScale(float x, float z) const
{
    WaveScaleMap const& map = m_wave_scale;
    const float column = (x - map.min.x) / map.cell, row = (z - map.min.y) / map.cell;
    if (!(column >= 0.f && row >= 0.f && column < map.columns - 1 && row < map.rows - 1)) // Also if there is none
        return 1.f;

    const int c = static_cast<int>(column), r = static_cast<int>(row);
    float const* value = &map.values[static_cast<size_t>(r) * map.columns + c];
    return Math::lerp(Math::lerp(value[0], value[1], column - c), Math::lerp(value[map.columns], value[map.columns + 1], column - c), row - r);
}
