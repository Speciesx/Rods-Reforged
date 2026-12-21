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

#include "TerrainHeightWriter.h"

#include "Application.h"
#include "Console.h"
#include "GameContext.h"
#include "Language.h"
#include "Terrain.h"
#include "TerrainGeometryManager.h"
#include "Terrn2FileFormat.h"

#include <Ogre.h>
#include <Terrain/OgreTerrain.h>

#include <algorithm>
#include <cmath>
#include <set>
#include <vector>

using namespace RoR;
using namespace Ogre;

static std::string ReadTextFile(std::string const& filename, std::string const& resource_group)
{
    std::string text = ResourceGroupManager::getSingleton().openResource(filename, resource_group)->getAsString();
    if (text.compare(0, 3, "\xEF\xBB\xBF") == 0) // The byte order mark would end up in the middle of the file
    {
        text.erase(0, 3);
    }
    return text;
}

static void WriteFile(std::string const& filename, std::string const& resource_group, void const* data, size_t size)
{
    DataStreamPtr stream = ResourceGroupManager::getSingleton().createResource(filename, resource_group, /*overwrite:*/true);
    if (stream->write(data, size) != size)
    {
        OGRE_EXCEPT(Ogre::Exception::ERR_CANNOT_WRITE_TO_FILE, "Incomplete write of " + filename, "WriteFile");
    }
}

/// Splits after each '\n'; line endings stay part of the lines
static std::vector<std::string> SplitLines(std::string const& text)
{
    std::vector<std::string> lines;
    size_t start = 0;
    while (start < text.size())
    {
        const size_t end = text.find('\n', start);
        const size_t next = (end == std::string::npos) ? text.size() : end + 1;
        lines.push_back(text.substr(start, next - start));
        start = next;
    }
    return lines;
}

/// The key of a `key=value` line, as `Ogre::ConfigFile` reads it
static std::string LineKey(std::string const& line)
{
    std::string key = line.substr(0, line.find_first_of("\t:=\r\n"));
    Ogre::StringUtil::trim(key);
    return key;
}

/// Sets `key=value` pairs in the global section of an .otc master file
static std::string SetConfigValues(std::string const& text, std::vector<std::pair<std::string, std::string>> const& values)
{
    std::string result;
    for (auto const& value : values) // Top of the file = global section
    {
        result += value.first + "=" + value.second + "\n";
    }
    for (std::string const& line : SplitLines(text))
    {
        const std::string key = LineKey(line);
        const bool replaced = std::any_of(values.begin(), values.end(),
            [&key](std::pair<std::string, std::string> const& value) { return value.first == key; });
        if (!replaced)
        {
            result += line;
        }
    }
    return result;
}

bool RoR::WriteTerrainHeights(std::string const& resource_group)
{
    TerrainPtr terrain = App::GetGameContext()->GetTerrain();
    TerrainGeometryManager* geometry = terrain->getGeometryManager();
    OTCDocumentPtr spec = geometry->getSpec();

    std::set<std::string> page_configs;
    float max_height = 0.f;
    for (OTCPage const& page : spec->pages)
    {
        if (!page_configs.insert(page.pageconf_filename).second)
        {
            App::GetConsole()->putMessage(Console::CONSOLE_MSGTYPE_TERRN, Console::CONSOLE_SYSTEM_ERROR,
                _L("Cannot save heights: several terrain pages share one .otc page file"));
            return false;
        }
        Ogre::Terrain* instance = geometry->getTerrainGroup()->getTerrain(page.pos_x, page.pos_z);
        if (instance)
        {
            float const* heights = instance->getHeightData();
            const size_t count = static_cast<size_t>(instance->getSize()) * instance->getSize();
            max_height = std::max(max_height, *std::max_element(heights, heights + count));
        }
    }

    // RAW heightmaps store 0 - WorldSizeY
    const int world_size_y = std::max(spec->world_size_y, static_cast<int>(std::ceil(max_height)));

    try
    {
        std::vector<std::pair<std::string, std::string>> master_values = {
            {"disableCaching", "1"},
            {"Flat", "0"},
            {"WorldSizeY", TOSTRING(world_size_y)},
        };

        for (OTCPage& page : spec->pages)
        {
            Ogre::Terrain* instance = geometry->getTerrainGroup()->getTerrain(page.pos_x, page.pos_z);
            if (!instance)
                continue;

            // The image's top row is the terrain's last row
            const int size = instance->getSize();
            float const* heights = instance->getHeightData();
            std::vector<uint16_t> raw(static_cast<size_t>(size) * size);
            for (int row = 0; row < size; row++)
            {
                for (int x = 0; x < size; x++)
                {
                    const float height = heights[(size - 1 - row) * size + x] / world_size_y;
                    raw[row * size + x] = static_cast<uint16_t>(Ogre::Math::Clamp(height, 0.f, 1.f) * 65535.f + 0.5f);
                }
            }

            const std::string raw_filename = fmt::format("{}-editor-{}-{}.raw", spec->cache_filename_base, page.pos_x, page.pos_z);
            WriteFile(raw_filename, resource_group, raw.data(), raw.size() * sizeof(uint16_t));

            // First line of the page file is the heightmap
            std::vector<std::string> lines = SplitLines(ReadTextFile(page.pageconf_filename, resource_group));
            if (lines.empty())
            {
                lines.push_back("\n0\n");
            }
            const size_t eol = lines[0].find_first_of("\r\n");
            lines[0] = raw_filename + ((eol == std::string::npos) ? "\n" : lines[0].substr(eol));
            std::string page_config;
            for (std::string const& line : lines)
            {
                page_config += line;
            }
            WriteFile(page.pageconf_filename, resource_group, page_config.data(), page_config.size());

            const std::string base = fmt::format("Heightmap.{}.{}", page.pos_x, page.pos_z);
            master_values.push_back({base + ".raw.size", TOSTRING(size)});
            master_values.push_back({base + ".raw.bpp", "2"});
            master_values.push_back({base + ".flipX", "0"});
            master_values.push_back({base + ".flipY", "0"});

            page.heightmap_filename = raw_filename;
        }

        const std::string master_filename = terrain->GetDef()->ogre_ter_conf_filename;
        const std::string master_config = SetConfigValues(ReadTextFile(master_filename, resource_group), master_values);
        WriteFile(master_filename, resource_group, master_config.data(), master_config.size());
    }
    catch (...)
    {
        RoR::HandleGenericException("Saving terrain heights", HANDLEGENERICEXCEPTION_CONSOLE);
        return false;
    }

    spec->world_size_y = world_size_y;
    return true;
}

bool RoR::RenameTerrainProject(std::string const& resource_group, std::string const& name)
{
    const std::string source = App::GetGameContext()->GetTerrain()->getCacheEntry()->fname;
    try
    {
        std::string terrn2;
        std::string section;
        for (std::string const& line : SplitLines(ReadTextFile(source, resource_group)))
        {
            std::string trimmed = line;
            Ogre::StringUtil::trim(trimmed);
            if (!trimmed.empty() && trimmed[0] == '[')
            {
                section = trimmed;
            }
            if (section == "[General]" && LineKey(line) == "Name")
            {
                terrn2 += "Name = " + name + "\n";
            }
            else
            {
                terrn2 += line;
            }
        }

        StringVectorPtr old_files = ResourceGroupManager::getSingleton().findResourceNames(resource_group, "*.terrn2");
        for (std::string const& filename : *old_files)
        {
            ResourceGroupManager::getSingleton().deleteResource(filename, resource_group);
        }
        WriteFile(name + ".terrn2", resource_group, terrn2.data(), terrn2.size());
    }
    catch (...)
    {
        RoR::HandleGenericException("Creating terrain project", HANDLEGENERICEXCEPTION_CONSOLE);
        return false;
    }
    return true;
}
