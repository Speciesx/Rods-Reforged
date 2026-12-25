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

#include "TerrainGrass.h"

#include "Application.h"
#include "Console.h"
#include "ContentManager.h"
#include "ErrorUtils.h"
#include "GameContext.h"
#include "PagedGeometry.h"
#include "RiverCourse.h"
#include "Terrain.h"
#include "TerrainObjectManager.h"
#include "Terrn2FileFormat.h"

#include <algorithm>
#include <cmath>

using namespace RoR;
using Ogre::Vector3;

static const char* const DENSITY_MAP_PREFIX = "editor_grass_";
static const int MAX_GRID_SIZE = 4096;

static std::string GetExtension(std::string const& filename)
{
    std::string extension = filename.substr(std::min(filename.size(), filename.rfind('.')));
    Ogre::StringUtil::toLowerCase(extension);
    return extension;
}

bool TerrainGrass::IsPainted(TObjGrass const& grass)
{
    return std::string(grass.density_map_filename).rfind(DENSITY_MAP_PREFIX, 0) == 0;
}

std::string TerrainGrass::GetDensityMapName(std::string const& material)
{
    return DENSITY_MAP_PREFIX + material + ".png";
}

bool TerrainGrass::IsPicture(std::string const& material)
{
    const std::string extension = GetExtension(material);
    return extension == ".png" || extension == ".dds" || extension == ".tga";
}

bool TerrainGrass::IsShorePlant(std::string const& material)
{
    return material == "reforged_grass_reed";
}

void TerrainGrass::InitGrid()
{
    if (m_width != 0)
        return;

    const Vector3 size = App::GetGameContext()->GetTerrain()->getMaxTerrainSize();
    m_texel = std::max(1.f, static_cast<float>(std::max(size.x, size.z)) / MAX_GRID_SIZE);
    m_width = std::max(1, static_cast<int>(std::ceil(size.x / m_texel)));
    m_height = std::max(1, static_cast<int>(std::ceil(size.z / m_texel)));
}

static float GetSeaHeight()
{
    Terrn2DocumentPtr def = App::GetGameContext()->GetTerrain()->GetDef();
    return def->has_water ? def->water_height : RiverCourse::NO_WATER;
}

bool TerrainGrass::Load(TObjGrass const& grass)
{
    this->InitGrid();
    Field field;
    field.def = grass;
    try
    {
        // From the terrain's own files: a project and the map it was copied from have maps with the same names
        Ogre::DataStreamPtr stream = Ogre::ResourceGroupManager::getSingleton().openResource(grass.density_map_filename,
            App::GetGameContext()->GetTerrain()->getTerrainFileResourceGroup());
        Ogre::Image image;
        image.load(stream, GetExtension(grass.density_map_filename).substr(1));
        if (static_cast<int>(image.getWidth()) != m_width || static_cast<int>(image.getHeight()) != m_height)
        {
            image.resize(static_cast<Ogre::ushort>(m_width), static_cast<Ogre::ushort>(m_height));
        }
        field.density.resize(static_cast<size_t>(m_width) * m_height);
        Ogre::PixelUtil::bulkPixelConversion(image.getPixelBox(), Ogre::PixelBox(m_width, m_height, 1, Ogre::PF_L8, field.density.data()));
    }
    catch (...)
    {
        RoR::HandleGenericException(fmt::format("Loading grass density map '{}'", grass.density_map_filename), HANDLEGENERICEXCEPTION_CONSOLE);
        return false;
    }

    const auto added = m_fields.insert({ grass.material_name, std::move(field) });
    if (!added.second)
    {
        LOG(fmt::format("[RoR|Terrain] Grass '{}' is listed twice, only the first one is used", grass.material_name));
        return false;
    }
    this->Show(added.first->second);
    return true;
}

bool TerrainGrass::Save(std::string const& resource_group)
{
    for (auto& pair : m_fields)
    {
        Field& field = pair.second;
        if (!field.is_unsaved)
            continue;

        try
        {
            Ogre::Image image;
            image.loadDynamicImage(field.density.data(), m_width, m_height, 1, Ogre::PF_L8);
            const std::string encoded = image.encode("png")->getAsString();
            Ogre::DataStreamPtr stream = Ogre::ResourceGroupManager::getSingleton().createResource(
                field.def.density_map_filename, resource_group, /*overwrite:*/true);
            if (stream->write(encoded.data(), encoded.size()) != encoded.size())
            {
                OGRE_EXCEPT(Ogre::Exception::ERR_CANNOT_WRITE_TO_FILE, "Incomplete write", "TerrainGrass::Save");
            }
        }
        catch (...)
        {
            RoR::HandleGenericException(fmt::format("Saving grass density map '{}'", field.def.density_map_filename), HANDLEGENERICEXCEPTION_CONSOLE);
            return false;
        }
        field.is_unsaved = false;
    }
    return true;
}

std::vector<TObjGrass> TerrainGrass::GetLines() const
{
    std::vector<TObjGrass> lines;
    for (auto const& pair : m_fields)
    {
        std::vector<uint8_t> const& density = pair.second.density;
        if (std::any_of(density.begin(), density.end(), [](uint8_t value) { return value != 0; }))
        {
            lines.push_back(pair.second.def);
        }
    }
    return lines;
}

TerrainGrass::Field const& TerrainGrass::Fetch(TObjGrass const& grass)
{
    auto found = m_fields.find(grass.material_name);
    if (found == m_fields.end())
    {
        this->InitGrid();
        Field field;
        field.def = grass;
        field.density.resize(static_cast<size_t>(m_width) * m_height, 0);
        found = m_fields.insert({ grass.material_name, std::move(field) }).first;
        this->Show(found->second);
        m_objects.ClearRoads(); // Not looked at while the map had no grass
    }
    return found->second;
}

void TerrainGrass::SetDefinition(TObjGrass const& grass)
{
    auto found = m_fields.find(grass.material_name);
    if (found == m_fields.end())
        return;

    found->second.def = grass;
    this->Hide(found->second);
    this->Show(found->second);
}

void TerrainGrass::Show(Field& field)
{
    if (App::gfx_vegetation_mode->getEnum<GfxVegetation>() == GfxVegetation::NONE)
        return; // Still kept and saved

    try
    {
        App::GetContentManager()->AddResourcePack(ContentManager::ResourcePack::PAGED);
        field.geometry = m_objects.CreateGrass(field.def, m_objects.getGroupingSceneNode()->createChildSceneNode(),
            [this, &field](float x, float z) { return this->GetDensityAt(field, x, z); }); // The fields never move in memory
        m_shown_water_height = m_water_height = GetSeaHeight();
    }
    catch (...)
    {
        RoR::HandleGenericException(fmt::format("Grass '{}'", field.def.material_name), HANDLEGENERICEXCEPTION_CONSOLE);
    }
}

void TerrainGrass::Hide(Field& field)
{
    if (field.geometry != nullptr)
    {
        m_objects.DestroyGrass(field.geometry);
        field.geometry = nullptr;
    }
}

float TerrainGrass::GetDensityAt(Field const& field, float x, float z) const
{
    const float column = x / m_texel - 0.5f, row = z / m_texel - 0.5f; // The values are in the middle of the texels
    if (column < -0.5f || row < -0.5f || column > m_width - 0.5f || row > m_height - 0.5f)
        return 0.f;

    const int x0 = std::max(0, static_cast<int>(std::floor(column))), x1 = std::min(static_cast<int>(std::floor(column)) + 1, m_width - 1);
    const int y0 = std::max(0, static_cast<int>(std::floor(row))), y1 = std::min(static_cast<int>(std::floor(row)) + 1, m_height - 1);
    const float part_x = column - std::floor(column), part_y = row - std::floor(row);
    auto get = [this, &field](int tx, int ty) { return static_cast<float>(field.density[static_cast<size_t>(ty) * m_width + tx]); };
    const float density = Ogre::Math::lerp(Ogre::Math::lerp(get(x0, y0), get(x1, y0), part_x), Ogre::Math::lerp(get(x0, y1), get(x1, y1), part_x), part_y) / 255.f;
    if (density <= 0.f)
        return 0.f;

    // The sea or a river may have come later than the grass
    const float max_depth = IsShorePlant(field.def.material_name) ? MAX_SHORE_DEPTH : 0.f;
    return (App::GetGameContext()->GetTerrain()->GetWaterDepthAt(x, z) > max_depth) ? 0.f : density;
}

void TerrainGrass::Write(std::string const& material, Ogre::Rect const& rect, std::vector<uint8_t> const& values)
{
    Field& field = m_fields.at(material);
    auto source = values.begin();
    for (int y = rect.top; y < rect.bottom; y++)
    {
        std::copy(source, source + rect.width(), field.density.begin() + static_cast<size_t>(y) * m_width + rect.left);
        source += rect.width();
    }
    field.is_unsaved = true;
}

void TerrainGrass::Reload(std::string const& material, RoadFootprint::Area const& area)
{
    Field const& field = m_fields.at(material);
    if (field.geometry != nullptr)
    {
        field.geometry->reloadGeometryPages(Forests::TBounds(area.min_x, area.min_z, area.max_x, area.max_z));
    }
}

void TerrainGrass::Update(float dt)
{
    const float DELAY = 0.3f; // Not while the slider is being dragged

    if (m_fields.empty())
        return;

    const float water_height = GetSeaHeight();
    m_water_unchanged_time = (water_height == m_water_height) ? m_water_unchanged_time + dt : 0.f;
    m_water_height = water_height;
    if (water_height != m_shown_water_height && m_water_unchanged_time >= DELAY)
    {
        m_shown_water_height = water_height;
        for (auto const& pair : m_fields)
        {
            this->Reload(pair.first, { 0.f, 0.f, m_width * m_texel, m_height * m_texel });
        }
    }
}
