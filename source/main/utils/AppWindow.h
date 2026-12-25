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
/// @brief The window of the game. Together with `InputPlatform` the only place which knows SDL.

#pragma once

#include <cstddef>
#include <string>

struct SDL_Window;
union SDL_Event;

namespace RoR {

/// @addtogroup Application
/// @{

/// Called by `InputPlatform::Capture()`
class WindowListener
{
public:
    virtual void OnWindowMoved() = 0;
    virtual void OnWindowResized() = 0;
    virtual void OnWindowFocusChanged(bool has_focus) = 0;
    virtual void OnWindowCloseRequested() = 0;

protected:
    ~WindowListener() = default;
};

/// All sizes are real pixels, also if Windows scales the desktop.
class AppWindow
{
public:
    /// @param width Resolution when fullscreen; the window gets smaller if it doesn't fit the desktop
    /// @throws std::runtime_error
    AppWindow(std::string const& title, int width, int height, bool is_fullscreen, bool is_resizable);
    ~AppWindow();
    AppWindow(AppWindow const&) = delete;
    AppWindow& operator=(AppWindow const&) = delete;

    void        SetListener(WindowListener* listener) { m_listener = listener; }
    void        HandleEvent(SDL_Event const& event);

    void        SetFullscreen(bool is_fullscreen);
    bool        IsFullscreen() const;
    bool        HasFocus() const;
    int         GetWidth() const;
    int         GetHeight() const;
    size_t      GetNativeHandle() const; //!< HWND or X11 window
    SDL_Window* GetSdlWindow() const { return m_window; }

private:
    void        FitToDesktop();

    SDL_Window*     m_window = nullptr;
    WindowListener* m_listener = nullptr;
    int             m_width;  //!< As requested
    int             m_height; //!< As requested
};

/// @} // addtogroup Application

} // namespace RoR
