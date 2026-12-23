/*
    This source file is part of Rigs of Rods
    Copyright 2005-2012 Pierre-Michel Ricordel
    Copyright 2007-2012 Thomas Fischer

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

#include "ProceduralRoad.h"

#include "Actor.h"
#include "Application.h"
#include "Collisions.h"
#include "Console.h"
#include "ContentManager.h"
#include "GameContext.h"
#include "GfxScene.h"
#include "LevelCrossing.h"
#include "ProceduralJunction.h"
#include "Terrain.h"
#include "RTSSManager.h"
#include "WetSurface.h"

#include <Ogre.h>

#include <algorithm>
#include <cmath>

using namespace Ogre;
using namespace RoR;

static int id_counter = 0;

ProceduralRoad::ProceduralRoad(const std::string& _groundmodelName)
{
    mid = id_counter++;
    if (_groundmodelName != "")
    {
        m_customGroundmodel = App::GetGameContext()->GetTerrain()->GetCollisions()->getGroundModelByString(_groundmodelName);
        if (!m_customGroundmodel)
        {
            LOG(fmt::format("[RoR|ProceduralRoad] Custom ground model '{}' not found, using defaults.", _groundmodelName));
        }
    }
}

ProceduralRoad::~ProceduralRoad()
{
    if (snode)
    {
        snode->destroyAllChildrenAndObjects();
        App::GetGfxScene()->GetSceneManager()->destroySceneNode(snode);
        snode = nullptr;
    }
    if (msh)
    {
        MeshManager::getSingleton().remove(msh->getName());
        msh.reset();
    }
    for (MaterialPtr& mat : m_materials)
    {
        MaterialManager::getSingleton().remove(mat);
    }
    m_materials.clear();
    for (int number : registeredCollTris)
    {
        App::GetGameContext()->GetTerrain()->GetCollisions()->removeCollisionTri(number);
    }
}

void ProceduralRoad::finish(Ogre::SceneNode* groupingSceneNode, const std::string& materialName)
{
    m_grooves = nullptr;
    Vector3 pts[8];
    computePoints(pts, lastpos, lastrot, lasttype, lastwidth, lastbwidth, lastbheight);
    addQuad(pts[7], pts[6], pts[5], pts[4], TextureFit::TEXFIT_NONE, lastpos, lastpos, lastwidth);
    addQuad(pts[7], pts[4], pts[3], pts[0], TextureFit::TEXFIT_NONE, lastpos, lastpos, lastwidth);
    addQuad(pts[3], pts[2], pts[1], pts[0], TextureFit::TEXFIT_NONE, lastpos, lastpos, lastwidth);

    createMesh(materialName);
    createMaterials();
    String entity_name = String("RoadSystem_Instance-").append(StringConverter::toString(mid));
    String mesh_name = String("RoadSystem-").append(StringConverter::toString(mid));
    Entity* ec = App::GetGfxScene()->GetSceneManager()->createEntity(entity_name, mesh_name);
    snode = groupingSceneNode->createChildSceneNode();
    snode->attachObject(ec);
    for (size_t i = 0; i < m_materials.size(); i++)
    {
        ec->getSubEntity(i)->setMaterial(m_materials[i]);
    }

    if (!ResourceGroupManager::getSingleton().resourceExists(ContentManager::ResourcePack::MESHES.resource_group_name, PROROAD_CROSSING_SIGN_MESH))
    {
        m_crossing_signs.clear(); // Older resources; the road works without
    }
    for (std::pair<Vector3, Vector3> const& sign : m_crossing_signs)
    {
        MeshPtr sign_mesh = MeshManager::getSingleton().load(PROROAD_CROSSING_SIGN_MESH, ContentManager::ResourcePack::MESHES.resource_group_name);
        Entity* sign_entity = App::GetGfxScene()->GetSceneManager()->createEntity(sign_mesh);
        for (SubEntity* subentity : sign_entity->getSubEntities())
        {
            App::GetGameContext()->GetTerrain()->getRTSSManager()->EnableRTSS(subentity->getMaterial());
            WetSurface::Enable(subentity->getMaterial());
        }
        snode->createChildSceneNode(sign.first, Vector3::NEGATIVE_UNIT_Z.getRotationTo(sign.second, Vector3::UNIT_Y))->attachObject(sign_entity);
    }

    if (collision)
    {
        App::GetGameContext()->GetTerrain()->GetCollisions()->registerCollisionMesh(
            "RoadSystem", mesh_name,
            ec->getBoundingBox().getCenter(), ec->getMesh()->getBounds(),
            /*groundmodel:*/nullptr, registeredCollTris[0], (int)registeredCollTris.size());
    }
}

void ProceduralRoad::ResolveType(Vector3 const& pos, Quaternion const& rot, RoadType& type, float& width, float& bwidth, float& bheight)
{
    if (type == RoadType::ROAD_AUTOMATIC)
    {
        width = 10.0;
        bwidth = 1.4;
        bheight = 0.2;
        //define type
        Vector3 leftv = pos + rot * Vector3(0, 0, bwidth + width / 2.0);
        Vector3 rightv = pos + rot * Vector3(0, 0, -bwidth - width / 2.0);
        float dleft = leftv.y - RoR::App::GetGameContext()->GetTerrain()->getHeightAt(leftv.x, leftv.z);
        float dright = rightv.y - RoR::App::GetGameContext()->GetTerrain()->getHeightAt(rightv.x, rightv.z);
        if (dleft < bheight + 0.1 && dright < bheight + 0.1)
            type = RoadType::ROAD_FLAT;
        if (dleft < bheight + 0.1 && dright >= bheight + 0.1 && dright < 4.0)
            type = RoadType::ROAD_LEFT;
        if (dleft >= bheight + 0.1 && dleft < 4.0 && dright < bheight + 0.1)
            type = RoadType::ROAD_RIGHT;
        if (dleft >= bheight + 0.1 && dleft < 4.0 && dright >= bheight + 0.1 && dright < 4.0)
            type = RoadType::ROAD_BOTH;
        if (type == RoadType::ROAD_AUTOMATIC)
            type = RoadType::ROAD_BRIDGE;
        if (type != RoadType::ROAD_FLAT)
        {
            width = 10.0;
            bwidth = 0.4;
            bheight = 0.5;
        };
    }
}

void ProceduralRoad::addBlock(Vector3 pos, Quaternion rot, RoadType type, float width, float bwidth, float bheight, int pillartype)
{
    ResolveType(pos, rot, type, width, bwidth, bheight);

    m_rot = rot;
    Vector3 pts[8];
    if (!first)
    {
        Vector3 lpts[8];
        if (type == RoadType::ROAD_MONORAIL)
            pos.y += 2;

        computePoints(pts, pos, rot, type, width, bwidth, bheight);
        computePoints(lpts, lastpos, lastrot, lasttype, lastwidth, lastbwidth, lastbheight);

        //tarmac
        if (type == RoadType::ROAD_MONORAIL)
            addQuad(pts[4], lpts[4], lpts[3], pts[3], TextureFit::TEXFIT_CONCRETETOP, pos, lastpos, width);
        else
            this->addTarmac(pts, lpts, pos, width);

        if (type == RoadType::ROAD_FLAT && lasttype == RoadType::ROAD_FLAT)
        {
            //sides (close)
            if (!m_open_sides[0]) { addQuad(pts[5], lpts[5], lpts[4], pts[4], TextureFit::TEXFIT_ROADS3, pos, lastpos, width); }
            if (!m_open_sides[1]) { addQuad(pts[3], lpts[3], lpts[2], pts[2], TextureFit::TEXFIT_ROADS2, pos, lastpos, width); }
            //sides (far)
            if (!m_open_sides[0]) { addQuad(pts[6], lpts[6], lpts[5], pts[5], TextureFit::TEXFIT_ROADS4, pos, lastpos, width); }
            if (!m_open_sides[1]) { addQuad(pts[2], lpts[2], lpts[1], pts[1], TextureFit::TEXFIT_ROADS1, pos, lastpos, width); }
        }
        else
        {
            //sides (close)
            if (!m_open_sides[0]) { addQuad(pts[5], lpts[5], lpts[4], pts[4], TextureFit::TEXFIT_CONCRETEWALLI, pos, lastpos, width, (type == RoadType::ROAD_FLAT || type == RoadType::ROAD_LEFT)); }
            if (!m_open_sides[1]) { addQuad(pts[3], lpts[3], lpts[2], pts[2], TextureFit::TEXFIT_CONCRETEWALLI, pos, lastpos, width, !(type == RoadType::ROAD_FLAT || type == RoadType::ROAD_RIGHT)); }
            //sides (far)
            if (!m_open_sides[0]) { addQuad(pts[6], lpts[6], lpts[5], pts[5], TextureFit::TEXFIT_CONCRETETOP, pos, lastpos, width, (type == RoadType::ROAD_FLAT || type == RoadType::ROAD_LEFT)); }
            if (!m_open_sides[1]) { addQuad(pts[2], lpts[2], lpts[1], pts[1], TextureFit::TEXFIT_CONCRETETOP, pos, lastpos, width, !(type == RoadType::ROAD_FLAT || type == RoadType::ROAD_RIGHT)); }
        }
        if (type == RoadType::ROAD_BRIDGE || lasttype == RoadType::ROAD_BRIDGE || type == RoadType::ROAD_MONORAIL || lasttype == RoadType::ROAD_MONORAIL)
        {
            //walls
            addQuad(pts[1], lpts[1], lpts[0], pts[0], TextureFit::TEXFIT_CONCRETEWALL, pos, lastpos, width);
            addQuad(lpts[6], pts[6], pts[7], lpts[7], TextureFit::TEXFIT_CONCRETEWALL, pos, lastpos, width);
            //underside - we flip the underside so it folds gracefully with the top
            addQuad(pts[0], lpts[0], lpts[7], pts[7], TextureFit::TEXFIT_CONCRETEUNDER, pos, lastpos, width, true);
        }
        else
        {
            //walls
            if (!m_open_sides[1]) { addQuad(pts[1], lpts[1], lpts[0], pts[0], TextureFit::TEXFIT_BRICKWALL, pos, lastpos, width); }
            if (!m_open_sides[0]) { addQuad(lpts[6], pts[6], pts[7], lpts[7], TextureFit::TEXFIT_BRICKWALL, pos, lastpos, width); }
        }
        if ((type == RoadType::ROAD_BRIDGE || type == RoadType::ROAD_MONORAIL) && pillartype > 0)
        {
            /* this is the basic bridge pillar mod.
             * it will create on pillar for each segment!
             * @todo: create only a few pillars instead of so much!
             */
            // construct the pillars
            Vector3 leftv = pos + rot * Vector3(0, 0, bwidth + width / 2.0);
            Vector3 rightv = pos + rot * Vector3(0, 0, -bwidth - width / 2.0);
            Vector3 middle = lpts[0] - ((lpts[0] + (pts[1] - lpts[0]) / 2) -
                (lpts[7] + (pts[6] - lpts[7]) / 2)) * 0.5;
            float heightleft = RoR::App::GetGameContext()->GetTerrain()->getHeightAt(leftv.x, leftv.z);
            float heightright = RoR::App::GetGameContext()->GetTerrain()->getHeightAt(rightv.x, rightv.z);
            float heightmiddle = RoR::App::GetGameContext()->GetTerrain()->getHeightAt(middle.x, middle.z);

            bool builtpillars = true;

            const bool is_curved_road = m_distance >= 0.f; // Older roads keep their pillars
            float sidefactor = 0.5; // 0.5 = middle
            // only re-position short pillars! (< 10 meters)
            // so big bridge pillars do not get repositioned
            if (pos.y - heightmiddle < 10 && !is_curved_road)
            {
                if (heightleft >= heightright)
                    sidefactor = 0.8;
                else
                    sidefactor = 0.2;
            }

            static int pillarcounter = 0;
            pillarcounter++;

            if (pillartype == 2)
            {
                // always in the middle
                sidefactor = 0.5;
                // only build every fifth pillar
                if (pillarcounter % 5)
                    builtpillars = false;
            }

            middle = lpts[0] - ((lpts[0] + (pts[1] - lpts[0]) / 2) -
                (lpts[7] + (pts[6] - lpts[7]) / 2)) * sidefactor;
            float len = middle.y - RoR::App::GetGameContext()->GetTerrain()->getHeightAt(middle.x, middle.z) + 5;
            float width2 = len / 30;

            if (pillartype == 2 && len > 20)
            // no over-long pillars
                builtpillars = false;

            // do not draw too small pillars, the bridge may hold without them ;)
            if (width2 > 5)
                width2 = 5;

            if (pillartype == 2)
                width2 = 0.2;

            if (width2 >= 0.2 && builtpillars)
            {
                if (is_curved_road && pillartype != 2)
                    width2 = std::max(width2, 0.5f);

                m_is_adding_pillar = true;
                //sides
                addQuad(middle + Vector3(-width2, -len, -width2),
                    middle + Vector3(-width2, 0, -width2),
                    middle + Vector3(width2, 0, -width2),
                    middle + Vector3(width2, -len, -width2),
                    TextureFit::TEXFIT_CONCRETETOP, pos, lastpos, width2);

                addQuad(middle + Vector3(width2, -len, width2),
                    middle + Vector3(width2, 0, width2),
                    middle + Vector3(-width2, 0, width2),
                    middle + Vector3(-width2, -len, width2),
                    TextureFit::TEXFIT_CONCRETETOP, pos, lastpos, width2);

                addQuad(middle + Vector3(-width2, -len, width2),
                    middle + Vector3(-width2, 0, width2),
                    middle + Vector3(-width2, 0, -width2),
                    middle + Vector3(-width2, -len, -width2),
                    TextureFit::TEXFIT_CONCRETETOP, pos, lastpos, width2);

                addQuad(middle + Vector3(width2, -len, -width2),
                    middle + Vector3(width2, 0, -width2),
                    middle + Vector3(width2, 0, width2),
                    middle + Vector3(width2, -len, width2),
                    TextureFit::TEXFIT_CONCRETETOP, pos, lastpos, width2);
                m_is_adding_pillar = false;
            }
        }
    }
    else
    {
        first = false;
        computePoints(pts, pos, rot, type, width, bwidth, bheight);
        addQuad(pts[0], pts[1], pts[2], pts[3], TextureFit::TEXFIT_NONE, pos, pos, width);
        addQuad(pts[0], pts[3], pts[4], pts[7], TextureFit::TEXFIT_NONE, pos, pos, width);
        addQuad(pts[4], pts[5], pts[6], pts[7], TextureFit::TEXFIT_NONE, pos, pos, width);
    }
    lastpos = pos;
    lastrot = rot;
    m_last_distance = m_distance;
    lastwidth = width;
    lastbwidth = bwidth;
    lastbheight = bheight;
    lasttype = type;

    if (App::diag_terrn_log_roads->getBool())
    {
        Str<2000> msg; msg << "[RoR] Road Block |";
        msg << " pos=(" << pos.x << " " << pos.y << " " << pos.z << ")";
        msg << " rot=(" << rot.x << " " << rot.y << " " << rot.z << ")";
        msg << " width=" << width;
        msg << " bwidth=" << bwidth;
        msg << " bheight=" << bheight;
        msg << " type=" << (int)type;
        for (int i = 0; i < 8; ++i)
        {
            msg << "\n\t Point#" << i << ": " << pts[i].x << " " << pts[i].y << " " << pts[i].z;
        }
        Log(msg.ToCStr());
    }
}

void ProceduralRoad::addTarmac(Vector3 const* pts, Vector3 const* lpts, Vector3 pos, float width)
{
    if (!m_open_sides[0] && !m_open_sides[1])
    {
        addQuad(pts[4], lpts[4], lpts[3], pts[3], TextureFit::TEXFIT_ROAD, pos, lastpos, width);
        return;
    }

    Vector2 texf[4];
    this->textureFitContinuous({ pts[4], lpts[4], lpts[3], pts[3] }, TextureFit::TEXFIT_ROAD, texf, pos, width);
    const float from = m_open_sides[0] ? ProceduralJunction::EDGE_LINE_PART : 0.f;
    const float to = m_open_sides[1] ? 1.f - ProceduralJunction::EDGE_LINE_PART : 1.f;
    const Vector2 cropped[4] = {
        texf[0] + (texf[3] - texf[0]) * from, texf[1] + (texf[2] - texf[1]) * from,
        texf[1] + (texf[2] - texf[1]) * to, texf[0] + (texf[3] - texf[0]) * to };
    this->addTexturedQuad({
        pts[4] + (pts[3] - pts[4]) * from, lpts[4] + (lpts[3] - lpts[4]) * from,
        lpts[4] + (lpts[3] - lpts[4]) * to, pts[4] + (pts[3] - pts[4]) * to }, cropped, TextureFit::TEXFIT_ROAD, /*flip:*/false);
}

void ProceduralRoad::addFacingQuad(std::array<Vector3, 4> const& p, std::array<Vector2, 4> const& texf, TextureFit texfit, Vector3 const& direction)
{
    if ((p[2] - p[0]).crossProduct(p[3] - p[1]).dotProduct(direction) >= 0.f)
    {
        this->addTexturedQuad(p, texf.data(), texfit, /*flip:*/false);
    }
    else
    {
        const Vector2 turned[4] = { texf[3], texf[2], texf[1], texf[0] };
        this->addTexturedQuad({ p[3], p[2], p[1], p[0] }, turned, texfit, /*flip:*/false);
    }
}

void ProceduralRoad::addMouthSurface(ProceduralMouth const& mouth, ProceduralBlock const& cut)
{
    if (vertexcount + mouth.outline.size() > MAX_VERTEX)
        return;

    // Laid flat from above: along the side road, so that its wheel tracks run on and fade out
    static const float TEXTURE_LENGTH = 20.f;
    static const float ROAD_PART = 0.351f; // Of the texture, same scale as the road. See `textureFit()`
    const Vector3 across = cut.rotation * Vector3::UNIT_Z;
    Vector3 along(-across.z, 0.f, across.x);
    along.normalise();
    if ((mouth.main_line[0] - cut.position).dotProduct(along) < 0.f) { along = -along; }

    const int first_vertex = vertexcount;
    for (Vector3 const& point : mouth.outline)
    {
        const Vector3 offset = point - cut.position;
        vertex[vertexcount] = point;
        tex[vertexcount] = Vector2(offset.dotProduct(along) / TEXTURE_LENGTH, 0.5f + offset.dotProduct(across) / cut.width * ROAD_PART);
        vertexcount++;
    }
    for (std::array<int, 3> const& triangle : mouth.triangles)
    {
        std::array<int, 3> corners = { first_vertex + triangle[0], first_vertex + triangle[1], first_vertex + triangle[2] };
        if ((vertex[corners[1]] - vertex[corners[0]]).crossProduct(vertex[corners[2]] - vertex[corners[0]]).y < 0.f)
        {
            std::swap(corners[1], corners[2]); // The front faces up
        }
        for (int corner : corners) { m_mouth_tris.push_back(static_cast<uint16_t>(corner)); }
        if (collision)
        {
            ground_model_t* gm = m_customGroundmodel;
            if (!gm) { gm = App::GetGameContext()->GetTerrain()->GetCollisions()->getGroundModelByString("asphalt"); }
            const int tri_id = App::GetGameContext()->GetTerrain()->GetCollisions()->addCollisionTri(
                vertex[corners[0]], vertex[corners[1]], vertex[corners[2]], gm);
            if (tri_id >= 0) { registeredCollTris.push_back(tri_id); }
        }
    }
}

void ProceduralRoad::addMouth(ProceduralMouth const& mouth, ProceduralBlock cut, std::array<ProceduralBlock, 2> main)
{
    // Parts of the texture, see `textureFit()`
    static const float TEXTURE_LENGTH = 10.f;
    static const float TARMAC_EDGE = 0.072f;
    static const float TARMAC_END = 0.423f;
    static const float LINE_END = TARMAC_EDGE + (TARMAC_END - TARMAC_EDGE) * ProceduralJunction::EDGE_LINE_PART;

    this->addMouthSurface(mouth, cut);

    // Edge line and border. The border changes from the shape at the side road to that at the main road.
    struct Profile { float outward[4], up[4]; }; // Edge of the tarmac, two more points, bottom
    auto get_profile = [this](ProceduralBlock block, Vector3 const& outward)
    {
        ResolveType(block.position, block.rotation, block.type, block.width, block.bwidth, block.bheight);
        Vector3 pts[8];
        this->computePoints(pts, block.position, block.rotation, block.type, block.width, block.bwidth, block.bheight);
        const bool is_positive = (block.rotation * Vector3::UNIT_Z).dotProduct(outward) > 0.f;
        Profile profile;
        for (int i = 0; i < 4; i++)
        {
            const Vector3 offset = is_positive ? pts[3 - i] - pts[3] : pts[4 + i] - pts[4];
            profile.outward[i] = offset.dotProduct(outward);
            profile.up[i] = offset.y;
        }
        return profile;
    };
    for (int side = 0; side < 2; side++)
    {
        ProceduralMouth::Edge const& edge = mouth.edges[side];
        const Profile from = get_profile(cut, edge.outward.front());
        const Profile to = get_profile(main[side], edge.outward.back());
        const bool is_curb = from.up[1] > 0.f;

        const int num_rows = static_cast<int>(edge.points.size());
        std::array<Vector3, 4> last_points;
        std::array<Vector2, 3> last_texf; // Inner side of the edge line, edge of the tarmac, bottom of the wall
        float along = 0.f;
        for (int row = 0; row < num_rows; row++)
        {
            const float progress = static_cast<float>(row) / (num_rows - 1);
            if (row > 0) { along += edge.points[row].distance(edge.points[row - 1]) / TEXTURE_LENGTH; }

            std::array<Vector3, 4> points;
            float up[4], outward[4];
            for (int i = 0; i < 4; i++)
            {
                outward[i] = Math::lerp(from.outward[i], to.outward[i], progress);
                up[i] = Math::lerp(from.up[i], to.up[i], progress);
                points[i] = edge.points[row] + edge.outward[row] * outward[i] + Vector3(0.f, up[i], 0.f);
            }
            points[3] = this->baseOf(points[2]);

            static const float WALL_SCALE = 0.25f / 4.5f;
            const std::array<Vector2, 3> texf = {
                Vector2(along, LINE_END), Vector2(along, TARMAC_EDGE),
                Vector2(along, std::min(1.f, 0.746f + (points[2].y - points[3].y) * WALL_SCALE)) };
            if (row > 0)
            {
                const Vector3 out = edge.outward[row];
                this->addFacingQuad({ edge.inner[row - 1], edge.inner[row], points[0], last_points[0] },
                    { last_texf[0], texf[0], texf[1], last_texf[1] }, TextureFit::TEXFIT_ROAD, Vector3::UNIT_Y);
                if (is_curb)
                {
                    const float inside_v = 0.496f + up[1] * WALL_SCALE;
                    const float top_v = 0.621f + (outward[2] - outward[1]) * WALL_SCALE;
                    this->addFacingQuad({ last_points[0], points[0], points[1], last_points[1] },
                        { Vector2(last_texf[0].x, 0.496f), Vector2(along, 0.496f), Vector2(along, inside_v), Vector2(last_texf[0].x, inside_v) },
                        TextureFit::TEXFIT_CONCRETEWALLI, -out);
                    this->addFacingQuad({ last_points[1], points[1], points[2], last_points[2] },
                        { Vector2(last_texf[0].x, 0.621f), Vector2(along, 0.621f), Vector2(along, top_v), Vector2(last_texf[0].x, top_v) },
                        TextureFit::TEXFIT_CONCRETETOP, Vector3::UNIT_Y);
                }
                else
                {
                    // In the order of `addBlock()`: both parts of the texture run outwards
                    const float last_along = last_texf[0].x;
                    this->addFacingQuad({ last_points[0], points[0], points[1], last_points[1] },
                        { Vector2(last_along, 0.036f), Vector2(along, 0.036f), Vector2(along, 0.072f), Vector2(last_along, 0.072f) },
                        TextureFit::TEXFIT_ROADS2, Vector3::UNIT_Y);
                    this->addFacingQuad({ last_points[1], points[1], points[2], last_points[2] },
                        { Vector2(last_along, 0.001f), Vector2(along, 0.001f), Vector2(along, 0.036f), Vector2(last_along, 0.036f) },
                        TextureFit::TEXFIT_ROADS1, Vector3::UNIT_Y);
                }
                this->addFacingQuad({ last_points[2], points[2], points[3], last_points[3] },
                    { Vector2(last_texf[0].x, 0.746f), Vector2(along, 0.746f), texf[2], last_texf[2] }, TextureFit::TEXFIT_BRICKWALL, out);
            }
            last_points = points;
            last_texf = texf;
        }
    }
}

void ProceduralRoad::computePoints(Vector3* pts, Vector3 pos, Quaternion rot, RoadType type, float width, float bwidth, float bheight)
{
    if (type == RoadType::ROAD_FLAT)
    {
        pts[1] = pos + rot * Vector3(0, -bheight, bwidth + width / 2.0);
        pts[0] = baseOf(pts[1]);
        pts[2] = pos + rot * Vector3(0, -bheight / 4.0, bwidth / 3.0 + width / 2.0);
        pts[3] = pos + rot * Vector3(0, 0, width / 2.0);
        pts[4] = pos + rot * Vector3(0, 0, -width / 2.0);
        pts[5] = pos + rot * Vector3(0, -bheight / 4.0, -bwidth / 3.0 - width / 2.0);
        pts[6] = pos + rot * Vector3(0, -bheight, -bwidth - width / 2.0);
        pts[7] = baseOf(pts[6]);
    }
    if (type == RoadType::ROAD_BOTH)
    {
        pts[1] = pos + rot * Vector3(0, bheight, bwidth + width / 2.0);
        pts[0] = baseOf(pts[1]);
        pts[2] = pos + rot * Vector3(0, bheight, width / 2.0);
        pts[3] = pos + rot * Vector3(0, 0, width / 2.0);
        pts[4] = pos + rot * Vector3(0, 0, -width / 2.0);
        pts[5] = pos + rot * Vector3(0, bheight, -width / 2.0);
        pts[6] = pos + rot * Vector3(0, bheight, -bwidth - width / 2.0);
        pts[7] = baseOf(pts[6]);
    }
    if (type == RoadType::ROAD_LEFT)
    {
        pts[1] = pos + rot * Vector3(0, -bheight, bwidth + width / 2.0);
        pts[0] = baseOf(pts[1]);
        pts[2] = pos + rot * Vector3(0, -bheight / 4.0, bwidth / 3.0 + width / 2.0);
        pts[3] = pos + rot * Vector3(0, 0, width / 2.0);
        pts[4] = pos + rot * Vector3(0, 0, -width / 2.0);
        pts[5] = pos + rot * Vector3(0, bheight, -width / 2.0);
        pts[6] = pos + rot * Vector3(0, bheight, -bwidth - width / 2.0);
        pts[7] = baseOf(pts[6]);
    }
    if (type == RoadType::ROAD_RIGHT)
    {
        pts[1] = pos + rot * Vector3(0, bheight, bwidth + width / 2.0);
        pts[0] = baseOf(pts[1]);
        pts[2] = pos + rot * Vector3(0, bheight, width / 2.0);
        pts[3] = pos + rot * Vector3(0, 0, width / 2.0);
        pts[4] = pos + rot * Vector3(0, 0, -width / 2.0);
        pts[5] = pos + rot * Vector3(0, -bheight / 4.0, -bwidth / 3.0 - width / 2.0);
        pts[6] = pos + rot * Vector3(0, -bheight, -bwidth - width / 2.0);
        pts[7] = baseOf(pts[6]);
    }
    if (type == RoadType::ROAD_BRIDGE)
    {
        pts[0] = pos + rot * Vector3(0, -0.4, bwidth + width / 2.0);
        pts[1] = pos + rot * Vector3(0, bheight, bwidth + width / 2.0);
        pts[2] = pos + rot * Vector3(0, bheight, width / 2.0);
        pts[3] = pos + rot * Vector3(0, 0, width / 2.0);
        pts[4] = pos + rot * Vector3(0, 0, -width / 2.0);
        pts[5] = pos + rot * Vector3(0, bheight, -width / 2.0);
        pts[6] = pos + rot * Vector3(0, bheight, -bwidth - width / 2.0);
        pts[7] = pos + rot * Vector3(0, -0.4, -bwidth - width / 2.0);
    }
    if (type == RoadType::ROAD_MONORAIL)
    {
        pts[0] = pos + rot * Vector3(0, -1.4, bwidth + width / 2.0);
        pts[1] = pos + rot * Vector3(0, bheight, bwidth + width / 2.0);
        pts[2] = pos + rot * Vector3(0, bheight, width / 2.0);
        pts[3] = pos + rot * Vector3(0, 0, width / 2.0);
        pts[4] = pos + rot * Vector3(0, 0, -width / 2.0);
        pts[5] = pos + rot * Vector3(0, bheight, -width / 2.0);
        pts[6] = pos + rot * Vector3(0, bheight, -bwidth - width / 2.0);
        pts[7] = pos + rot * Vector3(0, -1.4, -bwidth - width / 2.0);
    }
}

inline Vector3 ProceduralRoad::baseOf(Vector3 p)
{
    float y = RoR::App::GetGameContext()->GetTerrain()->getHeightAt(p.x, p.z) - 0.01;

    if (y > p.y)
    {
        y = p.y - 0.01;
    }

    return Vector3(p.x, y, p.z);
}

void ProceduralRoad::addQuad(Vector3 p1, Vector3 p2, Vector3 p3, Vector3 p4, TextureFit texfit, Vector3 pos, Vector3 lastpos, float width, bool flip)
{
    Vector2 texf[4];
    if (m_distance >= 0.f && m_last_distance >= 0.f && !m_is_adding_pillar && texfit != TextureFit::TEXFIT_NONE)
        this->textureFitContinuous({ p1, p2, p3, p4 }, texfit, texf, pos, width);
    else
        textureFit(p1, p2, p3, p4, texfit, texf, pos, lastpos, width);
    this->addTexturedQuad({ p1, p2, p3, p4 }, texf, texfit, flip);
}

/// Keeps the part of a convex polygon with a positive distance. `interpolate(a, b, part)`: the vertex on an edge
template <class T, class Distance, class Interpolate>
static std::vector<T> CutPolygon(std::vector<T> const& polygon, Distance get_distance, Interpolate interpolate)
{
    std::vector<T> cut;
    for (size_t i = 0; i < polygon.size(); i++)
    {
        T const& a = polygon[i];
        T const& b = polygon[(i + 1) % polygon.size()];
        const float distance_a = get_distance(a), distance_b = get_distance(b);
        if (distance_a >= 0.f) { cut.push_back(a); }
        if ((distance_a > 0.f && distance_b < 0.f) || (distance_a < 0.f && distance_b > 0.f))
        {
            cut.push_back(interpolate(a, b, distance_a / (distance_a - distance_b)));
        }
    }
    return cut;
}

/// Seen from above, to the left or right of the line depending on `side`
static float GetLineSide(Vector2 const& start, Vector2 const& end, float side, Vector3 const& point)
{
    return (end - start).normalisedCopy().crossProduct(Vector2(point.x, point.z) - start) * side;
}

void ProceduralRoad::addGroovedTriangle(std::array<SurfaceVertex, 3> const& triangle, TextureFit texfit)
{
    typedef std::vector<SurfaceVertex> Polygon;
    auto interpolate = [](SurfaceVertex const& a, SurfaceVertex const& b, float part)
    {
        return SurfaceVertex{ a.position + (b.position - a.position) * part, a.texcoord + (b.texcoord - a.texcoord) * part };
    };

    const Vector3 normal = (triangle[1].position - triangle[0].position).crossProduct(triangle[2].position - triangle[0].position).normalisedCopy();
    const bool faces_up = normal.y > 0.3f;

    std::vector<Polygon> polygons = { { triangle.begin(), triangle.end() } };
    for (RailGroove const& groove : *m_grooves)
    {
        const float side = ((groove.corners[1] - groove.corners[0]).crossProduct(groove.corners[2] - groove.corners[0]) > 0.f) ? 1.f : -1.f;
        std::vector<Polygon> remaining;
        for (Polygon const& polygon : polygons)
        {
            // What is outside of one edge stays, the rest goes on to the next one
            Polygon inside = polygon;
            std::vector<Polygon> outside;
            for (int i : {1, 3, 0, 2}) // First the ends, so that the long sides are as long as the groove
            {
                Vector2 const& start = groove.corners[i];
                Vector2 const& end = groove.corners[(i + 1) % 4];
                const Polygon part = CutPolygon(inside, [&](SurfaceVertex const& v) { return -GetLineSide(start, end, side, v.position); }, interpolate);
                if (part.size() > 2) { outside.push_back(part); }
                inside = CutPolygon(inside, [&](SurfaceVertex const& v) { return GetLineSide(start, end, side, v.position); }, interpolate);
                if (inside.size() < 3)
                    break;
            }
            if (inside.size() < 3)
            {
                remaining.push_back(polygon); // Not touched
                continue;
            }
            remaining.insert(remaining.end(), outside.begin(), outside.end());
            if (faces_up) { this->addGrooveSides(inside, groove); }
        }
        polygons.swap(remaining);
    }
    for (Polygon const& polygon : polygons)
    {
        this->addPolygon(polygon, texfit);
    }
}

void ProceduralRoad::addPolygon(std::vector<SurfaceVertex> const& polygon, TextureFit texfit)
{
    static const float MIN_AREA = 0.0001f;

    const int num_vertices = static_cast<int>(polygon.size());
    Vector3 area = Vector3::ZERO;
    for (int i = 2; i < num_vertices; i++)
    {
        area += (polygon[i - 1].position - polygon[0].position).crossProduct(polygon[i].position - polygon[0].position) * 0.5f;
    }
    if (area.length() < MIN_AREA || vertexcount + num_vertices > static_cast<int>(MAX_VERTEX) || tricount + num_vertices - 2 > static_cast<int>(MAX_TRIS))
        return;

    const int first_vertex = vertexcount;
    for (SurfaceVertex const& v : polygon)
    {
        vertex[vertexcount] = v.position;
        tex[vertexcount] = v.texcoord;
        vertexcount++;
    }
    for (int i = 2; i < num_vertices; i++)
    {
        tris[tricount * 3] = static_cast<uint16_t>(first_vertex);
        tris[tricount * 3 + 1] = static_cast<uint16_t>(first_vertex + i - 1);
        tris[tricount * 3 + 2] = static_cast<uint16_t>(first_vertex + i);
        tricount++;
        if (collision)
        {
            const int tri_id = App::GetGameContext()->GetTerrain()->GetCollisions()->addCollisionTri(
                polygon[0].position, polygon[i - 1].position, polygon[i].position, this->getGroundModel(texfit));
            if (tri_id >= 0) { registeredCollTris.push_back(tri_id); }
        }
    }
}

void ProceduralRoad::addGrooveSides(std::vector<SurfaceVertex> const& polygon, RailGroove const& groove)
{
    static const Vector3 DEPTH(0.f, 0.2f, 0.f); // Down to the ballast
    static const float TOLERANCE = 0.001f;
    static const float TOP = 0.496f; // Concrete, see `textureFit()`
    static const float BOTTOM = TOP + DEPTH.y * 0.25f / 4.5f;

    for (size_t i = 0; i < polygon.size(); i++)
    {
        SurfaceVertex const& a = polygon[i];
        SurfaceVertex const& b = polygon[(i + 1) % polygon.size()];
        for (int side : {0, 2})
        {
            Vector2 const& start = groove.corners[side];
            Vector2 const& end = groove.corners[side + 1];
            if (std::abs(GetLineSide(start, end, 1.f, a.position)) > TOLERANCE || std::abs(GetLineSide(start, end, 1.f, b.position)) > TOLERANCE
                || a.position.squaredDistance(b.position) < TOLERANCE * TOLERANCE)
                continue;

            // The front faces into the groove. Only to look at: the rails are what wheels run against
            const Vector2 inwards = groove.corners[3 - side] - groove.corners[side];
            std::vector<SurfaceVertex> wall = {
                { a.position, Vector2(a.texcoord.x, TOP) }, { b.position, Vector2(b.texcoord.x, TOP) },
                { b.position - DEPTH, Vector2(b.texcoord.x, BOTTOM) }, { a.position - DEPTH, Vector2(a.texcoord.x, BOTTOM) } };
            const Vector3 normal = (wall[1].position - wall[0].position).crossProduct(wall[2].position - wall[0].position);
            if (normal.x * inwards.x + normal.z * inwards.y < 0.f) { std::reverse(wall.begin(), wall.end()); }

            const bool had_collision = collision;
            collision = false;
            this->addPolygon(wall, TextureFit::TEXFIT_CONCRETEWALLI);
            collision = had_collision;
        }
    }
}

ground_model_t* ProceduralRoad::getGroundModel(TextureFit texfit) const
{
    if (m_customGroundmodel)
        return m_customGroundmodel;

    const bool is_tarmac = texfit == TextureFit::TEXFIT_ROAD || texfit == TextureFit::TEXFIT_ROADS1 || texfit == TextureFit::TEXFIT_ROADS2
        || texfit == TextureFit::TEXFIT_ROADS3 || texfit == TextureFit::TEXFIT_ROADS4;
    return App::GetGameContext()->GetTerrain()->GetCollisions()->getGroundModelByString(is_tarmac ? "asphalt" : "concrete");
}

void ProceduralRoad::addTexturedQuad(std::array<Vector3, 4> const& p, Vector2 const* texf, TextureFit texfit, bool flip)
{
    if (m_grooves)
    {
        const SurfaceVertex v[4] = { { p[0], texf[0] }, { p[1], texf[1] }, { p[2], texf[2] }, { p[3], texf[3] } };
        this->addGroovedTriangle({ v[0], v[1], flip ? v[3] : v[2] }, texfit);
        this->addGroovedTriangle({ flip ? v[1] : v[0], v[2], v[3] }, texfit);
        return;
    }

    if (vertexcount + 3 >= MAX_VERTEX || tricount * 3 + 3 + 2 >= MAX_TRIS * 3)
        return;
    //vertexes
    vertex[vertexcount] = p[0];
    tex[vertexcount] = texf[0];
    vertex[vertexcount + 1] = p[1];
    tex[vertexcount + 1] = texf[1];
    vertex[vertexcount + 2] = p[2];
    tex[vertexcount + 2] = texf[2];
    vertex[vertexcount + 3] = p[3];
    tex[vertexcount + 3] = texf[3];
    //tris
    if (flip)
    {
        tris[tricount * 3] = vertexcount;
        tris[tricount * 3 + 1] = vertexcount + 1;
        tris[tricount * 3 + 2] = vertexcount + 3;
        tris[tricount * 3 + 3] = vertexcount + 1;
        tris[tricount * 3 + 3 + 1] = vertexcount + 2;
        tris[tricount * 3 + 3 + 2] = vertexcount + 3;
    }
    else
    {
        tris[tricount * 3] = vertexcount;
        tris[tricount * 3 + 1] = vertexcount + 1;
        tris[tricount * 3 + 2] = vertexcount + 2;
        tris[tricount * 3 + 3] = vertexcount;
        tris[tricount * 3 + 3 + 1] = vertexcount + 2;
        tris[tricount * 3 + 3 + 2] = vertexcount + 3;
    }
    if (collision)
    {
        addCollisionQuad(p[0], p[1], p[2], p[3], this->getGroundModel(texfit), flip);
    }
    tricount += 2;
    vertexcount += 4;
}

void ProceduralRoad::textureFitContinuous(std::array<Vector3, 4> corners, TextureFit texfit, Vector2* texc, Vector3 pos, float width)
{
    // Each corner is measured from its own cross-section, as if the road was straight and level
    const Vector3 straight_lastpos(m_last_distance - m_distance, 0.f, 0.f);
    bool is_at_last[4];
    for (int i = 0; i < 4; i++)
    {
        const Vector3 from_last = lastrot.Inverse() * (corners[i] - lastpos);
        const Vector3 from_new = m_rot.Inverse() * (corners[i] - pos);
        is_at_last[i] = std::abs(from_last.x) < std::abs(from_new.x);
        corners[i] = is_at_last[i] ? straight_lastpos + Vector3(0.f, from_last.y, from_last.z) : Vector3(0.f, from_new.y, from_new.z);
    }
    this->textureFit(corners[0], corners[1], corners[2], corners[3], texfit, texc, Vector3::ZERO, straight_lastpos, width);
    for (int i = 0; i < 4; i++)
    {
        texc[i].x = (is_at_last[i] ? m_last_distance : m_distance) / -10.f; // Same scale and direction
    }
}

void ProceduralRoad::textureFit(Vector3 p1, Vector3 p2, Vector3 p3, Vector3 p4, TextureFit texfit, Vector2* texc, Vector3 pos, Vector3 lastpos, float width)
{
    int i;

    if (texfit == TextureFit::TEXFIT_BRICKWALL || texfit == TextureFit::TEXFIT_CONCRETEWALL || texfit == TextureFit::TEXFIT_CONCRETEWALLI)
    {
        Vector3 ps[4];
        ps[0] = p1;
        ps[1] = p2;
        ps[2] = p3;
        ps[3] = p4;
        Vector3 pref1 = pos;
        Vector3 pref2 = lastpos;
        //make matrix
        Vector3 bx = pref2 - pref1;
        bx.normalise();
        Vector3 by = Vector3::UNIT_Y;
        Vector3 bz = bx.crossProduct(by);
        //coordinates change matrix
        Matrix3 reverse;
        reverse.SetColumn(0, bx);
        reverse.SetColumn(1, by);
        reverse.SetColumn(2, bz);
        Matrix3 forward;
        forward = reverse.Inverse();
        //transpose
        for (i = 0; i < 4; i++)
        {
            Vector3 trv = forward * (ps[i] - pref1);
            if (texfit == TextureFit::TEXFIT_BRICKWALL)
            {
                float ty = 0.746 - trv.y * 0.25 / 4.5;
                // fix overlapping
                if (ty > 1)
                    ty = 1;
                texc[i] = Vector2(trv.x / 10.0, ty);
            }
            if (texfit == TextureFit::TEXFIT_CONCRETEWALL)
            {
                // fix overlapping
                float ty = 0.496 - (trv.y - 0.7) * 0.25 / 4.5;
                if (ty > 1)
                    ty = 1;
                texc[i] = Vector2(trv.x / 10.0, ty);
            }
            if (texfit == TextureFit::TEXFIT_CONCRETEWALLI)
            {
                float ty = 0.496 + trv.y * 0.25 / 4.5;
                // fix overlapping
                if (ty > 1)
                    ty = 1;
                texc[i] = Vector2(trv.x / 10.0, ty);
            }
        }
        return;
    }
    if (texfit == TextureFit::TEXFIT_ROAD || texfit == TextureFit::TEXFIT_ROADS1 || texfit == TextureFit::TEXFIT_ROADS2 || texfit == TextureFit::TEXFIT_ROADS3 || texfit == TextureFit::TEXFIT_ROADS4 || texfit == TextureFit::TEXFIT_CONCRETETOP || texfit == TextureFit::TEXFIT_CONCRETEUNDER)
    {
        Vector3 ps[4];
        ps[0] = p1;
        ps[1] = p2;
        ps[2] = p3;
        ps[3] = p4;
        Vector3 pref1 = pos;
        Vector3 pref2 = lastpos;
        //project
        for (i = 0; i < 4; i++)
            ps[i].y = 0;
        pref1.y = 0;
        pref2.y = 0;
        //make matrix
        Vector3 bx = pref2 - pref1;
        bx.normalise();
        Vector3 by = Vector3::UNIT_Y;
        Vector3 bz = bx.crossProduct(by);
        //coordinates change matrix
        Matrix3 reverse;
        reverse.SetColumn(0, bx);
        reverse.SetColumn(1, by);
        reverse.SetColumn(2, bz);
        Matrix3 forward;
        forward = reverse.Inverse();
        //transpose
        float trvrefz = 0.0;
        for (i = 0; i < 4; i++)
        {
            Vector3 trv = forward * (ps[i] - pref1);
            if (texfit == TextureFit::TEXFIT_CONCRETETOP)
            {
                if (i == 0)
                    trvrefz = trv.z;
                texc[i] = Vector2(trv.x / 10.0, 0.621 + (trv.z - trvrefz) * 0.25 / 4.5);
            }
            else
            {
                float v1 = 0.072;
                float v2 = 0.423;
                if (texfit == TextureFit::TEXFIT_ROADS1)
                {
                    v1 = 0.001;
                    v2 = 0.036;
                };
                if (texfit == TextureFit::TEXFIT_ROADS2)
                {
                    v1 = 0.036;
                    v2 = 0.072;
                };
                if (texfit == TextureFit::TEXFIT_ROADS3)
                {
                    v1 = 0.423;
                    v2 = 0.458;
                };
                if (texfit == TextureFit::TEXFIT_ROADS4)
                {
                    v1 = 0.458;
                    v2 = 0.493;
                };
                if (texfit == TextureFit::TEXFIT_CONCRETEUNDER)
                {
                    v1 = 0.496;
                    v2 = 0.745;
                };
                if (i < 2)
                    texc[i] = Vector2(trv.x / 10.0, v1);
                else
                    texc[i] = Vector2(trv.x / 10.0, v2);
            }
        }
        return;
    }
    //default
    for (i = 0; i < 4; i++)
        texc[i] = Vector2(0, 0);
}

void ProceduralRoad::addCollisionQuad(Vector3 p1, Vector3 p2, Vector3 p3, Vector3 p4, ground_model_t* gm, bool flip)
{
    int triID = 0;
    if (flip)
    {
        triID = App::GetGameContext()->GetTerrain()->GetCollisions()->addCollisionTri(p1, p2, p4, gm);
        if (triID >= 0)
            registeredCollTris.push_back(triID);

        triID = App::GetGameContext()->GetTerrain()->GetCollisions()->addCollisionTri(p4, p2, p3, gm);
        if (triID >= 0)
            registeredCollTris.push_back(triID);
    }
    else
    {
        triID = App::GetGameContext()->GetTerrain()->GetCollisions()->addCollisionTri(p1, p2, p3, gm);
        if (triID >= 0)
            registeredCollTris.push_back(triID);

        triID = App::GetGameContext()->GetTerrain()->GetCollisions()->addCollisionTri(p1, p3, p4, gm);
        if (triID >= 0)
            registeredCollTris.push_back(triID);
    }
}

void ProceduralRoad::addCollisionQuad(Ogre::Vector3 p1, Ogre::Vector3 p2, Ogre::Vector3 p3, Ogre::Vector3 p4, std::string const& gm_name, bool flip /*= false*/)
{
    ground_model_t* gm = App::GetGameContext()->GetTerrain()->GetCollisions()->getGroundModelByString(gm_name);
    if (gm)
    {
        this->addCollisionQuad(p1, p2, p3, p4, gm, flip);
    }
    else
    {
        App::GetConsole()->putMessage(Console::CONSOLE_MSGTYPE_TERRN, Console::CONSOLE_SYSTEM_WARNING, 
            fmt::format("ProceduralRoad::addCollisionQuad() - ground model '{}' does not exist", gm_name));
    }
}

void ProceduralRoad::createMesh(const std::string& materialName /*= "" */)
{
    ROR_ASSERT(App::GetGameContext()->GetTerrain());

    AxisAlignedBox aab;
    union
    {
        float* vertices;
        CoVertice_t* covertices;
    };
    /// Create the mesh via the MeshManager
    Ogre::String mesh_name = Ogre::String("RoadSystem-").append(Ogre::StringConverter::toString(mid));
    msh = MeshManager::getSingleton().createManual(mesh_name, ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME);

    mainsub = msh->createSubMesh();
    // Make sure custom material exists
    if (materialName == "")
    {
        mainsub->setMaterialName(PROROAD_DEFAULT_MATERIAL, ContentManager::ResourcePack::MATERIALS.resource_group_name);
    }
    else if (!MaterialManager::getSingleton().resourceExists(materialName, App::GetGameContext()->GetTerrain()->getTerrainFileResourceGroup()))
    {
        LOG(fmt::format("[RoR|ProceduralRoad] Custom material '{}' does not exist. Using default.", materialName));
        mainsub->setMaterialName(PROROAD_DEFAULT_MATERIAL, ContentManager::ResourcePack::MATERIALS.resource_group_name);
    }
    else
    {
        mainsub->setMaterialName(materialName, App::GetGameContext()->GetTerrain()->getTerrainFileResourceGroup());
    }

    /// Define the vertices
    size_t vbufCount = (2 * 3 + 2) * vertexcount;
    vertices = (float*)malloc(vbufCount * sizeof(float));
    int i;
    //fill values
    for (i = 0; i < vertexcount; i++)
    {
        covertices[i].texcoord = tex[i];
        covertices[i].vertex = vertex[i];
        //normals are computed later
        covertices[i].normal = Vector3::ZERO;
        aab.merge(vertex[i]);
    }

    /// Define triangles
    size_t ibufCount = 3 * tricount;

    //compute normals
    for (i = 0; i < tricount && i * 3 + 2 < MAX_TRIS * 3; i++)
    {
        Vector3 v1, v2;
        v1 = covertices[tris[i * 3 + 1]].vertex - covertices[tris[i * 3]].vertex;
        v2 = covertices[tris[i * 3 + 2]].vertex - covertices[tris[i * 3]].vertex;
        v1 = v1.crossProduct(v2);
        v1.normalise();
        covertices[tris[i * 3]].normal += v1;
        covertices[tris[i * 3 + 1]].normal += v1;
        covertices[tris[i * 3 + 2]].normal += v1;
    }
    for (size_t i = 0; i < m_mouth_tris.size(); i += 3)
    {
        // The corners are shared: larger triangles count more, those without an area don't
        CoVertice_t* corners[3] = { &covertices[m_mouth_tris[i]], &covertices[m_mouth_tris[i + 1]], &covertices[m_mouth_tris[i + 2]] };
        const Vector3 normal = (corners[1]->vertex - corners[0]->vertex).crossProduct(corners[2]->vertex - corners[0]->vertex);
        for (CoVertice_t* corner : corners) { corner->normal += normal; }
    }
    //normalize
    for (i = 0; i < vertexcount; i++)
    {
        covertices[i].normal.normalise();
    }

    /// Create vertex data structure for vertices shared between sub meshes
    msh->sharedVertexData = new VertexData();
    msh->sharedVertexData->vertexCount = vertexcount;

    /// Create declaration (memory format) of vertex data
    VertexDeclaration* decl = msh->sharedVertexData->vertexDeclaration;
    size_t offset = 0;
    decl->addElement(0, offset, VET_FLOAT3, VES_POSITION);
    offset += VertexElement::getTypeSize(VET_FLOAT3);
    decl->addElement(0, offset, VET_FLOAT3, VES_NORMAL);
    offset += VertexElement::getTypeSize(VET_FLOAT3);
    decl->addElement(0, offset, VET_FLOAT2, VES_TEXTURE_COORDINATES, 0);
    offset += VertexElement::getTypeSize(VET_FLOAT2);

    /// Allocate vertex buffer of the requested number of vertices (vertexCount)
    /// and bytes per vertex (offset)
    HardwareVertexBufferSharedPtr vbuf =
        HardwareBufferManager::getSingleton().createVertexBuffer(
            offset, msh->sharedVertexData->vertexCount, HardwareBuffer::HBU_STATIC_WRITE_ONLY);

    /// Upload the vertex data to the card
    vbuf->writeData(0, vbuf->getSizeInBytes(), vertices, true);

    /// Set vertex buffer binding so buffer 0 is bound to our vertex buffer
    VertexBufferBinding* bind = msh->sharedVertexData->vertexBufferBinding;
    bind->setBinding(0, vbuf);

    //for the face
    /// Allocate index buffer of the requested number of vertices (ibufCount)
    HardwareIndexBufferSharedPtr ibuf = HardwareBufferManager::getSingleton().
        createIndexBuffer(
            HardwareIndexBuffer::IT_16BIT,
            ibufCount,
            HardwareBuffer::HBU_STATIC_WRITE_ONLY);

    /// Upload the index data to the card
    ibuf->writeData(0, ibuf->getSizeInBytes(), tris, true);

    /// Set parameters of the submesh
    mainsub->useSharedVertices = true;
    mainsub->indexData->indexBuffer = ibuf;
    mainsub->indexData->indexCount = ibufCount;
    mainsub->indexData->indexStart = 0;

    if (!m_mouth_tris.empty())
    {
        SubMesh* mouth_sub = msh->createSubMesh();
        mouth_sub->setMaterialName(PROROAD_MOUTH_MATERIAL, ContentManager::ResourcePack::MATERIALS.resource_group_name);
        HardwareIndexBufferSharedPtr mouth_ibuf = HardwareBufferManager::getSingleton().createIndexBuffer(
            HardwareIndexBuffer::IT_16BIT, m_mouth_tris.size(), HardwareBuffer::HBU_STATIC_WRITE_ONLY);
        mouth_ibuf->writeData(0, mouth_ibuf->getSizeInBytes(), m_mouth_tris.data(), true);
        mouth_sub->useSharedVertices = true;
        mouth_sub->indexData->indexBuffer = mouth_ibuf;
        mouth_sub->indexData->indexCount = m_mouth_tris.size();
        mouth_sub->indexData->indexStart = 0;
    }

    msh->_setBounds(aab, true);

    /// Notify Mesh object that it has been loaded
    msh->load();

    free(vertices);
};


void ProceduralRoad::createMaterials()
{
    if (!msh)
    {
        return;
    }

    // Clone the (default or custom) materials so each road gets unique instances;
    // RTSS techniques are generated per material and must not be shared between terrains.
    for (SubMesh* submesh : msh->getSubMeshes())
    {
        MaterialPtr orig_mat = submesh->getMaterial();
        if (!orig_mat)
        {
            return;
        }
        MaterialPtr mat = RTSSManager::CloneMaterial(*orig_mat, fmt::format("RoadSystem-Material-{}-{}", mid, m_materials.size()));
        App::GetGameContext()->GetTerrain()->getRTSSManager()->EnableRTSS(mat);
        WetSurface::Enable(mat);
        m_materials.push_back(mat);
    }
}
