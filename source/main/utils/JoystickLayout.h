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

/// @file Numbers of the axes of steering wheels and joysticks

#pragma once

#include <string>
#include <vector>

struct SDL_Joystick;

namespace RoR {

/// @addtogroup Input
/// @{

/// What an axis is on Windows. SDL sorts them like this, but the binding files ('.map') number them as the device lists them.
enum class AxisKind { X, Y, Z, RX, RY, RZ, SLIDER, UNKNOWN };

/// How the binding files number what SDL has
struct JoystickLayout
{
    static const int NO_AXIS = -1; //!< SDL doesn't have it

    std::string      name;    //!< Binding files are named after it
    std::vector<int> axes;    //!< The number in SDL for each 'JoystickAxis'
    std::vector<int> sliders; //!< The number in SDL for each slider. They count separately and two of them are one 'JoystickSlider' (X and Y).

    int              CountSdlAxes() const;
};

/// @param kinds In the order in which the device lists them
JoystickLayout MakeJoystickLayout(std::vector<AxisKind> const& kinds);
JoystickLayout FindJoystickLayout(SDL_Joystick* joystick);

/// @} // addtogroup Input

} // namespace RoR
