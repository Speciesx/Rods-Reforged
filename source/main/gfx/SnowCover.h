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

/// @file
/// @brief Snow which lies on a vehicle.

#pragma once

#include "HeightMap.h"

#include <Ogre.h>

#include <memory>
#include <string>
#include <vector>

namespace RoR {

/// @addtogroup Gfx
/// @{

/// While there is snow on the vehicle, each of its materials gets one more pass, which draws the snow over the finished
/// surface. This way it works with every material, also with own shaders (NiceMetal) and with extra passes for reflections.
/// Snow lies on what faces up and has nothing above it. The latter comes from a height map of the vehicle, so that seats
/// and dashboards stay clean. It's drawn again now and then, because doors, booms and wrecks move. Close to the camera it's
/// drawn in every frame: the body flexes all the time, and only then the map is exact enough for the gap below a windscreen.
class SnowCover
{
public:
    explicit SnowCover(std::string const& name): m_name(name) {}

    static void Install();                 //!< Call it once the shader generator has its scheme
    void AddEntity(Ogre::Entity* entity);  //!< Once it has the materials of the vehicle. Must live as long as the vehicle
    void AddWheel(Ogre::Entity* entity);   //!< The same for what turns with a wheel: it stays free of snow

    /// Call it when the entities have their shape for this frame
    /// @param amount 0 - 1
    /// @param bounds World coordinates
    /// @param needs_map Also without snow on the vehicle, see `GetState()`
    void Update(float dt, float amount, Ogre::Vector3 const& position, Ogre::Quaternion const& orientation, Ogre::AxisAlignedBox const& bounds,
        Ogre::Vector3 const& camera_position, bool needs_map);

    /// Read by the shaders
    struct State
    {
        float            amount = 0.f;
        float            map_size = 1.f;   //!< Meters
        float            tolerance = 0.f;  //!< Meters, see RoR_SnowCover()
        Ogre::Affine3    world_to_vehicle = Ogre::Affine3::IDENTITY;
        Ogre::TexturePtr map;
    };

    State const& GetState() const { return *m_state; } //!< The map is that of the last `Update()` which needed it

private:
    static const int PIXELS = 512;               //!< See COVER_PIXELS in RoRLib_SnowCover.glsl
    static constexpr float INTERVAL = 1.f;       //!< Seconds, for distant vehicles

    static constexpr float NEAR_DISTANCE = 12.f; //!< Meters around the vehicle

    void SeparateWheelMaterials();
    void AddPasses();
    void RemovePasses();

    std::string                    m_name;
    std::shared_ptr<State>         m_state = std::make_shared<State>();
    std::unique_ptr<HeightMap>     m_map;
    std::vector<Ogre::Entity*>     m_entities;
    std::vector<Ogre::Entity*>     m_wheels;
    std::vector<Ogre::MaterialPtr> m_materials;
    float                          m_time = 0.f; //!< Since the map was drawn
    bool                           m_has_passes = false;
};

/// @} // addtogroup Gfx

} // namespace RoR
