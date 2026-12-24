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

#include "VehicleGround.h"

#include "Actor.h"
#include "Application.h"
#include "ApproxMath.h"
#include "Collisions.h"
#include "GameContext.h"
#include "GroundDeformation.h"
#include "SkyXManager.h"
#include "SnowTracks.h"
#include "Terrain.h"

#include <algorithm>
#include <cmath>
#include <limits>

using namespace RoR;

static const float LOAD_SMOOTHING = 10.f; //!< Per second. Bodies tremble, the ground would give way for each peak

static bool IsPartOfWheel(node_t const& node)
{
    return node.nd_tyre_node || node.nd_rim_node;
}

/// Many vehicles have collision triangles for a part of them only, or upright ones like those of a blade: the beams do the rest
static bool IsBeamOfBody(Actor const& actor, beam_t const& beam)
{
    const float MAX_LENGTH = 1.5f; // Meters. The long ones often just stiffen the vehicle, they count if there is nothing else
    return !beam.bm_disabled && !beam.bm_inter_actor && beam.p1 != nullptr && beam.p2 != nullptr
        && !IsPartOfWheel(*beam.p1) && !IsPartOfWheel(*beam.p2) && (actor.ar_num_cabs == 0 || beam.L <= MAX_LENGTH);
}

void VehicleGround::AddContact(NodeNum_t node, float load, Ogre::Vector3 const& velocity)
{
    if (node >= m_contacts.size() || !(load > 0.f))
        return;

    m_contacts[node].impulse += load * PHYSICS_DT;
    m_contacts[node].slip += Ogre::Vector2(velocity.x, velocity.z) * (load * PHYSICS_DT);
}

void VehicleGround::Update(Actor& actor, bool is_under_roof)
{
    m_is_under_roof = is_under_roof;
    const float dt = m_num_steps * PHYSICS_DT; // Of the last run of the physics
    m_num_steps = 0;

    TerrainPtr const& terrain = App::GetGameContext()->GetTerrain();
    if (terrain == nullptr || !terrain->IsGroundSoft())
    {
        m_contacts.clear(); // Nothing is collected
        m_wheels.clear();
        return;
    }
    if (m_contacts.size() != static_cast<size_t>(actor.ar_num_nodes)) // The first time
    {
        m_contacts.assign(actor.ar_num_nodes, NodeContact());
        return;
    }
    if (dt <= 0.f)
        return;

    this->PressWheels(actor, *terrain.GetRef(), dt);
    this->MeasureContacts(actor, dt);
    this->PressNodes(actor, *terrain.GetRef(), dt);
    this->PressBody(actor, *terrain.GetRef(), dt);
    for (NodeContact& contact : m_contacts)
    {
        contact.impulse = 0.f;
        contact.slip = Ogre::Vector2::ZERO;
    }
}

void VehicleGround::PressWheels(Actor& actor, Terrain& terrain, float dt)
{
    const float MAX_GAP = 0.15f;           // Seconds. The few nodes of a rolling wheel don't touch the ground all the time
    const float MAX_STEP = 6.f;            // Meters, more is a reset
    const float FRESH_RESISTANCE = 1.f;    // Per meter which has to be pressed down: 5 cm of sand take 5 % of the weight
    const float TRACK_RESISTANCE = 0.35f;  // In a track which is there already
    const float MAX_RESISTANCE = 0.3f;
    const float MIN_SLIP = 0.3f;           // Meters per second

    GroundDeformation& ground = *terrain.GetGroundDeformation();
    m_wheels.resize(actor.ar_num_wheels);
    for (int i = 0; i < actor.ar_num_wheels; i++)
    {
        wheel_t const& wheel = actor.ar_wheels[i];
        Wheel& last = m_wheels[i];
        last.age += dt;
        if (wheel.wh_axis_node_0 == nullptr || wheel.wh_axis_node_1 == nullptr)
            continue;

        NodeContact sum;
        float lowest = std::numeric_limits<float>::max();
        for (int j = 0; j < wheel.wh_num_nodes; j++)
        {
            NodeContact const& contact = m_contacts[wheel.wh_nodes[j]->pos];
            sum.impulse += contact.impulse;
            sum.slip += contact.slip;
            lowest = std::min(lowest, wheel.wh_nodes[j]->AbsPosition.y);
        }
        last.load += (sum.impulse / dt - last.load) * std::min(1.f, LOAD_SMOOTHING * dt);
        const Ogre::Vector3 axle = wheel.wh_axis_node_1->AbsPosition - wheel.wh_axis_node_0->AbsPosition;
        const Ogre::Vector3 position = (wheel.wh_axis_node_0->AbsPosition + wheel.wh_axis_node_1->AbsPosition) * 0.5f;
        if (sum.impulse <= 0.f || !IsFiniteVector(position) || !IsFiniteVector(axle) || !IsFiniteFloat(last.load))
        {
            last.resistance = 0.f;
            continue;
        }

        const bool is_rolling = last.age < MAX_GAP && last.position.squaredDistance(position) < MAX_STEP * MAX_STEP;
        GroundDeformation::Roller roller;
        roller.from = is_rolling ? last.position : position;
        roller.to = position;
        roller.axis = Ogre::Vector3(axle.x, 0.f, axle.z);
        roller.width = std::max(axle.length(), 0.1f);
        roller.radius = std::max(wheel.wh_radius, 0.1f);
        roller.load = last.load;
        // The nodes of a rolling wheel don't stand still either, but together they do
        roller.friction_energy = std::max(0.f, sum.slip.length() - MIN_SLIP * sum.impulse);
        last.position = position;
        last.age = 0.f;

        ground_model_t const* model = nullptr;
        const SoilProperties soil = terrain.GetSoilAt(position, m_is_under_roof, model);
        if (soil.IsHard())
        {
            last.resistance = 0.f;
            continue;
        }

        // Nothing comes up below roads and what else lies on the ground
        const float ground_height = terrain.getHeightAt(position.x, position.z);
        const Ogre::Vector3 beside = roller.axis.normalisedCopy() * (0.5f * roller.width + 0.2f);
        auto is_free = [&terrain](Ogre::Vector3 const& place)
        {
            const float height = terrain.getHeightAt(place.x, place.z);
            return terrain.GetCollisions()->getSurfaceHeightBelow(place.x, place.z, height + 0.5f) < height + 0.01f;
        };
        roller.has_free_left = is_free(position - beside);
        roller.has_free_right = is_free(position + beside);

        if (model != nullptr && model->solid_ground_level != 0.f)
        {
            ground.Displace(roller, ground_height - lowest, soil); // It has a resistance of its own
            last.resistance = 0.f;
            continue;
        }
        ground.Roll(roller, soil, dt);

        Ogre::Vector3 way = (wheel.wh_axis_node_0->Velocity + wheel.wh_axis_node_1->Velocity) * 0.5f;
        way.y = 0.f;
        if (way.normalise() > 0.3f) // When it stands, what was before counts
        {
            const float depth = ground.GetDepth(position.x, position.z);
            const Ogre::Vector3 ahead = position + way * (0.3f + std::sqrt(5.f * roller.radius * depth));
            const float fresh = std::max(0.f, depth - ground.GetDepth(ahead.x, ahead.z));
            const float resistance = std::min(FRESH_RESISTANCE * fresh + TRACK_RESISTANCE * depth, MAX_RESISTANCE);
            last.resistance += (resistance - last.resistance) * std::min(1.f, 8.f * dt);
        }
    }
}

void VehicleGround::MeasureContacts(Actor& actor, float dt)
{
    for (NodeContact& contact : m_contacts)
    {
        contact.load += (contact.impulse / dt - contact.load) * std::min(1.f, LOAD_SMOOTHING * dt);
        contact.length = 0.f;
    }

    // What is next to a node of a blade lies across the way, but the one of a roof or a crawler track along it
    auto measure = [this](node_t const& node1, node_t const& node2)
    {
        const float MIN_LOAD = 10.f; // N
        NodeContact& contact1 = m_contacts[node1.pos];
        NodeContact& contact2 = m_contacts[node2.pos];
        if (!(contact1.load > MIN_LOAD && contact2.load > MIN_LOAD))
            return;

        const Ogre::Vector2 between(node2.AbsPosition.x - node1.AbsPosition.x, node2.AbsPosition.z - node1.AbsPosition.z);
        auto get_length = [&between](node_t const& node)
        {
            const Ogre::Vector2 way(node.Velocity.x, node.Velocity.z);
            return std::abs(way.dotProduct(between)) / std::max(way.length(), 0.01f);
        };
        contact1.length = std::max(contact1.length, get_length(node1));
        contact2.length = std::max(contact2.length, get_length(node2));
    };
    for (int i = 0; i < actor.ar_num_cabs; i++)
    {
        node_t const* nodes[3];
        for (int j = 0; j < 3; j++) { nodes[j] = &actor.ar_nodes[actor.ar_cabs[i * 3 + j]]; }
        measure(*nodes[0], *nodes[1]);
        measure(*nodes[1], *nodes[2]);
        measure(*nodes[2], *nodes[0]);
    }
    for (int i = 0; i < actor.ar_num_beams; i++)
    {
        if (IsBeamOfBody(actor, actor.ar_beams[i])) { measure(*actor.ar_beams[i].p1, *actor.ar_beams[i].p2); }
    }
}

void VehicleGround::PressNodes(Actor& actor, Terrain& terrain, float dt)
{
    const float SIZE = 0.3f; // Meters, which one node stands for
    const float EDGE = 0.08f; // Meters, a blade isn't thicker
    const float MIN_SLIP = 0.5f; // Meters per second

    const bool is_going_back = actor.getVelocity().dotProduct(actor.getDirection()) < -0.1f; // A blade only levels then

    for (NodeNum_t i = 0; i < actor.ar_num_nodes; i++)
    {
        node_t const& node = actor.ar_nodes[i];
        if (m_contacts[i].impulse <= 0.f || !IsFiniteFloat(m_contacts[i].load) || IsPartOfWheel(node) || !IsFiniteVector(node.AbsPosition) || !IsFiniteVector(node.Velocity))
            continue;

        ground_model_t const* model = nullptr;
        const SoilProperties soil = terrain.GetSoilAt(node.AbsPosition, m_is_under_roof, model);
        if (!soil.IsHard())
        {
            const Ogre::Vector3 way = Ogre::Vector3(node.Velocity.x, 0.f, node.Velocity.z) * std::min(dt, 0.05f);
            terrain.GetGroundDeformation()->Press(node.AbsPosition - way, node.AbsPosition, SIZE, m_contacts[i].load,
                std::max(0.f, m_contacts[i].slip.length() - MIN_SLIP * m_contacts[i].impulse), soil, dt);

            GroundDeformation::Cutter cutter;
            cutter.position = node.AbsPosition;
            cutter.velocity = node.Velocity;
            cutter.width = SIZE;
            cutter.length = is_going_back ? SIZE : Ogre::Math::Clamp(m_contacts[i].length, EDGE, SIZE);
            cutter.depth = terrain.getHeightAt(node.AbsPosition.x, node.AbsPosition.z) - node.AbsPosition.y;
            cutter.load = m_contacts[i].load;
            terrain.GetGroundDeformation()->Cut(cutter, soil, dt);
        }
    }
}

void VehicleGround::PressBody(Actor& actor, Terrain& terrain, float dt)
{
    // Between the nodes
    const float BEAM_WIDTH = 0.2f;
    const float MAX_GAP = 0.02f; // Above the ground of the map

    m_node_heights.assign(actor.ar_num_nodes, std::numeric_limits<float>::max());
    auto get_height = [this, &actor, &terrain](int i)
    {
        node_t const& node = actor.ar_nodes[i];
        if (m_node_heights[i] == std::numeric_limits<float>::max() && !node.nd_no_ground_contact && IsFiniteVector(node.AbsPosition))
        {
            m_node_heights[i] = node.AbsPosition.y - terrain.getHeightAt(node.AbsPosition.x, node.AbsPosition.z);
        }
        return m_node_heights[i];
    };
    auto get_speed = [](Ogre::Vector3 const& velocity)
    {
        return IsFiniteVector(velocity) ? Ogre::Vector2(velocity.x, velocity.z).length() : 0.f;
    };

    for (int i = 0; i < actor.ar_num_cabs; i++)
    {
        Ogre::Vector3 corners[3];
        float heights[3];
        Ogre::Vector3 velocity = Ogre::Vector3::ZERO;
        bool has_contact = false;
        bool is_solid = true;
        for (int j = 0; j < 3; j++)
        {
            const int node = actor.ar_cabs[i * 3 + j];
            corners[j] = actor.ar_nodes[node].AbsPosition;
            velocity += actor.ar_nodes[node].Velocity;
            heights[j] = get_height(node);
            has_contact = has_contact || m_contacts[node].impulse > 0.f;
            is_solid = is_solid && heights[j] != std::numeric_limits<float>::max();
        }
        if (is_solid)
        {
            this->PressTriangle(terrain, corners, heights, get_speed(velocity / 3.f), has_contact, dt);
        }
    }

    for (int i = 0; i < actor.ar_num_beams; i++)
    {
        beam_t const& beam = actor.ar_beams[i];
        if (!IsBeamOfBody(actor, beam) || (m_contacts[beam.p1->pos].impulse <= 0.f && m_contacts[beam.p2->pos].impulse <= 0.f))
        {
            continue;
        }
        const float height1 = get_height(beam.p1->pos);
        const float height2 = get_height(beam.p2->pos);
        if (!(std::max(height1, height2) < MAX_GAP))
            continue;

        const Ogre::Vector3 way = beam.p2->AbsPosition - beam.p1->AbsPosition;
        const Ogre::Vector3 side = Ogre::Vector3(-way.z, 0.f, way.x).normalisedCopy() * (0.5f * BEAM_WIDTH);
        const Ogre::Vector3 corners1[3] = { beam.p1->AbsPosition - side, beam.p2->AbsPosition - side, beam.p2->AbsPosition + side };
        const Ogre::Vector3 corners2[3] = { beam.p1->AbsPosition - side, beam.p2->AbsPosition + side, beam.p1->AbsPosition + side };
        const float speed = get_speed((beam.p1->Velocity + beam.p2->Velocity) * 0.5f);
        const float heights1[3] = { height1, height2, height2 };
        const float heights2[3] = { height1, height2, height1 };
        this->PressTriangle(terrain, corners1, heights1, speed, true, dt);
        this->PressTriangle(terrain, corners2, heights2, speed, true, dt);
    }
}

void VehicleGround::PressTriangle(Terrain& terrain, Ogre::Vector3 const corners[3], float const heights[3], float speed, bool has_contact, float dt)
{
    const float lowest = std::min({ heights[0], heights[1], heights[2] });

    // Snow lies above the ground, the vehicle doesn't have to touch that
    SkyXManager* sky = terrain.getSkyXManager();
    if (sky != nullptr && !m_is_under_roof && lowest < sky->GetSnowHeight())
    {
        sky->GetSnowTracks().Imprint(corners, heights, sky->GetSnowHeight());
    }

    if (has_contact && lowest < 0.f)
    {
        ground_model_t const* model = nullptr;
        const SoilProperties soil = terrain.GetSoilAt((corners[0] + corners[1] + corners[2]) / 3.f, m_is_under_roof, model);
        terrain.GetGroundDeformation()->Imprint(corners, heights, speed, soil, dt);
    }
}
