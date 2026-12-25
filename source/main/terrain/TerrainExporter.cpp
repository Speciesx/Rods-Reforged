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

#include "TerrainExporter.h"

#include "Actor.h"
#include "CacheSystem.h"
#include "GameContext.h"
#include "GUIManager.h"
#include "Language.h"
#include "ODefFileFormat.h"
#include "OTCFileFormat.h"
#include "PlatformUtils.h"
#include "ProceduralManager.h"
#include "SoundScriptManager.h"
#include "RailTrack.h"
#include "Terrain.h"
#include "TerrainEditor.h"
#include "TerrainGeometryManager.h"
#include "TerrainObjectManager.h"
#include "TerrainObjectPlacer.h"
#include "Terrn2FileFormat.h"
#include "TObjFileFormat.h"
#include "ZipWriter.h"

#include <Ogre.h>
#include <OgreArchiveManager.h>
#include <OgreParticleSystemManager.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <set>

using namespace RoR;

typedef TerrainPackage::File PackageFile;

static std::string ToLower(std::string text)
{
    Ogre::StringUtil::toLowerCase(text);
    return text;
}

static std::string NormalizePath(std::string const& path)
{
    const auto utf8 = std::filesystem::u8path(path).lexically_normal().generic_u8string();
    std::string result(utf8.begin(), utf8.end());
#ifdef _WIN32
    result = ToLower(result);
#endif
    while (!result.empty() && result.back() == '/') { result.pop_back(); }
    return result;
}

static bool IsInside(std::string const& path, std::string const& folder)
{
    const std::string parent = NormalizePath(folder);
    return !parent.empty() && NormalizePath(path).compare(0, parent.size() + 1, parent + "/") == 0;
}

/// Content the player has added; everything else comes with the game
static bool IsUserContent(std::string const& bundle_path)
{
    return (IsInside(bundle_path, App::sys_user_dir->getStr()) && !IsInside(bundle_path, App::sys_cache_dir->getStr()))
        || IsInside(bundle_path, App::app_extra_mod_path->getStr());
}

static std::string GetBundleName(std::string const& bundle_path)
{
    std::string name, path;
    Ogre::StringUtil::splitFilename(NormalizePath(bundle_path), name, path);
    return name;
}

static std::string ReadPackageFile(PackageFile const& file)
{
    if (file.bundle_type == "FileSystem")
    {
        std::ifstream stream(std::filesystem::u8path(PathCombine(file.bundle_path, file.path_in_bundle)), std::ios::binary);
        if (!stream)
        {
            OGRE_EXCEPT(Ogre::Exception::ERR_FILE_NOT_FOUND, "Can't open " + file.path_in_bundle, "ReadPackageFile");
        }
        return std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
    }
    return Ogre::ArchiveManager::getSingleton().load(file.bundle_path, file.bundle_type, /*readOnly:*/true)->open(file.path_in_bundle)->getAsString();
}

static std::vector<PackageFile> ListBundle(std::string const& path, std::string const& type)
{
    std::vector<PackageFile> files;
    if (type == "FileSystem")
    {
        // Without subfolders, the game doesn't read those either
        std::error_code error;
        for (auto const& entry : std::filesystem::directory_iterator(std::filesystem::u8path(path), error))
        {
            if (entry.is_regular_file(error))
            {
                const auto utf8 = entry.path().filename().u8string();
                const std::string name(utf8.begin(), utf8.end());
                files.push_back({name, path, type, name, static_cast<size_t>(entry.file_size(error))});
            }
        }
        return files;
    }

    Ogre::FileInfoListPtr list = Ogre::ArchiveManager::getSingleton().load(path, type, /*readOnly:*/true)->listFileInfo();
    for (Ogre::FileInfo const& info : *list)
    {
        const std::string name = info.path + info.basename;
        files.push_back({name, path, type, name, info.uncompressedSize});
    }
    return files;
}

size_t TerrainPackage::GetSize(int part) const
{
    size_t size = 0;
    for (File const& file : files[part]) { size += file.size; }
    return size;
}

// --------------------------------
// Collecting

/// Follows the references from the objects on the terrain down to the textures
class PackageCollector
{
public:
    PackageCollector(std::string const& map_bundle_path, std::string const& map_bundle_type):
        m_map_path(map_bundle_path), m_map_type(map_bundle_type) {}

    TerrainPackage Collect();

private:
    struct Location { std::string bundle_path, bundle_type, path_in_bundle; size_t size; };
    typedef std::map<std::string, Location> FileIndex; //!< Lowercase name -> where it is

    /// Whose files are being added at the moment
    struct Context
    {
        TerrainPackagePart part;
        std::string        label;
        std::string        instance_name;
    };

    FileIndex const& GetIndex(std::string const& group);
    Location const* Locate(std::string const& name);
    bool IsMapBundle(std::string const& bundle_path) const;
    bool IsOwn(Location const* location) const;
    void Report(std::string const& what);

    Location const* AddFile(std::string const& name, bool is_required = true);
    void AddMesh(Ogre::MeshPtr const& mesh, bool with_materials);
    void AddMaterial(std::string const& name);
    void AddScript(std::string const& script_name, std::string const& material_name);
    void AddProgram(Ogre::GpuProgramPtr const& program);
    void ScanText(std::string const& text);
    void AddObject(std::string const& name, TerrainEditorObjectPtr const& object);
    void AddBundle(CacheEntryPtr const& entry);

    void CollectMap();
    void CollectObjects();
    void CollectPlants();
    void CollectMods();

    std::string                       m_map_path, m_map_type;
    TerrainPackage                    m_package;
    Context                           m_context;
    std::map<std::string, FileIndex>  m_indices;       //!< By resource group
    std::map<std::string, Location const*> m_added;    //!< Lowercase names
    std::set<std::string>             m_materials, m_bundles, m_reported;
};

PackageCollector::FileIndex const& PackageCollector::GetIndex(std::string const& group)
{
    auto found = m_indices.find(group);
    if (found != m_indices.end())
        return found->second;

    FileIndex& index = m_indices[group];
    Ogre::FileInfoListPtr files = Ogre::ResourceGroupManager::getSingleton().findResourceFileInfo(group, "*");
    for (Ogre::FileInfo const& info : *files)
    {
        // The first location wins, like when the game loads the file
        index.insert({ToLower(info.filename), {info.archive->getName(), info.archive->getType(), info.path + info.basename, info.uncompressedSize}});
    }
    return index;
}

PackageCollector::Location const* PackageCollector::Locate(std::string const& name)
{
    const std::string key = ToLower(name);
    Ogre::ResourceGroupManager& resources = Ogre::ResourceGroupManager::getSingleton();
    std::vector<std::string> groups = { App::GetGameContext()->GetTerrain()->getTerrainFileResourceGroup(), TerrainObjectPlacer::EnsureContentGroup() };
    try
    {
        groups.push_back(resources.findGroupContainingResource(name));
    }
    catch (Ogre::Exception const&) {} // In none of them

    for (std::string const& group : groups)
    {
        if (group.empty() || !resources.resourceGroupExists(group))
            continue;

        FileIndex const& index = this->GetIndex(group);
        auto found = index.find(key);
        if (found != index.end())
            return &found->second;
    }
    return nullptr;
}

bool PackageCollector::IsMapBundle(std::string const& bundle_path) const
{
    // The loaded terrain may have been saved as a project meanwhile, which has the same files
    return NormalizePath(bundle_path) == NormalizePath(m_map_path)
        || NormalizePath(bundle_path) == NormalizePath(App::GetGameContext()->GetTerrain()->getCacheEntry()->resource_bundle_path);
}

/// Has to be packed: neither part of the terrain nor of the game
bool PackageCollector::IsOwn(Location const* location) const
{
    return location != nullptr && !IsMapBundle(location->bundle_path) && IsUserContent(location->bundle_path)
        && m_bundles.count(NormalizePath(location->bundle_path)) == 0; // Asset packs are packed as a whole
}

void PackageCollector::Report(std::string const& what)
{
    const std::string text = fmt::format("{}: {}", m_context.label, what);
    if (m_reported.insert(text).second)
    {
        m_package.problems.push_back({text, m_context.instance_name});
    }
}

PackageCollector::Location const* PackageCollector::AddFile(std::string const& name, bool is_required)
{
    if (name.empty())
        return nullptr;

    const std::string key = ToLower(name);
    auto known = m_added.find(key);
    if (known != m_added.end())
        return known->second;

    Location const* location = this->Locate(name);
    if (!location)
    {
        if (is_required)
        {
            this->Report(fmt::format(fmt::runtime(_LC("TerrainEditor", "file '{}' not found")), name));
        }
        return nullptr;
    }

    m_added[key] = location;
    if (this->IsOwn(location))
    {
        std::string basename, path;
        Ogre::StringUtil::splitFilename(location->path_in_bundle, basename, path);
        m_package.files[m_context.part].push_back({basename, location->bundle_path, location->bundle_type, location->path_in_bundle, location->size});
    }
    else if (!IsUserContent(location->bundle_path))
    {
        m_package.num_standard_files++;
    }
    return location;
}

void PackageCollector::AddMesh(Ogre::MeshPtr const& mesh, bool with_materials)
{
    Location const* location = this->AddFile(mesh->getName());
    if (!location || (!this->IsOwn(location) && !this->IsMapBundle(location->bundle_path)))
        return; // The game is complete

    if (mesh->hasSkeleton())
    {
        this->AddFile(mesh->getSkeletonName());
    }
    for (Ogre::ushort i = 1; i < mesh->getNumLodLevels(); i++)
    {
        this->AddFile(mesh->getLodLevel(i).manualName);
    }
    for (Ogre::SubMesh* submesh : mesh->getSubMeshes())
    {
        if (with_materials && !submesh->getMaterialName().empty())
        {
            this->AddMaterial(submesh->getMaterialName());
        }
    }
}

void PackageCollector::AddMaterial(std::string const& name)
{
    if (name.empty() || !m_materials.insert(name).second)
        return;

    Ogre::MaterialPtr material;
    for (std::string const& group : { App::GetGameContext()->GetTerrain()->getTerrainFileResourceGroup(),
        TerrainObjectPlacer::EnsureContentGroup(), std::string(Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME) })
    {
        if (!material && !group.empty())
        {
            material = Ogre::MaterialManager::getSingleton().getByName(name, group);
        }
    }
    if (!material)
    {
        this->Report(fmt::format(fmt::runtime(_LC("TerrainEditor", "material '{}' not found")), name));
        return;
    }
    if (material->getOrigin().empty())
        return; // Made by the game

    Location const* script = this->AddFile(material->getOrigin());
    if (!script || (!this->IsOwn(script) && !this->IsMapBundle(script->bundle_path)))
        return;

    this->AddScript(material->getOrigin(), name);
    for (Ogre::Technique* technique : material->getTechniques())
    {
        for (Ogre::Pass* pass : technique->getPasses())
        {
            if (pass->hasVertexProgram())   { this->AddProgram(pass->getVertexProgram()); }
            if (pass->hasFragmentProgram()) { this->AddProgram(pass->getFragmentProgram()); }
            if (pass->hasGeometryProgram()) { this->AddProgram(pass->getGeometryProgram()); }

            for (Ogre::TextureUnitState* unit : pass->getTextureUnitStates())
            {
                if (unit->getContentType() != Ogre::TextureUnitState::CONTENT_NAMED)
                    continue; // Shadows, reflections

                for (unsigned int frame = 0; frame < unit->getNumFrames(); frame++)
                {
                    std::string const& texture_name = unit->getFrameTextureName(frame);
                    Ogre::TexturePtr texture = Ogre::TextureManager::getSingleton().getByName(texture_name, material->getGroup());
                    const bool is_generated = texture && texture->isManuallyLoaded();
                    const bool is_cube = unit->getTextureType() == Ogre::TEX_TYPE_CUBE_MAP; // May be six files
                    this->AddFile(texture_name, /*is_required:*/!is_generated && !is_cube);
                }
            }
        }
    }
}

/// What a material script mentions: imported scripts, parent materials, textures given to shaders
void PackageCollector::AddScript(std::string const& script_name, std::string const& material_name)
{
    Location const* location = this->Locate(script_name);
    const std::string text = ReadPackageFile({script_name, location->bundle_path, location->bundle_type, location->path_in_bundle, location->size});

    size_t line_start = 0;
    while (line_start < text.size())
    {
        size_t line_end = text.find('\n', line_start);
        line_end = (line_end == std::string::npos) ? text.size() : line_end;
        std::string line = text.substr(line_start, line_end - line_start);
        Ogre::StringUtil::trim(line);

        if (Ogre::StringUtil::startsWith(line, "import "))
        {
            this->ScanText(line);
        }
        else if (Ogre::StringUtil::startsWith(line, "material ") || Ogre::StringUtil::startsWith(line, "abstract material "))
        {
            std::string header = line.substr(line.find("material ") + 9);
            header = header.substr(0, header.find_first_of("{/"));
            const size_t colon = header.find(" :");
            std::string name = header.substr(0, colon);
            std::string parent = (colon == std::string::npos) ? "" : header.substr(colon + 2);
            for (std::string* part : { &name, &parent })
            {
                Ogre::StringUtil::trim(*part);
                part->erase(std::remove(part->begin(), part->end(), '"'), part->end());
            }
            if (name == material_name)
            {
                // The block up to the closing brace
                int depth = 0;
                size_t end = text.find('{', line_start);
                for (; end < text.size(); end++)
                {
                    depth += (text[end] == '{') - (text[end] == '}');
                    if (depth == 0)
                        break;
                }
                if (end != std::string::npos)
                {
                    this->ScanText(text.substr(line_start, end - line_start));
                }
                if (!parent.empty() && Ogre::MaterialManager::getSingleton().resourceExists(parent, Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME))
                {
                    this->AddMaterial(parent); // Abstract ones exist only in the script
                }
            }
        }
        line_start = line_end + 1;
    }
}

void PackageCollector::AddProgram(Ogre::GpuProgramPtr const& program)
{
    if (!program || program->getOrigin().empty())
        return;

    this->AddFile(program->getOrigin());
    Location const* source = this->AddFile(program->getSourceFile());
    if (this->IsOwn(source))
    {
        this->ScanText(ReadPackageFile({"", source->bundle_path, source->bundle_type, source->path_in_bundle, source->size})); // Included files
    }
}

/// Adds the files whose names appear in the text
void PackageCollector::ScanText(std::string const& text)
{
    for (std::string const& word : Ogre::StringUtil::split(text, " \t\r\n\"<>,;(){}"))
    {
        if (word.find('.') != std::string::npos && this->IsOwn(this->Locate(word)))
        {
            this->AddFile(word);
        }
    }
}

void PackageCollector::AddObject(std::string const& name, TerrainEditorObjectPtr const& object)
{
    const std::string odef_name = name + ".odef";
    if (m_added.count(ToLower(odef_name)) != 0)
        return;

    m_context = { PACKAGE_OBJECTS, name, object->instance_name };
    Location const* location = this->AddFile(odef_name);
    if (!location || (!this->IsOwn(location) && !this->IsMapBundle(location->bundle_path)))
        return;
    if (this->IsOwn(location))
    {
        m_package.num_items[PACKAGE_OBJECTS]++;
    }

    ODefDocument* odef = App::GetGameContext()->GetTerrain()->getObjectManager()->FetchODef(name);
    if (!odef)
        return;

    if (object->static_object_node)
    {
        for (Ogre::MovableObject* movable : object->static_object_node->getAttachedObjects())
        {
            if (movable->getMovableType() == Ogre::MOT_ENTITY)
            {
                this->AddMesh(static_cast<Ogre::Entity*>(movable)->getMesh(), /*with_materials:*/odef->mat_name.empty());
            }
        }
    }
    if (odef->header.mesh_name != "none")
    {
        this->AddFile(odef->header.mesh_name); // Reported if it couldn't be loaded
    }
    this->AddMaterial(odef->mat_name);
    for (ODefCollisionMesh const& mesh : odef->collision_meshes)
    {
        this->AddFile(mesh.mesh_name);
    }
    for (std::string const& filename : odef->groundmodel_files)
    {
        this->AddFile(filename);
    }
    for (ODefParticleSys const& particles : odef->particle_systems)
    {
        if (Ogre::ParticleSystem* system = Ogre::ParticleSystemManager::getSingleton().getTemplate(particles.template_name))
        {
            this->AddFile(system->getOrigin(), /*is_required:*/false);
            this->AddMaterial(system->getMaterialName());
        }
    }
#ifdef USE_OPENAL
    for (std::string const& sound : odef->sounds)
    {
        auto& templates = App::GetSoundScriptManager()->getAllTemplates();
        auto found = templates.find(sound);
        if (found == templates.end() || !found->second)
            continue;

        this->AddFile(found->second->getFileName(), /*is_required:*/false);
        for (int i = 0; i < found->second->getNumSounds(); i++)
        {
            this->AddFile(found->second->getSoundName(i), /*is_required:*/false);
        }
        this->AddFile(found->second->getStartSoundName(), /*is_required:*/false);
        this->AddFile(found->second->getStopSoundName(), /*is_required:*/false);
    }
#endif // USE_OPENAL
}

void PackageCollector::AddBundle(CacheEntryPtr const& entry)
{
    if (this->IsMapBundle(entry->resource_bundle_path) || !m_bundles.insert(NormalizePath(entry->resource_bundle_path)).second)
        return;

    std::vector<PackageFile> files;
    for (std::string const& dir : App::GetCacheSystem()->GetContentDirs())
    {
        if (NormalizePath(entry->resource_bundle_path) == NormalizePath(PathCombine(App::sys_user_dir->getStr(), dir)))
        {
            // Among all the other mods, so it's unknown which files belong to it
            this->Report(_LC("TerrainEditor", "lies loose in the mod folder and can't be packed; move it into a folder or ZIP file of its own"));
            return;
        }
    }
    if (!IsUserContent(entry->resource_bundle_path))
    {
        m_package.num_standard_files++;
        return;
    }

    files = ListBundle(entry->resource_bundle_path, entry->resource_bundle_type);
    std::vector<PackageFile>& target = m_package.files[PACKAGE_MODS];
    target.insert(target.end(), files.begin(), files.end());
    m_package.num_items[PACKAGE_MODS]++;

    std::string authors;
    for (AuthorInfo const& author : entry->authors)
    {
        authors += (authors.empty() ? "" : ", ") + author.name;
    }
    m_package.credits.push_back(fmt::format("{} ({}){}", entry->dname, GetBundleName(entry->resource_bundle_path),
        authors.empty() ? "" : "\r\n    Authors: " + authors));
}

void PackageCollector::CollectMap()
{
    m_context = { PACKAGE_GROUND, _LC("TerrainEditor", "Ground"), "" };
    std::set<std::string> ground_textures;
    for (OTCPage const& page : App::GetGameContext()->GetTerrain()->getGeometryManager()->getSpec()->pages)
    {
        for (OTCLayer const& layer : page.layers)
        {
            ground_textures.insert(ToLower(layer.diffusespecular_filename));
            ground_textures.insert(ToLower(layer.normalheight_filename));
            ground_textures.insert(ToLower(layer.orm_filename));
            this->AddFile(layer.diffusespecular_filename);
            this->AddFile(layer.normalheight_filename, /*is_required:*/false);
            this->AddFile(layer.orm_filename, /*is_required:*/false);
        }
    }
    for (PackageFile const& file : ListBundle(m_map_path, m_map_type))
    {
        const bool is_ground = ground_textures.count(ToLower(file.name)) != 0;
        m_package.files[is_ground ? PACKAGE_GROUND : PACKAGE_MAP].push_back(file);
    }
}

void PackageCollector::CollectObjects()
{
    TerrainPtr terrain = App::GetGameContext()->GetTerrain();
    TerrainObjectManager* objects = terrain->getObjectManager();
    for (TerrainEditorObjectPtr const& object : objects->GetEditorObjects())
    {
        if (object->special_object_type == TObjSpecialObject::NONE)
        {
            this->AddObject(object->name, object);
        }
    }

    for (TObjDocumentPtr const& tobj : objects->GetTobjCache())
    {
        for (TObjEntry const& entry : tobj->unavailable_objects)
        {
            m_context = { PACKAGE_OBJECTS, entry.odef_name, "" };
            this->Report(_LC("TerrainEditor", "object could not be loaded"));
        }
        for (TObjGrass const& grass : tobj->grass)
        {
            m_context = { PACKAGE_OBJECTS, grass.material_name, "" };
            if (TerrainGrass::IsPicture(grass.material_name))
                this->AddFile(grass.material_name);
            else
                this->AddMaterial(grass.material_name);
        }
    }

    ProceduralManagerPtr roads = terrain->getProceduralManager();
    for (int i = 0; i < roads->getNumObjects(); i++)
    {
        m_context = { PACKAGE_OBJECTS, roads->getObject(i)->name, "" };
        this->AddMaterial(roads->getObject(i)->custom_material);
    }
}

void PackageCollector::CollectPlants()
{
    TerrainObjectManager* objects = App::GetGameContext()->GetTerrain()->getObjectManager();
    auto add_species = [this](std::string const& mesh_name, std::string const& collision_mesh_name)
    {
        if (m_added.count(ToLower(mesh_name)) != 0 && (collision_mesh_name.empty() || m_added.count(ToLower(collision_mesh_name)) != 0))
            return;

        m_context = { PACKAGE_PLANTS, mesh_name, "" };
        const bool is_new = m_added.count(ToLower(mesh_name)) == 0;
        Location const* location = this->AddFile(mesh_name);
        this->AddFile(collision_mesh_name);
        if (is_new && this->IsOwn(location))
        {
            m_package.num_items[PACKAGE_PLANTS]++;
        }
        if (is_new && location)
        {
            if (Ogre::MeshPtr mesh = Ogre::MeshManager::getSingleton().getByName(mesh_name, Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME))
            {
                this->AddMesh(mesh, /*with_materials:*/true);
            }
        }
    };
    for (auto const& tree : objects->GetPaintedTrees())
    {
        add_species(tree.second.def.mesh, tree.second.def.collision_mesh);
    }
    for (TObjDocumentPtr const& tobj : objects->GetTobjCache())
    {
        for (TObjTree const& tree : tobj->trees)
        {
            add_species(tree.tree_mesh, tree.collision_mesh);
        }
    }
}

void PackageCollector::CollectMods()
{
    TerrainPtr terrain = App::GetGameContext()->GetTerrain();
    for (TerrainEditorObjectPtr const& object : terrain->getObjectManager()->GetEditorObjects())
    {
        if (object->special_object_type == TObjSpecialObject::NONE || IsSwitch(object->name)) // Switches come with the game
            continue;

        m_context = { PACKAGE_MODS, object->name, object->instance_name };
        CacheEntryPtr entry = App::GetCacheSystem()->FindEntryByFilename(LT_AllBeam, /*partial:*/false, object->name);
        if (!entry)
        {
            this->Report(_LC("TerrainEditor", "vehicle not installed"));
            continue;
        }
        if (object->name.find(':') != std::string::npos)
        {
            m_package.qualified_vehicles.push_back(object->name);
        }
        this->AddBundle(entry);
    }
    for (std::string const& filename : terrain->GetDef()->assetpack_files)
    {
        m_context = { PACKAGE_MODS, filename, "" };
        CacheEntryPtr entry = App::GetCacheSystem()->FindEntryByFilename(LT_AssetPack, /*partial:*/false, filename);
        if (entry)
            this->AddBundle(entry);
        else
            this->Report(_LC("TerrainEditor", "asset pack not installed"));
    }
}

TerrainPackage PackageCollector::Collect()
{
    this->CollectMods(); // First: files in those don't need to be packed twice
    this->CollectMap();
    this->CollectObjects();
    this->CollectPlants();
    return m_package;
}

TerrainPackage RoR::CollectTerrainPackage(std::string const& map_bundle_path, std::string const& map_bundle_type)
{
    return PackageCollector(map_bundle_path, map_bundle_type).Collect();
}

// --------------------------------
// Writing

static bool IsDocument(std::string const& name)
{
    static const std::set<std::string> extensions = { "txt", "md", "pdf", "doc", "docx", "rtf", "htm", "html", "url" };
    std::string base, extension;
    Ogre::StringUtil::splitBaseFilename(ToLower(name), base, extension);
    return extensions.count(extension) != 0;
}

/// Vehicles which were told apart by the name of their mod are now all in one ZIP file
static std::string StripModNames(std::string text, std::vector<std::string> const& qualified_vehicles)
{
    for (std::string const& vehicle : qualified_vehicles)
    {
        text = Ogre::StringUtil::replaceAll(text, vehicle, vehicle.substr(vehicle.rfind(':') + 1));
    }
    return text;
}

static std::string ComposeCredits(TerrainPackage const& package, TerrainExportRequest const& request)
{
    TerrainPtr terrain = App::GetGameContext()->GetTerrain();
    std::string text = fmt::format("{}\r\n\r\n", terrain->getTerrainName());
    for (Terrn2Author const& author : terrain->GetDef()->authors)
    {
        text += fmt::format("{}: {}\r\n", author.type, author.name);
    }
    text += "\r\nThis file lists where the content of this ZIP file is from.\r\n"
        "Ask the authors for permission before you publish their work.\r\n";

    const std::string root = PathCombine(App::sys_user_dir->getStr(), "editor_content");
    for (int part : { PACKAGE_OBJECTS, PACKAGE_PLANTS })
    {
        if (!request.parts[part] || package.files[part].empty())
            continue;

        text += (part == PACKAGE_OBJECTS) ? "\r\nObjects\r\n" : "\r\nTrees and bushes\r\n";
        std::map<std::string, std::vector<std::string>> by_source;
        for (PackageFile const& file : package.files[part])
        {
            const bool is_editor_content = IsInside(file.bundle_path, root) || NormalizePath(file.bundle_path) == NormalizePath(root);
            by_source[is_editor_content ? "editor_content" + NormalizePath(file.bundle_path).substr(NormalizePath(root).size())
                : GetBundleName(file.bundle_path)].push_back(file.name);
        }
        for (auto const& source : by_source)
        {
            text += fmt::format("  From {}:\r\n", source.first);
            for (std::string const& name : source.second)
            {
                text += fmt::format("    {}\r\n", name);
            }
        }
    }
    if (request.parts[PACKAGE_MODS] && !package.credits.empty())
    {
        text += "\r\nMods\r\n";
        for (std::string const& line : package.credits)
        {
            text += fmt::format("  {}\r\n", line);
        }
    }
    return text;
}

bool RoR::WriteTerrainPackage(TerrainPackage const& package, TerrainExportRequest const& request, std::string const& zip_path,
    std::vector<std::string>& problems)
{
    size_t num_files = 0;
    for (int part = 0; part < PACKAGE_PARTS_COUNT; part++)
    {
        num_files += request.parts[part] ? package.files[part].size() : 0;
    }

    const std::string temp_path = zip_path + ".tmp";
    const std::filesystem::path temp_file = std::filesystem::u8path(temp_path);
    std::error_code ignored;
    try
    {
        std::map<std::string, PackageFile const*> written; // Lowercase name -> source
        std::map<std::string, Ogre::uint32> checksums;
        {
            ZipWriter zip(temp_path, PathCombine(App::sys_cache_dir->getStr(), "zip_writer.tmp"));
            size_t count = 0;
            for (int part = 0; part < PACKAGE_PARTS_COUNT; part++)
            {
                if (!request.parts[part])
                    continue;

                for (PackageFile const& file : package.files[part])
                {
                    App::GetGuiManager()->LoadingWindow.SetProgress(static_cast<int>(100 * count++ / num_files),
                        fmt::format("{}\n{}", _LC("TerrainEditor", "Packing the map"), file.name));

                    std::string name = file.name;
                    auto existing = written.find(ToLower(name));
                    if (existing != written.end() && IsDocument(name)) // Every mod has a readme.txt
                    {
                        name = GetBundleName(file.bundle_path) + "_" + name;
                        existing = written.find(ToLower(name));
                    }
                    std::string data = ReadPackageFile(file);
                    if (existing != written.end())
                    {
                        if (data != ReadPackageFile(*existing->second))
                        {
                            problems.push_back(fmt::format(fmt::runtime(_LC("TerrainEditor", "'{}' is in both {} and {}, but different; the first one was packed")),
                                name, GetBundleName(existing->second->bundle_path), GetBundleName(file.bundle_path)));
                        }
                        continue;
                    }
                    if (request.parts[PACKAGE_MODS] && Ogre::StringUtil::endsWith(name, ".tobj"))
                    {
                        data = StripModNames(data, package.qualified_vehicles);
                    }
                    checksums[name] = zip.AddFile(name, data);
                    written[ToLower(name)] = &file;
                }
            }
            if (request.write_credits && written.count("credits.txt") == 0)
            {
                checksums["credits.txt"] = zip.AddFile("credits.txt", ComposeCredits(package, request));
            }
            zip.Finish();
        }

        if (request.check_result)
        {
            App::GetGuiManager()->LoadingWindow.SetProgress(100, _LC("TerrainEditor", "Checking the ZIP file"));
            std::string failed;
            {
                Ogre::Archive* archive = Ogre::ArchiveManager::getSingleton().load(temp_path, "Zip", /*readOnly:*/true);
                for (auto const& checksum : checksums)
                {
                    if (ZipWriter::ComputeChecksum(archive->open(checksum.first)->getAsString()) != checksum.second)
                    {
                        failed = checksum.first;
                    }
                }
            }
            Ogre::ArchiveManager::getSingleton().unload(temp_path);
            if (!failed.empty())
            {
                OGRE_EXCEPT(Ogre::Exception::ERR_CANNOT_WRITE_TO_FILE, "Wrong content after writing: " + failed, "WriteTerrainPackage");
            }
        }

        // Also replaces an existing file
        std::filesystem::rename(temp_file, std::filesystem::u8path(zip_path));
    }
    catch (std::exception const& e) // Includes `Ogre::Exception`
    {
        problems.push_back(e.what());
        try { Ogre::ArchiveManager::getSingleton().unload(temp_path); } catch (...) {}
        std::filesystem::remove(temp_file, ignored);
        App::GetGuiManager()->LoadingWindow.SetVisible(false);
        return false;
    }
    App::GetGuiManager()->LoadingWindow.SetVisible(false);
    return true;
}
