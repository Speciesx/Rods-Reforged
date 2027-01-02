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

#include "TerrainTreePainter.h"

#include "Application.h"
#include "ContentManager.h"
#include "GameContext.h"
#include "ODefFileFormat.h"
#include "ProceduralManager.h"
#include "Terrain.h"
#include "TerrainGeometryManager.h"
#include "TerrainObjectManager.h"
#include "TerrainObjectPlacer.h"
#include "Terrn2FileFormat.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <tuple>

using namespace RoR;
using Ogre::Vector3;

static const int ATTEMPTS_PER_FRAME = 24;
static const float MAX_BUILDING_SIZE = 200.f; //!< Meters, diagonal

struct TerrainTreePainter::TreeCommand: public TerrainEditCommand
{
    TreeCommand(TreeList list, bool is_removal): trees(std::move(list)), removal(is_removal) {}

    void Undo() override { this->Apply(removal); }
    void Redo() override { this->Apply(!removal); }

    void Apply(bool add)
    {
        TerrainObjectManager* objects = App::GetGameContext()->GetTerrain()->getObjectManager();
        for (std::pair<int, TObjTreeInstance> const& tree : trees)
        {
            if (add)
                objects->AddPaintedTree(tree.second, tree.first);
            else
                objects->RemovePaintedTree(tree.first);
        }
    }

    TreeList trees;
    bool     removal;
};

static void ReplaceTree(int id, TObjTreeInstance const& tree)
{
    TerrainObjectManager* objects = App::GetGameContext()->GetTerrain()->getObjectManager();
    objects->RemovePaintedTree(id);
    objects->AddPaintedTree(tree, id);
}

struct TerrainTreePainter::MoveCommand: public TerrainEditCommand
{
    MoveCommand(int id, TObjTreeInstance const& from, TObjTreeInstance const& to): tree_id(id), before(from), after(to) {}

    void Undo() override { ReplaceTree(tree_id, before); }
    void Redo() override { ReplaceTree(tree_id, after); }

    int              tree_id;
    TObjTreeInstance before, after;
};

static std::string StripExtension(std::string const& filename)
{
    return filename.substr(0, filename.find_last_of('.'));
}

/// Trees stand along the Y axis, but most object meshes along Z. Content has upright copies of those, named '*PagedGeo.mesh'.
static std::string FindUprightMesh(std::string const& mesh)
{
    for (const char* suffix : {"PagedGeo.mesh", "-PagedGeo.mesh"})
    {
        const std::string upright = StripExtension(mesh) + suffix;
        if (Ogre::ResourceGroupManager::getSingleton().resourceExistsInAnyGroup(upright))
        {
            return upright;
        }
    }
    return mesh;
}

void TerrainTreePainter::AddTreeType(std::string const& name, std::string const& mesh, std::string const& collision_mesh, float scale, bool is_bush)
{
    const bool known = std::any_of(m_types.begin(), m_types.end(),
        [&mesh](TreeType const& t) { return t.mesh == mesh; });
    if (!mesh.empty() && !known && Ogre::ResourceGroupManager::getSingleton().resourceExistsInAnyGroup(mesh))
    {
        m_types.push_back({name, mesh, collision_mesh, scale, is_bush});
    }
}

void TerrainTreePainter::AddOwnTreeTypes(std::string const& folder, bool is_bush)
{
    // Content often has the same mesh in several sizes. One species is enough, the brush has its own scale:
    // the object closest to the size the mesh was made in
    auto get_resize = [](ODefDocument const& odef) { return std::abs(std::log(std::max(odef.header.scale.y, 0.001f))); };
    struct Candidate { std::string name; ODefDocument* odef; };
    std::map<std::string, Candidate> by_mesh;
    for (std::string const& name : TerrainObjectPlacer::GetOwnObjectNames(folder))
    {
        ODefDocument* odef = App::GetGameContext()->GetTerrain()->getObjectManager()->FetchODef(name);
        if (odef == nullptr || odef->header.mesh_name == "none")
            continue;

        const std::string mesh = odef->header.mesh_name;
        auto found = by_mesh.find(mesh);
        if (found == by_mesh.end())
        {
            by_mesh.insert({mesh, {name, odef}});
        }
        else if (get_resize(*odef) < get_resize(*found->second.odef))
        {
            found->second = {name, odef};
        }
    }

    for (auto const& pair : by_mesh)
    {
        ODefDocument const& odef = *pair.second.odef;
        // An object which collides with its own visual mesh has no trunk, only a solid crown
        std::string collision_mesh;
        if (!odef.collision_meshes.empty() && odef.collision_meshes.front().mesh_name != pair.first)
        {
            collision_mesh = FindUprightMesh(odef.collision_meshes.front().mesh_name);
        }
        this->AddTreeType(pair.second.name, FindUprightMesh(pair.first), collision_mesh, odef.header.scale.y, is_bush);
    }
}

std::vector<TerrainTreePainter::TreeType>& TerrainTreePainter::GetTreeTypes()
{
    if (!m_types.empty())
        return m_types;

    // First the own ones, they have names and natural sizes; the terrain may use the same meshes
    this->AddOwnTreeTypes(TerrainObjectPlacer::TREES_FOLDER, /*is_bush:*/false);
    this->AddOwnTreeTypes(TerrainObjectPlacer::BUSHES_FOLDER, /*is_bush:*/true);

    for (TObjDocumentPtr const& tobj : App::GetGameContext()->GetTerrain()->getObjectManager()->GetTobjCache())
    {
        for (TObjTree const& tree : tobj->trees)
        {
            this->AddTreeType(StripExtension(tree.tree_mesh), tree.tree_mesh, tree.collision_mesh, 1.f, /*is_bush:*/false);
        }
    }

    App::GetContentManager()->AddResourcePack(ContentManager::ResourcePack::PAGED);
    for (const char* mesh : {"tree.mesh", "tree2.mesh", "tree_02.mesh", "Pine1.mesh", "palm.mesh"})
    {
        this->AddTreeType(StripExtension(mesh), mesh, "", 1.f, /*is_bush:*/false);
    }

    std::sort(m_types.begin(), m_types.end(), [](TreeType const& a, TreeType const& b)
        {
            return std::tie(a.is_bush, a.name) < std::tie(b.is_bush, b.name);
        });
    bool has_selected = false;
    for (TreeType& type : m_types)
    {
        type.selected = std::any_of(m_old_types.begin(), m_old_types.end(), [&type](TreeType const& old) { return old.selected && old.mesh == type.mesh; });
        has_selected |= type.selected;
    }
    if (!has_selected && !m_types.empty())
    {
        m_types.front().selected = true;
    }
    m_old_types.clear();
    return m_types;
}

void TerrainTreePainter::RefreshTreeTypes()
{
    if (!m_types.empty()) { m_old_types = std::move(m_types); }
    m_types.clear();
}

void TerrainTreePainter::Update(TerrainEditorInput const& input, float dt)
{
    if (input.pressed)
    {
        m_stroke_active = true;
        m_stroke_removes = erase != input.shift;
    }

    if (!input.held)
    {
        this->EndStroke();
    }
    else if (m_stroke_active && input.cursor_valid)
    {
        if (m_stroke_removes)
            this->Remove(input.cursor);
        else
            this->Plant(input.cursor);
    }
}

RoadFootprint TerrainTreePainter::GetObjectFootprint(Vector3 const& center, float radius)
{
    TerrainObjectManager* objects = App::GetGameContext()->GetTerrain()->getObjectManager();
    RoadFootprint footprint;
    for (TerrainEditorObjectPtr const& object : objects->GetEditorObjects())
    {
        if (object->special_object_type != TObjSpecialObject::NONE || !object->mesh_box.isFinite())
            continue;

        // Models of whole towns or landscapes have room for plants
        const float reach = object->mesh_box.getSize().length();
        const Vector3 distance = object->position - center;
        const float max_distance = radius + reach + RoadFootprint::MAX_CLEARANCE;
        if ((reach < MAX_BUILDING_SIZE || object->clears_vegetation) && Ogre::Vector2(distance.x, distance.z).squaredLength() < max_distance * max_distance)
        {
            objects->AddObjectFootprint(footprint, object);
        }
    }
    return footprint;
}

TerrainTreePainter::TreeType const& TerrainTreePainter::PickType(std::vector<TreeType const*> const& selected, float x, float z, float cover) const
{
    std::vector<float> shares;
    float sum = 0.f;
    for (TreeType const* type : selected)
    {
        shares.push_back(is_natural ? pattern.GetSpeciesShare(type->mesh, x, z) * ForestPattern::GetDensity(cover, type->is_bush) : 1.f);
        sum += shares.back();
    }
    float random = Ogre::Math::UnitRandom() * sum;
    for (size_t i = 0; i < selected.size(); i++)
    {
        random -= shares[i];
        if (random <= 0.f)
            return *selected[i];
    }
    return *selected.back();
}

void TerrainTreePainter::Plant(Vector3 const& center)
{
    std::vector<TreeType const*> selected;
    for (TreeType const& type : this->GetTreeTypes())
    {
        if (type.selected) { selected.push_back(&type); }
    }
    if (selected.empty())
        return;

    TerrainObjectManager* objects = App::GetGameContext()->GetTerrain()->getObjectManager();
    std::vector<TerrainRoadBuilder::Segment> roads;
    RoadFootprint buildings;
    if (avoid_roads)
    {
        ProceduralManagerPtr manager = App::GetGameContext()->GetTerrain()->getProceduralManager();
        for (int i = 0; i < manager->getNumObjects(); i++)
        {
            const std::vector<TerrainRoadBuilder::Segment> segments = TerrainRoadBuilder::GetSegments(manager->getObject(i));
            roads.insert(roads.end(), segments.begin(), segments.end());
        }
        buildings = GetObjectFootprint(center, m_brush.radius * 1.5f); // Also in the corners of a square
    }
    for (int i = 0; i < ATTEMPTS_PER_FRAME; i++)
    {
        const float x = center.x + Ogre::Math::RangeRandom(-m_brush.radius, m_brush.radius);
        const float z = center.z + Ogre::Math::RangeRandom(-m_brush.radius, m_brush.radius);
        if (m_brush.GetWeight(center, x, z) <= Ogre::Math::UnitRandom() * 0.99f || !this->CanGrowAt(x, z, roads) || buildings.CoversTree(x, z))
            continue;

        const float cover = is_natural ? pattern.GetCover(x, z) : 1.f;
        TreeType const& type = this->PickType(selected, x, z, cover);
        const float spacing = std::sqrt(100.f / (density * (is_natural ? ForestPattern::GetDensity(cover, type.is_bush) : 1.f)));
        const bool crowded = std::any_of(objects->GetPaintedTrees().begin(), objects->GetPaintedTrees().end(),
            [x, z, spacing](std::pair<const int, TerrainObjectManager::PaintedTree> const& tree)
            {
                return Ogre::Vector2(tree.second.def.x - x, tree.second.def.z - z).squaredLength() < spacing * spacing;
            });
        if (crowded)
            continue;

        TObjTreeInstance tree;
        tree.x = x;
        tree.z = z;
        tree.yaw = random_yaw ? Ogre::Math::RangeRandom(0.f, 360.f) : 0.f;
        float growth = Ogre::Math::UnitRandom();
        if (is_natural && cover > 0.f && !type.is_bush) { growth = Ogre::Math::lerp(growth * 0.5f, 0.3f + growth * 0.7f, cover); } // Young ones at the edge
        tree.scale = type.scale * Ogre::Math::lerp(scale_min, std::max(scale_min, scale_max), growth);
        tree.mesh = type.mesh;
        tree.collision_mesh = trunk_collision ? type.collision_mesh : std::string();
        m_stroke_trees.push_back({objects->AddPaintedTree(tree), tree});
    }
}

void TerrainTreePainter::Remove(Vector3 const& center)
{
    TerrainObjectManager* objects = App::GetGameContext()->GetTerrain()->getObjectManager();
    TreeList found;
    for (auto const& tree : objects->GetPaintedTrees())
    {
        if (m_brush.GetWeight(center, tree.second.def.x, tree.second.def.z) > 0.f)
        {
            found.push_back({tree.first, tree.second.def});
        }
    }
    for (auto const& tree : found)
    {
        objects->RemovePaintedTree(tree.first);
        m_stroke_trees.push_back(tree);
    }
}

static bool IsOnRoad(float x, float z, std::vector<TerrainRoadBuilder::Segment> const& road)
{
    return std::any_of(road.begin(), road.end(),
        [x, z](TerrainRoadBuilder::Segment const& segment) { return segment.GetDistance(x, z) < segment.GetTreeClearance(); });
}

bool TerrainTreePainter::CanGrowAt(float x, float z, std::vector<TerrainRoadBuilder::Segment> const& roads) const
{
    TerrainPtr terrain = App::GetGameContext()->GetTerrain();
    const Vector3 size = terrain->getMaxTerrainSize();
    if (x < 0.f || z < 0.f || x > size.x || z > size.z)
        return false;

    if (!allow_in_water && terrain->GetWaterDepthAt(x, z) > 0.f)
        return false;

    const float dx = terrain->getHeightAt(x + 1.f, z) - terrain->getHeightAt(x - 1.f, z);
    const float dz = terrain->getHeightAt(x, z + 1.f) - terrain->getHeightAt(x, z - 1.f);
    if (std::sqrt(dx * dx + dz * dz) * 0.5f > std::tan(Ogre::Math::DegreesToRadians(max_slope)))
        return false;

    return !IsOnRoad(x, z, roads);
}

void TerrainTreePainter::MoveTree(int id, float x, float z, float yaw)
{
    TerrainPtr terrain = App::GetGameContext()->GetTerrain();
    TObjTreeInstance tree = terrain->getObjectManager()->GetPaintedTrees().at(id).def;
    const Vector3 size = terrain->getMaxTerrainSize();
    x = Ogre::Math::Clamp(x, 0.1f, static_cast<float>(size.x) - 0.1f); // The edge itself belongs to no page
    z = Ogre::Math::Clamp(z, 0.1f, static_cast<float>(size.z) - 0.1f);
    yaw = std::fmod(std::fmod(yaw, 360.f) + 360.f, 360.f);
    if (tree.x == x && tree.z == z && tree.yaw == yaw)
        return;

    tree.x = x;
    tree.z = z;
    tree.yaw = yaw;
    tree.collision_mesh.clear(); // Removed collision triangles keep their memory, so not in every frame
    ReplaceTree(id, tree);
}

void TerrainTreePainter::FinishMove(int id, TObjTreeInstance const& before)
{
    TObjTreeInstance after = App::GetGameContext()->GetTerrain()->getObjectManager()->GetPaintedTrees().at(id).def;
    const bool moved = after.x != before.x || after.z != before.z || after.yaw != before.yaw;
    if (after.collision_mesh != before.collision_mesh)
    {
        after.collision_mesh = before.collision_mesh;
        ReplaceTree(id, after);
    }
    if (moved)
    {
        m_history.Push(std::make_unique<MoveCommand>(id, before, after));
    }
}

void TerrainTreePainter::DeleteTrees(std::vector<int> const& ids)
{
    TerrainObjectManager* objects = App::GetGameContext()->GetTerrain()->getObjectManager();
    TreeList trees;
    for (int id : ids)
    {
        const auto found = objects->GetPaintedTrees().find(id);
        if (found == objects->GetPaintedTrees().end())
            continue;

        trees.push_back({id, found->second.def});
        objects->RemovePaintedTree(id);
    }
    if (!trees.empty()) { m_history.Push(std::make_unique<TreeCommand>(std::move(trees), /*is_removal:*/true)); }
}

void TerrainTreePainter::DeleteTreesOnRoad(std::vector<TerrainRoadBuilder::Segment> const& road)
{
    this->DeleteTreesWhere([&road](float x, float z) { return IsOnRoad(x, z, road); });
}

void TerrainTreePainter::DeleteTreesWhere(std::function<bool(float x, float z)> const& is_wanted)
{
    TerrainObjectManager* objects = App::GetGameContext()->GetTerrain()->getObjectManager();
    TreeList found;
    for (auto const& tree : objects->GetPaintedTrees())
    {
        if (is_wanted(tree.second.def.x, tree.second.def.z))
        {
            found.push_back({tree.first, tree.second.def});
        }
    }
    if (found.empty())
        return;

    for (auto const& tree : found)
    {
        objects->RemovePaintedTree(tree.first);
    }
    m_history.Push(std::make_unique<TreeCommand>(std::move(found), /*is_removal:*/true));
}

std::string TerrainTreePainter::GetTreeName(std::string const& mesh)
{
    for (TreeType const& type : this->GetTreeTypes())
    {
        if (type.mesh == mesh)
            return type.name;
    }
    return StripExtension(mesh);
}

void TerrainTreePainter::EndStroke()
{
    if (!m_stroke_active)
        return;
    m_stroke_active = false;

    if (!m_stroke_trees.empty())
    {
        m_history.Push(std::make_unique<TreeCommand>(std::move(m_stroke_trees), m_stroke_removes));
        m_stroke_trees.clear();
    }
}
