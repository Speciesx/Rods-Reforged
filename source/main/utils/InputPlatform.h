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
/// @brief The only place which knows the library that reads keyboard, mouse and joysticks (OIS).

#pragma once

#include "InputTypes.h"

#include <memory>
#include <string>

namespace RoR {

/// @addtogroup Input
/// @{

/// Called by `InputPlatform::Capture()`
class InputListener
{
public:
    virtual void OnKeyPressed(KeyEvent const& event) = 0;
    virtual void OnKeyReleased(KeyEvent const& event) = 0;
    virtual void OnMouseMoved(MouseState const& mouse) = 0;
    virtual void OnMousePressed(MouseButton button) = 0;
    virtual void OnMouseReleased(MouseButton button) = 0;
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

class InputPlatform
{
public:
    /// @param window HWND on Windows
    /// @param is_exclusive No other program gets the input, and the mouse can't leave the window
    InputPlatform(size_t window, int width, int height, bool is_exclusive);
    ~InputPlatform();

    void                 SetListener(InputListener* listener);
    void                 SetWindowSize(int width, int height); //!< The mouse stays within
    void                 OnWindowFocusChanged();
    void                 Capture();                            //!< Reads the devices and calls the listener

    bool                 IsKeyDown(KeyCode key) const;
    std::string          GetKeyLabel(KeyCode key) const;       //!< What is printed on the key, depends on the keyboard layout
    MouseState           GetMouseState() const;

    int                  GetNumJoysticks() const;
    std::string          GetJoystickName(int joystick) const;
    JoystickState        GetJoystickState(int joystick) const;
    ForceFeedbackDevice* GetForceFeedbackDevice() const;       //!< Of the first joystick which has it, or nothing

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

/// @} // @addtogroup Input

} // namespace RoR
