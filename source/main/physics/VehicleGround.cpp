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

static const float MAX_SLOPE = 0.35f;     //!< One side of a blade may be higher
static const float MAX_TURN = 0.5f;       //!< Of a blade: this part of its length may lie along the way
static const float LOAD_SMOOTHING = 10.f; //!< Per second, for wheels
static const float BODY_SMOOTHING = 4.f;  //!< Per second. Bodies tremble, the ground would give way for each peak

static const float MIN_CUT_SPEED = 0.1f; //!< Meters per second
static const float EDGE_LENGTH = 0.25f;  //!< Meters. What lies on the ground on less of its way can be a blade
static const float MIN_LOAD = 10.f;      //!< N, nodes with less don't touch the ground

static bool IsPartOfWheel(node_t const& node)
{
    return node.nd_tyre_node || node.nd_rim_node;
}

/// Many vehicles have collision triangles for a part of them only, or upright ones like those of a blade: the beams do the rest
static bool IsBeamOfBody(beam_t const& beam, float max_length)
{
    return !beam.bm_disabled && !beam.bm_inter_actor && beam.p1 != nullptr && beam.p2 != nullptr
        && !IsPartOfWheel(*beam.p1) && !IsPartOfWheel(*beam.p2) && beam.L <= max_length;
}

/// The long ones often just stiffen the vehicle, they count if there is nothing else
static float GetMaxBeamLength(Actor const& actor)
{
    return (actor.ar_num_cabs > 0) ? 1.5f : std::numeric_limits<float>::max();
}

/// Level (X, Z)
static Ogre::Vector2 GetForward(Actor& actor)
{
    const Ogre::Vector3 direction = actor.getDirection();
    return IsFiniteVector(direction) ? Ogre::Vector2(direction.x, direction.z).normalisedCopy() : Ogre::Vector2::ZERO;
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
        m_blades.clear();
        m_wheels.clear();
        return;
    }
    if (m_contacts.size() != static_cast<size_t>(actor.ar_num_nodes)) // The first time
    {
        m_contacts.assign(actor.ar_num_nodes, NodeContact());
        for (int i = 0; i < actor.ar_num_nodes; i++) { m_contacts[i].position = actor.ar_nodes[i].AbsPosition; }
        return;
    }
    if (dt <= 0.f)
        return;

    this->PressWheels(actor, *terrain.GetRef(), dt);
    this->MeasureContacts(actor, dt);
    this->PushEarth(actor, *terrain.GetRef(), dt);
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
        const float ground_height = terrain.getHeightAt(position.x, position.z);
        GroundDeformation::Roller roller;
        roller.from = is_rolling ? last.position : position;
        roller.to = position;
        roller.axis = Ogre::Vector3(axle.x, 0.f, axle.z);
        roller.width = std::max(axle.length(), 0.1f);
        roller.radius = std::max(wheel.wh_radius, 0.1f);
        roller.load = last.load;
        roller.depth = ground_height - lowest;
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
            ground.Displace(roller, roller.depth, soil); // It has a resistance of its own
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
    const float MAX_SPEED = 100.f; // Meters per second, more is a reset
    for (NodeNum_t i = 0; i < actor.ar_num_nodes; i++)
    {
        NodeContact& contact = m_contacts[i];
        Ogre::Vector3 velocity = (actor.ar_nodes[i].AbsPosition - contact.position) / dt;
        velocity.y = 0.f;
        contact.position = actor.ar_nodes[i].AbsPosition;
        const bool is_valid = velocity.squaredLength() < MAX_SPEED * MAX_SPEED; // Not if NaN
        contact.velocity = is_valid ? contact.velocity + (velocity - contact.velocity) * std::min(1.f, BODY_SMOOTHING * dt) : Ogre::Vector3::ZERO;
        contact.load += (contact.impulse / dt - contact.load) * std::min(1.f, BODY_SMOOTHING * dt);
        contact.length = 0.f;
        contact.carried_length = 0.f;
        contact.blade = -1;
    }

    // What is next to a node of a blade lies across the vehicle, also if the blade is turned a bit. That of a roof or a crawler track lies along it
    const Ogre::Vector2 forward = GetForward(actor);
    auto measure = [this, &forward](node_t const& node1, node_t const& node2)
    {
        // Not only what touches the ground right now, but also what is about as low
        const Ogre::Vector2 between(node2.AbsPosition.x - node1.AbsPosition.x, node2.AbsPosition.z - node1.AbsPosition.z);
        const float distance = between.length();
        const bool is_level = std::abs(node2.AbsPosition.y - node1.AbsPosition.y) < MAX_SLOPE * distance;
        const bool is_down = m_contacts[node1.pos].load > MIN_LOAD && m_contacts[node2.pos].load > MIN_LOAD;
        if (!is_level && !is_down)
            return;

        for (NodeNum_t node : { node1.pos, node2.pos })
        {
            const float length = std::abs(forward.dotProduct(between));
            m_contacts[node].length = std::max(m_contacts[node].length, (length > MAX_TURN * distance) ? length : 0.f);
            if (is_down) { m_contacts[node].carried_length = std::max(m_contacts[node].carried_length, distance); }
        }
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
        if (IsBeamOfBody(actor.ar_beams[i], GetMaxBeamLength(actor))) { measure(*actor.ar_beams[i].p1, *actor.ar_beams[i].p2); }
    }
}

void VehicleGround::PushEarth(Actor& actor, Terrain& terrain, float dt)
{
    const float MIN_WIDTH = 0.8f;       // Meters, more than crawler tracks
    const float SAME_PLACE = 0.15f;     // Meters
    const float RESISTANCE_SMOOTHING = 5.f; // Per second

    const std::vector<Blade> last_blades = std::move(m_blades);
    m_blades.clear();
    if (actor.getVelocity().dotProduct(actor.getDirection()) < -0.1f) // Then it only levels
    {
        m_blade_resistance = 0.f;
        return;
    }

    // Find them
    const Ogre::Vector2 forward = GetForward(actor);
    auto is_edge = [this](node_t const& node) { return m_contacts[node.pos].load > MIN_LOAD && m_contacts[node.pos].length < EDGE_LENGTH && !IsPartOfWheel(node); };
    auto connect = [&](node_t const& node1, node_t const& node2)
    {
        // At least one touches the ground, the other one isn't much higher
        node_t const& lower = is_edge(node1) ? node1 : node2;
        node_t const& other = is_edge(node1) ? node2 : node1;
        if (!is_edge(lower) || IsPartOfWheel(other) || (m_contacts[other.pos].load > MIN_LOAD && !is_edge(other)))
            return;
        const Ogre::Vector2 between(other.AbsPosition.x - lower.AbsPosition.x, other.AbsPosition.z - lower.AbsPosition.z);
        const float distance = between.length();
        if (!(distance > SAME_PLACE && m_contacts[lower.pos].velocity.length() > MIN_CUT_SPEED && std::abs(forward.dotProduct(between)) < MAX_TURN * distance
            && std::abs(other.AbsPosition.y - lower.AbsPosition.y) < MAX_SLOPE * distance))
        {
            return;
        }

        int& blade1 = m_contacts[lower.pos].blade;
        int& blade2 = m_contacts[other.pos].blade;
        if (blade1 < 0 && blade2 < 0)
        {
            m_blades.emplace_back();
            blade1 = static_cast<int>(m_blades.size()) - 1;
            m_blades.back().nodes.push_back(lower.pos);
        }
        if (blade1 < 0 || blade2 < 0)
        {
            const int blade = std::max(blade1, blade2);
            m_blades[blade].nodes.push_back((blade1 < 0) ? lower.pos : other.pos);
            blade1 = blade2 = blade;
        }
        else if (blade1 != blade2)
        {
            const int from = blade2;
            const int to = blade1;
            for (NodeNum_t node : m_blades[from].nodes)
            {
                m_contacts[node].blade = to;
                m_blades[to].nodes.push_back(node);
            }
            m_blades[from].nodes.clear();
        }
    };
    for (int i = 0; i < actor.ar_num_cabs; i++)
    {
        for (int j = 0; j < 3; j++) { connect(actor.ar_nodes[actor.ar_cabs[i * 3 + j]], actor.ar_nodes[actor.ar_cabs[i * 3 + (j + 1) % 3]]); }
    }
    for (int i = 0; i < actor.ar_num_beams; i++)
    {
        if (IsBeamOfBody(actor.ar_beams[i], std::numeric_limits<float>::max())) { connect(*actor.ar_beams[i].p1, *actor.ar_beams[i].p2); }
    }

    // Move them on
    float resistance = 0.f;
    for (Blade& blade : m_blades)
    {
        Ogre::Vector3 velocity = Ogre::Vector3::ZERO;
        for (NodeNum_t node : blade.nodes) { velocity += m_contacts[node].velocity / static_cast<float>(blade.nodes.size()); }
        blade.speed = velocity.length();
        blade.direction = velocity.normalisedCopy();

        // From one side to the other. What doesn't touch the ground only counts at the sides
        const Ogre::Vector3 across(-blade.direction.z, 0.f, blade.direction.x);
        auto get_side = [&actor, &across](NodeNum_t node) { return actor.ar_nodes[node].AbsPosition.dotProduct(across); };
        auto get_front = [&actor, &blade](NodeNum_t node) { return actor.ar_nodes[node].AbsPosition.dotProduct(blade.direction); };
        float left = std::numeric_limits<float>::max();
        float right = std::numeric_limits<float>::lowest();
        for (NodeNum_t node : blade.nodes)
        {
            if (m_contacts[node].load > MIN_LOAD)
            {
                left = std::min(left, get_side(node));
                right = std::max(right, get_side(node));
            }
        }
        std::vector<NodeNum_t> sorted;
        for (NodeNum_t node : blade.nodes)
        {
            if (m_contacts[node].load > MIN_LOAD || get_side(node) < left - SAME_PLACE || get_side(node) > right + SAME_PLACE) { sorted.push_back(node); }
        }
        std::sort(sorted.begin(), sorted.end(), [&get_side](NodeNum_t a, NodeNum_t b) { return get_side(a) < get_side(b); });

        // The earth is in front of the foremost ones, others are behind the line between them
        std::vector<NodeNum_t> nodes;
        for (NodeNum_t node : sorted)
        {
            while (nodes.size() >= 2)
            {
                const NodeNum_t first = nodes[nodes.size() - 2];
                const NodeNum_t middle = nodes.back();
                const float part = (get_side(middle) - get_side(first)) / std::max(get_side(node) - get_side(first), 0.001f);
                if (get_front(middle) > get_front(first) + (get_front(node) - get_front(first)) * part - 0.02f)
                    break;
                nodes.pop_back();
            }
            if (!nodes.empty() && get_side(node) - get_side(nodes.back()) < SAME_PLACE)
            {
                if (get_front(node) > get_front(nodes.back())) { nodes.back() = node; }
            }
            else
            {
                nodes.push_back(node);
            }
        }
        const float width = nodes.empty() ? 0.f
            : get_side(nodes.back()) - get_side(nodes.front());
        if (!IsFiniteVector(velocity) || !(width > MIN_WIDTH))
        {
            for (NodeNum_t node : blade.nodes) { m_contacts[node].blade = -1; }
            blade.nodes.clear();
            continue;
        }

        // The earth goes where the blade shows to
        const Ogre::Vector3 line = actor.ar_nodes[nodes.back()].AbsPosition - actor.ar_nodes[nodes.front()].AbsPosition;
        blade.direction = Ogre::Vector3(line.z, 0.f, -line.x).normalisedCopy();
        if (blade.direction.dotProduct(velocity) < 0.f) { blade.direction = -blade.direction; }
        blade.speed = velocity.dotProduct(blade.direction);

        GroundDeformation::Blade edge;
        edge.direction = Ogre::Vector2(blade.direction.x, blade.direction.z);
        edge.speed = blade.speed;
        Ogre::Vector3 middle = Ogre::Vector3::ZERO;
        for (NodeNum_t node : nodes)
        {
            const Ogre::Vector3 position = actor.ar_nodes[node].AbsPosition;
            middle += position / static_cast<float>(nodes.size());
            GroundDeformation::Blade::Point point;
            point.position = Ogre::Vector2(position.x, position.z);
            point.depth = terrain.getHeightAt(position.x, position.z) - position.y;
            point.load = (m_contacts[node].load > MIN_LOAD) ? m_contacts[node].load : 0.f;
            edge.points.push_back(point);
        }
        ground_model_t const* model = nullptr;
        const SoilProperties soil = terrain.GetSoilAt(middle, m_is_under_roof, model);
        blade.nodes = nodes;
        if (!soil.IsHard() || terrain.GetGroundDeformation()->IsTouched(middle.x, middle.z))
        {
            blade.resistance = terrain.GetGroundDeformation()->Push(edge, soil, dt);
            resistance += blade.resistance;
        }
    }
    m_blades.erase(std::remove_if(m_blades.begin(), m_blades.end(), [](Blade const& blade) { return blade.resistance <= 0.f; }), m_blades.end());

    if (resistance > 0.f)
    {
        m_blade_resistance += (resistance - m_blade_resistance) * std::min(1.f, RESISTANCE_SMOOTHING * dt);
        for (Blade& blade : m_blades) { blade.resistance *= m_blade_resistance / resistance; }
    }
    else
    {
        // If it's too slow to move anything, the earth is still there
        for (Blade const& blade : last_blades)
        {
            const bool is_down = std::any_of(blade.nodes.begin(), blade.nodes.end(), [this](NodeNum_t node) { return m_contacts[node].load > MIN_LOAD; });
            if (is_down && blade.speed < 2.f * MIN_CUT_SPEED)
            {
                for (NodeNum_t node : blade.nodes) { m_contacts[node].blade = static_cast<int>(m_blades.size()); }
                m_blades.push_back(blade);
            }
        }
        if (m_blades.empty()) { m_blade_resistance = 0.f; }
    }
}

void VehicleGround::AddBladeForces(Actor& actor)
{
    const float FULL_SPEED = 0.15f;     // Meters per second. Below, it fades out until the vehicle stands
    const float SMOOTHING = 100.f;      // Per second

    if (m_blades.empty())
        return;

    // By the speed of the whole vehicle: the blade alone is light, it would tremble
    Ogre::Vector3 velocity = Ogre::Vector3::ZERO;
    for (int i = 0; i < actor.ar_num_nodes; i++) { velocity += actor.ar_nodes[i].Velocity; }
    const float speed = velocity.dotProduct(m_blades[0].direction) / actor.ar_num_nodes;
    m_blade_speed += (speed - m_blade_speed) * SMOOTHING * PHYSICS_DT;
    const float part = Ogre::Math::Clamp(m_blade_speed / FULL_SPEED, 0.f, 1.f);
    for (Blade const& blade : m_blades)
    {
        const Ogre::Vector3 force = blade.direction * (blade.resistance * part / blade.nodes.size());
        for (NodeNum_t node : blade.nodes) { actor.ar_nodes[node].Forces -= force; }
    }
}

void VehicleGround::PressNodes(Actor& actor, Terrain& terrain, float dt)
{
    const float SIZE = 0.3f; // Meters, which one node stands for
    const float MAX_LENGTH = 1.5f; // Meters. What is between nodes which touch the ground carries the vehicle, too
    const float MIN_SLIP = 0.5f; // Meters per second
    const float DIGGING = 0.25f; // Compared to wheels, bodies and crawler tracks are long and smooth

    for (NodeNum_t i = 0; i < actor.ar_num_nodes; i++)
    {
        node_t const& node = actor.ar_nodes[i];
        if (m_contacts[i].blade >= 0 || m_contacts[i].impulse <= 0.f || !IsFiniteFloat(m_contacts[i].load) || IsPartOfWheel(node) || !IsFiniteVector(node.AbsPosition) || !IsFiniteVector(node.Velocity))
            continue;

        ground_model_t const* model = nullptr;
        const SoilProperties soil = terrain.GetSoilAt(node.AbsPosition, m_is_under_roof, model);
        if (!soil.IsHard())
        {
            const Ogre::Vector3 way = Ogre::Vector3(node.Velocity.x, 0.f, node.Velocity.z) * std::min(dt, 0.05f);
            const float depth = terrain.getHeightAt(node.AbsPosition.x, node.AbsPosition.z) - node.AbsPosition.y;
            const float pressure = m_contacts[i].load / (SIZE * Ogre::Math::Clamp(m_contacts[i].carried_length, SIZE, MAX_LENGTH));
            terrain.GetGroundDeformation()->Press(node.AbsPosition - way, node.AbsPosition, SIZE, depth, pressure,
                DIGGING * std::max(0.f, m_contacts[i].slip.length() - MIN_SLIP * m_contacts[i].impulse), soil, dt);

            GroundDeformation::Cutter cutter;
            cutter.position = node.AbsPosition;
            cutter.velocity = m_contacts[i].velocity;
            cutter.width = SIZE;
            cutter.depth = depth;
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
        if (!IsBeamOfBody(beam, GetMaxBeamLength(actor)) || (m_contacts[beam.p1->pos].impulse <= 0.f && m_contacts[beam.p2->pos].impulse <= 0.f))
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
