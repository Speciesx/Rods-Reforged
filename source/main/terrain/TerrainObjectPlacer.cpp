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

#include "TerrainObjectPlacer.h"

#include "Application.h"
#include "Collisions.h"
#include "ContentManager.h"
#include "GameContext.h"
#include "GfxScene.h"
#include "ODefFileFormat.h"
#include "RailTrack.h"
#include "RoadFootprint.h"
#include "Terrain.h"
#include "TerrainObjectManager.h"
#include "TerrainRoadBuilder.h"
#include "TerrainTreePainter.h"
#include "PlatformUtils.h"
#include "Utils.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <set>

using namespace RoR;
using Ogre::Vector3;

const char* const TerrainObjectPlacer::BUILDINGS_FOLDER = "Buildings";
const char* const TerrainObjectPlacer::TREES_FOLDER = "Trees";
const char* const TerrainObjectPlacer::BUSHES_FOLDER = "Bushes";
const char* const TerrainObjectPlacer::GRASS_FOLDER = "Grass";
static const float SNAP_DISTANCE = 15.f;      //!< Of the next piece
static const float FIRST_SNAP_DISTANCE = 3.f; //!< Of the first piece, same as for roads: a new track may begin beside another one
static const float DELETE_DISTANCE = 15.f;
static const float RAIL_HEIGHT = 0.4f;   //!< Above the ground, for pieces which don't snap

static Ogre::Quaternion YawRotation(float degrees)
{
    return Ogre::Quaternion(Ogre::Degree(degrees), Vector3::UNIT_Y);
}

struct TerrainObjectPlacer::PlaceCommand: public TerrainEditCommand
{
    PlaceCommand(TerrainObjectPlacer& placer, Placement const& p, bool is_removal):
        owner(placer), placement(p), removal(is_removal) {}

    void Undo() override { this->Apply(removal); }
    void Redo() override { this->Apply(!removal); }

    void Apply(bool add)
    {
        if (add)
            owner.Place(placement);
        else
            App::GetGameContext()->GetTerrain()->getObjectManager()->destroyObject(placement.instance_name);
    }

    TerrainObjectPlacer& owner;
    Placement            placement;
    bool                 removal;
};

struct TerrainObjectPlacer::VegetationCommand: public TerrainEditCommand
{
    VegetationCommand(std::string const& name, bool clears): instance_name(name), clears_vegetation(clears) {}

    void Undo() override { this->Apply(!clears_vegetation); }
    void Redo() override { this->Apply(clears_vegetation); }

    void Apply(bool clears)
    {
        // By name: deleting an object and undoing that makes a new one
        TerrainObjectManager* objects = App::GetGameContext()->GetTerrain()->getObjectManager();
        for (TerrainEditorObjectPtr const& object : objects->GetEditorObjects())
        {
            if (object->instance_name == instance_name)
            {
                objects->SetClearsVegetation(object, clears);
                return;
            }
        }
    }

    std::string instance_name;
    bool        clears_vegetation;
};

std::vector<std::string> const& TerrainObjectPlacer::GetRailNames()
{
    static const std::vector<std::string> names = []
    {
        std::vector<std::string> list;
        for (auto const& pair : GetRailPieces()) { list.push_back(pair.first); }
        return list;
    }();
    return names;
}

static const char* const CONTENT_GROUP = "TerrainEditorContent";
static std::set<std::string> g_content_scripts; //!< Which were parsed

/// OGRE lists the files of a folder when it's added, so it's added again if there are new ones
/// @return True if there is something new
static bool UpdateContentLocations(std::string const& folder)
{
    Ogre::ResourceGroupManager& resources = Ogre::ResourceGroupManager::getSingleton();
    auto to_utf8 = [](std::filesystem::path const& path)
    {
        const auto utf8 = path.u8string();
        return std::string(utf8.begin(), utf8.end());
    };
    auto has_new_files = [&](std::string const& path)
    {
        for (auto const& entry : std::filesystem::directory_iterator(std::filesystem::u8path(path)))
        {
            if (entry.is_regular_file() && !resources.resourceExists(CONTENT_GROUP, to_utf8(entry.path().filename())))
                return true;
        }
        return false;
    };
    bool is_changed = false;
    auto update = [&](std::string const& path, const char* type, bool is_folder)
    {
        try
        {
            if (resources.resourceLocationExists(path, CONTENT_GROUP))
            {
                if (!is_folder || !has_new_files(path))
                    return;
                resources.removeResourceLocation(path, CONTENT_GROUP);
            }
            resources.addResourceLocation(path, type, CONTENT_GROUP);
            is_changed = true;
        }
        catch (...) // A damaged .zip file must not take the others along
        {
            RoR::HandleGenericException(fmt::format("Terrain editor content '{}'", path));
        }
    };

    update(folder, "FileSystem", /*is_folder:*/true);
    // OGRE's recursive mode prepends the folder to the resource names, but the content refers to bare filenames
    for (auto const& entry : std::filesystem::recursive_directory_iterator(std::filesystem::u8path(folder)))
    {
        if (entry.is_directory())
            update(to_utf8(entry.path()), "FileSystem", /*is_folder:*/true);
        else if (Ogre::StringUtil::endsWith(to_utf8(entry.path()), ".zip")) // Also '.ZIP'
            update(to_utf8(entry.path()), "Zip", /*is_folder:*/false);
    }
    return is_changed;
}

/// Own objects: a folder next to 'editor_projects' with .odef files, meshes, materials and textures
std::string TerrainObjectPlacer::EnsureContentGroup()
{
    Ogre::ResourceGroupManager& resources = Ogre::ResourceGroupManager::getSingleton();
    if (resources.resourceGroupExists(CONTENT_GROUP))
    {
        return CONTENT_GROUP;
    }
    try
    {
        const std::string folder = PathCombine(App::sys_user_dir->getStr(), "editor_content");
        if (!FolderExists(folder))
        {
            CreateFolder(folder);
            const std::string readme = "Objects for the terrain editor.\r\n\r\n"
                "Put .odef files here, with their meshes, materials and textures. Subfolders and .zip files work, too.\r\n"
                "They are loaded when the game starts or the editor is switched on, and show up in the object browser under 'Own'.\r\n\r\n"
                "Objects whose .odef file is in the subfolder 'Buildings' are listed under 'Buildings', whatever their name is.\r\n\r\n"
                "Objects in the subfolders 'Trees' and 'Bushes' are also species of the tree brush, named like the .odef file. Their meshes must stand upright along the Y axis;\r\n"
                "for a mesh which stands along the Z axis, add an upright copy: 'Oak.mesh' -> 'OakPagedGeo.mesh' (same for collision meshes).\r\n"
                "Simpler meshes for the distance: 'Oak_clod_45.mesh' replaces 'Oak.mesh' from 45 meters on, 'Oak_clod_110.mesh' from 110 meters on.\r\n"
                "A normal map goes into a texture_unit named 'normalMap', with 'rtshader_system { normal_map tangent_space }'.\r\n\r\n"
                "All these subfolders may also be in a folder of your own: 'MyPack\\Trees'.\r\n\r\n"
                "Pictures (.png, .dds, .tga) with a transparent background in the subfolder 'Grass' are kinds of grass for the grass brush. The bottom edge is the ground; no spaces in the file name.\r\n";
            std::ofstream(std::filesystem::u8path(PathCombine(folder, "README.txt")), std::ios::binary) << readme;
        }

        for (const char* name : {BUILDINGS_FOLDER, TREES_FOLDER, BUSHES_FOLDER, GRASS_FOLDER})
        {
            const std::string subfolder = PathCombine(folder, name);
            if (!FolderExists(subfolder))
            {
                CreateFolder(subfolder);
            }
        }

        resources.createResourceGroup(CONTENT_GROUP, /*inGlobalPool:*/true);
        UpdateContentLocations(folder);
        resources.initialiseResourceGroup(CONTENT_GROUP);
        g_content_scripts = ContentManager::ListScripts(CONTENT_GROUP);
    }
    catch (...) // Keep what could be loaded
    {
        RoR::HandleGenericException("Terrain editor content folder");
    }
    return resources.resourceGroupExists(CONTENT_GROUP) ? CONTENT_GROUP : "";
}

void TerrainObjectPlacer::LoadNewContent()
{
    if (EnsureContentGroup().empty())
        return;

    try
    {
        if (UpdateContentLocations(PathCombine(App::sys_user_dir->getStr(), "editor_content")))
        {
            App::GetContentManager()->ParseNewScripts(CONTENT_GROUP, g_content_scripts);
        }
    }
    catch (...)
    {
        RoR::HandleGenericException("Terrain editor content folder");
    }
    m_object_names.clear(); // Listed again when needed
    m_map_objects.clear();
    m_own_objects.clear();
    m_tree_painter.RefreshTreeTypes();
}

std::vector<std::string> TerrainObjectPlacer::GetOwnObjectNames(std::string const& folder)
{
    std::vector<std::string> names = GetOwnFiles(folder, "*.odef");
    for (std::string& name : names) { name.resize(name.size() - 5); }
    return names;
}

std::vector<std::string> TerrainObjectPlacer::GetOwnFiles(std::string const& folder, std::string const& pattern)
{
    std::set<std::string> names;
    const std::string group = EnsureContentGroup();
    if (!group.empty())
    {
        const std::filesystem::path root = std::filesystem::u8path(PathCombine(App::sys_user_dir->getStr(), "editor_content"));
        Ogre::FileInfoListPtr files = Ogre::ResourceGroupManager::getSingleton().findResourceFileInfo(group, pattern);
        for (Ogre::FileInfo const& file : *files)
        {
            const std::filesystem::path location = std::filesystem::u8path(file.archive->getName()).lexically_relative(root);
            // At any depth: 'Trees/Oak.odef', but also 'MyPack/Trees/Oak.odef'
            const bool is_in_folder = std::any_of(location.begin(), location.end(), [&folder](std::filesystem::path const& part)
                {
                    const std::u8string name = part.u8string();
                    return Ogre::StringUtil::match(std::string(name.begin(), name.end()), folder, /*caseSensitive:*/false);
                });
            if (is_in_folder)
            {
                names.insert(file.basename);
            }
        }
    }
    return std::vector<std::string>(names.begin(), names.end());
}

std::vector<std::string> const& TerrainObjectPlacer::GetObjectNames()
{
    if (m_object_names.empty())
    {
        // The objects shipped with the game, and those of the terrain itself
        Ogre::ResourceGroupManager& resources = Ogre::ResourceGroupManager::getSingleton();
        std::vector<std::string> groups = { App::GetGameContext()->GetTerrain()->getTerrainFileResourceGroup() };
        try
        {
            groups.push_back(resources.findGroupContainingResource("rail1t10mstrt.odef"));
        }
        catch (Ogre::Exception const&) {}

        const std::string own_group = EnsureContentGroup();
        if (!own_group.empty())
        {
            groups.push_back(own_group);
        }

        std::set<std::string> names;
        for (std::string const& group : groups)
        {
            Ogre::StringVectorPtr files = resources.findResourceNames(group, "*.odef");
            for (std::string const& file : *files)
            {
                names.insert(file.substr(0, file.size() - 5));
                if (groups.size() > 1 && group == groups.front() && group != groups.back())
                {
                    m_map_objects.insert(file.substr(0, file.size() - 5));
                }
            }
        }
        m_object_names.assign(names.begin(), names.end());
        if (!own_group.empty())
        {
            Ogre::StringVectorPtr files = resources.findResourceNames(own_group, "*.odef");
            for (std::string const& file : *files) { m_own_objects.insert(file.substr(0, file.size() - 5)); }
        }
        static int last_list_id = 0;
        m_object_list_id = ++last_list_id;
    }
    return m_object_names;
}

/// Trains spawn along its X axis, with the wheels at its height
static bool IsTrainSpawner(std::string const& name)
{
    ODefDocument* odef = App::GetGameContext()->GetTerrain()->getObjectManager()->FetchODef(name);
    if (odef == nullptr)
        return false;

    auto has_event = [odef](const char* event_name)
    {
        return std::any_of(odef->collision_boxes.begin(), odef->collision_boxes.end(), [event_name](ODefCollisionBox const& box) { return box.event_name == event_name; });
    };
    std::string lowercase = name; // Some open the menu for all vehicles
    Ogre::StringUtil::toLowerCase(lowercase);
    return has_event("spawnzone") && (has_event("shoptrain") || lowercase.find("train") != std::string::npos);
}

/// Where the mouse points at the ground or at the top of a bridge, roof...
static Vector3 FindSurface(TerrainEditorInput const& input)
{
    static const float RANGE = 300.f;
    static const float STEP = 0.5f; // Seen from above
    static const int   REFINEMENTS = 12;

    const Vector3 start = input.ray.getOrigin(), path = input.cursor - start;
    const float flat_length = Ogre::Vector2(path.x, path.z).length();
    const int steps = static_cast<int>(flat_length / STEP) + 1;
    const int last = std::min(steps, static_cast<int>(RANGE / STEP));
    Collisions* collisions = App::GetGameContext()->GetTerrain()->GetCollisions();
    for (int i = 1; i <= last; i++)
    {
        float above = static_cast<float>(i - 1) / steps, below = static_cast<float>(i) / steps;
        const float top = start.y + path.y * above + STEP; // The surface may rise
        auto get_surface = [&](float part) { return collisions->getSurfaceHeightBelow(start.x + path.x * part, start.z + path.z * part, top); };
        if (get_surface(below) < start.y + path.y * below)
            continue;

        for (int k = 0; k < REFINEMENTS; k++)
        {
            const float middle = (above + below) * 0.5f;
            (get_surface(middle) < start.y + path.y * middle ? above : below) = middle;
        }
        const Vector3 place = start + path * below;
        return Vector3(place.x, std::max(place.y, get_surface(below)), place.z);
    }
    return input.cursor;
}

bool TerrainObjectPlacer::SnapToTrack(TerrainEditorInput const& input, Placement& placement) const
{
    static const float RANGE = 12.f; // From the mouse to the track

    // The cursor is on the ground, which may be far behind a bridge or an embankment
    auto get_target = [&input](float height)
    {
        const std::pair<bool, Ogre::Real> hit = input.ray.intersects(Ogre::Plane(Vector3::UNIT_Y, Vector3(0.f, height, 0.f)));
        return (height > input.cursor.y && hit.first) ? input.ray.getPoint(hit.second) : input.cursor;
    };
    TrackPlace place;
    if (!FindStraightTrack(App::GetGameContext()->GetTerrain()->getObjectManager()->CollectRailTracks(), get_target, RANGE, place))
        return false;

    const Vector3 x_axis(Ogre::Math::Cos(Ogre::Degree(yaw)), 0.f, -Ogre::Math::Sin(Ogre::Degree(yaw)));
    const bool is_turned = vehicles ? (place.direction.dotProduct(x_axis) < 0.f)
        : ((get_target(place.position.y) - place.position).dotProduct(place.direction.crossProduct(Vector3::UNIT_Y)) < 0.f); // The building stands on the side of the mouse
    placement.position = place.position;
    placement.rotation = GetTrackRotation(is_turned ? -place.direction : place.direction);
    placement.is_snapped = true;
    return true;
}

bool TerrainObjectPlacer::SnapVehicle(TerrainEditorObjectPtr const& vehicle) const
{
    static const float RANGE = 4.f; // It has to come off again, too

    TrackPlace place;
    const Vector3 position = vehicle->position;
    if (!FindStraightTrack(App::GetGameContext()->GetTerrain()->getObjectManager()->CollectRailTracks(), [position](float) { return position; }, RANGE, place))
        return false;

    const Vector3 x_axis = TerrainObjectManager::CalcVehicleOrientation(vehicle) * Vector3::UNIT_X;
    vehicle->setPosition(place.position);
    vehicle->setRotation(GetTrackRotation(place.direction.dotProduct(x_axis) < 0.f ? -place.direction : place.direction));
    return true;
}

// ------------------------------------
// Edge to edge with other objects

static const float MAX_OVERLAP = 0.1f; //!< Of objects beside each other

typedef std::array<Ogre::Vector2, 4> Outline;

struct TerrainObjectPlacer::Neighbour
{
    Outline outline;
    Vector3 corners[4];
    float   base; //!< Height of its lowest point above its origin
    float   distance; //!< From the mouse
    bool    is_surface; //!< Has edges where others go on
};

static Outline GetOutline(std::array<Vector3, 4> const& corners)
{
    Outline outline;
    for (size_t i = 0; i < corners.size(); i++) { outline[i] = Ogre::Vector2(corners[i].x, corners[i].z); }
    return outline;
}

struct Range { float min, max; };

static Range Project(Outline const& outline, Ogre::Vector2 const& axis)
{
    Range range = { std::numeric_limits<float>::max(), -std::numeric_limits<float>::max() };
    for (Ogre::Vector2 const& corner : outline)
    {
        range.min = std::min(range.min, corner.dotProduct(axis));
        range.max = std::max(range.max, corner.dotProduct(axis));
    }
    return range;
}

/// How deep they are in each other; negative if they are apart
static float GetOverlap(Outline const& a, Outline const& b)
{
    float overlap = std::numeric_limits<float>::max();
    for (Outline const* outline : { &a, &b })
    {
        for (int i = 0; i < 2; i++)
        {
            const Ogre::Vector2 axis = ((*outline)[i + 1] - (*outline)[i]).normalisedCopy();
            const Range range_a = Project(a, axis), range_b = Project(b, axis);
            overlap = std::min(overlap, std::min(range_a.max, range_b.max) - std::max(range_a.min, range_b.min));
        }
    }
    return overlap;
}

/// Where a line across `along` cuts the outline
static Range GetCut(Outline const& outline, Ogre::Vector2 const& along, Ogre::Vector2 const& across, float place)
{
    Range cut = { std::numeric_limits<float>::max(), -std::numeric_limits<float>::max() };
    for (size_t i = 0; i < outline.size(); i++)
    {
        Ogre::Vector2 const& start = outline[i];
        Ogre::Vector2 const& end = outline[(i + 1) % outline.size()];
        const float from = start.dotProduct(across) - place, to = end.dotProduct(across) - place;
        if (std::min(from, to) > 0.001f || std::max(from, to) < -0.001f)
            continue;
        const bool is_crossing = std::abs(to - from) > 0.001f; // Else the edge lies on the line
        const float part = is_crossing ? Ogre::Math::Clamp(from / (from - to), 0.f, 1.f) : 0.f;
        const float first = (start + (end - start) * part).dotProduct(along), second = is_crossing ? first : end.dotProduct(along);
        cut.min = std::min({ cut.min, first, second });
        cut.max = std::max({ cut.max, first, second });
    }
    return cut;
}

/// How far `moved` must go along the direction to touch `other`; negative against it. False if it would pass by
static bool GetWayToTouch(Outline const& moved, Outline const& other, Ogre::Vector2 const& along, float& way)
{
    static const float MIN_CONTACT = 0.3f;

    const Ogre::Vector2 across(-along.y, along.x);
    const Range range_a = Project(moved, across), range_b = Project(other, across);
    const Range common = { std::max(range_a.min, range_b.min), std::min(range_a.max, range_b.max) };
    if (common.max - common.min < MIN_CONTACT)
        return false;

    const Range along_a = Project(moved, along), along_b = Project(other, along);
    const bool is_ahead = along_b.min + along_b.max > along_a.min + along_a.max;
    std::vector<float> places = { common.min, common.max }; // The narrowest place is at a corner of one of them
    for (Outline const* outline : { &moved, &other })
    {
        for (Ogre::Vector2 const& corner : *outline)
        {
            const float place = corner.dotProduct(across);
            if (place > common.min && place < common.max) { places.push_back(place); }
        }
    }
    float gap = std::numeric_limits<float>::max();
    for (float place : places)
    {
        const Range a = GetCut(moved, along, across, place), b = GetCut(other, along, across, place);
        gap = std::min(gap, is_ahead ? b.min - a.max : a.min - b.max);
    }
    way = is_ahead ? gap : -gap;
    return true;
}

bool TerrainObjectPlacer::GetGhostBox(Placement const& placement, Ogre::AxisAlignedBox& box, bool& mode_standard) const
{
    if (m_ghost_entity == nullptr || m_ghost_name != placement.odef)
        return false;

    ODefDocument* odef = App::GetGameContext()->GetTerrain()->getObjectManager()->FetchODef(placement.odef);
    box = m_ghost_entity->getMesh()->getBounds();
    box.scale(odef->header.scale);
    mode_standard = odef->mode_standard;
    return box.isFinite();
}

std::array<Ogre::Vector2, 4> TerrainObjectPlacer::GetGhostOutline(Placement const& placement) const
{
    Ogre::AxisAlignedBox box;
    bool mode_standard = false;
    this->GetGhostBox(placement, box, mode_standard);
    return GetOutline(TerrainObjectManager::GetGroundCorners(box, mode_standard, placement.position, placement.rotation));
}

std::vector<TerrainObjectPlacer::Neighbour> TerrainObjectPlacer::FindNeighbours(Vector3 const& cursor, float range, float min_size) const
{
    static const float MIN_WIDTH = 0.3f;
    static const float SEAM = 0.05f; // Between two of them, the mouse is on both
    static const float MAX_HEIGHT = 5.f; // Above or below the ground at the mouse
    static const float MAX_TILT = 0.25f;

    std::vector<Neighbour> neighbours;
    for (TerrainEditorObjectPtr const& object : App::GetGameContext()->GetTerrain()->getObjectManager()->GetEditorObjects())
    {
        if (object->special_object_type != TObjSpecialObject::NONE || !object->mesh_box.isFinite())
            continue;
        const float radius = std::max(object->mesh_box.getMinimum().length(), object->mesh_box.getMaximum().length()) * 2.f;
        if (object->position.squaredDistance(cursor) > Ogre::Math::Sqr(radius + range) || IsRail(object->name))
            continue;

        Neighbour neighbour;
        const std::array<Vector3, 4> corners = TerrainObjectManager::GetGroundCorners(object->mesh_box, object->mode_standard, object->position, object->rotation);
        std::copy(corners.begin(), corners.end(), neighbour.corners);
        neighbour.outline = GetOutline(corners);
        const float length = neighbour.outline[0].distance(neighbour.outline[1]), width = neighbour.outline[1].distance(neighbour.outline[2]);
        if (std::min(length, width) < MIN_WIDTH || std::max(length, width) < min_size || std::abs(corners[1].y - corners[0].y) > length * MAX_TILT
            || std::abs(corners[2].y - corners[1].y) > width * MAX_TILT || std::abs(corners[0].y - cursor.y) > MAX_HEIGHT)
            continue;

        const Vector3 low = object->mesh_box.getMinimum();
        neighbour.base = (TerrainObjectManager::CalcObjectOrientation(object->rotation, object->mode_standard)
            * (object->mode_standard ? Vector3(0.f, low.y, 0.f) : Vector3(0.f, 0.f, low.z))).y;

        // Outside of a rectangle
        const Ogre::Vector2 mouse(cursor.x, cursor.z);
        const Ogre::Vector2 x_axis = (neighbour.outline[1] - neighbour.outline[0]) / length, z_axis = (neighbour.outline[2] - neighbour.outline[1]) / width;
        const float x = (mouse - neighbour.outline[0]).dotProduct(x_axis), z = (mouse - neighbour.outline[0]).dotProduct(z_axis);
        const float beside_x = std::max({ -x, x - length, 0.f }), beside_z = std::max({ -z, z - width, 0.f });
        neighbour.distance = std::sqrt(beside_x * beside_x + beside_z * beside_z);
        if (neighbour.distance < SEAM) { neighbour.distance = 0.f; }
        if (neighbour.distance < range)
        {
            neighbour.is_surface = this->GetSurfaceEdges(object) != nullptr;
            neighbours.push_back(neighbour);
        }
    }

    // Pointing at an object puts it there, for instance on a paved area: then only those count which stand on it, too
    std::vector<Neighbour> under_mouse;
    std::copy_if(neighbours.begin(), neighbours.end(), std::back_inserter(under_mouse), [](Neighbour const& neighbour) { return neighbour.distance <= 0.f; });
    neighbours.erase(std::remove_if(neighbours.begin(), neighbours.end(), [&under_mouse](Neighbour const& neighbour)
    {
        return neighbour.distance <= 0.f || std::any_of(under_mouse.begin(), under_mouse.end(),
            [&neighbour](Neighbour const& area) { return GetOverlap(neighbour.outline, area.outline) < MAX_OVERLAP; });
    }), neighbours.end());
    return neighbours;
}

bool TerrainObjectPlacer::SnapToNeighbour(Vector3 const& cursor, std::vector<Neighbour> const& neighbours, Placement& placement, Edge& edge) const
{
    static const float MIN_REACH = 1.f, MAX_REACH = 6.f; // From where it would stand to the mouse
    static const float MIN_CONTACT = 0.5f;               // Share of the shorter edge
    static const float MIN_ALIGN = 0.5f, MAX_ALIGN = 3.f; // The corners snap, too

    Ogre::AxisAlignedBox box;
    bool mode_standard = false;
    if (!this->GetGhostBox(placement, box, mode_standard))
        return false;

    const Ogre::Vector2 mouse(cursor.x, cursor.z);
    Neighbour const* target = nullptr;
    for (Neighbour const& neighbour : neighbours)
    {
        if (target == nullptr || neighbour.distance < target->distance) { target = &neighbour; }
    }
    if (target == nullptr)
        return false;

    // The side where the mouse is
    const Ogre::Vector2 center = (target->outline[0] + target->outline[2]) * 0.5f;
    int side = 0;
    float farthest = -std::numeric_limits<float>::max();
    for (int i = 0; i < 4; i++)
    {
        const Ogre::Vector2 middle = (target->outline[i] + target->outline[(i + 1) % 4]) * 0.5f;
        const float outside = (mouse - middle).dotProduct((middle - center).normalisedCopy());
        if (outside > farthest)
        {
            farthest = outside;
            side = i;
        }
    }
    const Ogre::Vector2 start = target->outline[side], end = target->outline[(side + 1) % 4];
    const float length = start.distance(end);
    const Ogre::Vector2 along = (end - start) / length;
    const Ogre::Vector2 outwards = ((start + end) * 0.5f - center).normalisedCopy();

    const auto turns = m_quarter_turns.find(placement.odef);
    const Ogre::Vector2 x_axis = target->outline[1] - target->outline[0];
    const float snapped_yaw = Ogre::Math::RadiansToDegrees(std::atan2(-x_axis.y, x_axis.x)) + 90.f * (turns != m_quarter_turns.end() ? turns->second : 0);
    const Outline own = GetOutline(TerrainObjectManager::GetGroundCorners(box, mode_standard, Vector3::ZERO, Vector3(0.f, snapped_yaw, 0.f)));
    const Range own_along = Project(own, along), own_outwards = Project(own, outwards);
    const float width = own_along.max - own_along.min, depth = own_outwards.max - own_outwards.min;
    if (target->distance > depth * 0.5f + Ogre::Math::Clamp(depth * 0.5f, MIN_REACH, MAX_REACH))
        return false;

    // Along the edge its middle is where the mouse is, but the corners meet if they are close
    const float contact = std::min(width, length) * MIN_CONTACT;
    const float place = Ogre::Math::Clamp((mouse - start).dotProduct(along), contact - width * 0.5f, length - contact + width * 0.5f);
    float shift = 0.f, limit = Ogre::Math::Clamp(width * 0.15f, MIN_ALIGN, MAX_ALIGN);
    auto align = [&shift, &limit](float difference)
    {
        if (std::abs(difference) >= limit)
            return;
        limit = std::abs(difference);
        shift = difference;
    };
    align(width * 0.5f - place);
    align(length - width * 0.5f - place);
    align(length * 0.5f - place);
    auto get_position = [&](float where)
    {
        const Ogre::Vector2 middle = start + along * where;
        return middle - along * ((own_along.min + own_along.max) * 0.5f) - outwards * own_outwards.min;
    };
    auto set_position = [&placement](Ogre::Vector2 const& position)
    {
        placement.position.x = position.x;
        placement.position.z = position.y;
    };
    placement.rotation = Vector3(0.f, snapped_yaw, 0.f);
    set_position(get_position(place));
    const Outline outline = this->GetGhostOutline(placement);
    for (Neighbour const& neighbour : neighbours) // In a corner it touches both
    {
        float way = 0.f;
        if (&neighbour != target && GetWayToTouch(outline, neighbour.outline, along, way)) { align(way); }
    }
    const float where = place + shift;
    set_position(get_position(where));

    if (keep_on_ground)
    {
        const float part = Ogre::Math::Clamp(where / length, 0.f, 1.f);
        placement.position.y = target->corners[side].y + (target->corners[(side + 1) % 4].y - target->corners[side].y) * part - target->base + height_offset;
    }
    placement.is_snapped = true;
    edge.along = Vector3(along.x, 0.f, along.y);
    edge.distance = target->distance;
    return true;
}

TerrainObjectPlacer::SnapTarget TerrainObjectPlacer::SnapObject(Vector3 const& cursor, Placement& placement) const
{
    static const float RANGE = 6.f;           // Between two houses along a road
    static const float MIN_SIZE_SHARE = 0.25f; // A house doesn't stand at a post
    static const int   MAX_ATTEMPTS = 4;      // In a bend the direction changes on the way

    Ogre::AxisAlignedBox box;
    bool mode_standard = false;
    if (!this->GetGhostBox(placement, box, mode_standard)) // Its size isn't known
        return SnapTarget::NONE;

    // The boxes of paved areas and road pieces contain their embankments; they dock where the surface ends
    static const std::vector<SurfaceEdge> NO_EDGES;
    ODefDocument* odef = App::GetGameContext()->GetTerrain()->getObjectManager()->FetchODef(placement.odef);
    std::vector<SurfaceEdge> const& surface_edges = snap_to_objects ? this->GetSurfaceEdges(m_ghost_entity->getMesh(), odef->header.scale, mode_standard) : NO_EDGES;
    if (!surface_edges.empty() && this->SnapToSurface(cursor, surface_edges, placement))
        return SnapTarget::SURFACE;

    std::vector<Neighbour> neighbours;
    if (snap_to_objects)
    {
        const Outline outline = this->GetGhostOutline(placement);
        const float size = std::max(outline[0].distance(outline[1]), outline[1].distance(outline[2]));
        neighbours = this->FindNeighbours(cursor, size * 1.5f + RANGE, size * MIN_SIZE_SHARE);
        if (!surface_edges.empty())
        {
            neighbours.erase(std::remove_if(neighbours.begin(), neighbours.end(), [](Neighbour const& neighbour) { return neighbour.is_surface; }), neighbours.end());
        }
    }

    Edge road_edge, object_edge;
    Placement at_object = placement, at_road = placement;
    const bool is_at_object = snap_to_objects && this->SnapToNeighbour(cursor, neighbours, at_object, object_edge);
    if (snap_to_roads && this->SnapToRoad(cursor, at_road, road_edge))
    {
        // Along the road up to the next object
        const float road_distance = road_edge.distance;
        Vector3 place = cursor;
        bool touches = false;
        for (int attempt = 0; attempt < MAX_ATTEMPTS; attempt++)
        {
            const Outline outline = this->GetGhostOutline(at_road);
            const Range width = Project(outline, Ogre::Vector2(road_edge.along.x, road_edge.along.z));
            float nearest = std::numeric_limits<float>::max();
            for (Neighbour const& neighbour : neighbours)
            {
                float way = 0.f;
                if (GetWayToTouch(outline, neighbour.outline, Ogre::Vector2(road_edge.along.x, road_edge.along.z), way)
                    && std::abs(way) < std::abs(nearest)) { nearest = way; }
            }
            if (std::abs(nearest) > std::max(RANGE, (width.max - width.min) * 0.5f))
                break;

            Placement next = placement;
            Edge next_edge;
            if (!this->SnapToRoad(place + road_edge.along * nearest, next, next_edge))
                break;
            place += road_edge.along * nearest;
            at_road = next;
            road_edge = next_edge;
            touches = true;
            if (std::abs(nearest) < 0.01f)
                break;
        }

        const Outline outline = this->GetGhostOutline(at_road);
        const bool is_blocked = std::any_of(neighbours.begin(), neighbours.end(), [&outline](Neighbour const& neighbour)
            { return GetOverlap(outline, neighbour.outline) > MAX_OVERLAP; });
        if (!is_at_object || (!is_blocked && (touches || road_distance <= object_edge.distance)))
        {
            placement = at_road;
            return SnapTarget::ROAD;
        }
    }
    if (!is_at_object)
        return SnapTarget::NONE;
    placement = at_object;
    return SnapTarget::OBJECT;
}

// ------------------------------------
// Paved areas and road pieces

/// Of a mesh which isn't turned
static float GetFlatSize(Ogre::AxisAlignedBox const& mesh_box, bool mode_standard)
{
    const Vector3 size = mesh_box.getSize();
    return std::max(size.x, mode_standard ? size.z : size.y);
}

std::vector<SurfaceEdge> const& TerrainObjectPlacer::GetSurfaceEdges(Ogre::MeshPtr const& mesh, Vector3 const& scale, bool mode_standard) const
{
    const std::string key = fmt::format("{} {} {} {} {}", mesh->getName(), scale.x, scale.y, scale.z, mode_standard);
    auto found = m_edges_in_meshes.find(key);
    if (found == m_edges_in_meshes.end())
    {
        // Reading a large model takes a moment, and only the size is needed to rule out most of them
        Ogre::AxisAlignedBox upright;
        Ogre::AxisAlignedBox box = mesh->getBounds();
        if (box.isFinite())
        {
            box.scale(scale);
            const Ogre::Quaternion orientation = TerrainObjectManager::CalcObjectOrientation(Vector3::ZERO, mode_standard);
            for (Vector3 const& corner : box.getAllCorners()) { upright.merge(orientation * corner); }
        }
        std::vector<SurfaceEdge> edges;
        if (upright.isFinite() && IsFlatPiece(upright.getMinimum(), upright.getMaximum()))
        {
            edges = FindSurfaceEdges(App::GetGameContext()->GetTerrain()->getObjectManager()->GetMeshTriangles(mesh, scale, mode_standard));
            LOG(fmt::format("[RoR|TerrainEditor] '{}': {} edges to dock other pieces found", mesh->getName(), edges.size()));
        }
        found = m_edges_in_meshes.emplace(key, std::move(edges)).first;
    }
    return found->second;
}

std::vector<SurfaceEdge> const* TerrainObjectPlacer::GetSurfaceEdges(TerrainEditorObjectPtr const& object) const
{
    if (object->special_object_type != TObjSpecialObject::NONE || !object->mesh_box.isFinite()
        || !object->static_object_node || object->static_object_node->numAttachedObjects() == 0)
        return nullptr;

    Ogre::MovableObject* attached = object->static_object_node->getAttachedObject(0);
    if (attached->getMovableType() != Ogre::MOT_ENTITY)
        return nullptr;

    std::vector<SurfaceEdge> const& edges = this->GetSurfaceEdges(static_cast<Ogre::Entity*>(attached)->getMesh(), object->static_object_node->getScale(), object->mode_standard);
    return edges.empty() ? nullptr : &edges;
}

std::vector<SurfaceEdge> TerrainObjectPlacer::FindSurfaceEdgesAround(Vector3 const& position, float range, TerrainEditorObject const* skipped) const
{
    std::vector<SurfaceEdge> result;
    for (TerrainEditorObjectPtr const& object : App::GetGameContext()->GetTerrain()->getObjectManager()->GetEditorObjects())
    {
        if (object.GetRef() == skipped || !object->mesh_box.isFinite())
            continue;
        const float radius = std::max(object->mesh_box.getMinimum().length(), object->mesh_box.getMaximum().length()) * 2.f; // Of any corner
        if (object->position.squaredDistance(position) > Ogre::Math::Sqr(radius + range))
            continue;

        std::vector<SurfaceEdge> const* edges = this->GetSurfaceEdges(object);
        if (edges == nullptr)
            continue;
        const Ogre::Quaternion orientation = TerrainObjectManager::CalcObjectOrientation(object->rotation, true);
        for (SurfaceEdge const& edge : *edges) { result.push_back({ object->position + orientation * edge.start, object->position + orientation * edge.end }); }
    }
    return result;
}

bool TerrainObjectPlacer::SnapToSurface(Vector3 const& cursor, std::vector<SurfaceEdge> const& own, Placement& placement) const
{
    static const float REACH = 0.35f, MIN_REACH = 2.f, MAX_REACH = 25.f; // Share of its size; meters
    static const float MAX_HEIGHT = 20.f; // Level pieces go on where the ground doesn't

    Ogre::AxisAlignedBox box;
    bool mode_standard = false;
    if (!this->GetGhostBox(placement, box, mode_standard))
        return false;

    const float size = GetFlatSize(box, mode_standard);
    const auto known_side = m_dock_sides.find(placement.odef);
    SurfaceDockQuery query;
    query.position = cursor;
    query.yaw = yaw;
    query.max_distance = Ogre::Math::Clamp(size * REACH, MIN_REACH, MAX_REACH);
    query.max_height = MAX_HEIGHT;
    query.is_pointing = true;
    query.choice = (known_side != m_dock_sides.end()) ? known_side->second : 0;
    SurfaceDock dock;
    if (!FindSurfaceDock(own, this->FindSurfaceEdgesAround(cursor, size * 2.f + query.max_distance, nullptr), query, dock))
        return false;

    placement.position = dock.position + Vector3(0.f, height_offset, 0.f);
    placement.rotation = Vector3(0.f, dock.yaw, 0.f);
    placement.is_snapped = true;
    return true;
}

bool TerrainObjectPlacer::DockSurface(TerrainEditorObjectPtr const& object)
{
    static const float REACH = 0.075f, MIN_REACH = 1.5f, MAX_REACH = 5.f; // Share of its size; meters. It has to come off again, too
    static const float MAX_HEIGHT = 3.f;
    static const float MAX_TURN = 10.f;
    static const float UPRIGHT = 0.9999f;

    std::vector<SurfaceEdge> const* own = this->GetSurfaceEdges(object);
    const Ogre::Quaternion orientation = TerrainObjectManager::CalcObjectOrientation(object->rotation, true);
    if (own == nullptr || (orientation * Vector3::UNIT_Y).y < UPRIGHT)
        return false;

    const float size = GetFlatSize(object->mesh_box, object->mode_standard);
    const Vector3 x_axis = orientation * Vector3::UNIT_X;
    SurfaceDockQuery query;
    query.position = object->position;
    query.yaw = Ogre::Math::RadiansToDegrees(std::atan2(-x_axis.z, x_axis.x));
    query.max_distance = Ogre::Math::Clamp(size * REACH, MIN_REACH, MAX_REACH);
    query.max_height = MAX_HEIGHT;
    query.max_turn = MAX_TURN;
    SurfaceDock dock;
    if (!FindSurfaceDock(*own, this->FindSurfaceEdgesAround(object->position, size * 2.f + query.max_distance, object.GetRef()), query, dock))
        return false;

    object->setPosition(dock.position);
    object->setRotation(Vector3(0.f, dock.yaw, 0.f));
    return true;
}

bool TerrainObjectPlacer::SnapToRoad(Vector3 const& cursor, Placement& placement, Edge& road_edge) const
{
    static const float ROAD_HEIGHT = 0.2f;     // Surface above the ground
    static const float REACH = 6.f;            // From where it would stand to the mouse
    static const float MAX_OVERSHOOT = 3.f;    // Behind the end of a road
    static const float TOLERANCE = 0.02f;
    static const int   MAX_ATTEMPTS = 4, NUM_SAMPLES = 9;

    // The object as it stands without any rotation
    TerrainPtr terrain = App::GetGameContext()->GetTerrain();
    Ogre::AxisAlignedBox box, ground;
    bool mode_standard = false;
    if (!this->GetGhostBox(placement, box, mode_standard))
        return false;
    for (Vector3 const& corner : TerrainObjectManager::GetGroundCorners(box, mode_standard, Vector3::ZERO, Vector3::ZERO)) { ground.merge(corner); }
    const Vector3 low = ground.getMinimum(), high = ground.getMaximum(), size = ground.getSize(), center = ground.getCenter();
    const auto known_side = m_road_sides.find(placement.odef);
    const int side = (known_side != m_road_sides.end()) ? known_side->second : 0;
    const float front = std::array<float, 4>{ high.z, high.x, -low.z, -low.x }[side];
    const float depth = (side % 2 == 0) ? size.z : size.x, width = (side % 2 == 0) ? size.x : size.z;

    std::vector<TerrainRoadBuilder::Segment> segments; // Which it could touch
    const float range = depth * 0.5f + REACH;
    float nearest = range;
    TerrainRoadBuilder::Segment const* road = nullptr;
    ProceduralManagerPtr manager = terrain->getProceduralManager();
    for (int i = 0; i < manager->getNumObjects(); i++)
    {
        for (TerrainRoadBuilder::Segment const& segment : TerrainRoadBuilder::GetSegments(manager->getObject(i)))
        {
            if (segment.is_on_ground && !segment.is_railway && !segment.IsRamp() && segment.GetDistance(cursor.x, cursor.z) < range + depth + width)
            {
                segments.push_back(segment);
            }
        }
    }
    for (TerrainRoadBuilder::Segment const& segment : segments)
    {
        const float distance = segment.GetDistance(cursor.x, cursor.z);
        if (distance < 0.f) // Pointing at the road itself puts it there
            return false;
        if (distance < nearest)
        {
            nearest = distance;
            road = &segment;
        }
    }
    if (road == nullptr)
        return false;

    const Vector3 path(road->end.x - road->start.x, 0.f, road->end.z - road->start.z);
    const float length = path.length();
    if (length < 0.01f)
        return false;
    const Vector3 along = path / length;
    const Vector3 to_cursor(cursor.x - road->start.x, 0.f, cursor.z - road->start.z);
    const float place = to_cursor.dotProduct(along);
    if (place < -MAX_OVERSHOOT || place > length + MAX_OVERSHOOT)
        return false;

    Vector3 outwards(-along.z, 0.f, along.x);
    if (outwards.dotProduct(to_cursor) < 0.f) { outwards = -outwards; }
    const float part = Ogre::Math::Clamp(place / length, 0.f, 1.f);
    Vector3 edge = road->start + (road->end - road->start) * part;
    edge += along * (place - part * length) + outwards * road->half_width;

    // In a bend its ends would stand on the road
    for (int attempt = 0; attempt < MAX_ATTEMPTS; attempt++)
    {
        float gap = 0.f;
        for (int i = 0; i < NUM_SAMPLES; i++)
        {
            const Vector3 point = edge + along * (width * (static_cast<float>(i) / (NUM_SAMPLES - 1) - 0.5f));
            for (TerrainRoadBuilder::Segment const& segment : segments) { gap = std::min(gap, segment.GetDistance(point.x, point.z)); }
        }
        if (gap > -TOLERANCE)
            break;
        edge -= outwards * gap;
    }

    const float snapped_yaw = Ogre::Math::RadiansToDegrees(std::atan2(-outwards.x, -outwards.z)) - 90.f * side;
    const float shift = (YawRotation(snapped_yaw) * center).dotProduct(along); // Its middle is where the mouse is
    const float height = placement.position.y;
    placement.position = edge + outwards * front - along * shift;
    placement.position.y = keep_on_ground ? edge.y - ROAD_HEIGHT + height_offset : height;
    placement.rotation = Vector3(0.f, snapped_yaw, 0.f);
    placement.is_snapped = true;
    road_edge = { along, nearest };
    return true;
}

void TerrainObjectPlacer::Rotate(float degrees)
{
    if (this->IsVehicleOnTrack())
    {
        yaw = std::fmod(yaw + 180.f, 360.f);
        return;
    }
    if (m_snapped_to == SnapTarget::SURFACE)
    {
        m_dock_sides[object_name] += (degrees > 0.f) ? 1 : -1;
        return;
    }
    if (m_snapped_to != SnapTarget::NONE)
    {
        int& side = (m_snapped_to == SnapTarget::ROAD) ? m_road_sides[object_name] : m_quarter_turns[object_name];
        const bool is_forward = (degrees > 0.f) == (m_snapped_to == SnapTarget::OBJECT);
        side = (side + (is_forward ? 1 : 3)) % 4;
        return;
    }
    yaw = std::fmod(yaw + degrees + 360.f, 360.f);
}

void TerrainObjectPlacer::RotateFinely(float degrees)
{
    if (this->IsVehicleOnTrack())
        return; // The track decides about the direction

    if (m_snapped_to == SnapTarget::NONE)
    {
        this->Rotate(degrees);
        return;
    }
    m_snapped_turn = std::fmod(m_snapped_turn + degrees, 360.f);
    m_turned_object = object_name;
}

void TerrainObjectPlacer::Update(TerrainEditorInput const& input, float dt)
{
    TerrainObjectManager* objects = App::GetGameContext()->GetTerrain()->getObjectManager();
    const std::string& name = rails ? rail_name : (vehicles ? vehicle_name : object_name);

    if (rails && input.finish)
    {
        this->FinishTrack();
    }
    if (!rails && input.finish)
    {
        (vehicles ? vehicle_name : object_name).clear();
    }
    m_is_rail_snapped = false;
    m_is_vehicle_on_track = false;
    m_snapped_to = SnapTarget::NONE;
    if (input.cursor_valid && input.shift)
    {
        this->DestroyGhost();
        if (input.pressed)
        {
            this->DeleteNearest(input.cursor);
        }
        return;
    }

    if (rails && !m_is_rail_in_hand)
    {
        if (input.pressed) { this->TakeRail(); }
        return;
    }

    if (!input.cursor_valid || name.empty())
    {
        this->DestroyGhost();
        return;
    }

    Placement placement;
    if (rails && IsRail(name))
    {
        placement = this->SnapRail(input.cursor);
        m_is_rail_snapped = placement.is_snapped;
        placement.clears_vegetation = true;
    }
    else if (vehicles)
    {
        // The spawner puts it on the surface or on the water, now and whenever the terrain loads
        placement.odef = name;
        placement.special_type = vehicle_type;
        placement.is_on_surface = vehicle_type != TObjSpecialObject::BOAT;
        placement.position = placement.is_on_surface ? FindSurface(input) : input.cursor;
        placement.rotation = Vector3(0.f, yaw, 0.f);
        m_is_vehicle_on_track = snap_to_tracks && vehicle_type != TObjSpecialObject::BOAT && this->SnapToTrack(input, placement);
        m_vehicle_position = placement.position;
        m_vehicle_rotation = placement.rotation;
    }
    else
    {
        placement.odef = name;
        placement.position = input.cursor;
        if (!keep_on_ground && m_has_level)
        {
            placement.position.y = m_level;
        }
        placement.position.y += height_offset;
        placement.rotation = Vector3(0.f, yaw, 0.f);
        if (tilt_to_slope && !rails)
        {
            TerrainPtr terrain = App::GetGameContext()->GetTerrain();
            const float x = input.cursor.x, z = input.cursor.z;
            const Vector3 normal = Vector3(terrain->getHeightAt(x - 1.f, z) - terrain->getHeightAt(x + 1.f, z), 2.f,
                terrain->getHeightAt(x, z - 1.f) - terrain->getHeightAt(x, z + 1.f)).normalisedCopy();
            // Same order as `TerrainObjectManager::LoadTerrainObject()`: X, then Y, then Z
            Ogre::Matrix3 matrix;
            (Vector3::UNIT_Y.getRotationTo(normal) * YawRotation(yaw)).ToRotationMatrix(matrix);
            Ogre::Radian rx, ry, rz;
            matrix.ToEulerAnglesXYZ(rx, ry, rz);
            placement.rotation = Vector3(rx.valueDegrees(), ry.valueDegrees(), rz.valueDegrees());
        }
    }
    if (!rails && !vehicles)
    {
        placement.clears_vegetation = clear_vegetation;
        const bool is_on_track = IsTrainSpawner(name) && this->SnapToTrack(input, placement);
        if (!is_on_track && !IsRail(name)) { m_snapped_to = this->SnapObject(input.cursor, placement); }
        if (m_snapped_to == SnapTarget::NONE || m_turned_object != name) { m_snapped_turn = 0.f; }
        if (m_snapped_to != SnapTarget::NONE) { placement.rotation.y += m_snapped_turn; }
    }
    if (!vehicles) // Their meshes aren't known before spawning; the panel draws an outline
    {
        this->UpdateGhost(placement);
    }

    if (input.pressed)
    {
        placement.instance_name = objects->MakeEditorInstanceName();
        placement.type = "";
        placement.tobj_cache_id = objects->GetEditorTobjIndex();
        const size_t count = objects->GetEditorObjects().size();
        this->PlaceUndoable(placement);
        if (objects->GetEditorObjects().size() > count)
        {
            m_placed.push_back(placement.instance_name);
            m_is_track_begun = rails;
            if (!vehicles)
            {
                m_level = placement.position.y - height_offset;
                m_has_level = true;
            }
        }
    }
}

void TerrainObjectPlacer::PlaceObject(std::string const& odef_name, Vector3 const& position, Vector3 const& rotation)
{
    TerrainObjectManager* objects = App::GetGameContext()->GetTerrain()->getObjectManager();
    Placement placement;
    placement.odef = odef_name;
    placement.instance_name = objects->MakeEditorInstanceName();
    placement.tobj_cache_id = objects->GetEditorTobjIndex();
    placement.position = position;
    placement.rotation = rotation;
    placement.clears_vegetation = clear_vegetation || IsRail(odef_name);
    this->PlaceUndoable(placement);
}

void TerrainObjectPlacer::PlaceUndoable(Placement placement)
{
    TerrainObjectManager* objects = App::GetGameContext()->GetTerrain()->getObjectManager();
    const size_t count = objects->GetEditorObjects().size();
    this->Place(placement);
    if (objects->GetEditorObjects().size() == count)
        return; // Couldn't be loaded

    m_history.BeginGroup();
    m_history.Push(std::make_unique<PlaceCommand>(*this, placement, /*is_removal:*/false));
    const TerrainEditorObjectPtr object = objects->GetEditorObjects().back();
    this->ClearTreesUnder(object);
    const std::string switch_name = (placement.special_type == TObjSpecialObject::NONE) ? GetSwitchName(placement.odef) : "";
    if (!switch_name.empty())
    {
        placement.odef = switch_name;
        placement.special_type = TObjSpecialObject::LOAD;
        placement.instance_name = objects->MakeEditorInstanceName();
        this->Place(placement);
        m_history.Push(std::make_unique<PlaceCommand>(*this, placement, /*is_removal:*/false));
    }
    m_history.EndGroup();
}

void TerrainObjectPlacer::SetClearsVegetation(std::vector<TerrainEditorObjectPtr> const& changed, bool clears_vegetation)
{
    TerrainObjectManager* objects = App::GetGameContext()->GetTerrain()->getObjectManager();
    m_history.BeginGroup();
    for (TerrainEditorObjectPtr const& object : changed)
    {
        if (!CanClearVegetation(object) || object->clears_vegetation == clears_vegetation)
            continue;

        objects->EnsureUniqueInstanceName(object);
        auto command = std::make_unique<VegetationCommand>(object->instance_name, clears_vegetation);
        command->Redo();
        m_history.Push(std::move(command));
        this->ClearTreesUnder(object);
    }
    m_history.EndGroup();
}

bool TerrainObjectPlacer::CanClearVegetation(TerrainEditorObjectPtr const& object)
{
    return object->special_object_type == TObjSpecialObject::NONE && object->mesh_box.isFinite();
}

void TerrainObjectPlacer::ClearTreesUnder(TerrainEditorObjectPtr const& object)
{
    RoadFootprint footprint;
    if (object->clears_vegetation && App::GetGameContext()->GetTerrain()->getObjectManager()->AddObjectFootprint(footprint, object))
    {
        m_tree_painter.DeleteTreesWhere([&footprint](float x, float z) { return footprint.CoversTree(x, z); });
    }
}

void TerrainObjectPlacer::Delete(TerrainEditorObjectID_t id)
{
    static const float SAME_PLACE = 0.05f;

    TerrainEditorObjectPtrVec const& list = App::GetGameContext()->GetTerrain()->getObjectManager()->GetEditorObjects();
    const TerrainEditorObjectPtr object = list[id];
    m_history.BeginGroup();
    this->DeleteAlone(id);
    for (int i = 0; i < static_cast<int>(list.size()); i++) // A turnout and its switch go together
    {
        const bool belongs_to_it = GetSwitchName(list[i]->name) == object->name || GetSwitchName(object->name) == list[i]->name;
        if (belongs_to_it && list[i]->position.positionEquals(object->position, SAME_PLACE))
        {
            this->DeleteAlone(i);
            break;
        }
    }
    m_history.EndGroup();
}

void TerrainObjectPlacer::DeleteAlone(TerrainEditorObjectID_t id)
{
    TerrainObjectManager* objects = App::GetGameContext()->GetTerrain()->getObjectManager();
    TerrainEditorObjectPtr object = objects->GetEditorObjects()[id];
    objects->EnsureUniqueInstanceName(object);

    Placement placement;
    placement.odef = object->name;
    placement.instance_name = object->instance_name;
    placement.type = object->type;
    placement.comments = object->tobj_comments;
    placement.position = object->position;
    placement.rotation = object->rotation;
    placement.rendering_distance = object->rendering_distance;
    placement.clears_vegetation = object->clears_vegetation;
    placement.tobj_cache_id = object->tobj_cache_id;
    placement.special_type = object->special_object_type;
    placement.is_on_surface = object->is_on_surface;

    objects->destroyObject(placement.instance_name);
    m_history.Push(std::make_unique<PlaceCommand>(*this, placement, /*is_removal:*/true));
}

void TerrainObjectPlacer::Place(Placement const& p)
{
    TerrainObjectManager* objects = App::GetGameContext()->GetTerrain()->getObjectManager();
    if (p.special_type != TObjSpecialObject::NONE)
    {
        objects->ProcessPredefinedActor(p.tobj_cache_id, p.odef, p.position, p.rotation, p.special_type);
        TerrainEditorObjectPtr vehicle = objects->GetEditorObjects().back();
        vehicle->instance_name = p.instance_name;
        vehicle->tobj_comments = p.comments;
        vehicle->is_on_surface = p.is_on_surface;
        objects->SpawnSinglePredefinedActor(vehicle);
        return;
    }
    if (objects->RestoreEditorObject(p.tobj_cache_id, p.odef, p.position, p.rotation, p.instance_name, p.type, p.comments, p.rendering_distance)
        && p.clears_vegetation)
    {
        objects->SetClearsVegetation(objects->GetEditorObjects().back(), true);
    }
}

TerrainObjectPlacer::Placement TerrainObjectPlacer::SnapRail(Vector3 const& cursor) const
{
    auto const& table = GetRailPieces();
    std::vector<RailEnd> const& ends = table.at(rail_name);
    RailEnd const& attach = ends[rail_end % ends.size()];

    // Collect the ends of the rails on the terrain; an end which meets another one is taken
    struct WorldEnd { Vector3 position; float heading; };
    std::vector<WorldEnd> world_ends;
    auto get_heading = [](Vector3 const& direction) { return Ogre::Math::RadiansToDegrees(std::atan2(-direction.z, direction.x)); };
    for (TerrainEditorObjectPtr const& object : App::GetGameContext()->GetTerrain()->getObjectManager()->GetEditorObjects())
    {
        auto found = table.find(object->name);
        if (found == table.end() || !object->static_object_node)
            continue;

        // Turnouts in a railway may be tilted
        for (WorldRailEnd const& end : GetRailEnds(object->name, object->position, TerrainObjectManager::CalcObjectOrientation(object->rotation, /*mode_standard:*/true)))
        {
            world_ends.push_back({ end.position, get_heading(end.direction) });
        }
    }
    ProceduralManagerPtr manager = App::GetGameContext()->GetTerrain()->getProceduralManager();
    for (int i = 0; i < manager->getNumObjects(); i++)
    {
        ProceduralObjectPtr track = manager->getObject(i);
        const int count = track->getNumPoints();
        if (!ProceduralManager::IsRailway(track) || count < 2)
            continue;

        world_ends.push_back({ track->points[0]->position, get_heading(track->points[0]->position - track->points[1]->position) });
        world_ends.push_back({ track->points[count - 1]->position, get_heading(track->points[count - 1]->position - track->points[count - 2]->position) });
    }

    float nearest = m_is_track_begun ? SNAP_DISTANCE : FIRST_SNAP_DISTANCE;
    WorldEnd const* target = nullptr;
    for (WorldEnd const& end : world_ends)
    {
        const float distance = Ogre::Vector2(end.position.x - cursor.x, end.position.z - cursor.z).length();
        const bool taken = std::any_of(world_ends.begin(), world_ends.end(), [&end](WorldEnd const& other)
            { return &other != &end && other.position.distance(end.position) < 0.5f; });
        if (distance < nearest && !taken)
        {
            nearest = distance;
            target = &end;
        }
    }

    Placement placement;
    placement.odef = rail_name;
    if (target)
    {
        placement.is_snapped = true;
        const float piece_yaw = target->heading + 180.f - attach.heading;
        placement.rotation = Vector3(0.f, piece_yaw, 0.f);
        placement.position = target->position - YawRotation(piece_yaw) * Vector3(attach.x, 0.f, attach.z);
    }
    else
    {
        placement.rotation = Vector3(0.f, yaw, 0.f);
        placement.position = cursor + Vector3(0.f, RAIL_HEIGHT, 0.f);
    }
    return placement;
}

void TerrainObjectPlacer::UpdateGhost(Placement const& placement)
{
    Ogre::SceneManager* scene = App::GetGfxScene()->GetSceneManager();
    if (m_ghost_name != placement.odef)
    {
        this->DestroyGhost();
        m_ghost_name = placement.odef;
        ODefDocument* odef = App::GetGameContext()->GetTerrain()->getObjectManager()->FetchODef(placement.odef);
        if (odef && odef->header.mesh_name != "none")
        {
            try
            {
                m_ghost_entity = scene->createEntity("TerrainEditorGhost", odef->header.mesh_name, Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME);
                m_ghost_entity->setCastShadows(false);
                m_ghost_node = scene->getRootSceneNode()->createChildSceneNode();
                m_ghost_node->setScale(odef->header.scale);
                m_ghost_node->attachObject(m_ghost_entity);
            }
            catch (...)
            {
                RoR::HandleGenericException(fmt::format("Preview of object '{}'", placement.odef));
            }
        }
    }

    if (m_ghost_node)
    {
        // Same transform as `TerrainObjectManager::LoadTerrainObject()`
        ODefDocument* odef = App::GetGameContext()->GetTerrain()->getObjectManager()->FetchODef(placement.odef); // Cached
        m_ghost_node->setPosition(placement.position);
        m_ghost_node->setOrientation(TerrainObjectManager::CalcObjectOrientation(placement.rotation, odef->mode_standard));
    }
}

void TerrainObjectPlacer::DestroyGhost()
{
    Ogre::SceneManager* scene = App::GetGfxScene()->GetSceneManager();
    if (m_ghost_node)
    {
        scene->destroySceneNode(m_ghost_node);
        m_ghost_node = nullptr;
    }
    if (m_ghost_entity)
    {
        scene->destroyEntity(m_ghost_entity);
        m_ghost_entity = nullptr;
    }
    m_ghost_name.clear();
}

void TerrainObjectPlacer::DeleteNearest(Vector3 const& position)
{
    float nearest = DELETE_DISTANCE;
    TerrainEditorObjectID_t found = TERRAINEDITOROBJECTID_INVALID;
    TerrainEditorObjectPtrVec const& list = App::GetGameContext()->GetTerrain()->getObjectManager()->GetEditorObjects();
    for (int i = 0; i < static_cast<int>(list.size()); i++)
    {
        const Vector3 pos = list[i]->getPosition();
        const float distance = Ogre::Vector2(pos.x - position.x, pos.z - position.z).length();
        const bool is_vehicle = list[i]->special_object_type != TObjSpecialObject::NONE;
        if (is_vehicle == vehicles && (is_vehicle || list[i]->static_object_node) && distance < nearest)
        {
            nearest = distance;
            found = i;
        }
    }
    if (found != TERRAINEDITOROBJECTID_INVALID)
    {
        this->Delete(found);
    }
}

void TerrainObjectPlacer::RemoveLast()
{
    TerrainEditorObjectPtrVec const& list = App::GetGameContext()->GetTerrain()->getObjectManager()->GetEditorObjects();
    while (!m_placed.empty())
    {
        const std::string name = m_placed.back();
        m_placed.pop_back();
        for (int i = 0; i < static_cast<int>(list.size()); i++)
        {
            if (list[i]->instance_name == name) // Else it's gone already (undo)
            {
                this->Delete(i);
                return;
            }
        }
    }
}

void TerrainObjectPlacer::Deactivate()
{
    this->FinishTrack();
    m_is_rail_in_hand = true;
}

void TerrainObjectPlacer::FinishTrack()
{
    this->DestroyGhost();
    m_is_rail_in_hand = false;
    m_is_rail_snapped = false;
    m_is_track_begun = false;
}

void TerrainObjectPlacer::MirrorRail()
{
    if (rail_name == "rail1tPnt190r634dL")
        rail_name = "rail1tPnt190r634dR";
    else if (rail_name == "rail1tPnt190r634dR")
        rail_name = "rail1tPnt190r634dL";
    else
        rail_end = (rail_end + 1) % 2;
}

bool TerrainObjectPlacer::IsMapObject(std::string const& name)
{
    this->GetObjectNames();
    return m_map_objects.count(name) > 0;
}

bool TerrainObjectPlacer::IsOwnObject(std::string const& name)
{
    this->GetObjectNames();
    return m_own_objects.count(name) > 0;
}

bool TerrainObjectPlacer::IsRail(std::string const& name)
{
    return GetRailPieces().count(name) > 0;
}
