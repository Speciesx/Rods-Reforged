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
#include <map>
#include <set>

using namespace RoR;
using Ogre::Vector3;

const char* const TerrainObjectPlacer::BUILDINGS_FOLDER = "Buildings";
const char* const TerrainObjectPlacer::TREES_FOLDER = "Trees";
const char* const TerrainObjectPlacer::BUSHES_FOLDER = "Bushes";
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

/// Own objects: a folder next to 'projects' with .odef files, meshes, materials and textures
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
                "for a mesh which stands along the Z axis, add an upright copy: 'Oak.mesh' -> 'OakPagedGeo.mesh' (same for collision meshes).\r\n";
            std::ofstream(std::filesystem::u8path(PathCombine(folder, "README.txt")), std::ios::binary) << readme;
        }

        for (const char* name : {BUILDINGS_FOLDER, TREES_FOLDER, BUSHES_FOLDER})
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
    std::set<std::string> names;
    const std::string group = EnsureContentGroup();
    if (!group.empty())
    {
        const std::filesystem::path root = std::filesystem::u8path(PathCombine(App::sys_user_dir->getStr(), "editor_content"));
        Ogre::FileInfoListPtr files = Ogre::ResourceGroupManager::getSingleton().findResourceFileInfo(group, "*.odef");
        for (Ogre::FileInfo const& file : *files)
        {
            const std::filesystem::path location = std::filesystem::u8path(file.archive->getName()).lexically_relative(root);
            if (!location.empty() && Ogre::StringUtil::match(location.begin()->string(), folder, /*caseSensitive:*/false))
            {
                names.insert(file.basename.substr(0, file.basename.size() - 5));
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

bool TerrainObjectPlacer::SnapToTrack(Vector3 const& cursor, Placement& placement) const
{
    static const float RANGE = 12.f;           // From the mouse to the track
    static const float SEARCH_RANGE = 60.f;    // For a straight part
    static const float SEARCH_STEP = 2.f;
    static const float STRAIGHT_LENGTH = 15.f; // To both sides, a locomotive needs that much
    static const float TOLERANCE = 0.08f;

    auto flat = [](Vector3 const& v) { return Ogre::Vector2(v.x, v.z); };
    struct Line { Vector3 start, end; };
    std::vector<Line> lines;
    auto add_track = [&](RailTrack const& track)
    {
        for (size_t i = 1; i < track.size(); i++)
        {
            if (track[i].squaredDistance(track[i - 1]) > 0.0001f) { lines.push_back({ track[i - 1], track[i] }); }
        }
    };
    TerrainPtr terrain = App::GetGameContext()->GetTerrain();
    for (TerrainEditorObjectPtr const& object : terrain->getObjectManager()->GetEditorObjects())
    {
        if (!IsRail(object->name))
            continue;
        for (RailTrack const& track : MakeRailTracks(object->name, object->position, TerrainObjectManager::CalcObjectOrientation(object->rotation, /*mode_standard:*/true)))
        {
            add_track(track);
        }
    }
    ProceduralManagerPtr manager = terrain->getProceduralManager();
    for (int i = 0; i < manager->getNumObjects(); i++)
    {
        if (ProceduralManager::IsRailway(manager->getObject(i))) { add_track(ProceduralManager::GetRailTrack(manager->getObject(i))); }
    }

    auto get_nearest = [&flat](Line const& line, Ogre::Vector2 const& point)
    {
        const Ogre::Vector2 path = flat(line.end) - flat(line.start);
        const float part = Ogre::Math::Clamp((point - flat(line.start)).dotProduct(path) / std::max(path.squaredLength(), 0.0001f), 0.f, 1.f);
        return line.start + (line.end - line.start) * part;
    };
    const Ogre::Vector2 mouse = flat(cursor);
    float nearest = RANGE;
    Vector3 position, direction;
    bool is_found = false;
    for (Line const& line : lines)
    {
        const Vector3 place = get_nearest(line, mouse);
        const float distance = flat(place).distance(mouse);
        if (distance < nearest)
        {
            nearest = distance;
            position = place;
            direction = (line.end - line.start).normalisedCopy();
            is_found = true;
        }
    }
    if (!is_found)
        return false;

    lines.erase(std::remove_if(lines.begin(), lines.end(), [&](Line const& line)
        { return flat(get_nearest(line, mouse)).distance(mouse) > SEARCH_RANGE + STRAIGHT_LENGTH + RANGE; }), lines.end());
    auto is_straight = [&](Vector3 const& place, Vector3 const& along)
    {
        for (float offset : { -1.f, -0.5f, 0.5f, 1.f })
        {
            const Vector3 wanted = place + along * (offset * STRAIGHT_LENGTH);
            if (std::none_of(lines.begin(), lines.end(), [&](Line const& line) { return get_nearest(line, flat(wanted)).distance(wanted) < TOLERANCE; }))
                return false;
        }
        return true;
    };
    if (!is_straight(position, direction))
    {
        float shortest = SEARCH_RANGE;
        const Vector3 wanted = position;
        for (Line const& line : lines)
        {
            const Vector3 along = (line.end - line.start).normalisedCopy();
            const int steps = static_cast<int>(line.end.distance(line.start) / SEARCH_STEP) + 1;
            for (int step = 0; step <= steps; step++)
            {
                const Vector3 place = line.start + (line.end - line.start) * (static_cast<float>(step) / steps);
                const float distance = place.distance(wanted);
                if (distance < shortest && is_straight(place, along))
                {
                    shortest = distance;
                    position = place;
                    direction = along;
                }
            }
        }
    }

    // The building stands on the side of the mouse
    if ((cursor - position).dotProduct(direction.crossProduct(Vector3::UNIT_Y)) < 0.f) { direction = -direction; }
    placement.position = position;
    placement.rotation = Vector3(0.f, Ogre::Math::RadiansToDegrees(std::atan2(-direction.z, direction.x)),
        Ogre::Math::RadiansToDegrees(std::asin(Ogre::Math::Clamp(direction.y, -1.f, 1.f))));
    placement.is_snapped = true;
    return true;
}

bool TerrainObjectPlacer::SnapToRoad(Vector3 const& cursor, Placement& placement) const
{
    static const float ROAD_HEIGHT = 0.2f;     // Surface above the ground
    static const float REACH = 6.f;            // From where it would stand to the mouse
    static const float MAX_OVERSHOOT = 3.f;    // Behind the end of a road
    static const float TOLERANCE = 0.02f;
    static const int   MAX_ATTEMPTS = 4, NUM_SAMPLES = 9;

    if (m_ghost_entity == nullptr || m_ghost_name != placement.odef) // Its size isn't known
        return false;

    // The object as it stands without any rotation
    TerrainPtr terrain = App::GetGameContext()->GetTerrain();
    ODefDocument* odef = terrain->getObjectManager()->FetchODef(placement.odef);
    Ogre::AxisAlignedBox box = m_ghost_entity->getMesh()->getBounds();
    box.scale(odef->header.scale);
    Ogre::AxisAlignedBox ground;
    for (Vector3 const& corner : TerrainObjectManager::GetGroundCorners(box, odef->mode_standard, Vector3::ZERO, Vector3::ZERO)) { ground.merge(corner); }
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
    return true;
}

void TerrainObjectPlacer::Rotate(float degrees)
{
    if (m_is_road_snapped)
    {
        int& side = m_road_sides[object_name];
        side = (side + (degrees > 0.f ? 3 : 1)) % 4;
        return;
    }
    yaw = std::fmod(yaw + degrees + 360.f, 360.f);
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
    m_is_rail_snapped = m_is_road_snapped = false;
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
    }
    else if (vehicles)
    {
        // The spawner puts it on the ground or on the water, now and whenever the terrain loads
        placement.odef = name;
        placement.special_type = vehicle_type;
        placement.position = input.cursor;
        placement.rotation = Vector3(0.f, yaw, 0.f);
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
        const bool is_on_track = IsTrainSpawner(name) && this->SnapToTrack(input.cursor, placement);
        m_is_road_snapped = !is_on_track && snap_to_roads && !IsRail(name) && this->SnapToRoad(input.cursor, placement);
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
        objects->SpawnSinglePredefinedActor(vehicle);
        return;
    }
    if (objects->RestoreEditorObject(p.tobj_cache_id, p.odef, p.position, p.rotation, p.instance_name, p.type, p.comments, p.rendering_distance)
        && p.clears_vegetation)
    {
        objects->SetClearsVegetation(objects->GetEditorObjects().back());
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
