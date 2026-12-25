/*
    This source file is part of Rigs of Rods
    Copyright 2005-2012 Pierre-Michel Ricordel
    Copyright 2007-2012 Thomas Fischer
    Copyright 2013-2020 Petr Ohlidal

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

#include "ForceFeedback.h"

#include "Application.h"
#include "Actor.h"
#include "Console.h"
#include "GameContext.h"
#include "InputEngine.h"

#include <OgreString.h>

namespace RoR {

void ForceFeedback::Setup()
{
    using namespace Ogre;
    m_device = App::io_ffb_enabled->getBool() ? App::GetInputEngine()->getForceFeedbackDevice() : nullptr;
    if (!m_device)
    {
        return;
    }
    LOG(String("ForceFeedback: ")+TOSTRING(m_device->GetNumAxes())+" axe(s)");

    m_device->DisableAutoCenter();
    m_device->SetGain(m_enabled ? App::io_ffb_master_gain->getFloat() : 0.f);
}

void ForceFeedback::Stop()
{
    if (m_device) { m_device->SetForce(0); }
}

void ForceFeedback::SetForces(float roll, float pitch, float wspeed, float dircommand, float stress)
{
    if (!m_device) { return; }

    //LOG(String("ForceFeedback: R=")+TOSTRING(roll)+" D="+TOSTRING(dir)+" S="+TOSTRING(wspeed)+" H="+TOSTRING(stress));
    const float stress_gain = App::io_ffb_stress_gain->getFloat();
    const float centering_gain = App::io_ffb_center_gain->getFloat();
    const float force = -stress * stress_gain + dircommand * 100.0 * centering_gain * wspeed * wspeed;
    const float max_force = ForceFeedbackDevice::MAX_FORCE;
    m_device->SetForce(static_cast<int>(Ogre::Math::Clamp(force, -max_force, max_force)));
}

void ForceFeedback::SetEnabled(bool b)
{
    if (m_device && b != m_enabled)
    {
        float gain = (b) ? App::io_ffb_master_gain->getFloat() : 0.f;
        m_device->SetGain(gain);
    }
    m_enabled = b;
}

void ForceFeedback::Update()
{
    if (!m_device) { this->Setup(); } // It may have been switched on in the settings
    if (!m_device)
    {
        App::GetConsole()->putMessage(Console::CONSOLE_MSGTYPE_INFO, Console::CONSOLE_SYSTEM_WARNING,
                                      _L("Disabling force feedback - no controller found"));
        App::io_ffb_enabled->setVal(false);
        return;
    }

    ActorPtr player_actor = App::GetGameContext()->GetPlayerActor();
    if (player_actor && player_actor->ar_driveable == TRUCK)
    {
        Ogre::Vector3 ff_vehicle = player_actor->GetFFbBodyForces();
        this->SetForces(
            -ff_vehicle.dotProduct(player_actor->GetCameraRoll()) / 10000.0,
             ff_vehicle.dotProduct(player_actor->GetCameraDir())  / 10000.0,
            player_actor->ar_wheel_speed,
            player_actor->ar_hydro_dir_command,
            player_actor->GetFFbHydroForces());
    }
}

} // namespace RoR
