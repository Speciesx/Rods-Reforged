/*
    This source file is part of Rigs of Rods
    Copyright 2026 Rigs of Rods contributors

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
/// @brief Reads keyboard, mouse, gamepads, steering wheels and joysticks with SDL

#pragma once

#include "InputTypes.h"

#include <memory>
#include <string>

namespace RoR {

class AppWindow;

/// @addtogroup Input
/// @{

/// Called by `InputPlatform::Capture()`
class InputListener
{
public:
    virtual void OnKeyPressed(KeyCode key) = 0; //!< Not repeated while the key is held
    virtual void OnKeyReleased(KeyCode key) = 0;
    virtual void OnTextInput(std::string const& text) = 0; //!< UTF-8, as the operating system makes it from the keys
    virtual void OnMouseMoved(MouseState const& mouse) = 0;
    virtual void OnMousePressed(MouseButton button) = 0;
    virtual void OnMouseReleased(MouseButton button) = 0;
    virtual void OnJoystickConnected(int joystick) = 0;    //!< Not for those which were there from the start
    virtual void OnJoystickDisconnected(int joystick) = 0;
    virtual void OnJoystickChanged(int joystick, JoystickState const& state) = 0;

protected:
    ~InputListener() = default;
};

/// A device which can push back, e.g. a steering wheel
class ForceFeedbackDevice
{
public:
    static const int MAX_FORCE = 10000;

    virtual ~ForceFeedbackDevice() = default;

    virtual int  GetNumAxes() = 0;
    virtual void DisableAutoCenter() = 0;
    virtual void SetGain(float gain) = 0;  //!< 0 to 1, for all effects
    virtual void SetForce(int force) = 0;  //!< -MAX_FORCE to MAX_FORCE
};

/// Joysticks keep their number: when one is disconnected, it stays in the list and everything on it is released.
///
/// Steering wheels and joysticks have the numbers of the binding files, see `JoystickLayout`.
/// Gamepads are the same for the game, whatever their maker, driver or name. Buttons (named as on Xbox controllers):
///   0 A, 1 B, 2 X, 3 Y, 4 LB, 5 RB, 6 View, 7 Menu, 8 left stick, 9 right stick, 10 Guide, 11 Share, 12-15 paddles, 16 touchpad
/// Axes, 0 to 4 as they have always been on Windows:
///   0 left stick Y, 1 left stick X, 2 right stick Y, 3 right stick X, 4 both triggers (left minus right), 5 left trigger, 6 right trigger
class InputPlatform
{
public:
    /// @param is_mouse_locked The mouse can't leave the window as long as that is active
    InputPlatform(AppWindow& window, bool is_mouse_locked);
    ~InputPlatform();

    void                 SetListener(InputListener* listener);
    void                 Capture();                            //!< Reads window and devices, calls the listeners

    bool                 IsKeyDown(KeyCode key) const;
    std::string          GetKeyLabel(KeyCode key) const;       //!< What is printed on the key, depends on the keyboard layout

    int                  GetNumJoysticks() const;
    std::string          GetJoystickName(int joystick) const;
    JoystickState        GetJoystickState(int joystick) const;
    bool                 IsJoystickConnected(int joystick) const;
    bool                 IsJoystickGamepad(int joystick) const;
    ForceFeedbackDevice* GetForceFeedbackDevice() const;       //!< Of the first joystick which has it, or nothing

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

/// @} // @addtogroup Input

} // namespace RoR
