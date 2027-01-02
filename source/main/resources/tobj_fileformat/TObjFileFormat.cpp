/*
    This source file is part of Rigs of Rods
    Copyright 2016-2017 Petr Ohlidal

    For more information, see http://www.rigsofrods.org/

    Rigs of Rods is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License version 3, as
    published by the Free Software Foundation.

    Rigs of Rods is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with Rigs of Rods. If not, see <http://www.gnu.org/licenses/>.
*/

#include "TObjFileFormat.h"

#include "Actor.h"
#include "ProceduralRoad.h"

#define LOGSTREAM Ogre::LogManager::getSingleton().stream() << "[RoR|TObj fileformat] "

using namespace RoR;
using namespace Ogre;

// --------------------------------
// TObjEntry

TObjEntry::TObjEntry(Ogre::Vector3 pos, Ogre::Vector3 rot, const char* odef, TObjSpecialObject spc, const char* ty, const char* nam):
    position(pos),
    rotation(rot),
    special(spc)
{
    strcpy(type, ty);
    strcpy(instance_name, nam);
    strcpy(odef_name, odef);
}

bool TObjEntry::IsRoad() const
{
    return (special >= TObjSpecialObject::ROAD) && (special <= TObjSpecialObject::ROAD_BRIDGE);
}

bool TObjEntry::IsActor() const
{
    return (special == TObjSpecialObject::TRUCK)   || (special == TObjSpecialObject::LOAD) ||
           (special == TObjSpecialObject::MACHINE) || (special == TObjSpecialObject::BOAT) ||
           (special == TObjSpecialObject::TRUCK2);
}

// --------------------------------
// Parser

void TObjParser::Prepare()
{
    m_cur_line           = nullptr;
    m_line_number        = 0;
    m_in_procedural_road = false;
    m_cur_procedural_obj = new ProceduralObject();
    m_cur_procedural_obj_start_line = -1;
    m_road2_num_blocks   = 0;
    m_default_rendering_distance = 0.f;
    m_clears_vegetation  = false;
    m_is_on_surface      = false;
    m_rot_yxz            = false;
    
    m_def = TObjDocumentPtr(new TObjDocument());
}

bool TObjParser::ProcessLine(const char* line)
{
    bool result = true;
    if ((line != nullptr) && (line[0] != 0))
    {
        bool is_comment = (line[0] == '/') || (line[0] == ';');
        if (is_comment)
        {
            int text_start = 1;
            while (line[text_start] == '/')
            {
                text_start++;
            }
            m_preceding_line_comments += std::string(line + text_start) + "\n";
        }
        else
        {
            m_cur_line = line; // No trimming by design.
            m_cur_line_trimmed = line;
            while (m_cur_line_trimmed[0] == ' ' || m_cur_line_trimmed[0] == '\t')
            {
                m_cur_line_trimmed++;
            }
            result = this->ProcessCurrentLine();
            m_preceding_line_comments = "";
        }
    }
    m_line_number++;
    return result;
}

// retval true = continue processing (false = stop)
bool TObjParser::ProcessCurrentLine()
{
    // ** Process keywords

    if (!strcmp(m_cur_line, "end"))
    {
        return false;
    }
    if (strncmp(m_cur_line, "collision-tris", 14) == 0)
    {
        return true; // Obsolete - ignore it.
    }
    if (strncmp(m_cur_line, "grid", 4) == 0)
    {
        this->ProcessGridLine();
        return true;
    }
    if (strncmp(m_cur_line, "editor_tree", 11) == 0)
    {
        this->ProcessTreeInstanceLine();
        return true;
    }
    if (strncmp(m_cur_line, "trees", 5) == 0)
    {
        this->ProcessTreesLine();
        return true;
    }
    if (strncmp(m_cur_line, "grass", 5) == 0)
    {
        this->ProcessGrassLine();
        return true;
    }
    if (strncmp(m_cur_line, "set_default_rendering_distance", 30) == 0)
    {
        const int result = sscanf(m_cur_line, "set_default_rendering_distance %f", &m_default_rendering_distance);
        if (result != 1)
        {
            LOG(fmt::format("too few parameters on line: '{}' ({}, line {})", m_cur_line, m_filename, m_line_number));
        }
        return true;
    }
    if (strncmp(m_cur_line, "set_clears_vegetation", 21) == 0) // For the objects below
    {
        int value = 0;
        if (sscanf(m_cur_line, "set_clears_vegetation %d", &value) != 1)
        {
            LOG(fmt::format("too few parameters on line: '{}' ({}, line {})", m_cur_line, m_filename, m_line_number));
        }
        m_clears_vegetation = value != 0;
        return true;
    }
    if (strncmp(m_cur_line, "set_on_surface", 14) == 0) // For the vehicles below
    {
        int value = 0;
        if (sscanf(m_cur_line, "set_on_surface %d", &value) != 1)
        {
            LOG(fmt::format("too few parameters on line: '{}' ({}, line {})", m_cur_line, m_filename, m_line_number));
        }
        m_is_on_surface = value != 0;
        return true;
    }
    if (strncmp(m_cur_line, "rot_yxz", 7) == 0)
    {
        m_rot_yxz = true;
        return true;
    }
    if (strncmp("begin_procedural_roads", m_cur_line, 22) == 0)
    {
        m_cur_procedural_obj = new ProceduralObject(); // Hard reset, discarding last "non-procedural" road strip. For backwards compatibility. ~ Petr Ohlidal, 08/2020
        m_in_procedural_road = true;
        m_cur_procedural_obj_start_line = m_line_number;
        return true;
    }
    if (strncmp("end_procedural_roads", m_cur_line, 20) == 0)
    {
        if (m_in_procedural_road)
        {
            this->FlushProceduralObject();
        }
        m_in_procedural_road = false;
        return true;
    }

    // Procedural road directives:

    if (strncmp("smoothing_num_splits", m_cur_line_trimmed, 20) == 0)
    {
        if (m_in_procedural_road)
        {
            int result = sscanf(m_cur_line_trimmed, "smoothing_num_splits %d", &m_cur_procedural_obj->smoothing_num_splits);
            if (result != 1)
            {
                LOG(fmt::format("[RoR|TObj] not enough parameters at line '{}' ({}, line {})", m_cur_line, m_filename, m_line_number));
            }
        }
        return true;
    }
    if (strncmp("collision_enabled", m_cur_line_trimmed, 17) == 0)
    {
        if (m_in_procedural_road)
        {
            char valuebuf[100] = {};
            int result = sscanf(m_cur_line_trimmed, "collision_enabled %s", &valuebuf);
            if (result != 1)
            {
                LOG(fmt::format("[RoR|TObj] not enough parameters at line '{}' ({}, line {})", m_cur_line, m_filename, m_line_number));
            }
            m_cur_procedural_obj->collision_enabled = Ogre::StringConverter::parseBool(valuebuf, false);
        }
        return true;
    }
    if (strncmp("level_crossings", m_cur_line_trimmed, 15) == 0)
    {
        if (m_in_procedural_road)
        {
            char valuebuf[100] = {};
            if (sscanf(m_cur_line_trimmed, "level_crossings %99s", valuebuf) != 1)
            {
                LOG(fmt::format("[RoR|TObj] not enough parameters at line '{}' ({}, line {})", m_cur_line, m_filename, m_line_number));
            }
            m_cur_procedural_obj->level_crossings = Ogre::StringConverter::parseBool(valuebuf, false);
        }
        return true;
    }
    if (strncmp("ramps", m_cur_line_trimmed, 5) == 0)
    {
        if (m_in_procedural_road)
        {
            ProceduralObject& road = *m_cur_procedural_obj.GetRef();
            if (sscanf(m_cur_line_trimmed, "ramps %f %f %f %f %f", &road.ramp_slope,
                &road.ramps[0].length, &road.ramps[0].height, &road.ramps[1].length, &road.ramps[1].height) != 5)
            {
                LOG(fmt::format("[RoR|TObj] not enough parameters at line '{}' ({}, line {})", m_cur_line, m_filename, m_line_number));
            }
        }
        return true;
    }
    if (strncmp("lane_transition", m_cur_line_trimmed, 15) == 0)
    {
        if (m_in_procedural_road && sscanf(m_cur_line_trimmed, "lane_transition %f", &m_cur_procedural_obj->lane_transition) != 1)
        {
            LOG(fmt::format("[RoR|TObj] not enough parameters at line '{}' ({}, line {})", m_cur_line, m_filename, m_line_number));
        }
        return true;
    }
    if (strncmp("fork_markings", m_cur_line_trimmed, 13) == 0)
    {
        if (m_in_procedural_road && sscanf(m_cur_line_trimmed, "fork_markings %u", &m_cur_procedural_obj->fork_markings) != 1)
        {
            LOG(fmt::format("[RoR|TObj] not enough parameters at line '{}' ({}, line {})", m_cur_line, m_filename, m_line_number));
        }
        return true;
    }
    if (strncmp("custom_material", m_cur_line_trimmed, 15) == 0)
    {
        if (m_in_procedural_road)
        {
            char valuebuf[100] = {};
            int result = sscanf(m_cur_line_trimmed, "custom_material %s", &valuebuf);
            if (result != 1)
            {
                LOG(fmt::format("[RoR|TObj] not enough parameters at line '{}' ({}, line {})", m_cur_line, m_filename, m_line_number));
            }
            valuebuf[99] = '\0';
            m_cur_procedural_obj->custom_material = valuebuf;
        }
        return true;
    }
    if (strncmp("custom_groundmodel", m_cur_line_trimmed, 18) == 0)
    {
        if (m_in_procedural_road)
        {
            char valuebuf[100] = {};
            int result = sscanf(m_cur_line_trimmed, "custom_groundmodel %s", &valuebuf);
            if (result != 1)
            {
                LOG(fmt::format("[RoR|TObj] not enough parameters at line '{}' ({}, line {})", m_cur_line, m_filename, m_line_number));
            }
            valuebuf[99] = '\0';
            m_cur_procedural_obj->custom_groundmodel = valuebuf;
        }
        return true;
    }

    // ** Process entries (ODEF or special objects)

    if (m_in_procedural_road)
    {
        this->ProcessProceduralLine();
    }
    else
    {
        TObjEntry object;
        if (this->ParseObjectLine(object))
        {
            if (object.IsActor())
            {
                this->ProcessActorObject(object);
            }
            else if (object.IsRoad())
            {
                this->ProcessRoadObject(object);
            }
            else
            {
                m_def->objects.push_back(object);
            }
        }
    }
    return true;
}

TObjDocumentPtr TObjParser::Finalize()
{
    // finish the last road
    if (m_road2_num_blocks > 0)
    {
        Vector3 pp_pos = m_road2_last_pos + m_road2_last_rot * Vector3(10.0f, 0.0f, 0.9f);
        this->ImportProceduralPoint(pp_pos, m_road2_last_rot, TObjSpecialObject::ROAD);

        this->FlushProceduralObject();
    }

    m_def->document_name = m_filename;
    m_def->rot_yxz = m_rot_yxz;
    m_filename = "";

    TObjDocumentPtr tmp_def = m_def;
    m_def.reset();
    return tmp_def; // Pass ownership
}

void TObjParser::ProcessOgreStream(Ogre::DataStream* stream)
{
    m_filename = stream->getName();
    char raw_line_buf[TObj::LINE_BUF_LEN];
    bool keep_reading = true;
    while (keep_reading && !stream->eof())
    {
        stream->readLine(raw_line_buf, TObj::LINE_BUF_LEN);
        keep_reading = this->ProcessLine(raw_line_buf);
    }
}

// --------------------------------
// Processing

void TObjParser::ProcessTreeInstanceLine()
{
    TObjTreeInstance tree;
    char mesh[TObj::STR_LEN] = {};
    char collision_mesh[TObj::STR_LEN] = {};
    const int result = sscanf(m_cur_line, "editor_tree %f, %f, %f, %f, %299s %299s",
        &tree.x, &tree.z, &tree.yaw, &tree.scale, mesh, collision_mesh);
    if (result < 5)
    {
        LOG(fmt::format("[RoR|TObj] not enough parameters at line '{}' ({}, line {})", m_cur_line, m_filename, m_line_number));
        return;
    }
    tree.mesh = mesh;
    tree.collision_mesh = collision_mesh;
    m_def->tree_instances.push_back(tree);
}

void TObjParser::ProcessProceduralLine()
{
    ProceduralPoint point;
    Str<300> obj_name;
    Ogre::Vector3 rot = Ogre::Vector3::ZERO;
    int options_start = 0;
    sscanf(m_cur_line, "%f, %f, %f, %f, %f, %f, %f, %f, %f, %s%n",
        &point.position.x, &point.position.y,  &point.position.z,
        &rot.x, &rot.y, &rot.z,
        &point.width, &point.bwidth, &point.bheight, obj_name.GetBuffer(), &options_start);

    point.rotation = this->CalcRotation(rot, m_rot_yxz);

         if (obj_name == "flat"             ) { point.type = RoadType::ROAD_FLAT;  }
    else if (obj_name == "left"             ) { point.type = RoadType::ROAD_LEFT;  }
    else if (obj_name == "right"            ) { point.type = RoadType::ROAD_RIGHT; }
    else if (obj_name == "both"             ) { point.type = RoadType::ROAD_BOTH;  }
    else if (obj_name == "bridge"           ) { point.type = RoadType::ROAD_BRIDGE;    point.pillartype = 1; }
    else if (obj_name == "monorail"         ) { point.type = RoadType::ROAD_MONORAIL;  point.pillartype = 2; }
    else if (obj_name == "monorail2"        ) { point.type = RoadType::ROAD_MONORAIL;  point.pillartype = 0; }
    else if (obj_name == "bridge_no_pillars") { point.type = RoadType::ROAD_BRIDGE;    point.pillartype = 0; }
    else if (obj_name == "rail"             ) { point.type = RoadType::ROAD_RAIL; }
    else if (obj_name == "rail_transitions" ) { point.type = RoadType::ROAD_RAIL; point.has_transitions = true; }
    else                                      { point.type = RoadType::ROAD_AUTOMATIC; point.pillartype = 1; }

    // Optional; versions without them ignore them
    if (options_start > 0)
    {
        std::string option_text = m_cur_line + options_start;
        const size_t lanes_start = option_text.find("lanes"); // Behind the numbers
        if (lanes_start != std::string::npos)
        {
            int lanes = 0;
            if (sscanf(option_text.c_str() + lanes_start, "lanes %d", &lanes) == 1 && lanes == 4) { point.lanes = lanes; }
            option_text.resize(lanes_start);
        }
        std::istringstream options(option_text);
        int has_pillars = 0;
        options >> point.curve_radius >> point.joined_half_width >> point.bridge_height >> has_pillars;
        if (has_pillars && point.bridge_height > 0.f) { point.pillartype = 1; }
        std::pair<float, float> bridge;
        while (options >> bridge.first >> bridge.second)
        {
            if (bridge.first >= 0.f && bridge.first < bridge.second && bridge.second <= 1.f) { point.bridges.push_back(bridge); }
        }
    }

    // Attach comments
    point.comments = m_preceding_line_comments;

    m_cur_procedural_obj->points.push_back(new ProceduralPoint(point));
}

void TObjParser::ProcessGridLine()
{
    Ogre::Vector3 & pos = m_def->grid_position;
    sscanf(m_cur_line, "grid %f, %f, %f", &pos.x, &pos.y, &pos.z); // No error check by design
    m_def->grid_enabled = true;
}

void TObjParser::ProcessTreesLine()
{
    TObjTree tree;
    sscanf(m_cur_line, "trees %f, %f, %f, %f, %f, %f, %f, %s %s %s %f %s",
        &tree.yaw_from,      &tree.yaw_to,
        &tree.scale_from,    &tree.scale_to,
        &tree.high_density,
        &tree.min_distance,  &tree.max_distance,
         tree.tree_mesh,      tree.color_map,         tree.density_map,
        &tree.grid_spacing,   tree.collision_mesh);

    tree.origin_tobj_line_number = m_line_number;
    m_def->trees.push_back(tree);
}

void TObjParser::ProcessGrassLine()
{
    TObjGrass grass;
    if (strncmp(m_cur_line, "grass2", 6) == 0)
    {
        sscanf(m_cur_line, "grass2 %d, %f, %f, %f, %f, %f, %f, %f, %f, %d, %f, %f, %d, %s %s %s",
            &grass.range,
            &grass.sway_speed,   &grass.sway_length, &grass.sway_distrib, &grass.density,
            &grass.min_x,        &grass.min_y,       &grass.max_x,        &grass.max_y,
            &grass.fadetech,     &grass.min_h,       &grass.max_h,        &grass.technique,
                grass.material_name,
                grass.color_map_filename,
                grass.density_map_filename);
    }
    else
    {
        // Same as 'grass2', except without 'technique' parameter
        sscanf(m_cur_line, "grass %d, %f, %f, %f, %f, %f, %f, %f, %f, %d, %f, %f, %s %s %s",
            &grass.range,
            &grass.sway_speed,   &grass.sway_length, &grass.sway_distrib, &grass.density,
            &grass.min_x,        &grass.min_y,       &grass.max_x,        &grass.max_y,
            &grass.fadetech,     &grass.min_h,       &grass.max_h,
                grass.material_name,
                grass.color_map_filename,
                grass.density_map_filename);
    }

    grass.technique = Forests::ValidateGrassTech(grass.technique);
    grass.fadetech = Forests::ValidateFadeTech(grass.fadetech);
    grass.origin_tobj_line_number = m_line_number;
    m_def->grass.push_back(grass);
}

void TObjParser::ProcessActorObject(const TObjEntry& object)
{
    TObjVehicle v;
    v.position = object.position;
    v.tobj_rotation = object.rotation;
    v.rotation = this->CalcRotation(object.rotation, m_rot_yxz);
    v.type = object.special;
    v.is_on_surface = m_is_on_surface;
    v.comments = object.comments;
    strcpy(v.name, object.type);

    m_def->vehicles.push_back(v);
}

void TObjParser::ProcessRoadObject(const TObjEntry& object)
{
    // ** Import road objects as procedural road

    if (object.position.distance(m_road2_last_pos) > 20.0f)
    {
        // break the road
        if (m_road2_num_blocks > 0)
        {
            Vector3 pp_pos = m_road2_last_pos + this->CalcRotation(m_road2_last_rot, m_rot_yxz) * Vector3(10.0f, 0.0f, 0.9f);
            this->ImportProceduralPoint(pp_pos, m_road2_last_rot, object.special);
            this->FlushProceduralObject();
        }
        m_road2_num_blocks++;

        // beginning of new
        this->ImportProceduralPoint(object.position, object.rotation, object.special);
    }
    else
    {
        this->ImportProceduralPoint(object.position, object.rotation, object.special);
    }
    m_road2_last_pos=object.position;
    m_road2_last_rot=object.rotation;
}

// --------------------------------
// Helpers

void TObjParser::ImportProceduralPoint(Ogre::Vector3 const& pos, Ogre::Vector3 const& rot, TObjSpecialObject special)
{
    ProceduralPoint pp;
    pp.bheight    = 0.2;
    pp.bwidth     = 1.4;
    pp.pillartype = (int)(special != TObjSpecialObject::ROAD_BRIDGE_NO_PILLARS);
    pp.position   = pos;
    pp.rotation   = CalcRotation(rot, m_rot_yxz);
    pp.type       = (special == TObjSpecialObject::ROAD) ? RoadType::ROAD_FLAT : RoadType::ROAD_AUTOMATIC;
    pp.width      = 8;

    // Attach comments
    pp.comments = m_preceding_line_comments;

    m_cur_procedural_obj->points.push_back(new ProceduralPoint(pp));
    if (m_cur_procedural_obj_start_line == -1)
    {
        m_cur_procedural_obj_start_line = m_line_number;
    }
}

Ogre::Quaternion TObjParser::CalcRotation(Ogre::Vector3 const& rot, bool rot_yxz)
{
    if (rot_yxz)
    {
        return Quaternion(Degree(rot.y), Vector3::UNIT_Y) *  // y global
               Quaternion(Degree(rot.x), Vector3::UNIT_X) *  // x local
               Quaternion(Degree(rot.z), Vector3::UNIT_Z);   // z local
    }
    else
    {
        return Quaternion(Degree(rot.x), Vector3::UNIT_X) *
               Quaternion(Degree(rot.y), Vector3::UNIT_Y) *
               Quaternion(Degree(rot.z), Vector3::UNIT_Z);
    }
}

bool TObjParser::ParseObjectLine(TObjEntry& object)
{
    Str<TObj::STR_LEN> odef("generic");
    Str<TObj::STR_LEN> type("");
    Str<TObj::STR_LEN> instance_name("");
    Ogre::Vector3 pos(Ogre::Vector3::ZERO);
    Ogre::Vector3 rot(Ogre::Vector3::ZERO);
    int r = sscanf(m_cur_line, "%f, %f, %f, %f, %f, %f, %s %s %s",
        &pos.x, &pos.y, &pos.z, &rot.x, &rot.y, &rot.z, odef.GetBuffer(), type.GetBuffer(), instance_name.GetBuffer());
    if (r < 6)
    {
        return false;
    }

    TObjSpecialObject special = TObjSpecialObject::NONE;
         if (odef == "truck"             ) { special = TObjSpecialObject::TRUCK                 ; }
    else if (odef == "load"              ) { special = TObjSpecialObject::LOAD                  ; }
    else if (odef == "machine"           ) { special = TObjSpecialObject::MACHINE               ; }
    else if (odef == "boat"              ) { special = TObjSpecialObject::BOAT                  ; }
    else if (odef == "truck2"            ) { special = TObjSpecialObject::TRUCK2                ; }
    else if (odef == "grid"              ) { special = TObjSpecialObject::GRID                  ; }
    else if (odef == "road"              ) { special = TObjSpecialObject::ROAD                  ; }
    else if (odef == "roadborderleft"    ) { special = TObjSpecialObject::ROAD_BORDER_LEFT      ; }
    else if (odef == "roadborderright"   ) { special = TObjSpecialObject::ROAD_BORDER_RIGHT     ; }
    else if (odef == "roadborderboth"    ) { special = TObjSpecialObject::ROAD_BORDER_BOTH      ; }
    else if (odef == "roadbridgenopillar") { special = TObjSpecialObject::ROAD_BRIDGE_NO_PILLARS; }
    else if (odef == "roadbridge"        ) { special = TObjSpecialObject::ROAD_BRIDGE           ; }

    // Vehicle file names may contain spaces, those are quoted
    if (type.ToCStr()[0] == '"')
    {
        const std::string line = m_cur_line;
        const size_t begin = line.find('"') + 1;
        const size_t end = line.find('"', begin);
        type = line.substr(begin, end == std::string::npos ? end : end - begin);
    }

    // If no instance name given, generate one, so that scripts can use `game.destroyObject(instanceName)` even for pre-placed objects.
    // Don't use spaces because TOBJ parser doesn't support "" yet (game tries to strip the 'auto^' instancenames on save, but someone could export via custom script).
    if (instance_name == "")
    {
        instance_name << "auto^" << m_filename << "(line:" << m_line_number << ")";
    }

    object = TObjEntry(pos, rot, odef.ToCStr(), special, type, instance_name);
    object.rendering_distance = m_default_rendering_distance;
    object.clears_vegetation = m_clears_vegetation;

    // Attach comments
    object.comments = m_preceding_line_comments;

    return true;
}

void TObjParser::FlushProceduralObject()
{
    // finish it and start new object
    m_cur_procedural_obj->name = fmt::format("{} (lines {} - {})", m_filename, m_cur_procedural_obj_start_line, m_line_number);
    m_def->proc_objects.push_back(m_cur_procedural_obj);
    m_cur_procedural_obj = new ProceduralObject();
    m_cur_procedural_obj_start_line = -1;
    m_road2_num_blocks = 0;
}

void WriteTObjDelimiter(Ogre::DataStreamPtr& stream, const std::string& title, size_t count)
{
    if (count > 0)
    {
        std::string line = fmt::format("\n\n//    ~~~~~~~~~~    {} ({})    ~~~~~~~~~~\n\n", title, count);
        stream->write(line.c_str(), line.length());
    }
}

void TObj::WriteToStream(TObjDocumentPtr doc, Ogre::DataStreamPtr stream)
{
    // assert on Debug, play safe on Release
    ROR_ASSERT(doc);
    ROR_ASSERT(stream);
    if (!doc || !stream)
    {
        return;
    }

    // Directives which change how the rest is read
    if (doc->rot_yxz)
    {
        const std::string line = "rot_yxz\n";
        stream->write(line.c_str(), line.length());
    }

    // 'grid'
    WriteTObjDelimiter(stream, "grid", (int)doc->grid_enabled);
    if (doc->grid_enabled)
    {
        std::string line = fmt::format("grid {}, {}, {}\n", doc->grid_position.x, doc->grid_position.y, doc->grid_position.z); // Args were missing (caught by C++20 compile-time format check)
        stream->write(line.c_str(), line.length());
    }

    // 'trees'
    WriteTObjDelimiter(stream, "trees", doc->trees.size());
    for (TObjTree& tree : doc->trees)
    {
        std::string line = fmt::format("trees {:9f}, {:9f}, {:9f}, {:9f}, {:9f}, {:9f}, {:9f}, {} {} {} {:9f} {}\n",
            tree.yaw_from, tree.yaw_to,
            tree.scale_from, tree.scale_to,
            tree.high_density,
            tree.min_distance, tree.max_distance,
            tree.tree_mesh, tree.color_map, tree.density_map,
            tree.grid_spacing, tree.collision_mesh);
        stream->write(line.c_str(), line.length());
    }

    // 'editor_tree'
    WriteTObjDelimiter(stream, "editor trees", doc->tree_instances.size());
    for (TObjTreeInstance const& tree : doc->tree_instances)
    {
        const std::string line = fmt::format("editor_tree {:.3f}, {:.3f}, {:.1f}, {:.3f}, {} {}\n",
            tree.x, tree.z, tree.yaw, tree.scale, tree.mesh, tree.collision_mesh);
        stream->write(line.c_str(), line.length());
    }

    // 'grass2' (incudes 'grass' elements)
    WriteTObjDelimiter(stream, "grass", doc->grass.size());
    for (TObjGrass& grass : doc->grass)
    {
        std::string line = fmt::format("grass2 {}, {:9f}, {:9f}, {:9f}, {:9f}, {:9f}, {:9f}, {:9f}, {:9f}, {}, {:9f}, {:9f}, {}, {} {} {}\n",
            grass.range,
            grass.sway_speed, grass.sway_length, grass.sway_distrib, grass.density,
            grass.min_x, grass.min_y, grass.max_x, grass.max_y,
            (int)grass.fadetech, grass.min_h, grass.max_h, (int)grass.technique,
            grass.material_name,
            grass.color_map_filename,
            grass.density_map_filename);
        stream->write(line.c_str(), line.length());
    }

    // vehicles ('truck', 'truck2', 'boat', 'load', 'machine')
    WriteTObjDelimiter(stream, "vehicles/loads/machines", doc->vehicles.size());
    bool is_on_surface = false;
    for (TObjVehicle& vehicle : doc->vehicles)
    {
        if (vehicle.is_on_surface != is_on_surface)
        {
            is_on_surface = vehicle.is_on_surface;
            const std::string line = fmt::format("set_on_surface {}\n", is_on_surface ? 1 : 0);
            stream->write(line.c_str(), line.length());
        }

        // Handle preceding comments
        if (vehicle.comments != "")
        {
            for (Ogre::String& commenttext : Ogre::StringUtil::split(vehicle.comments, "\n"))
            {
                std::string commentline = fmt::format("// {}\n", commenttext);
                stream->write(commentline.c_str(), commentline.length());
            }
        }

        std::string name = vehicle.name;
        if (name.find(' ') != std::string::npos)
        {
            name = '"' + name + '"';
        }
        std::string line = fmt::format("{:9f}, {:9f}, {:9f}, {:9f}, {:9f}, {:9f}, {} {}\n",
            vehicle.position.x, vehicle.position.y, vehicle.position.z,
            vehicle.tobj_rotation.x, vehicle.tobj_rotation.y, vehicle.tobj_rotation.z,
            TObjSpecialObjectToString(vehicle.type), name);
        stream->write(line.c_str(), line.length());
    }

    // procedural objects
    WriteTObjDelimiter(stream, "roads", doc->proc_objects.size());
    for (ProceduralObjectPtr& procobj : doc->proc_objects)
    {
        std::string bline = "begin_procedural_roads\n";
        stream->write(bline.c_str(), bline.length());

        std::string sline = fmt::format("    smoothing_num_splits {}\n", procobj->smoothing_num_splits);
        stream->write(sline.c_str(), sline.length());

        std::string cline = fmt::format("    collision_enabled {}\n", procobj->collision_enabled);
        stream->write(cline.c_str(), cline.length());

        if (procobj->level_crossings)
        {
            const std::string line = "    level_crossings true\n";
            stream->write(line.c_str(), line.length());
        }
        if (procobj->ramp_slope > 0.f)
        {
            const std::string line = fmt::format("    ramps {:.3f} {:.3f} {:.3f} {:.3f} {:.3f}\n", procobj->ramp_slope,
                procobj->ramps[0].length, procobj->ramps[0].height, procobj->ramps[1].length, procobj->ramps[1].height);
            stream->write(line.c_str(), line.length());
        }
        if (procobj->lane_transition != ProceduralObject::DEFAULT_LANE_TRANSITION)
        {
            const std::string line = fmt::format("    lane_transition {:.1f}\n", procobj->lane_transition);
            stream->write(line.c_str(), line.length());
        }
        if (procobj->fork_markings != FORK_ALL_MARKINGS)
        {
            const std::string line = fmt::format("    fork_markings {}\n", procobj->fork_markings);
            stream->write(line.c_str(), line.length());
        }
        if (!procobj->custom_material.empty())
        {
            const std::string line = fmt::format("    custom_material {}\n", procobj->custom_material);
            stream->write(line.c_str(), line.length());
        }
        if (!procobj->custom_groundmodel.empty())
        {
            const std::string line = fmt::format("    custom_groundmodel {}\n", procobj->custom_groundmodel);
            stream->write(line.c_str(), line.length());
        }

        for (ProceduralPointPtr& point : procobj->points)
        {
            std::string type_str;
            switch (point->type)
            {
            case RoadType::ROAD_AUTOMATIC: type_str = "auto"; break;
            case RoadType::ROAD_FLAT: type_str = "flat"; break;
            case RoadType::ROAD_LEFT: type_str = "left"; break;
            case RoadType::ROAD_RIGHT: type_str = "right"; break;
            case RoadType::ROAD_BOTH: type_str = "both"; break;
            case RoadType::ROAD_BRIDGE: type_str = (point->pillartype == 1) ? "bridge" : "bridge_no_pillars"; break;
            case RoadType::ROAD_MONORAIL: type_str = (point->pillartype == 2) ? "monorail" : "monorail2"; break;
            case RoadType::ROAD_RAIL:
            case RoadType::ROAD_RAIL_BRIDGE: type_str = point->has_transitions ? "rail_transitions" : "rail"; break;
            }
            if (point->curve_radius > 0.f || point->joined_half_width > 0.f || point->bridge_height > 0.f)
            {
                type_str += fmt::format(" {:.2f}", point->curve_radius);
            }
            if (point->joined_half_width > 0.f || point->bridge_height > 0.f)
            {
                type_str += fmt::format(" {:.2f}", point->joined_half_width);
            }
            if (point->bridge_height > 0.f)
            {
                type_str += fmt::format(" {:.2f} {}", point->bridge_height, point->pillartype > 0 ? 1 : 0);
                for (std::pair<float, float> const& bridge : point->bridges) { type_str += fmt::format(" {:.5f} {:.5f}", bridge.first, bridge.second); }
            }
            if (point->lanes == 4) { type_str += " lanes 4"; }

            // Handle preceding comments
            if (point->comments != "")
            {
                for (Ogre::String& commenttext : Ogre::StringUtil::split(point->comments, "\n"))
                {
                    std::string commentline = fmt::format("// {}\n", commenttext);
                    stream->write(commentline.c_str(), commentline.length());
                }
            }

            Ogre::Matrix3 point_rot_matrix;
            point->rotation.ToRotationMatrix(point_rot_matrix);
            Ogre::Radian yaw, pitch, roll;
            point_rot_matrix.ToEulerAnglesYXZ(yaw, pitch, roll);

            std::string line = fmt::format(
                "\t{:13f}, {:13f}, {:13f}, 0, {:13f}, 0, {:13f}, {:13f}, {:13f}, {}\n",
                point->position.x, point->position.y, point->position.z,
                yaw.valueDegrees(),
                point->width, point->bwidth, point->bheight, type_str);
            stream->write(line.c_str(), line.length());
        }

        std::string eline = "end_procedural_roads\n";
        stream->write(eline.c_str(), eline.length());
    }

    // static objects
    WriteTObjDelimiter(stream, "static objects", doc->objects.size());
    float rendering_distance = 0.f;
    bool clears_vegetation = false;
    for (TObjEntry& entry : doc->objects)
    {
        if (entry.clears_vegetation != clears_vegetation)
        {
            clears_vegetation = entry.clears_vegetation;
            const std::string line = fmt::format("set_clears_vegetation {}\n", clears_vegetation ? 1 : 0);
            stream->write(line.c_str(), line.length());
        }
        if (entry.rendering_distance != rendering_distance)
        {
            rendering_distance = entry.rendering_distance;
            const std::string line = fmt::format("set_default_rendering_distance {}\n", rendering_distance);
            stream->write(line.c_str(), line.length());
        }

        // Handle preceding comments
        if (entry.comments != "")
        {
            for (Ogre::String& commenttext : Ogre::StringUtil::split(entry.comments, "\n"))
            {
                std::string commentline = fmt::format("// {}\n", commenttext);
                stream->write(commentline.c_str(), commentline.length());
            }
        }

        // Don't save autogenerated instance names
        std::string valid_instance_name;
        if (strncmp(entry.instance_name, "auto^", 5) != 0)
        {
            valid_instance_name = entry.instance_name;
        }

        std::string line = fmt::format("{:8.3f}, {:8.3f}, {:8.3f}, {:9f}, {:9f}, {:9f}, {} {} {}\n",
            entry.position.x, entry.position.y, entry.position.z,
            entry.rotation.x, entry.rotation.y, entry.rotation.z,
            entry.odef_name, entry.type, valid_instance_name);
        stream->write(line.c_str(), line.length());
    }
}

