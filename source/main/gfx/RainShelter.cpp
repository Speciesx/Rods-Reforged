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

#include "RainShelter.h"

#include "Application.h"
#include "GameContext.h"
#include "Terrain.h"
#include "TerrainObjectManager.h"

#include <cmath>

using namespace RoR;

RainShelter::RainShelter(Ogre::SceneManager* scene_manager):
    m_map("RoR/RainShelter", scene_manager, PIXELS, /*has_foliage=*/true)
{
}

void RainShelter::Update(float dt, Ogre::Vector3 const& camera_position)
{
    m_time += dt;
    if (!m_is_used)
        return;
    m_is_used = false;

    const Ogre::Vector2 centre(std::round(camera_position.x / STEP) * STEP, std::round(camera_position.z / STEP) * STEP);
    const bool has_moved = centre.x != m_area.x || centre.y != m_area.y || std::abs(camera_position.y - m_area.w) > 0.25f * DEPTH;
    if (!has_moved && m_time < INTERVAL)
        return;

    m_time = 0.f;
    if (has_moved)
    {
        m_area = Ogre::Vector4(centre.x, centre.y, 1.f / SIZE, camera_position.y);
    }
    m_map.Draw(Ogre::Vector3(m_area.x, m_area.w, m_area.y), Ogre::Quaternion::IDENTITY, SIZE, DEPTH,
        [](Ogre::Camera* camera, Ogre::RenderQueue* queue)
        {
            App::GetGameContext()->GetTerrain()->getObjectManager()->QueueStaticObjects(camera, queue);
        });
}
