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

/// @file
/// @author Petr Ohlidal
/// @date   05/2020
/// @brief  System integration layer.

#pragma once

#include "Application.h"
#include "AppWindow.h"
#include "ForceFeedback.h"
#include "InputPlatform.h"

#include <Ogre.h>

#include <memory>

namespace RoR {

/// @addtogroup Application
/// @{

/// Central setup and event handler for input/windowing/rendering.
class AppContext: public WindowListener,
                  public InputListener
{
public:
    // Startup (in order)
    void                 SetUpThreads();
    bool                 SetUpProgramPaths();
    void                 SetUpLogging();
    bool                 SetUpResourcesDir();
    bool                 SetUpRendering();
    bool                 SetUpConfigSkeleton();
    bool                 SetUpInput();
    void                 SetUpObsoleteConfMarker();

    // Rendering
    Ogre::RenderWindow*  CreateCustomRenderWindow(std::string const& name, int width, int height);
    void                 CaptureScreenshot();
    void                 ActivateFullscreen(bool val);

    // Profiling
    void                 PrepareProfiler();

    // Getters
    Ogre::Root*          GetOgreRoot() { return m_ogre_root; }
    Ogre::Viewport*      GetViewport() { return m_viewport; }
    Ogre::RenderWindow*  GetRenderWindow() { return m_render_window; }
    AppWindow*           GetWindow() { return m_window.get(); }
    RoR::ForceFeedback&  GetForceFeedback() { return m_force_feedback; }
    std::thread::id      GetMainThreadID() { return m_mainthread_id; }

private:
    // WindowListener
    virtual void         OnWindowMoved() override;
    virtual void         OnWindowResized() override;
    virtual void         OnWindowFocusChanged(bool has_focus) override;
    virtual void         OnWindowCloseRequested() override;

    // InputListener
    virtual void         OnKeyPressed(KeyCode key) override;
    virtual void         OnKeyReleased(KeyCode key) override;
    virtual void         OnTextInput(std::string const& text) override;
    virtual void         OnMouseMoved(MouseState const& mouse) override;
    virtual void         OnMousePressed(MouseButton button) override;
    virtual void         OnMouseReleased(MouseButton button) override;
    virtual void         OnJoystickConnected(int joystick) override;
    virtual void         OnJoystickDisconnected(int joystick) override;
    virtual void         OnJoystickChanged(int joystick, JoystickState const& state) override;

    // Variables

    Ogre::Root*          m_ogre_root     = nullptr;
    Ogre::RenderWindow*  m_render_window = nullptr;
    std::unique_ptr<AppWindow> m_window;
    Ogre::Viewport*      m_viewport      = nullptr;

    std::time_t          m_prev_screenshot_time;
    int                  m_prev_screenshot_index = 1;

    RoR::ForceFeedback   m_force_feedback;

    std::thread::id      m_mainthread_id;
};

/// @} // addtogroup Application

} // namespace RoR
