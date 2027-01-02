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
#include <Terrain/OgreTerrainLayerBlendMap.h>

#include <algorithm>
#include <cmath>
#include <map>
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

/// Writes the blend map as a grayscale image, channel 'R'
static void WriteBlendMap(Ogre::Terrain* page, int layer, std::string const& filename, std::string const& resource_group)
{
    const int size = page->getLayerBlendMapSize();
    float const* values = page->getLayerBlendMap(static_cast<uint8>(layer))->getBlendPointer();
    std::vector<uchar> pixels(static_cast<size_t>(size) * size * 3);
    for (size_t i = 0; i < pixels.size(); i++)
    {
        pixels[i] = static_cast<uchar>(Ogre::Math::Clamp(values[i / 3], 0.f, 1.f) * 255.f + 0.5f);
    }
    Ogre::Image image;
    image.loadDynamicImage(pixels.data(), size, size, 1, Ogre::PF_BYTE_RGB);
    const std::string encoded = image.encode("png")->getAsString();
    WriteFile(filename, resource_group, encoded.data(), encoded.size());
}

static bool IsLayerLine(std::string const& line)
{
    std::string text = line;
    Ogre::StringUtil::trim(text);
    return !text.empty() && text[0] != ';' && text[0] != '/';
}

/// Other textures for a layer; what's behind them stays, like the blend map
static void SetLayerTextures(std::string& line, OTCLayer const& layer)
{
    std::string text = line;
    Ogre::StringUtil::trim(text);
    Ogre::StringVector args = Ogre::StringUtil::split(text, ",");
    for (std::string& arg : args) { Ogre::StringUtil::trim(arg); }
    args.resize(std::max<size_t>(3, args.size()));
    const std::string orm_filename = (args.size() > 6) ? args[6] : "";
    if (std::abs(Ogre::StringConverter::parseReal(args[0]) - layer.world_size) < 0.001f && args[1] == layer.diffusespecular_filename
        && args[2] == layer.normalheight_filename && orm_filename == layer.orm_filename)
        return;

    args[0] = fmt::format("{}", layer.world_size);
    args[1] = layer.diffusespecular_filename;
    args[2] = layer.normalheight_filename;
    if (args.size() > 6 || !layer.orm_filename.empty())
    {
        if (args.size() < 5) { args.resize(5); }
        if (args[4].empty()) { args[4] = "R"; }
        if (args.size() < 6) { args.push_back("1.0"); }
        args.resize(std::max<size_t>(7, args.size()));
        args[6] = layer.orm_filename;
    }
    line = args[0];
    for (size_t i = 1; i < args.size(); i++) { line += ", " + args[i]; }
    line += "\n";
}

/// Grounds added or taken back in the editor are the last ones
static void SetLayers(std::vector<std::string>& lines, OTCPage const& page)
{
    lines.resize(std::max<size_t>(2, lines.size()), "\n"); // The heightmap and the layer count
    int num_lines = 0;
    for (size_t i = 2; i < lines.size();)
    {
        if (IsLayerLine(lines[i]) && ++num_lines > page.num_layers)
            lines.erase(lines.begin() + i);
        else
            i++;
    }
    size_t line = 2;
    for (OTCLayer const& layer : page.layers)
    {
        while (line < lines.size() && !IsLayerLine(lines[line])) { line++; }
        if (line < lines.size()) { SetLayerTextures(lines[line++], layer); }
    }
    if (num_lines == page.num_layers)
        return;

    lines[1] = fmt::format("{}\n", page.num_layers);
    int layer_idx = 0;
    for (OTCLayer const& layer : page.layers)
    {
        if (layer_idx++ < num_lines)
            continue;

        if (lines.back().empty() || lines.back().back() != '\n') { lines.back() += "\n"; }
        lines.push_back(fmt::format("{}, {}, {}, , R, 1.0, {}\n", layer.world_size,
            layer.diffusespecular_filename, layer.normalheight_filename, layer.orm_filename));
    }
}

/// Points the layer lines of an .otc page file at the new blend maps
static void SetBlendMapFiles(std::vector<std::string>& lines, std::map<int, std::string> const& files)
{
    int layer = -1;
    for (size_t i = 2; i < lines.size(); i++) // After the heightmap and the layer count
    {
        if (!IsLayerLine(lines[i]))
            continue;

        layer++;
        std::string line = lines[i];
        Ogre::StringUtil::trim(line);
        auto found = files.find(layer);
        if (found == files.end())
            continue;

        Ogre::StringVector args = Ogre::StringUtil::split(line, ",");
        for (std::string& arg : args)
        {
            Ogre::StringUtil::trim(arg);
        }
        args.resize(std::max<size_t>(6, args.size()));
        // The image already contains the layer's alpha
        lines[i] = fmt::format("{}, {}, {}, {}, R, 1.0", args[0], args[1], args[2], found->second);
        for (size_t arg = 6; arg < args.size(); arg++)
        {
            lines[i] += ", " + args[arg];
        }
        lines[i] += "\n";
    }
}

bool RoR::WriteTerrainData(std::string const& resource_group, bool write_heights,
    std::set<TerrainPainter::MapKey> const& painted_maps)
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
        // The terrain cache would hide the changes
        std::vector<std::pair<std::string, std::string>> master_values = { {"disableCaching", "1"} };
        if (write_heights)
        {
            master_values.push_back({"Flat", "0"});
            master_values.push_back({"WorldSizeY", TOSTRING(world_size_y)});
        }

        for (OTCPage& page : spec->pages)
        {
            Ogre::Terrain* instance = geometry->getTerrainGroup()->getTerrain(page.pos_x, page.pos_z);
            if (!instance)
                continue;

            std::vector<std::string> lines = SplitLines(ReadTextFile(page.pageconf_filename, resource_group));
            if (lines.empty())
            {
                lines.push_back("\n");
                lines.push_back("0\n");
            }

            if (write_heights)
            {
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
                const size_t eol = lines[0].find_first_of("\r\n");
                lines[0] = raw_filename + ((eol == std::string::npos) ? "\n" : lines[0].substr(eol));

                const std::string base = fmt::format("Heightmap.{}.{}", page.pos_x, page.pos_z);
                master_values.push_back({base + ".raw.size", TOSTRING(size)});
                master_values.push_back({base + ".raw.bpp", "2"});
                master_values.push_back({base + ".flipX", "0"});
                master_values.push_back({base + ".flipY", "0"});
                page.heightmap_filename = raw_filename;
            }

            // All layers of a painted page are written: the terrain loader stops at a layer without a blend map
            const bool painted = std::any_of(painted_maps.begin(), painted_maps.end(),
                [instance](TerrainPainter::MapKey const& key) { return key.first == instance; });
            if (painted)
            {
                SetLayers(lines, page);
                std::map<int, std::string> blend_files;
                for (int layer = 1; layer < instance->getLayerCount(); layer++)
                {
                    const std::string filename = fmt::format("{}-editor-blend-{}-{}-{}.png",
                        spec->cache_filename_base, page.pos_x, page.pos_z, layer);
                    WriteBlendMap(instance, layer, filename, resource_group);
                    blend_files[layer] = filename;
                }
                SetBlendMapFiles(lines, blend_files);
            }

            std::string page_config;
            for (std::string const& line : lines)
            {
                page_config += line;
            }
            WriteFile(page.pageconf_filename, resource_group, page_config.data(), page_config.size());
        }

        if (!painted_maps.empty()) { master_values.push_back({"PhysicallyBasedLayers", spec->pbr_enabled ? "1" : "0"}); } // See `TerrainGroundConverter`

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

bool RoR::RenameTerrainProject(std::string const& resource_group, std::string const& source_filename, std::string const& name)
{
    try
    {
        std::string terrn2;
        std::string section;
        for (std::string const& line : SplitLines(ReadTextFile(source_filename, resource_group)))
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

bool RoR::RegisterTObjFile(std::string const& resource_group, std::string const& terrn2_filename, std::string const& tobj_filename)
{
    try
    {
        std::vector<std::string> lines = SplitLines(ReadTextFile(terrn2_filename, resource_group));
        std::string terrn2;
        bool found = false;
        size_t insert_at = std::string::npos;
        for (std::string const& line : lines)
        {
            found |= (LineKey(line) == tobj_filename);
            terrn2 += line;
            if (terrn2.back() != '\n') // End of the file
            {
                terrn2 += '\n';
            }
            std::string trimmed = line;
            Ogre::StringUtil::trim(trimmed);
            if (trimmed == "[Objects]")
            {
                insert_at = terrn2.size();
            }
        }
        if (found)
            return true;

        if (insert_at == std::string::npos)
        {
            terrn2 += "\n[Objects]\n" + tobj_filename + "=\n";
        }
        else
        {
            terrn2.insert(insert_at, tobj_filename + "=\n");
        }
        WriteFile(terrn2_filename, resource_group, terrn2.data(), terrn2.size());
    }
    catch (...)
    {
        RoR::HandleGenericException("Saving terrain project", HANDLEGENERICEXCEPTION_CONSOLE);
        return false;
    }
    return true;
}

/// `values`: the lines of the keys, which replace the old ones
static bool WriteGeneralSettings(std::string const& resource_group, std::string const& terrn2_filename, std::set<std::string> const& keys, std::string const& values)
{
    try
    {
        std::string terrn2;
        std::string section;
        for (std::string const& line : SplitLines(ReadTextFile(terrn2_filename, resource_group)))
        {
            std::string trimmed = line;
            Ogre::StringUtil::trim(trimmed);
            if (!trimmed.empty() && trimmed[0] == '[')
            {
                section = trimmed;
            }
            const std::string key = LineKey(line);
            if (section == "[General]" && keys.count(key) != 0)
            {
                continue;
            }
            terrn2 += line;
            if (trimmed == "[General]")
            {
                terrn2 += ((line.back() == '\n') ? "" : "\n") + values;
            }
        }
        WriteFile(terrn2_filename, resource_group, terrn2.data(), terrn2.size());
    }
    catch (...)
    {
        RoR::HandleGenericException("Saving terrain project", HANDLEGENERICEXCEPTION_CONSOLE);
        return false;
    }
    return true;
}

bool RoR::WriteWater(std::string const& resource_group, std::string const& terrn2_filename, bool has_water, float height)
{
    return WriteGeneralSettings(resource_group, terrn2_filename, { "Water", "WaterLine" },
        fmt::format("Water = {}\nWaterLine = {:.2f}\n", has_water ? 1 : 0, height));
}

bool RoR::RegisterRiversFile(std::string const& resource_group, std::string const& terrn2_filename, std::string const& rivers_filename)
{
    return WriteGeneralSettings(resource_group, terrn2_filename, { "RiversFile" }, "RiversFile = " + rivers_filename + "\n");
}
