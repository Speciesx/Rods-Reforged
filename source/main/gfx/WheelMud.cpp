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

#include "WheelMud.h"

#include "Application.h"
#include "ApproxMath.h"
#include "GameContext.h"
#include "GfxScene.h"
#include "SkyXManager.h"
#include "Terrain.h"

using namespace Ogre;
using namespace RoR;

static const float GRAVITY = 9.81f;
static const float USUAL_RADIUS = 0.6f;     //!< Meters, of a truck. Lumps are smaller on smaller tyres
static const float HIDDEN = 0.05f;          //!< Meters, how far the layer is inside of a clean tyre
static const float SEEN_FROM = 0.006f;      //!< Meters, thinner mud is inside
static const float TREAD_DEPTH = 0.014f;    //!< Meters
static const float VIEW_DISTANCE = 120.f;   //!< Meters
static const float TEXTURE_SIZE = 0.5f;     //!< Meters

static const int LUMP_TRIANGLES = 20;
static const int ICOSAHEDRON[LUMP_TRIANGLES][3] = {
    { 0, 11, 5 }, { 0, 5, 1 }, { 0, 1, 7 }, { 0, 7, 10 }, { 0, 10, 11 }, { 1, 5, 9 }, { 5, 11, 4 }, { 11, 10, 2 }, { 10, 7, 6 }, { 7, 1, 8 },
    { 3, 9, 4 }, { 3, 4, 2 }, { 3, 2, 6 }, { 3, 6, 8 }, { 3, 8, 9 }, { 4, 9, 5 }, { 2, 4, 11 }, { 6, 2, 10 }, { 8, 6, 7 }, { 9, 8, 1 } };

static float SmoothStep(float from, float to, float value)
{
    const float part = Math::Clamp((value - from) / (to - from), 0.f, 1.f);
    return part * part * (3.f - 2.f * part);
}

/// How much of the rest is reached
static float GetPart(float dt, float per_second)
{
    return 1.f - std::exp(-dt * per_second);
}

static uint32 PackColour(Vector3 const& colour)
{
    auto pack = [](float value) { return static_cast<uint32>(Math::Clamp(value, 0.f, 1.f) * 255.f + 0.5f); };
    return pack(colour.x) | (pack(colour.y) << 8) | (pack(colour.z) << 16) | 0xFF000000u;
}

WheelMud::~WheelMud()
{
    if (m_entity != nullptr)
    {
        SceneManager* scene_manager = App::GetGfxScene()->GetSceneManager();
        m_entity->detachFromParent();
        scene_manager->destroyEntity(m_entity);
        scene_manager->destroySceneNode(m_scene_node);
        MeshManager::getSingleton().remove(m_mesh->getHandle());
    }
}

void WheelMud::AddWheel(WheelDef const& def)
{
    if (m_wheels.size() < MAX_WHEELS && def.nodes.size() >= 6 && def.radius > def.rim_radius && def.radius > 0.1f)
    {
        m_wheels.emplace_back();
        m_wheels.back().def = def;
    }
}

void WheelMud::Clean()
{
    for (Wheel& wheel : m_wheels)
    {
        if (wheel.is_dirty) { std::fill(wheel.thickness.begin(), wheel.thickness.end(), 0.f); }
        wheel.is_dirty = false;
        wheel.has_last = false;
    }
    for (Lump& lump : m_lumps) { lump.time_left = 0.f; }
}

bool WheelMud::GetFrame(Wheel const& wheel, std::vector<NodeSB> const& nodes, Frame& frame)
{
    frame.origin = nodes[wheel.def.axis_nodes[0]].AbsPosition;
    frame.axis = nodes[wheel.def.axis_nodes[1]].AbsPosition - frame.origin;
    const float width = frame.axis.normalise();
    frame.stretch = (wheel.width > 0.f) ? width / wheel.width : 1.f;
    frame.spoke = nodes[wheel.def.nodes[0]].AbsPosition - frame.origin;
    frame.spoke -= frame.axis * frame.axis.dotProduct(frame.spoke);
    const float length = frame.spoke.normalise();
    frame.across = frame.axis.crossProduct(frame.spoke);
    // Not if it's broken. Comparisons don't find invalid numbers, see `IsFiniteFloat()`
    const bool is_valid = IsFiniteVector(frame.origin) && IsFiniteVector(frame.axis)
        && std::all_of(wheel.def.nodes.begin(), wheel.def.nodes.end(), [&nodes](NodeNum_t node) { return IsFiniteVector(nodes[node].AbsPosition); });
    return is_valid && width > 0.01f && length > 0.3f * wheel.def.radius && length < 3.f * wheel.def.radius && frame.stretch > 0.3f && frame.stretch < 3.f;
}

bool WheelMud::MeasureTyre(size_t index, std::vector<NodeSB> const& nodes)
{
    Wheel& wheel = m_wheels[index];
    Frame frame;
    wheel.width = 0.f;
    if (!GetFrame(wheel, nodes, frame))
        return false;
    wheel.width = nodes[wheel.def.axis_nodes[0]].AbsPosition.distance(nodes[wheel.def.axis_nodes[1]].AbsPosition);

    // The nodes, each on one of the sides. By their angles, it's known which are next to a segment
    for (int side = 0; side < 2; side++)
    {
        Ring& ring = wheel.rings[side];
        ring = Ring();
        std::vector<std::pair<float, NodeNum_t>> angles;
        for (NodeNum_t node : wheel.def.nodes)
        {
            const Vector3 position = nodes[node].AbsPosition - frame.origin;
            const float along = position.dotProduct(frame.axis);
            if ((along > 0.5f * wheel.width) != (side == 1))
                continue;
            const float x = position.dotProduct(frame.spoke);
            const float y = position.dotProduct(frame.across);
            float angle = std::atan2(y, x);
            angle += (angle < 0.f) ? Math::TWO_PI : 0.f;
            angles.push_back({ angle, node });
            ring.radius = std::max(ring.radius, std::sqrt(x * x + y * y));
            ring.side += along;
        }
        if (angles.size() < 3)
            return false;
        ring.side /= angles.size();
        std::sort(angles.begin(), angles.end());
        for (auto const& item : angles) { ring.nodes.push_back(item.second); }

        const int count = static_cast<int>(angles.size());
        for (int i = 0; i <= SEGMENTS; i++)
        {
            const float angle = Math::TWO_PI * (i % SEGMENTS) / SEGMENTS;
            int next = 0;
            while (next < count && angles[next].first <= angle) { next++; }
            Neighbors neighbors;
            neighbors.nodes[0] = (next + count - 1) % count;
            neighbors.nodes[1] = next % count;
            const float from = angles[neighbors.nodes[0]].first - ((next == 0) ? Math::TWO_PI : 0.f);
            const float to = angles[neighbors.nodes[1]].first + ((next == count) ? Math::TWO_PI : 0.f);
            neighbors.part = Math::Clamp((angle - from) / std::max(to - from, 0.001f), 0.f, 1.f);
            ring.segments.push_back(neighbors);
        }
    }

    // The outline of what can be seen
    std::vector<Vector2> outline; // Along the axis, from the axis
    float radius = 0.f;
    for (Vector3 const& point : m_get_tyre(index))
    {
        const Vector3 position = point - frame.origin;
        const float along = position.dotProduct(frame.axis);
        const float distance = (position - frame.axis * along).length();
        if (distance > 0.9f * wheel.def.rim_radius && distance < 1.25f * wheel.def.radius && along > -0.6f * wheel.width && along < 1.6f * wheel.width)
        {
            outline.push_back(Vector2(along, distance));
            radius = std::max(radius, distance);
        }
    }
    wheel.is_measured = true;
    if (radius < 0.8f * wheel.def.radius) // It's invisible, like those inside of crawler tracks
        return false;

    // Tread: the highest point in each strip
    const float shoulder = 0.94f * radius;
    float left = std::numeric_limits<float>::max();
    float right = std::numeric_limits<float>::lowest();
    for (Vector2 const& point : outline)
    {
        if (point.y > shoulder)
        {
            left = std::min(left, point.x);
            right = std::max(right, point.x);
        }
    }
    if (right - left < 0.05f)
    {
        left = 0.f;
        right = wheel.width;
    }
    for (int i = 0; i < TREAD; i++)
    {
        const float strip = (right - left) / (TREAD - 1);
        const float along = left + i * strip;
        float height = 0.f;
        for (Vector2 const& point : outline)
        {
            if (std::abs(point.x - along) < 0.5f * strip) { height = std::max(height, point.y); }
        }
        wheel.profile[SIDE + i] = Vector2(along, (height > 0.85f * radius) ? height : radius);
    }

    // Sidewalls, from the tread to the rim: how far they come out
    const float inner = wheel.def.rim_radius + 0.2f * (radius - wheel.def.rim_radius);
    for (int side = 0; side < 2; side++)
    {
        const float out = (side == 0) ? -1.f : 1.f;
        float last = (side == 0) ? left : right;
        int known = 0;
        for (int i = 1; i <= SIDE; i++)
        {
            const float band = (shoulder - inner) / SIDE;
            const float height = shoulder - (i - 0.5f) * band;
            float along = out * 0.5f * (left + right);
            bool is_known = false;
            for (Vector2 const& point : outline)
            {
                if (std::abs(point.y - height) < 0.5f * band && out * point.x > along)
                {
                    along = out * point.x;
                    is_known = true;
                }
            }
            Vector2& result = wheel.profile[(side == 0) ? SIDE - i : SIDE + TREAD - 1 + i];
            result = Vector2(last, height);
            if (is_known)
            {
                // Some have no points in between
                for (int k = known + 1; k <= i; k++)
                {
                    wheel.profile[(side == 0) ? SIDE - k : SIDE + TREAD - 1 + k].x = Math::lerp(last, out * along, static_cast<float>(k - known) / (i - known));
                }
                last = out * along;
                known = i;
            }
        }
    }

    // It fills up the gaps of the tread first
    const float size = Math::Clamp(radius / USUAL_RADIUS, 0.4f, 1.6f);
    for (int i = 0; i < TREAD; i++) { wheel.profile[SIDE + i].y -= TREAD_DEPTH * size; }
    wheel.profile_lengths[0] = 0.f;
    for (int j = 0; j < POINTS; j++)
    {
        const Vector2 direction = (wheel.profile[std::min(j + 1, POINTS - 1)] - wheel.profile[std::max(j - 1, 0)]).normalisedCopy();
        wheel.profile_normals[j] = Vector2(-direction.y, direction.x);
        if (j > 0) { wheel.profile_lengths[j] = wheel.profile_lengths[j - 1] + (wheel.profile[j] - wheel.profile[j - 1]).length(); }

        // Most of it hangs at the shoulders, and none gets to the rim
        const int from_edge = std::min(j, POINTS - 1 - j);
        const float amount = (from_edge >= SIDE + 1) ? 0.036f : (from_edge >= SIDE - 1) ? 0.042f : 0.042f * from_edge / (SIDE - 1);
        wheel.max_thickness[j] = amount * size;
    }
    wheel.thickness.assign(CELLS, 0.f);
    wheel.colours.assign(CELLS, Vector3::ZERO);
    this->MakeNoise(wheel);
    return true;
}

void WheelMud::MakeNoise(Wheel& wheel)
{
    // Lumps of two sizes, and some unevenness
    const float around = Math::TWO_PI * wheel.profile[SIDE + TREAD / 2].y;
    wheel.noise.assign(CELLS, 0.f);
    const float SIZES[3] = { 0.22f, 0.10f, 0.05f };
    const float WEIGHTS[3] = { 0.4f, 0.36f, 0.24f };
    for (int layer = 0; layer < 3; layer++)
    {
        const int columns = std::max(3, static_cast<int>(around / SIZES[layer]));
        const int rows = static_cast<int>(wheel.profile_lengths[POINTS - 1] / SIZES[layer]) + 3;
        std::vector<float> values(columns * rows);
        for (float& value : values) { value = this->Random(); }
        for (int i = 0; i < SEGMENTS; i++)
        {
            const float x = static_cast<float>(i) * columns / SEGMENTS;
            const int column = static_cast<int>(x);
            const float part_x = SmoothStep(0.f, 1.f, x - column);
            for (int j = 0; j < POINTS; j++)
            {
                const float y = wheel.profile_lengths[j] / SIZES[layer];
                const int row = static_cast<int>(y);
                const float part_y = SmoothStep(0.f, 1.f, y - row);
                auto get = [&](int c, int r) { return values[r * columns + c % columns]; };
                wheel.noise[i * POINTS + j] += WEIGHTS[layer] * Math::lerp(
                    Math::lerp(get(column, row), get(column + 1, row), part_x), Math::lerp(get(column, row + 1), get(column + 1, row + 1), part_x), part_y);
            }
        }
    }

    // Evenly spread, so that it's known which part of the tyre is above a value
    std::vector<int> order(CELLS);
    for (int i = 0; i < CELLS; i++) { order[i] = i; }
    std::sort(order.begin(), order.end(), [&wheel](int a, int b) { return wheel.noise[a] < wheel.noise[b]; });
    for (int i = 0; i < CELLS; i++) { wheel.noise[order[i]] = static_cast<float>(i) / (CELLS - 1); }
}

void WheelMud::Update(float dt, std::vector<NodeSB> const& nodes, bool is_under_roof, Vector3 const& camera_position)
{
    if (m_wheels.empty() || App::GetGameContext()->GetTerrain() == nullptr)
        return;

    if (dt > 0.f)
    {
        dt = std::min(dt, 0.1f);
        for (size_t i = 0; i < m_wheels.size(); i++) { this->UpdateWheel(i, dt, nodes, is_under_roof); }
        this->UpdateLumps(dt);
    }

    m_centre = nodes[m_wheels[0].def.axis_nodes[0]].AbsPosition;
    const bool is_anything_there = std::any_of(m_wheels.begin(), m_wheels.end(), [](Wheel const& wheel) { return wheel.is_dirty; })
        || std::any_of(m_lumps.begin(), m_lumps.end(), [](Lump const& lump) { return lump.time_left > 0.f; });
    m_is_shown = m_is_visible && is_anything_there && IsFiniteVector(m_centre) && camera_position.squaredDistance(m_centre) < VIEW_DISTANCE * VIEW_DISTANCE;
    if (m_is_shown && m_entity == nullptr) { this->CreateMesh(); }
}

void WheelMud::UpdateWheel(size_t index, float dt, std::vector<NodeSB> const& nodes, bool is_under_roof)
{
    const float MAX_JUMP = 5.f;         // Meters. If it's further, the vehicle was reset or moved
    const float PICKING_UP = 1.2f;      // Per radian the wheel turns, while a part of it is in the ground
    const float WEARING_OFF = 0.6f;     // The same on hard ground
    const float THIN = 0.35f;           // Part of the usual thickness which stays on at any speed
    const float WASHING = 1.2f;         // Per second below water, and more if it moves
    const float DRYING = 1.f / 90.f;    // Per second
    const float LYING_SNOW = 0.2f;
    const float WELLING_UP = 0.1f;      // Meters, mud at the sides of the wheel

    Wheel& wheel = m_wheels[index];
    Frame frame;
    if (!GetFrame(wheel, nodes, frame))
    {
        wheel.has_last = false;
        return;
    }

    // How it moves
    const Vector3 centre = frame.origin + frame.axis * (0.5f * wheel.width);
    const Vector3 velocity = (centre - wheel.last_centre) / dt;
    const float spin = std::atan2(frame.axis.dotProduct(wheel.last_spoke.crossProduct(frame.spoke)), wheel.last_spoke.dotProduct(frame.spoke)) / dt;
    const bool has_last = wheel.has_last;
    const bool has_jumped = has_last && centre.squaredDistance(wheel.last_centre) > MAX_JUMP * MAX_JUMP;
    wheel.last_centre = centre;
    wheel.last_spoke = frame.spoke;
    wheel.has_last = true;
    if (has_jumped && wheel.is_dirty)
    {
        std::fill(wheel.thickness.begin(), wheel.thickness.end(), 0.f);
        wheel.is_dirty = false;
    }
    if (!has_last || has_jumped)
        return;

    // What it stands on
    Terrain* terrain = App::GetGameContext()->GetTerrain().GetRef();
    Vector3 lowest = Vector3::ZERO;
    bool has_contact = false;
    for (NodeNum_t node : wheel.def.nodes)
    {
        if (nodes[node].nd_has_contact && (!has_contact || nodes[node].AbsPosition.y < lowest.y))
        {
            lowest = nodes[node].AbsPosition;
            has_contact = true;
        }
    }
    SoilProperties soil;
    float surface = lowest.y + 0.03f;
    if (has_contact)
    {
        const float ground = terrain->getHeightAt(lowest.x, lowest.z);
        if (lowest.y < ground + 0.1f) // Not on a road or an object
        {
            const SkyXManager* sky = terrain->getSkyXManager();
            if (sky != nullptr && !is_under_roof && sky->GetLyingSnow() > LYING_SNOW)
            {
                bool is_known = false;
                soil = SoilProperties::FromName("snow", is_known);
            }
            else
            {
                ground_model_t const* model = nullptr;
                soil = terrain->GetSoilAt(lowest, is_under_roof, model);
            }
            surface = std::max(surface, ground);
        }
    }
    const bool is_sticky = !soil.IsHard() && soil.stickiness > 0.f;
    if (is_sticky) { surface += WELLING_UP * soil.stickiness; }

    // Water
    const float water = terrain->GetWaterHeightAt(centre);
    const bool is_in_water = water > centre.y - wheel.def.radius;

    if (!wheel.is_dirty && (!is_sticky || is_in_water))
        return;
    if (!wheel.is_measured) { wheel.has_shape = this->MeasureTyre(index, nodes); }
    if (!wheel.has_shape)
        return;

    // The more it sticks, the more of the tyre is covered, and the thicker. Of snow and sand, there are only a few crumbs
    const float covered = Math::Clamp(soil.stickiness, 0.01f, 1.f);
    const float part_of_thickness = 0.3f + 0.7f * covered;
    const float picking_up = GetPart(dt, PICKING_UP * std::abs(spin));
    const float wearing_off = GetPart(dt, WEARING_OFF * std::abs(spin));
    const float washing = GetPart(dt, WASHING + 0.5f * velocity.length() + 0.3f * std::abs(spin));
    const float drop = 0.004f * dt; // Meters, so that nothing remains
    float thickest = 0.f;
    float grown = 0.f;
    for (int i = 0; i < SEGMENTS; i++)
    {
        const float angle = Math::TWO_PI * i / SEGMENTS;
        const float spoke_y = std::cos(angle) * frame.spoke.y + std::sin(angle) * frame.across.y;
        for (int j = 1; j < POINTS - 1; j++)
        {
            const int cell = i * POINTS + j;
            const float y = frame.origin.y + frame.axis.y * wheel.profile[j].x + spoke_y * wheel.profile[j].y;
            float& thickness = wheel.thickness[cell];
            const bool is_tread = j >= SIDE && j < SIDE + TREAD;
            if (y < water)
            {
                thickness = std::max(0.f, thickness * (1.f - washing) - drop);
            }
            else if (has_contact && y < surface)
            {
                const float target = is_sticky
                    ? part_of_thickness * wheel.max_thickness[j] * SmoothStep(1.f - covered, 1.f, wheel.noise[cell]) : 0.f;
                if (target > thickness)
                {
                    const float more = (target - thickness) * picking_up;
                    wheel.colours[cell] += (soil.colour - wheel.colours[cell]) * (more / std::max(thickness + more, 0.0001f));
                    thickness += more;
                    grown += more;
                }
                else if (is_tread)
                {
                    thickness += (target - thickness) * wearing_off;
                    thickness = (thickness < 0.0005f) ? 0.f : thickness;
                }
            }
            thickest = std::max(thickest, thickness);
        }
    }
    wheel.is_dirty = thickest > SEEN_FROM * 0.5f;
    wheel.wetness = (grown > 0.f || is_in_water) ? std::min(1.f, wheel.wetness + 2.f * dt) : std::max(0.f, wheel.wetness - DRYING * dt);
    if (!wheel.is_dirty)
        return;

    // What comes off: it flies away when it's pulled outwards much more than by its weight, otherwise it falls down now and then
    const float pull = spin * spin * wheel.def.radius / GRAVITY;
    const float throwing = Math::Clamp((pull - 1.2f) / 14.f, 0.f, 1.f);
    wheel.throwing += dt * (150.f * throwing + 0.4f * std::min(std::abs(spin), 1.f));
    for (int tries = 0; wheel.throwing >= 1.f && tries < 8; tries++)
    {
        wheel.throwing -= 1.f;
        this->ThrowLump(wheel, frame, velocity, spin, throwing <= 0.f);
    }
    wheel.throwing = std::min(wheel.throwing, 8.f);
    if (throwing > 0.f)
    {
        const float part = GetPart(dt, 0.8f * throwing);
        for (int i = 0; i < CELLS; i++)
        {
            const float thin = THIN * wheel.max_thickness[i % POINTS];
            if (wheel.thickness[i] > thin) { wheel.thickness[i] += (thin - wheel.thickness[i]) * part; }
        }
    }
}

void WheelMud::ThrowLump(Wheel& wheel, Frame const& frame, Vector3 const& velocity, float spin, bool is_dripping)
{
    const int REACH_AROUND = 2;         // Points
    const int REACH_ACROSS = 1;

    const int i = std::min(static_cast<int>(this->Random() * SEGMENTS), SEGMENTS - 1);
    const int j = 1 + std::min(static_cast<int>(this->Random() * (POINTS - 2)), POINTS - 3);
    const float thickness = wheel.thickness[i * POINTS + j];
    if (thickness < 0.4f * wheel.max_thickness[j] || thickness < 1.5f * SEEN_FROM)
        return;

    const float angle = Math::TWO_PI * i / SEGMENTS;
    const Vector3 outwards = frame.spoke * std::cos(angle) + frame.across * std::sin(angle);
    if (outwards.y < -0.8f) // It's on the ground there
        return;

    Lump lump;
    lump.position = frame.origin + frame.axis * wheel.profile[j].x + outwards * (wheel.profile[j].y + thickness);
    lump.velocity = velocity + (frame.axis.crossProduct(outwards) * (is_dripping ? 0.f : spin * wheel.profile[j].y)) * (0.75f + 0.25f * this->Random())
        + Vector3(this->Random() - 0.5f, this->Random() - 0.3f, this->Random() - 0.5f) * (is_dripping ? 0.4f : 1.5f);
    lump.orientation = Quaternion(Radian(this->Random() * Math::TWO_PI), Vector3(this->Random() - 0.5f, 1.f, this->Random() - 0.5f).normalisedCopy());
    lump.spin = Vector3(this->Random() - 0.5f, this->Random() - 0.5f, this->Random() - 0.5f) * 20.f;
    lump.colour = wheel.colours[i * POINTS + j];
    lump.size = thickness * (0.6f + 1.1f * this->Random());
    lump.time_left = 6.f + 4.f * this->Random();
    lump.is_flying = true;

    for (int di = -REACH_AROUND; di <= REACH_AROUND; di++)
    {
        for (int dj = std::max(1, j - REACH_ACROSS); dj <= std::min(POINTS - 2, j + REACH_ACROSS); dj++)
        {
            const float distance = std::max(std::abs(di) / (REACH_AROUND + 1.f), std::abs(dj - j) / (REACH_ACROSS + 1.f));
            float& rest = wheel.thickness[((i + di + SEGMENTS) % SEGMENTS) * POINTS + dj];
            rest *= 0.15f + 0.85f * distance * distance;
        }
    }

    if (m_lumps.empty()) { m_lumps.resize(MAX_LUMPS); }
    m_lumps[m_next_lump] = lump;
    m_next_lump = (m_next_lump + 1) % MAX_LUMPS;
}

void WheelMud::UpdateLumps(float dt)
{
    Terrain* terrain = App::GetGameContext()->GetTerrain().GetRef();
    for (Lump& lump : m_lumps)
    {
        if (lump.time_left <= 0.f)
            continue;
        lump.time_left -= dt;
        if (!lump.is_flying)
            continue;

        lump.velocity.y -= GRAVITY * dt;
        lump.position += lump.velocity * dt;
        const float angle = lump.spin.length() * dt;
        if (angle > 0.f) { lump.orientation = Quaternion(Radian(angle), lump.spin.normalisedCopy()) * lump.orientation; }

        const float ground = terrain->GetHeightOfTracks(lump.position.x, lump.position.z);
        if (lump.position.y < ground)
        {
            lump.position.y = ground;
            lump.is_flying = false;
            if (terrain->GetWaterHeightAt(lump.position) > ground) { lump.time_left = 0.f; }
        }
    }
}

void WheelMud::Compute(std::vector<NodeSB> const& nodes)
{
    if (!m_is_shown)
        return;

    for (size_t i = 0; i < m_wheels.size(); i++) { this->ComputeWheel(m_wheels[i], nodes, &m_vertices[i * WHEEL_VERTICES]); }
    this->ComputeLumps(&m_vertices[m_wheels.size() * WHEEL_VERTICES]);
}

void WheelMud::ComputeWheel(Wheel const& wheel, std::vector<NodeSB> const& nodes, Vertex* vertices) const
{
    Frame frame;
    if (!wheel.is_dirty || !wheel.has_shape || !GetFrame(wheel, nodes, frame))
    {
        for (int i = 0; i < WHEEL_VERTICES; i++) { vertices[i].position = Vector3::ZERO; }
        return;
    }

    const float outer = wheel.profile[SIDE + TREAD / 2].y;
    const float inner = wheel.def.rim_radius;
    const float brightness = 1.45f - 0.45f * wheel.wetness;
    for (int i = 0; i < SEGMENTS; i++)
    {
        const float angle = Math::TWO_PI * i / SEGMENTS;
        const Vector3 outwards = frame.spoke * std::cos(angle) + frame.across * std::sin(angle);

        // The tyre isn't round while it carries something
        float loads[2];
        float shifts[2];
        for (int side = 0; side < 2; side++)
        {
            Ring const& ring = wheel.rings[side];
            Neighbors const& neighbors = ring.segments[i];
            float radius = 0.f;
            float shift = 0.f;
            for (int k = 0; k < 2; k++)
            {
                const float weight = (k == 0) ? 1.f - neighbors.part : neighbors.part;
                const Vector3 position = nodes[ring.nodes[neighbors.nodes[k]]].AbsPosition - frame.origin;
                const float along = position.dotProduct(frame.axis);
                radius += weight * (position - frame.axis * along).length();
                shift += weight * (along - ring.side * frame.stretch);
            }
            loads[side] = Math::Clamp(radius - ring.radius, -0.6f * outer, 0.6f * outer);
            shifts[side] = Math::Clamp(shift, -0.5f * outer, 0.5f * outer);
        }

        for (int j = 0; j < POINTS; j++)
        {
            const float thickness = wheel.thickness[i * POINTS + j];
            const float side = Math::Clamp(wheel.profile[j].x / wheel.width, 0.f, 1.f);
            const float part = Math::Clamp((wheel.profile[j].y - inner) / (outer - inner), 0.f, 1.f);
            const float radius = wheel.profile[j].y + part * Math::lerp(loads[0], loads[1], side);
            const float along = wheel.profile[j].x * frame.stretch + part * Math::lerp(shifts[0], shifts[1], side);
            const float height = thickness - HIDDEN * (1.f - SmoothStep(0.f, SEEN_FROM, thickness));

            Vertex& vertex = vertices[i * POINTS + j];
            vertex.position = frame.origin - m_centre + frame.axis * (along + wheel.profile_normals[j].x * height)
                + outwards * (radius + wheel.profile_normals[j].y * height);
            vertex.colour = PackColour(wheel.colours[i * POINTS + j] * (brightness * (0.7f + 0.3f * SmoothStep(0.f, 0.02f, thickness))));
        }
    }

    for (int i = 0; i < SEGMENTS; i++)
    {
        for (int j = 0; j < POINTS; j++)
        {
            const Vector3 around = vertices[((i + 1) % SEGMENTS) * POINTS + j].position - vertices[((i + SEGMENTS - 1) % SEGMENTS) * POINTS + j].position;
            const Vector3 across = vertices[i * POINTS + std::min(j + 1, POINTS - 1)].position - vertices[i * POINTS + std::max(j - 1, 0)].position;
            Vertex& vertex = vertices[i * POINTS + j];
            vertex.normal = around.crossProduct(across).normalisedCopy();
            const Vector3 tangent = around.normalisedCopy();
            vertex.tangent = Vector4(tangent.x, tangent.y, tangent.z, 1.f);
        }
    }
    for (int j = 0; j < POINTS; j++)
    {
        Vertex const& first = vertices[j];
        Vertex& last = vertices[SEGMENTS * POINTS + j]; // It has another texture coordinate
        last.position = first.position;
        last.normal = first.normal;
        last.tangent = first.tangent;
        last.colour = first.colour;
    }
}

void WheelMud::ComputeLumps(Vertex* vertices) const
{
    const float GOLDEN = 1.618034f;
    static const Vector3 CORNERS[LUMP_VERTICES] = {
        { -1.f, GOLDEN, 0.f }, { 1.f, GOLDEN, 0.f }, { -1.f, -GOLDEN, 0.f }, { 1.f, -GOLDEN, 0.f }, { 0.f, -1.f, GOLDEN }, { 0.f, 1.f, GOLDEN },
        { 0.f, -1.f, -GOLDEN }, { 0.f, 1.f, -GOLDEN }, { GOLDEN, 0.f, -1.f }, { GOLDEN, 0.f, 1.f }, { -GOLDEN, 0.f, -1.f }, { -GOLDEN, 0.f, 1.f } };

    for (int i = 0; i < MAX_LUMPS; i++)
    {
        Lump const* lump = (i < static_cast<int>(m_lumps.size()) && m_lumps[i].time_left > 0.f) ? &m_lumps[i] : nullptr;
        for (int j = 0; j < LUMP_VERTICES; j++)
        {
            Vertex& vertex = vertices[i * LUMP_VERTICES + j];
            if (lump == nullptr)
            {
                vertex.position = Vector3::ZERO;
                continue;
            }
            // No two are the same. At the end, they get smaller
            const float uneven = 0.65f + 0.35f * std::sin(i * 7.f + j * 2.4f);
            const Vector3 corner = CORNERS[j] * (0.55f * uneven) * Vector3(1.f, 0.6f, 0.85f);
            const float size = lump->size * std::min(lump->time_left, 1.f);
            const Vector3 direction = lump->orientation * corner;
            vertex.position = lump->position - m_centre + direction * size;
            vertex.normal = direction.normalisedCopy();
            const Vector3 tangent = vertex.normal.perpendicular();
            vertex.tangent = Vector4(tangent.x, tangent.y, tangent.z, 1.f);
            vertex.colour = PackColour(lump->colour);
        }
    }
}

void WheelMud::CreateMesh()
{
    const size_t num_vertices = m_wheels.size() * WHEEL_VERTICES + MAX_LUMPS * LUMP_VERTICES;
    Vertex empty;
    empty.position = Vector3::ZERO;
    empty.normal = Vector3::UNIT_Y;
    empty.tangent = Vector4(1.f, 0.f, 0.f, 1.f);
    empty.colour = 0xFFFFFFFFu;
    empty.texcoord = Vector2::ZERO;
    m_vertices.assign(num_vertices, empty);

    // What doesn't change
    std::vector<uint16> indices;
    for (size_t w = 0; w < m_wheels.size(); w++)
    {
        Wheel const& wheel = m_wheels[w];
        const size_t start = w * WHEEL_VERTICES;
        const float repeats = std::max(1.f, std::round(Math::TWO_PI * wheel.def.radius / TEXTURE_SIZE));
        for (int i = 0; i <= SEGMENTS; i++)
        {
            for (int j = 0; j < POINTS; j++)
            {
                const size_t here = start + i * POINTS + j;
                m_vertices[here].texcoord = Vector2(repeats * i / SEGMENTS, static_cast<float>(j) / POINTS * 1.5f + 0.37f * w);
                if (i < SEGMENTS && j < POINTS - 1)
                {
                    for (size_t corner : { here, here + POINTS, here + 1, here + 1, here + POINTS, here + POINTS + 1 })
                    {
                        indices.push_back(static_cast<uint16>(corner));
                    }
                }
            }
        }
    }
    const size_t lumps_start = m_wheels.size() * WHEEL_VERTICES;
    for (int i = 0; i < MAX_LUMPS; i++)
    {
        for (int j = 0; j < LUMP_VERTICES; j++)
        {
            m_vertices[lumps_start + i * LUMP_VERTICES + j].texcoord = Vector2(0.13f * i + 0.07f * (j % 4), 0.09f * (j / 4));
        }
        for (auto const& triangle : ICOSAHEDRON)
        {
            for (int corner : triangle) { indices.push_back(static_cast<uint16>(lumps_start + i * LUMP_VERTICES + corner)); }
        }
    }

    m_mesh = MeshManager::getSingleton().createManual(m_name, RGN_DEFAULT);
    m_mesh->sharedVertexData = new VertexData();
    m_mesh->sharedVertexData->vertexCount = num_vertices;
    VertexDeclaration* declaration = m_mesh->sharedVertexData->vertexDeclaration;
    size_t offset = 0;
    auto add = [declaration, &offset](VertexElementType type, VertexElementSemantic semantic)
    {
        offset += declaration->addElement(0, offset, type, semantic).getSize();
    };
    add(VET_FLOAT3, VES_POSITION);
    add(VET_FLOAT3, VES_NORMAL);
    add(VET_FLOAT4, VES_TANGENT);
    add(VET_UBYTE4_NORM, VES_DIFFUSE);
    add(VET_FLOAT2, VES_TEXTURE_COORDINATES);
    static_assert(sizeof(Vertex) == 13 * sizeof(float), "It's copied to the vertex buffer");
    ROR_ASSERT(offset == sizeof(Vertex));

    m_vertex_buffer = HardwareBufferManager::getSingleton().createVertexBuffer(sizeof(Vertex), num_vertices, HBU_CPU_TO_GPU);
    m_vertex_buffer->writeData(0, m_vertex_buffer->getSizeInBytes(), m_vertices.data(), true);
    m_mesh->sharedVertexData->vertexBufferBinding->setBinding(0, m_vertex_buffer);

    SubMesh* submesh = m_mesh->createSubMesh();
    submesh->useSharedVertices = true;
    submesh->indexData->indexCount = indices.size();
    submesh->indexData->indexBuffer = HardwareBufferManager::getSingleton().createIndexBuffer(HardwareIndexBuffer::IT_16BIT, indices.size(), HBU_GPU_ONLY);
    submesh->indexData->indexBuffer->writeData(0, submesh->indexData->indexBuffer->getSizeInBytes(), indices.data(), true);
    submesh->setMaterialName("tracks/WheelMud");
    m_mesh->_setBounds(AxisAlignedBox(-1.f, -1.f, -1.f, 1.f, 1.f, 1.f));
    m_mesh->load();

    SceneManager* scene_manager = App::GetGfxScene()->GetSceneManager();
    m_entity = scene_manager->createEntity(m_mesh);
    m_entity->setCastShadows(false); // The tyre does
    m_scene_node = scene_manager->getRootSceneNode()->createChildSceneNode();
    m_scene_node->attachObject(m_entity);
}

void WheelMud::Finish()
{
    if (m_entity == nullptr)
        return;

    m_entity->setVisible(m_is_shown);
    if (!m_is_shown)
        return;

    // Lumps can be far away from the vehicle
    AxisAlignedBox bounds;
    for (Wheel const& wheel : m_wheels)
    {
        const Vector3 reach(2.f * wheel.def.radius);
        bounds.merge(AxisAlignedBox(wheel.last_centre - m_centre - reach, wheel.last_centre - m_centre + reach));
    }
    for (Lump const& lump : m_lumps)
    {
        if (lump.time_left > 0.f) { bounds.merge(lump.position - m_centre); }
    }
    m_vertex_buffer->writeData(0, m_vertex_buffer->getSizeInBytes(), m_vertices.data(), true);
    m_mesh->_setBounds(bounds);
    m_scene_node->setPosition(m_centre);
}

void WheelMud::SetVisible(bool visible)
{
    m_is_visible = visible;
    if (m_entity != nullptr) { m_entity->setVisible(visible && m_is_shown); }
}
