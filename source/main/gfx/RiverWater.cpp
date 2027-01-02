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
#include "GroundDepth.h"

#include <OgreSimpleRenderable.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <utility>

using namespace Ogre;
using namespace RoR;

static const uint64_t REBUILD_DELAY = 200;    //!< Milliseconds, while the ground is being shaped
static const int   CHUNK_CELLS = 32;
static const int   ROW = CHUNK_CELLS + 1;    //!< Corners of them
static const int   DRAWN_SQUARES = 8;        //!< So many in a row are drawn at once. With single ones there are hundreds of draw calls
static const float MIN_CELL = 1.f, MAX_CELL = 2.f; //!< Meters. Large when there is a lot of water ...
static const float MAX_VERTICES = 250000.f;  //!< ... more than this
static const float BANK_MARGIN = 2.5f;       //!< Meters. The water goes on into the bank, so that the shore isn't seen at its edge
static const float SHORE_STEP = 0.5f;        //!< The shore is looked for in such steps
static const float FADE_LENGTH = 4.f;        //!< At the source and the end
static const float JOIN_LENGTH = 3.f;        //!< Meters. In which a river goes over into another one, across
static const float MIN_MIX_LENGTH = 15.f, MAX_MIX_LENGTH = 60.f; //!< Same along the river, the wider the longer
static const float SEAM_FOAM = 0.35f;        //!< Where both currents meet it's like on this slope
static const float SEAM_WIDTH = 3.f;         //!< To both sides
static const float SEA_FADE_DEPTH = 0.7f;    //!< Part of the depth. A river turns into the sea where that much of it is above it
static const float MIN_SEA_FADE = 0.35f;     //!< Meters
static const float MIN_DRIFT = 0.1f, MAX_DRIFT = 1.6f; //!< Meters per second, of the waves on a lake
static const Vector2 WIND(0.8f, 0.6f);
static const float LAKE_FOAM = 0.4f;
static const float SEA_CALM_HEIGHT = 1.2f;   //!< Lower rivers would have the waves of the sea above their surface

static float Smooth(float value, float from, float to)
{
    const float t = Math::Clamp((value - from) / (to - from), 0.f, 1.f);
    return t * t * (3.f - 2.f * t);
}

struct RiverWater::Vertex
{
    Vector3f position;
    float    flow[4]; //!< X, Z in meters per second. Depth, below zero in the bank. How much of the water there is, 0 - 1
    float    look[4]; //!< Slope, foam, clarity, how rough the water is: like on this slope
    float    tint[4]; //!< See `RiverWater::Place`
};

static Vector4 GetTint(WaterColour const& colour)
{
    return colour.is_own ? Vector4(colour.red, colour.green, colour.blue, 1.f) : Vector4::ZERO;
}

struct RiverWater::Surface
{
    struct Row
    {
        Vector2              middle, flow; //!< X, Z. The flow has the length 1
        float                height = 0.f; //!< Of the water
        float                depth = 0.f;  //!< In the middle
        std::array<float, 2> shore = {};   //!< Meters, left and right
        std::array<float, 2> open = {};    //!< 1: the water would run out there, the bank is too low
        float                slope = 0.f;  //!< Down, height per length
        float                fade = 1.f;
        float                mix = 1.f;    //!< How much of it is still there in another river
    };

    struct Place
    {
        float   beside = -std::numeric_limits<float>::max(); //!< Meters to the shore, below zero beyond it
        Vector2 flow = Vector2::ZERO;
        float   height = 0.f, depth = 0.f, slope = 0.f;
        float   cover = 0.f; //!< 1 where this river has water. Also in its banks
        float   share = 0.f; //!< 0 at the shore, 1 some meters into the water
        float   mix = 0.f;
        float   seam = 0.f;  //!< 1 at the edge of this river, 0 some meters beside it
    };
    struct Area { Vector2 min, max; }; //!< X, Z

    float             speed = 0.f, clarity = 1.f, foam = 0.f; //!< See `RiverWaterSettings`
    Vector4           tint = Vector4::ZERO;
    std::vector<Row>  rows;
    std::vector<Area> areas; //!< Of `AREA_ROWS` rows each, so that the nearest ones are found quickly

    ShoreLine         shore;            //!< Of a lake, it has no rows
    float             lake_height = 0.f;
    bool              is_below_sea = false;
    Vector2           drift = Vector2::ZERO; //!< Of its waves

    static const int AREA_ROWS = 32;

    Surface(RiverCourse const& course, std::function<float(float, float)> const& get_ground);
    explicit Surface(LakeWater const& lake);
    bool  IsLake() const { return !shore.GetPoints().empty(); }
    void  FadeOut(float sea_height);
    void  MixInto(std::vector<Surface> const& surfaces, size_t own_index); //!< Those before it are the rivers into which it may flow
    Place Locate(Vector2 const& place) const;
    float GetWidth(Row const& row) const { return row.shore[0] + row.shore[1]; }
    float GetSize() const; //!< Square meters
};

RiverWater::Surface::Surface(LakeWater const& lake):
    clarity(lake.clarity), foam(LAKE_FOAM), tint(GetTint(lake.colour)), shore(lake.shore), lake_height(lake.height),
    drift(WIND * Math::lerp(MIN_DRIFT, MAX_DRIFT, Math::Clamp(lake.waves, 0.f, 1.f)))
{
    if (this->IsLake()) { areas.push_back({ shore.GetMin() - Vector2(BANK_MARGIN), shore.GetMax() + Vector2(BANK_MARGIN) }); }
}

RiverWater::Surface::Surface(RiverCourse const& course, std::function<float(float, float)> const& get_ground):
    speed(course.speed), clarity(course.clarity), foam(course.foam), tint(GetTint(course.colour))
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
        for (int side = 0; side < 2; side++)
        {
            const Vector2 outwards = Vector2(row.flow.y, -row.flow.x) * (side == 0 ? 1.f : -1.f);
            const float reach = row.shore[side];
            float wet = 0.f; // The last place which is
            for (float distance = 0.f; distance <= reach; distance += SHORE_STEP)
            {
                const Vector2 place = row.middle + outwards * distance;
                if (get_ground(place.x, place.y) < row.height) { wet = distance; }
            }
            row.open[side] = (wet + SHORE_STEP > reach) ? 1.f : 0.f;
            row.shore[side] = std::max(wet, SHORE_STEP);
        }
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

    for (int start = 0; start < last; start += AREA_ROWS)
    {
        Area area = { Vector2(std::numeric_limits<float>::max()), Vector2(-std::numeric_limits<float>::max()) };
        for (int i = start; i <= std::min(start + AREA_ROWS, last); i++)
        {
            const Vector2 reach(std::max(rows[i].shore[0], rows[i].shore[1]) + BANK_MARGIN);
            area.min.makeFloor(rows[i].middle - reach);
            area.max.makeCeil(rows[i].middle + reach);
        }
        areas.push_back(area);
    }
}

void RiverWater::Surface::FadeOut(float sea_height)
{
    static const float ABOVE_SEA = 0.02f;

    is_below_sea = lake_height < sea_height + ABOVE_SEA;
    for (Row& row : rows)
    {
        row.fade *= Smooth(row.height, sea_height + ABOVE_SEA, sea_height + std::max(row.depth * SEA_FADE_DEPTH, MIN_SEA_FADE));
        row.height = std::max(row.height, sea_height + ABOVE_SEA);
    }
}

RiverWater::Surface::Place RiverWater::Surface::Locate(Vector2 const& place) const
{
    static const float OPEN_LENGTH = 2.f; // In which it ends where there is no bank

    if (this->IsLake())
    {
        Place lake;
        lake.beside = -shore.Locate(place, JOIN_LENGTH * 2.f).beside;
        if (is_below_sea || lake.beside < -BANK_MARGIN)
            return Place();
        lake.flow = drift;
        lake.height = lake_height;
        lake.cover = 1.f;
        lake.share = Smooth(lake.beside, 0.f, JOIN_LENGTH);
        return lake;
    }

    float nearest = std::numeric_limits<float>::max();
    int found = -1;
    float part = 0.f;
    for (size_t k = 0; k < areas.size(); k++)
    {
        if (place.x < areas[k].min.x || place.y < areas[k].min.y || place.x > areas[k].max.x || place.y > areas[k].max.y)
            continue;

        const int start = static_cast<int>(k) * AREA_ROWS;
        const int end = std::min(start + AREA_ROWS, static_cast<int>(rows.size()) - 1);
        for (int i = start; i < end; i++)
        {
            const Vector2 way = rows[i + 1].middle - rows[i].middle;
            const float along = Math::Clamp((place - rows[i].middle).dotProduct(way) / way.squaredLength(), 0.f, 1.f);
            const float distance = (rows[i].middle + way * along).squaredDistance(place);
            if (distance < nearest)
            {
                nearest = distance;
                found = i;
                part = along;
            }
        }
    }
    Place result;
    if (found < 0)
        return result;

    Row const& a = rows[found];
    Row const& b = rows[found + 1];
    result.flow = Math::lerp(a.flow, b.flow, part).normalisedCopy();
    const int side = result.flow.crossProduct(place - Math::lerp(a.middle, b.middle, part)) > 0.f ? 1 : 0;
    result.beside = Math::lerp(a.shore[side], b.shore[side], part) - std::sqrt(nearest);
    if (result.beside < -BANK_MARGIN)
        return Place();

    result.height = Math::lerp(a.height, b.height, part);
    result.depth = Math::lerp(a.depth, b.depth, part);
    result.slope = Math::lerp(a.slope, b.slope, part);
    result.mix = Math::lerp(a.mix, b.mix, part);
    const float fade = Math::lerp(a.fade, b.fade, part);
    result.cover = fade * Math::lerp(1.f, Smooth(result.beside, -OPEN_LENGTH, 0.f), Math::lerp(a.open[side], b.open[side], part));
    result.share = fade * Smooth(result.beside, 0.f, JOIN_LENGTH);
    result.seam = fade * Smooth(SEAM_WIDTH - std::abs(result.beside - JOIN_LENGTH * 0.5f), 0.f, SEAM_WIDTH);
    return result;
}

float RiverWater::Surface::GetSize() const
{
    float size = shore.GetSize();
    for (size_t i = 1; i < rows.size(); i++) { size += rows[i].middle.distance(rows[i - 1].middle) * (this->GetWidth(rows[i]) + 2.f * BANK_MARGIN); }
    return size;
}

void RiverWater::Surface::MixInto(std::vector<Surface> const& surfaces, size_t own_index)
{
    const int count = static_cast<int>(rows.size());
    std::vector<float> ways(count, 0.f); // In the other river, to where this one comes in or goes out
    for (int i = 0; i < count; i++)
    {
        for (size_t k = 0; k < own_index; k++)
        {
            if (surfaces[k].Locate(rows[i].middle).share > 0.1f) { ways[i] = std::numeric_limits<float>::max(); }
        }
    }
    for (int i = 1; i < count; i++) { ways[i] = std::min(ways[i], ways[i - 1] + rows[i].middle.distance(rows[i - 1].middle)); }
    for (int i = count - 2; i >= 0; i--) { ways[i] = std::min(ways[i], ways[i + 1] + rows[i].middle.distance(rows[i + 1].middle)); }
    for (int i = 0; i < count; i++)
    {
        rows[i].mix = 1.f - Smooth(ways[i], 0.f, Math::Clamp(this->GetWidth(rows[i]) * 4.f, MIN_MIX_LENGTH, MAX_MIX_LENGTH));
    }
}

/// All rivers together are one surface. So there are no two waters above each other where they meet, and no gaps
RiverWater::Vertex RiverWater::MakeVertex(Vector2 const& place, std::vector<Surface> const& surfaces, std::vector<size_t> const& near_surfaces, Scene const& scene, Vector2& current)
{
    static const float SPEED_PER_SLOPE = 4.f; // Like in Manning's formula, with the root of the slope
    static const float MIN_SPEED = 0.15f;     // Part of it, where it's shallow
    static const float NOT_HERE = -1.f;       // As depth

    const float ground = scene.get_ground(place.x, place.y);
    float cover = 0.f;      // Of the rivers up to here
    float main_share = 0.f;
    float seam = 0.f;
    float height = 0.f, slope = 0.f, foam = 0.f, clarity = 0.f;
    Vector4 tint = Vector4::ZERO;
    bool is_beyond_bank = true;
    Vector2 flow = Vector2::ZERO;
    current = Vector2::ZERO;
    for (size_t index : near_surfaces) // Each one covers those before it
    {
        const Surface::Place here = surfaces[index].Locate(place);
        if (here.cover <= 0.f)
            continue;

        Surface const& surface = surfaces[index];
        const float speed = surface.IsLake() ? 1.f : surface.speed * (0.7f + SPEED_PER_SLOPE * std::sqrt(here.slope))
            * std::max(std::sqrt(Math::Clamp((here.height - ground) / here.depth, 0.f, 1.f)), MIN_SPEED);
        const float strength = here.cover * (1.f - main_share * (1.f - here.mix * Smooth(here.beside, 0.f, JOIN_LENGTH)));
        const float part = strength / std::max(strength + cover * (1.f - strength), 0.0001f);
        height = Math::lerp(height, here.height, part);
        slope = Math::lerp(slope, here.slope, part);
        foam = Math::lerp(foam, surface.foam, part);
        clarity = Math::lerp(clarity, surface.clarity, part);
        tint = Math::lerp(tint, surface.tint, part);
        flow = Math::lerp(flow, here.flow * speed, part);
        current = Math::lerp(current, surface.IsLake() ? Vector2::ZERO : here.flow * speed, part);
        seam = std::max(seam, here.seam * here.mix * main_share);
        main_share = std::max(main_share, here.share);
        cover = 1.f - (1.f - cover) * (1.f - here.cover);
        is_beyond_bank = is_beyond_bank && here.beside < -SHORE_STEP;
    }
    float depth = height - ground;
    if (is_beyond_bank && depth > 0.f) // Behind the bank, the ground may be lower than the water
    {
        cover = 0.f;
    }
    if (cover <= 0.f)
    {
        depth = NOT_HERE;
        height = ground;
    }
    return { Vector3f(place.x, height, place.y), { flow.x, flow.y, depth, cover }, { slope, foam, clarity, std::max(slope, seam * SEAM_FOAM) },
        { tint.x, tint.y, tint.z, tint.w } };
}

/// A piece of the water, several squares, so that only what is in the picture is drawn, and with the lamps around it
class RiverWater::Chunk: public SimpleRenderable
{
public:
    Chunk(SceneManager* scene_manager, std::vector<Vertex> vertices, std::vector<uint32_t> const& indices)
    {
        AxisAlignedBox box;
        for (Vertex const& vertex : vertices) { box.merge(Vector3(vertex.position)); }
        const Vector3 centre = box.getCenter();
        for (Vertex& vertex : vertices) { vertex.position = Vector3f(Vector3(vertex.position) - centre); }
        const Vector3 half_size = box.getHalfSize() + Vector3(0.f, 0.1f, 0.f);

        m_vertex_data.reset(new VertexData());
        m_vertex_data->vertexCount = vertices.size();
        size_t offset = 0;
        VertexDeclaration* declaration = m_vertex_data->vertexDeclaration;
        offset += declaration->addElement(0, offset, VET_FLOAT3, VES_POSITION).getSize();
        offset += declaration->addElement(0, offset, VET_FLOAT4, VES_TEXTURE_COORDINATES, 0).getSize();
        offset += declaration->addElement(0, offset, VET_FLOAT4, VES_TEXTURE_COORDINATES, 1).getSize();
        declaration->addElement(0, offset, VET_FLOAT4, VES_TEXTURE_COORDINATES, 2);
        HardwareVertexBufferPtr vertex_buffer = HardwareBufferManager::getSingleton().createVertexBuffer(
            sizeof(Vertex), vertices.size(), HBU_GPU_ONLY);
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
    return (m_is_outdated || (sea_height != m_sea_height && !m_water.IsEmpty()))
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
    KeepGroundBehindObjects(*material);
    Pass* pass = material->getTechnique(0)->getPass(0);
    if (scene.sky && pass->getTextureUnitState(1)->_getTexturePtr() != scene.sky)
    {
        pass->getTextureUnitState(1)->setTexture(scene.sky);
    }
    GpuProgramParametersSharedPtr params = pass->getFragmentProgramParameters();
    params->setNamedConstant("waterColour", Vector4(scene.water_colour.x, scene.water_colour.y, scene.water_colour.z, scene.water_brightness));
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
    m_square_map = SquareMap();
    m_squares.clear();
    m_is_outdated = false;
    m_sea_height = scene.sea_height;

    std::vector<Surface> surfaces;
    for (LakeWater const& lake : m_water.lakes) { surfaces.emplace_back(lake); }
    for (RiverCourse const& course : m_water.rivers) { surfaces.emplace_back(course, scene.get_ground); }
    this->CalmSea(surfaces, scene.sea_height);

    for (size_t i = 0; i < surfaces.size(); i++)
    {
        surfaces[i].FadeOut(scene.sea_height);
        surfaces[i].MixInto(surfaces, i); // Those which flow into another one come after it
    }
    this->MakeChunks(surfaces, scene);
}

void RiverWater::MakeChunks(std::vector<Surface> const& surfaces, Scene const& scene)
{
    float size = 0.f;
    for (Surface const& surface : surfaces) { size += surface.GetSize(); }
    const float cell = Math::Clamp(std::sqrt(size / MAX_VERTICES), MIN_CELL, MAX_CELL);
    const float chunk_size = cell * CHUNK_CELLS;

    std::map<std::pair<int, int>, std::vector<size_t>> squares; // Column, row: the rivers there, in their order
    for (size_t index = 0; index < surfaces.size(); index++)
    {
        for (Surface::Area const& area : surfaces[index].areas)
        {
            const Vector2 first = area.min / chunk_size, last = area.max / chunk_size;
            for (int row = static_cast<int>(std::floor(first.y)); row <= static_cast<int>(std::floor(last.y)); row++)
            {
                for (int column = static_cast<int>(std::floor(first.x)); column <= static_cast<int>(std::floor(last.x)); column++)
                {
                    const Vector2 centre = Vector2(static_cast<float>(column) + 0.5f, static_cast<float>(row) + 0.5f) * chunk_size;
                    if (surfaces[index].IsLake() && surfaces[index].shore.Locate(centre, chunk_size).beside > chunk_size * 0.75f + BANK_MARGIN)
                        continue;
                    std::vector<size_t>& here = squares[{ column, row }];
                    if (here.empty() || here.back() != index) { here.push_back(index); }
                }
            }
        }
    }

    if (squares.empty())
        return;

    SquareMap& map = m_square_map;
    map.cell = cell;
    map.first_column = squares.begin()->first.first; // They are sorted by it
    map.columns = squares.rbegin()->first.first - map.first_column + 1;
    const auto rows = std::minmax_element(squares.begin(), squares.end(), [](auto const& a, auto const& b) { return a.first.second < b.first.second; });
    map.first_row = rows.first->first.second;
    map.rows = rows.second->first.second - map.first_row + 1;
    map.numbers.assign(static_cast<size_t>(map.columns) * map.rows, -1);

    struct Piece
    {
        std::vector<Vertex>   vertices;
        std::vector<uint32_t> indices;
    };
    std::map<std::pair<int, int>, Piece> pieces;

    for (auto const& square : squares)
    {
        std::vector<Vertex> grid;
        std::vector<Vector2> currents;
        grid.reserve(ROW * ROW);
        currents.reserve(ROW * ROW);
        for (int i = 0; i < ROW * ROW; i++) // Whole numbers, so that the edges of the squares fit together
        {
            const Vector2 place(static_cast<float>(square.first.first * CHUNK_CELLS + i % ROW), static_cast<float>(square.first.second * CHUNK_CELLS + i / ROW));
            Vector2 current;
            grid.push_back(MakeVertex(place * cell, surfaces, square.second, scene, current));
            currents.push_back(current);
        }
        this->AddSquare(square.first.first, square.first.second, grid, currents, scene);

        // Only the triangles with water
        const float column = static_cast<float>(square.first.first), row = static_cast<float>(square.first.second);
        Piece& piece = pieces[{ Math::IFloor(column / DRAWN_SQUARES), Math::IFloor(row / DRAWN_SQUARES) }];
        std::vector<Vertex>& vertices = piece.vertices;
        std::vector<uint32_t>& indices = piece.indices;
        std::vector<int> numbers(grid.size(), -1);
        for (int i = 0; i < CHUNK_CELLS * CHUNK_CELLS; i++)
        {
            const int corner = i / CHUNK_CELLS * ROW + i % CHUNK_CELLS;
            for (std::array<int, 3> const& triangle : { std::array<int, 3>{ corner, corner + ROW, corner + 1 }, std::array<int, 3>{ corner + 1, corner + ROW, corner + ROW + 1 } })
            {
                if (std::none_of(triangle.begin(), triangle.end(), [&grid](int v) { return grid[v].flow[2] > 0.f && grid[v].flow[3] > 0.f; }))
                    continue;

                float height = -std::numeric_limits<float>::max();
                for (int v : triangle) { if (grid[v].flow[3] > 0.f) { height = std::max(height, grid[v].position.y); } }
                for (int v : triangle)
                {
                    if (numbers[v] < 0)
                    {
                        numbers[v] = static_cast<int>(vertices.size());
                        vertices.push_back(grid[v]);
                        if (grid[v].flow[3] <= 0.f) { vertices.back().position.y = height; } // It's beside the river
                    }
                    indices.push_back(static_cast<uint32_t>(numbers[v]));
                }
            }
        }
    }

    for (auto& piece : pieces)
    {
        if (!piece.second.indices.empty())
        {
            m_chunks.push_back(std::make_unique<Chunk>(m_scene_manager, std::move(piece.second.vertices), piece.second.indices));
        }
    }
}

void RiverWater::CalmSea(std::vector<Surface> const& surfaces, float sea_height)
{
    static const float CALM_MARGIN = 3.f, WAVES_BEGIN = 2.5f; // Meters beside the river, and up to how many times that far it's calmer
    static const float MAX_CALM_LENGTH = 100.f; // Around a large lake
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
        if (surface.IsLake() && surface.lake_height >= sea_height && surface.lake_height < sea_height + SEA_CALM_HEIGHT)
        {
            const Circle circle = { (surface.shore.GetMin() + surface.shore.GetMax()) * 0.5f, surface.shore.GetMin().distance(surface.shore.GetMax()) * 0.5f + CALM_MARGIN };
            circles.push_back(circle);
            const Vector2 reach(circle.radius + std::min(circle.radius * (WAVES_BEGIN - 1.f), MAX_CALM_LENGTH));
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
        const float reach = circle.radius + std::min(circle.radius * (WAVES_BEGIN - 1.f), MAX_CALM_LENGTH);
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

void RiverWater::AddSquare(int column, int row, std::vector<Vertex> const& grid, std::vector<Vector2> const& currents, Scene const& scene)
{
    std::vector<Sample> samples;
    samples.reserve(grid.size());
    for (size_t i = 0; i < grid.size(); i++)
    {
        Vertex const& vertex = grid[i];
        Sample sample;
        sample.height = vertex.position.y;
        sample.ground = scene.get_ground(vertex.position.x, vertex.position.z);
        sample.cover = vertex.flow[3];
        sample.clarity = vertex.look[2];
        sample.tint = Vector4(vertex.tint);
        sample.current = Vector3(currents[i].x, -vertex.look[0] * currents[i].length(), currents[i].y) * sample.cover;
        samples.push_back(sample);
    }
    m_square_map.numbers[static_cast<size_t>(row - m_square_map.first_row) * m_square_map.columns + column - m_square_map.first_column] = static_cast<int>(m_squares.size());
    m_squares.push_back(std::move(samples));
}

RiverWater::Place RiverWater::Find(Vector3 const& position) const
{
    static const float BELOW_BED = 2.f; // Meters. Wheels may be in soft ground

    Place place;
    SquareMap const& map = m_square_map;
    const float x = position.x / (map.cell * CHUNK_CELLS) - map.first_column, z = position.z / (map.cell * CHUNK_CELLS) - map.first_row;
    if (!(x >= 0.f && z >= 0.f && x < map.columns && z < map.rows)) // Also if there is none, or for NaN
        return place;

    const int column = static_cast<int>(x), row = static_cast<int>(z);
    const int number = map.numbers[static_cast<size_t>(row) * map.columns + column];
    if (number < 0)
        return place;

    const float in_x = (x - column) * CHUNK_CELLS, in_z = (z - row) * CHUNK_CELLS;
    const int cell_x = std::min(static_cast<int>(in_x), CHUNK_CELLS - 1), cell_z = std::min(static_cast<int>(in_z), CHUNK_CELLS - 1);
    const float part_x = in_x - cell_x, part_z = in_z - cell_z;
    Sample const* corner = &m_squares[number][static_cast<size_t>(cell_z) * ROW + cell_x];
    float cover = 0.f, ground = 0.f, height = 0.f, clarity = 0.f, wet_share = 0.f;
    for (int i = 0; i < 4; i++)
    {
        Sample const& sample = corner[(i / 2) * ROW + i % 2];
        const float share = (i % 2 == 0 ? 1.f - part_x : part_x) * (i / 2 == 0 ? 1.f - part_z : part_z);
        ground += sample.ground * share;
        if (sample.cover > 0.f) // The height is only known there
        {
            wet_share += share;
            cover += sample.cover * share;
            height += sample.height * share;
            clarity += sample.clarity * share;
            place.tint += sample.tint * share;
            place.current += sample.current * share;
        }
    }
    if (cover < 0.01f || position.y < ground - BELOW_BED)
        return Place();

    place.is_water = cover >= 0.5f;
    place.height = height / wet_share;
    place.clarity = clarity / wet_share;
    place.tint = place.tint / wet_share;
    return place;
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
