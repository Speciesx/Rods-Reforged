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

#pragma once

#include "SimBuffers.h"

#include <Ogre.h>

#include <functional>
#include <random>
#include <string>
#include <vector>

namespace RoR {

/// @addtogroup Gfx
/// @{

/// Mud which sticks to the wheels of a vehicle, flies off when they spin fast, and is washed off by water.
///
/// Each tyre has a layer around it, a grid with a thickness for each point. Where there is hardly any mud, the layer is inside
/// of the tyre, so only thicker lumps can be seen. This way it works with every tyre, whatever material it has. Lumps which come
/// off fly away and stay on the ground for a while. How much sticks depends on the ground, see `SoilProperties::stickiness`.
class WheelMud
{
public:
    struct WheelDef
    {
        std::vector<NodeNum_t> nodes;       //!< Of the tyre
        NodeNum_t axis_nodes[2] = { NODENUM_INVALID, NODENUM_INVALID };
        float     radius = 0.f;
        float     rim_radius = 0.f;
    };
    /// @return Points of what can be seen of the tyre, world coordinates
    typedef std::function<std::vector<Ogre::Vector3>(size_t wheel)> GetTyreFunc;

    WheelMud(std::string const& name, GetTyreFunc get_tyre): m_name(name), m_get_tyre(get_tyre) {}
    ~WheelMud();

    void AddWheel(WheelDef const& def);
    bool HasWheels() const { return !m_wheels.empty(); }

    /// On the main thread
    /// @param dt Simulation time
    void Update(float dt, std::vector<NodeSB> const& nodes, bool is_under_roof, Ogre::Vector3 const& camera_position);
    void Compute(std::vector<NodeSB> const& nodes); //!< On any thread, the shape
    void Finish();                          //!< On the main thread, once `Compute()` is done
    void SetVisible(bool visible);
    void Clean();

private:
    static constexpr int SEGMENTS = 112;    //!< Around the tyre
    static constexpr int SIDE = 5;          //!< Points of the profile, on each sidewall
    static constexpr int TREAD = 6;
    static constexpr int POINTS = 2 * SIDE + TREAD;
    static constexpr int CELLS = SEGMENTS * POINTS;
    static constexpr int WHEEL_VERTICES = (SEGMENTS + 1) * POINTS;
    static constexpr int MAX_WHEELS = 30;   //!< The indices have 16 bits
    static constexpr int MAX_LUMPS = 192;   //!< Which fly or lie on the ground
    static constexpr int LUMP_VERTICES = 12;

    struct Vertex
    {
        Ogre::Vector3 position;
        Ogre::Vector3 normal;
        Ogre::Vector4 tangent;
        Ogre::uint32  colour;
        Ogre::Vector2 texcoord;
    };

    /// Which nodes of one side of the tyre are next to a segment
    struct Neighbors
    {
        int   nodes[2] = { 0, 0 };          //!< Index to `Ring::nodes`
        float part = 0.f;
    };

    struct Ring
    {
        std::vector<NodeNum_t> nodes;
        std::vector<Neighbors> segments;
        float radius = 0.f;                 //!< Not loaded
        float side = 0.f;                   //!< Meters along the axis
    };

    struct Wheel
    {
        WheelDef      def;
        bool          is_measured = false;
        bool          has_shape = false;    //!< Otherwise it can't be seen
        Ring          rings[2];
        float         width = 0.f;          //!< Between the axis nodes
        Ogre::Vector2 profile[POINTS];      //!< Along the axis, from the axis
        Ogre::Vector2 profile_normals[POINTS];
        float         profile_lengths[POINTS]; //!< Along the profile
        float         max_thickness[POINTS];
        std::vector<float> noise;           //!< 0 - 1, where the lumps are
        std::vector<float> thickness;       //!< Meters
        std::vector<Ogre::Vector3> colours;
        Ogre::Vector3 last_centre = Ogre::Vector3::ZERO;
        Ogre::Vector3 last_spoke = Ogre::Vector3::ZERO; //!< Towards the first node
        bool          has_last = false;
        bool          is_dirty = false;
        float         wetness = 0.f;
        float         throwing = 0.f;       //!< Lumps which are due
    };

    /// Where a wheel is
    struct Frame
    {
        Ogre::Vector3 origin;               //!< The first node of the axis
        Ogre::Vector3 axis;
        Ogre::Vector3 spoke;                //!< Segment 0
        Ogre::Vector3 across;
        float         stretch = 1.f;        //!< Of the axis
    };

    struct Lump
    {
        Ogre::Vector3    position = Ogre::Vector3::ZERO;
        Ogre::Vector3    velocity = Ogre::Vector3::ZERO;
        Ogre::Quaternion orientation = Ogre::Quaternion::IDENTITY;
        Ogre::Vector3    spin = Ogre::Vector3::ZERO; //!< Axis, with the angle per second as its length
        Ogre::Vector3    colour = Ogre::Vector3::ZERO;
        float            size = 0.f;        //!< Meters
        float            time_left = 0.f;   //!< Seconds, 0 = not in use
        bool             is_flying = false;
    };

    static bool GetFrame(Wheel const& wheel, std::vector<NodeSB> const& nodes, Frame& frame);
    bool MeasureTyre(size_t index, std::vector<NodeSB> const& nodes);
    void MakeNoise(Wheel& wheel);
    void UpdateWheel(size_t index, float dt, std::vector<NodeSB> const& nodes, bool is_under_roof);
    void ThrowLump(Wheel& wheel, Frame const& frame, Ogre::Vector3 const& velocity, float spin, bool is_dripping);
    void UpdateLumps(float dt);
    void ComputeWheel(Wheel const& wheel, std::vector<NodeSB> const& nodes, Vertex* vertices) const;
    void ComputeLumps(Vertex* vertices) const;
    void CreateMesh();
    float Random() { return std::uniform_real_distribution<float>()(m_random); }

    std::string                 m_name;
    GetTyreFunc                 m_get_tyre;
    std::vector<Wheel>          m_wheels;
    std::vector<Lump>           m_lumps;
    size_t                      m_next_lump = 0;
    std::vector<Vertex>         m_vertices;
    Ogre::Vector3               m_centre = Ogre::Vector3::ZERO;
    Ogre::MeshPtr               m_mesh;
    Ogre::HardwareVertexBufferPtr m_vertex_buffer;
    Ogre::Entity*               m_entity = nullptr;
    Ogre::SceneNode*            m_scene_node = nullptr;
    std::minstd_rand            m_random;
    bool                        m_is_shown = false;       //!< Something is there, and near enough
    bool                        m_is_visible = true;      //!< See `SetVisible()`
};

/// @} // addtogroup Gfx

} // namespace RoR
